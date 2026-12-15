# Soundings C ABI 1.2 接入手册

SDK 0.3.0 · [C 头文件](../sdk/include/soundings.h) · [C 调用测试](../tests/test.c) · [栅格取数示例](../tests/grid.c) · [产品支持矩阵](products.md)

## 选用接口

| 目标 | 函数 |
|---|---|
| 检查版本、探测能力 | `snd_abi`、`snd_api_version`、`snd_capabilities` |
| 管理视图、加载与更新 | `snd_create`、`snd_destroy`、`snd_demo`、`snd_open`、`snd_apply_update` |
| 获取状态与错误 | `snd_info`、`snd_diagnostics`、`snd_error`、`snd_copy_reply` |
| 控制相机 | `snd_resize`、`snd_fit`、`snd_pan`、`snd_zoom`、`snd_get_camera`、`snd_set_camera` |
| 变换坐标 | `snd_pixel_to_geo`、`snd_geo_to_pixel` |
| 控制显示与输出帧 | `snd_style`、`snd_set_type_visible`、`snd_render`、`snd_render_stride` |
| 查询目录、枚举物标及属性 | `snd_catalogue`、`snd_feature_count`、`snd_feature_get`、`snd_feature_json`、`snd_attribute` |
| 导出几何 | `snd_path_size`、`snd_path_copy` |
| 拾取、搜索、范围查询 | `snd_pick`、`snd_search`、`snd_query_bounds` |
| 栅格、时次和取值 | `snd_grid_info`、`snd_time_count`、`snd_time_at`、`snd_set_time`、`snd_sample`、`snd_grid_read` |
| 渲染后端和统计 | `snd_set_backend`、`snd_configure_cache`、`snd_clear_cache`、`snd_metrics`、`snd_take_events` |
| 分块接入 | `snd_visit_tiles`、`snd_render_overlay`、`snd_render_region`、`snd_line_atlas` |
| 原生后台任务 | `snd_open_async`、`snd_render_async`、`snd_job_poll`、`snd_job_finish`、`snd_job_cancel`、`snd_job_destroy` |
| 数据集和顺序 | `snd_scan_directory`、`snd_layer_add`、`snd_layer_import`、`snd_layers`、`snd_layer_set`、`snd_layer_time`、`snd_layer_remove` |
| 标注与近似量测 | `snd_annotations`、`snd_measure` |

## 最小接入

以下 C99 函数接收主机已经读取的字节和至少 960 × 640 × 4 字节的输出数组。Linux 用 `cc -std=c99 -Isdk/include tests/test.c -Ltarget/release -lsoundings -o build/check` 编译完整示例，用 `LD_LIBRARY_PATH=target/release build/check` 运行。Windows 动态链接时定义 `SND_SHARED`，调用约定为 Cdecl。

```c
#include "soundings.h"
#include <stdio.h>

int display(const uint8_t *bytes, uint32_t length, uint8_t *rgba, uint32_t capacity) {
    if (snd_abi() != 1 || snd_api_version() < 0x00010001u) return 0;
    snd_view *v = snd_create();
    if (!v) return 0;
    int ok = snd_resize(v, 960, 640) && snd_open(v, bytes, length)
          && snd_render(v, rgba, capacity);
    if (ok) {
        puts(snd_info(v));
        puts(snd_pick(v, 480, 320));
    } else {
        fprintf(stderr, "%s\n", snd_error(v));
    }
    snd_destroy(v);
    return ok;
}
```

## 二进制与所有权

- ABI 主版本始终由 `snd_abi()` 返回。1.2 返回 0x00010002，新增 24 个原生函数，保留全部 40 个旧入口。动态加载旧库时先查找 `snd_api_version` 符号，缺失时按 1.0 处理。不要对 SDK 结构体使用紧凑对齐。
- 一个句柄同时只允许一个调用者。多个视图可分别放在不同线程。异步任务由 SDK 持有数据快照，宿主负责提交、轮询并释放任务。销毁句柄后所有相关指针失效。
- 宿主输入字节仅在调用期间借用。输出数组由宿主分配，须对齐、可写，且不能与句柄、输入、SDK 返回值重叠。长度单位默认字节，几何按点数，栅格按数值对数量。非法指针、编造长度或重复销毁都会导致未定义行为。
- 状态函数用 1 表示成功、0 表示失败。失败后立即复制 `snd_error`。计数为 0 也可表示无矢量或无栅格。1.1 新增 JSON 查询失败返回 NULL。成功返回的 JSON 字符串采用 UTF-8，末尾有 NUL，由句柄持有，下次 JSON 查询前复制。查询失败时不得把上次成功回复当作本次回复。
- 先调用 `snd_copy_reply(v,NULL,0)` 取得含 NUL 的容量，再传入对应大小数组。容量不足时返回所需容量且不写入。该接口复制 JSON，不复制错误文本。WASM 另导出 `snd_alloc`、`snd_free` 以管理线性内存，内存增长后重新获取 JS 数组视图。

## 加载与更新

