# 协议分析

本文记录电话亭解锁从 SDK 布局、收发入口到 RPC 参数的分析过程，对应 `libUnreal.so` Build ID `dbe793ec2d7c0db49f33e6750664e1f5ef16edf2`。程序流程见[实现原理](ARCHITECTURE.md)，历史数据与实机状态见[测试记录](VALIDATION.md)。

## 内存参数与网络包

```text
PackedBits / FName 内存参数
  → RPC 序列化 → 网络字段 → Actor 内容块
  → Bunch → 通道可靠序列 → PacketNotify / ACK
  → LowLevelSend → PacketHandler → Socket → UDP
```

分析从双向抓包向上还原业务参数；实际解锁在原生 RPC 层工作，让游戏维护外层连接状态。历史 UDP 中的包序列、ACK、通道和移动时间戳属于旧会话，不能直接作为新的解锁请求重放。

## SDK 布局

DumpSDK 适配位于 [`YHLaohu.hpp`](../tools/dumpsdk/vendor/src/UE/UEGameProfiles/YHLaohu.hpp)。先确认当前模块 Build ID，再核对 FNamePool、对象数组及反射结构，才能用导出结果定位函数和参数。

| 项目 | 当前布局 |
|---|---|
| FName | 8 字节，ComparisonIndex + Number |
| UObject.Name | `+0x18` |
| FProperty.PropertyFlags | `+0x38`；`+0x34` 为 padding |
| UFunction.NumParams / ParamSize | `+0xB4` / `+0xB6` |
| TUObjectArray.NumElements | `+0x14`；`+0x10` 为容量 |
| UDataTable.RowMap | `+0x30` |

历史导出包含 506 包、11,960 类、12,835 结构体、4,328 枚举和 35,235 条函数记录，只覆盖当时已加载对象。后续重点检索 `Server_ActivateTeleport`、`IsTeleportActivated`、`ServerMovePacked`、`ClientMoveResponsePacked` 和 `DT_TeleportPoint`。

## 收发入口与捕获

收发入口通过日志字符串交叉引用、调用点及虚表关系确认：

| 入口 | RVA | 参数或调用关系 |
|---|---:|---|
| UIpConnection::LowLevelSend | `0x077DD70C` | x0 连接，x1 缓冲，w2 有效 bit 数，x3 traits |
| UIpConnection::ReceivedRawPacket | `0x077DDBBC` | x0 连接，x1 缓冲，w2 字节数 |
| UIpNetDriver::TickDispatch | `0x077E02E4` | x0 用于匹配当前 driver 和线程 |
| UNetConnection::FlushNet | `0x05972FB4` | 经 connection 虚表 `+0x2F8` 进入发送 |
| UNetConnection::ReceivedPacket | `0x059750C0` | 接收链的后续解析 |

发送断点在 outgoing Handler 之前，接收断点在 incoming Handler 之前；两侧边界不同。发送缓冲长度取 `(countBits + 7) / 8`，接收长度已经是字节数。

[`yh_packet_capture.c`](../research/yh_packet_capture.c) 通过硬件执行断点记录方向、时间、连接、长度和完整缓冲。JSONL 保存 `raw_offset`、`captured` 等索引，BIN 保存原始字节。命中后撤掉本工具断点、单步原指令，再恢复断点继续；退出时恢复调试寄存器并脱离。

捕获应包含静止基线、手动解锁时刻和后续响应，并保存同一实例的 `connection → channels → ActorChannel.Actor → UObject.Class` 映射。历史移动通道曾为 10，后续实例为 6；通道号属于会话状态。抓包器只快照前 256 槽和有限子对象，映射并不完整。

## 采集工具

先按[构建与使用](BUILD.md)编译。DumpSDK 使用 `bin/yh_dumpsdk` 或新构建的同名文件；抓包器使用 `build/android/yh_packet_capture`。将需要的文件推送到设备的 `/data/local/tmp/` 并赋予执行权限，再在 Root shell 中运行：

```sh
# 输出目录必须尚不存在，父目录需要提前创建
/data/local/tmp/yh_dumpsdk "$(pidof com.hottagames.yh.laohu)" /sdcard/Download/SDK-new dump

# 参数：PID、持续秒数、包数上限（0 为不限）、JSONL、BIN
/data/local/tmp/yh_packet_capture "$(pidof com.hottagames.yh.laohu)" 30 0 /sdcard/Download/phone-capture.jsonl /sdcard/Download/phone-capture.bin
```

