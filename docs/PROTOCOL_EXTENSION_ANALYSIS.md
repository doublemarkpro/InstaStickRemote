# Ace Pro 3 指令扩展机会分析（结合 2026-12-07 蓝牙日志）

> 结论先行：**这份日志不能说明“没有更多指令”，恰恰说明“还没开始问”。**
> 日志里 23 条相机回包**全部是 1 Hz 心跳**，0 条指令响应；18 条发送**全部是老式长度前缀帧**（其中 16 条为 16 字节 Header16，另 2 条是 24/25 字节的老包装）。
> 相机链路完全正常，只是它根本没有听懂任何一条指令。
> 按下面 6 条线去扫，至少还有 **190+ 个命令码、170+ 个设备选项、100+ 个摄影选项**没在这台机器上问过。

相关文件：
- 协议手册：[INSTA360_ACE_PRO_3_BLE_UCD2_PROTOCOL.md](../INSTA360_ACE_PRO_3_BLE_UCD2_PROTOCOL.md)
- 探测工具：[tools/ucd2_probe.py](../tools/ucd2_probe.py) / [使用说明](../tools/README.md)
- Android 版（手机直接扫 + 一键导出日志）：[android-ble-lab/](../android-ble-lab/) / [APK](../android-ble-lab/UCD2Lab-debug.apk)
- 原始日志样本：[tools/samples/lab-log-2026-12-07.txt](../tools/samples/lab-log-2026-12-07.txt)

---

## 1. 日志逐字节复盘

### 1.1 Lab 工具显示的 `Len` / `Code` 两列是错的

日志里每条 RX 都长这样：

```text
HEX: 55 43 44 32 01 0C 05 36 09 00 00 00 79 50 02 FD D5 88 D9 00 00 48 5B A5 48
Len=843334485 · Code=0x36 · ASCII: UCD2...6....yP.......H[.H
```

- `Len = 843334485 = 0x32444355`，正好是 ASCII `UCD2` 的小端 u32；
- `Code = 0x36` 是**帧序号字节**（offset 7），不是命令码。

真实字段：

| 字段 | 值 |
| --- | --- |
| magic / ver / hdrLen | `UCD2` / 1 / 12 |
| frameType | `0x05` = 心跳 |
| sequence | `0x36`（每条 +1） |
| payload | `79 50 02 FD D5 88 D9 00 00` |
| code（offset 12..13） | `0x5079` = **20601 HEARTBEAT** |
| content type | `0x02` protobuf |
| 校验 | `48 5B A5 48`（小端 `0x48A55B48`，校验通过） |

换句话说：**Lab 的 RX 解析器还在用老协议（16 字节头）去解析 UCD2 流**，所以“Length/Code”两列全是假值。这会让任何一次测试看起来都像“相机只回一些奇怪数字”。

### 1.2 发送侧 18 条全是老协议

- 16 字节帧，如 `10 00 00 00 04 00 00 04 00 02 01 00 00 80 00 00`（老格式的“开始录像”）；
- 24/25 字节那两条（时间同步、查询拍摄参数）也仍是 `u32 长度前缀 + 16B 头` 的老包装，
  例如 `19 00 00 00 ... 08 00 12 05 01 02 03 04 05`，protobuf 载荷本身没问题，但外壳错了。

结果就是协议手册第 1 条写的：**ATT 写入成功、相机完全静默丢弃**。所以这条日志里：
- 没有 200、没有 500、没有 8xxx 事件；
- 也没有任何“某指令不支持”的证据。

### 1.3 心跳数据反而证明链路是健康的

23 条心跳，seq `0x36 → 0x4C`，**1 Hz、0 断号**，校验全通过。这说明：
- `BE82` 订阅正常、Notify 重组正常；
- 相机固件在 UCD2 上活跃；
- 问题只在“发的东西不对”。

### 1.4 用工具复现

```powershell
python tools/ucd2_probe.py decode tools/samples/lab-log-2026-12-07.txt -v
```

输出会直接给出：TX 里几条 UCD2、几条老协议、RX 里心跳几条、序号断没断、Lab 那两个数字是怎么来的。

---

## 2. 为什么说扩展空间还很大

把“手册已验证”与社区 schema（`iliakonnov/insta360-nas` 的 `insta360_messages.proto`，与本机同属 UCD2 家族，但**未在 Ace Pro 3 上验证**）对一下：

