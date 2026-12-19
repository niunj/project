#!/usr/bin/env python3
"""Read-only legacy graphics audit. No configure, compile, download or deletion.

Reports evidence, not just matches: product closures, compile flags, compiler
header dependencies, public APIs and static/dynamic binary inspection. --strict
fails closed on missing products/artifacts/tools or incomplete evidence.
"""
from __future__ import annotations
import argparse
from collections import Counter, defaultdict
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
from datetime import datetime, timezone

PRODUCTS = ('vsgraysim_scene_designer', 'vsgraysim_sim_control',
            'vsgraysim_control', 'vsgraysim_sim_service', 'vsgraysim_web_view')
ROOTS = ('app', 'gui', 'include', 'lib', 'src', 'env_modules', 'service', 'tools', 'tests')
NAMES = r'(?:vsg|rocky|vsgImGui|vsgXchange|vsgBullet|vsgbCollision|vsgbDynamics|vsgbInteraction)'
SYMBOL = re.compile(r'(?<![\w])' + NAMES + r'\s*::')
DECLARATION = re.compile(r'\bnamespace\s+' + NAMES + r'(?=\s*[{=:])')
HEADER = re.compile(r'^\s*#\s*include\s*[<"](' + NAMES + r'/[^>"\n]+)', re.M)
PATH_REF = re.compile(r'(?:^|[/\\])(?:' + NAMES + r')(?=[/\\.]|$)|(?:^|/)lib' + NAMES + r'(?=\.|$)|^-l' + NAMES + r'$')
TARGET = re.compile(r'(?:^|/)CMakeFiles/([^/]+)\.dir(?:/|$)')
LEX = re.compile(r'R"(?P<tag>[^ ()\\\t\r\n]{0,16})\(.*?\)(?P=tag)"|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|//[^\n]*|/\*.*?\*/', re.S)

def cleaned(text, strings=False):
    def replace(m):
        if strings or m.group().startswith(('//', '/*')):
            return ''.join('\n' if c == '\n' else ' ' for c in m.group())
        return m.group()
    return LEX.sub(replace, text)

def references(text):
    includes = cleaned(text)
    code = cleaned(text, True)
    found = []
    for kind, pattern, value in [('include', HEADER, includes), ('type_or_call', SYMBOL, code), ('namespace_declaration', DECLARATION, code)]:
        for m in pattern.finditer(value):
            found.append({'line': value.count('\n', 0, m.start()) + 1,
                          'kind': kind, 'token': m.group(1) if kind == 'include' else m.group().strip()})
    return sorted(found, key=lambda x: (x['line'], x['kind']))

def run(args, timeout=90):
    try:
        p = subprocess.run(args, capture_output=True, text=True, errors='replace', timeout=timeout)
        return p.returncode, p.stdout, p.stderr
    except (OSError, subprocess.TimeoutExpired) as e:
        return -1, '', str(e)

def relative(path, repo):
    try: return str(Path(path).resolve().relative_to(repo))
    except ValueError: return str(Path(path).resolve())

def owner(path):
    m = TARGET.search(str(path))
    return m.group(1) if m else None

def words(line):
    # CMake generated Ninja escapes spaces, colons and dollar signs.
    return [s.replace('\x01', ' ').replace('$:', ':').replace('$$', '$')
            for s in line.replace('$ ', '\x01').split()]

