# InstaStickRemote (M5Stack StickS3)

基于 **M5Stack StickS3 (ESP32-S3-PICO-1-N8R8)** 的 Insta360 Ace Pro 3 迷你蓝牙遥控器固件（PlatformIO + `M5Unified` + `NimBLE-Arduino`），完整还原 135×240 竖屏彩屏 UI 与低功耗策略。

## 按键与交互说明
- **单击正面蓝键 (`BtnA`)**：执行快门（录像启停 / 立即拍照 / 启动 3 秒倒计时自拍）
- **双击正面蓝键 (`BtnA`)** 或 **单击侧键 (`BtnB`)**：循环切换模式（`VIDEO` 录像 → `PHOTO` 拍照 → `TIMER` 3 秒定时自拍）
- **长按正面蓝键 1.5s**：进入低功耗关机/休眠（再次按开机键唤醒）
- **长按侧键 1.2s**：手动重新扫描并连接相机
- **甩动自拍杆（IMU 体感，可在 `config.h` 开关）**：自动触发 3 秒定时自拍

## 低功耗策略
- **15 秒无操作自动熄屏**（录像中不熄屏）：关闭 LCD 背光省电，但保持 BLE 蓝牙长连接，按快门 0.1 秒瞬间响应并亮屏。
- **5 分钟无操作自动关机**：避免放包里漏电。

## 编译与烧录（VS Code + PlatformIO）
1. 用 VS Code 打开 `D:\ESP32Projects\InstaStickRemote`（安装 **PlatformIO IDE** 插件）。
2. 用 Type-C 数据线将 **M5Stack StickS3** 连上电脑。
3. 点击底部状态栏的 **Upload (→)** 即可自动拉取 `M5Unified` 和 `NimBLE-Arduino` 依赖并烧录。
4. 点击 **Serial Monitor**（115200 波特率）可实时查看 BLE 扫描、连接与收发回包日志。

## 参数微调（`include/config.h`）
回家用 iOS 版 `Insta360BLELab` 实测完 Ace Pro 3 后，如需调整：
- `INSTA_WRITE_WITH_RESPONSE`：默认 `true`；若实测需要 `Write Without Response`，改为 `false` 即可。
- `ENABLE_SHAKE_TRIGGER`：设为 `false` 可关闭甩动自拍功能（跑步防误触）。
- `SCREEN_OFF_TIMEOUT_MS` / `AUTO_SLEEP_TIMEOUT_MS`：按习惯调整自动熄屏和关机时长。
