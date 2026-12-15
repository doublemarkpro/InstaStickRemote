# InstaStickRemote

用 **M5Stack StickS3** 给 **Insta360 Ace Pro 3** 做一个带屏的蓝牙遥控器。把相机架到够不着的位置，按一下正面蓝键开录，低头看 Stick 上的计时就知道有没有录上。日常使用只需要 Stick 和相机。

实测设备为 StickS3 和 Ace Pro 3（相机固件 `v1.0.161`）。这是独立的非官方兼容项目。135 × 240 竖屏显示拍摄状态，不传输取景画面。

> **想体验这两种模式，请用 [PlatformIO 编译当前源码](#编译和串口)。** 仓库里的 Windows 烧录包和 iPhone OTA 镜像是旧版，未包含本页介绍的最新 Mini 操作和回连优化。

## 一次烧录，两种 BLE 模式

**想调参数，选 UCD2。想单手拍摄、切模式和打标，选 Mini HID。** 二者都在 `m5stack-sticks3` 日常版固件里，不用另刷 Mini Lab。

| 常用操作 | UCD2 · 相机控制 | Mini HID · 遥控器模拟 |
| --- | --- | --- |
| 谁连接谁 | Stick 扫描并连接相机 | 相机搜索并连接 Stick |
| 拍照、开始或停止录像 | 首页短按 A | 首页单击 A |
| 切换拍摄模式 | 空闲时短按 B 切普通拍照／录像，也可进 `Modes` | 空闲时双击 A，按相机的遥控器模式列表前进一项 |
| 录像中打标 | 无此快捷键 | 双击 A，录像继续 |
| 调画面参数 | `Image` 里调变焦、视场角、防抖等 | 在相机上调整 |
| 关机 | 空闲时长按 A 约 0.8 秒，再按 A 确认 | 空闲时长按 A 约 2 秒 |
| 唤醒已记忆的相机 | 亮屏且离线时短按 A | 等 `Standby` 或断开后长按 A 约 2 秒 |
| 相机电量和剩余空间 | 连接时读取，进入 `Info` 或在该页按 A 刷新 | 启动或 ORBIT 唤醒时读取，连接中不轮询 |
| 打开设置 | 长按 B → `Settings` | 长按 B 直接打开 `Settings` |

### 第一次配对

1. **先用 UCD2 记住相机。** 打开相机，停在拍摄预览页。全新 Stick 默认进入 UCD2 并自动扫描。若显示 `Offline`，亮屏后短按侧键 B 重新扫描。等首页显示拍摄模式，进入 `Info` 核对机型。
2. **需要遥控开机时，先打开蓝牙唤醒。** 在 UCD2 首页长按 B，进入 `Power → BT wake`，确认显示 `On`。Stick 会记住这台相机的蓝牙地址和序列号后六位。
3. **切到 Mini HID。** 停止拍摄并等保存完成。长按 B → `Settings → BLE Mode`，短按 B 选 `Mini HID`，短按 A 确认。Stick 会重启。
4. **让相机连接遥控器。** 在相机的「蓝牙遥控器」菜单选择 **Insta360 Mini Remote**。回到拍摄预览，等 Stick 显示 `Ready` 或 `MINI HID READY` 下的拍摄模式。首次配对若只显示 `Ready`，可以在相机触屏切一次模式让 Stick 更新。

### 切回 UCD2

在 Mini 首页长按 B → `BLE Mode → UCD2`，按 A 确认。菜单中 **短按 B 选下一项、短按 A 确认、长按 B 返回**，`Now` 标识当前模式。

切换时 Stick 会保存选择，停止旧模式的扫描或广播，主动断开蓝牙并等待释放，最长等 2 秒再重启。这个上限仅指释放旧连接的时间，新模式还需要扫描和同步。重启后沿用上次的选择。

如果已保存的相机还与 Mini 配对，UCD2 启动时会尝试使用单独的本机蓝牙地址。原有 Mini 配对和相机记录都会保留。

## UCD2 相机控制

Stick 主动连接相机的 `BE80` 服务，通过 `BE81` 发指令、`BE82` 收回复。适合在架好机位后调整画面、检查存储和控制拍摄。

### 操作

| 界面 | 正面 A | 侧键 B |
| --- | --- | --- |
| 首页，已连接且空闲 | 短按快门，长按约 0.8 秒打开关机确认 | 短按切换普通拍照和录像，长按约 0.8 秒打开菜单 |
| `Power off?` | 确认关闭相机 | 取消 |
| 连续拍摄中 | 短按停止 | 等待拍摄结束 |
| 3 秒自拍倒计时 | 短按取消 | 等待倒计时结束 |
| 离线且亮屏 | 已保存相机时尝试唤醒，否则扫描 | 短按扫描，长按打开菜单 |

UCD2 熄屏时，第一次短按 A 或 B 只点亮屏幕。想让相机开机，先点亮 Stick，再在离线首页短按 A。

- **Modes** 可选普通录像、普通拍照、PureVideo、FreeFrame、延时摄影、移动延时、循环录影、慢动作、间隔拍照和星空延时。
- **Image** 显示当前模式的拍摄参数。普通录像可以调整清晰变焦、变焦倍率、FOV、Active HDR、防抖等级和色彩。EV 的原始值可通过串口写入。
- **Camera** 包含静音、网格及手动校时。**Info** 显示机型、固件、序列号、相机和 Stick 电量、活跃存储容量。按 A 刷新，全部存储项会输出到串口。
- **Power** 可重新连接或关闭相机。先连上相机并将 **BT wake** 设为 **On**，相机关机后可选择 **Wake** 唤醒并回连。Stick 会记住所连接相机的序列号后缀和 BLE 地址。
- **Settings → Timer** 仅在 UCD2 下显示，用于切换普通拍照的 3 秒自拍。自拍开启时，甩动 Stick 也可触发倒计时。可以在 `include/config.h` 关闭体感触发。

例如，普通录像模式下先保持空闲，长按 B → `Image → Zoom`，选择 `1.0x`、`1.5x` 或 `2.0x`，按 A 应用。回到首页后再开录。参数可用性以相机当前模式为准。

首页上方显示模式、录像计时或连接状态，下方显示电量和当前存储介质的剩余空间。UCD2 收到相机的文件保存回报后才会显示 `Saved`。

### 连接与自动重试

UCD2 开机和手动扫描每次最多持续 5 秒。已保存的相机连接失败、初始同步超时或意外掉线时，界面显示 `Reconnecting` 和尝试次数。Stick 在 1.5 秒和 3 秒后分别尝试重新扫描，最多重试两次，每次都要等旧连接释放。重试只进行扫描、连接和状态读取，不重发快门、写入设置或关机命令。重试结束仍未连接时，可在 `Offline` 页面短按 B 再扫描。

ORBIT 唤醒包含 1.5 秒预扫描、5 秒广播和最多 15 秒的唤醒后扫描，找到相机即可提前进入连接。自动重试不会再次广播 ORBIT。

## Mini HID 遥控拍摄

Stick 模拟 Mini Remote，由相机主动连入。拍摄操作走 `CE80` 私有服务，`CE81` 接收相机状态，`CE82` 发送按键事件。看到 `Paired` 说明蓝牙已经绑定，还要等遥控通道就绪才能拍摄。

| 正面 A | Ready 时的操作 |
| --- | --- |
| 单击 | 录像模式下开始或停止录像，拍照模式下拍照。等待 320 毫秒排除双击后，只发一次当前模式快门。 |
| 双击 | 在第一次松开后 320 毫秒内再次按下。录像时只发一次标记事件。空闲时按相机设置的模式顺序前进一项。看到 Switching 后等相机确认，再按快门。 |
| 长按 2 秒 | 显示 Powering off 后可松开。最多再发送约 2 秒持续按住电源键的信号。控制对象为相机，Stick 保持开机。 |

**关机和唤醒分两次长按。** 先停录并等相机保存完成。长按 A 约 2 秒，看到 `Powering off` 后松手。等相机关机、Stick 显示 `Standby` 或 `Advertising`，再长按 A 约 2 秒。等待相机启动并连回，期间不用反复按键。Mini 首页熄屏时 A 键手势仍然有效。

**只想在录像和拍照间切换？** 在相机的遥控器模式列表里只保留这两项。保留 FreeFrame 时，双击也会按相机设置的顺序轮到它。双击后菜单出现属于正常现象，等 `Switching` 消失再按快门。若显示 `No mode reply`，请先核对机身当前模式。

### 屏幕上哪些数据会更新

- **拍摄模式**　相机触屏切换也能更新 Stick。已实测 `Video`、`Photo` 和 `FreeFrame`。未收到模式值时显示 `Ready`。
- **录像计时**　相机确认开录后，Stick 显示红色 `RECORDING` 和分秒计时。满一小时后显示时、分、秒。录像中双击 A，收到标记回报后会短暂显示 `Marked`，计时继续。保存或断线时结束计时。
- **电量与剩余空间**　`STICK` 是遥控器电量。相机的 `CAM LINK`、`SD AT LINK` 或 `INTERNAL AT LINK` 是本次连接前的读数。拍照、停录后这些数值不会立即变化。需要最新容量时可切回 UCD2 打开 `Info`。

### 常见问题

| 现象 | 处理方法 |
| --- | --- |
| Mini 显示 `Advertising` | 等相机回连。若仍未连接，在相机「蓝牙遥控器」中选择 Insta360 Mini Remote。离线时可短按 B 启动广播。 |
| 相机显示已连接，Stick 停在 `Reconnect` | 在相机菜单断开遥控器，再重新搜索并连接。无需先删除配对。 |
| 相机电量显示 `--`，底部只显示按键提示 | 本次没有读到相机数据。先确认 UCD2 连过这台相机，并已完成 Mini 配对。下次启动 Stick 或 ORBIT 唤醒时会再次读取。 |
| 无法从关机状态唤醒 | 确认已在 UCD2 中记住同一台相机且 `BT wake` 为 `On`。相机完全关机后再执行唤醒。 |

## 屏幕与按键设置

- **Settings → Screen** 控制亮屏时间。短按 A 循环切换，立即保存。Mini HID 和 UCD2 共用亮屏、亮度与颜色设置。
- **Settings → Bright** 用 A 在 `Low`、`Med`、`High`、`Max`、`Min` 间循环。`Min` 是最暗档，亮度会随重启保留。
- **Settings → Color** 位于 **Bright** 和 **BLE Mode** 之间。所选颜色用于主界面图标、菜单图标和加载动画。短按 B 选择 RGB 通道，短按 A 微调，长按 A 快速跳档。选 **Reset** 后按 A 恢复默认蓝色。顶部色块实时预览并显示色号，长按 B 保存并返回。若出现 `Color save failed`，可再次长按 B 重试。

| Screen 选项 | 待机行为 |
| --- | --- |
| Linked（默认） | 相机连接就绪时常亮。未连接或相机进入 Standby 后，空闲 30 秒熄屏。 |
| Always | 即使离线也一直亮屏，并关闭 Stick 的自动关机。耗电较多，仍可使用独立电源键关机。 |
| 15s、30s、1m、2m | 空闲达到所选时长后关闭背光，蓝牙继续工作。 |

拍摄或同步期间保持亮屏。离线空闲 5 分钟后 Stick 自动关机，Always 除外。使用定时熄屏时，UCD2 保留原有的 5 分钟空闲关机。Mini HID 保持蓝牙连接时不会自动关机，方便在 Standby 下长按 A 唤醒相机。

## 运行界面

这些 **135×240** 画面由 `RemoteUI` 绘图代码渲染。相机连接、电量、存储和计时使用测试值。Mini HID 和 UCD2 共用圆角矩形加载动画。连接、同步或切换模式时，亮线沿图标边框移动，拍摄就绪后停止。

| 主菜单 | Settings | 自定义颜色 |
| --- | --- | --- |
| ![主菜单](docs/screens/main-menu.png) | ![设置菜单](docs/screens/ble-profile-menu.png) | ![颜色编辑器](docs/screens/accent-color.png) |

| 选择 Mini HID | Mini HID 广播中 | 切换拍摄模式 | 拍照就绪 |
| --- | --- | --- | --- |
| ![BLE 模式选择](docs/screens/ble-profiles.png) | ![Mini HID 正在广播](docs/screens/mini-advertising.png) | ![Mini HID 切换模式时的加载动画](docs/screens/mini-switching.gif) | ![Mini HID 拍照就绪](docs/screens/mini-subscribed.png) |

| 拍摄待机 | 录像计时 | 保存确认 | ORBIT 唤醒 | 扫描相机 |
| --- | --- | --- | --- | --- |
| ![拍摄待机与剩余存储](docs/screens/ucd2-home.png) | ![录像计时](docs/screens/ucd2-recording.png) | ![视频保存确认](docs/screens/ucd2-saved.png) | ![ORBIT 广播](docs/screens/ucd2-waking.png) | ![沿图标边框循环的扫描动画](docs/screens/ucd2-scanning.gif) |

## 编译和串口

在项目根目录用 PlatformIO 编译日常版。下面的上传命令以 Windows 的 `COM10` 为例，请换成 Stick 的实际串口。

```powershell
pio run -e m5stack-sticks3
pio run -e m5stack-sticks3 -t upload --upload-port COM10
pio device monitor -p COM10 -b 115200
```

发送指令时加换行。`?` 可在两种模式下查看状态，其他指令在 UCD2 下使用。

| 串口指令 | 操作 |
| --- | --- |
| `?` | 查看当前模式和连接状态。UCD2 还会输出重试次数，Mini 会输出订阅、模式、连接时读数和录像秒数。 |
| `profile mini` | 在 UCD2 首页空闲时切换至 Mini HID，保存并重启。 |
| `info` / `image` | 刷新设备信息 / 读取当前模式的拍摄参数。 |
| `ev <raw>` | 在普通录像模式写入 EV 原始整数，再查询相机读回值。显示步进需对照机身实测。 |
| `clock <UTC秒> <时区偏移秒>` | 设置 Stick 的时间源，然后在 Stick 的 **Camera → Clock** 发给相机。采用中国标准时间时，偏移量为 `28800`。 |
| `auth` | 查询当前 Stick 标识对应的授权状态。 |
| `secure` | 诊断 Scheme‑3 能力查询、密钥协商和加密读取机型。 |

<details>
<summary>Mini HID 协议与实测细节</summary>

**自动同步**　如果同一台相机已在 UCD2 保存且已与 Mini 配对，Stick 启动或发出 ORBIT 唤醒广播后会显示 Syncing。此时 Stick 使用临时蓝牙地址短暂连接相机，发送 UCD2 `GET_OPTIONS 40/41/11/20`，一起读取拍摄模式、电量和当前存储介质的容量。若首次请求发出 1.35 秒后仍未收到回复，Stick 会在原来的 2.8 秒等待期内补查一次。读完恢复 Mini 的原地址和广播，沿用现有配对。只有同一台相机在 10 秒内回连时才会使用这次读数，数据不写入闪存。同步期间请等 Mini 回连后再按快门。

- 连接时要求 CE82 已订阅，并且本次连接有主动订阅写入或收到 CE81 的 `0x07` 帧。仅恢复缓存的订阅不会触发 Ready。M21 扫描响应会包含已记忆相机序列号的后六位，没有有效目标时省略厂商字段。
- CE81 `0x52` 的 `00`、`0B`、`08` 分别对应 Video、Photo、FreeFrame。Stick 双击 A 打开菜单，约 480 毫秒后只前进一格，这台相机约 4 秒后自动确认。收到相机反馈、断线或新的按键操作会取消待发送的动作。
- 录像中相机重复发送 CE81 `0x55` 状态和 `0x63` 时长。Stick 按 12 字节载荷的小端格式读取前两个 32 位字段，只采用阶段 2 的已录秒数。未收到时长时，从首次确认录像开始在本地计时。

日常版沿用了 [Mini Lab](experiments/mini_lab/README.md) 的 CE80 服务和[公开的遥控按键帧结构](https://github.com/TheAngryRaven/insta360-ble-gps-spec#4-button-events-remote--camera-ce82)。Ace Pro 3 实测，末尾 `02 00` 是快门，`01 00` 同样触发快门。改用 `02 01` 后空闲时出现模式选择页，录像中则收到 `A7` 反馈且录制继续。录像过程观察到 `55` 载荷以 `00 01`、`00 02`、`00 04`、`00 00` 顺序变化。关机后收到 `56 13`，蓝牙仍连接，第二次长按已实测可唤醒并回连。以上记录来自本机验证，其他机型可能有差异。

Android Lab 已实测 `3 → 12` 可拍照亮屏并删除测试照，`3 → 6` 两次仍有照片落盘。 [Android Lab 实测记录](https://github.com/doublemarkpro/AcePro3RemoteAndroid/blob/main/docs/FEATURES_AND_PROTOCOL.md#2026-12-08-拍摄亮屏与取消实测)

</details>

<details>
<summary>实机验证清单</summary>

1. **操作和排版**。确认正面 A、侧面 B 和长按返回，检查 135×240 屏幕回显的模式、参数与设备信息。
2. **拍摄和落盘**。普通录像期间核对计时与红点。停录后观察等待动效及 `Saved` 对勾，再核对相册。普通拍照也检查一次。
3. **远程关机与开机回连**。先在相机开启蓝牙唤醒。用 Stick 的 `Power off` 关机，再选 `Wake`。核对广播、扫描、连接、同步以及回连后是否能拍摄。准备一次相机不响应的测试，观察超时是否回到离线页。
4. **模式切换和记忆**。用菜单切换两次，观察重启是否进入所选模式。断电再开机核对模式记忆，切回 UCD2 后检查原来保存的相机能否回连。
5. **双向切换**。从 UCD2 切到 Mini HID，等 Ready 后切回 UCD2。串口应先出现 `release=done`，随后进入新模式。若连接超时，检查 UCD2 的 `retry 1/2`、`retry 2/2` 和最终连接状态。

</details>

## Windows 一键烧录

[下载旧版 StickS3 一键烧录 ZIP](firmware/StickS3-Flasher-Windows-x64-iPhone-OTA.zip)。适用于 Windows 10 / 11 x64，可离线烧录，无需安装 Python、PlatformIO 或编译固件。包内包含支持 iPhone 蓝牙升级的双模式固件和首次烧录所需的启动组件。如需当前日常版，请用 [PlatformIO 编译并烧录](#编译和串口)。

1. **解压整个 ZIP**，用 USB 数据线连接 M5Stack StickS3。
2. 双击 `StickS3Flasher.exe`。只有一个 Espressif USB 串口时会自动选中。有多个设备时，选择 StickS3 对应的串口。
3. 点击 **烧录**，等界面提示写入与校验完成。若板子未自动启动，短按一次独立电源键重启。

若找不到串口或无法连接，保持 USB 连接，按住 Stick 的独立电源键，等绿灯闪烁后松开，再在工具里刷新串口。[M5Stack StickS3 下载模式](https://docs.m5stack.com/en/core/StickS3)

工具在写入前核对镜像哈希、ESP32-S3 型号和 8 MB 闪存，依次写入启动器、分区表、OTA 启动数据和应用。刷写本项目分区布局的旧固件时保留 NVS 设置。

## iPhone 蓝牙升级（旧版固件）

先用 [支持 OTA 的旧版 Windows 烧录包](firmware/StickS3-Flasher-Windows-x64-iPhone-OTA.zip) 通过 USB 刷入旧版固件。之后可以在旧版遥控器的 **BLE Profile → iPhone Update** 中启动蓝牙升级，用 iPhone 发送应用镜像，校验通过后按 Stick 正面 A 安装。 [iPhone App、IPA 构建和真机步骤](https://github.com/doublemarkpro/iOSESPUpdater)

[下载旧版 UCD2 和 Mini HID 应用镜像](firmware/InstaStickRemote-StickS3-iPhone-OTA.bin)。该 `.bin` 可供 iPhone App 选取，也适用于本项目布局的 `0x10000` 应用分区。首次刷入请用 [Windows 一键烧录包](#windows-一键烧录) 或 PlatformIO 烧录命令，写入完整的启动组件和应用。

该镜像已通过 `m5stack-sticks3` 编译和 ESP32-S3 镜像校验。SHA-256 为 `a2f6331f118768a4b4085648616bb438493bb47e43ff54f1e9453e397f42da27`。

## 许可与第三方组件

本项目尚未指定项目级的开源许可证。各第三方组件适用其上游许可。

- [M5Unified](https://github.com/m5stack/M5Unified/blob/master/LICENSE) 和 [M5GFX](https://github.com/m5stack/M5GFX/blob/master/LICENSE) 使用 MIT 许可。[NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino/blob/master/LICENSE) 使用 Apache-2.0 许可。
- 旧版 Windows 烧录包附有 Espressif esptool 的许可证、说明和对应源码包。[esptool 说明](tools/sticks3-flasher/esptool-NOTICE.txt)
