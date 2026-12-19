#!/usr/bin/env python3
"""Rebuild the product-to-source map from a configured Ninja tree, without compiling."""
from __future__ import annotations

import argparse
import collections
import json
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parents[2]
PRODUCTS = {
    '设计': 'vsgraysim_scene_designer',
    '主控': 'vsgraysim_sim_control',
    '显控': 'vsgraysim_control',
    '服务': 'vsgraysim_sim_service',
}
OBJECT = re.compile(r'(?:^|\s)-o\s+"?([^"\s]*CMakeFiles/([^/]+)\.dir/[^"\n]*?\.o)"?(?=\s|$)')


def inventory(build: Path):
    config = (build / 'CMakeCache.txt').read_text()
    if 'VSGRAYSIM_ENABLE_VSG:BOOL=OFF' not in config.splitlines():
        raise ValueError('expected the no-vsg-product configuration')
    if f'CMAKE_HOME_DIRECTORY:INTERNAL={ROOT}' not in config.splitlines():
        raise ValueError('Ninja build belongs to another source tree')
    database = {}
    for row in json.loads((build / 'compile_commands.json').read_text()):
        obj = OBJECT.search(row['command'])
        if not obj:
            continue
        source = (Path(row['directory']) / row['file']).resolve()
        if not source.is_relative_to(ROOT) or source.is_relative_to(build):
            continue
        relative = source.relative_to(ROOT)
        if relative.parts[0] in ('third_party', 'build'):
            continue
        database[obj[1]] = obj[2], relative.as_posix()

    files = collections.defaultdict(set)
    for label, target in PRODUCTS.items():
        commands = subprocess.check_output(['ninja', '-C', str(build), '-t', 'commands', target], text=True)
        for command in commands.splitlines():
            obj = OBJECT.search(command)
            if obj and obj[1] in database:
                files[database[obj[1]]].add(label)
        if not any(key[0] == target and label in owners for key, owners in files.items()):
            raise ValueError(f'missing product entry for {target}, check compile_commands.json')
    return files


def render(files):
    grouped = collections.defaultdict(list)
    for (target, source), owners in sorted(files.items()):
        grouped[target, tuple(label for label in PRODUCTS if label in owners)].append(source)
    lines = [
        '# 四个正式程序的编译单元索引', '',
        '[返回架构总览](engine_architecture.md) · [生成脚本](../tools/migration/native_product_map.py)', '',
        '本表取自 `no-vsg-product` 配置的 Ninja 命令图与编译数据库。按构建目标和使用方分组，展开可定位源文件。',
        '只列仓库内有独立编译命令的源文件，排除第三方、生成文件、头文件、着色器和运行时动态资源。',
        '勾选表示该程序的构建依赖可达该编译单元。静态链接时可能裁掉未用符号，动态加载的功能也需单独验证。', '',
        f'共 {len(set(t for t, _ in files))} 个构建目标，{len(set(s for _, s in files))} 个不同源文件。', '',
        '| 构建目标 | 单元 | 设计 | 主控 | 显控 | 服务 |', '|---|---:|:---:|:---:|:---:|:---:|',
    ]
    for i, ((target, owners), sources) in enumerate(grouped.items(), 1):
        marks = ' | '.join('✓' if label in owners else '·' for label in PRODUCTS)
        lines.append(f'| [`{target}`](#unit-{i}) | {len(sources)} | {marks} |')
    lines += ['', '## 源文件', '']
    for i, ((target, owners), sources) in enumerate(grouped.items(), 1):
        lines += [f'<a id="unit-{i}"></a>', '', '<details>',
                  f'<summary>{target} · {"、".join(owners)} · {len(sources)}</summary>', '']
        lines += [f'- [`{path}`](../{path})' for path in sources]
        lines += ['', '</details>', '']
    return '\n'.join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, default=ROOT / 'build/no-vsg-product')
    parser.add_argument('--check', action='store_true', help='fail if the published map is stale')
    args = parser.parse_args()
    report = ROOT / 'docs/engine_product_sources.md'
    content = render(inventory(args.build.resolve()))
    if args.check:
        if not report.is_file() or report.read_text() != content:
            raise SystemExit('Product source map is stale. Re-run without --check after CMake configuration.')
    else:
        report.write_text(content)


if __name__ == '__main__':
    main()
