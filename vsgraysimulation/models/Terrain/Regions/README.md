# 当前地区样板：凯库拉

2026-12-16 按用户要求，只保留凯库拉作为地区地形开发与验收样板。吉斯伯恩、静冈及其他旧地区资源已列入清理；历史构建配方保留，不代表对应数据仍在。

- 精细漫游：`kaikoura/semantic/roam.json`
- 编辑工程：`kaikoura/semantic/detail.vscene.json`
- 编辑分区：`kaikoura/semantic/editor-sectors.json`
- 区域配方：`config/earth/kaikoura-terrain-region.json`
- 地物配方：`config/earth/kaikoura-terrain-detail.json`

影像采样 5 cm，裸地 DTM 采样 1 m；当前区域单元为 5 m。不同精度不能混为一谈。`sources/`、`base/`、`detail/`、`semantic/`、`earth/` 等是同一地区的来源和构建依赖，不是多套不同地区。`shared/` 保存共享资源。

从仓库根目录打开：

```sh
build/gui/sim_earth_gui_tests --native-roam models/Terrain/Regions/kaikoura/semantic/roam.json
```

完整编辑设计见 [精细环境编辑设计](../../../docs/fine_environment_authoring_design.md)。不要只复制 roam.json，部署需要其引用的完整资源。