| 命名空间 | schema 里有多少 | Ace Pro 3 已验证 | 还没试过 |
| --- | ---: | ---: | ---: |
| 手机命令码 `MessageCode`（0..247） | 226 | 约 20 | **≈190** |
| 设备选项 `OptionType`（0..195） | 193（`OPTIONS_NUM=195`） | 约 13 | **≈170** |
| 摄影选项 `PhotographyOptionType`（0..112） | 113 | 约 9 | **≈100** |
| 相机通知码（8192..8319） | 121 | 9 | **≈112** |
| FunctionMode | 68 | 8（6/7/11/12/16/17/21/27） | 60 |

> 注意：schema 是**全家族**枚举，不代表 Ace Pro 3 一定实现；但它是极好的“假设清单”，比盲扫 0..65535 高效得多。
> 另外，手册第 6 节判死的指令里，有几条其实是**“用了错误的 body / 错误的 mode”导致的假阴性**（见 3.3）。

---

## 3. 六条拓展线（按性价比排序）

### 3.1 A 线：设备选项全量扫描（只读，0 风险，最高优先）

**问题**：`GET_OPTIONS (code 8)` 一次可以带多个 option id，相机只回它支持的那些（`field 1` 回显 id，`field 2` 是值）。手册只试了约 13 个。

**做法**：

```powershell
python tools/ucd2_probe.py sweep-options --start 0 --end 195
```

**高价值候选**（手册没测过的）：

| option | 名称 | 可能换来的功能 | 备注 |
| ---: | --- | --- | --- |
| 23 | `SELF_TIMER` | 遥控器直接设自拍倒计时 | 设备级，可能和 `opt 26` 并存 |
| 52 | `OVERHEAT_PROTECTION` | 高温策略提示 | 配合 8214 温度事件 |
| 54 | `STANDBY_DURATION` | 自动待机时长 | 省电 |
| 55 | `QUICK_CAPTURE_ENABLE` | 关机状态快拍 | 遥控器“秒开秒拍” |
| 66 | `VIDEO_ENCODE_TYPE` | H.264/H.265 | 影响录影体积 |
| 71 / 72 | `VIDEO_FOV` / `STILL_FOV` | 视场角预设 | 手册的 FOV 在 `code 9 opt 33` |
| 76 | `FLICKER_GLOBAL` | 50/60 Hz 防闪烁 | 室内拍摄 |
| 88 | `CAMERA_LANGUAGE` | 机内语言 | 小事，但容易验证 |
| 93 | `CAMERA_POSTURE` | 机身姿态 | 可做“竖拍自动识别” |
| 100 | `RAW10BIT_ENABLE` | 10bit RAW | 高价值 |
| 105 / 106 | `VOICE_CTRL_LANGUAGE` / `ENABLE` | 语音控制 | 手册说 106 被过滤 |
| 109 | `AUDIO_WNR_TYPE` | 风噪抑制 | 骑行/滑雪 |
| 111 | `AUTO_SHUTDOWN_TIME` | 自动关机 | 省电 |
| 120 / 121 | `LED_SWITCH` / `BEEP_SWITCH` | 机身灯/提示音 | 手册说被过滤，建议复核 |
| 129 | `FREEFRAME_GRID` | FreeFrame 网格 | 构图辅助 |
| 133 | `DARK_EIS_ENABLE_GLOBAL` | 暗光防抖 | 夜景 |
| 138 | `SHARPNESS_GLOBAL` | 全局锐度 | 与 `code 9 opt 6` 对照 |
| 139 | `LIGHT_REFRESH_RATE` | 灯光刷新率 | 防频闪 |
| 145 | `CANCEL_CAPTURE_ENABLE` | 取消拍摄 | 长按取消 |
| 152 | `HORIZON_INDICATOR_ENABLE` | 水平仪 | 遥控器屏幕可镜像 |
| 157 | `TIME_WATERMARK_SWITCH` | 日期水印 | |
| 168 | `HORIZON_FLIP_ENABLE` | 水平翻转 | |
| 179 | `ZOOM_SPEED` | 变焦速度 | 按钮点按变焦手感 |
| 188 | `SELFIE_FOLLOW_SWITCH` | 自拍跟随 | |
| 189 / 190 | `AI_FEATURE_STATUS_LIST` / `SWITCH_CTRL` | AI 功能开关 | 可能包含“人像/夜景”等 |
| 191 / 192 | `BLUETOOTH_CURR_INFO` / `MAC_BIND` | 当前蓝牙连接信息 | 做“已绑定遥控器”显示 |

