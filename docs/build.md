# 构建与测试

## 核对机型和固件

在电脑上连接已授权的头显，依次查询设备代号、固件增量号和 Android API 级别。

```sh
adb shell getprop ro.product.device
adb shell getprop ro.build.version.incremental
adb shell getprop ro.build.version.sdk
```

| 机型选项 | 产品 | 设备代号 |
| --- | --- | --- |
| `Q3` | Quest 3 | `eureka` |
| `Q3s` | Quest 3S | `panther` |

请使用与设备**当前增量号完全一致**的完整 A/B OTA ZIP。系统设置里的市场版本号（如 vXX）无法唯一确定增量号。模块面向 Android API 34 及以上、arm64、主用户 0 和 Magisk。

## GitHub Actions

将源码根目录的内容提交到 GitHub 仓库的默认分支，确保包含 [`.github/workflows/build.yml`](../.github/workflows/build.yml)。使用 Git 时请从本项目根目录操作，避免上传上级目录的固件、历史模块和录屏。若使用 Fork，请在自己的仓库先启用 Actions。运行手动工作流需要仓库写入权限。

在 **Actions → Build Q3Depth → Run workflow** 中填写下列参数。

| 输入框 | 填写内容 |
| --- | --- |
| `model` | 选择 `Q3` 或 `Q3s` |
| `firmware_url` | 可信来源的完整 OTA ZIP **公开 HTTPS 直链**。不能使用网盘分享页、需要登录的网页或差分升级包。 |
| `firmware_sha256` | 可选。建议从独立可信来源核对后填写完整 ZIP 的 64 位十六进制 SHA-256。 |

**保护私有链接。** 手动输入的参数可能出现在 GitHub 日志和运行记录中。带签名或访问令牌的链接请保存在 **Settings → Secrets and variables → Actions → New repository secret**，名称为 `FIRMWARE_URL`，运行时将链接输入框留空。仅在信任的分支使用 Secret。

构建成功后，在运行摘要或 Artifacts 下载文件名带机型和增量号的 ZIP，直接交给 Magisk。工作流以 `archive: false` 原样上传，无需解压。摘要另附 SHA-256 和对应源码。以 `-source.zip` 结尾的源码包不能安装。安装与恢复步骤见[使用指南](usage.md)。

### 固件起什么作用

[固件检查工具](../tools/firmware.py) 将 OTA 下载到临时目录，限制 8 GiB，核对 A/B 元数据、机型、构建指纹、增量号、API 级别以及 `payload.bin` 的长度和 SHA-256。若提供整包 SHA-256，还会校验 ZIP。工具不验证厂商数字签名。请自行确认固件来源和使用权限。

脚本只读取校验所需数据。固件不会被执行、刷入、放进模块或上传为产物。编译使用 Android NDK 的系统接口，将目标设备代号及增量号写入原生库、安装和启动检查。**这一步不会自动适配新固件的 OpenXR 行为。** 系统目录、权限、扩展或应用加载器有变化时，可能只在主控室运行，或无法提交透视画面。

## Linux 本地构建

从项目根目录执行命令。准备 Python 3.9+、Android NDK（`aarch64-linux-android34-clang`）、glslangValidator 12.0.0、spirv-val 和 SPIRV-Cross 2021.01.15+1.3.239.0。转换脚本依赖这些版本的输出格式。Ubuntu 24.04 x86-64 上可按工作流的方式安装着色器工具，脚本会检查下载包的 SHA-256。

```sh
sh tools/setup_shaders.sh "$PWD/build/shader-tools"
export PATH="$PWD/build/shader-tools/usr/bin:$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin:$PATH"
```

用本地完整 OTA 确定目标，示例中的 `model` 和路径按实际设备填写。

```sh
set -e
model=Q3
build=$(python3 tools/firmware.py --model "$model" --file /path/to/ota.zip)
python3 tools/build.py --model "$model" --incremental "$build"
python3 tests/package_test.py "$model" "$build"
```

提供环境变量 `FIRMWARE_URL` 后可省略 `--file`，也可设置 `FIRMWARE_SHA256`。已知目标参数的发布者可以从安装包文件名取得 `--model` 与 `--incremental`，直接用源码重建，无需重新分发 OTA。

构建结果在 `dist/`。不指定机型及增量号时保留历史本地目标 Quest 3 / `52433670017700520`，此时产生 `Q3Depth-0.3.12-Quest3.zip`。只有这个本地目标支持原有的 `python3 tools/temporary.py` 免重启脚本。

也可向 `tools/build.py` 传入 `--zig /path/to/zig --libs /path/to/android-arm64-libs` 使用 Zig 0.14.1。本地链接目录需包含 Android arm64 的 `libc.so`、`libm.so`、`liblog.so`、`libvulkan.so`、`libEGL.so` 和 `libGLESv3.so`。链接库不随模块分发。

### 可选的本地 SDK 路径

默认使用开源的 `q3-soft` 滤波器，按 3×3 邻域的有效前景覆盖率和逆深度计算遮罩。原有 `meta-soft` 路径仅在显式传入 `--meta-sdk /path/to/package` 时启用，需自行取得 [Meta XR Core SDK](https://developers.meta.com/horizon/downloads/package/meta-xr-core-sdk/) 210.0.0，核对[适用条款](../THIRD_PARTY.md)。目录应包含 `Shaders/` 和 `package.json`。两条路径都会重新生成对应的 Vulkan 和 OpenGL ES 着色器。请将含 SDK 的构建与公开分发的模块分开保存。

## 测试和源码打包

下列命令无需固件、SDK 或连接头显。主机测试需要 C11 编译器，可指定 `CC=clang` 或 `ZIG=/path/to/zig`。

```sh
sh tests/test.sh
python3 tests/firmware_test.py
python3 tests/installed_test.py
python3 tools/build.py --source-only
```

安装及回滚测试默认使用模拟数据，也可将可信的历史包放在 `dist/legacy/`。源码包 `dist/Q3Depth-0.3.12-source.zip` 包含工作流，排除生成的着色器头文件、动态库、固件和设备数据。

本地构建生成着色器后，可以在有 Vulkan 和 EGL/GLES 开发库及驱动的机器上做像素回归，支持 Mesa 离屏软件渲染。

```sh
TEST_VULKAN=1 EGL_PLATFORM=surfaceless TEST_GLES=1 sh tests/test.sh
```

可用 `VK_LIBDIR`、`GL_INCDIR`、`GL_LIBDIR` 指定额外搜索路径。生成旧版免重启脚本后可运行 `python3 tests/temporary_test.py`。软件渲染和安装模拟无法确认头显上的效果、稳定性或帧率。
