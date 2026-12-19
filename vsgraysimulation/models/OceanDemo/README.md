# 海洋验证资产

本目录保存程序生成的合成海床，供近岸测深和碰撞验收使用。海床范围为 128 × 128 m，顶面约 −14 m，底面为 −18 m。测深结果使用这块合成地形，来源是示例计算。

`assumed-seabed.obj`、`demo.mtl` 和 `sand.png` 可由 `python3 tools/earth/build_ocean_demo_assets.py` 重新生成。海洋场景中的船舶和潜器引用各自的本地型号目录。
