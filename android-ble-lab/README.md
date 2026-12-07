# UCD2 Lab（Android BLE 指令测试器）

一个不依赖官方 SDK、不依赖 AndroidX 的单 Activity 蓝牙调试 App，专门用来：

1. 扫描并连接 Insta360 Ace Pro 3 的 `BE80` 服务（`BE81` 写、`BE82` 通知）；
2. 组装/发送任意 **UCD2** 帧（自动算校验、自动 seq/mid），也能原样重放抓到的完整帧；
3. 内置常用指令：拍照、录像、模式切换、HDR、变焦、状态、固件、相机参数 JSON；
4. **一键扫出相机到底支持哪些指令/选项**（设备选项、摄影选项、命令码）；
5. **一键导出日志并分享**：完整 GATT 表 + 每帧 TX/RX 原文 + protobuf 解析 + 事件统计，直接贴给别人分析。

> APK：`UCD2Lab-debug.apk`（debug 签名，可直接安装）
> 最低 Android 8.0（API 26），目标 API 34。

---

## 1. 安装与首次运行

```powershell
adb install -r UCD2Lab-debug.apk
```

也可以把 APK 拷到手机（微信/QQ/网盘）直接点开安装；需要允许“安装未知来源应用”。

首次打开会申请权限：

| Android 版本 | 权限 | 说明 |
| --- | --- | --- |
| 12+ | 附近的设备（`BLUETOOTH_SCAN` / `BLUETOOTH_CONNECT`） | 允许即可，不需要定位 |
| 8.0–11 | 定位权限（`ACCESS_FINE_LOCATION`） | 系统限制，扫描 BLE 必须给，并且要打开“定位服务” |

连接相机不需要配对码、不需要在相机上点授权（Ace Pro 3 明文通道）。

## 2. 连接

1. 相机开机，确保“蓝牙唤醒/蓝牙”是开的；
2. 「设备」页点 **扫描 12s**；
3. 列表里点相机（名字通常是序列号后 6 位，如 `GK8NHE`）；
4. 连接成功会自动：请求 MTU → 发现服务 → 订阅 `BE82` → 查一次拍摄状态；
5. 状态栏显示 `已连接 … | MTU 517 | BE82 已订阅` 即可发指令。

> 连不上时先看「日志」页的 `SYS` 行：`没有 BE80 服务` / `CCCD 订阅完成` / `写入失败 status=…` 都能直接定位问题。

## 3. 指令页

### 快速指令

| 按钮 | 帧 | 说明 |
| --- | --- | --- |
| 拍照 | `code 3` | 需要当前是拍照子模式 |
| 录像开始 / 停止 | `code 4` / `code 5` | 停止可能要 2~3 秒才回包 |
| 拍摄状态 | `code 15` | 返回当前状态/秒数 |
| 固件版本 | `code 242` | 只读，建议先点 |
| 参数 JSON | `code 216` | 只读，可能返回整机参数（社区 schema 命名） |
| 读模式 40/41 | `code 8` | 查当前拍照/录像子模式 |
| 蓝牙唤醒开 | `code 7, opt 97=1` | 关机后 ORBIT 广播唤醒的前提 |
| 关机 219 | `code 219` | 有二次确认，相机会立即断电 |

### 模式切换

按 `SET_OPTIONS (code 7)` 的 `Option 40/41` 实现：拍照、录像、延时、移动延时、循环、慢动作、夜景 Pure、星空延时、间隔拍照。切换需要 1.2~2.0 秒，等回包再按快门。

### 摄影参数

- HDR 开/关：`code 9, opt 63`
- 变焦 1x/2x/3x：`code 9, opt 53`（double）
- 读参数：`code 10, fm=7`，读 `7,21,31,33,35,39,53,59,63`

### 自定义帧

- **发送 UCD2（自动 mid）**：填 code（十进制或 `0x…`）和 body HEX，自动加 UCD2 头、CRC、递增 seq/mid；
- 下方预览会实时显示将要发送的完整帧；
- **发送原始帧**：把抓包/别人给的完整帧 HEX 粘进去原样发送（用于复现某个已知帧）。

## 4. 探测页（找新指令）

| 按钮 | 做什么 | 风险 |
| --- | --- | --- |
| 一键侦察 | 身份/固件/状态 + 设备选项 0–195 + 摄影选项（当前 mode） | 只读 |
| 扫描设备选项 0-195 | `GET_OPTIONS` 分批查询，按回包 `field 1` 判定支持 | 只读 |
| 扫描摄影选项 | `GET_PHOTO_OPTIONS` 查询 0–112（mode 可填 6/7/11/12/16/17/21/27） | 只读 |
| 扫描命令码 0-260 | 逐条发空 body，记录 `200+非空 body` / `500` / 超时 | 自动跳过 39 个状态改变码 |

命令码扫描的“跳过名单”包含拍照/录像/关机/格式化/恢复出厂/加解密/授权等；想测某条被跳过的码（例如 `51/52` HDR 启停），需要改 `Probe.java` 里的 `DANGEROUS` 后重新编译，或等后续版本加白名单开关。