**判读**：`field 1` 里出现 = 支持；没有 = 该固件没有这个 option（不要用“200”判断）。
**注意**：`sweep-options` 里会出现 `11`（schema 里没有，但实测是电量）这种“枚举外但真实存在”的 id——这类才是真正的新发现。

---

### 3.2 B 线：摄影选项 × FunctionMode 全量扫描（只读，0 风险，最高优先）

**问题**：`GET_PHOTOGRAPHY_OPTIONS (code 10)` 是**按 mode 分库**的。手册只在 `fm=7` 下试了 9 个 opt，其它 mode 几乎没碰。

**做法**：

```powershell
python tools/ucd2_probe.py sweep-photo --modes 2,6,7,9,11,12,16,17,21,27 --batch 24
```

（`--start 0 --end 112` 是默认值；一批 24 个 id，约 5 批/mode。）

**高价值候选**：

| opt | 名称 | 类型 / 典型值 | 遥控器能做什么 |
| ---: | --- | --- | --- |
| 3 | `CONTRAST` | int | 画面风格 |
| 4 | `SATURATION` | int | 画面风格 |
| 6 | `SHARPNESS` | int 0/1/2 | 锐度 |
| 7 | `EXPOSURE_BIAS` | sint32（zigzag） | **EV 调节**（手册已通，值域待定） |
| 11 | `AE_METER_MODE` | enum | 测光模式 |
| 13 | `WHITE_BALANCE` | enum | 白平衡模式 |
| 18 | `VIDEO_GAMMA_MODE` | enum（滤镜） | 滤镜切换（Luna 上值域很丰富） |
| 20 | `STILL_EXPOSURE_OPTIONS` | 嵌套 `ExposureOptions` | 照片 ISO/快门 |
| 21 | `VIDEO_EXPOSURE_OPTIONS` | 嵌套 `{program, iso, shutter_speed(double)}` | **视频 ISO/快门** |
| 24 | `VIDEO_ISO_TOP_LIMIT` | int（上限） | ISO 上限 |
| 25 | `RAW_CAPTURE_TYPE` | enum | RAW 开关 |
| 26 | `PHOTOGRAPHY_SELF_TIMER` | int 秒 | 自拍倒计时 |
| 27 | `AEB_CAPTURE_NUM` | int | 连拍/AEB 张数 |
| 30 | `PHOTO_SIZE_ID` | enum | 照片比例/尺寸 |
| 31 | `RECORD_RESOLUTION` | enum | **分辨率/帧率/比例**（一个枚举全包） |
| 32 | `PHOTO_GRAPHY_BITRATE` | int | 码率 |
| 33 | `FOV_TYPE` | enum 1/2/13/14 | 视角（已验证） |
| 34 / 43 | `FLOWSTATE_BASE_TYPE` / `LEVEL` | enum | 防抖类型/等级 |
| 35 | `COLOR_MODE` | enum 1/2/5 | 标准 / I-Log / Dolby（手册已通 1/2） |
| 39 | `WHITE_BALANCE_VALUE` | int K | 手动色温 |
| 40 | `PHOTO_RESOLUTION` | enum | 照片分辨率 |
| 42 | `DARK_EIS_ENABLE` | bool | 暗光防抖 |
| 44 | `BURST_CAPTURE_NUM` | int | 连拍张数 |
| 46 | `METERING_ENABLE` | bool | 测光开关 |
| 48 | `PRESET_MODE` | enum | 预设（滤镜组） |
| 53 | `ZOOM_SCALE` | double | 变焦（已验证） |
| 54 | `MAX_REC_TIME` | int | 单段最长录制 |
| 56 | `STARLAPSE_EXPORT_TYPE` | enum | 星空延时导出 |
| 57 | `TIMESHIFT_NORMAL_SPEED` | double | 移动延时倍速 |
| 59 | `DOUBLE_ZOOM` | bool | 2x 无损变焦（已验证） |
| 62 | `VIDEO_SELFIE_MODE` | enum | 自拍模式 |
| 63 | `HDR_SWITCH_STATUS` | bool | Active HDR（已验证） |
| 70 | `FLOWSTATE_HORIZON_ENABLE` | bool | 水平锁定 |
| 71 | `PURE_VIDEO_ENHANC_TYPE` | enum | 夜景增强 |
| 72 | `I_LOG_SWITCH` | bool | I-Log 独立开关（与 35 区分） |
| 73 | `COLOR_RECOVERY_SWITCH` | bool | 色彩恢复（Luna 上是 no-op，Ace 3 待测） |
| 77 | `PHOTO_HDR_TYPE` | enum | 照片 HDR |
| 82 | `TRACKING_RESET` | — | 跟踪复位 |
| 83 | `FACE_OPTIMIZE_MODE` | enum | 人脸优化 |
| 85 | `LIVEPHOTO_MODE` | enum | 实况照片 |
| 86 | `P3_SWITCH` | bool | P3 色域 |
| 88 | `MACROLENS_SWITCH` | bool | 微距 |
| 89 / 90 | `BEAUTY_SWITCH` / `CAPTURE_BEAUTY_PARAM` | bool / 嵌套 | 美颜 |
| 93 | `AF_MODE_TYPE` | enum | AF-S/AF-C/MF |
| 94 | `AF_TRIGGER_PARAMS` | 嵌套（type + ROI 浮点） | 点按对焦 |
| 96 | `SELFIE_MIRROR_SWITCH` | bool | 自拍镜像 |
| 97 | `AUTO_TRACKING_SWITCH` | bool | 自动跟踪 |
| 102 / 103 | `BLUE_LEVEL` / `NOISE_LEVEL` | int | 色调/降噪 |
| 104 | `GAMMA_MODE_LEVEL` | int | 滤镜强度 |
| 109 | `ACTIONVIEW_SWITCH` | bool | Action View |
| 111 | `BORDER_STYLE` | enum | 边框样式 |

