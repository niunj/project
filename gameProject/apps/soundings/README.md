# 潮图 · Soundings 0.3.0

Rust 海图 SDK 与 Godot 4 查看器。支持未加密 S-57、S-101 ENC 和部分 S-102、S-104、S-111、S-124 数据。程序默认显示虚构的 Silver Bay 演示图。**仅供软件开发和数据检查，禁止用于航行。**

[产品支持矩阵和验收记录](docs/products.md) · [C ABI 1.2 接入手册](docs/abi.md) · [64 个原生 C 接口](sdk/include/soundings.h)

![Godot 查看器](docs/screenshots/desktop.png)

## 使用

- Linux x86_64 的 Soundings.x86_64 与 libsnd_godot.so 放在同一目录中，运行前者。Windows x64 包解压后保持 EXE 和 DLL 同目录。
- Android ARM64 包使用临时测试证书。iOS 目前提供 ARM64 SDK 静态库，未提供签名应用。
- 浏览器可直接打开 Soundings.html。该文件内嵌 WASM 和 Worker，无服务器依赖。文件只在本地处理。浏览器须允许 WebAssembly 与 blob Worker。
- 使用“打开海图”选择 .000、.h5 或 .gml 文件，或将文件拖到桌面窗口。拖动平移、滚轮或双指缩放，点击查询要素。左侧或移动端“图层”控制显示。Godot 键盘 O 打开、N 切换日夜、F 回到初始视图、Esc 关闭查询。
- 更新时先打开 .000，再逐个选择 .001、.002 等连续更新文件。Godot 选择“全部文件”可查看更新文件。S-104 和 S-111 多时次数据可用箭头或浏览器滑块切换。点击“详情”查看最多 64 个同位置候选及属性。
- 新图加载失败时保留旧图。输入文件上限 64 MiB，视口最大边长 8192 且最多 16777216 像素。大文件还受拓扑展开、记录数和可用内存限制。

## 渲染和缓存

默认使用 CPU，原生端每批最多 8 个瓦片工作线程。可见区域使用 STR R 树查询。平移复用同尺度的瓦片，文字和符号在视口内统一避让。S-102/104/111 按时次和窗口解码。默认内存瓦片 64 MiB，每个栅格图层 48 MiB，启用 GPU 时纹理缓存 64 MiB。磁盘缓存默认关闭。

Linux 发布包已编入 wgpu。用 `./Soundings.x86_64 -- --gpu --disk-cache` 试用 GPU 合成并启用 256 MiB 用户目录缓存。两个开关可独立使用。GPU 初始化失败时查看器保留 CPU。Windows、Android、iOS 预构建库使用 CPU。浏览器使用单个 Worker，支持内存缓存。

[实测结果和架构](docs/architecture.md) · [异步、图层、局部刷新 C 示例](tests/runtime.c)

## 交付范围

| 部分 | 实现与限制 |
|---|---|
| Rust 核心 | ISO 8211 记录、S-57 节点和有向边、S-101 类型表与复合曲线、面环、二维与三维水深、常用属性、空间索引、墨卡托、视口、点选 |
| 绘制 | 256 × 256 世界坐标瓦片、多级细节、并行 CPU 绘制、可选 wgpu 纹理合成。支持整帧、局部 RGBA8 和瓦片回调。含面积填充、等深线、简化航标、标注避让和经纬网。总览会抽稀图标和文字，查询可返回被抽稀的要素。主界面支持中文，图内嵌入字体仅覆盖部分文字 |
| Godot | GDExtension 使用 C ABI 静态链接 Rust，Godot 只接收纹理和查询结果。桌面和手机使用同一工程。交互式开图解析和重绘使用后台任务，平移时移动上帧纹理做预览。读文件、更新、命令行加载与截图保留同步流程 |
| Qt 和 C# | Qt Widgets 样例可显示、缩放、平移、点选和输出 PNG。C# SafeHandle 封装和 RGBA 缓冲示例，供上层控件接入 |
| Web | JavaScript 模块和 TypeScript 类型声明，Worker 直接调用 WASM 导出的 C ABI。独立 HTML 可离线打开，不需要安装 Godot |
| 产品扩展 | 部分 ENC 更新与撤销、单实例 HDF5 规则网格、S-124 基础航警、时次切换、物标目录与显示诊断 |
| 尚未实现 | 多图幅拼接、全部更新操作、加密鉴权、完整 S-52 和 S-101 描绘目录、S-98 联合显示、GPU 原生矢量栅格化及跨引擎零拷贝纹理共享 |

S-100 是一套标准体系。这里只对列明的产品子集做过样本验证。图幅物标计数包括空间元数据，“略过”统计缺少几何或无法构造几何的记录。绘制诊断由 snd_diagnostics 单独提供。详情见 [架构和扩展方向](docs/architecture.md)。

