# 实现原理

工具在游戏的原生 RPC 入口替换一条移动消息中的位置，再调用电话亭解锁 RPC。消息序列化、可靠通道和连接状态仍由游戏处理；工具不写入本地角色的 Transform。

v1.1 已完成实机验收，适用范围是固定构建中已加载、与当前场景匹配的 `MapTransfer_` 电话亭。版本和运行要求见[构建与使用](BUILD.md)，分析过程见[协议分析](PROTOCOL.md)。

## 处理流程

```text
校验版本与当前会话 → 读取电话亭表 → 识别网络线程 → 逐点查询
  ├─ 已激活、异场景或超出 limit：跳过
  └─ 未激活：等待静止移动 → 替换本条位置 → 原生解锁 RPC
             → 观察原位置自然上报及 ACK → 查询激活状态
结束或异常 → 恢复借用上下文 → 恢复硬件断点 → 脱离线程
```

每次启动重新查找 PID、模块基址、对象、线程和 FName。`libUnreal.so` 的 Build ID 必须为 `dbe793ec2d7c0db49f33e6750664e1f5ef16edf2`；运行期间还会检查 World、连接和 Pawn 是否仍属于同一会话。

## 源码分工

| 文件 | 职责 |
|---|---|
| [`phone_all.h`](../src/phone_all.h) | 固定版本 RVA、共享结构和接口 |
| [`phone_session.c`](../src/phone_session.c) | 版本、当前对象、FName、电话亭表与会话检查 |
| [`phone_bits.c`](../src/phone_bits.c) | 位流读取、坐标量化和重编码 |
| [`phone_trace.c`](../src/phone_trace.c) | 线程停止、断点、单步、原生调用与上下文恢复 |
| [`phone_main.c`](../src/phone_main.c) | 逐点处理、激活查询、移动与 ACK 配对、结果记录 |
| [`yh_packet_capture.c`](../research/yh_packet_capture.c) | 独立的收发入口抓包工具 |
| [`yh_live_snapshot.c`](../research/yh_live_snapshot.c) | 独立的对象与内存快照工具 |
| [`research/offline/`](../research/offline/) | 历史抓包的分层解析与重编码 |
| [`tools/dumpsdk/`](../tools/dumpsdk/) | 当前版本的 DumpSDK CLI 适配及依赖 |

电话亭工具可独立运行，DumpSDK 和 Python 解析器用于研究、核对布局及后续适配。

## 点位与激活状态

启动时扫描一次对象表，找到 `DT_TeleportPoint`，核对其类为 `DataTable`、行结构为 `TeleportPoint`。读取 RowMap 的分配位图后，只遍历有效项，筛选 `MapTransfer_` 并去重。历史样本有 18 个点，代码最多容纳 256 个，没有把点数写死为 18。

| 数据 | 当前布局 |
|---|---|
| FNamePool blocks | 模块基址 + `0xFAE4880` |
| GUObjectArray.ObjObjects | 模块基址 + `0xFB3E678` |
| GWorld | 模块基址 + `0xFC72508` |
| DataTable.RowMap | 对象 + `0x30` |
| RowMap 条目 | 24 字节；FName 在 `+0`，行指针在 `+8` |
| TeleportPoint 行 | 场景 FString 在 `+8`，double XYZ 在 `+0x60`，默认激活标志在 `+0xBC` |

配置中的默认激活标志不代表玩家当前状态。工具调用 `IsTeleportActivated` 查询玩家的 TeleportRecord，以解锁前后的查询结果判断状态变化；它不会写入该记录。

PlayerController 从当前连接的 ActorChannel 查找，再取得 Pawn 和 Movement。场景筛选使用配置中的 level 与当前 World 名称匹配，异场景点直接跳过，不自动切图。

## 原生调用与线程上下文

工具通过 `PTRACE_SEIZE` 和硬件执行断点，寻找在 `TickDispatch` 中处理当前 driver 的线程。只凭线程名称不能确定调用对象正确。

