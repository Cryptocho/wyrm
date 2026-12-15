# Sun Archive：运行、迭代与复现

本指南以 Linux、C++20、CMake/Ninja、Vulkan 为目标。它说明如何运行实时桌面版、从源码生成资产、复现 A/B/C 对照，以及把 GLB 接入自己的 Wyrm 程序。**构建产物、证据和生成的 GLB 均在 `build/` 下，不随 Git 源码提供；干净检出后先生成它们。**

## 1. Linux Release 桌面快速开始

从干净检出开始；以下命令使用仓库的 Release 预设。默认启动是程序化场景 B；关闭窗口后生成五个 C 组件，再从同一个 Release 程序启动 C：

```bash
git clone https://github.com/Cryptocho/wyrm.git
cd wyrm

uv venv --python 3.12.14 build/venv
uv pip install --python build/venv/bin/python 'Pillow==13.0.0' 'numpy==2.5.5'
PY=build/venv/bin/python

cmake --preset archive-current
cmake --build --preset archive-current --parallel 5
./build/archive-current/wyrm_desktop             # B：原有 C++ 程序化场景

"$PY" tools/build_assets.py --blender blender-4.5 --output build/assets
./build/archive-current/wyrm_desktop --assets build/assets  # C：替换为 Blender GLB
```

`archive-current` 是 Release、关闭验证层/CTest 的桌面构建，启用 3D、混合、桌面和 GLB 导入器。桌面窗口使用当前 Linux X11/Wayland 会话；WASD 移动，Q/E 升降，方向键转向，Shift 加速，Esc 退出。若只需确认离屏程序能运行，可用 `./build/archive-current/wyrm_showcase_3d --headless --scene 3d --frames 2 --self-test --screenshot build/preview.png`。

资产生成只需在**制作/修改资产时**运行 Blender。常规 Wyrm 程序加载既有 GLB 不启动 Blender，也不调用 Python；加载 GLB 的可选 C++ `wyrm::assets` 模块仍须在构建时启用。

## 2. 工具链、依赖与隔离

### 系统构建依赖

- C++20 工具链；CMake **≥ 3.27**；Ninja。
- Vulkan 开发包/loader，CMake 查找 Vulkan **1.4.363**；匹配运行时 Vulkan ICD/GPU 驱动。编译 Shader 还需要 `glslang` CMake package、`slangc` 和 `spirv-val`。
- 3D 需要 GLM；桌面额外需要 GLFW **≥ 3.4**（优先 CMake package，Linux 也可经 `pkg-config` 查找）。`core` 本身不依赖 Vulkan；`2d`/`3d`/`desktop` 需要图形依赖。
- `WYRM_SOURCE_CACHE_DIR` 是可选项。若设置，它必须指向包含指定文件名的本地源归档；CMake 会逐个验证 SHA-256，缺文件/校验不符即失败。未设置时，CMake 在构建目录下载并验证固定归档。不要把令牌或个人环境设置写进清单。

仓库对下载源使用 `cmake/WyrmPinnedSources.cmake` / `cmake/WyrmFastgltf.cmake` 中的版本和 SHA-256 固定值：

| 依赖 | 固定版本/提交 | SHA-256 |
| --- | --- | --- |
| LightweightVK | 1.4.14 | `a54138acf941a3a3c2b36f911c94723b30beee1630433b2efe982050c1a56013` |
| ldrutils | `e30c3e56be2c676f6f81b1973924270ce82797cb` | `ae2ddd5f9a582a512b4b9ca945d6f26e90820d39ad1e6e8545a69b4608d6ed88` |
| volk | `7f46f79751d7e3b3a6df20e38d3e3986585bcdf4` | `ace5d5cc96ea77f40517eb12034373b04cdca42b50f72c9abd42d51be1bc9ca3` |
| Vulkan Memory Allocator | 3.4.0 | `822aa850c6ce77346ae96a8a1d351d52e77e85929f35363849a0a4e638e0a2a1` |
| SPIRV-Reflect | `563dc9a16d0e86145e12a66bb61f0695ca4a14b9` | `0348557f033178e28b46bd68bb5a67eda750631111f6e09706aec4271962c1f6` |
| stb | `f1c79c02822848a9bed4315b12c8c8f3761e1296` | `a39b0f2d96d9b64171ac1fd73295b7c5866f904e653b379da886d050a6900db9` |
| fastgltf（仅 `WYRM_BUILD_ASSETS=ON`） | **1.0.2 EXACT** | `a0c5eb24f39e1fc5f54f104ca30648856f8618a6d8eaf3fcc15f1c0ac65de073` |