每个视图有一个主数据集，可另加独立图层。成功打开自动居中。加载失败或不支持的更新不会切换到半成品。先打开基础图，再按顺序逐个传入更新。以记录头内图幅标识、版次和更新号校验顺序。会在内存中重放已接受的更新，整个序列限 64 MiB 和 256 个文件。不会修改磁盘原件或自动寻找、下载、验证更新。收到受支持的撤销记录后 `snd_info.withdrawn` 为 true，清空物标及画面，须另开新图。更新、打开、切换演示图后重新取得物标索引。

`snd_info` 返回 name、format、edition、update、withdrawn、features、skipped、grid、bounds、width、height、lon、lat、mpp、layers、night、revision。edition 和 update 是 ENC 数据版次和更新号，未提供时为 0。栅格版本看 grid.specification。features 是带几何的矢量数，栅格可为 0。bounds 顺序为西、南、东、北。revision 随状态变化递增，可用于丢弃过期帧，允许回绕。

## 几何、目录与拾取

- 图面坐标以左上为原点，向右、向下为正，缩放锚点使用物理像素。地理坐标以 WGS 84 度为单位，经度在前，投影范围为纬度绝对值不超过 85.05113°。mpp 为中心处估算地面米每像素。图层掩码见头文件。指定类型的隐藏状态跨打开保留。
- 物标 index、路径、属性、时次都从 0 开始。id 是记录标识，不可作为数组下标。先取 `snd_feature_get` 得到范围、图层、形状、路径数和属性数。按路径调用 `snd_path_size` 和 `snd_path_copy`。返回原分辨率经纬度和可选 z，缺少 z 时为 NaN。面按闭环及奇偶规则使用。多点测深逐点保留 z。
- `snd_feature_json` 中 attributes 是扁平键值，包含辅助字段。records 保留解析的属性记录、枚举标签及 S-101 的 index、parent、instruction。index 是记录内的属性索引字段。不要据此假设所有关联都已解析。S-57 物标查 attributes.OBJL 及 acronym，S-101 查 type。S-101 单元内的数字代码不能跨单元通用。
- `snd_catalogue` 取 SND_FEATURES、SND_ATTRIBUTES 或 S-101 的 SND_INFORMATION。S-57 以数字代码的十进制字符串为键，S-101 以目录代码字符串为键。枚举值在 values 中。目录用于识别与解释，不保证有对应的专用图标。
- `snd_search` 不区分大小写，匹配类型和属性值。检索词最多 4096 个 UTF-8 字节，不含结尾 NUL。空词枚举全部。limit 为 1 至 4096，返回 total 与 indices。范围查询按包围盒相交，包含隐藏物标，不跨日期变更线。
- `snd_pick` 默认半径 9 像素。feature 是首选结果，hits 是按点、线、面和距离排序的候选索引。无命中可缺少 feature。拾取按几何与显示过滤执行，可能命中因碰撞避让而没有绘出图标的物标。
- `snd_diagnostics` 的 omitted 列出无法构造几何的 ENC 记录，suppressed 列出当前受抑制的要素索引。绘制前 eligible 仅表示通过过滤。绘制后可查 draw，含 metadata、layerHidden、typeHidden、overview、outsideViewport、collision、labelCollisionOrClipping 和 geometrySubmitted、symbolSubmitted、labelSubmitted。提交绘制命令不保证最终有可见像素，多点物标以至少一个点提交为准。视图变化时清除上帧状态。

## 栅格与输出

`snd_grid_info` 返回原始坐标系 epsg、verticalDatum、origin、spacing、columns、rows、fields、count、active、time、specification。按原始网格起点和行序读窗口，每行紧密排列。数组元素为两个 float，依次对应 fields，缺测用 NaN 表示。经纬度采样使用最近网格点，范围外或主值缺失返回 JSON 文本 null。S-102 深度与不确定度用米，S-104 水位用米、趋势为产品代码，S-111 流速用节、流向用度。没有自动换算垂直基准。通过 `snd_set_time` 切换后重新渲染。静态栅格只有一个时次，时间可为空。

主机用 `snd_render` 获得从上到下排列的不透明 RGBA8。带行对齐的纹理可使用 `snd_render_stride`，容量至少为 (height − 1) × stride + width × 4。填充字节保持不变。当前实现对非连续输出使用临时帧。

## 原生异步任务

参见 [完整 C 回归用例](../tests/runtime.c)。提交返回空指针时立即读错误。每个库实例最多持有 8 个未销毁任务，包括已完成的任务。开图提交时复制输入，绘制提交时保存不可变视图快照。任务不会在后台访问宿主的 RGBA 缓冲区。以下函数每次在 UI 循环中调用一次。

```c
/* Submit once using snd_render_async(v) or snd_open_async(v, bytes, n).
   For open, pass NULL and 0 as pixels and capacity. */
int tick(snd_view *v, snd_job **pending, uint8_t *pixels, uint32_t capacity) {
    if (!pending || !*pending) return -1;
    uint32_t percent = 0;
    if (snd_job_poll(*pending, &percent) == SND_RUNNING) return 0;
    int ok = snd_job_finish(v, *pending, pixels, capacity);
    snd_job_destroy(*pending);
    *pending = NULL;
    return ok ? 1 : -1;
}
```

