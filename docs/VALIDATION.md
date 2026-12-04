# 测试记录

## 实机验收

`v1.1` 已完成实机验收，结果由项目作者确认。对应原成品为 `bin/yh_phone_all`，适配的 Build ID 为 `dbe793ec2d7c0db49f33e6750664e1f5ef16edf2`。

原成品 SHA-256：

```text
yh_phone_all
747d75dfb8405f3c580e17e6ea665be142df17a6c00ce012e3333445e529708c

yh_dumpsdk
d2f2526de4a244c9fdb10aad1fc5af7970b02ee0d5e705f644a8dc462866df13
```

验收范围为该构建当前加载配置中的同场景电话亭。现有验收资料未提供逐点计数；重登保留、其他场景、任务前置、设备与游戏版本不在已确认范围内。

## 实现过程中的验证

| 项目 | 结果 |
| --- | --- |
| DumpSDK | CLI 动态导出成功，布局修正见[协议分析](PROTOCOL.md) |
| 封包解析 | 2,757 个真实收发包按有效位重编码一致；属性和子对象业务尚未全部还原 |
| 单点对照 | 仅调用激活 RPC 时状态未变；临时位置参数配合激活 RPC 后 false→true，原位置自然移动收到 ACK |
| v1 | 确认新增 6 点，随后一次后查询失败并以 rc=7 退出，该点结果未知 |
| v1.1 | 修正停止事件、硬件断点和单步处理，补齐查询诊断及未知结果记录；后续实机验收通过 |

移动 ACK 确认的是时间戳，不是服务器内部坐标。源码不写本地角色 Transform，但实际画面仍可能受到服务器校正影响。

## 构建检查

2026-12-04，在 Windows x86_64 上使用官方 Android NDK r26d 执行：

```sh
python scripts/build.py all --ndk <NDK路径> -j 4
```

解锁、抓包、快照、DumpSDK 四个目标均构建成功，产物为 ELF64 AArch64 PIE，解释器为 `/system/bin/linker64`。DumpSDK 链接阶段有一条 `-nostdinc++` 未使用警告。

此前的 ARM64 Ubuntu / clang 18 / NDK sysroot 构建也已通过全部四个目标。macOS 构建尚未验证。

本次重编译文件留在 `build/`，没有替换原成品，也未进行实机测试。原成品、生产代码和研究代码的内容保留；补充第三方许可、移除未使用的依赖头文件后，文件清单随发布版本更新。

## 自动构建与公开文件

[2026-12-04 的 GitHub Actions 检查](https://github.com/cos30lll/yh-phone-unlock/actions/runs/47311096679)已通过。Windows、Linux 均完成 125 个清单文件校验、Python 语法检查和四个 ARM64 目标的构建；构建后再次核对原文件，结果一致。

公开仓库可匿名克隆，127 个发布文件与本地提交逐字节一致。[SOURCE_BASELINE.json](../SOURCE_BASELINE.json)记录生产源码、研究源码、构建脚本、运行脚本和原成品的输入摘要。原包未使用的 11 个 Keystone 头文件已移除；其余第三方代码未改，仅补齐许可材料。
