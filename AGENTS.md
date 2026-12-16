# 开发约定

- 公共 API 放在 `include/wyrm/`，消费者依赖 `wyrm::` 模块目标；保持模块隔离，不把 Vulkan、GLFW、物理、音频或 UI 后端头文件泄漏到不相关模块。
- 固定步长顺序：桌面外层循环先 `Window::pollEvents(input)`；每个模拟步先注入脚本输入（若有），再调用一次 `input.beginStep()`，然后更新游戏、物理世界与音频。用 `keyPressed` 查询边沿、`keyDown` 查询持续按压。`FixedStepClock::advance()` 给出步长；PhysicsWorld 的 `step(dt)` 只推进一步，累积由调用方负责。模拟与绘制分开，追赶多个模拟步后再绘制。
- 所有 Wyrm GPU 资源都依赖单一 `graphics::Device`，必须在同线程使用，并先于 Device 销毁；Renderer、SpriteBatch、Font、Texture 和场景持有的共享网格/材质句柄都遵守此生命周期。2D 绘制在 `SpriteBatch::begin()` 与 `flush()` 之间完成，不在期间推进 Device 帧；用 `Device::clear()` 或 `Renderer::renderFrame()` 推进帧。物理事件视图仅在下一次 `step()` 前有效。
- CPU 测试运行 `ctest --preset core`。图形/游戏测试需要可用 Vulkan 驱动，但不要求显示服务器；不要把 headless 测试与窗口测试混为一谈。
- `platform` 是通过 `WYRM_MODULES` 选择的可选 WSI（旧拼写 `WYRM_BUILD_DESKTOP` 仍受支持）；核心及 headless 路径不得创建窗口或要求 GLFW。`WYRM_TEST_DESKTOP_WSI` 默认关闭，只在真实、隔离且可用的桌面会话显式启用和运行。
