# 离屏三角形

一个最小的离屏 Vulkan 渲染示例：绘制可编程三角形并可选保存 PNG。无需桌面窗口，但需要可用的 Vulkan 驱动/设备。

## 构建与运行

```sh
cmake --preset triangle
cmake --build --preset triangle
build/triangle/wyrm_headless --screenshot build/triangle.png
```

可用 `--frames N` 设置绘制帧数（默认 1，必须为正整数），`--screenshot FILE` 保存 PNG，`--validation` / `--no-validation` 控制 Vulkan 验证。`--headless` 也可接受，但该程序本身始终使用离屏渲染；它不支持 `--help`。截图路径相对于当前工作目录。

阅读 [triangle.cpp](triangle.cpp) 和 [triangle.hpp](triangle.hpp) 可了解示例渲染器；[`main.cpp`](main.cpp) 展示最小的程序入口。

更多构建和测试说明见[开发指南](../../CONTRIBUTING.md)。