若找不到已安装的精确 fastgltf 包，资产构建需要系统的 simdjson **5.0.3** 和 simdutf **9.3.3**，并从固定归档构建 fastgltf；已安装的 `fastgltf 1.0.2` 则须同时提供其 simdjson/simdutf CMake targets。GLM、glslang 与 Slang 编译器不是由该仓库以固定源归档构建的依赖。一次实际工具链记录为 Vulkan 1.4.363、GLFW 3.4.0、GLM 1.0.3、Slang **2026.18.3**、SPIRV-Tools `v2026.4`；Slang 版本来自实际命令输出，不是 CMake 中的仓库版本约束。

### 可选工具

- `uv` 建立仓库内 `build/venv`；仓库没有 `uv.lock`。Python 3.12.14、Pillow 13.0.0 和 NumPy 2.5.5 是本轮辅助工具使用的隔离版本。`compare.py` 需要 Pillow/NumPy，运动审查需要 Pillow；其他工具优先用 Python 标准库。不要全局 `pip install`。
- **Blender 4.5**：仅 `tools/build_assets.py` 生成/修改 GLB 时需要，脚本会拒绝其他 Blender 主次版本。可用 `--blender /path/to/blender-4.5` 指定可执行文件。
- **ffmpeg、ffprobe**：完整比较报告必须有 A/B/C 三阶段的 `motion/path-high-quality.mp4`；每个视频须为与本阶段官方关键帧匹配的 480 帧 H.264 MP4（1280×720，60 Hz）。需 ffmpeg 的 `libx264` 编码器与 ffprobe（C 还必须有 `.ffprobe.json` sidecar）；只生成默认 FFV1 MKV 不足以完成报告。FFV1 可作为额外无损检查副本。
- `wayfire`、`wayland-info`：`tools/isolated_wayland.sh`/桌面 benchmark 所需；它们创建私有虚拟 Wayland 输出（默认 3200×1800），不连接用户的 compositor。RADV 模式还需要可访问的 DRM render node。validation layers 是同步验证所需；Lavapipe 是可选软件 ICD；Xvfb/`xvfb-run` 只用于隔离 X11 测试。正常桌面交互仍使用可用的 Vulkan 驱动和显示会话。

正式离屏截图/运动脚本会清除 `DISPLAY`、`WAYLAND_DISPLAY`、`WAYLAND_SOCKET`、`XDG_RUNTIME_DIR` 和 `XDG_SESSION_TYPE`，并固定 `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.x86_64.json` 与 `WYRM_SOURCE_CACHE_DIR=/var/cache/distfiles`；benchmark 的 `--driver radv` 通过同一 RADV ICD 的私有 Wayfire/Wayland 包装器运行桌面呈现。它们是本轮 Linux 机器的固定环境，不是通用 GPU 探测器。移植时需同步调整 `capture_support.py`/`capture.py` 的固定运行环境与 `isolated_wayland.sh` 的 ICD 路径，并让 CMake `WYRM_SOURCE_CACHE_DIR` 指向同一套已校验归档；随后在新设备上完整重拍 A/B/C，不能混用 manifest。常规 quickstart 使用相对仓库路径及 CMake 默认下载，不依赖这些本机绝对路径。

## 3. CMake 预设、模块与测试

现有配置/构建预设为 `core`、`headless`、`validation`、`2d`、`3d`、`c1`、`mixed`、`desktop` 和 `archive-current`。CTest 预设到 `desktop` 为止；Release `archive-current` 关闭 `BUILD_TESTING`，不是测试预设。主要公开目标：`wyrm::core`、`wyrm::graphics`、`wyrm::render2d`、`wyrm::render3d`、`wyrm::platform`、可选 `wyrm::assets`；示例程序为 `wyrm_headless`、`wyrm_skyline`、`wyrm_showcase_3d`、`wyrm_showcase_mixed` 和 `wyrm_desktop`。纯 Core 不链接 Vulkan；SpriteBatch/2D 不要求 Blender/fastgltf；GLB 导入器不要求运行时 Blender/Python。

单独配置、编译和测试各预设（`core` 无 Vulkan；其余按所选目标准备运行时 ICD/驱动）：

```bash
cmake --preset core && cmake --build --preset core --parallel 5 && ctest --preset core --output-on-failure
cmake --preset headless && cmake --build --preset headless --parallel 5 && ctest --preset headless --output-on-failure
cmake --preset validation && cmake --build --preset validation --parallel 5 && ctest --preset validation --output-on-failure
cmake --preset 2d && cmake --build --preset 2d --parallel 5 && ctest --preset 2d --output-on-failure
cmake --preset 3d && cmake --build --preset 3d --parallel 5 && ctest --preset 3d --output-on-failure
cmake --preset mixed && cmake --build --preset mixed --parallel 5 && ctest --preset mixed --output-on-failure
cmake --preset desktop && cmake --build --preset desktop --parallel 5 && ctest --preset desktop --output-on-failure
```

`c1` 的 GLB round-trip/reload 和外部消费项目测试需要先产生测试夹具（不是 C 正式场景的全部资产）：

