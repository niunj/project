# 断轨信标 · Deep Sea Beacon

Godot 4.7 原型。主菜单提供星球探索、资产图鉴和战斗动画，战斗动画页可进入登离机演练。

## 打开工程

使用 Godot 4.7.2 打开 `project.godot`，待资源导入后按 F5 运行。

- `animation/` 包含资产图鉴、战斗动画和登离机演练。
- `terrain/` 包含星球场景和程序化地形。
- `assets/` 包含贴图、图集、Godot 资源和随游戏打包的中文字体。
- `design/` 包含游戏设计、素材说明、概念图和演示视频。

## 导出

安装与 Godot 编辑器版本匹配的导出模板。在工程目录执行以下命令导出 Linux 和 Web 版。

```sh
mkdir -p build/web
godot --headless --editor --import
godot --headless --export-release Linux build/deep-sea-beacon.x86_64
godot --headless --export-release Web build/web/index.html
```

运行 `build/deep-sea-beacon.x86_64` 即可进入 Linux 版。预览 Web 版时，运行 `python3 -m http.server 8080 --bind 127.0.0.1 --directory build/web`，然后在本机浏览器打开 [Web 预览](http://127.0.0.1:8080/)。Windows 版可在 Godot 的导出面板中选择 `Windows Desktop` 预设。

Godot 缓存和本地导出产物分别存放在 `.godot/` 和 `build/`。随游戏分发的 Noto Sans CJK SC 字体及其 SIL Open Font License 保存在 `assets/fonts/`。[字体来源](https://github.com/notofonts/noto-cjk/tree/Sans2.004/Sans/OTF/SimplifiedChinese)
