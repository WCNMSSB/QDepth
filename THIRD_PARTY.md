# 第三方依赖与许可

[GPL-3.0-only](LICENSE) 适用于 Q3Depth 原创代码和文档。下列第三方材料保留各自许可。

| 依赖 | 来源与范围 | 许可 |
| --- | --- | --- |
| OpenXR | [Khronos OpenXR SDK](https://github.com/KhronosGroup/OpenXR-SDK)，主要头文件报告 API 1.1.46，`q3_body.h` 补充部分 1.1.65 声明 | 上游标注 Apache-2.0 OR MIT，采用随附的 [MIT 文本](third_party/openxr/LICENSE.txt) |
| Vulkan | [Vulkan-Headers 1.2.162](third_party/vulkan/README.md) | [Apache-2.0](third_party/vulkan/LICENSE.txt) |
| Meta XR Core SDK（可选） | 210.0.0，仅在显式指定 `--meta-sdk` 时读取开发者本地的两个文件 | [SDK 许可声明](module/LICENSE-Meta.md) 与 [Meta SDK 协议](https://developers.meta.com/horizon/licenses/oculussdk/) |

## 公开构建与分发

GitHub Actions 和默认本地构建使用项目自有的软边滤波着色器。构建使用 Android NDK 链接系统接口，安装时调用设备上的 Magisk。公开模块不包含 Meta SDK、SDK 派生着色器、OTA 镜像、固件库或 Magisk 程序。模块附有 [GPLv3 全文](LICENSE)、[OpenXR 许可及声明](module/NOTICE.txt)和 [Vulkan 许可文本](module/LICENSE-Vulkan.txt)。

发布编译版时请在相同位置提供匹配的完整源码、构建脚本及机型和增量号，并保留许可与版权声明。工作流会分别上传安装包和对应源码。将安装包转存到 Releases 等长期下载位置时，请同步提供源码，避免仅链接到会过期的 Actions 产物。

## 可选的本地 SDK 构建

指定 `--meta-sdk` 后，工具从本地 SDK 的 `Shaders/EnvironmentDepth/Resources/DepthPreprocessing.shader` 和 `Shaders/EnvironmentDepth/EnvironmentOcclusion.cginc` 读取函数，编译到动态库中。此时安装包和以它生成的临时脚本均含 SDK 派生代码，并附有 [Meta 说明](module/NOTICE-Meta.txt)和许可声明。

Meta SDK 协议第 1.2.8 条限制以使 SDK 或 Meta 受开源许可等约束的方式使用或再分发 SDK。第 1.2.1、1.3 条也涉及修改和再分发。请核对取得 SDK 时适用的协议。仓库不授予 SDK 权利，也没有提供额外的链接例外。在确认能同时满足 SDK 条款和 GPLv3 要求前，请勿公开分发此类混合产物。