```bash
"$PY" tools/build_assets.py --blender blender-4.5 --component meridian --output build/C1/standard
"$PY" tools/build_assets.py --blender blender-4.5 --component meridian --tick-width 0.036 --output build/C1/wide
cmake --preset c1 && cmake --build --preset c1 --parallel 5 && ctest --preset c1 --output-on-failure
```

测试日志在各自的 `build/<preset>/Testing/Temporary/LastTest.log`。把实际命令、状态、失败原因、日志/证据路径写入 `build/evidence/tests.json`；未运行的测试标为 `not_run`，不要因为配置或编译成功就记为通过。`compare.py` 对缺失的测试记录会显示 `not_run`。

`desktop` preset 的窗口 CTest 用 `xvfb-run` 提供私有 Xvfb，运行 `--self-test --no-validation`；不复用调用者的显示环境。真实 X11 minimize/unmap/restore 由 `tools/isolated_x11.sh` 的独立 ICCCM 测试 WM 探针检查。X11 WSI 测试默认关闭验证层，某些只 hook Wayland 的 VVL 不会覆盖它。若要对 3D 桌面窗口做同步验证，使用私有虚拟 Wayland 输出（需要 `wayfire`、`wayland-info`、RADV 和 validation layer）：

```bash
WYRM_WAYLAND_DRIVER=radv WYRM_WAYLAND_OUTPUT_SIZE=3200x1800 \
  tools/isolated_wayland.sh -- "$PWD/build/archive-current/wyrm_desktop" \
  --validation-sync --self-test
```

`GLFW_ICONIFIED` 不是 Wayland 最小化状态的可靠判据，所以 GLFW 自测本身不能证明 minimize/restore；X11 ICCCM 测试仅作为独立 X11 检查。T05 的 Wayland compositor 状态由 §6 所述独立 Wayfire IPC 证据验证。

## 4. 从 Blender 源码生成及重载单个 GLB

每个组件的生成入口在 `tools/blender/{meridian,orbits,shrine,arcade,dressing}.py`；共用几何/轴向 helper 为 `atelier.py`，材质、参数化贴图和色彩源为 `finishes.py`。文件名/选择器固定对应：`meridian.glb` 外圈刻度盘；`orbits.glb` 天球环、行星、日核；`shrine.glb` 基座、台阶和铺地；`arcade.glb` 柱廊、断拱和远塔；`dressing.glb` 旗帜、灯具。远处山脉和火星继续由 C++ 程序生成。C 使用这五个不重叠的资产组；不要叠加已经被 GLB 替换的同源程序化几何。

目前纹理由项目脚本以确定性种子 **1764** 程序化生成，没有外部图片下载或第三方美术素材。每个组件输出 `<component>.glb` 与 `<component>.json`；清单记录节点/图元/三角形/材质/内嵌贴图、包围盒、Blender 版本、组件参数、源文件 SHA-256 和来源说明。输出采用米制、右手系、Y-up；glTF 坐标转换只做一次。`build_assets.py` 用 Blender `--background --factory-startup --disable-autoexec --threads 1 --python-exit-code 1` 在空场景中运行，然后导出 GLB 2.0 与内嵌 PNG。生成目录和资产都属于本地 `build/`，不是 Git 中预置的二进制。

重建完整 C 资产：

```bash
"$PY" tools/build_assets.py --blender blender-4.5 --output build/assets
```

只重建一个仪器外圈（默认刻度宽 0.023 m；允许 0.010–0.045 m）：

```bash
mkdir -p build/previews/edit
"$PY" tools/build_assets.py --blender blender-4.5 --component meridian --tick-width 0.036 --output build/previews/edit
```

若要边看边改，先用当前 C 资产启动窗口并指定要在按键时重载的唯一 GLB：

```bash
mkdir -p build/previews/edit
# 保存一份标准刻度版本到预览目录；正式 build/assets 不会被改写。
"$PY" tools/build_assets.py --blender blender-4.5 --component meridian --tick-width 0.023 --output build/previews/edit
./build/archive-current/wyrm_desktop --assets build/assets --reload build/previews/edit/meridian.glb
# 应用运行期间，只重建预览副本；按 R 后查看从 0.023 m 到 0.036 m 的变化。
"$PY" tools/build_assets.py --blender blender-4.5 --component meridian --tick-width 0.036 --output build/previews/edit
# 修改磁盘文件不会自动热重载；回到窗口按 R。
```

桌面按 `R` 的规则：没有任何 `--reload` 时，重载全部已加载组件各自当前配置路径；若配置了重复的 `--reload`，每个组件只有**最后一个匹配该组件名**的路径会在 R 键上升沿重载。按键失败会输出 `retained_previous`，保留上一份有效 GLB/画面；修复文件后松开再按 `R` 重试，成功会输出 `committed`。成功加载会在同一个 renderer 中替换资产，不需重启进程；仍被在途 frame-slot 引用的旧资源待对应 GPU 工作完成后再回收。按 R 不会改变相机或渲染设置。

