# 参与 Wyrm 开发

欢迎改进 Wyrm。先选最小的构建配置：核心改动从 `core` 开始；图形模块、示例和游戏再选对应预设。需要 CMake 3.27+、C++20 编译器和 GLM；Vulkan 配置还需要可用的 Vulkan 驱动/设备。

## Linux

Linux 桌面构建需要 X11 开发头文件（X11、XRandR、Xinerama、XKB、Xcursor、XInput、X Shape）和 Wayland 开发依赖（`wayland-client`、`wayland-cursor`、`wayland-egl`、`xkbcommon`、`wayland-scanner`）。离线配置时，需将所有相关固定依赖归档放入 `WYRM_SOURCE_CACHE_DIR` 指定的目录。

## 选择模块与程序

当前预设为 `core`、`hello`、`moonwake` 和 `bellrunner`。需要自选时，可用 `WYRM_MODULES` 选择库模块、`WYRM_EXAMPLES` 选择程序：

```sh
cmake -S . -B build/offscreen -DWYRM_EXAMPLES='moonwake;bellrunner'
cmake --build build/offscreen
```

该配置不启用 `platform`，两个游戏会以离屏方式运行；仍需要可用的 Vulkan 驱动和设备。若构建包含 `platform`，游戏可用 `--headless` 在运行时选择离屏模式。

## 配置、构建与测试

`core` 只构建 CPU 核心，不需要 Vulkan 或显示器：

```sh
cmake --preset core
cmake --build --preset core
ctest --preset core
```

测试按启用的模块注册。图形和游戏测试通过离屏 Vulkan 渲染，不需要 `DISPLAY` 或 `WAYLAND_DISPLAY`，但仍需要 Vulkan 驱动。

确定性测试会用相同参数运行游戏两次，检查输出 PNG 字节完全一致；游戏测试还会比较状态摘要。分别通过 `cmake --preset moonwake` 或 `cmake --preset bellrunner` 配置、构建后，可运行对应的 `ctest --preset moonwake` 或 `ctest --preset bellrunner`。

启用 Vulkan 验证层需要可用的 Vulkan 设备和 validation layer：

```sh
cmake --preset bellrunner -DWYRM_ENABLE_VALIDATION=ON
cmake --build --preset bellrunner
ctest --preset bellrunner
```

桌面 WSI 测试与普通离屏测试刻意分开，默认关闭。仅在**真实、隔离且可用的桌面显示会话**中开启并运行：

```sh
cmake --preset bellrunner -B build/wsi -DWYRM_TEST_DESKTOP_WSI=ON
cmake --build build/wsi --target desktop_test
ctest --test-dir build/wsi -R '^desktop_wsi$'
```

不要在无显示器的 CI 或共享桌面会话中运行 WSI 测试。该测试需要 `platform` 与 Render3D 模块，也需要 Vulkan 设备；显示会话和 Vulkan 是两项独立条件。

## Linux IME

构建 `platform` 时，Wyrm 会自动获取并构建固定的 GLFW PR #2130（revision `068858eece20cd6b6128f6f07a1d61f2dc2cbfaf`）；无需安装系统 GLFW 或手动构建。离线缓存中的 GLFW 归档名为 `glfw-068858eece20cd6b6128f6f07a1d61f2dc2cbfaf.tar.gz`。

调用 `ui.finish()` 后，将输入区域交给窗口：

```cpp
ui.finish();
window.setTextInputArea(ui.textInputArea());
```

X11 通常使用原生 XIM 的 over-the-spot 模式。Wayland 预编辑取决于 compositor 和输入法对 text-input 协议的支持；可用性与呈现行为因桌面环境而异。

## Public consumer

仓库中的 [`tests/consumer`](tests/consumer/) 是独立的 public consumer 示例：它以顶层 CMake 项目通过 `add_subdirectory` 引入 Wyrm，只链接公开目标，不依赖私有源码目录。可单独构建、运行它（需要 Vulkan 设备）：

```sh
cmake -S tests/consumer -B build/consumer
cmake --build build/consumer
build/consumer/wyrm_external_consumer examples/bellrunner/data/bell/runner.glb build/consumer/preview.png
```

## 示例与资源

游戏各自的 `README.md` 说明启动方式、控制、命令行参数和素材位置；可从 [examples](examples/) 目录浏览。
