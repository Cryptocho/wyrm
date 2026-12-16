# Hello World

用 WASD 移动蓝色方块，按 Esc 退出。示例展示以 `Desktop` 打开真实可缩放窗口、采集输入、按帧绘制并呈现；完整程序见 [`main.cpp`](main.cpp)。

## 单独构建

从仓库根目录执行：

```sh
cmake -S examples/hello_world -B build/hello-standalone
cmake --build build/hello-standalone --target wyrm_hello
./build/hello-standalone/wyrm_hello
```

Windows x64 请在 **Developer PowerShell for VS 2022**（x64）中运行；先按[开发指南](../../CONTRIBUTING.md#windows-x64)安装 Hello 所需的 vcpkg 包和 Vulkan SDK：

```powershell
cmake -S examples/hello_world -B build/hello-standalone -G Ninja -DCMAKE_TOOLCHAIN_FILE="$PWD/build/vcpkg/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows-static-md
cmake --build build/hello-standalone --target wyrm_hello
.\build\hello-standalone\wyrm_hello.exe
```

也可以使用仓库的 `hello` preset。桌面示例需要可用的 Vulkan 驱动/设备；运行时还需要桌面会话。Windows 构建由 CMake 获取并构建固定版本的 GLFW，不需要另装 GLFW；CMake 不会安装 vcpkg 依赖。Linux 桌面构建还需要 X11 和 Wayland 开发依赖。

## 关键选择

`desktop.nextFrame(input)` 负责轮询事件、开始输入步，并在最小化时等待恢复；`deltaSeconds()` 提供受限的实时帧间隔。WASD 使用按住状态，Esc 使用按下沿。自定义固定步循环可用 `window().pollEvents(input)`、`input.beginStep()` 和 `beginFrame()`。每帧先清屏，再用 `SpriteBatch` 绘制，最后 `present()`；对象析构负责收尾。