下面是实际 CLI 的无窗口 before/after 预览：先导出一个文件名仍为 `meridian.glb` 的宽刻度版本；`--reload-snapshots` 目录必须为空，程序保存每次加载前后的 PNG 和 JSON 事件。`--camera`、`--frame`、尺寸及 `--metadata` 固定机位/侧车信息：

```bash
mkdir -p build/previews/wide build/previews/reload-snapshots  # snapshots 目录必须为空
"$PY" tools/build_assets.py --blender blender-4.5 --component meridian \
  --tick-width 0.036 --output build/previews/wide
./build/archive-current/wyrm_showcase_3d --headless --self-test --frames 1 \
  --assets build/assets --component meridian \
  --reload build/previews/wide/meridian.glb \
  --reload-snapshots build/previews/reload-snapshots \
  --camera hero --frame 0 --width 1280 --height 720 \
  --metadata build/previews/meridian-reload.json
```

`--reload-snapshots` 仅适用于带 `--assets`、至少一个 `--reload`、固定相机的 `--headless` 运行；它不能和 `--play-path` 或 `--sequence-dir` 合用。此预览输出在 `build/previews/`，不等于 A/B/C 正式截图。坏 GLB 保留/修复后加载的真实窗口验证见 `build/evidence/interactive/reload-run.HJtvBgoP/`。


### 独立消费项目

消费代码只需公开头文件与 CMake targets；加载后得到自有的不可变 CPU 资产，再把对象放进自己的 Scene 渲染即可。最小流程与仓库的 `tests/consumer/main.cpp` 一致：

```cpp
#include <wyrm/assets.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/render3d.hpp>

wyrm::assets::Asset asset = wyrm::assets::loadGlb("build/assets/meridian.glb");
wyrm::Scene scene;
scene.objects = asset.objects;
wyrm::graphics::Device device({.extent = {960, 540}});
wyrm::render3d::Renderer renderer(device);
renderer.renderFrame(scene);
device.savePng("build/consumer.png");
```

独立构建目标不包含 Observatory 示例、测试支持或 Wyrm 私有头：

```bash
cmake -S tests/consumer -B build/consumer -G Ninja -DWYRM_SOURCE_DIR="$PWD" -DCMAKE_BUILD_TYPE=Release
cmake --build build/consumer --target wyrm_external_consumer --parallel 5
./build/consumer/wyrm_external_consumer build/assets/meridian.glb build/consumer.png
```

## 5. HDR、Render Graph、调试旋钮与边界

B/C 的 `Renderer::renderFrame` 使用显式依赖图；图的顺序由资源读写关系编译，而不是把每个效果硬编码为互不相关的全局等待：

1. 方向光 shadow map；开启 AO 时先产出相机深度/法线，再做半分辨率 AO 和深度/法线感知降噪。
2. Sky + 不透明 PBR 写入线性场景 HDR；未启用预通道时由主通道生成深度。
3. 可选半分辨率、深度/阴影约束的体积散射及合成。
4. 可选多级 Bloom 下采样/上采样，并在线性空间合成。
5. ACES filmic/Linear 输出调色、曝光和 sRGB 编码；可选 FXAA；最终交给桌面呈现或 PNG 读回。

3D 场景和中间亮度使用 **RGBA16F 线性 HDR**，深度为 **D32**，法线/遮蔽等数据按非颜色数据处理；最终颜色为 `RGBA8_UNORM` 中已经 sRGB 编码的显示值。调色阶段只编码一次；presenter 按 UNORM/sRGB 表面选择 blit/copy 路径，避免重复 gamma。曝光固定、不自动适应；正式归档的 B/C 场景默认 **−0.75 EV**（`--exposure` 可在预览中调整），独立 Renderer 库默认 **0 EV**。ToneMap API 默认 ACES（逐通道 Narkowicz 拟合），`Linear` 跳过曲线但仍做显示编码。

桌面 Renderer 有两个 frame slot：复用 slot 时等待它自己的 GPU 工作完成；帧间同步由图形后端处理。正常绘制不应通过每帧 `vkQueueWaitIdle`/`vkDeviceWaitIdle` 串行化。调整交换链/窗口、截图读回、退出与测试可以显式等待；呈现完成和渲染完成是不同条件。现有首版资源图按需分配中间图，不提供通用资源别名、多队列调度或完整跨 API 抽象。

C/B 的原生 CLI 预览参数（`tools/capture.py --preview` 也可生成隔离预览，不应当作正式 evidence）：

```text
--disable / --enable  ibl | ao | volume | bloom | aa | point-glow | fog  （可重复）
--debug final | linear | normal | roughness | depth | shadow | ao | bloom | metallic | albedo
--exposure EV
```

