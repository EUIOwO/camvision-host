# CamVision 摄像头通信协议规范

**文档名称：** CamVision Camera Communication Protocol Specification  
**协议版本：** V2.2（串口包 CRC16 校验 + 相机画面参数设置 + HTTP 语音播报）  
**设备平台：** ESP32-S3 + OV2640  
**上位机平台：** Qt / C++  
**设备端通信方式：** UART Serial、WiFi HTTP；音频输出：I2S（MAX98357A）  
**文档状态：** 基于当前设备端代码整理

---

## 1. 文档概述

### 1.1 编写目的

本文档用于规范 CamVision 摄像头设备与 PC 上位机之间的数据通信格式，明确串口通信协议、HTTP 通信协议、控制命令及响应格式。

设备端采用 ESP32-S3 + OV2640 摄像头模组，支持通过串口和 WiFi 两种方式向上位机传输 JPEG 图像数据。

### 1.2 通信方式

系统支持以下两种图像传输方式：

| 通信方式 | 传输协议 | 主要用途 |
|---|---|---|
| 串口相机 | UART + 自定义二进制协议 | 单帧抓拍、连续视频流 |
| HTTP 相机 | WiFi + HTTP | 单帧抓拍、MJPEG 视频流 |

此外，串口还承担设备控制命令和摄像头参数设置功能。

### 1.3 整体通信架构

```text
                 PC 上位机（Qt）
                       |
          +------------+------------+
          |                         |
      串口通信                  WiFi HTTP
          |                         |
   自定义二进制协议             HTTP / MJPEG
          |                         |
          +------------+------------+
                       |
                  ESP32-S3
                       |
                    OV2640
                       |
                  JPEG 图像
```

---

# 2. 串口通信协议

## 2.1 串口基础配置

| 配置项 | 参数 |
|---|---|
| 通信接口 | UART |
| 波特率 | 115200 |
| 数据格式 | 文本命令 + 二进制数据包 |
| 命令结束符 | LF（`\n`） |
| 回车处理 | 忽略 CR（`\r`） |
| 最大命令长度 | 64 字符 |

设备端初始化：

```cpp
Serial.begin(115200);
```

串口通信分为两个方向：

- PC → ESP32：发送文本控制命令。
- ESP32 → PC：发送二进制图像数据包、控制确认包及参数设置结果包。

特别说明：串口控制命令与设备返回的数据包属于两套不同的格式，不得混淆。

## 2.2 二进制数据包通用格式

### 2.2.1 数据包结构

所有串口二进制数据包均采用统一的包头格式。V2 在 V1 的基础上，于 Payload 之后追加 2 Bytes 的 CRC16 校验字段（见 2.2.7）。

| 字段 | 长度 | 数据类型 | 说明 |
|---|---:|---|---|
| Magic | 4 Bytes | Byte[4] | 协议标识 + 版本：`CAM0`（V1）、`CAM1`（V2） |
| Type | 1 Byte | uint8 | 数据包类型 |
| ID | 4 Bytes | uint32 | 帧编号或请求编号 |
| Length | 4 Bytes | uint32 | Payload 数据长度（不含 CRC） |
| Payload | N Bytes | Byte[N] | 实际数据载荷 |
| CRC16 | 2 Bytes | uint16 | **仅 V2**：Payload 之后的尾部校验，小端 |

固定包头长度：

```text
4 + 1 + 4 + 4 = 13 Bytes
```

完整数据包长度：

```text
V1：PacketLength = 13 + PayloadLength
V2：PacketLength = 13 + PayloadLength + 2
```

### 2.2.2 Magic 字段

Magic 由 3 字节固定前缀 `CAM` 加 1 字节版本号组成，第 4 个字节用于标识协议版本：

| Magic | 版本 | 十六进制 | 尾部校验 |
|---|---|---|---|
| `CAM0` | V1 | `43 41 4D 30` | 无 |
| `CAM1` | V2 | `43 41 4D 31` | CRC16（2 Bytes） |

**版本判定规则**：上位机在字节流中定位到 `CAM` 后，读取第 4 个字节：

- `0`：按 V1 解析，包头 13 Bytes，无校验；
- `1`：按 V2 解析，包头 13 Bytes + 尾部 2 Bytes CRC16；
- 其他值：视为非法，丢弃 1 字节后重新查找 `CAM`。

作用：

- 标识一个有效的数据包起始位置。
- 帮助上位机在连续串口字节流中定位数据包。
- 用于串口数据解析过程中的重新同步。
- 第 4 字节兼作版本位，使 V1/V2 可在同一链路上共存。

注意：重新同步时只查找 3 字节前缀 `CAM`，**不能**直接匹配完整的 `CAM0`，否则 V1/V2 混跑时会漏掉其中一种。

### 2.2.3 Type 字段

当前设备端定义四种数据包类型：

| Type | 类型名称 | Payload 长度 | 说明 |
|---:|---|---|---|
| 0 | Unknown | - | 非法或未初始化类型，不属于有效线上数据包 |
| 1 | Capture | N | 单张抓拍 JPEG 数据 |
| 2 | Stream | N | 视频流 JPEG 数据 |
| 3 | ControlAck | 0 | 控制命令确认 |
| 4 | SettingsResult | 11 | 摄像头参数设置结果（兼容旧版 4 字节，见 2.6.4） |

### 2.2.4 ID 字段

ID 字段长度为 4 Bytes，采用无符号 32 位整数。

不同数据包中的 ID 含义：

| 数据包类型 | ID 含义 |
|---|---|
| Capture | 图像帧编号 |
| Stream | 图像帧编号 |
| ControlAck | 控制命令请求编号 |
| SettingsResult | 参数设置请求编号 |

**图像帧编号规则**：

- 串口链路与 HTTP 链路各维护一个独立计数器（`g_serialFrameId` / `g_httpFrameId`），互不影响。
- 同一链路内，Capture 与 Stream 共用一个计数器，因此两种帧的编号是连续递增的。
- 计数器单调递增，`STREAM_ON` / `STREAM_OFF` 都不会重置它。
- 设备掉电或复位后计数器从 0 重新开始，此时上位机会观察到一次“序号基准重建”，这是正常现象，不应统计为丢帧。

