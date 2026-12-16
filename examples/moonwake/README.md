# 夜渡（Moonwake）

![夜渡游戏画面](../../docs/images/moonwake.jpg)

一款 2D 小游戏：用四次冲刺点亮五盏河灯，借荷叶与池岸反弹，避开红刺。进入游戏后，冲刺方向由鼠标点击位置决定；转向能量有限，记得留给关键时刻。

## 构建与游玩

```sh
cmake --preset moonwake
cmake --build --preset moonwake
build/moonwake/wyrm_game_2d
```

在支持 Vulkan 的桌面会话中运行最后一条命令即可交互游玩。Windows x64 请在 **Developer PowerShell for VS 2022**（x64）中，按[开发指南](../../CONTRIBUTING.md#windows-x64)装好依赖后使用相同的 preset 构建，再运行：

```powershell
.\build\moonwake\wyrm_game_2d.exe
```

Windows ZIP 不含 GPU 驱动；交互游玩仍需要支持 Vulkan 的实体 GPU 及已安装的厂商驱动。可从 [GitHub Actions 页面](https://github.com/Cryptocho/wyrm/actions)进入 Windows workflow 的成功运行，下载 `moonwake-windows-x64` artifact ZIP；解压后运行其中的 `wyrm_game_2d.exe`。ZIP 自带游戏数据和运行库。

也可以无窗口运行脚本并保存画面：

```sh
build/moonwake/wyrm_game_2d --headless --scripted-frames 150 --screenshot build/moonwake.png
```

无窗口模式不需要显示会话，但依然需要可用的 Vulkan 驱动/设备。

## 控制

- **Enter**：开始；**R**：重开。
- **鼠标左键**：向点击位置冲刺。
- **WASD** 或 **方向键**：短暂转向。
- **Space**：一次性减速。
- **Esc**：退出。

阅读 [main.cpp](main.cpp) 可从游戏入口了解模拟、输入和绘制如何串在一起。

## 命令行、字体与素材

`--help` 会列出命令行选项。除上述脚本选项外，还支持 `--width W --height H`、`--validation`、`--font PATH` 和 `--data DIR`。截图路径相对于当前工作目录；`--data DIR` 指向同时含 `moon/` 与 `sound/` 子目录的素材根目录。默认素材由构建复制到可执行文件旁的 `data/`：`moon/` 下是池塘、锦鲤、河灯、荷叶和红刺图像，`sound/` 下是音效与背景音乐。

HUD 字体依次优先使用 `--font PATH`、`WYRM_FONT`、`data/font.otf` 和配置时发现的字体；请使用含中文字符的 TTF/OTF/TTC 文件。Windows ZIP 已含 `data/font.otf`；自行构建时可将字体放在可执行文件旁的 `data/font.otf`。Windows 还会在这些字体之后查找系统字体。没有可用中文字形时 HUD 会显示英文；只有没有加载到字体时才回退内置 ASCII 字体。若通过 `WYRM_FONT` 配置默认字体，请在 CMake 配置前设置该环境变量；运行时仍可用 `--font` 覆盖。

更多构建和测试说明见[开发指南](../../CONTRIBUTING.md)。