| 用途 | RVA |
|---|---:|
| TickDispatch | `0x077E02E4` |
| IsTeleportActivated 原生实现 | `0x09CB92F8` |
| Server_ActivateTeleport 原生封装 | `0x0B7CDB00` |
| ServerMovePacked 原生封装 | `0x05446440` |
| 已解码移动响应处理 | `0x054C14AC` |

调用前保存通用寄存器、FP/SIMD、借用栈区和原硬件断点。借用区起点为 `(sp - 0x9000) & ~15`，备份 32 KiB；调用栈使用借用区 `+0x7800`，保持 16 字节对齐。

原生调用使用 `x0` 传对象、`x1` 传参数，并将 `x30` 设为保存的 PC，在该返回地址设断点。解锁参数是当前表项的 8 字节内存 FName，即 ComparisonIndex 和 Number。SDK 中的 exec thunk 与这里的原生封装地址不同。

## 替换一条移动消息

工具在 `ServerMovePacked` 入口等待当前 Pawn 的自然移动，仅接受 mode 为 1、压缩 flags 为 0、加速度近零的样本。位置取电话亭 XYZ，Z 再加 `--height-offset`，默认 91 个世界单位。

`PackedBits` 结构大小为 `0x118`；数据指针、有效位数和容量分别位于 `+0x80`、`+0x88`、`+0x8C`。数据指针为空时读取结构内联数据。

v1.1 将消息头复制到借用区 `+0x100`，重编码数据写入 `+0x400`，更新克隆消息的指针与长度，临时将入口的 `x1` 指向克隆。原消息缓冲不改写，也不依赖它原有的容量。

`pb_transform` 处理消息中的 new、pending、old 记录。它保留时间戳和其他字段的原始位，只重新量化 ClientLoc、计算所需位宽并写出。完成后复解析，核对目标坐标与输入边界。

自然移动 RPC 返回后，工具保存的是完成调用后的寄存器状态，再调用解锁封装。如果恢复到进入移动 RPC 前的状态，会造成重复执行。两条 RPC 按此顺序入队，但不要求处于同一个 UDP 包；移动 RPC 不可靠，不能将两者视为服务端原子操作。

## 恢复与成功判定

本地位置没有被修改，后续自然移动继续上报原位置。工具记录这些消息的 float 时间戳，等待 `ClientMoveResponsePacked` 中的 good 标志和完全一致的时间戳，不修改回包或丢弃校正。

单点成功需要同时满足：

- 解锁前查询为 false，解锁后查询为 true。
- 已观察到原位置自然上报，并收到对应时间戳的正常 ACK。

ACK 成功分支不带服务器 XYZ，因此日志证明的是该次移动获得确认。`results.csv` 中的 `activated_and_position_acknowledged` 表示本轮确认新增成功；`-1` 表示状态未知。退出码 0 表示流程正常结束，不代表所有跳过项都已激活。

## v1.1 修复与停止

v1 在一次实测中确认新增 6 点，第 7 点恢复上报获得 ACK 后，状态查询失败并以 rc=7 退出。v1.1 区分 `PTRACE_EVENT_STOP`、`TRAP_HWBKPT`、`TRAP_TRACE` 和真实信号，处理延迟中断，核对单步是否完成，并补充查询阶段、errno、实际 PC 和未知结果记录。旧日志不足以确定当时故障的唯一原因。

收到停止请求或遇到错误后，工具停止新增目标。若自然 RPC 尚未返回，先等待完成；若临时位置仍待确认，则尝试一次有时限的恢复观察，随后恢复上下文并脱离。`detach` 的 `ok`、`context_restored` 和最终 `summary.rc` 用于核对收尾是否成功。

这套借栈与线程控制实现依赖当前构建。版本、内存布局或线程状态变化后，需要重新核对；“静默”指不操作界面、不主动写本地角色位置，不代表没有校正或异常风险。
