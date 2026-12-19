# 旧图形 SDK 实际移除记录（2026-12-17）

已移除项目内 VSG、Rocky、vsgBullet、vsgImGui、vsgXchange 的源码、头文件、库、
兼容链接与旧 CMake 接入文件；没有删除独立 Bullet、Dear ImGui、模型或地形。
共移动 17 个入口，路径见 [移除清单](retired-graphics-location.json)。

原始资料完整保存在仓库之外：
`/home/mte/FOLD/LegacyGraphicsArchive/vsgraysimulation-20261217-221838`。
其中 `legacy_graphics` 保存原归档，`removed-project-inputs` 保存其余旧构建入口，
`project-input-snapshots` 保存此次修改前的构建配置。五套源码和原产物散列校验无差异。
没有留项目内兼容链接，也没有删除 `/home/mte/Code` 下其他工程的安装包。

## 构建限制

- 根工程与独立地球入口加载 `cmake/NoLegacyGraphics.cmake`，强制 VSG OFF。
- 禁用旧 SDK 的 CMake 包发现，避免旧缓存或系统安装被自动重新接入。
- 当前源码锁移除 VSG；保留的九项源码校验通过。
- 尚未迁移的业务调用、公共头文件和条件分支保留，便于暴露真实迁移缺口。
- 旧产品可执行文件和自有静态库可能仍含历史静态链接符号；本次没有按模糊文件名批量删除产品产物。

## 实际验证

| 检查 | 结果 |
|---|---|
| `build` 与 `build/no-vsg-product` 重新配置 | 通过，两者 VSG=OFF |
| 项目中旧 SDK 目录、独立库文件、兼容入口扫描 | 无残留 |
| 五产品目标增量编译（`-j2 -k0`） | 失败；Qt 公用视口编译阻塞 |
| 后台服务、浏览器服务目标构建 | 通过；本次为增量检查，没有全量重编译 |
| 两个服务可执行文件旧框架符号检查 | 通过 |
| 无旧框架依赖严格门禁 | 失败，见 [当前报告](after-sdk-removal-gate.md) |

首个编译错误为 `gui/viewport3d/CockpitPhotoPanel.cpp:117`：
`CockpitPhotoPanel does not name a type`，同文件后续大量错误为作用域/类型解析连锁错误。
本轮未修改该业务文件；这不是缺少 SDK 头文件的报错，不能把所有编译失败都归因于移库。

严格审计仍发现 263 个含旧框架引用或声明的文件：12 个产品可达、91 个其他已配置目标、
34 个公共头文件、126 个缺少构建证据的文件。计数包含条件编译分支，不等于 263 个当前编译错误。
因此移除库能揭示启用路径的问题，但不能自动证明被关闭的分支或未参与构建的功能已迁移。

配置/编译日志暂存 `/tmp/vsgraysim-retired-*.log`；小型结构化结果保存在
[验证记录](retired-graphics-verification.json)。本次未进行画面、性能、碰撞或传感器回归。
下一步应先修复 Qt 编译阻塞，再逐项迁移剩余接口并执行完整产品和凯库拉回归；
不能用删除业务功能、关闭检查或恢复旧 SDK 来换取“通过”。
