InstaStickRemote · StickS3 一键烧录

适用 Windows 10 / 11 x64 和 M5Stack StickS3。可离线运行，无需安装 Python、PlatformIO 或编译固件。

1. 解压整个 ZIP 到任意目录，保持 exe、images、runtime 和 SHA256SUMS.txt 在原来的位置。
2. 用 USB 数据线连接 StickS3，关闭占用板子串口的串口监视器等程序。
3. 双击 StickS3Flasher.exe。只有一个 Espressif USB 串口时会自动选中。
4. 确认串口属于 StickS3，点击「烧录」，等待写入和校验完成。期间保持 USB 连接。
5. 烧录完成后如果未自动启动，短按一次 Stick 独立电源键重启。

找不到串口或连接失败时，保持 USB 连接，长按 Stick 独立电源键，等绿灯闪烁后松开。回工具点「刷新串口」，选中后重试。
M5Stack 官方说明 https://docs.m5stack.com/en/core/StickS3

烧录包可用于首次写入。工具会检查 ESP32-S3 和 8 MB 闪存，再写启动组件和应用程序，不执行整片擦除。更新采用本项目布局的固件时保留 NVS 设置。

首次启动默认进入 UCD2 remote。首页长按侧面 B 打开菜单，选 BLE Profile，按正面 A 进入。短按 B 选模式，按 A 保存并重启。Mini HID 是配对和亮屏实验模式。

项目与使用手册 https://github.com/doublemarkpro/InstaStickRemote