- 状态从 RUNNING 进入 READY、FAILED 或 CANCELLED，成功领取后进入 CONSUMED。百分比按解析阶段或已完成瓦片估算。失败时调用 finish 使错误写入原视图。容量不足可以重试，成功结果只能领取一次。
- 原视图的 revision 变化会使渲染结果过期。主图已被替换或更新会使开图任务过期。开图期间的窗口调整会被保留，成功后重新适配视口。旧图仅在成功领取时切换。
- 取消为协作式，解析记录、时次和瓦片之间检查取消请求，正在进行的单次解压或 GPU 命令可能继续执行。destroy 会等待工作线程退出。需要保持 UI 响应时先 cancel，轮询到终态后再 destroy。主视图销毁后只能取消、轮询或释放任务。卸载 SDK 前应销毁全部视图和任务。
- `snd_take_events` 一次读取并清除状态变化和错误标志，可用按位与判断。多个同类事件会合并。任务完成用 poll。Web 构建导出 57 个通用入口和 2 个内存函数，省去原生任务及目录扫描。浏览器由 Worker 调度。

## 缓存与纹理接入

`snd_capabilities` 的 wgpuCompiled 表示编译能力，运行时须检查 `snd_set_backend` 返回值。SND_CPU 与 SND_WGPU 分别为 0 和 1。切换失败时原后端保持不变。设置和统计会等待同一视图中的绘制完成，避免在每次鼠标移动时同步查询统计。

`snd_configure_cache(v,64,48,64,NULL,0,0)` 使用默认预算并关闭磁盘。前三项为瓦片内存、每个图层的栅格内存及显存，单位 MiB，范围 0 至 1024，栅格至少为 1。目录是长度不超过 4096 字节的 UTF-8 路径，末项是 0 至 4095 MiB 的磁盘预算。缓存保留渲染内容，未加密，仅使用应用私有目录。磁盘预算按批次整理。缓存预算不包含源文件、临时帧、在途任务及驱动分配。清除缓存传 0 保留磁盘，传 1 清理当前配置目录内的 SDK 瓦片。

- 完整画面用 `snd_render`。局部输出用 `snd_render_region`，x、y、宽和高相对于原视口。输出从目标缓冲区首地址开始，stride 以字节计。只请求与区域相交的底图瓦片，仍在整个视口计算文字避让并使用整帧临时空间。
- 自行合成时先调用 `snd_visit_tiles`，以 32 字节键缓存 256 × 256 RGBA8 纹理。x、y 可为负，按视口裁切。指针仅在回调内有效，不可重入同一视图。回调返回 0 会中止遍历。随后调用 `snd_render_overlay`，按预乘 Alpha 叠加图标、标注、网格、附加数据集和自定义标记。两次调用间不得修改视图。该接口交付像素，不暴露后端纹理句柄。
- `snd_line_atlas` 返回 4 行宽 16 的 R8 掩码和每行的水平重复周期，顺序为限制区、锚地、航道、等深线。按路径累计像素长度对周期取模。
- `snd_metrics` 返回 backend、threads、frames、lastRenderMs、lod、tiles、reused、memoryHits、diskHits、diskErrors、misses、memoryBytes、indexEntries、atlas、raster 和 gpu。tiles 和 reused 对应最后一次瓦片批次，命中与未命中计数累计。raster 对应主数据集，reads 是请求解码的块数。浏览器计时由 JS 宿主完成。

## 多数据集、标注与量测

原生 `snd_scan_directory` 只列出一层目录中扩展名匹配的文件名，跳过符号链接，最多 16384 项。候选文件需另行加载和校验。宿主选择输入字节后，可用 `snd_layer_add` 或 `snd_layer_import` 附加数据。批量导入失败时全部回滚，输出 ID 数组保持原样，成功时按输入顺序返回。单视图最多 16 个附加数据集。主图切换不清除附加层或标注。

附加层使用同一相机，按 z 和 ID 升序绘制。透明度 0 至 1，每个栅格可独立切换时次。点选结果的 overlays 按相反顺序列出命中的图层，各自的物标索引仅在该图层有效。原有枚举、诊断、搜索、更新和取数接口针对主图。

`snd_annotations` 原子替换全部标注，最多 4096 项，输入上限 1 MiB。传入空数组清除。单点表示圆点，多点表示线，polygon 为 true 时至少三个点。text 最长 76 个 UTF-8 字节，使用当前内置字体。color 为 0 至 16777215 的 RGB 整数。

```json
[{"points":[[122.24,30.1]],"text":"A","color":14565930},
 {"points":[[122.20,30.1],[122.22,30.12],[122.24,30.1]],"polygon":true}]
```

`snd_measure` 接受 2 至 1000000 个经纬度点。lengthM 为相邻点的球面距离之和，areaM2 按闭合环估算面积。适用于小范围查看，未校验自交或环绕极区的多边形。禁止用于导航。