## 从源码构建

下列命令均从本项目根目录运行。已用 Rust 1.97、Godot 4.7.2、godot-cpp 4.5、CMake 3.22 和 Ninja 构建。首次配置需联网下载锁定依赖，或通过 FETCHCONTENT_SOURCE_DIR_GODOT_CPP 指向已解压的 godot-cpp 4.5 源码。Godot 发布模板须与本机引擎版本一致。Linux 发布版需使用 template_release 绑定。

```bash
cargo build --release --locked
cargo test --workspace --release --locked
cmake -S . -B build -G Ninja -DSND_GODOT=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 4
ctest --test-dir build --output-on-failure
godot --headless --path godot --editor --import
godot --path godot
```

可选 GPU 构建使用 `cargo build --release --locked --features gpu` 或给 CMake 增加 `-DSND_GPU=ON`。只构建 SDK 时无需 Godot。

原生 SDK 头文件见 [soundings.h](sdk/include/soundings.h)。Cargo 构建会生成当前平台的动态库、静态库和 Rust 库。CMake 可增加 -DSND_QT=ON 编译 Qt 5.15 或 Qt 6 示例。SDK 不依赖 Qt 或 Godot。

```bash
rustup target add wasm32-unknown-unknown
python3 tools/web.py
mkdir -p dist
godot --headless --path godot --export-release Linux
```

在 Linux 上交叉编译时，下列脚本复用上述桌面构建生成的头文件。自备 MinGW-w64、Android NDK、JDK、Android SDK 和 Godot 模板。若 CMake 使用自定义 godot-cpp 源码目录，脚本需将 GODOT_CPP 设置为同一目录。Android 预设输出未签名包，可用 Android SDK 的 apksigner 和自己的密钥签名。

```bash
rustup target add x86_64-pc-windows-gnu aarch64-linux-android aarch64-apple-ios
tools/windows.sh
godot --headless --path godot --export-release Windows
ANDROID_NDK_ROOT=/path/to/ndk tools/android.sh
godot --headless --path godot --export-release Android
cargo rustc --release --locked --target aarch64-apple-ios --crate-type staticlib
```

## SDK 使用顺序

1. 检查 snd_abi() 为 1，调用 snd_create()，每个视图使用独立句柄。同一视图由调用方串行访问。
2. snd_resize() 设定物理像素尺寸。snd_open() 读取借用的字节并自动居中，返回 0 时复制 snd_error()。主机保留文件访问权限和路径管理。打开后的数据由视图持有。
3. snd_pan() 使用拖动像素增量，snd_zoom() 使用倍率与左上角为原点的像素锚点。snd_style() 接受头文件中的图层位掩码。尺寸变化后可调用 snd_fit()。
4. snd_render() 写入调用方提供的连续 RGBA8 数组，行跨度为宽度乘 4。snd_pick() 和 snd_info() 返回由句柄持有的 UTF-8 JSON，下一次调用前复制。经度在前，纬度在后，mpp 为视口中心估算的米/像素。
5. snd_destroy() 恰好释放一次。C# 示例使用 SafeHandle。浏览器使用 ChartSDK.dispose()。示例位于 [bindings](bindings)。

## 可复现验证

```bash
python3 tools/samples.py
ENC_SAMPLES=build/samples cargo test --release --test core -- --ignored
cargo test --release --test products -- --ignored --skip withdrawal
python3 tools/catalog.py build/samples
cmake -S . -B build
cmake --build build -j 4
ctest --test-dir build --output-on-failure
cargo run --release --example inspect -- build/samples/*.000
cargo run --release --example bench -- build/samples/*.000
cargo test --release --features gpu --test engine -- --include-ignored
SND_GPU=1 cargo run --release --features gpu --example bench -- build/samples/*.000
godot --headless --path godot --script "$PWD/tests/godot.gd" -- "$PWD"/build/samples/*.000
godot --headless --path godot --script "$PWD/tests/async.gd" -- "$PWD"/build/samples/101AA00DS0011.000 --async
python3 tools/web.py
node tests/web-sdk.mjs
python3 tests/web.py "$PWD"/build/samples/*.000
```

samples.py 下载固定的 GDAL 与 IHO 测试数据、代码表和目录，逐个核对 SHA-256。浏览器回归脚本需要 Python Playwright 和 Chrome。历史 NOAA 更新测试另需第 95 版 US5CA13M.000 与配套 .001、.002，未分发这些图幅。可用 PRODUCT_SAMPLES 指定它们所在的目录，运行 cargo test --release --test products withdrawal -- --ignored。实测数据及限制见 [产品验收记录](docs/products.md)。
