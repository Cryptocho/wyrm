# 工具

## Sun Archive 的 Blender 资产

[`build_assets.py`](build_assets.py) 调用 Blender 后台模式，生成 Sun Archive 所需的五个 GLB 组件：`meridian.glb`、`orbits.glb`、`shrine.glb`、`arcade.glb` 和 `dressing.glb`。需要安装 Blender，并确保 `blender` 可从 `PATH` 找到；也可用 `--blender PATH` 指定可执行文件。

此脚本只用 Python 标准库，没有额外 Python 包依赖。用 `uv` 运行它，`--output` 指定导出目录（相对路径以仓库根目录为基准）：

```sh
uv run --no-project python tools/build_assets.py --output build/assets
```

成功后，五个 GLB 会位于 `build/assets/`。已有文件只会在一次完整导出成功后更新。将导出目录传给启用了资产导入的 [Sun Archive 示例](../examples/sun_archive/README.md) 的 `--assets DIR` 参数即可。

Blender 内部脚本位于 [`blender/`](blender/)；日常使用请通过 `build_assets.py` 启动导出器。