抓包输出文件必须尚不存在。采集时不要同时运行解锁工具；SDK 和抓包保留在自己的研究目录，仓库只提供分析代码。

## 从字节解析到 RPC

```text
JSONL + BIN → 有效位范围 → PacketNotify / ACK → 包附加信息
  → Bunch → 可靠分片重组 → Actor / 子对象内容块
  → 网络字段头 → RPC 参数 → FName / PackedBits / MoveData
```

### 位流与包头

每条 `event=packet` 从 BIN 取 `raw_offset` 开始的 `captured` 字节，并保留方向和时间。位序为 LSB-first，先读每个字节的 bit0。

发送的精确 bit 数包含本层结束位；接收通过末尾有效标记确定边界。本批接收有 6 bit Handler 前缀，旧、新捕获见过前缀值 4 和 8，这些值不能作为跨版本常量。

32 bit PacketNotify 头：

```text
historyWordCount = (header & 0xF) + 1
ackSequence      = (header >> 4) & 0x3FFF
sequence         = header >> 18
随后读取 historyWordCount 个 32 bit ACK 历史字
```

再按目标读取器解析可选 timing 和接收方向的 frame-time。外层包序列、可靠通道序列和移动 float 时间戳分别处理。代码见 [`parse_ue_packets.py`](../research/offline/parse_ue_packets.py)。

### Bunch 与分片

Bunch 头包含 open/close、暂停、可靠标志、Channel、PackageMap、分片标志、可靠序列和载荷 bit 数。两种整数编码必须区分：

- `SerializeIntPacked`：每字节低 1 bit 为继续标志，其余 7 bit 为数值；与 Protobuf 的高位继续标志不同。
- `SerializeInt(value, Max)`：根据累计值和 Max 消费位，不总是固定读取 `ceil(log2(Max))` 位。

可靠分片按方向和 Channel 分组，检查模 1024 序列连续，从 initial 到 final 拼接有效位。每片补齐到字节再拼接会插入 padding。历史 4 个分片 Bunch 重组成 2 组，实现在 [`packet_live_export.py`](../research/offline/packet_live_export.py)。

### 对象与网络字段

内容块区分 RepLayout 属性、当前 Channel 的 Actor 和子对象。Actor 名称来自同实例通道快照；子对象的 NetGUID 需通过 PackageMap 映射，不能当作内存地址。属性块和 RPC 分别处理，解析器见 [`packet_blocks.py`](../research/offline/packet_blocks.py)。

RPC 字段先读 bounded RepIndex 和 packed payloadBits，再结合 SDK 继承关系、Net UFunction、字段读取器以及同实例 FClassNetCache 确认函数。相关静态入口：

| 功能 | RVA |
|---|---:|
| 网络缓存构造 | `0x02C00120` |
| Net 函数收集 | `0x02BEB8E0` |
| 网络字段头读取 | `0x05639154` |
| 网络 FName 读取 | `0x02C01010` |

历史大捕获中的映射：

| 对象 | Channel | 字段索引 | RPC |
|---|---:|---:|---|
| PlayerController | 3 | 156 | Server_ActivateTeleport |
| Character | 10 | 42 | ServerMovePacked |
| Character | 10 | 33 | ClientMoveResponsePacked |
| PlayerState | 4 | 365 | ClientPopUpMapExploreTip |

这批捕获没有完整 live ClassNetCache，字段 bound 使用全部样本相容的代表值 225、883、256；它们是该批解析条件，不是运行时实测值或通用协议号。后续单点实例另取运行时缓存和参数核对。

## 电话亭 FName

手动解锁附近的发送消息对应：

```cpp
HTPlayerController.Server_ActivateTeleport(FName("MapTransfer_00101", 0));
```

该条 RPC 参数共 210 个有效 bit：

| 内容 | 长度 |
|---|---:|
| 参数存在标志 | 1 bit |
| hardcoded-name 标志，值为 0 | 1 bit |
| FString 长度 18，包含结尾 NUL | 32 bit |
| `MapTransfer_00101` 及结尾 NUL | 18 字节 |
| FName.Number，值为 0 | 32 bit |