正式 Renderer 使用 AO radius/intensity/depth bias/denoise `0.7/0.9/0.015/1.0`；volume 从 4 m 起、12 steps；Bloom soft threshold/knee/intensity 为 `1.6/0.6/0.14`。它们随 `render_settings`/调试清单记录；其中 IBL 旋转和 ACES/Linear 选择由公开 `RenderSettings` API 控制，CLI 没有相应开关。

取舍：AO 作用于间接光且半分辨率计算较省，但深度边缘/小细节仍可能显得软；体积散射半分辨率运行且受深度和阴影约束，采样量有限，远景细束/边缘可能丢失；Bloom 只提取 HDR 高亮，过强会吞掉刻度和降低局部对比；Point glow 与 Bloom 独立，避免双重泛光；FXAA 不依赖历史帧但不能消除全部亚像素闪烁。固定曝光保证可比性，但不适配动态场景亮度。渲染设置/调试值记入捕获元数据，勿在正式 C 中单独改动 B 的设置。

第一版导入器覆盖 glTF 2.0 静态三角网格、层级/变换、多图元/材质、内嵌 PNG/JPEG 和 opaque metallic-roughness、法线、自发光、遮蔽贴图；**不等同于完整 glTF 实现**，不覆盖动画/蒙皮/morph 和透明材质管线。无效输入应报错而非静默替代。2D 渲染是独立模块，不参与 3D HDR/Bloom/曝光；把 HUD 加在 3D 成片之后，维持既有 2D Alpha 约定。

## 6. A/B/C 正式复现、性能与报告

先确认构建目录、`build/evidence/{A,B,C}` 和 `build/motion/{A,B,C}` 是新目录，或把旧快照另存；证据工具拒绝覆盖已有产物。不要把手工预览、不同驱动/设备的截图混入正式阶段。`examples/archive/shots.json` 是固定机位/路径、场景种子和共同输入；捕获脚本校验元数据、B/C 配置哈希和运行环境。正式 B、C 必须使用同一 `archive-current` 可执行文件/Shader、同一设备/驱动、显示后端、尺寸、机位、帧号及配置；按顺序测量，不要同时运行其他 GPU 工作。

### A：在固定旧版本的隔离 worktree 取得对照

A 对应补丁提交 `32c5d9bbb8d2fc47de5e1b3ad0d147852c138a9b`，参考原始基线为 `c19a934cc6a206b9f3f67ab9df1a6753e5634756`。先在主工作树新增隔离 worktree；A 提交自带 `archive-A` Release preset，且 `build-stage.txt` 固定为 A：

```bash
ROOT="$PWD"
git worktree add --detach "$ROOT/build/worktrees/A" 32c5d9bbb8d2fc47de5e1b3ad0d147852c138a9b
cd "$ROOT/build/worktrees/A"
export PYTHONDONTWRITEBYTECODE=1
PY="$ROOT/build/venv/bin/python"
cmake --preset archive-A -DWYRM_SOURCE_CACHE_DIR=/var/cache/distfiles
cmake --build --preset archive-A --target wyrm_showcase_3d wyrm_desktop --parallel 5

"$PY" tools/capture.py --stage A --output build/evidence/A
"$PY" tools/benchmark.py --stage A --executable build/archive-A/wyrm_desktop --output build/evidence/A --driver radv --wayland-log-dir build/evidence/A/session
"$PY" tools/motion.py stage --stage A --program build/archive-A/wyrm_showcase_3d --video high-quality
cd "$ROOT"
mkdir -p build/evidence build/motion
cp -a build/worktrees/A/build/evidence/A build/evidence/
cp -a build/worktrees/A/build/motion/A build/motion/
```

复制后静态图、`manifest.json`、`benchmark.json` 和 motion 视频/审阅文件位于主工作树的 `build/evidence/A/`；比较器要求的 `build/motion/A/capture.json` 也放在主工作树相同路径层级。A manifest 保留 worktree 可执行文件的绝对路径；保留该 worktree 直到报告归档，便于审计/复建。不要把 A 二进制复制或替换到 current 构建目录。

### B/C：同一 Release 构建、分别捕获

```bash
cd "$ROOT"
cmake --preset archive-current -DWYRM_SOURCE_CACHE_DIR=/var/cache/distfiles
cmake --build --preset archive-current --parallel 5
"$PY" tools/build_assets.py --blender blender-4.5 --output build/assets

# 静态视图、路径关键帧、效果开关/调试图、配置和运行环境清单
"$PY" tools/capture.py --stage B --executable build/archive-current/wyrm_showcase_3d --output build/evidence/B
"$PY" tools/capture.py --stage C --executable build/archive-current/wyrm_showcase_3d --assets build/assets --output build/evidence/C

# 桌面实机计时单独运行；每阶段均为 720p/1440p、预热 120 帧、采样 600 帧、三轮
"$PY" tools/benchmark.py --stage B --executable build/archive-current/wyrm_desktop --output build/evidence/B --driver radv --wayland-log-dir build/evidence/B/session
"$PY" tools/benchmark.py --stage C --executable build/archive-current/wyrm_desktop --output build/evidence/C --driver radv --assets build/assets --wayland-log-dir build/evidence/C/session

# 每阶段都显式给同一程序身份；完整 480 帧/60 Hz，均输出高质量 H.264 4:4:4 MP4
"$PY" tools/motion.py stage --stage B --program "$PWD/build/archive-current/wyrm_showcase_3d" --video high-quality
"$PY" tools/motion.py stage --stage C --program "$PWD/build/archive-current/wyrm_showcase_3d" --assets build/assets --video high-quality
```