上位机靠这个连续性判断丢帧：相邻两帧编号之差大于 1 即为缺口；编号回退或大幅跳跃则判定为设备重启。

控制命令响应（Type 3、Type 4）的 ID 是**请求编号**，与图像帧编号属于两个独立空间，不能混在一起做连续性统计。

### 2.2.5 Length 字段

Length 表示 Payload 的实际字节数，不包含 13 Bytes 固定包头，也**不包含 V2 末尾的 2 Bytes CRC16**。

Length 字段采用小端字节序（Little Endian）。

例如：

```text
十进制：1024
十六进制：0x00000400

线上字节：
00 04 00 00
```

### 2.2.6 字节序规定

所有 uint32 字段统一采用小端字节序。

| 数值 | 线上字节 |
|---|---|
| 100 | 64 00 00 00 |
| 1001 | E9 03 00 00 |
| 1024 | 00 04 00 00 |

上位机解析时必须按照小端格式还原整数。

### 2.2.7 CRC16 校验字段（V2）

V2 数据包在 Payload 之后追加 2 Bytes 校验字段，用于发现链路误码。

| 项目 | 取值 |
|---|---|
| 算法 | CRC-16/CCITT-FALSE |
| 多项式 Poly | `0x1021` |
| 初始值 Init | `0xFFFF` |
| 输入反射 RefIn | 否 |
| 输出反射 RefOut | 否 |
| 结果异或 XorOut | `0x0000` |
| 标准检查值 | `crc16("123456789") == 0x29B1` |

**覆盖范围**：从 Type 字段开始到 Payload 结束，共 `9 + PayloadLength` 字节。

即**不包含 Magic（含版本字节）**，也**不包含 CRC 字段自身**。

```text
CRC 输入 = Type(1) + ID(4) + Length(4) + Payload(N) = 9 + N Bytes
```

**线上字节序**：CRC 结果按小端写入，低字节在前。

```cpp
const uint16_t crc = crc16Ccitt(input, 9 + payloadLength);
const uint8_t trailer[2] = { uint8_t(crc & 0xFF), uint8_t(crc >> 8) };
```

**示例 1：Capture，ID = 0，Payload = `41 42 43 44`**

```text
43 41 4D 31             Magic = "CAM1"（V2）
01                      Type = 1 Capture
00 00 00 00             ID = 0
04 00 00 00             Length = 4
41 42 43 44             Payload
38 59                   CRC16 = 0x5938（小端写入）
```

**示例 2：ControlAck，ID = 1，Payload 为空**

```text
43 41 4D 31             Magic = "CAM1"（V2）
03                      Type = 3 ControlAck
01 00 00 00             ID = 1
00 00 00 00             Length = 0
E5 72                   CRC16 = 0x72E5（小端写入）
```

**上位机处理规则**：

1. 只对 `CAM1` 包做 CRC 校验；`CAM0` 包按 V1 直接接受，不做校验。
2. 校验失败时**不能清空整个缓冲区**，应丢弃 1 字节后重新查找 `CAM`，以免错过紧随其后的有效帧。
3. 校验失败次数必须计入统计（上位机 `FrameParserStats::crcErrors`），用于现场判断链路质量。
4. `Length` 字段本身也在校验范围内，因此长度被篡改的情况同样能被发现。
5. CRC 不覆盖 Magic，版本字节被干扰时无法通过 CRC 发现，只能靠第 4 字节的版本白名单拦截。

**设备端计算顺序**：先拼出 `Type + ID + Length` 共 9 字节头部，再将 Payload 续算进同一个 CRC（增量计算），最后在 Payload 之后写出 2 字节小端 CRC。

### 2.2.8 版本兼容规则

| Magic | 版本 | 包头 | 尾部校验 |
|---|---|---:|---|
| `CAM0` | V1 | 13 Bytes | 无 |
| `CAM1` | V2 | 13 Bytes | 2 Bytes CRC16 |

- 两类数据包可以在同一条链路上共存，上位机按 Magic 第 4 字节区分。
- 设备端升级期间，上位机**必须同时接受两种格式**；建议单独统计 V1 帧数量（上位机 `FrameParserStats::legacyFrames`），用于判断现场设备是否已全部升级。
- 新设备默认发送 V2；只有在需要兼容旧上位机时才回退到 V1。

---

## 2.3 Type = 1：Capture 单帧抓拍数据包

### 2.3.1 功能说明

用于请求设备采集并返回一张 JPEG 图片。

PC 发送命令：

```text
CAPTURE\n
```

设备端执行：

```cpp
sendSerialFrame(kPacketTypeCapture);
```

### 2.3.2 数据包格式

| 字段 | 长度 | 内容 |
|---|---:|---|
| Magic | 4 Bytes | CAM0 |
| Type | 1 Byte | 0x01 |
| ID | 4 Bytes | 当前图像帧编号 |
| Length | 4 Bytes | JPEG 数据长度 |
| Payload | N Bytes | JPEG 图像数据 |

### 2.3.3 示例

假设：

```text
Frame ID = 100
JPEG Length = 1024 Bytes
```

完整数据包：

```text
43 41 4D 30
01
64 00 00 00
00 04 00 00
[JPEG 二进制数据，共 1024 Bytes]
```

### 2.3.4 处理要求

上位机收到完整数据包后：

1. 校验 Magic。
2. 解析 Type。
3. 解析 Frame ID。
4. 解析 Length。
5. 等待并提取完整 Payload。
6. 将 Payload 作为 JPEG 数据进行解码。
7. 显示抓拍图像。

---

## 2.4 Type = 2：Stream 连续视频流数据包

### 2.4.1 功能说明

用于通过串口持续发送 JPEG 图像帧。

PC 发送：

```text
STREAM_ON\n
```

设备端开启串口视频流：

```cpp
g_serialStreamEnabled = true;
```

设备端按照配置的发送周期持续采集并发送图像。

### 2.4.2 发送周期

设备端配置：

```cpp
static const uint32_t kSerialStreamIntervalMs = 100;
```

目标发送间隔为 100 ms。

