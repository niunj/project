# Managed graphics dependency sources

This directory contains the actual dependency sources used by the local-source
build. A checkout or source export includes these files; CMake does not clone a
branch or fetch missing submodules while configuring. Build products belong in
the build tree, outside these source directories.

## Pinned baseline

| Source directory | Version | Upstream revision |
| --- | --- | --- |
| `support/imgui` | 1.91.6 | `993fa347495860ed44b83574254ef2a317d0c14f` |
| `support/implot` | 0.17 | `f156599faefe316f7dd20fe6c783bf87c8bb6fd9` |
| `glm` | 0.9.9.8 | `bf71a834948186f4097caa076cd2663c69a10e1e` |
| `json` | 3.11.2 | `bc889afb4c5bf1c0d8ee29ef35eaaf4c8bef8a5d` |
| `spdlog` | 1.10.0 | `76fb40d95455f249bd70824ecfcae7a8f0930fa3` |
| `entt` | 3.13.2 | `78213075654a688e9da6bc49f7f873d25c26d12c` |

`upstream.lock.json` records the repository, full commit, archive URL and real
SHA-256 digest for each import. `manifests/*.json` records every imported file
and its SHA-256, including nested sources. The archive hashes identify upstream
downloads; the manifests identify the expanded source trees and reviewed local
changes. They are deliberately different records.

All consumers must rebuild against the same local-source baseline.

Dear ImGui and ImPlot are pinned independently. Only the Vulkan backend,
core sources and C++ helpers of Dear ImGui are required. Its local config uses
VkDescriptorSet for texture IDs in all consumers.

The physics engine owns its Bullet world directly. The vsgBullet bridge and
its upstream source snapshot have been removed.

## Making and reviewing changes

Run source verification from the repository root:

```bash
python3 tools/dependencies/verify_sources.py --repo .
```

Edit dependency sources directly when an engine change is needed. Review and
test the change, then explicitly update the reviewed manifests with a reason:

```bash
python3 tools/dependencies/verify_sources.py --repo . \
  --record-local-changes imgui --reason "Describe the reviewed UI change"
```

Do not change
an upstream commit or archive digest to conceal a local patch. An upstream
upgrade is a separate source import followed by compatibility tests and an
explicit lock update. The tool never silently blesses changed or missing files.

The parent project owns build integration in `cmake/`. Generated public headers
are placed in the build directory so configuring or compiling does not mutate
these locked upstream trees. Bullet, Assimp and OpenUSD are repository-managed sources. Lower-level
GDAL/PROJ and other packaged libraries live in `deps/`; Qt and Vulkan/CUDA
SDKs remain external prerequisites;
see `docs/build_dependencies.md` for the supported build entry points and scope.

## Licenses

Upstream license files and source notices are retained.
ImGui, ImPlot, JSON, spdlog and EnTT use MIT terms. GLM's original dual-license
notice is retained in `glm/copying.txt`, including its MIT option. spdlog's
bundled fmt notices remain in its source headers. The exact notice paths are
recorded per dependency in the lock file.

The attribution and MIT notice for the adapted solar and lunar orbit
calculation are in `../LICENSES/rocky-mit.txt`.

## Retired graphics SDKs

VSG, Rocky, vsgBullet, vsgImGui and vsgXchange sources, headers, libraries and
compatibility symlinks have been removed from this repository. Their retained
archive is outside the Git checkout; see
[`../docs/migration/retired-graphics-location.json`](../docs/migration/retired-graphics-location.json).
`cmake/NoLegacyGraphics.cmake` forces VSG OFF and disables package discovery for
these SDKs. Bullet and Dear ImGui remain active independent dependencies.
Old application consumers are retained to expose migration failures during
compilation. Physical SDK removal does not mean all products have migrated.
