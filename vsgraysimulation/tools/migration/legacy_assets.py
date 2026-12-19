#!/usr/bin/env python3
"""Inventory old model formats and explicit native sidecars; never convert assets.

Reference resolution is evidence-based: exact project/document-relative paths
are distinguished from basename-only candidates. Sibling meshes are candidates,
not proven equivalent replacements. No geometry/texture fidelity is inferred.
"""
from __future__ import annotations
import argparse
from collections import Counter, defaultdict
import json
import os
from pathlib import Path
import re
import sys
from urllib.parse import unquote
from legacy_archive import digest

OLD={'.vsg','.vsgb','.vsgt','.osg','.osgb','.osgt','.ive'}
NEW={'.obj','.glb','.gltf','.fbx','.usd','.usda','.usdc','.usdz'}
TOKEN=re.compile(r'''[^\s"'<>;,={}\[\]()]+?\.(?:vsgb|vsgt|vsg|osgb|osgt|osg|ive)(?![\w.])''',re.I)
SKIP={'.git','.archive','.profiles','__pycache__'}

def walk(root):
    for base,dirs,names in os.walk(root,followlinks=False):
        dirs[:]=[d for d in dirs if d not in SKIP and not (Path(base)/d).is_symlink()]
        for name in names:yield Path(base)/name

def resolve_reference(value, document, repo, paths):
    value=unquote(value).replace('\\','/')
    if value.startswith('file://'):value=value[7:]
    attempts=[Path(value)] if Path(value).is_absolute() else [document.parent/value,repo/value,repo/'models'/value]
    for candidate in attempts:
        found=paths.get(str(candidate.resolve()))
        if found:return [found],'exact_path'
    # Partial historical absolute roots may be recognized, but not auto-rewritten.
    if '/models/' in value:
        found=paths.get(str((repo/'models'/value.split('/models/',1)[1]).resolve()))
        if found:return [found],'historical_root_candidate'
    return [rel for full,rel in paths.items() if Path(full).name==Path(value).name],'basename_candidate'

def sidecar(asset):
    for suffix in ('.native.glb','.native.gltf','.native.obj'):
        candidate=Path(str(asset)+suffix)
        if candidate.is_file():return candidate,'explicit_native_sidecar'
    if asset.suffix.lower() in {'.osg','.osgb','.osgt','.ive'}:
        intermediate=asset.with_suffix('.vsgb')
        for suffix in ('.native.glb','.native.gltf','.native.obj'):
            candidate=Path(str(intermediate)+suffix)
            if intermediate.is_file() and candidate.is_file():return candidate,'via_vsg_sidecar'
    return None,None