理论调度频率约为：

```text
1000 / 100 = 10 FPS
```

实际帧率受摄像头采集、JPEG 编码和串口传输耗时影响。

### 2.4.3 数据包格式

与 Capture 使用相同的通用数据包结构，仅 Type 不同。

| 字段 | 长度 | 内容 |
|---|---:|---|
| Magic | 4 Bytes | CAM0 |
| Type | 1 Byte | 0x02 |
| ID | 4 Bytes | 当前视频帧编号 |
| Length | 4 Bytes | JPEG 数据长度 |
| Payload | N Bytes | JPEG 图像数据 |

### 2.4.4 示例

```text
43 41 4D 30 02 64 00 00 00 00 04 00 00 [JPEG帧100]
43 41 4D 30 02 65 00 00 00 00 04 00 00 [JPEG帧101]
43 41 4D 30 02 66 00 00 00 00 04 00 00 [JPEG帧102]
```

说明：

- 每一帧都是一个独立的数据包。
- ID 随设备图像帧编号递增。
- Payload 为当前帧的完整 JPEG 数据。
- 上位机需要持续解析串口数据流，不能假设一次串口读取对应一帧。

### 2.4.5 视频流保活机制

设备端配置：

```cpp
static const uint32_t kStreamLeaseTimeoutMs = 3000;
```

PC 通过周期性发送：

```text
STREAM_KEEPALIVE\n
```

维持串口视频流。

当超过 3000 ms 未收到有效保活命令时，设备端自动停止串口视频流。

---

## 2.5 Type = 3：ControlAck 控制确认数据包

### 2.5.1 功能说明

用于确认设备已经收到并处理指定控制命令。

当前主要用于停止视频流命令的确认。

PC 发送：

```text
STREAM_OFF 1001\n
```

设备端停止串口视频流，并返回 ACK。

### 2.5.2 数据包格式

| 字段 | 长度 | 内容 |
|---|---:|---|
| Magic | 4 Bytes | CAM0 |
| Type | 1 Byte | 0x03 |
| ID | 4 Bytes | 请求编号 |
| Length | 4 Bytes | 0 |
| Payload | 0 Bytes | 无 |

固定总长度：

```text
13 Bytes
```

### 2.5.3 示例

请求编号：

```text
1001
```

响应：

```text
43 41 4D 30
03
E9 03 00 00
00 00 00 00
```

上位机根据 Type = 3 和 ID = 1001，确认对应请求的响应。

### 2.5.4 无请求编号的停止命令

PC 也可以发送：

```text
STREAM_OFF\n
```

设备端将返回：

```text
ID = 0
```

---

## 2.6 Type = 4：SettingsResult 摄像头参数设置结果包

### 2.6.1 功能说明

用于向上位机返回摄像头参数设置结果。

该数据包与图像数据包分离，避免普通文本响应干扰串口图像二进制协议。

一次 `SETTINGS` 请求的参数按组**原子应用**：任一项校验失败或应用失败，设备端回滚到修改前的参数并返回失败状态码。

### 2.6.2 请求命令格式

PC 发送（完整格式，共 11 个参数）：

```text
SETTINGS <requestId> <size> <verticalFlip> <horizontalFlip> <brightness> <contrast> <saturation> <jpegQuality> <wbMode> <specialEffect> <colorbar>\n
```

参数定义：

| 参数 | 说明 | 取值范围 |
|---|---|---:|
| requestId | 请求编号 | 1 ~ 4294967295 |
| size | 图像分辨率 | QQVGA / QVGA / VGA |
| verticalFlip | 垂直翻转 | 0 / 1 |
| horizontalFlip | 水平翻转 | 0 / 1 |
| brightness | 亮度 | -2 ~ 2 |
| contrast | 对比度 | -2 ~ 2 |
| saturation | 饱和度 | -2 ~ 2 |
| jpegQuality | JPEG 质量（数值越小画质越好） | 0 ~ 63，默认 15 |
| wbMode | 白平衡模式 | 0 ~ 4（见 2.6.8） |
| specialEffect | 特效 | 0 ~ 6（见 2.6.8） |
| colorbar | 彩条测试 | 0 / 1 |

> **不包含 sharpness（锐度）参数。** ESP32 官方 esp32-camera 驱动的 OV2640 实现中 `set_sharpness()` 是空实现（直接返回 -1），该参数无法生效，已从设备端和上位机代码中移除。

示例：

```text
SETTINGS 1001 VGA 0 1 0 0 0 15 0 0 0
```

含义：请求编号 1001，分辨率 VGA，垂直翻转关闭，水平翻转开启；亮度/对比度/饱和度均为 0；JPEG 质量 15，白平衡模式 0，特效 0，彩条关闭。

**字段数兼容规则**：设备端按字段数兼容三种写法；未给出的参数沿用传感器当前值、不做修改：

| 字段数 | 格式 | 说明 |
|---:|---|---|
| 4 | `SETTINGS <id> <size> <v> <h>` | 仅分辨率 + 翻转（V1 旧格式，仍兼容） |
| 7 | `SETTINGS <id> <size> <v> <h> <brightness> <contrast> <saturation>` | 分辨率 + 翻转 + 亮度/对比度/饱和度 |
| 11 | 完整格式 | 全部参数 |

**参数校验**：brightness / contrast / saturation ∈ [-2, 2]，jpegQuality ∈ [0, 63]，wbMode ∈ [0, 4]，specialEffect ∈ [0, 6]，colorbar ∈ {0, 1}。任一项非法即整组拒绝，返回 Status = 1，不会应用任何参数。

### 2.6.3 分辨率枚举

| Size | 分辨率名称 | 图像尺寸 |
|---:|---|---|
| 0 | QQVGA | 160 × 120 |
| 1 | QVGA | 320 × 240 |
| 2 | VGA | 640 × 480 |

### 2.6.4 响应数据包格式

Payload 固定为 11 Bytes，字段顺序如下：