网络 FName 按名字编码；内存 FName 则是当前实例的 ComparisonIndex + Number。这 210 bit 仅是 RPC 参数，尚不包含字段、内容块、Bunch 和外层包头。

随后收到 `ClientPopUpMapExploreTip(AreaId="001", ExploreID="MapTransfer")`，与业务对应，但最终状态仍通过 `IsTeleportActivated` 查询确认。

## 移动参数与 ACK

| 序列化部分 | RVA |
|---|---:|
| PackedBits NetSerialize | `0x054BD740` |
| new / pending / old 容器 | `0x054BDA48` |
| 游戏自定义 MoveData 扩展 | `0x09AFA628` |
| 标准移动字段 | `0x054BDCA4` |
| 可变位宽有符号 XYZ | `0x03B437FC` |
| MoveResponse | `0x054C0F84` |

PackedBits 先携带内部有效位数，再包含 new 记录及可选 pending、old 记录。游戏在标准 MoveData 之前增加了旋转和向量；每条记录按扩展、timestamp、acceleration、ClientLoc、rotation、flags 及可选 base/bone/movement mode 依次读取。

向量头为 7 bit，低 6 bit 表示每轴位宽 n，高位决定缩放。n 非零时三个分量分别读 n bit 并符号扩展，按标志除以 scale；n 为 0 时读取 float 或 double。本构建加速度 scale 为 10，位置 scale 为 100。

远点坐标可能需要更大的位宽，因此不能直接查找 12 字节 float 替换。生产 [`phone_bits.c`](../src/phone_bits.c) 保留其他字段的原始位，只对 ClientLoc 重新量化、计算位宽和编码，并要求完整消费输入。

本批 379 条 `ClientMoveResponsePacked` 都是 33 bit：1 bit `AckGoodMove=true` 加 32 bit float Timestamp。按完全一致的时间戳与发送记录配对，其中 378 条对应本捕获内的移动，首条对应捕获开始前。成功分支不含 XYZ，不能由此读出服务器内部位置。

## 从参数分析到解锁

历史单点对照以约 323 米外的 `MapTransfer_00102` 为目标：

| 发送内容 | 结果 |
|---|---|
| 仅调用原生解锁 RPC | 请求已发出，激活状态仍为 false |
| 一条自然移动改为目标附近，再调用解锁 RPC | 目标 false → true，其他点不变，原位置后续上报获 ACK |

这组对照支持当前构建的临时位置路线。生产工具借用新鲜移动时间戳，并通过原生封装发送；没有根据客户端结果推断服务端距离检查的完整实现。

`Server_ActivateTeleport` 的 SDK exec 地址为 `0x0B7CDBBC`，实际调用封装为 `0x0B7CDB00`；`ServerMovePacked` 的两者分别为 `0x0544656C` 和 `0x05446440`。需要从 exec 追踪到封装，核对对象、参数和返回路径。调用和恢复细节见[实现原理](ARCHITECTURE.md)。

## 解析结果与脚本

历史 2,757 包全部通过有效位重编码比较，共解析 2,649 条 Bunch，分片重组后得到 2,657 个内容块；785 条发送移动 RPC 包含 1,576 条移动记录。仍有 1,359 个 RepLayout 块和 9 个子对象块未完成业务还原。结构可以重编码，不代表全部业务都已命名。

解析以各层长度边界、分片连续性、对象身份、参数语义和时间戳互相核对。不修改字段时，应逐有效位比较重编码结果，忽略尾部无效 padding。

[`research/offline/`](../research/offline/) 中 6 个脚本只依赖 Python 标准库，使用以下本地目录：

```text
研究目录/
  network/captures/latest-id.txt
  network/captures/sample.jsonl
  network/captures/sample.bin
  network/parse/
  output/SDK-verified/SDK_Classes.hpp
```

`latest-id.txt` 写入样本名，例如 `sample`，并先创建 `network/parse/`。Linux / WSL 中执行：

```sh
export YH_RESEARCH_ROOT=/path/to/research
python3 research/offline/packet_live_export.py
```

脚本在导入时读取 SDK 和抓包，保留了旧会话的 Channel、field bound、Handler 参数及关键包索引 466、468、469、473。换输入前需按新会话调整这些项。`packet_parse_export.py` 的独立入口对应早期 200 包分析，后续脚本复用其 `decode` 处理分片；这些脚本用于复查历史分析，不具备任意版本自动识别能力。