`capture.py` 离屏截图和 `motion.py` 帧序列使用 headless Vulkan；脚本清除用户显示会话并固定同一 RADV ICD，不借用 X11/Wayland desktop。`benchmark.py --driver radv` 则在私有 Wayfire 虚拟 Wayland 输出测桌面 present 路径，包装器要求 `wayfire`、`wayland-info` 且不继承用户的显示环境。归档结果位于 `build/evidence/{A,B,C}/`，关键帧/审阅/视频位于各自的 `motion/`，480 帧序列及 `capture.json` 收据位于 `build/motion/{A,B,C}/`。这些都是本地生成物，勿复制旧 build 结果冒充本次采集。

### 已记录的 Release 机时基线

`build/evidence/{A,B,C}/benchmark.json` 是本轮同机 RADV 实测：AMD Radeon RX 6500 XT (RADV NAVI24)、Vulkan 1.4.354、VSync 开启且 present mode 为 `MAILBOX`。B/C 均用提交 `39eb7912d3db52602f2e1ba6cf5fab27ea5e2b42` 和配置 SHA-256 `ba42d249e4848d79ed59261d18e7b8ce25fed08be42120b739f661551d6b383f`。注意 `manifest.json` 的 `executable` 是离屏截图程序 `wyrm_showcase_3d`；B/C 其 SHA-256 为 `5187247e383d4605a36826ded302d2a0a9ea4fc62879ec154d93c28c05fb306b`。`benchmark.json` 的 `build.executable_sha256` 则属于桌面计时程序 `wyrm_desktop`，B/C 均为 `8f936fb13cba7140b0b77042deb57f4746a3564c47f748c10d09db13961dc7e2`；二者本来就是不同 target，不能拿 screenshot SHA 与 benchmark SHA 对比。`benchmark.py` wrapper 从所选 executable/编译 Shader 文件计算 SHA-256，并从其 `--root` 读取 Git commit；这些不是原生 benchmark payload 的自报身份，应与同次 `manifest.json` 对照。B/C 编译 Shader SHA-256 同为 `cd450c344f3da73f30f47a02c4d752709203923f26e55896b5ede4126a0bd50b`。表格只列 B 全效果配置；B 的 `benchmark.json` 另含 IBL/AO/volume/Bloom/AA 关闭对照。

每个分辨率预热 120 帧、采 600 帧、独立三轮（共 1800 样本）；CPU/GPU 的 P50/P95/P99 对全部测量帧作线性插值。CPU frame 包含 acquire/present API 和显式 wait；`gpu_frame_ms` 是帧内 GPU 工作分布，`gpu_render_span_ms` 还包括队列间隙。`draws`、submitted triangles、submissions/waits 为每帧中位数。

| 阶段 / 分辨率 | CPU ms P50 / P95 / P99 | GPU ms P50 / P95 / P99 | draw calls | submitted triangles | 唯一场景三角形 | submissions / waits | Wyrm 跟踪资源峰值 |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: |
| A · 1280×720 | 1.027 / 1.197 / 1.423 | 0.764 / 0.894 / 0.927 | 21 | 99,777 | 49,888 | 4 / 4 | 14.6 MB |
| A · 2560×1440 | 2.995 / 3.570 / 3.773 | 2.614 / 3.129 / 3.251 | 21 | 99,777 | 49,888 | 4 / 4 | 36.7 MB |
| B · 1280×720 | 1.500 / 1.800 / 2.011 | 1.460 / 1.603 / 1.628 | 48 | 149,682 | 49,888 | 2 / 2 | 102.6 MB |
| B · 2560×1440 | 5.615 / 6.190 / 6.457 | 5.402 / 5.886 / 5.948 | 48 | 149,682 | 49,888 | 2 / 2 | 371.2 MB |
| C · 1280×720 | 2.336 / 2.711 / 2.917 | 2.264 / 2.474 / 2.504 | 480 | 905,520 | 301,834 | 2 / 2 | 205.7 MB |
| C · 2560×1440 | 7.331 / 8.256 / 8.716 | 7.080 / 8.026 / 8.116 | 480 | 905,520 | 301,834 | 2 / 2 | 474.3 MB |

B 的五项新增效果关闭对照中，GPU P50 为 **0.913 ms（720p）/ 3.217 ms（1440p）**；只关闭 IBL、AO、volume、Bloom、AA，point glow 与 fog 仍保持完整效果默认值。