def read_graph(build):
    graph, artifacts, errors = {}, {}, []
    dirs_file = build / 'CMakeFiles/TargetDirectories.txt'
    if not dirs_file.exists(): return {}, {}, ['missing TargetDirectories.txt'], set()
    dirs = {owner(p): Path(p) for p in dirs_file.read_text().splitlines() if owner(p)}
    if (build / 'build.ninja').exists():
        edges = {}
        text = (build / 'build.ninja').read_text().replace('$\n', '')
        for line in text.splitlines():
            if not line.startswith('build '): continue
            split = re.split(r'(?<!\$): ', line[6:], maxsplit=1)
            if len(split) != 2: continue
            outs, inputs = words(split[0]), words(split[1])
            if not inputs: continue
            for out in outs:
                edges[out] = (inputs[0], [x for x in inputs[1:] if x not in ('|', '||', '|@')])
        for target in dirs:
            if target not in edges: continue
            visited, pending, dependencies = set(), [target], set()
            while pending:
                n = pending.pop()
                if n in visited: continue
                visited.add(n)
                own = owner(n)
                if own: dependencies.add(own)
                if n in dirs: dependencies.add(n)
                rule, children = edges.get(n, ('', []))
                if 'LINKER' in rule and n != target:
                    # Product alias normally names exactly one final artifact.
                    if n in edges[target][1]: artifacts[target] = build / n
                pending.extend(children)
            graph[target] = dependencies - {target}
        # Imported binary dependencies are retained independently of target names.
        return graph, artifacts, errors, set(edges)
    for target, directory in dirs.items():
        info = directory / 'DependInfo.cmake'
        if not info.exists(): continue
        text = info.read_text()
        section = re.search(r'set\(CMAKE_TARGET_LINKED_INFO_FILES\s+(.*?)\)', text, re.S)
        graph[target] = {owner(p) for p in re.findall(r'"([^"]+)"', section.group(1))} - {None} if section else set()
        link = directory / 'link.txt'
        if link.exists():
            link_directory = directory.parent.parent
            for line in link.read_text().splitlines():
                tokens = shlex.split(line)
                if '-o' in tokens:
                    artifacts[target] = link_directory / tokens[tokens.index('-o')+1]
                elif tokens and Path(tokens[0]).name in ('ar', 'gcc-ar', 'llvm-ar'):
                    files = [t for t in tokens[1:] if t.endswith('.a')]
                    if files: artifacts[target] = link_directory / files[0]
    if not graph: errors.append('unsupported or empty generated build graph')
    return graph, artifacts, errors, set(dirs)

def closure(graph, root):
    todo, seen = [root], set()
    while todo:
        n = todo.pop()
        if n in seen: continue
        seen.add(n); todo.extend(graph.get(n, ()))
    return seen

def binary_check(path):
    result = {'path': str(path), 'exists': path.is_file(), 'errors': [], 'symbols': [], 'needed': []}
    if not path.is_file(): result['errors'].append('missing_artifact'); return result
    before = path.stat()
    code, output, err = run(['nm', '-C', str(path)])
    if code or not output.strip(): result['errors'].append('symbol_inspection_unavailable_or_stripped: ' + err[:200])
    matches = [s.strip() for s in output.splitlines() if SYMBOL.search(s)]
    result['symbol_count'] = len(matches); result['symbols'] = matches[:12]
    if path.suffix != '.a':
        code, output, err = run(['readelf', '-d', str(path)])
        if code: result['errors'].append('dynamic_inspection_failed: ' + err[:200])
        result['needed'] = re.findall(r'\(NEEDED\).*?\[([^\]]+)\]', output)
        result['legacy_needed'] = [n for n in result['needed'] if PATH_REF.search(n)]
        code, output, err = run(['readelf', '-h', str(path)])
        if code: result['errors'].append('ELF_header_unavailable')
    after = path.stat()
    if (before.st_mtime_ns, before.st_size) != (after.st_mtime_ns, after.st_size): result['errors'].append('artifact_changed_during_audit')
    result['bytes'] = after.st_size
    return result

def runtime_chain(paths):
    """Inspect ELF DT_NEEDED recursively without executing ldd or any library.

    Resolve recorded RPATH/RUNPATH, environment, then the host ldconfig cache.
    This is host-specific evidence, not a promise of relocation to other hosts.
    """
    _,cache,_=run(['ldconfig','-p'])
    providers=defaultdict(list)
    for name,path in re.findall(r'^\s*(\S+)\s+\([^\n]+\)\s+=>\s+(\S+)',cache,re.M):providers[name].append(Path(path))
    todo=[(p,[]) for p in paths if p.is_file() and p.suffix!='.a'];seen=set();records=[];errors=[]
    while todo:
        path,inherited=todo.pop();path=path.resolve()
        key=(str(path),tuple(inherited))
        if key in seen:continue
        seen.add(key)
        if len(seen)>2048:errors.append('runtime_dependency_graph_limit');break
        code,output,err=run(['readelf','-d',str(path)])
        if code:errors.append('runtime_readelf_failed: '+str(path));continue
        needed=re.findall(r'\(NEEDED\).*?\[([^\]]+)\]',output)
        rpath=re.findall(r'\(RPATH\).*?\[([^\]]+)\]',output)
        runpath=re.findall(r'\(RUNPATH\).*?\[([^\]]+)\]',output)
        def expand(values):
            return [x.replace('${ORIGIN}',str(path.parent)).replace('$ORIGIN',str(path.parent))
                    for value in values for x in value.split(':') if x]
        old=expand(rpath) if not runpath else []
        env=[x for x in os.environ.get('LD_LIBRARY_PATH','').split(':') if x]
        dirs=old+inherited+env+expand(runpath)
        row={'path':str(path),'needed':needed,'legacy_needed':[n for n in needed if PATH_REF.search(n)],'resolved':{}}
        for name in needed:
            candidates=([Path(name)] if '/' in name else [Path(d)/name for d in dirs]+providers[name])
            found=next((p for p in candidates if p.is_file()),None)
            if found is None:errors.append('unresolved_runtime_library: '+str(path)+' -> '+name)
            else:
                row['resolved'][name]=str(found.resolve())
                todo.append((found,list(dict.fromkeys(old+inherited))))
        records.append(row)
    return {'libraries':records,'errors':sorted(set(errors)),
            'legacy_edges':[{'path':r['path'],'needed':r['legacy_needed']} for r in records if r['legacy_needed']],
            'scope':'host ELF dependency closure; dlopen/plugin paths and shipped-package relocation require integration validation'}