| 偏移 | 字段 | 长度 | 类型 | 内容 |
|---:|---|---:|---|---|
| 0 | Status | 1 Byte | uint8 | 设置状态（见 2.6.5） |
| 1 | Size | 1 Byte | uint8 | 分辨率：0=QQVGA 1=QVGA 2=VGA |
| 2 | VFlip | 1 Byte | uint8 | 垂直翻转：0/1 |
| 3 | HMirror | 1 Byte | uint8 | 水平翻转：0/1 |
| 4 | Brightness | 1 Byte | int8 | 亮度，-2 ~ 2 |
| 5 | Contrast | 1 Byte | int8 | 对比度，-2 ~ 2 |
| 6 | Saturation | 1 Byte | int8 | 饱和度，-2 ~ 2 |
| 7 | JpegQuality | 1 Byte | uint8 | JPEG 质量，0 ~ 63 |
| 8 | WbMode | 1 Byte | uint8 | 白平衡模式，0 ~ 4 |
| 9 | SpecialEffect | 1 Byte | uint8 | 特效，0 ~ 6 |
| 10 | Colorbar | 1 Byte | uint8 | 彩条：0/1 |

- 有符号字段（Brightness / Contrast / Saturation）为 8 位二补码（如 -1 在线上为 `0xFF`）。
- **没有 Sharpness 字段**（原因见 2.6.2）。
- 只有 Status = Success 时，其余字段才是设备确认值；Status ≠ 0 时其余字段为 0，不可作为可信状态。
- 外层的 Magic / Type / ID / Length 与通用格式相同（V2 时 CRC16 覆盖 Type..Payload，见 2.2.7）。

完整数据包长度：

```text
V1（CAM0）：13 + 11 = 24 Bytes
V2（CAM1）：13 + 11 + 2(CRC16) = 26 Bytes
```

**旧固件兼容**：旧固件的 Payload 只有 4 Bytes（Status、Size、VFlip、HMirror）。上位机按 `payload.size()` 判断：`>= 4` 时取前 4 个字段，`>= 7` 时再取 Brightness / Contrast / Saturation，`>= 11` 时取全部字段；字段不足时其余值保留请求值或当前确认值，不能越界读取。

### 2.6.5 Status 状态码

| Status | 名称 | 说明 |
|---:|---|---|
| 0 | Success | 参数设置成功 |
| 1 | InvalidParameter | 命令格式错误或参数非法 |
| 2 | CameraBusy | HTTP 视频流占用，拒绝修改参数 |
| 3 | ApplyFailed | 摄像头参数应用失败 |

### 2.6.6 响应示例

假设（V2 完整格式）：

```text
Request ID = 1001
Status = 0 (Success)
Size = 2 (VGA)
VFlip = 0
HMirror = 1
Brightness = -1
Contrast = 0
Saturation = 1
JpegQuality = 15
WbMode = 1
SpecialEffect = 0
Colorbar = 0
```

响应数据（V2 / CAM1，含 CRC16）：

```text
43 41 4D 31             Magic = "CAM1"
04                      Type = 4 SettingsResult
E9 03 00 00             ID = 1001
0B 00 00 00             Length = 11
00 02 00 01 FF 00 01 0F 01 00 00   Payload（11 Bytes）
E7 EC                   CRC16 = 0xECE7（小端）
```

Payload 字段解释：

```text
00            Status = Success
02            Size = VGA
00            VFlip = 0
01            HMirror = 1
FF            Brightness = -1
00            Contrast = 0
01            Saturation = 1
0F            JpegQuality = 15
01            WbMode = 1
00            SpecialEffect = 0
00            Colorbar = 0
```

> CRC16 由 `Type + ID + Length + Payload` 共 9 + 11 = 20 Bytes 计算得出（0xECE7，小端写入为 E7 EC）。

### 2.6.7 异常处理说明

| 异常情况 | 响应 ID | Status |
|---|---:|---:|
| 命令格式错误或请求编号非法 | 0 | 1 |
| 参数非法 | 有效请求编号 | 1 |
| HTTP 视频流占用 | 有效请求编号 | 2 |
| 摄像头参数应用失败 | 有效请求编号 | 3 |

当命令格式错误或请求编号无法识别时，设备端使用保留编号 0 返回错误响应。

### 2.6.8 附加参数枚举

**白平衡模式 wbMode**

| 值 | 名称 |
|---:|---|
| 0 | Auto（自动） |
| 1 | Sunny（晴天） |
| 2 | Cloudy（阴天） |
| 3 | Office（办公室） |
| 4 | Home（室内） |

**特效 specialEffect**

| 值 | 名称 |
|---:|---|
| 0 | None（无） |
| 1 | Negative（负片） |
| 2 | Grayscale（黑白） |
| 3 | Red Tint（偏红） |
| 4 | Green Tint（偏绿） |
| 5 | Blue Tint（偏蓝） |
| 6 | Sepia（褐色怀旧） |

**colorbar**：0 = 关闭，1 = 输出测试彩条（用于验证图像通路，不依赖镜头）。

**jpegQuality**：0 ~ 63，数值越小画质越好、数据量越大；固件默认 15。

**亮度 / 对比度 / 饱和度**：-2 ~ 2 的整数，0 为默认值。

---

# 3. 串口控制命令协议

## 3.1 命令格式

串口控制命令采用 ASCII 文本格式。

每条命令以 LF（`\n`）结束。

设备端忽略 CR（`\r`），因此也可以接收 CRLF 格式的命令。

## 3.2 命令列表

| 命令 | 方向 | 功能 | 响应 |
|---|---|---|---|
| PING | PC → ESP32 | 检查设备通信 | 文本 PONG |
| CAPTURE | PC → ESP32 | 单帧抓拍 | Type 1 |
| STREAM_ON | PC → ESP32 | 开启串口视频流 | 后续 Type 2 |
| STREAM_OFF | PC → ESP32 | 停止视频流 | Type 3 |
| STREAM_OFF ID | PC → ESP32 | 停止视频流并关联请求编号 | Type 3 |
| STREAM_KEEPALIVE | PC → ESP32 | 视频流保活 | 无直接响应 |
| SETTINGS | PC → ESP32 | 设置摄像头参数 | Type 4 |

## 3.3 PING 命令

请求：

```text
PING\n
```

响应：

```text
PONG\n
```

