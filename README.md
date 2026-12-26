# Q3Depth

Quest 3 / 3S 透视手臂实验模块 · 0.3.12

Q3Depth 是一个通过 Magisk 部署的 OpenXR API 图层。在虚拟主控室和兼容的前台应用中，它利用环境深度、手部与身体关节、Touch 控制器姿态寻找真实前景，让你在虚拟环境里看到自己的手和前臂。

**使用条件**为已取得 Root 并安装 Magisk 的 Quest 3（`eureka`）或 Quest 3S（`panther`），主用户 0。每个安装包只匹配一个机型和一个固件增量号。项目独立开发，未经 Meta 认证。

[构建与测试](docs/build.md) · [安装、使用与恢复](docs/usage.md) · [第三方依赖与许可](THIRD_PARTY.md)

## 在 GitHub 上构建可安装包

1. Fork 本仓库，在自己的仓库启用 Actions。维护者也可以直接在原仓库运行。
2. 打开 **Actions → Build Q3Depth → Run workflow**。选择 `Q3` 或 `Q3s`，填写与头显当前版本相同的完整 OTA ZIP 的公开 HTTPS 直链。建议同时填写来自可信来源的整包 SHA-256。
3. 在运行摘要里点击 **下载 Magisk 安装包**。文件名会标出型号和增量号，例如 `Q3Depth-0.3.12-Q3-52433670017700520.zip`。另一个以 `-source.zip` 结尾的文件是对应源码。
4. 在头显上使用 **Magisk → 模块 → 从本地安装** 选择下载的模块 ZIP，无需解压。安装后重启。升级系统前先停用模块，更新后重新构建匹配的版本。

支持 Android API 34 及以上的完整 A/B OTA。构建会校验固件并读取版本，不会刷写固件或把系统文件打进模块。**机型和版本匹配不能保证透视可用。** Q3s 和其他固件尚需真机验证。请先阅读[如何核对版本及保护私有链接](docs/build.md)和[恢复步骤](docs/usage.md)。

## 工作原理

模块在兼容会话获焦后请求高精度身体追踪（IOBT），根据可用关节和控制器姿态限定搜索范围，再从双眼深度图提取前景。Vulkan 或 OpenGL ES 3.1 计算着色器根据邻域覆盖率和深度生成双眼软边遮罩，系统 OpenXR 合成器负责合成透视图层。模块不会接管系统合成器。

Magisk 模块页的「操作」按钮可切换主控室和全局范围。全局模式会为识别出的兼容应用发布图层清单。加载器、权限、可用扩展和图形上下文都会影响结果。模块不修改应用 APK，不代授应用权限，不将相机画面、深度图或关节坐标写入文件或上传。

## 已知问题

- 透视手臂仍可能短暂消失或反复闪烁。按键面深度缺失较大时，控制器可能显示不全。
- 部分应用不加载隐式图层，或无法提供环境深度、显式混合及两个空闲图层。此时保留应用画面。
- 主控室的手可能盖住菜单文字。OpenGL ES 路径不读取游戏虚拟场景深度，前后遮挡可能不准。

## 开发入口

在 Linux 上准备 C11 编译器即可运行默认主机测试。测试以模拟环境运行，无需连接头显或安装 Meta SDK。

```sh
sh tests/test.sh
python3 tests/firmware_test.py
```

默认构建使用项目自己的着色器，无需 Meta SDK。使用 Android NDK 和着色器工具即可在本地编译。命令见[构建指南](docs/build.md)。

| 目录 | 内容 |
| --- | --- |
| [native](native/) | OpenXR 图层、深度分割、追踪和渲染 |
| [native/shaders](native/shaders/) | 深度读取、软边滤波和场景遮挡 |
| [module](module/) | Magisk 模块、范围切换与恢复脚本 |
| [tools](tools/) | OTA 校验、着色器生成、编译和打包 |
| [tests](tests/) | OpenXR 模拟、深度、图形后端与脚本回归测试 |
| [third_party](third_party/) | Khronos OpenXR 和 Vulkan 头文件及许可 |

## 许可证

Copyright © 2026 Q3Depth contributors.

本项目原创代码和文档按 [GNU General Public License 第 3 版](LICENSE) 授权，仅限此版本（`GPL-3.0-only`），不提供任何担保。第三方材料保留各自许可。分发编译版时请同时提供对应源码及构建方式。可选的本地 SDK 构建涉及额外许可，详见[第三方声明](THIRD_PARTY.md)。
