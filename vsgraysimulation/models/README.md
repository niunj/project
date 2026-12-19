# 模型库与地形库

Qt 和 B/S 的模型工作台共用本目录。已有资产目录保留相对路径，贴图和材质文件继续与主资产放在一起。

- 普通模型置于 `models/` 下的资产目录。地形网格置于 `models/Terrain/`。地形工程 `.vsgterrain` 与对应高程文件放在同一目录。
- 吉斯伯恩、静冈和凯库拉的实测影像、高程、体素场景及其绑定放在 [Terrain/Regions](Terrain/Regions/README.md)。每处地形的漫游入口是 `scene/roam.json`。大体积资源包按本地数据管理，地区构建配方仍在 `config/earth/`。
- [library.json](library.json) 登记已有目录的分类、入口文件、预览图和场景对象绑定。TB、JLG、Taipei、Desert、Mountain 保留原始目录。新增独立模型和地形重新打开工作台即可发现，同目录同名的格式变体优先显示一个入口。
- 工作台上传的 GLB 写入 `models/Imports/`，材质档案写入 `models/.profiles/`。既有旧版导入和档案在服务启动时迁入。
- `build/models` 是运行路径链接，`workspace/terrains` 指向 `models/Terrain/Templates`。历史压缩包和不同版本保存在 `models/.archive/`。
- 台北 GLO-30 DSM 与 Sentinel-2B 影像继续通过工程地图声明和 `VSGRAYSIM_TAIPEI_DATA_ROOT` 加载，目录条目引用原工程地形。
