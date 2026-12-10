# InstaStickRemote

用 M5Stack StickS3 的两颗操作键和 135×240 竖屏控制 Insta360 Ace Pro 3。固件通过 `BE80/BE81/BE82` 使用 UCD2 协议，依据相机固件 `v1.0.161` 的实测记录实现。

这是独立的非官方兼容项目。Insta360、Ace Pro 3 和 M5Stack 名称用于标明兼容设备。

## Windows 一键烧录

[下载旧版 StickS3 一键烧录 ZIP](firmware/StickS3-Flasher-Windows-x64-iPhone-OTA.zip)。适用于 Windows 10 / 11 x64，可离线烧录，无需安装 Python、PlatformIO 或编译固件。包内包含支持 iPhone 蓝牙升级的双模式固件和首次烧录所需的启动组件。本文截图中的新版界面请用 [PlatformIO 编译并烧录](#编译和串口)。

1. **解压整个 ZIP**，用 USB 数据线连接 M5Stack StickS3。
2. 双击 `StickS3Flasher.exe`。只有一个 Espressif USB 串口时会自动选中。有多个设备时，选择 StickS3 对应的串口。
3. 点击 **烧录**，等界面提示写入与校验完成。若板子未自动启动，短按一次独立电源键重启。

若找不到串口或无法连接，保持 USB 连接，按住 Stick 的独立电源键，等绿灯闪烁后松开，再在工具里刷新串口。[M5Stack StickS3 下载模式](https://docs.m5stack.com/en/core/StickS3)

工具在写入前核对镜像哈希、ESP32-S3 型号和 8 MB 闪存，依次写入启动器、分区表、OTA 启动数据和应用。刷写本项目分区布局的旧固件时保留 NVS 设置。

## iPhone 蓝牙升级（旧版固件）

先用 [支持 OTA 的旧版 Windows 烧录包](firmware/StickS3-Flasher-Windows-x64-iPhone-OTA.zip) 通过 USB 刷入旧版固件。之后可以在旧版遥控器的 **BLE Profile → iPhone Update** 中启动蓝牙升级，用 iPhone 发送应用镜像，校验通过后按 Stick 正面 A 安装。 [iPhone App、IPA 构建和真机步骤](https://github.com/doublemarkpro/iOSESPUpdater)

## 一次烧录，两种 BLE 模式

烧录 **`m5stack-sticks3`** 后，首次启动进入 **UCD2 remote** 主模式，用于拍摄、参数调节与 ORBIT 关机唤醒。**Mini HID** 是配对与亮屏实验入口，由相机从遥控器菜单主动连入 Stick。

1. 在 UCD2 首页停止拍摄，**长按 B** 打开菜单，再依次进入 **Settings → BLE Mode**。
2. 在 **BLE Mode** 页，**短按 B** 切换选中项，**短按 A** 应用，**长按 B** 返回。带 `Now` 的行是当前模式。
3. 选中另一模式后，Stick 保存选项并重启。下次开机沿用所选模式。要从 Mini HID 切回主模式，在 Mini HID 首页长按 B，再选 **UCD2**。

## 操作

| 界面 | A 短按（正面） | B 短按（侧面） | B 长按约 0.8 秒 |
| --- | --- | --- | --- |
| 拍摄首页 | 拍照、开始拍摄或启动 3 秒自拍 | 在普通拍照和普通录像间切换 | 菜单 |
| 列表和设置 | 确认或应用 | 下一项 | 返回 |
| 连续拍摄中 | 停止拍摄 | — | — |
| 自拍倒计时 | 取消 | — | — |
| 离线 | 有已记忆相机时尝试唤醒，否则直接扫描 | 直接扫描 | 菜单 |
| BLE Mode | 应用选中模式 | 下一种模式 | 返回 |
| Mini HID 首页 | 已绑定并订阅时发送亮屏候选，支持用已记忆目标尝试 ORBIT 唤醒 | 未连接时启动广播 | BLE Mode |

- **Modes** 可选普通录像、普通拍照、PureVideo、FreeFrame、延时摄影、移动延时、循环录影、慢动作、间隔拍照和星空延时。
- **Image** 显示当前模式的拍摄参数。普通录像可以调整清晰变焦、变焦倍率、FOV、Active HDR、防抖等级和色彩。EV 的原始值可通过串口写入。
- **Camera** 包含静音、网格及手动校时。**Info** 显示机型、固件、序列号、相机和 Stick 电量、活跃存储容量。按 A 刷新，全部存储项会输出到串口。
- **Power** 可重新连接或关闭相机。先连上相机并将 **BT wake** 设为 **On**，相机关机后可选择 **Wake** 唤醒并回连。Stick 会记住所连接相机的序列号后缀和 BLE 地址。
- **Settings → Timer** 切换普通拍照的 3 秒自拍。自拍开启时，甩动 Stick 也可触发倒计时。可以在 `include/config.h` 关闭体感触发。
- **Settings → Bright** 用 A 在 `Low`、`Med`、`High`、`Max`、`Min` 间循环。`Min` 是最暗档，亮度会随重启保留。
- **Settings → Color** 位于 **Bright** 和 **BLE Mode** 之间。所选颜色用于主界面图标、菜单图标和扫描／唤醒动画。短按 B 选择 RGB 通道，短按 A 微调，长按 A 快速跳档。选 **Reset** 后按 A 恢复默认蓝色。顶部色块实时预览并显示色号，长按 B 保存并返回。若出现 `Color save failed`，可再次长按 B 重试。

Stick 的独立电源键保留硬件电源功能。空闲 30 秒关闭背光，空闲 5 分钟自动关闭 Stick。

首页上方显示拍摄模式、录像计时或连接状态，中间是 Stick 与相机的电量，底部显示剩余存储或当前连接详情。菜单页一屏显示五项，按键操作见上表。收到已保存文件的证据后，屏幕才会显示 `Saved`。远程开机依次经过预扫描、ORBIT 广播、广播后扫描、蓝牙连接和同步，成功后回到拍摄首页。

开机和手动扫描最多持续 5 秒。已连线的相机意外断开时，界面显示 `Reconnecting`，等 1.5 秒后自动扫描一次。扫描超时后停在 `Offline`，可按 B 再扫描。ORBIT 唤醒包含 1.5 秒预扫描、5 秒广播和最多 15 秒的唤醒后扫描，找到相机即可提前进入连接。

## 运行界面

这些 **135×240** 画面直接由当前固件的 `RemoteUI` 绘图代码渲染。相机连接、电量、存储和计时使用测试值。扫描和 ORBIT 唤醒时，亮线沿图标外侧的圆角矩形边框循环。

| 主菜单 | Settings | 自定义颜色 |
| --- | --- | --- |
| ![主菜单](docs/screens/main-menu.png) | ![设置菜单](docs/screens/ble-profile-menu.png) | ![颜色编辑器](docs/screens/accent-color.png) |

| 选择 Mini HID | Mini HID 广播中 | HID 亮屏准备就绪 |
| --- | --- | --- |
| ![BLE 模式选择](docs/screens/ble-profiles.png) | ![Mini HID 正在广播](docs/screens/mini-advertising.png) | ![Mini HID 已具备亮屏测试条件](docs/screens/mini-subscribed.png) |

在 Mini HID 首页长按 B 后，会回到 [BLE Mode 模式页](docs/screens/mini-return.png)。选择 **UCD2** 并按 A，即可重启回到主模式。

| 拍摄待机 | 录像计时 | 保存确认 | ORBIT 唤醒 | 扫描相机 |
| --- | --- | --- | --- | --- |
| ![拍摄待机与剩余存储](docs/screens/ucd2-home.png) | ![录像计时](docs/screens/ucd2-recording.png) | ![视频保存确认](docs/screens/ucd2-saved.png) | ![ORBIT 广播](docs/screens/ucd2-waking.png) | ![沿图标边框循环的扫描动画](docs/screens/ucd2-scanning.gif) |

## 编译和串口

在项目目录运行 `pio run -e m5stack-sticks3`。烧录可使用 VS Code 的 PlatformIO **Upload** 或 `pio run -e m5stack-sticks3 -t upload`。用 `pio device monitor -b 115200` 打开串口，开启换行后可发送以下指令。

[下载旧版 UCD2 和 Mini HID 应用镜像](firmware/InstaStickRemote-StickS3-iPhone-OTA.bin)。该 `.bin` 可供 iPhone App 选取，也适用于本项目布局的 `0x10000` 应用分区。首次刷入请用 [Windows 一键烧录包](#windows-一键烧录) 或 PlatformIO 烧录命令，写入完整的启动组件和应用。

该镜像已通过 `m5stack-sticks3` 编译和 ESP32-S3 镜像校验。SHA-256 为 `a2f6331f118768a4b4085648616bb438493bb47e43ff54f1e9453e397f42da27`。

| 串口指令 | 操作 |
| --- | --- |
| `info` / `image` | 刷新设备信息 / 读取当前模式的拍摄参数。 |
| `ev <raw>` | 在普通录像模式写入 EV 原始整数，再查询相机读回值。显示步进需对照机身实测。 |
| `clock <UTC秒> <时区偏移秒>` | 设置 Stick 的时间源，然后在 Stick 的 **Camera → Sync time** 发给相机。采用中国标准时间时，偏移量为 `28800`。 |
| `auth` | 查询当前 Stick 标识对应的授权状态。 |
| `secure` | 诊断 Scheme‑3 能力查询、密钥协商和加密读取机型。 |

## 主模式实机核对

1. **操作和排版**。确认正面 A、侧面 B 和长按返回，检查 135×240 屏幕回显的模式、参数与设备信息。
2. **拍摄和落盘**。普通录像期间核对计时与红点。停录后观察等待动效及 `SAVED` 对勾，再核对相册。普通拍照也检查一次。
3. **远程关机与开机回连**。先在相机开启蓝牙唤醒。用 Stick 的 `Power off` 关机，再选 `Wake`。核对广播、扫描、连接、同步以及回连后是否能拍摄。准备一次相机不响应的测试，观察超时是否回到离线页。
4. **模式切换和记忆**。用菜单切换两次，观察重启是否进入所选模式。断电再开机核对模式记忆，切回 UCD2 后检查原来保存的相机能否回连。

## Mini HID 配对与亮屏实验

在 **Settings → BLE Mode** 中选 **Mini HID**。重启后 Stick 广播 **Insta360 Mini Remote** 约 120 秒。在相机的遥控器菜单搜索并连接。未连接时短按 B 可重新发起广播。

串口（115200）分别记录连入、安全请求、加密与绑定、Report Map（`2A4B`）读取和 CCCD。屏幕显示 **BLE BOND / Paired** 和 **WAKE METHOD / HID** 后，让相机自动熄屏，短按正面 A 一次，观察机身屏幕和相册。A 发送标准 HID `System Wake Up` 候选的按下与释放。该报告和 PnP ID 均为实验值，Ace Pro 3 的绑定及亮屏效果待实机验证。

Android Lab 已实测 `3 → 12` 可拍照亮屏并删除测试照，`3 → 6` 两次仍有照片落盘。 [Android Lab 实测记录](https://github.com/doublemarkpro/AcePro3RemoteAndroid/blob/main/docs/FEATURES_AND_PROTOCOL.md#2026-12-08-拍摄亮屏与取消实测)

## 许可与第三方组件

本项目尚未指定项目级的开源许可证。各第三方组件适用其上游许可。

- [M5Unified](https://github.com/m5stack/M5Unified/blob/master/LICENSE) 和 [M5GFX](https://github.com/m5stack/M5GFX/blob/master/LICENSE) 使用 MIT 许可。[NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino/blob/master/LICENSE) 使用 Apache-2.0 许可。
- 旧版 Windows 烧录包附有 Espressif esptool 的许可证、说明和对应源码包。[esptool 说明](tools/sticks3-flasher/esptool-NOTICE.txt)
