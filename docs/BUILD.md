# 构建与使用

## 运行环境

- Android 11+、ARM64、Root，内核允许 ptrace 和硬件断点。
- 游戏包名：`com.hottagames.yh.laohu`。
- 模块：`libUnreal.so`；Build ID：`dbe793ec2d7c0db49f33e6750664e1f5ef16edf2`。
- 进入大世界，角色站在普通地面静止；处理期间不要切人、切场景、游泳或驾驶载具。

程序启动时检查 Build ID，重新查找进程、模块基址、对象和线程。其他构建需要重新适配。解锁范围限于当前配置表内、同场景的 `MapTransfer_` 电话亭，不包含自动切图。

## 运行与停止

将包含 `bin/` 和两个 shell 脚本的完整目录放到 `/sdcard/Download/yh-phone-unlock`：

```sh
# 默认逐个处理符合条件的未激活点
su -c 'sh /sdcard/Download/yh-phone-unlock/执行.sh'

# 最多处理一个点
su -c 'sh /sdcard/Download/yh-phone-unlock/执行.sh --limit 1'

# 查询当前状态
su -c 'sh /sdcard/Download/yh-phone-unlock/执行.sh --query'

# 指定电话亭，已激活则跳过
su -c 'sh /sdcard/Download/yh-phone-unlock/执行.sh --only MapTransfer_00501'

# 请求停止，等待当前调用和位置确认结束
su -c 'sh /sdcard/Download/yh-phone-unlock/停止.sh'
```

`--query` 也会附加进程并调用原生查询函数。`--wait-ms` 默认 2500，范围 1500–10000；`--height-offset` 默认 91，范围为 -500 至 500，单位是游戏世界单位。

运行目录可以改名或移动，脚本按自身位置查找 `bin/yh_phone_all`。可执行文件和运行锁位于 `/data/local/tmp/AutoUEDump-yh-20261204/phone_all/`；不要同时运行其他副本或抓包器。停止脚本只向本工具发送 SIGTERM，保留时间供其恢复上下文并脱离进程。

## 查看结果

每次运行生成 `日志/日期-时间-PID/`，包含 `results.csv`、`events.jsonl` 和二进制发送记录 `send.bin`。

| 记录 | 含义 |
| --- | --- |
| `activated_and_position_acknowledged` | 激活查询由 false 变为 true，原位置移动已收到正常 ACK |
| `status_query_after_error` | 后查询失败，激活结果未知 |
| `original_position_ack` / `point_restore` | 原位置移动时间戳获确认，响应本身不包含服务器坐标 |
| `query_failed` / `trace_error` | 查询阶段、errno、停止类型和地址等诊断 |
| `detach` | 上下文恢复与脱离结果 |
| `summary` | 处理计数、未知结果、取消状态及退出码 |

CSV 中的 `-1` 表示未知。退出码 0 表示本轮流程正常结束，跳过的点和任务前置仍需另行查看。不要通过强杀工具跳过收尾；收到服务器校正或发生会话变化时，应停止继续处理。

## 从源码构建

需要 Python 3、Android NDK r26d（`26.3.11579264`）。在仓库根目录执行：

```sh
python3 scripts/build.py all --ndk /path/to/android-ndk
```

Windows 示例：

```powershell
python scripts/build.py all --ndk C:\Android\ndk\26.3.11579264
```

也可设置 `ANDROID_NDK_HOME` 或 `ANDROID_NDK_ROOT`，省略 `--ndk`。目标可选 `phone`、`capture`、`snapshot`、`dumpsdk`、`all`；不指定时只构建 `phone`。

| 目标 | 输出文件 | 用途 |
| --- | --- | --- |
| `phone` | `yh_phone_all` | 电话亭解锁 |
| `capture` | `yh_packet_capture` | 研究阶段抓取内存封包 |
| `snapshot` | `yh_live_snapshot` | 读取对象和内存快照 |
| `dumpsdk` | `yh_dumpsdk` | 导出适配后的 SDK |

输出统一位于 `build/android/`，日志为 `build/android/build.log`。编译使用 Android API 30，产物为 ARM64 PIE；`bin/` 中的原成品不会被覆盖。不同工具链和编译路径会改变文件摘要，重编译文件的实机状态见[测试记录](VALIDATION.md)。

ARM64 Ubuntu 可使用 clang 18 配合 NDK sysroot：

```sh
python3 scripts/build.py all --ndk /path/to/android-ndk --system-clang
```

生产工具运行不依赖 Python、DumpSDK 或离线解析脚本。它们用于构建和研究，具体入口见[协议分析](PROTOCOL.md)。

## 文件校验

```sh
python3 scripts/verify.py
```

此命令核对 `manifest.json` 中的文件大小和 SHA-256，解析 Python 语法，并检查原解锁成品摘要。`SHA256SUMS` 提供同一份逐文件摘要。自行修改文件后，可用 `scripts/make_manifest.py` 重新生成清单；重新生成不能代替核对下载文件。