def inventory(repo):
    assets=sorted(p for p in walk(repo/'models') if p.suffix.lower() in OLD)
    paths={str(p.resolve()):str(p.relative_to(repo)) for p in assets}
    references=defaultdict(list);unresolved=[];skipped=[];documents=0
    roots=('config','models','app','gui','src','include','lib','env_modules','service','tests','tools')
    for folder in roots:
        for doc in walk(repo/folder):
            if doc.suffix.lower() not in {'.json','.json5','.yaml','.yml','.map','.xml','.cpp','.h','.hpp','.py','.sh','.cmake'}:continue
            if doc.stat().st_size>8*1024*1024:skipped.append(str(doc.relative_to(repo)));continue
            text=doc.read_text(errors='replace');documents+=1
            for m in TOKEN.finditer(text):
                value=m.group();matches,confidence=resolve_reference(value,doc,repo,paths)
                record={'document':str(doc.relative_to(repo)),'line':text.count('\n',0,m.start())+1,
                        'value':value,'resolution':confidence,'matches':matches,
                        'scope':'configuration' if folder in ('config','models') else ('test_or_tool' if folder in ('tests','tools') else 'code_literal')}
                rel_doc=str(doc.relative_to(repo))
                record['configuration_role']=('model_or_deployment_catalogue' if rel_doc in ('models/library.json','config/deployment/catalog.json')
                    else 'current_kaikoura_sample' if 'kaikoura' in rel_doc.lower()
                    else 'historical_taipei_configuration' if rel_doc.startswith('config/earth/taipei')
                    else 'other_configuration_or_code_not_proven_active')
                if not matches:unresolved.append(record)
                for rel in matches:references[rel].append(record)
    entries=[]
    for asset in assets:
        rel=str(asset.relative_to(repo));replacement,route=sidecar(asset)
        mesh_original=Path(str(asset)[:-len(asset.suffix)]) if asset.suffix.lower() in ('.vsgb','.vsgt','.vsg') else None
        siblings=sorted(str(p.relative_to(repo)) for p in asset.parent.iterdir() if p.is_file() and p.suffix.lower() in NEW)
        exact=[r for r in references[rel] if r['resolution']=='exact_path' and r['scope'] in ('configuration','code_literal')]
        risk='explicit_replacement_unvalidated' if replacement else ('referenced_without_explicit_replacement' if exact else 'usage_or_conversion_unresolved')
        if not replacement and mesh_original and mesh_original.is_file() and mesh_original.suffix.lower() in NEW:
            risk='derived_cache_with_source_candidate'
        entries.append({'path':rel,'format':asset.suffix.lower(),'bytes':asset.stat().st_size,'sha256':digest(asset),
                        'risk':risk,'references':references[rel],
                        'native_replacement':str(replacement.relative_to(repo)) if replacement else None,
                        'replacement_route':route,'original_mesh_candidate':str(mesh_original.relative_to(repo)) if mesh_original and mesh_original.is_file() else None,
                        'sibling_candidates':siblings,
                        'acceptance_required':['units_axis_bounds','component_hierarchy_animation_mounts','textures_uv_normals_alpha',
                                               'voxel_material_optical_thermal_radar','collision_and_sensor_correspondence'],
                        'equivalence_verified':False})
    return {'schema':'vsgraysim.legacy_asset_inventory','version':1,'assets':entries,
            'counts':dict(Counter(a['format'] for a in entries)),'risk_counts':dict(Counter(a['risk'] for a in entries)),
            'documents_scanned':documents,'skipped_large_documents':skipped,'unresolved_reference_literals':unresolved,
            'limitations':['Text references in code are candidates, not proof that the branch executes.',
                          'Historical Taipei configurations are compatibility inputs, not the current Kaikoura acceptance scene.',
                          'References assembled dynamically or stored externally are not exhaustively resolved.',
                          'A native sidecar exists does not establish equivalent geometry, materials, animation or sensor properties.',
                          'No model was deleted, converted or automatically redirected.']}

def markdown(report):
    lines=['# 旧格式模型与迁移风险', '', f"实体文件 {len(report['assets'])} 个；格式统计 `{report['counts']}`。", '',
           '只确认文件、显式替代路径和引用证据，不把同名 OBJ/GLB 当作等价模型。所有资产仍需外观、部件、物理与传感器验收。', '',
           '| 资产 | MiB | 风险 | 显式替代 | 引用位置 |', '|---|---:|---|---|---|']
    for a in report['assets']:
        refs=sorted({f"{r['document']}:{r['line']} ({r['resolution']})" for r in a['references']})
        lines.append(f"| `{a['path']}` | {a['bytes']/1048576:.2f} | {a['risk']} | {a['native_replacement'] or '未找到'} | {'<br>'.join(refs[:8])}{'（完整列表见 JSON）' if len(refs)>8 else ''} |")
    lines+=['','## 迁移顺序','',
            '当前唯一默认验收地区是凯库拉；台北配置仅作为历史兼容引用保留在清单中，不代表当前样板加载了这些目标。模型/部署目录引用应优先于纯历史场景引用处理。', '',
            '1. 正式配置明确引用但没有显式原生替代的资产：先确定源模型与分部件/材质映射。',
            '2. 已有显式替代的资产：同机位检查尺寸、轴向、材质、动画和传感器结果后再切换。',
            '3. `*.obj.vsgb` 等派生缓存：核对对应原模与生成规则，不能仅凭后缀批量删除。',
            '4. 无明确引用的资产：补查动态路径、用户场景和旧发布包，暂不认定为可删除。','']
    return '\n'.join(lines)

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--repo',type=Path,default=Path(__file__).resolve().parents[2]);p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();report=inventory(a.repo.resolve());a.output.parent.mkdir(parents=True,exist_ok=True)
    a.output.write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n');a.output.with_suffix('.md').write_text(markdown(report))
    print(json.dumps({'assets':len(report['assets']),'risks':report['risk_counts'],'unresolved_literals':len(report['unresolved_reference_literals'])},ensure_ascii=False))
    return 0

if __name__=='__main__':sys.exit(main())
