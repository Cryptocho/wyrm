# 参与 Wyrm 开发

欢迎改进 Wyrm。先选最小的构建配置：核心改动从 `core` 开始；图形模块、示例和游戏再选对应预设。需要 CMake 3.27+、C++20 编译器和 GLM；Vulkan 配置还需要可用的 Vulkan 驱动/设备。离线配置时，可将已校验的固定依赖归档放入缓存目录，并通过 `WYRM_SOURCE_CACHE_DIR` 指定。

## 选择模块与程序

预设提供常用的构建组合；需要自选时，可分别用 `WYRM_MODULES` 选择库模块、`WYRM_EXAMPLES` 选择程序：

```sh
cmake -S . -B build/custom \
  -DWYRM_MODULES='render2d;render3d' \
  -DWYRM_EXAMPLES='moonwake;bellrunner'
cmake --build build/custom
```

预设决定配置和构建哪些目标；`--headless` 则是部分可执行程序的运行时选项，用于不创建窗口的离屏运行。它不替代 CMake 配置，也不免除 Vulkan 驱动/设备要求。

## 配置、构建与测试

`core` 只构建 CPU 核心，不需要 Vulkan 或显示器：

```sh
cmake --preset core
cmake --build --preset core
ctest --preset core
```

在 `triangle` 上开启 Vulkan 验证层，需要可用的 Vulkan 设备和 validation layer：

```sh
cmake --preset triangle -DWYRM_ENABLE_VALIDATION=ON
cmake --build --preset triangle
ctest --preset triangle
```

测试按启用的模块注册。图形和游戏测试通过离屏 Vulkan 渲染，不需要 `DISPLAY` 或 `WAYLAND_DISPLAY`，但仍需要 Vulkan 驱动。

确定性测试会用相同参数运行示例两次，检查输出 PNG 字节完全一致；游戏测试还会比较状态摘要。构建对应游戏后，运行 `ctest --preset moonwake` 或 `ctest --preset bellrunner`。

桌面 WSI 测试与普通离屏测试刻意分开，默认关闭。仅在**真实、隔离且可用的桌面显示会话**中开启并运行：

```sh
cmake --preset sun-archive -DWYRM_TEST_DESKTOP_WSI=ON
cmake --build --preset sun-archive
ctest --preset sun-archive -R '^desktop_wsi$'
```

不要在无显示器的 CI 或共享桌面会话中运行 WSI 测试。WSI 还需要 Vulkan 设备；显示会话和 Vulkan 是两项独立条件。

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

示例各自的 `README.md` 说明启动方式、控制、命令行参数和素材位置；可从 [examples](examples/) 目录浏览。Blender 资产生成器的用法见 [`tools/README.md`](tools/README.md)。