def build_evidence(build, repo, products, inspect):
    graph, artifacts, errors, nodes = read_graph(build)
    graph_products = {p: sorted(closure(graph, p)) if p in graph else [] for p in products}
    active = set().union(*(set(v) for v in graph_products.values()))
    commands_file = build / 'compile_commands.json'
    commands = json.loads(commands_file.read_text()) if commands_file.exists() else []
    if not commands: errors.append('missing_or_empty_compile_commands')
    compiled, headers, flag_hits, stale = defaultdict(set), defaultdict(set), [], []
    object_owners = {}
    existing_objects, dependency_evidence = set(), set()
    for row in commands:
        args = row.get('arguments') or shlex.split(row['command'])
        out = row.get('output')
        if not out and '-o' in args: out = args[args.index('-o') + 1]
        own = owner(out or '')
        if not own: errors.append('unresolved_compile_target: ' + row['file']); continue
        source = Path(row['file']); source = source if source.is_absolute() else Path(row['directory']) / source
        compiled[relative(source, repo)].add(own)
        obj = Path(row['directory']) / out
        object_owners[str(obj.resolve())] = own
        if own in active and obj.exists():existing_objects.add(str(obj.resolve()))
        if own in active:
            bad = [s for s in args if PATH_REF.search(s.lstrip('-I')) or 'legacy_graphics/sources/' in s]
            if bad: flag_hits.append({'target': own, 'source': relative(source, repo), 'arguments': bad})
            if not obj.exists(): stale.append({'target': own, 'reason': 'object_missing', 'file': relative(obj, repo)})
            elif source.exists() and source.stat().st_mtime_ns > obj.stat().st_mtime_ns:
                stale.append({'target': own, 'reason': 'source_newer_than_object', 'file': relative(source, repo)})
        dep = Path(str(obj) + '.d')
        if dep.exists():
            dependency_evidence.add(str(obj.resolve()))
            value = dep.read_text(errors='replace').replace('\\\n', '')
            for token in shlex.split(value):
                if token.endswith(':'): continue
                path = Path(row['directory']) / token
                # A relocated/deleted header in a stale depfile remains useful
                # evidence. Do not silently discard it as if never consumed.
                headers[relative(path, repo)].add(own)
                if own in active and not path.exists():
                    stale.append({'target':own,'reason':'header_dependency_missing','file':relative(path,repo)})
                if own in active and path.exists() and obj.exists() and path.stat().st_mtime_ns > obj.stat().st_mtime_ns:
                    stale.append({'target': own, 'reason': 'header_newer_than_object', 'file': relative(path, repo)})
    if (build / 'build.ninja').exists():
        code, output, err = run(['ninja', '-C', str(build), '-t', 'deps'])
        if code: errors.append('compiler_header_dependencies_unavailable: ' + err[:150])
        current = None
        for line in output.splitlines():
            if line and not line[0].isspace():
                object_path=str((build / line.split(': #deps', 1)[0]).resolve())
                current = object_owners.get(object_path)
                if current:dependency_evidence.add(object_path)
            elif current and line.startswith('    '):
                headers[relative(build / line.strip(), repo)].add(current)
        code, output, err = run(['ninja', '-C', str(build), '-n', *products])
        if code or 'no work to do' not in output:
            errors.append('product_build_not_up_to_date_or_failed_dry_run')
    missing_deps=sorted(existing_objects-dependency_evidence)
    if missing_deps:errors.append(f'compiler_header_dependency_evidence_missing_for_{len(missing_deps)}_objects')
    legacy_headers=[{'header':h,'targets':sorted(set(ts)&active)} for h,ts in headers.items()
                    if set(ts)&active and (PATH_REF.search(h) or 'legacy_graphics/sources/' in h)]
    checks = {}
    if inspect:
        for name in sorted(active):
            if name in artifacts: checks[name] = binary_check(artifacts[name])
    for p in products:
        if not graph_products[p]: errors.append('product_not_configured: ' + p)
        if p not in artifacts or not artifacts[p].is_file(): errors.append('product_binary_missing: ' + p)
    cache = build / 'CMakeCache.txt'
    flags = {}
    if cache.exists():
        for line in cache.read_text().splitlines():
            m = re.match(r'(VSGRAYSIM_(?:ENABLE_VSG|ENABLE_USD|BUILD_GUI|BUILD_SERVICE|RENDER_ONLY|PHYSICS_ONLY)):[^=]+=(.*)', line)
            if m: flags[m.group(1)] = m.group(2)
    legacy_targets = sorted(n for n in active if re.fullmatch(NAMES, n))
    runtime = runtime_chain([artifacts[p] for p in products if p in artifacts]) if inspect else None
    return {'directory': str(build), 'flags': flags, 'errors': sorted(set(errors)),
            'product_closures': graph_products, 'legacy_targets': legacy_targets,
            'legacy_header_hits':legacy_headers,'missing_header_evidence':missing_deps[:20],
            'compile_path_hits': flag_hits, 'stale_or_missing_objects': stale,
            'binaries': checks, 'runtime_dependencies':runtime, 'binary_inspection_requested': inspect,
            'compiled': {k: sorted(v) for k,v in compiled.items()},
            'headers': {k: sorted(v) for k,v in headers.items()}}

