# Ace Pro 3 主动连接 StickS3 后，怎样用 A 和 B 控制拍摄

这个独立实验固件叫 **Mini Lab**。相机从蓝牙遥控器菜单发起唯一一条连接，StickS3 始终是 GAP 外设。默认固件和它的 BLE Mode 菜单保持原样。实验版目前通过编译和离线测试，两条控制路径都需要 Ace Pro 3 真机验证。

## 先看两个不同的证据

1. **相机能发现并连上 Stick**。这已由实机反馈确认。旧版 [Mini HID](../../src/mini_hid_probe.cpp) 创建了两个输入报告，只有 Report 2 被追踪和发送。[按键分支](../../src/main.cpp) 中，A 调用 `sendWake()`，B 在已连接时没有短按动作。旧版 `target=other` 也可能是电量订阅，无法单凭这一行认定相机订阅了快门。
2. **相机愿意接收哪种控制**。同级项目 `AcePro3RemoteAndroid/docs/FEATURES_AND_PROTOCOL.md` 中的 1.9 和 1.10 实测记录到 MTU 251，但应用没收到 Report Map 读取或输入订阅。Android 的观察不能代替 Stick 上的实测。BLE 服务枚举由协议栈处理，应用层没有 `onRead` 回调时仍可能发生过服务发现。

