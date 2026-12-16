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

`validation` 会构建离屏 Vulkan 验证配置并运行相应测试，需要 Vulkan 设备和 Vulkan validation layer：

```sh
cmake --preset validation
cmake --build --preset validation
ctest --preset validation
```

测试按所启用的模块注册。图形、游戏和 PNG 确定性测试通过离屏 Vulkan 渲染；测试环境会清除显示会话变量，不会打开桌面窗口。因此「无显示器」不等于「无需 Vulkan 驱动」。图形测试可在无 `DISPLAY` / `WAYLAND_DISPLAY` 的环境运行，但仍要求 Vulkan 能正常工作。`headless` 预设用于构建离屏三角形示例；运行游戏时的 `--headless` 是另一回事，见各游戏说明。

确定性测试会用相同参数运行示例两次，检查输出 PNG 字节完全一致；游戏测试还会比较状态摘要。运行启用相关模块的测试预设（例如 `ctest --preset game-2d` 或 `ctest --preset game-3d`）即可执行这些检查。

桌面 WSI 测试与普通离屏测试刻意分开，默认关闭。仅在**真实、隔离且可用的桌面显示会话**中开启并运行：

```sh
cmake --preset desktop -DWYRM_TEST_DESKTOP_WSI=ON
cmake --build --preset desktop
ctest --preset desktop -R '^desktop_wsi$'
```

不要在无显示器的 CI 或共享桌面会话中运行 WSI 测试。WSI 还需要 Vulkan 设备；显示会话和 Vulkan 是两项独立条件。

## Public consumer

仓库中的 [`tests/consumer`](tests/consumer/) 是独立的 public consumer 示例：它以顶层 CMake 项目通过 `add_subdirectory` 引入 Wyrm，只链接公开目标，不依赖私有源码目录。可单独构建、运行它（需要 Vulkan 设备）：

```sh
cmake -S tests/consumer -B build/consumer
cmake --build build/consumer
build/consumer/wyrm_external_consumer examples/bellrunner/data/bell/runner.glb build/consumer/preview.png
```

## 示例与资源

示例各自的 `README.md` 说明启动方式、控制、命令行参数和素材位置；可从 [examples](examples/) 目录浏览。Blender 资产生成器的用法见 [`tools/README.md`](tools/README.md)。
