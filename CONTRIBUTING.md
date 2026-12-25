# 参与 Wyrm 开发

需要 CMake 3.27+ 和 C++20 工具链。CMake 优先使用兼容的系统包；缺少依赖时，会下载固定版本的 GitHub 源码或工具。联网配置无需手动安装这些库，也不需要 Vulkan SDK 安装包。离线配置见[离线构建](#离线构建)。

## Linux

Ubuntu 桌面构建需要编译工具及 GLFW 所需的 X11/Wayland 开发头文件和协议工具：

```sh
sudo apt-get update
sudo apt-get install --yes build-essential cmake ninja-build pkg-config \
  libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libxext-dev \
  libwayland-dev libwayland-bin wayland-protocols libxkbcommon-dev
```

按 [Quick Start](README.md#quick-start) 配置和构建。无需手动安装 Vulkan SDK；运行桌面程序仍需要系统 Vulkan loader/驱动和可用的显示会话。Lavapipe 等软件 Vulkan 驱动也可用于离屏或 CI 渲染。只构建不含 `platform` 的模块时，不需要 X11/Wayland 桌面开发文件。

## Windows x64

使用带 **Desktop development with C++** 和 Windows SDK 的 Visual Studio 2022，在 x64 Developer PowerShell 中构建；还需 CMake 3.27+ 和 Ninja。CMake 自动查找系统包并为缺失依赖使用固定 GitHub 来源，无需 vcpkg 或 Vulkan SDK 安装包。

```powershell
cmake --preset hello -G Ninja
cmake --build --preset hello
.\build\hello\wyrm_hello.exe
```

桌面运行需要支持 Vulkan 的现代显卡驱动。游戏发布文件夹包含运行所需 DLL、字体和游戏数据；请整体保留该目录。

## 配置、构建与测试

`core` 是不需要 Vulkan 或显示器的 CPU-only 配置：

```sh
cmake --preset core
cmake --build --preset core
ctest --preset core
```

预设 `hello`、`moonwake` 和 `bellrunner` 可按需构建。也可以通过 `WYRM_MODULES` 选择库模块、`WYRM_EXAMPLES` 选择程序：

```sh
cmake -S . -B build/offscreen -DWYRM_EXAMPLES='moonwake;bellrunner'
cmake --build build/offscreen
```

省略 `platform` 可离屏运行示例；仍需要 Vulkan 设备，硬件设备或软件驱动均可。Vulkan 测试同样需要可用的驱动。桌面 WSI 测试默认关闭，只能在隔离且可用的真实桌面会话中运行；不要在无显示器的 CI 或共享桌面中启用它。

## 并行工作树与集成

库贡献者可按独立模块拆任务；游戏侧例如飞船小样可拆给三个子代理：逻辑模块按约定的 tick 语义输出 pose/thrust 和事件，渲染模块消费状态绘制，音频模块消费事件播 SFX。先约定稳定的数据/事件接口，每个共享接口只设一个 owner，各模块自测；一个 shell owner 负责输入、推进 tick 和 present。工作树只是开发隔离，运行时仍由同一线程串行访问 GPU。

从 Wyrm 仓库根目录创建两个独立分支和工作树，分别构建、测试 audio 与 render3d。两组命令可在各自工作目录并行执行：

```sh
git worktree add -b work/audio ../wyrm-audio HEAD
git worktree add -b work/render3d ../wyrm-render3d HEAD

cmake -S ../wyrm-audio -B ../build/audio -DBUILD_TESTING=ON -DWYRM_MODULES=audio
cmake --build ../build/audio --parallel 2
ctest --test-dir ../build/audio --output-on-failure --no-tests=error

cmake -S ../wyrm-render3d -B ../build/render3d -DBUILD_TESTING=ON -DWYRM_MODULES=render3d
cmake --build ../build/render3d --parallel 2
ctest --test-dir ../build/render3d --output-on-failure --no-tests=error
```

各自提交后，将两个分支依次合并进主线，再用新构建目录启用两边模块并重跑测试；最后从合并后的 Wyrm checkout 重建独立 consumer：

```sh
git switch main
git merge --no-ff work/audio
git merge --no-ff work/render3d

cmake -S . -B build/integrated -DBUILD_TESTING=ON '-DWYRM_MODULES=audio;render3d'
cmake --build build/integrated --parallel 2
ctest --test-dir build/integrated --output-on-failure --no-tests=error

cmake -S tests/consumer -B build/consumer-merged
cmake --build build/consumer-merged --parallel 2
build/consumer-merged/wyrm_external_consumer \
  examples/bellrunner/data/bell/runner.glb build/consumer-merged/preview.png
```

实际的集成摩擦在共享公共头文件、renderer 帧路径和 `tests/CMakeLists.txt` 注册；合并后在主线重跑集成测试。游戏树若通过 sibling `../wyrm` 引入库，移动后要确认它指向预期的 checkout，并用新的 CMake build 目录配置；完整的只读 `WYRM_SOURCE_CACHE_DIR` 归档缓存可共享。

## 离线构建

联网配置时，CMake 会下载所选模块需要的固定归档，包括源码和二进制工具。将这些归档按原文件名放入本地缓存目录，并通过 `WYRM_SOURCE_CACHE_DIR` 指定该目录；配置时如果缺少所需归档会直接报错，不会联网补取：

```sh
cmake --preset hello -DWYRM_SOURCE_CACHE_DIR=/path/to/source-cache
```

也可设置同名环境变量。只需缓存所选模块实际使用的来源。

## Linux IME

桌面模块使用带输入法支持的固定 GLFW 实现。调用 `ui.finish()` 后，将输入区域交给窗口：

```cpp
ui.finish();
window.setTextInputArea(ui.textInputArea());
```

X11 通常使用原生 XIM；Wayland 预编辑取决于 compositor 和输入法对 text-input 协议的支持。

## Public consumer

[`tests/consumer`](tests/consumer/) 展示独立 CMake 项目通过 `add_subdirectory` 使用公开目标。构建和运行它需要 Vulkan 设备：

```sh
cmake -S tests/consumer -B build/consumer
cmake --build build/consumer
build/consumer/wyrm_external_consumer examples/bellrunner/data/bell/runner.glb build/consumer/preview.png
```

游戏素材、控制和运行选项见 [Moonwake](examples/moonwake/README.md) 与 [Bellrunner](examples/bellrunner/README.md)。