**判读**：回包 `field 1` = 相机接受/返回的类型；`field 2` 是值。写入时 `field 1` 是 packed 类型列表，`field 2` 是**用同样字段号编码的值**，`field 3` 是 mode。

**关键坑**：同一个 opt 在不同 mode 下值域不同；`SET` 不带 mode 会写错库；改完必须 `GET` 读回 + 看相机屏幕/文件元数据。Luna 的实测就出现过“SET 200 且回显了字段，但值没生效”。

---

### 3.3 C 线：命令码空体扫描（低~中风险，收益中）

**做法**：

```powershell
python tools/ucd2_probe.py sweep-codes --start 0 --end 260
```

默认跳过 39 个状态改变码（拍照/录像/关机/格式化/加解密/授权等）。判读：`200 + 非空 body` 才值得跟进；空 `200` 是“礼貌性 200”。

**重点未测候选**（按价值排序）：

| code | 名称 | 为什么值得试 |
| ---: | --- | --- |
| **216** | `GET_CAMERA_PARAMS_JSON` | **一条就可能吐出整机参数 JSON**，金矿；只读 |
| **242** | `GET_FIRMWARE_VERSIONS` | 固件分组件版本，决定后续特性判断；只读 |
| 17 / 18 | `GET/SET_TIMELAPSE_OPTIONS` | 手册把 18 误当“关机”判死，**从未按正确 body 测过**；延时摄影的间隔/时长很可能在这里 |
| 42 / 43 | `SET/GET_SUBMODE_OPTIONS` | 可能替代 `option 40/41`，暴露更多子模式 |
| 63 / 64 | `SET/GET_FLOWSTATE_ENABLE` | 防抖总开关；遥控器一键“关防抖” |
| 165 / 166 | `SET/GET_MAIN_STORAGE` | 内建/SD 卡切换 |
| 71 | `GET_RECORDING_FILE` | 当前录制文件名，UI 直接显示 |
| 131 | `GET_ABNORMAL_CAPTURE` | 录制异常原因 |
| 51 / 52 | `START/STOP_HDR_CAPTURE` | HDR 录像可能走这里而不是 `41=3` |
| 6 | `CANCEL_CAPTURE` | 取消拍照/延时；长按取消 |
| 14 | `TAKE_PICTURE_WITHOUT_STORING` | 无卡/预览用途（仍会触发快门） |
| 74 | `START_CAPTURE_WITH_PARAM` | 带参数一键开录 |
| 88 | `SELF_TIME_SYNC` | 相机/遥控器时间对齐 |
| 103 / 104 | `SET/GET_BUTTON_PRESS_PARAM` | 机身按键映射（如果 Ace 3 支持） |
| 89 / 90 | `ENTER/EXIT_PLAYBACK` | 遥控器进播放（会打断拍摄，P2） |
| 118 | `SET_ACCESS_CAMERA_FILE_STATE` | App 读取文件时的状态；一般不需要 |
| 155 | `SET_PRE_REC_TIME` | 预录时长（与 122/123 配套，手册说 122/123 无效） |
| 157 | `DARK_EIS_STATUS` | 暗光防抖状态 |
| 176 | `SET_FAVORITE` | 收藏（Luna 上官方 App 不发，可能 no-op） |
| 191–194 | 间隔录制配置/启停 | 手册已确认部分模式，但 interval 录制没系统测 |
| 198 | `GET_INTERVAL_RECORD_STATUS` | 间隔录制状态 |
| 208 / 210 / 213 / 214 | 跟踪/拍摄时间/预录控制 | P2 |
| 227 / 228 | `GET_REC/PHOTO_RESULT_CACHE` | 取最近一次拍摄结果，省得解析 8351 |
| 229 | `SINGLE_HOST_CTRL_INFO` | 单机控制信息 |
| 234 | `CANCEL_ANGLE_FIXED` | 取消角度锁定（PTZ 机型） |
| 244 / 245 | `SET/GET_PRESET_COMPOSITION` | 预设构图 |
| 246 | `START_TRACK_AUTO_DETECT` | 自动检测目标（PTZ/跟踪） |

