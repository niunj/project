# 科学参考库与体素材质绑定

## 运行方式

在仓库根目录独立编译。Python 3.8 及以上版本只参与离线编译和导入。C++17 运行库不依赖 Python、Qt 或 Vulkan。常规光谱用小端 binary64，压缩气体消光表用小端 binary32。

```sh
cmake -S lib/scientific_runtime -B build/science/core -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/science/core
ctest --test-dir build/science/core --output-on-failure
build/science/core/voxel_science
build/science/core/voxel_science road.asphalt
build/science/core/voxel_science glass.nbk7 1530 25
```

不带参数列出曲线。单个材料 ID 显示来源、内容摘要、测量条件以及可计算的可见光结果。指定波长时用 nm，光学玻璃还需指定厚度 mm。命令行用预览策略，定量计算请通过 SDK 显式选择策略。

SDK 使用 `find_package(VoxelEngine CONFIG REQUIRED COMPONENTS Science)`，链接 `VoxelEngine::Science`。SDK 发布包安装只读参考库、来源锁和版权声明到 `share/VoxelEngine/science`。进程第一次调用 `Science::shared()` 时读取数据库，优先使用 `VSGRAYSIM_SCIENCE_DB`，再查找随 SDK 安装的数据及构建目录中的数据。发布新版本时启动新进程或显式构造新的 Science 实例。现存快照继续使用原有采样值。

```cpp
#include <vsgraysim/engine/Science.h>
using namespace vsgraysim::sdk;
const auto& db = Science::shared();
const auto mode = ScienceMode::Engineering;
auto src = db.describe("road.concrete");
auto tv = db.visibleReflectance(src.id, mode);
auto rgb = db.color(src.id, mode).linearSrgb;
auto band = db.weightedMean(src.id, {{1000,0},{1250,1},{1600,0}}, mode);
auto tau = db.sample("glass.nbk7",1530,WavelengthUnit::Nanometre,mode,25);
```

## 参考数据与精度

数据来源及授权见 [NOTICE](../resources/scientific/NOTICE.md)，原始文件摘要见 [锁文件](../resources/scientific/sources.lock.json)。

- USGS splib07a 选取 21 条 AREF 记录及其仪器波长轴。保留原样本 ID、来源与缺测通道。光谱反射数据不能直接代替方向 BRDF、热红外发射率或微波散射系数。
- CIE D65 和 1931 标准观察者使用原表。编译器核对官方元数据给出的列和与样本行。可见颜色在 380–780 nm 以 1 nm 采样，按理想白板 Y 为 1 归一，输出未裁切的线性 sRGB。可见光传感器参数则匹配现有平坦响应，不使用 CIE 亮度代替。这两者数值会不同。
- SCHOTT N-BK7 为光学玻璃的标称内部透过率，仅摘取 9 个波长和 10、25 mm 两种厚度。波长按线性插值，厚度在对数透过率域插值。插值是工程估算，未包括两表面反射，不能代替建筑窗总透过率。
- 支持按 nm、µm、m 查询，带权积分在光谱和权重节点并集上逐段积分两个线性函数的乘积。调用方传入非负净权重，需自行明确照明谱、探测器响应及能量或光子计量约定。超范围、缺测、无效单位、错误厚度和零权重均拒绝。现有 SWIR 默认覆盖 1–3 µm，USGS ASD 样本到 2.5 µm 截止，不覆盖的值保持原场景定义。完整光谱不足时不计算整带结果。
- 数据库内的不确定度为空表示未知。Strict 目前只允许标准色度曲线，Engineering 允许原库参考样本及厂商标称值，Preview 还允许本地导入。没有通过现场校准的材料不可用于声称严格计量精度。可见光、红外、雷达和力学各自的证据不可互换。
- SI 定义常量 c、h、k 通过 constant 查询，要求匹配单位。红外路径算法与近似范围见下文。

## 建模和仿真

场景对象可显式追加以下字段。不绑定的对象保留原有材质。

```json
{"scientific_material":{"sample":"road.concrete","mode":"engineering","display_color":true}}
```

默认只绑定 rho_tv。display_color 仅用于无纹理、未显式指定颜色的均匀材质。可选 release 锁定整个数据库版本。场景加载后，provenance 保留来源和投影结果，检查点可自包含恢复。暂停编辑时通过 World::edit 提交命令数组，并传当前 revision。