[影石兼容表](https://onlinemanual.insta360.com/acepro2/zh-cn/specs/bluetooth) 把 Ace Pro 3 列为支持 Mini Remote、遥控指环，不支持 GPS 防水智能遥控器和 GPS 图传遥控器。[X5 配对观察](https://github.com/arsfabula/Insta360-Remote-CIQ/blob/1e9eaf071afe40eab25897f194ef62993df1ca17/docs/x5-protocol.md#L261-L278) 支持保留 `Insta360 Mini Remote` 和 `1812` 广播，尚未给出原装 Mini 的按键数据。旧 GPS 遥控器的 `CE80` 帧留作对照，只有相机明确查找这个服务或有原装数据支持时才值得优先尝试。

## 编译、试用和恢复

在仓库根目录用 PlatformIO 执行。下面的第二行会把实验版写到 Stick 上。若电脑接有多块开发板，在烧录命令末尾加 `--upload-port` 和实际端口号。

```powershell
pio run -c mini-lab.ini -e mini-lab
pio run -c mini-lab.ini -e mini-lab -t upload
pio device monitor -b 115200
```

当前电脑如未把 pio 加入 PATH，可以在 PowerShell 用 `& "$HOME\.platformio\penv\Scripts\pio.exe"` 替换命令开头的 `pio`。应用镜像在 `.pio/mini-lab-build/mini-lab/firmware.bin`。它只包含应用，首次烧录请用上面的 upload 命令。

实验版开机直接进入 Mini Lab，没有主模式菜单。退出串口监视器后执行 `pio run -e m5stack-sticks3 -t upload` 即可恢复原项目。实验版不改 `stick-ui/profile` 或已保存的 UCD2 相机目标，蓝牙栈仍会正常保存配对记录。

## 一次连接验证两条路径

先用普通拍照模式，镜头对准可拍摄的测试场景。断开手机 App 和其他遥控器。先开串口，再在 Ace Pro 3 的蓝牙遥控器菜单连接 **Insta360 Mini Remote**。等待 10 到 20 秒。若旧记录反复导致配对失败，可在相机上只移除这条测试遥控器记录，再搜索。串口发 `?` 可查看当前状态。

### 1. 相机订阅 Stick 的输入报告

| 屏幕 | 操作与预期 |
| --- | --- |
| `Connected` | 仅表示链路成立。检查下面的 `Secure bond`、`R1 shutter`、`R2 wake`。 |
| `Try R1` | 已绑定、已加密、Report 1 已订阅。短按 A 一次，观察机身和相册。 |
| `R1 sent` | 按下与释放已提交。确认 A 单击确实生效后，再在空闲时短按 B 测双击。 |
| `No R1` 或 `Need secure bond` | 当前不能发快门。保留串口记录，直接试下面的同连接 BE80。 |

本实验按 [USB HID Usage Tables 第 35 章](https://www.usb.org/sites/default/files/hut1_5.pdf#page=427) 测试标准 Camera Shutter `90/21`。[HOGP §4.8](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/HOGP_v1.0/out/en/index-en.html) 用 Report Reference `2908` 区分两个 `2A4D`。Report 1 由 `01 01` 标识，通知数据只发 `01`，约 80 ms 后发 `00`。Report 2 的 `02 01` 对应原来的 System Wake Up 候选。

**B 是双击假设。** 第一次需要先试过 A。B 发送两组按下与释放，两次按下间隔约 200 ms。相机可能切模式、拍两张照片、快速启停录像或没有反应。HID 路径不知道相机当前状态，录像中先别测 B。长按均按住至少 0.8 秒再松开。长按 A 保留原来的亮屏实验，离线且有已记忆目标时才尝试 ORBIT，测试拍照时用短按。

### 2. Stick 在同一条连接上访问相机服务

保持相机连入，**长按 B 后松开**。这一操作只做服务发现、订阅和查询，不触发拍摄。即使 `R1 shutter` 没有订阅，也能独立验证这一条路。

[蓝牙核心规范 Vol 3 Part G §2.2、§2.4](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/Core-61/out/en/host/generic-attribute-profile--gatt-.html) 允许一个设备同时承担 GATT 客户端和服务端。GAP 的连接方向不限制这两种角色。能否在外设连接上访问相机的 `BE80`，取决于相机固件。

1. [peer.cpp](peer.cpp) 在相机连入的原始连接句柄上调用 `ble_gattc_disc_all_svcs`。不启动扫描，不调用 `NimBLEClient::connect`，不建立第二条连接。
2. 找到 `BE80` 后检查 `BE81` 可带响应写、`BE82` 可通知。只在 `BE82` 所属的描述符范围找 `2902` 并写 `01 00`。通过同一连接的 GAP 通知事件接收数据。
3. [controls.cpp](controls.cpp) 复用 [UCD2 帧、校验和分包重组](../../src/ucd2.cpp) 及 [拍摄模式表](../../include/camera_modes.h)。先查 `8 / 48` 确认机型，再查 `8 / 40、41` 和 `15`。显示 `Photo` 或 `Video` 后才开始测试。
4. 每次按键先重读模式与状态。普通拍照下 A 发 `3`，普通录像下 A 发 `4` 开始或 `5` 停止。空闲时 B 用 `7 / 40=0` 或 `7 / 41=0` 切换模式，再读回。其他模式请先用机身切回普通拍照或录像。协议细节见 [Ace Pro 3 v1.0.161 记录](../../INSTA360_ACE_PRO_3_BLE_UCD2_PROTOCOL.md)。
5. `Photo ACK` 仅代表收到了对应的成功响应。检查相册新增照片，或核对录像计时和保存结果。超时不重发。探测失败后长按 B 可手动回到 HID，重试 BE80 需重新连接。两条路径不会同时提交同一次按键。

## 哪几行日志最有价值

| 现象 | 可得结论和下一步 |
| --- | --- |
| `[ATT<-] find_type_value ... type=2800 uuid=...` | 相机按 UUID 查找主服务。保存完整 UUID，尤其关注 `1812` 以外的服务。 |
| `read_group_type ... uuid=0x2800`、`read_type ... uuid=0x2803`、`find_info` | 依次对应主服务、特征声明和属性信息等查询。只有枚举不能推断相机希望看到哪个缺失服务。 |
| `[LAB] encryption rc=...`、`[MINI-HID] Security state ...` | 检查加密与绑定。单有 MTU 或安全请求提交成功均不足以证明已配对。 |
| `[LAB] R1 shutter notify=1`、`R1 value=01/00 notify rc=0` | 有快门订阅且本地提交成功。如果仍没动作，优先对照原装 Mini 的 GATT 表、Report Map、Report Reference 和单击数据，确认是否有私有特征或握手。 |
| `[BE80] peer service ...`、`No BE80` | 成功枚举但未发现该服务。本次连接不能复用此路径。`Discovery err` 或超时只说明发现过程失败。 |
| `BE82 subscribed` 后有 `RX code=200` 和 `Photo` / `Video` | 同连接 UCD2 的查询已通，接下来验证拍摄效果。若只见订阅后超时，需区分心跳与匹配消息 ID 的业务响应。 |

回传时保留从相机点连接到按 A、长按 B 后约 10 秒的 `[MINI-HID]`、`[ATT<-]`、`[LAB]`、`[BE80]` 行，并说明相机固件版本、机身反应和实际文件数。可遮住设备地址及序列号。[att_trace.cpp](att_trace.cpp) 仅记录选定的 ATT 请求元数据，不记录写入内容，也不修改请求或权限。

## 离线测试

仓库根目录下用 C++11 编译器运行 [按键与协议测试](tests/controls_test.cpp)。这组测试不依赖 BLE 硬件。

```powershell
g++ -std=c++11 -Iinclude -Iexperiments/mini_lab experiments/mini_lab/tests/controls_test.cpp experiments/mini_lab/controls.cpp src/ucd2.cpp -o controls_test.exe
.\controls_test.exe
```
