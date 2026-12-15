# Soundings C ABI 1.1 接入手册

SDK 0.2.0 · [C 头文件](../sdk/include/soundings.h) · [C 调用测试](../tests/test.c) · [栅格取数示例](../tests/grid.c) · [产品支持矩阵](products.md)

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

- ABI 主版本始终由 `snd_abi()` 返回。1.1 增加 26 个入口，保留 1.0 的 14 个入口。动态加载旧库时先查找 `snd_api_version` 符号，缺失时按 1.0 处理。不要对 SDK 结构体使用紧凑对齐。
- 一个句柄同时只允许一个调用者。多个视图可分别放在不同线程。调用同步执行，宿主负责文件、异步调度、显示纹理及取消待处理的 UI 操作。销毁句柄后所有相关指针失效。
- 宿主输入字节仅在调用期间借用。输出数组由宿主分配，须对齐、可写，且不能与句柄、输入、SDK 返回值重叠。长度单位默认字节，几何按点数，栅格按数值对数量。非法指针、编造长度或重复销毁都会导致未定义行为。
- 状态函数用 1 表示成功、0 表示失败。失败后立即复制 `snd_error`。计数为 0 也可表示无矢量或无栅格。1.1 新增 JSON 查询失败返回 NULL。成功返回的 JSON 字符串采用 UTF-8，末尾有 NUL，由句柄持有，下次 JSON 查询前复制。查询失败时不得把上次成功回复当作本次回复。
- 先调用 `snd_copy_reply(v,NULL,0)` 取得含 NUL 的容量，再传入对应大小数组。容量不足时返回所需容量且不写入。该接口复制 JSON，不复制错误文本。WASM 另导出 `snd_alloc`、`snd_free` 以管理线性内存，内存增长后重新获取 JS 数组视图。

## 加载与更新

每个句柄对应一个当前数据集。成功打开自动居中。加载失败或不支持的更新不会切换到半成品。先打开基础图，再按顺序逐个传入更新。以记录头内图幅标识、版次和更新号校验顺序。会在内存中重放已接受的更新，整个序列限 64 MiB 和 256 个文件。不会修改磁盘原件或自动寻找、下载、验证更新。收到受支持的撤销记录后 `snd_info.withdrawn` 为 true，清空物标及画面，须另开新图。更新、打开、切换演示图后重新取得物标索引。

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
