# 第三方工具与数据

本仓库原创源码与文档由 cos30lll 以 [GPL-3.0-only](LICENSE) 发布。第三方代码、编译器运行时和游戏内容各自遵循原许可。

## DumpSDK

适配基于 [DreamFekk/Andriod_UnrealMemoryTools](https://github.com/DreamFekk/Andriod_UnrealMemoryTools)，原地址 `Andriod-AutoUEDump-GUI` 已重定向。上游作者为曦曦，MIT 原文保留在 [vendor/LICENSE](tools/dumpsdk/vendor/LICENSE)。来源信息见 [UPSTREAM.json](tools/dumpsdk/UPSTREAM.json)，其中 SHA 为 Git tree 标识。

`tools/dumpsdk/vendor/` 保留 CLI 构建所需源码与依赖，包含当前 Build ID 的 FName、FProperty、UFunction、对象数组、RowMap 适配及 CLI 入口；不包含上游 GUI 和 IDE 文件。

## 随源码附带的依赖

| 依赖 | 许可与来源 |
| --- | --- |
| KittyMemoryEx | [MIT](tools/dumpsdk/vendor/KittyMemoryEx/LICENSE)，Copyright (c) 2023 MJ；快照对应[上游 e2971f2](https://github.com/MJx0/KittyMemoryEx/tree/e2971f208e1a1d7013cde59e2c5272056250598c)，另有系统属性头和 miniz 边界检查修改 |
| fmt | [MIT 类许可](tools/dumpsdk/vendor/deps/fmt/LICENSE) |
| nlohmann/json 3.12.0 | [MIT](tools/dumpsdk/vendor/deps/nlohmann/LICENSE.MIT)，许可文件与[该版本](https://github.com/nlohmann/json/blob/v3.12.0/LICENSE.MIT)一致 |
| utfcpp | [Boost Software License 1.0](tools/dumpsdk/vendor/deps/utfcpp/LICENSE) |
| zip / miniz | [Unlicense](tools/dumpsdk/vendor/KittyMemoryEx/zip/UNLICENSE)及源文件内的 MIT 声明 |

DumpSDK 构建定义 `kNO_KEYSTONE`，不使用 Keystone。发布目录已移除未参与编译的 Keystone 头文件，不分发 Keystone 库。

## 成品与构建工具

`bin/yh_phone_all` 和 `bin/yh_dumpsdk` 保留原始成品，摘要见[测试记录](docs/VALIDATION.md)，对应源码随仓库发布。生产工具使用 Android/Linux 系统接口，不依赖 DumpSDK 的 C++ 库。

DumpSDK 静态链接 libc++ 和 libc++abi；NDK r26d 运行时许可分别保留为 [LLVM NOTICE](licenses/NDK-r26d-LLVM-NOTICE.txt)、[libunwind LICENSE](licenses/NDK-r26d-libunwind-LICENSE.TXT) 和 [sysroot NOTICE](licenses/NDK-r26d-SYSROOT-NOTICE.txt)。前后两份取自官方 NDK r26d，libunwind 原文取自其元数据指定的 [LLVM commit](https://github.com/llvm/llvm-project/blob/c4c5e79dd4b4c78eee7cffd9b0d7394b5bedcf12/libunwind/LICENSE.TXT)。构建依赖 Python、Android NDK r26d；工具链本体不随仓库分发。

## 游戏数据

仓库提供固定版本的结构、偏移和协议分析，不包含游戏 APK、SO、完整 SDK 导出、原始抓包、实际会话日志或账号凭据。SDK 与采集数据由使用者从自己的实例取得。

项目许可不授予游戏资源、商标或其他游戏内容的权利。本项目与游戏官方无关联。