def module_action(path):
    if 'sensor' in path.lower() or 'Equipment' in path:
        return '原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性'
    if path.startswith('gui/'):
        return '原生视口、相机/拾取/对象命令；验收操作、动画与状态回报'
    if 'Legacy' in path or 'objloader' in path:
        return '移至离线转换或原生导入；验收单位、部件、材质及挂点'
    if path.startswith(('lib/rendering/', 'lib/voxel_earth/', 'env_modules/')):
        return '原生场景数据、资源与帧调度；保留效果算法并做同机位回归'
    return '引擎自有数学/场景接口；保持体素、物理及场景发布语义'

def source_inventory(repo, builds):
    result = []
    for folder in ROOTS:
        if not (repo / folder).is_dir(): continue
        for path in sorted((repo / folder).rglob('*')):
            if path.suffix not in ('.h','.hpp','.cpp','.cc','.cxx','.c','.inl'): continue
            if path.is_symlink(): continue
            text = path.read_text(errors='replace'); hits = references(text)
            if not hits: continue
            rel = relative(path, repo); uses=[]
            for b in builds:
                ts = set(b['compiled'].get(rel, [])); hs = set(b['headers'].get(rel, []))
                ps = [p for p,c in b['product_closures'].items() if (ts|hs).intersection(c)]
                if ts or hs: uses.append({'build': b['directory'], 'compiled_targets': sorted(ts), 'header_consumers': sorted(hs), 'products': ps})
            if any(u['products'] for u in uses): status='product_reachable'
            elif rel.startswith('include/'): status='public_header'
            elif uses: status='other_configured_target'
            else: status='no_build_evidence_not_proven_unused'
            result.append({'file':rel,'sha256':hashlib.sha256(text.encode()).hexdigest(), 'status':status,
                           'public_header':rel.startswith('include/'), 'uses':uses,'references':hits,
                           'migration_and_acceptance':module_action(rel)})
    return result