注意：PING 的响应是普通文本，不是 `CAM0`/`CAM1` 二进制数据包。

上位机推荐用法：打开串口后每 300 ms 发送一次 `PING`，收到 `PONG` 才算设备就绪，然后再发送 `CAPTURE` / `STREAM_ON`。

原因是 `PONG` 只能由设备 `loop()` 中的串口命令轮询产生——收到它即可证明设备已完成初始化，此时发送的命令不会被启动流程吞掉。

## 3.4 CAPTURE 命令

请求：

```text
CAPTURE\n
```

响应：

```text
Type = 1
Payload = JPEG
```

## 3.5 STREAM_ON 命令

请求：

```text
STREAM_ON\n
```

设备端开启串口视频流，后续持续发送 Type = 2 的图像数据包。

## 3.6 STREAM_OFF 命令

请求：

```text
STREAM_OFF 1001\n
```

设备端停止串口视频流，并返回 Type = 3 的 ACK 数据包。

无请求编号时：

```text
STREAM_OFF\n
```

返回 ACK 的 ID 为 0。

## 3.7 STREAM_KEEPALIVE 命令

请求：

```text
STREAM_KEEPALIVE\n
```

当串口视频流已开启时，设备端更新保活时间。

该命令不返回单独的 ACK 数据包。

## 3.8 SETTINGS 命令

请求（完整格式，11 个参数）：

```text
SETTINGS 1001 VGA 0 1 0 0 0 15 0 0 0\n
```

字段顺序：`requestId size verticalFlip horizontalFlip brightness contrast saturation jpegQuality wbMode specialEffect colorbar`，字段含义、取值范围与兼容格式详见 2.6.2。

响应：

```text
Type = 4
Payload = Status(1) + Size(1) + VFlip(1) + HMirror(1) + Brightness(1) + Contrast(1)
        + Saturation(1) + JpegQuality(1) + WbMode(1) + SpecialEffect(1) + Colorbar(1)
共 11 Bytes，详见 2.6.4
```

---

# 4. HTTP 通信协议

## 4.1 WiFi 配置

设备端使用 SoftAP 模式创建 WiFi 热点。

| 配置项 | 当前配置 |
|---|---|
| WiFi 模式 | WIFI_AP |
| SSID | CamVision-CAM |
| 信道 | 1 |
| 最大连接数 | 1 |
| HTTP 端口 | 80 |

设备端通过 `WiFi.softAPIP()` 获取实际热点 IP。

上位机应使用设备实际公布的 IP 地址进行连接，不应将某个固定 IP 视为协议强制要求。

## 4.2 HTTP 接口列表

| HTTP 方法 | URI | 功能 |
|---|---|---|
| GET | `/` | 设备状态信息 |
| GET | `/capture` | 单张 JPEG 抓拍 |
| GET | `/stream` | 连续 MJPEG 视频流 |
| GET | `/api/settings` | 画面参数设置（JSON） |
| POST | `/api/voice` | 语音 PCM 播放（ESP32 I2S → MAX98357A） |

---

## 4.3 HTTP Capture 单帧抓拍协议

### 4.3.1 请求格式

```http
GET /capture HTTP/1.1
Host: <device-ip>
Connection: close
```

### 4.3.2 成功响应格式

```http
HTTP/1.1 200 OK
Content-Type: image/jpeg
Content-Length: <JPEG长度>
Cache-Control: no-store
Connection: close

<JPEG二进制数据>
```

### 4.3.3 响应字段说明

| 字段 | 含义 |
|---|---|
| HTTP Status | HTTP 请求处理状态 |
| Content-Type | 图像类型，固定为 image/jpeg |
| Content-Length | JPEG 数据实际字节数 |
| Cache-Control | 禁止缓存 |
| Connection | 响应结束后关闭连接 |
| Body | JPEG 二进制图像数据 |

### 4.3.4 数据解析规则

上位机收到 HTTP 响应后：

1. 检查 HTTP 状态码是否为 200。
2. 检查 Content-Type 是否为 image/jpeg。
3. 获取 Content-Length。
4. 读取完整的 JPEG 数据。
5. 将 Body 交给 JPEG 解码器。
6. 显示抓拍图像。

### 4.3.5 错误响应

| HTTP 状态码 | 原因 | 响应内容 |
|---:|---|---|
| 409 | 摄像头被占用 | camera is busy |
| 503 | 摄像头不可用或抓拍失败 | camera unavailable / capture failed |

---

## 4.4 HTTP Stream 连续视频流协议

### 4.4.1 请求格式

```http
GET /stream HTTP/1.1
Host: <device-ip>
Connection: keep-alive
```

### 4.4.2 HTTP 响应头

```http
HTTP/1.1 200 OK
Content-Type: multipart/x-mixed-replace; boundary=camvisionframe
Cache-Control: no-store, no-cache, must-revalidate
Pragma: no-cache
Connection: close
```

说明：

- Content-Type 表示响应内容为 Multipart 连续数据流。
- Boundary 定义每个图像分段的分隔符。
- HTTP 响应头中的 boundary 参数不包含 `--` 前缀。
- 实际分段标识需要在 boundary 前添加两个连字符。

### 4.4.3 MJPEG 分段格式

每一帧均采用以下格式：

```http
--camvisionframe
Content-Type: image/jpeg
Content-Length: <JPEG长度>
X-Frame-Id: <FrameID>

<JPEG二进制数据>
\r\n
```

### 4.4.4 字段说明

| 字段 | 含义 |
|---|---|
| Boundary | 分隔不同 JPEG 图像帧 |
| Content-Type | 当前分段的数据类型 |
| Content-Length | 当前 JPEG 数据长度 |
| X-Frame-Id | 当前图像帧编号 |
| JPEG Body | 当前帧图像数据 |
| CRLF | 当前分段结束后的换行符 |

### 4.4.5 完整示例

