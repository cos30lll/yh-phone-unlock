# 异环电话亭静默解锁 [ECAPI 中转站](https://ecmod.zhake.win)的许愿编程生成

《异环》Android 版的 Root 电话亭解锁工具。读取当前配置表，逐个处理同场景内未激活的电话亭；通过内存中的移动参数和原生 RPC 完成解锁，无需手动操作电话亭界面，不写入本地角色位置。

当前版本为 `v1.1`，已完成实机验收。本版调整了停止事件、硬件断点与单步状态的处理，补齐查询诊断和未知结果记录。仅适配指定的 `libUnreal.so` 构建，版本信息见 [BUILD_ID.txt](BUILD_ID.txt)。

## 怎么用

运行需要 Android 11+、ARM64、Root，以及内核允许 ptrace 和硬件断点。将仓库放到 `/sdcard/Download/yh-phone-unlock`，进入大世界，保持角色站在普通地面不动，再执行：

```sh
su -c 'sh /sdcard/Download/yh-phone-unlock/执行.sh'
```

原成品在 `bin/`，停止时使用 `停止.sh`。处理范围是当前已加载配置中的同场景 `MapTransfer_` 电话亭；“静默”指操作方式，不代表绕过检测。参数、日志和适配范围见[构建与使用](docs/BUILD.md)。

构建需要 Python 3 和 Android NDK r26d：

```sh
python3 scripts/build.py all --ndk /path/to/android-ndk
```

## 文档

- [构建与使用](docs/BUILD.md) · [实现原理](docs/ARCHITECTURE.md)
- [协议分析](docs/PROTOCOL.md) · [测试记录](docs/VALIDATION.md)
- [第三方工具与数据](THIRD_PARTY.md)

整个项目都通过 [ECAPI 中转站](https://ecmod.zhake.win)的许愿编程完成。

Copyright (C) 2026 cos30lll。原创源码与文档采用 [GPL-3.0-only](LICENSE)，第三方代码保留各自许可。