def gate(report):
    reasons=[]
    if not report['builds']: reasons.append('no_build_evidence')
    for b in report['builds']:
        reasons.extend(b['errors'])
        if b['flags'].get('VSGRAYSIM_ENABLE_VSG') != 'OFF': reasons.append('full_product_not_explicitly_VSG_OFF')
        if b['legacy_targets']: reasons.append('legacy_targets_reachable')
        if b['compile_path_hits']: reasons.append('legacy_compile_paths')
        if b.get('legacy_header_hits'):reasons.append('legacy_compiler_header_dependencies')
        if b['stale_or_missing_objects']: reasons.append('missing_or_stale_objects')
        if not b['binary_inspection_requested']: reasons.append('binary_inspection_not_requested')
        runtime=b.get('runtime_dependencies')
        if runtime:
            if runtime['errors']:reasons.append('runtime_dependency_resolution_incomplete')
            if runtime['legacy_edges']:reasons.append('legacy_transitive_runtime_dependency')
        for name, check in b['binaries'].items():
            if check['errors']: reasons.append('binary_evidence_incomplete: '+name)
            if check.get('symbol_count') or check.get('legacy_needed'): reasons.append('legacy_binary_dependency: '+name)
        for p in report['required_products']:
            if p not in b['binaries']: reasons.append('required_product_not_inspected: '+p)
    if any(s['status']=='product_reachable' or s['public_header'] for s in report['sources']): reasons.append('legacy_code_in_product_or_public_API')
    if any(s['file'].split('/')[0] not in ('tests','tools') for s in report['sources']):
        reasons.append('legacy_production_source_outside_archive_including_inactive_code')
    return sorted(set(reasons))

def markdown(report):
    counts=Counter(s['status'] for s in report['sources'])
    lines=['# 旧图形依赖剩余清单', '', '只读快照；不将缺少编译证据的文件判定为可删除。归档和第三方源码不在产品源码扫描范围。', '',
           f"文件分类：`{dict(counts)}`。严格检查：**{'FAIL' if report['gate_failures'] else 'PASS'}**。", '',
           '## 构建与产品', '']
    for b in report['builds']:
        lines += [f"- `{b['directory']}`：VSG={b['flags'].get('VSGRAYSIM_ENABLE_VSG','unknown')}；旧目标={b['legacy_targets']}；旧编译路径记录={len(b['compile_path_hits'])}；未完成/过期对象={len(b['stale_or_missing_objects'])}。",
                  '  检查缺口：'+('; '.join(b['errors']) or '无配置级缺口')]
    lines += ['', '## 文件、消费者与迁移要求', '', '| 文件 | 证据分类 | 目标/产品 | 替代与验收 |', '|---|---|---|---|']
    for s in report['sources']:
        targets=sorted({t for u in s['uses'] for t in u['compiled_targets']+u['header_consumers']})
        ps=sorted({p for u in s['uses'] for p in u['products']})
        lines.append(f"| `{s['file']}` | {s['status']} | {', '.join(targets)}<br>{', '.join(ps)} | {s['migration_and_acceptance']} |")
    lines += ['', '## 严格检查未满足项', '']+['- '+s for s in report['gate_failures']]
    lines += ['', '本工具检查依赖退出，不替代场景画质、多波段、物理、交互或性能验收。CMake 生成的编译图与源码可能正被其他工作更新；发现未完成构建时不能给出发布通过结论。', '']
    return '\n'.join(lines)

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--repo',type=Path,default=Path(__file__).resolve().parents[2])
    p.add_argument('--build',type=Path,action='append',required=True)
    p.add_argument('--inspect-binaries',action='store_true')
    p.add_argument('--strict',action='store_true')
    p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();repo=a.repo.resolve()
    builds=[build_evidence(b.resolve(),repo,PRODUCTS,a.inspect_binaries) for b in a.build]
    report={'schema':'vsgraysim.legacy_dependency_audit','version':1,'captured_at_utc':datetime.now(timezone.utc).isoformat(),
            'required_products':list(PRODUCTS),'builds':builds}
    report['sources']=source_inventory(repo,builds)
    report['gate_failures']=gate(report)
    # Internal header/TU indexes are used for classification, not duplicated in
    # the saved report. Keep full relevant consumers on each source finding.
    for b in builds:
        b['indexed_translation_units']=len(b.pop('compiled'))
        b['indexed_header_paths']=len(b.pop('headers'))
        stale=b['stale_or_missing_objects']
        b['stale_or_missing_object_count']=len(stale)
        b['stale_or_missing_objects']=stale[:100]
    a.output.parent.mkdir(parents=True,exist_ok=True)
    a.output.write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n')
    a.output.with_suffix('.md').write_text(markdown(report))
    print(json.dumps({'source_files':len(report['sources']),'gate_failures':len(report['gate_failures']),'report':str(a.output)},ensure_ascii=False))
    return 1 if a.strict and report['gate_failures'] else 0

if __name__=='__main__': sys.exit(main())