探测结果是“候选”，不是结论：

- `200` + 空 body：大概率是礼貌性回包，**不算支持**；
- `200` + 非空 body：值得跟进；
- 有 `8xxx` 事件伴随：说明确实触发了某个子系统；
- 写参数类指令要读回 + 看相机屏幕，不能只看 200。

## 5. 一键日志

「日志」页底部：

- **导出并分享**：写入 `Downloads/UCD2Lab/ucd2-log-YYYYMMDD-HHmmss.txt`，并弹出系统分享面板（微信/邮件/网盘/电脑）；
- **复制**：整份日志进剪贴板；
- **清空**：清空当前会话（不影响已有导出文件）。

日志文件结构：

```text
=== Insta360 UCD2 Lab log ===
generated : 2026-12-08 07:40:12
app       : 1.0
phone     : Xiaomi 2206122SC / Android 14 (SDK 34)
camera    : 已连接 GK8NHE
mtu       : 517
duration  : 83 s

--- GATT ---
service 0000be80-...
  char 0000be81-...  [R/W]
  char 0000be82-...  [N]

--- frames ---
[07:39:51.104] [SYS] 订阅 BE82…
[07:39:51.220] [TX] code=8(GET_OPTIONS) mid=1 seq=0 body=08 28 08 29 | 55 43 …
[07:39:51.273] [RX] type=4 seq=2 code=200 mid=1 body=… | raw=55 43 …
[07:39:52.001] [EVT] type=4 seq=9 code=8208(CURRENT_CAPTURE_STATUS) body=… | raw=…
[07:39:53.005] [PROBE] opts 0..11 -> [11]
...
--- summary ---
tx=17 rx=23 heartbeats=41 events=2 checksumErrors=0
codes: 3x1 8x17 200x17 8208x2
events seen:
  8208 x2 CURRENT_CAPTURE_STATUS
```

心跳默认不进日志（只计数），避免 1 Hz 洪水；需要时勾选「显示心跳」。

## 6. 从源码构建

### 方式 A：不装 Android Studio / Gradle（本仓库已验证）

依赖：JDK 17、Android SDK（`platforms;android-34`、`build-tools;34.0.0`）。

```powershell
cd android-ble-lab
.\build_apk.ps1
# 自定义 SDK 路径 / 输出路径：
.\build_apk.ps1 -Sdk "D:\Android\sdk" -Out "D:\UCD2Lab.apk"
```

脚本做的是：`aapt2 compile/link` → `javac` → `d8` → 打包 `classes.dex` → `zipalign` → `apksigner`（首次自动生成 `debug.keystore`）。产物 `UCD2Lab-debug.apk`。

### 方式 B：Android Studio

源码目录是标准布局（`app/src/main/java` + `AndroidManifest.xml` + `res/`），可以：

1. Android Studio 新建 Empty Views Activity 项目，`applicationId = com.insta.ucd2lab`，`minSdk 26`；
2. 用本目录的 `app/src/main/java`、`AndroidManifest.xml`、`res/drawable/ic_launcher.png` 覆盖；
3. 不引入 AndroidX/Compose，直接 Run。

### 文件结构

```text
android-ble-lab/
├─ app/src/main/
│  ├─ AndroidManifest.xml
│  ├─ java/com/insta/ucd2lab/
│  │  ├─ MainActivity.java   界面 + 权限 + 导出分享
│  │  ├─ BleLab.java         扫描/连接/MTU/CCCD/写入队列/通知重组
│  │  ├─ Ucd2.java           帧格式、CRC、protobuf、帧解析、名称表
│  │  ├─ Probe.java          设备选项/摄影选项/命令码自动扫描
│  │  └─ LogBook.java        会话日志、统计、导出文本
│  └─ res/drawable/ic_launcher.png
├─ build_apk.ps1
├─ UCD2Lab-debug.apk
└─ README.md
```

## 7. 已知限制（v1.0）

- 只做**明文 UCD2**；Scheme-3（P-256 + AES-GCM）加密通道未实现（普通遥控/参数读写不需要，只有读 Wi-Fi 密码等敏感项需要）；
- 只走 BLE；没有 Wi-Fi/TCP 6666 通道、没有 ORBIT 广播唤醒；
- 命令码扫描只发空 body，需要参数的指令（如 GPS 上传、跟踪 ROI）不会命中；
- 导出是纯文本，不生成 JSON；需要结构化数据可以用 `tools/ucd2_probe.py` 的 JSONL；
- 界面固定竖屏，未适配平板/横屏。

## 8. 安全提示

- 扫描命令码时相机不要正在录像，避免误触状态改变码；
- 格式化/恢复出厂/关机等 5 个高危码永远不要批量刷；
- 写入类探测前确认存储卡里有可丢弃的测试文件；
- 远程关机（`219`）后只能靠 ORBIT 广播或手动按键开机。