```text
HTTP/1.1 200 OK
Content-Type: multipart/x-mixed-replace; boundary=camvisionframe
Cache-Control: no-store, no-cache, must-revalidate
Pragma: no-cache
Connection: close

--camvisionframe
Content-Type: image/jpeg
Content-Length: 1024
X-Frame-Id: 100

[JPEG Frame 100]
\r\n
--camvisionframe
Content-Type: image/jpeg
Content-Length: 1200
X-Frame-Id: 101

[JPEG Frame 101]
\r\n
--camvisionframe
Content-Type: image/jpeg
Content-Length: 1100
X-Frame-Id: 102

[JPEG Frame 102]
\r\n
```

注：示例中的 JPEG 内容仅作为占位说明，真实传输内容为二进制数据。

### 4.4.6 视频流结束标记

设备端结束视频流时发送：

```text
--camvisionframe--\r\n
```

其中末尾的两个连字符表示 Multipart 数据流结束。

### 4.4.7 发送周期

设备端配置：

```cpp
static const uint32_t kHttpStreamIntervalMs = 30;
```

目标发送调度间隔为 30 ms。

理论调度频率约为：

```text
1000 / 30 ≈ 33.3 FPS
```

实际帧率受到摄像头采集、JPEG 编码、WiFi 传输以及客户端接收速度等因素影响。

### 4.4.8 HTTP Stream 解析规则

上位机必须按照以下步骤解析：

1. 读取 HTTP 响应头。
2. 获取 Content-Type 中的 boundary 参数。
3. 在实际分隔符前添加 `--`。
4. 在接收缓存中查找完整 Boundary。
5. 解析当前分段 HTTP Header。
6. 提取 Content-Length。
7. 等待完整 JPEG 数据到达。
8. 根据 Content-Length 提取 JPEG。
9. 读取 X-Frame-Id。
10. 将 JPEG 数据交给图像解码模块。
11. 继续解析缓存中的下一帧。

特别说明：

HTTP MJPEG 是持续字节流，一次 `readyRead()` 不保证对应一帧完整数据。

上位机必须处理：

- **TCP 拆包**：一次 `readyRead()` 只收到半个分段头或部分 JPEG 数据。
- **一次读取含多个分段**：缓冲区里可能同时存在上一段尾部、边界、下一段头部，甚至完整的下一帧，必须循环取尽。
- 分段头不完整。
- JPEG 数据不完整。

注意：HTTP 有明确的边界定义（`Content-Length` 与 multipart boundary），不存在裸 TCP 自定义协议那种"粘包"问题——这里真正要处理的不是"如何切分两个响应"，而是"缓冲区里可能已经有多个分段，要循环消费到取不出为止"。

---

## 4.5 HTTP 画面参数设置接口（/api/settings）

### 4.5.1 请求格式

```http
GET /api/settings?size=QQVGA&vflip=0&hflip=0&brightness=0&contrast=0&saturation=0&quality=15&wbMode=0&specialEffect=0&colorbar=0 HTTP/1.1
Host: <device-ip>
```

10 个 query 参数**全部必填**，缺任何一个返回 status=1。

| 参数 | 取值 |
|---|---|
| size | QQVGA / QVGA / VGA |
| vflip / hflip | 0 / 1 |
| brightness / contrast / saturation | -2 ~ 2 |
| quality | 0 ~ 63（默认 15） |
| wbMode | 0 ~ 4 |
| specialEffect | 0 ~ 6 |
| colorbar | 0 / 1 |

### 4.5.2 响应格式

`Content-Type: application/json`

成功：

```json
{"status":0,"size":0,"vflip":0,"hflip":0,"brightness":0,"contrast":0,"saturation":0,"quality":15,"wbMode":0,"specialEffect":0,"colorbar":0}
```

失败时只有 status：

```json
{"status":1}
```

| status | 含义 |
|---:|---|
| 0 | 已应用，后面的字段为设备确认值 |
| 1 | 参数非法 |
| 2 | 设备忙（保留） |
| 3 | 应用失败，已回滚旧参数 |

- HTTP 推流期间也可用（`/stream` 已是 async task，httpd 任务空闲）。
- 固件内部与串口 SETTINGS 共用 `applySensorSettings` 和同一套范围校验。

---

## 4.6 HTTP 语音播报接口（/api/voice）

### 4.6.1 功能

上位机把 TTS 合成的语音转成 PCM，POST 给 ESP32-S3，由 I2S 输出到 MAX98357A 功放。

### 4.6.2 请求格式

```http
POST /api/voice HTTP/1.1
Host: <device-ip>
Content-Type: application/octet-stream
Content-Length: <N>

<PCM 原始数据：有符号 16-bit 小端，单声道，16000 Hz>
```

| 项 | 约定 |
|---|---|
| 格式 | PCM16LE（signed int16，little-endian） |
| 声道 | 单声道 |
| 采样率 | 16000 Hz（32 000 字节/秒） |
| 长度 N | 必须 > 0、为偶数，且 ≤ 160000（约 5 秒） |
| Content-Length | 必填，即 PCM 字节数（不是 WAV 文件长度） |

上位机要先把 WAV 的 44 字节头去掉再发；也可以直接发 PCM。

### 4.6.3 响应格式

成功（200，application/json）：

```json
{"status":0,"bytes":64000}
```

失败：

```json
{"status":1}
```

| status | 含义 |
|---:|---|
| 0 | 播放完成 |
| 1 | 请求非法（无 Content-Length / 长度 0 或奇数 / 超过上限 / 接收失败） |
| 2 | 设备正忙（上一条语音还在播放） |
| 3 | I2S 写入失败 |

### 4.6.4 行为约定

- 播放期间再有 `/api/voice` 请求 → 立即返回 status=2。
- httpd 只有一个任务：接收 + 写 I2S 期间其它 HTTP 请求要排队到播放结束（`/stream` 是 async task，不受影响，画面继续）。
- 语音长度控制在 5 秒以内；一次只播一条。
- 设备端 I2S：`i2s_std`，16 kHz / 16-bit / mono；BCLK=GPIO40，WS=GPIO41，DOUT=GPIO42。

### 4.6.5 示例

```powershell
# 16kHz/16bit/mono 的纯 PCM 文件（无 WAV 头）
curl.exe -X POST -H "Content-Type: application/octet-stream" `
  --data-binary "@voice.pcm" http://192.168.4.1/api/voice
