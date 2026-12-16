# Skyline

![Skyline 示例画面](../../docs/images/skyline.jpg)

一个离屏 2D 渲染示例：以程序生成的夜空、城市剪影和精灵图集绘制小幅动态画面。不创建桌面窗口，也没有外部游戏素材。

## 构建与运行

```sh
cmake --preset skyline
cmake --build --preset skyline
build/skyline/wyrm_skyline --screenshot build/skyline.png
```

示例使用离屏 Vulkan 渲染，不需要显示会话；需要可用的 Vulkan 驱动/设备。

`--help` 会列出选项。可用 `--frames N` 设置动画帧数（默认 1），`--screenshot FILE` 保存 PNG，`--validation` / `--no-validation` 控制 Vulkan 验证；`--scene` 仅接受 `skyline`。截图路径相对于当前工作目录。

更多构建和测试说明见[开发指南](../../CONTRIBUTING.md)。