**风险控制**：先 `gatt`/`recon` 建立基线；扫之前把相机放在桌上、不要正在录像；出现断连就重连继续；`--include` 一次只加 1~2 个高危码。

---

### 3.4 D 线：事件码被动收集（0 风险，直接改善遥控器 UI）

```powershell
python tools/ucd2_probe.py listen --seconds 300
```

这 5 分钟里请有意操作相机：录像/停止、拍照、切模式、调亮度/变焦、插拔卡、录到发热、低电量。
预期能看到（schema 里的名字）：

| 事件 | 名称 | 遥控器用途 |
| ---: | --- | --- |
| 8195 / 8196 | 电量更新 / 低电 | 电量图标、低电提醒 |
| 8198 / 8199 | 存储更新 / 满 | 剩余容量、满卡警告 |
| 8208 | 当前拍摄状态（已确认） | 录制中/秒数 |
| 8210 | 延时摄影状态 | 延时进度 |
| 8214 | 机身温度 | 过热预警 |
| 8220 | 曝光更新 | EV 回显 |
| 8230 | 录制状态 | 与 8208 互补 |
| 8239 | HDR EV 变化 | HDR 提示 |
| 8256 | 录像中可拍照标志 | **“录像中抓拍”按钮** |
| 8263 | 变焦通知 | 变焦倍率回显 |
| 8267 | 倒计时 | 自拍倒数 |
| 8270 / 8271 | 间隔录制信息 / 结果 | 间隔拍摄 |
| 8275 | 子模式变化（已确认） | 模式同步 |
| 8292 | 虚拟云台运动状态 | 云台类机身 |
| 8302 | PTZ 状态 | PTZ 机型 |
| 8305 | 存储位置变化 | 内建/SD 切换提示 |
| 8311 | 拍照响应 | 拍照结果 |
| 8334 | 变焦复位 | 切模式后 1.0x |
| 8351 | 媒体保存（已确认） | 文件名/落盘 |

**关键**：`8256 = 1` 意味着可以在录像中按快门拍照——这是遥控器上非常实用、但手册里还没写的功能。

---

### 3.5 E 线：GATT 其它通道 + 广播（低风险，未知收益）

日志已经列出 7 个特征值，手册只用了 `BE81/BE82`，其余全是“未使用”：

| 通道 | 手册 | 值得做什么 |
| --- | --- | --- |
| `BE83` R | 固定 `11 22 33 44` | 复核是否随状态变化（可能是版本/探针） |
| `BE84` R/W | 未使用 | 试读；试写一条空/短数据；可能是第二条命令通道或调试口 |
| `BE85` N | 未使用 | 试订阅，可能推送预览/日志/文件传输 |
| `BE86` R/W | 未使用 | 同上；可能与 Wi-Fi/文件传输有关 |
| `BE87` N | 未使用 | 同上 |