```

### 4.6.6 接线（ESP32-S3-CAM GOOUUU v1.5 → MAX98357A）

| MAX98357A | ESP32-S3 | 备注 |
|---|---|---|
| VIN | 5V | 2.5–5.5V；接左侧排针底部 5V |
| GND | GND | 与 ESP32 共地 |
| BCLK | GPIO40 | I2S bit clock |
| LRC | GPIO41 | I2S word select（= WS） |
| DIN | GPIO42 | 接 ESP32 的 I2S DOUT |
| GAIN | 悬空 | 默认 9 dB |
| SD | 悬空 | 板上自带上拉，默认使能 |

- 摄像头占用：4,5,6,7,8,9,10,11,12,13,15,16,17,18；PSRAM：33–37；启动脚：0,3,45,46；USB：19,20 → **不要用**。
- 喇叭接模块白色 J1 插座（板载 TP1 +、TP2 −）。

---

# 5. 通信资源与互斥规则

## 5.1 摄像头占用规则

设备端通过以下状态控制不同传输方式：

| 状态变量 | 含义 |
|---|---|
| g_cameraReady | 摄像头初始化是否成功 |
| g_protocolActive | 串口协议是否可用 |
| g_serialStreamEnabled | 串口视频流是否开启 |
| g_httpStreamActive | HTTP 视频流是否正在运行 |
| g_httpStreamStopRequested | 是否请求停止 HTTP 视频流 |

## 5.2 传输互斥规则

根据当前设备端代码：

| 操作 | 串口视频流运行时 | HTTP 视频流运行时 |
|---|---|---|
| 串口 CAPTURE | 当前代码允许 | 拒绝执行 |
| 串口 STREAM_ON | 保持开启状态 | 拒绝执行 |
| HTTP /capture | 返回 409 | 返回 409 |
| HTTP /stream | 返回 409 | 返回 409 |
| 串口 SETTINGS | 允许 | 允许（异步推流后，g_cameraLock 保护） |
| HTTP /api/settings | 允许 | 允许（异步推流后） |
| HTTP /api/voice | 允许 | 允许（httpd 在语音时长内被占用） |
| STREAM_OFF | 停止串口流 | 可请求停止 HTTP 流 |

说明：

- HTTP Stream 运行期间，设备端仍会轮询串口命令，以便处理停止请求。
- SETTINGS 当前只检查 HTTP Stream 占用状态，没有检查串口视频流状态。
- 串口视频流与 HTTP 视频流不能同时进行。

## 5.3 串口视频流租约机制

设备端定义：

```cpp
static const uint32_t kStreamLeaseTimeoutMs = 3000;
```

当串口视频流开启后，如果超过 3000 ms 没有收到有效的 `STREAM_KEEPALIVE` 命令，设备端会自动停止串口视频流。

上位机需要周期性发送保活命令。

---

# 6. 上位机协议解析要求

## 6.1 串口解析模块

推荐由 `FrameParser` 负责串口二进制数据包解析。

其主要职责：

- 查找 3 字节前缀 `CAM`，读取第 4 字节判定 V1（`CAM0`）/ V2（`CAM1`）。
- 解析 Type。
- 解析 ID。
- 解析 Length。
- 校验 Payload 长度。
- **V2：校验末尾 2 Bytes CRC16（见 2.2.7），失败后丢 1 字节重新同步。**
- 组装完整 CameraFrame。
- 处理串口拆包和粘包。
- 对无效数据进行重新同步。
- 统计 `framesOk`、`crcErrors`、`resyncCount`、`droppedBytes`、`legacyFrames`。

推荐枚举：

```cpp
enum class FrameType : quint8
{
    Unknown        = 0,
    Capture        = 1,
    Stream         = 2,
    ControlAck     = 3,
    SettingsResult = 4,
    Count          // 哨兵，用于表驱动校验
};
```

注意：设备端已经支持 Type = 4，PC 端必须同步增加 SettingsResult 类型。

## 6.2 串口业务分发

```cpp
switch (frame.type)
{
case FrameType::Capture:
    // 单张抓拍
    break;

case FrameType::Stream:
    // 视频流图像
    break;

case FrameType::ControlAck:
    // 控制命令确认
    break;

case FrameType::SettingsResult:
    // 摄像头参数设置结果
    break;

default:
    break;
}
```

不同类型的数据不能统一当成 JPEG 处理。

特别是：

- Type 1、2：Payload 为 JPEG。
- Type 3：Payload 为空。
- Type 4：Payload 为 4 字节参数设置结果。

## 6.3 HTTP 解析模块

推荐由 `HttpCameraSource` 负责 HTTP 数据接收和 MJPEG 解析。

职责包括：

- HTTP 请求管理。
- HTTP 响应头解析。
- Capture 数据读取。
- Stream Boundary 解析。
- MJPEG 分段解析。
- JPEG 数据提取。
- 视频流状态管理。

HTTP MJPEG 数据不能交给串口 `FrameParser` 解析，因为两者的封装协议不同。

## 6.4 公共图像处理

串口和 HTTP 两条链路提取出 JPEG 后，可以共用图像解码与发布流程：

```text
串口链路                         HTTP 链路
    |                                |
 FrameParser                  MJPEG Parser
    |                                |
 CameraFrame                    JPEG Data
    |                                |
    +---------------+----------------+
                    |
               JPEG Payload
                    |
             QImage::loadFromData()
                    |
              emit frameReady()
                    |
                UI 显示