C 的五个 GLB 合计 299,234 个三角形（151 个导入 primitives、64 个节点）；另外保留 2,600 个 C++ 山脉/火星三角形。唯一场景数直接取捕获侧车 `build/evidence/assets/mixed-B.json`、`mixed-C.json` 的 `.liveSceneParameters.triangleCount`：B/A 为 49,888，C 为 301,834；**不要通过除以绘制次数从 submitted triangles 反推唯一几何**。submitted triangles 是不同 pass 上实际提交的几何与全屏图元总和：A `2×49,888+1=99,777`，B `3×49,888+18=149,682`，C `3×301,834+18=905,520`。draw calls 同样计入多 pass 与全屏效果，不是唯一物件数。C 场景有 154 个对象。一轮完整 Blender 导出实测约 **8.33 s**，GLB 文件合计 **37,272,368 bytes**（不含 JSON sidecar）。`peak_memory_bytes` 是 Wyrm 可追踪的目标/缓冲/纹理估值，**不是 VRAM 使用量**；不含管线、驱动 padding 和外部交换链图像。

| 阶段 / 分辨率 | acquire API P50 ms | present API P50 ms | 显式 present wait P50 ms | GPU present blit P50 ms |
| --- | ---: | ---: | ---: | ---: |
| A · 720p / 1440p | 0.024 / 0.030 | 0.016 / 0.020 | 0.036 / 0.072 | 0.016 / 0.057 |
| B · 720p / 1440p | 0.029 / 0.034 | 0.019 / 0.023 | 0.002 / 0.003 | 0.012 / 0.045 |
| C · 720p / 1440p | 0.032 / 0.034 | 0.020 / 0.022 | 0.003 / 0.003 | 0.013 / 0.057 |

上述 present 项是不同量：acquire/present 是 API 调用时长，present wait 是显式同步等待，GPU blit 是独立时间戳区间。`MAILBOX` 在这次 WSI 中仍是垂直同步节奏（`wait_included=true`），可替换排队中的旧图像；它不是解除 VSync 的 uncapped FPS 测量。A 每帧 4 次提交（clear、sky、scene+shadow、present）和 4 次显式等待（2 render、2 presenter）；B/C 为 2 次提交（1 render、1 present）和 2 次等待（1 render-slot、1 presenter）。render-slot wait 可能包含等待此前 GPU 工作；这不是每帧 `vkQueueWaitIdle`/`vkDeviceWaitIdle`。最终 drain/shutdown 等待单独记录，不计入帧采样。

B/C 在 1440p 最昂贵的三个图形 pass P50（B / C）为：`sky-opaque` **2.023 / 2.526 ms**、`ao` **0.850 / 1.014 ms**、`ao-denoise` **0.790 / 0.836 ms**。可先将纯天空背景降采样后做深度边缘合成、避免全分辨率重复天空着色；AO 的 8 个方向×3 个距离可做保边的采样档位试验；denoise 已有 `GatherRed` 中性区域 early-out，进一步可测试收窄 4×4 footprint 或降采样重建，但要检查斜台阶与柱脚漏光。C 的 720p `prepass` 也有 **0.364 ms**，可按视锥/阴影需求裁剪静态对象并合并相同材质批次；减少预通道分辨率会牺牲 AO 边缘精度，需重新看图验证。以上是待评估的优化方向，不是已实现的新措施。

### 构建成本、CTest 结果和离线比较

```bash
"$PY" tools/build_metrics.py --baseline 32c5d9bbb8d2fc47de5e1b3ad0d147852c138a9b --current e6d81802b7e725b1189b1350fb7051f60066b83c --with-assets --output build/evidence/build_metrics.json

# 在完成目标测试、填写 tests.json，并完成视觉评估后更新 evaluation.json：
"$PY" tools/compare.py --input build/evidence --output build/evidence/report
```

`build_metrics.py` 从 Git revision 导出独立源码快照，不改活动工作树；`--with-assets` 加测资产阶段 C。完整报告要求 A/B/C 都有实际 `motion/path-high-quality.mp4`（H.264、1280×720、60 Hz、480 帧），且每个视频的帧 0、120、240、360、479 必须与同阶段官方关键帧通过像素误差校验；C 另须有 `motion/path-high-quality.mp4.ffprobe.json`。因此仅产 FFV1 MKV 不够，需安装 ffmpeg `libx264` 与 ffprobe 并按上文对 A/B/C 使用 `--video high-quality`。报告为离线 HTML：`build/evidence/report/index.html`；结构化结果为 `build/evidence/report/results.json`。当前 `build/evidence/tests.json` 记录 T01–T08 的命令、状态和日志；`build/evidence/evaluation.json` 记录 V01–V09 的视觉观察及图像证据。若新检出缺少 sidecar，比较页将缺失项标为 `not_run`，不会推断通过。正式运行的 `build/evidence/{A,B,C}/manifest.json`、`benchmark.json` 与 `build/motion/{A,B,C}/capture.json` 共同校验来源、二进制/Shader、机位、配置、设备和资产身份。