```json
[{"kind":"scientific_material","object":"panel","binding":{"sample":"road.asphalt"}}]
```

局部地表可在 Earth 对象上配置科学分类映射。分类复用已有影像投票和表面单元分区。未映射类别沿用对象参数。既有手工传感器分区与自动分类互斥。未启用热分类时，光谱分类不会引入热学预设。

```json
{"scientific_landcover":{
  "tree cover":{"sample":"tree.pine"},
  "low vegetation":{"sample":"grass.cheatgrass"},
  "built / bright mineral":{"sample":"road.concrete"},
  "inferred open water":{"sample":"water.coastal"}
}}
```

示例是代理材料配置。推定类别不证明当地树种、建筑材料或水色经过实地测量。凯库拉原始工程保持不变，自动测试只在内存中挂载代理。现有 5 m 占用单元与 5 cm 影像的分辨率仍然分开。

## 数据发布与缓存

离线编译先核对来源 SHA-256，再导入、执行参考数值检查、验证 SQLite 完整性，最后原子替换文件。运行库会重新计算内置曲线和常量的摘要并与编译时锁定的内容核对。该机制防止参考数值被误改，不能验证外部发布者的身份。SQLite 中的 release、datasets、sources、samples、validation、constants 分别管理版本、数据集、来源、曲线、核对结果和常量。传感器及渲染派生结果存入已有 AssetRuntime 缓存，支持预算淘汰。共享材料的可见光积分在进程内复用。只读参考库不参与缓存清理。

如已有获授权的 ECOSTRESS 单条光谱文本，可在本地生成附加版本。使用独立输出文件，避免覆盖 SDK 随附的数据。只接受带明确波长单位、数量和物理量的反射、透射或发射率记录。新增记录用 jpl. 加文件名主干命名。导入测试使用合成格式样例，不代表 JPL 整库验收。

```sh
python3 tools/scientific/compile_catalog.py resources/scientific /tmp/local-science.sqlite3 --ecostress /path/to/sample.txt
VSGRAYSIM_SCIENCE_DB=/tmp/local-science.sqlite3 build/science/core/voxel_science jpl.sample 550
```

## 凯库拉回归

从完整产品构建目录运行场景测试，再用解包后的 SDK 比较同机位传感器绑定前后的画面和地面命中。测试只创建临时场景，退出后自动删除测试帧。

```sh
build/no-vsg-product/tests/sim_voxel_earth_scene_tests --science-coast models/Terrain/Regions/kaikoura/semantic/detail.vscene.json
python3 tests/check_kaikoura_science.py build/no-vsg-product/lib/engine/package/VoxelEngine-1.0.0-Linux-x86_64
```

## P2 红外大气和材料

SDK 的 Science 组件和命令行程序共用 schema 2 数据库。样本目录有 21 条 USGS 反射曲线、8 条 Aqua MODIS 相对响应、4 条 CIE 曲线和 1 条 N-BK7 内透过率曲线。气体系数单独放在 gas_grid 表，附带来源清单。软件部署无需从网络取谱线。

下面的例子比较同一条水平路径上两个通道的透过率与路径热辐亮度。依次指定波长下限和上限（nm）、距离和两端高度（m）、参考温度（K）、相对湿度（0–1）、能见度（m）和可选响应。输出为工程估算。

```sh
build/science/core/voxel_science --air 3000 5000 1000 0 0 293.15 0.55 40000 aqua.20
build/science/core/voxel_science --air 3000 5000 1000 0 0 293.15 0.55 40000 aqua.24
build/science/core/voxel_science --air 8000 14000 5000 3000 0 293.15 0.55 40000 camera
```

```cpp
using namespace vsgraysim::sdk;
const auto& db = Science::shared();
const auto mode = ScienceMode::Engineering;
auto response = db.response("aqua.31", mode);
auto rho = db.weightedMean("sand.ottawa.ir", response, mode);
AirState air;
air.humidity = .8;
auto result = db.transport(air, {8000,14000,5000,3000,0,"aqua.31"}, mode);
```