```powershell
python tools/ucd2_probe.py gatt --read
```

另外值得扫的：
- 标准服务 `180A`（设备信息）、`180F`（电量）——如果有，可**不开 UCD2** 就拿到型号/固件/电量；
- **广播数据**：空闲 vs 录像中 vs 充电中，`adv` 内容是否变化？如果录像时广播里有标志位，遥控器**不连接也能显示“录制中”**，对续航极友好（配合 ORBIT 唤醒广播使用）。

> 注意：`BE84/86` 若是文件传输/调试通道，乱写有可能断连；每条操作单独记录，别批量刷。

---

### 3.6 F 线：Wi-Fi/TCP 上的同一套 UCD2（进阶，但枚举效率最高）

相机开启 Wi-Fi 后，`192.168.42.1:6666` 上跑的是**同一套 UCD2 帧**（社区资料已确认）。对“批量枚举”来说 TCP 比 BLE 快得多：

- 没有 20~200ms 的 ATT 写延迟、没有 MTU 分包、没有 Notify 丢包；
- 可以毫秒级扫完 226 个 code、193 个 option；
- 扫出来的结论再回到 BLE 上抽验（因为个别指令可能只在 Wi-Fi 下实现）。

开启方式：`code 33 OPEN_CAMERA_WIFI`，或让 App 连一次；SSID/密码可用 Scheme-3 加密通道读 `GET_OPTIONS [36,37,43]`（手册 3.3 已给出完整流程）。

> 如果你的目标只是“把 BLE 遥控器能用的指令找全”，F 线可以先不做；但如果想把**参数枚举**一次做干净，F 线是最省时间的。

---

## 4. 30 分钟实操流程（工具已就绪）

| 步骤 | 命令 | 预计耗时 | 产出 |
| --- | --- | --- | --- |
| 0 | `python -m pip install bleak`；相机开机、打开蓝牙唤醒 | 1 min | 环境 |
| 1 | `gatt --read` | 1 min | 完整 GATT 表 + 其它通道读数 |
| 2 | `recon --events 15` | 2 min | 身份 + option 支持图 + photo 支持图 + 事件 |
| 3 | `sweep-options --start 0 --end 195` | 1 min | 设备选项完整支持集 |
| 4 | `sweep-photo --modes 2,6,7,9,11,12,16,17,21,27` | 3~5 min | 每个 mode 的摄影选项支持集 |
| 5 | `sweep-codes --start 0 --end 260` | 3~6 min | “有真实语义”的命令码清单 |
| 6 | 对命中项逐个 `set-photo` / `set-opt` 验证 + 读回 | 10 min | 可用写入清单 |
| 7 | `listen --seconds 300`（手动操作相机） | 5 min | 新事件码清单 |

**建议边扫边记录**：`logs/*.jsonl` 已包含每帧原文和 protobuf 摘要；控制台输出重定向到 `logs/recon.txt`。

> 不想开电脑也可以：Android 端 [UCD2 Lab](../android-ble-lab/README.md) 把上表做成了「探测」页按钮，
> 扫完在「日志」页点一次**导出并分享**，就会生成包含 GATT、TX/RX 原文、protobuf 解析和事件统计的 `.txt`。

---

## 5. 预期能新增的遥控器功能（按落地难度）