目前已有一组真实 Release/Ninja `-j5` 构建成本记录位于 `build/evidence/build_metrics.json`：冷配置+构建 A/B/C 分别为 **19.395 / 19.811 / 21.238 s**；Shader 修改后的增量 Ninja 构建分别为 **5.156 / 6.070 / 8.310 s**。这来自单台 Linux 主机，只是构建耗时，不是帧率或跨设备保证。该“增量 Shader”计时覆盖重新配置、Slang/SPIR-V、受 Shader 哈希宏影响的 C++ 重编译及链接，不能解释为单独的 `slangc` 耗时。正式 GPU/CPU 帧时间应以本机 A/B/C 的 `benchmark.json` 记录为准。

T01–T08 均通过：T01 七个隔离 preset 为 84/84，T02 C1 全回归 22/22、最新 GLB asset/consumer 子集 6/6；T03 66 次验证探针无 VUID；T04 HDR/HUD 参考误差和跨曝光 HUD 检查通过；T05 通过独立 Wayfire compositor IPC 最小化/恢复证据；T06 GLB 正反例、reload 与资源回收通过；T07 三组 480 帧/60 Hz 视频及自动帧检查完成；T08 独立 GLB consumer 构建和运行通过。V01–V09 视觉评估记录见 `build/evidence/evaluation.json`；各测试命令、状态和日志见 `build/evidence/tests.json`。

T05 的 Wayland GLFW 自测仍在 960×540、600 ms 超时后报告 `GLFW_ICONIFIED=false`；该属性不作为 Wayland 最小化判据。独立补充证据位于 `build/evidence/validation/wayfire-ipc/{methodology.txt,summary.json,review.jpg,B/,C/}`，运行号 `run-20261215T065152Z`：在 RADV 上运行原生 Wayfire，启用 `ipc`、`ipc-rules`、`stipc`、`wm-actions`、`foreign-toplevel`，通过 compositor IPC 触发/读取状态、以 `grim` 捕获画面；执行 B（不带资产）和 C（`--assets build/assets`，加载全部五项 GLB），实际状态 false→true→false，两次恢复图像都与最小化前逐像素一致。两例都完成 W/A 移动输入、compositor resize，且 exit status 均为 0；提交 surface 为 1320×703，C 按 R 后有五项资产 reload commit，B 无资产事件。summary 状态 B/C 均为 PASS。X11 `IconicState`/unmap 与 `NormalState`/map 往返另行通过，但该 ICCCM 测试不启用 VVL；另一次同步验证日志无 VUID，含 `syncval_submit_time_validation` 弃用提示（建议 `syncval_full_validation`）。真实窗口 R 热重载证据在 `build/evidence/interactive/run.log` 和 `build/evidence/interactive/reload-run.HJtvBgoP/`：损坏 GLB 时上一张图像像素完全保留，修复后标准资产提交，max RGB delta > 6 的变化为 4,285 px。

`evaluation.json` 中 V01–V09 的视觉评估均通过；同时记录了反角近石遮挡、少量窄高光并成白点、日冕侧转成细线时局部难读，以及 720p 细刻度/嵌线的亚像素断续。视觉 sidecar 是本次主机图像评估结论，不应等同于跨设备保证。

## 7. 已有进度记录与复现边界

- `32c5d9b` 固化 A2 的 worktree/补丁及修正后的 480 帧路径；原始 A 基线 `c19a934` 保持不变。不要拿旧首轮路径或用户桌面截图替代 A 的原生 PNG。
- `80f50b6` 是早期 B 阶段冻结记录，配置 SHA-256 为 `ba42d249e4848d79ed59261d18e7b8ce25fed08be42120b739f661551d6b383f`；最终同设备 B/C 使用共同构建/工具提交 `39eb7912d3db52602f2e1ba6cf5fab27ea5e2b42` 重拍，不能把早期冻结 B 图与另一构建的 C 混作最终对照。
- `2ba9a56` 是 C1 外圈资产检查点；`e6d81802b7e725b1189b1350fb7051f60066b83c` 是 C 资产/渲染基线及 `build_metrics.json` 中 C 构建成本对应的代码提交。最终 B/C 截图和桌面 benchmark 则记录为 `39eb7912d3db52602f2e1ba6cf5fab27ea5e2b42`。资产源码在 Git；生成 GLB、可执行文件、证据 PNG 与性能数据不在 Git 中。
- 当前工作区的历史审片线索记在 `build/evidence/iterations.md`；它是本地构建/证据目录中的工作记录，不是 clean clone 的输入，也不保证存在。若需复核审片依据，应先按上文重建相应阶段并保留原图。
