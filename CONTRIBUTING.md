# 参与 Wyrm 开发

欢迎改进 Wyrm。先选最小的构建配置：核心改动从 `core` 开始；图形模块、示例和游戏再选对应预设。需要 CMake 3.27+、C++20 编译器和 GLM；Vulkan 配置还需要可用的 Vulkan 驱动/设备。离线配置时，可将已校验的固定依赖归档放入缓存目录，并通过 `WYRM_SOURCE_CACHE_DIR` 指定。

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

## 可选：Linux IME 实验支持

标准 GLFW 3.4 只向应用提供已提交的文本。需要预编辑文本时，可在本地构建固定的 GLFW PR #2130（不安装到系统）：

```sh
mkdir -p build/ime
curl -L https://github.com/glfw/glfw/archive/068858eece20cd6b6128f6f07a1d61f2dc2cbfaf.tar.gz \
  -o build/ime/glfw-2130.tar.gz
tar -xf build/ime/glfw-2130.tar.gz -C build/ime
cmake -S build/ime/glfw-068858eece20cd6b6128f6f07a1d61f2dc2cbfaf \
  -B build/ime/glfw-2130-build \
  -DCMAKE_INSTALL_PREFIX="$PWD/build/ime/prefix" \
  -DBUILD_SHARED_LIBS=OFF \
  -DGLFW_BUILD_X11=ON -DGLFW_BUILD_WAYLAND=ON \
  -DGLFW_BUILD_EXAMPLES=OFF -DGLFW_BUILD_TESTS=OFF -DGLFW_BUILD_DOCS=OFF
cmake --build build/ime/glfw-2130-build
cmake --install build/ime/glfw-2130-build

# 使用全新的 Wyrm 构建目录
cmake -S . -B build/ime/wyrm-ime-build-2130 \
  -DCMAKE_PREFIX_PATH="$PWD/build/ime/prefix" \
  -DWYRM_MODULES='platform;ui'
```

调用 `ui.finish()` 后，将输入区域交给窗口：

```cpp
ui.finish();
window.setTextInputArea(ui.textInputArea());
```

X11 默认使用 over-the-spot，由原生 XIM/输入法绘制预编辑文本；Wayland 则通过 compositor 提供的 text-input 协议传递预编辑文本，应用负责绘制。两种后端行为不同。

## Public consumer

仓库中的 [`tests/consumer`](tests/consumer/) 是独立的 public consumer 示例：它以顶层 CMake 项目通过 `add_subdirectory` 引入 Wyrm，只链接公开目标，不依赖私有源码目录。可单独构建、运行它（需要 Vulkan 设备）：

```sh
cmake -S tests/consumer -B build/consumer
cmake --build build/consumer
build/consumer/wyrm_external_consumer examples/bellrunner/data/bell/runner.glb build/consumer/preview.png
```

## 示例与资源

游戏各自的 `README.md` 说明启动方式、控制、命令行参数和素材位置；可从 [examples](examples/) 目录浏览。
