# Sun Archive

![Sun Archive 示例画面](../../docs/images/sun-archive.jpg)

桌面 3D 场景示例。内置场景无需额外素材。

## 桌面场景

```sh
cmake --preset desktop
cmake --build --preset desktop
build/desktop/wyrm_desktop
```

桌面程序需要可用的 Vulkan 设备和桌面显示会话。`3d` 与 `mixed` 预设分别构建离屏目标 `wyrm_showcase_3d` 和 `wyrm_showcase_mixed`：

```sh
cmake --preset 3d
cmake --build --preset 3d
build/3d/wyrm_showcase_3d --headless --frames 2

cmake --preset mixed
cmake --build --preset mixed
build/mixed/wyrm_showcase_mixed --headless --frames 2
```

需要可选的外部 GLB 模型时，先阅读[工具说明](../../tools/README.md)，再启用资产模块并将导出目录传给程序：

```sh
cmake --preset desktop -DWYRM_MODULES=assets
cmake --build --preset desktop
build/desktop/wyrm_desktop --assets DIR
```

## 控制与命令行

- **WASD**：移动；**Q / E**：下降 / 上升。
- **方向键**：环顾；按住 **Shift**：加速；**Esc**：退出。

`--help` 会列出选项。还可传入 `--frames N` 在指定帧数后退出，`--screenshot FILE` 保存画面，`--width W --height H` 调整窗口大小；`--validation` / `--no-validation` 控制 Vulkan 验证。`--assets DIR` 需要启用资产模块；截图路径相对于当前工作目录。

更多构建和测试说明见[开发指南](../../CONTRIBUTING.md)。
