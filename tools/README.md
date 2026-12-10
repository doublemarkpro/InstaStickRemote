# UCD2 探测工具（ucd2_probe.py）

`tools/ucd2_probe.py` 是配合 `INSTA360_ACE_PRO_3_BLE_UCD2_PROTOCOL.md` 使用的单文件工具：

- **离线**：把 Android “Insta360 UCD2 Lab” 日志按真正的 UCD2 帧重新解码；按协议手册生成/校验任意指令帧（不需要装任何依赖）。
- **在线**：通过 BLE 连接相机（需要 `bleak`），批量扫描 **设备选项 / 摄影选项 / 命令码**，被动收集事件，或者直接发一条自定义帧。

> 工具只做两件事：发帧、解析回包。它不会替你判断“200 是否代表执行成功”——以回包 protobuf 的 `field 1`、事件推送和相机屏幕/文件为准。
>
> 没有电脑时，可以用同仓库的 Android 版 `UCD2 Lab`（[android-ble-lab/](../android-ble-lab/README.md)）完成同样的扫描，并一键导出日志。

## 安装

```powershell
python -m pip install bleak       # 只有在线模式需要；离线解码不需要
```

Windows 自带 BLE 支持，无需 Zadig / WinUSB。

## 一、离线：先把你贴的日志解对

```powershell
python tools/ucd2_probe.py decode tools/samples/lab-log-2026-12-07.txt
python tools/ucd2_probe.py decode <你的日志>.txt -v
```

它会指出：

- 每条 TX 到底是 UCD2 还是老的 16 字节 Header16；
- RX 里到底有几条真正被相机理解的帧；
- 心跳序号是否连续、是否有缺帧（Notify 重组是否健康）；
- Lab UI 里 `Len=843334485` / `Code=0x36` 这类列其实是按老协议解析出来的假值。

生成任意帧（可直接粘到 Lab 的 HEX 输入框）：

```powershell
# GET_OPTIONS [40,41]
python tools/ucd2_probe.py build --code 8 --body "08 28 08 29"

# 拍照（自动算 checksum；seq/mid 随便填）
python tools/ucd2_probe.py build --code 3
```

## 二、在线：连接相机

默认按相机服务或可识别的广播名查找。可用 `--name ABC123` 指定广播名（请换成自己的相机后缀），或用 `--address AA:BB:CC:DD:EE:FF` 指定地址。所有命令都支持
`--log-dir`（默认 `logs/`，JSONL，每帧一行）、`--timeout`（默认 1.5 s）、`--delay`（默认 60 ms）、`-v`。

### 1. 先看 GATT 表（0 风险）

```powershell
python tools/ucd2_probe.py gatt --read
```

会打印所有 service / characteristic / 属性，并读取每个可读通道（`BE83` 等）。
用于回答“`BE84/86` 有没有别的用途”“有没有 180A/180F 标准服务”。

### 2. 一键侦察（推荐先跑这个，约 1~2 分钟）

```powershell
python tools/ucd2_probe.py recon --events 15
```

依次输出：

1. 机型 / 固件 / 序列号 / 电量 / 存储；
2. **设备选项支持图**（发 `GET_OPTIONS 0..195`，按 `field 1` 回显判定相机支持哪些）；
3. **摄影选项支持图**（`code 10`，mode 6/7，`0..112`）；
4. 15 秒被动事件（`8195` 电量、`8198` 存储、`8208` 拍摄状态……）。

### 3. 只读扫描（安全，收益最高）

```powershell
# 设备选项 0..195，每 12 个一批
python tools/ucd2_probe.py sweep-options --start 0 --end 195

# 摄影选项：逐个 function_mode 扫，支持哪些类型一目了然
python tools/ucd2_probe.py sweep-photo --modes 6,7,11,12,17,21,27 --batch 24
```

`field 1` 里出现的编号 = 相机认可并返回的选项号；没出现的 = 该固件/该 mode 不支持。
`field 2` 是选项值（工具会按 protobuf 树打印）。

### 4. 命令码扫描（有副作用，默认跳过危险码）

```powershell
python tools/ucd2_probe.py sweep-codes --start 0 --end 260
```

- 默认跳过 `DANGEROUS_CODES` 里的 39 个状态改变指令（拍照、录像、关机、格式化、加解密、授权等）；
- 想测某个被跳过的码：`--include 51 52`（例如测 HDR 启停）；
- 判读标准：
  - `200` + **非空 body** → 有真实语义，**值得跟进**；
  - `200` + 空 body → 大概率是“礼貌性 200”，不等于支持；
  - `500` → 固件明确拒绝；
  - 超时 → 无此指令或需要参数；
  - 附带 `8xxx` 事件 → 说明确实触发了某个子系统。

### 5. 事件收集（0 风险）

```powershell
python tools/ucd2_probe.py listen --seconds 300
```

这 5 分钟里请手动操作相机（录像、拍照、切模式、插拔卡、调亮度、录到发热），
工具会按 code 汇总所有 `8xxx` 通知。新事件码通常意味着新的可显示状态。

### 6. 写入验证

```powershell
# 设备选项：LED/蜂鸣/静音/网格/语言/自动关机……
python tools/ucd2_probe.py set-opt --opt 120 --value 1

# 摄影选项：EV=+6（sint32 zigzag；先读回 f7 基线再小步加减）
python tools/ucd2_probe.py set-photo --opt 7 --kind sint --value 6 --mode 7

# 摄影选项：ISO=160（ExposureOptions: program=1 ISO_PRIORITY, iso=160）
python tools/ucd2_probe.py set-photo --opt 21 --kind bytes --hex "08 01 10 A0 01" --mode 7

# 摄影选项：快门 1/50（program=2 SHUTTER_PRIORITY, shutter=0.02s double）
python tools/ucd2_probe.py set-photo --opt 21 --kind bytes --hex "08 02 19 7B 14 AE 47 E1 7A 94 3F" --mode 7

# 摄影选项：变焦 2x（double，wire type 1）
python tools/ucd2_probe.py set-photo --opt 53 --kind double --value 2.0 --mode 7
```

`set-photo` 会打印相机回包的 `field 1`（`success_types`）并明确告诉你
“camera accepted / rejected”。**以 field 1 为准，不要只看 200。**

### 7. 原始帧

```powershell
python tools/ucd2_probe.py raw "55 43 44 32 01 0C 04 01 0D 00 00 00 08 00 02 01 00 00 80 00 00 08 28 08 29 DA 0D 88 78" --wait 3
```

适合验证从网上/其他机型抄来的帧。

## 三、输出文件

- `logs/ucd2_session_*.jsonl`：每行一帧，含方向、code、mid、原始 hex、protobuf 摘要；
- 控制台输出建议直接重定向保存：`python tools/ucd2_probe.py recon *> logs/recon.txt`。

`logs/` 已加入 `.gitignore`。

## 四、安全边界

1. **不要**在没有监督的情况下跑 `--include 24/32/57/134/219/232`（格式化、重启、恢复出厂、关机）。
2. 扫描期间相机不要正在录像；写入类探测前先确认存储卡里有可丢弃的测试文件。
3. 出现断连不要慌：重连后再跑；`sweep-codes` 会记录每条的超时，重跑会重复发码，属于正常现象。
4. 相机对“空 body”的很多指令都会回 `200`，这是本工具判读逻辑的核心，不要被 200 骗到。
5. 加密（Scheme-3）只在读 Wi-Fi 密码等敏感项时需要；本工具不做加密，普通遥控/参数读写都是明文。