```

---

# 7. 协议参数汇总

| 参数 | 当前值 | 说明 |
|---|---:|---|
| Serial Baud Rate | 115200 | 串口波特率 |
| Magic (V1) | CAM0 | 无校验的旧格式 |
| Magic (V2) | CAM1 | 带 CRC16 的当前格式 |
| Header Size | 13 Bytes | 串口固定包头 |
| CRC Algorithm | CRC-16/CCITT-FALSE | poly 0x1021 / init 0xFFFF / 不反射 / xorout 0 |
| CRC 覆盖范围 | Type + ID + Length + Payload | 不含 Magic，不含 CRC 自身 |
| CRC 字节序 | 小端 | 低字节在前 |
| CRC 长度 | 2 Bytes | 仅 V2，追加在 Payload 之后 |
| Type 1 | Capture | 单张抓拍 |
| Type 2 | Stream | 连续视频流 |
| Type 3 | ControlAck | 控制确认 |
| Type 4 | SettingsResult | 参数设置结果（Payload 11 Bytes） |
| SETTINGS 完整字段数 | 11 | id size vflip hflip brightness contrast saturation jpegQuality wbMode specialEffect colorbar |
| SETTINGS 兼容字段数 | 4 / 7 / 11 | 4=分辨率+翻转；7=再加亮度/对比度/饱和度；11=完整 |
| 图像参数范围 | 亮度/对比度/饱和度 -2~2 | int8 二补码 |
| Serial Stream Interval | 100 ms | 串口视频流调度间隔 |
| HTTP Stream Interval | 30 ms | HTTP 视频流调度间隔 |
| Stream Lease Timeout | 3000 ms | 串口视频流租约超时 |
| HTTP Write Timeout | 1500 ms | HTTP 写入超时时间 |
| Max Command Length | 64 | 串口最大命令长度 |
| HTTP Port | 80 | HTTP 服务端口 |
| HTTP Capture | /capture | 单帧抓拍接口 |
| HTTP Stream | /stream | MJPEG 视频流接口 |
| HTTP Settings | /api/settings | 画面参数设置（JSON） |
| HTTP Voice | /api/voice | 语音 PCM 播放（POST） |
| MJPEG Boundary | camvisionframe | 视频帧分隔标识 |
| Voice Sample Rate | 16000 Hz | 语音 PCM 采样率 |
| Voice Format | PCM16 LE mono | 语音 PCM 编码 |
| Voice Max Bytes | 160000 | 单次语音上限（约 5 秒） |
| I2S Pins | BCLK=GPIO40 / LRC=GPIO41 / DIN=GPIO42 | ESP32-S3 → MAX98357A |

---

# 8. 协议一致性与后续维护要求

## 8.1 设备端与上位机必须保持一致

以下内容发生变化时，设备端和上位机必须同步修改：

1. Magic 标识及版本字节（`CAM0` / `CAM1`）。
2. 数据包固定包头长度。
3. Type 类型定义。
4. ID 字段含义。
5. Length 字段字节序。
6. Payload 格式。
7. 摄像头参数设置请求和响应格式。
8. HTTP Boundary 及分段 Header 格式。
9. CRC16 的算法参数（poly / init / 反射 / xorout）。
10. CRC16 的覆盖范围与字节序。

## 8.2 当前需要特别注意的事项

| 序号 | 检查项 | 当前要求 |
|---|---|---|
| 1 | FrameParser 类型白名单 | 必须增加 SettingsResult = 4 |
| 2 | 帧类型名称映射 | 必须支持 Type 4 |
| 3 | 业务层分发 | 必须增加 SettingsResult 处理 |
| 4 | SettingsResult Payload | 长度固定 11 Bytes（兼容旧版 4 / 7 Bytes）；Brightness / Contrast / Saturation 为 int8，须按二补码解析 |
| 5 | 请求响应匹配 | 使用 ID 匹配 requestId |
| 6 | 串口整数解析 | 必须按照小端解析 |
| 7 | HTTP Boundary | 解析时需要补充 `--` |
| 8 | MJPEG Content-Length | 必须按当前分段长度提取 JPEG |
| 9 | 串口拆包粘包 | 必须通过缓存解析完整数据包 |
| 10 | HTTP 分段组装 | `/capture` 按 Content-Length 收齐 body；`/stream` 按 multipart 边界循环取段（单次读取可能含多个分段） |
| 11 | 版本判定 | 必须按 Magic 第 4 字节区分 `CAM0` / `CAM1` |
| 12 | CRC 校验范围 | 只校验 Type..Payload，不含 Magic |
| 13 | CRC 失败处理 | 丢 1 字节重新同步，不能清空缓冲 |
| 14 | 双版本共存 | V1 帧必须仍能正常解析并单独计数 |
| 15 | HTTP 语音接口 | `POST /api/voice`：Content-Length = PCM 字节数（≤160000，偶数），PCM16LE / 16 kHz / 单声道；成功 `{"status":0,"bytes":N}` |

## 8.3 版本维护建议

协议后续新增或修改时，建议遵循：

- 新增数据包类型时，分配新的 Type 编号，不修改已有类型含义。
- 修改 Payload 字段时，明确记录字段顺序和长度。
- 修改串口包头时，同步更新 `FrameParser`。
- 修改 HTTP Boundary 或 MJPEG Header 时，同步更新 `HttpCameraSource`。
- 修改摄像头设置参数时，同步更新设备端和上位机的命令解析及响应处理。
- 每次协议变更更新文档版本号和变更记录。

---

# 9. 文档变更记录

| 版本 | 日期 | 修改内容 |
|---|---|---|
| V1.0 | 2026-11-22 | 根据当前 ESP32-S3 设备端代码整理串口及 HTTP 通信协议 |
| V2.0 | 2026-12-03 | 串口包新增 CRC16（CRC-16/CCITT-FALSE）校验：Magic 版本位改为 `CAM0`/`CAM1`，新增 2.2.7、2.2.8 两节，补充帧号计数规则与 PING 就绪握手用法 |
| V2.1 | 2026-12-21 | 新增相机画面参数设置协议：`SETTINGS` 命令扩展亮度、对比度、饱和度、JPEG 质量、白平衡模式、特效、彩条；`SettingsResult` Payload 由 4 字节扩为 11 字节（含 4/7/11 字段兼容规则与 2.6.8 枚举）。因 ESP32 官方 OV2640 驱动的 `set_sharpness()` 为空实现，不设锐度参数 |
| V2.2 | 2026-12-30 | 新增 `POST /api/voice` HTTP 语音播报接口（PCM16 16 kHz mono → ESP32 I2S → MAX98357A）；补充 `GET /api/settings` 说明；更新接口列表、互斥表（异步推流后 SETTINGS 允许）、参数汇总与 I2S 接线；新增 4.5 / 4.6 两节 |

**文档结束**