| 功能 | 依赖 | 难度 | 备注 |
| --- | --- | --- | --- |
| 电量 / 温度 / 剩余容量 / 录制秒数显示 | 事件 8195/8214/8198/8208 | 低 | 纯被动，最划算 |
| 录像中抓拍 | 事件 8256 + `code 3` | 低 | 需确认 `field 1` 语义 |
| EV 加减 | `code 9 opt 7` | 低 | 手册已验证可写，值域待标定 |
| 变焦（1x/2x/…） | `code 9 opt 53` / `opt 59` | 低 | 已验证 |
| Active HDR 开关 | `code 9 opt 63` | 低 | 已验证 |
| 自拍倒计时 | `code 9 opt 26` 或 `option 23` | 低 | 与现有 TIMER 模式互补 |
| 分辨率 / 帧率 / 比例 | `code 9 opt 31` | 中 | 需枚举值表（Luna 上一枚举包三类） |
| FOV / 色彩 / 白平衡 | `code 9 opt 33/35/39` | 中 | 值域需实测 |
| 固件/机型信息页 | `code 242` + `option 30/48/15` | 低 | 只读 |
| 延时参数（间隔/时长） | `code 17/18` | 中 | 手册从未按正确 body 测过 |
| 机身灯 / 提示音 / 语言 / 自动关机 | `option 120/121/88/111` | 中 | 手册说被过滤，需复核 |
| 防抖开关 | `code 63/64` 或 `opt 42/43` | 中 | |
| 间隔录制 | `code 191–194` | 中 | 依赖具体固件 |
| GPS 轨迹/速度叠加 | `code 53` + GPS 数据 | 高 | StickS3 无 GPS；需外接或手机转发，`UploadGps` 只定义了 `bytes gps`，内层格式未知 |
| 文件浏览/删除/播放 | `code 13/12/89–99` | 高 | 遥控器屏幕小，收益低 |

---

## 6. 已知坑（结合手册第 6 节 + 本次分析）

1. **空 200 陷阱**：很多无效指令也会 25~55ms 回空 `200`。判据是 `field 1` / 事件 / 屏幕 / 文件，不是 200。
2. **mode 作用域**：`code 9/10` 必须带 `function_mode`；`SET` 不带或带错 = 写进别的库（返回 200 也可能没生效）。
3. **SET 回显**：`code 9` 回包 `field 1 = success_types`，空 `{}` = 拒绝；但回显了也可能没生效，必须读回 + 看屏幕。
4. **老协议无效**：本次日志就是证据；任何 16 字节 `10 00 00 00 ...` 帧都直接丢掉。
5. **超时设置**：切模式 1.2~2.0s、停止录像 ~2.7s（长视频 >10s）；探测工具的 `--timeout` 默认 1.5s，测 `code 5/7` 时要加大。
6. **值类型**：`zoom_scale` 是 **double（wire type 1）**；`exposure_bias` 是 **sint32（zigzag）**；`exposure` 是嵌套 message；写错类型会 500 或被静默忽略。
7. **危险码**：24 擦卡、32 重启、57 恢复出厂、134/232 格式化、219 关机、240/241 加密。默认不要扫。
8. **单连接串行**：一次只发一条、等回包/超时再发下一条；并发写会丢包（工具内部已串行化）。
9. **心跳不用回**：BLE 直连模式下客户端无需回显心跳；别把心跳当响应。

---

## 7. 仓库现状说明

- 本次分析只新增了 `tools/` 与 `docs/`，**没有改动 `src/` 与 `include/`**。
- 会话期间 `src/insta360_ble.cpp`、`include/insta360_ble.h`、`camera_modes.h`、`ucd2_crypto.*` 正在被另一个进程/会话改写（时间戳与本会话重叠）。如果你的固件已经迁到 UCD2，那么本文第 3 节的探测结果可以直接映射成 `camera_modes.h` 里的新字段/新按钮；如果还没迁完，先保证 `BE81/BE82` 上的 UCD2 收发正确，再谈扩展。
- Lab 工具（Android）建议同步修一处：**RX 解析器改成 UCD2**（按 magic `55 43 44 32` + hdrLen + payloadLen + checksum 重组），否则日志里的 `Len/Code` 永远是假值。可以参考 `tools/ucd2_probe.py` 的 `parse_frames()`。

---

## 8. 建议的下一步

1. 先跑 `recon`，把 option/photo 支持图拿到（0 风险，10 分钟）。
2. 再跑 `sweep-codes` 安全区，筛出 `200 + 非空 body` 的码。
3. 对第 1、2 步命中的每一项做一次“写入 → 读回 → 看屏幕”的三段验证，把结论写回 `INSTA360_ACE_PRO_3_BLE_UCD2_PROTOCOL.md`（新增“已验证扩展指令”章节，并注明 body 与 mode）。
4. 事件收集放到最后（可以边用边收），把 `8256`、`8263`、`8198` 这类直接接进遥控器 UI。
5. 如果批量枚举成为瓶颈，再上 F 线（Wi-Fi/TCP）做“大扫除”，BLE 只保留最终指令集。

> 简而言之：**不是“有没有机会”，而是“先扫哪一片”。** 从只读的 option/photo 扫描开始，成功率和性价比都是最高的。