- 不指定响应时使用矩形通带。camera 使用现有设备标称响应，按通带均值归一，与引擎出射度标度一致。Aqua 使用 NASA MCST 的 SBRS 顺序第 1 通道，按原始相对响应积分。不同有效带宽下，不能直接用积分辐亮度大小评价探测器优劣。
- 透过率以平坦入射谱做响应加权，热辐亮度单位为 W/(m²·sr)，按从观察端到终点的顺序累加。SDK 用两端高度线性分层，垂直层厚不超过 250 m。输入限于 0–18 km 高度、0–256 km 路程及 1–3、3–5、8–14 μm 内的单一通带。局地大气近似不含曲率、地面遮挡、云体和海水。降水光学厚度单列。只对气体吸收计算局部热平衡发射，未将散射消光直接当作热源。
- 场景启用 weather 后，设备和 Qt 复用同一张 6 高度 × 8 距离表。GPU 按整条光程求等效消光并沿射线采样。各段共享同一光程，避免把饱和谱线按短段重复吸收。高度节点为 0、500、1500、3000、8000、15000 m，以上使用末端值。距离从 15.625 m 起按 4 倍递增到 256 km。工作表用局部原点的椭球高近似海拔，未做大地水准面校正。设备按默认气溶胶浑浊度 1 计算，视口单独配置的艺术化参数不参与测量。可见光与红外复用同一套能见度预算和雨雪分配，云由原三维密度单独处理。没有启用天气、关闭 VSIM_IR_SPECTRAL 或通带超出支持范围时保留原路径。可见光天空、短波散射背景和太阳辐照度继续由现有服务提供。
- 固定天气表按科学库发布号、计算版本、气象输入和通带保存到 AssetRuntime 的 science.atmosphere。每条 400 字节。相机姿态和原点高程不触发重算。变化中的场景用工作线程的四项缓存，不逐帧写数据库。
- 在 scientific_material 中显式指定 `"opaque_diffuse_ir":"sand.ottawa.ir"` 可以把不透明、漫反射、热平衡假设下的估算值投影到 eps_mwir 和 eps_lwir。按绑定温度用普朗克谱和相机响应加权，记录 inferred、源摘要和温度。温度变化时材质系数保持绑定值。该估算不适用于玻璃或方向性强的表面。指定同一波段的显式发射率时拒绝冲突。可见光与短波红外不自动外推。Strict 拒绝上述工程估算和未校准数据。

### 参考数据重建和误差

正常编译直接校验并导入已锁定的系数。只有复核或发布新版本时才需要 HAPI、NumPy、SciPy。输入目录提供 manifest.json 各 URL 对应的 lw.data、mw.data、sw.data，另备 USGS 的 usgs.zip、NASA 的 aqua.xlsx 和官方 hapi.py。先核对原文件摘要，在独立目录生成候选数据并审查差异。更新原始记录前需要同时复核条数、覆盖频段、授权与引用。

```sh
cp -r resources/scientific /tmp/science-review
PYTHONPATH="$INPUT" python3 tools/scientific/bake_atmosphere.py "$INPUT" /tmp/science-review/atmosphere
python3 tools/scientific/import_ir.py "$INPUT" /tmp/science-review
diff -qr resources/scientific /tmp/science-review
```

气体表来自 [HITRANonline](https://hitran.org/citepolicy/) 共 634584 条输入记录，采用各通带选定气体的主同位素。四组参考温压下按分区函数订正线强，在 0.025 cm⁻¹ 网格累加截断 Voigt 线型，每 10 cm⁻¹ 用 16 个共同排序分位保留干气与水汽的相关性。温压、混合比和输入摘要见 [清单](../resources/scientific/atmosphere/manifest.json)。

对四组温压、三种水汽倍率和 0.1、1、10 km 路径，比较压缩前后等波数全带平均透过率。36 个工况中，SWIR、MWIR、LWIR 各自最大绝对偏差为 0.00110、0.00346、0.00607 以内。该检验仅度量数值压缩损失，未覆盖仪器窄带、GPU 插值或真实大气误差。未包含完整同位素、MT_CKD 水汽连续谱、线混合、实测高度廓线和气溶胶多次散射。该表不能作为单线光谱仪或计量级大气模型。

凯库拉红外回归单独选用 coast-r03-c01 陆地块，在内存中赋予晴天和两种湿度。固定机位测量 3×3 LWIR，独立检查中心辐亮度、同湿度回放及命中距离。旧测量会话不支持水下传播，此用例不载入海洋。原始工程不变。

```sh
build/no-vsg-product/tests/sim_voxel_earth_sensor_tests --science-coast models/Terrain/Regions/kaikoura/semantic/detail.vscene.json
```
