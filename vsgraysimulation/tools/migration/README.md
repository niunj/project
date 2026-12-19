# 旧图形框架迁移审计工具

本目录是独立审计工具，不引入产品链接，不修改引擎公共接口，也不执行配置、编译、模型转换或删除。
默认检查五个产品：场景设计、仿真主控、显控、后台服务和浏览器服务。
Python 3.10+；依赖检查使用主机 `nm`、`readelf`、`ldconfig`，Ninja 构建另需 `ninja`。

## 剩余依赖与严格门禁

```bash
python3 tools/migration/legacy_dependencies.py \
  --build build --build build/no-vsg-product --inspect-binaries \
  --output docs/migration/legacy-dependency-inventory.json

python3 tools/migration/legacy_dependencies.py \
  --build build/no-vsg-product --inspect-binaries --strict \
  --output docs/migration/no-vsg-product-gate.json
```

默认是调查模式，成功生成调查报告返回 0，不表示产品已无旧依赖。
`--strict` 有任何未满足项返回 1；参数或执行错误不应被当作通过。
不要将调查模式的退出码用作 CI 发布门禁。

工具依据 CMake 生成的 Unix Makefiles/Ninja 构建信息，而不是仅搜索根 CMake：

- 由产品向下收集目标依赖，结合 `compile_commands.json` 确认编译单元所属目标。
- `.o.d` 或 Ninja deps 提供头文件消费证据；没有证据的文件标记未证实，不推定可删除。
- 分离代码与注释/字符串，识别旧头文件、类型调用和前向命名空间声明。
- `rockyenv::`、自研 `rocky_env` 路径、Bullet 和独立 Dear ImGui 不作为旧桥接库误报。
- 检查源码公共接口、编译路径、实际头文件依赖、静态库/产品符号及 ELF 直接和间接动态依赖。
- 未配置的产品、缺失二进制、缺失对象/头文件证据、过期对象和无法检查的符号均不能通过。
- 严格模式也拒绝正式源码目录里被构建排除但仍引用旧框架的代码；应迁移或放入独立归档，不能只从 CMake 删掉来通过。

所有路径读取都针对指定构建目录；**不会生成 File API 查询、重新运行 CMake 或触发构建**。
Ninja `-n` 仅检查是否仍有待构建任务。Make 构建通过对象、源文件和 depfile 时间关系发现部分过期情况。
在主对话持续修改或构建时，结果是时间点快照；最终门禁应在完整构建结束、工作区稳定时重新执行。

边界：静态检查不能穷举运行期拼接的 `dlopen`/插件路径，不证明发布包在另一机器可运行，
也不替代画质、物理、传感器及交互回归。ELF 依赖解析依据本机 RPATH/RUNPATH、环境和 ldconfig 缓存。
发布时还需在干净环境检查实际打包库、资源和插件。

## 独立归档

2026-12-17：以下是迁移期的历史命令。归档已移出仓库，位置见
`docs/migration/retired-graphics-location.json`。不要重新创建项目内 `legacy_graphics`。
工具的旧路径映射检查包含兼容链接要求；这些链接现已主动移除，不能把该映射失败当作源码损坏。


```bash
python3 tools/migration/legacy_archive.py \
  --output legacy_graphics/metadata/archive-catalogue.json
```

常规执行只校验已有源码和产物基线，写指定报告。源代码缺失/改动、库文件变化或归档映射错误返回 1。
首次产物基线使用 `--record`，已有基线禁止覆盖，不允许自动认可新差异。
如需导入已存在的安装前缀，显式传入 `--import-prefix vsgImGui=/path/to/install`；
仅复制 `include/lib/share` 到被 Git 忽略的 `legacy_graphics/artifacts/external-install/`。
目标已存在就拒绝覆盖。不会移动或修改原 SDK。

源码、来源信息、校验清单可由 Git 管理；编译库仍是本地归档，未进入 Git。
同一版本号不保证本地补丁、编译选项和 ABI 相同。外部补入的库明确记录来源及“不保证与归档源码逐一对应”。

## 旧模型资产

```bash
python3 tools/migration/legacy_assets.py \
  --output docs/migration/legacy-asset-inventory.json
```

统计 `models` 中的 VSG/OSG/IVE 实体文件，扫描配置、模型清单和代码字面量的引用。
区分精确路径、旧绝对根路径候选、仅文件名候选；记录扫描跳过的大文档及未解析引用。
显式 `.native.glb/.native.gltf/.native.obj` 采用当前原生读取器的优先顺序；
同目录 OBJ/GLB 或 `*.obj.vsgb` 对应原模只记录为候选，不自动重定向或声称等价。

## 回归测试

```bash
python3 tests/migration/test_legacy_audit.py
```

包含静态链接旧符号、间接动态链接、缺失产品、被排除的旧业务代码、注释误报、
Make 子目录链接路径、Ninja 传递依赖、归档覆盖保护和模型替代路径歧义等案例。
