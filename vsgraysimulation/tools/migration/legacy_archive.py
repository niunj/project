#!/usr/bin/env python3
"""Verify source archives and catalogue retained libraries without loading them.

--import-prefix NAME=PATH explicitly copies a local installation into the ignored
archive (include/lib/share only). It never changes SDKs or product build paths.
--record creates the initial artifact checksum baseline; normal runs verify it.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import sys
from datetime import datetime, timezone
from legacy_dependencies import run

LIBRARIES = {'vsg':'vsg', 'rocky':'rocky', 'vsgBullet':'vsgb',
             'vsgImGui':'vsgImGui', 'vsgXchange':'vsgXchange'}

def digest(path):
    h=hashlib.sha256()
    with path.open('rb') as f:
        for block in iter(lambda:f.read(1024*1024),b''):h.update(block)
    return h.hexdigest()

def files(root):
    result={}
    for base,dirs,names in os.walk(root,followlinks=False):
        for name in sorted(dirs+names):
            p=Path(base)/name;rel=str(p.relative_to(root))
            if p.is_symlink():result[rel]={'symlink':os.readlink(p)}
            elif p.is_file():result[rel]=digest(p)
    return result

def changes(expected, actual):
    return {'missing':sorted(expected.keys()-actual.keys()), 'added':sorted(actual.keys()-expected.keys()),
            'modified':sorted(k for k in expected.keys()&actual.keys() if expected[k]!=actual[k])}

def import_prefix(archive, name, prefix):
    if name not in LIBRARIES:raise ValueError('Unknown archive library: '+name)
    prefix=prefix.resolve(); destination=archive/'artifacts/external-install'/name
    if not prefix.is_dir():raise ValueError('Installation prefix is missing')
    if destination.exists():raise ValueError('Refusing to overwrite retained installation: '+str(destination))
    if not (prefix/'lib').is_dir():raise ValueError('Installation has no lib directory')
    before={part:files(prefix/part) for part in ('include','lib','share') if (prefix/part).is_dir()}
    destination.mkdir(parents=True)
    for part, expected in before.items():
        shutil.copytree(prefix/part,destination/part,symlinks=True)
        if files(destination/part)!=expected:raise ValueError('Source changed during copy: '+part)
    provenance={'library':name,'origin':str(prefix),'stored':str(destination.relative_to(archive)),
                'copied_at_utc':datetime.now(timezone.utc).isoformat(),
                'source_binary_correspondence':'unverified; matching version numbers do not establish matching source, patches or ABI',
                'manifest':before}
    (archive/'metadata'/('external-'+name+'.json')).write_text(json.dumps(provenance,indent=2)+'\n')

def catalogue(archive):
    inventory=json.loads((archive/'inventory.json').read_text());sources=[]; errors=[]
    for entry in inventory['sources']:
        source=archive/entry['source']
        expected=json.loads((archive/'metadata'/(entry['name']+'-files.json')).read_text())
        delta=changes(expected,files(source))
        if any(delta.values()):errors.append('source integrity: '+entry['name'])
        licenses=[str(p.relative_to(source)) for p in source.iterdir() if 'license' in p.name.lower() or p.name.lower()=='copying']
        if not licenses:errors.append('license missing: '+entry['name'])
        cmake=(source/'CMakeLists.txt').read_text(errors='replace')
        match=re.search(r'project\s*\(.*?\bVERSION\s+([0-9.]+)',cmake,re.S|re.I)
        sources.append({'name':entry['name'],'source':entry['source'],'version':match.group(1) if match else 'unknown',
                        'origin':entry,'files':len(expected),'licenses':licenses,'changes':delta})
    binaries=[]
    for base,dirs,names in os.walk(archive/'artifacts',followlinks=False):
        for name in names:
            p=Path(base)/name
            if p.is_symlink() or not re.fullmatch(r'lib(?:vsg|rocky|vsgImGui|vsgXchange|vsgb\w*)\.(?:a|so(?:\.[\d.]+)?)',name):continue
            rc,output,err=run(['readelf','-h',str(p)])
            _,dynamic,_=run(['readelf','-d',str(p)])
            _,version,_=run(['readelf','--version-info',str(p)])
            installed='external-install' in p.parts
            record={'path':str(p.relative_to(archive)),'sha256':digest(p),'bytes':p.stat().st_size,
                    'format':'static_archive' if p.suffix=='.a' else 'shared_library',
                    'machine':sorted(set(re.findall(r'Machine:\s*(.*)',output))),
                    'elf_class':sorted(set(re.findall(r'Class:\s*(.*)',output))),
                    'soname':re.findall(r'\(SONAME\).*?\[([^\]]+)\]',dynamic),
                    'needed':sorted(set(re.findall(r'\(NEEDED\).*?\[([^\]]+)\]',dynamic))),
                    'symbol_versions':sorted(set(re.findall(r'(?:GLIBCXX|CXXABI|GLIBC)_[0-9.]+',version))),
                    'source_binary_correspondence':'unverified_external_install' if installed else 'historical_build_not_rebuilt_by_this_audit',
                    'inspection_error':err[:300] if rc else None}
            binaries.append(record)
    links=[]
    for item in inventory['artifacts']:
        old=archive.parent/item['original'];new=archive/item['stored']
        ok=new.is_dir() and (not item.get('compatibility_symlink') or (old.is_symlink() and old.resolve()==new.resolve()))
        if not ok:errors.append('artifact mapping changed: '+item['original'])
        links.append({'original':item['original'],'stored':item['stored'],'mapping_valid':ok})
    availability={name:[b['path'] for b in binaries if Path(b['path']).name.startswith('lib'+prefix+'.') or
                       (name=='vsgBullet' and Path(b['path']).name.startswith('libvsgb'))]
                  for name,prefix in LIBRARIES.items()}
    configuration_evidence=[]
    for base,dirs,names in os.walk(archive/'artifacts',followlinks=False):
        for name in names:
            if name not in ('CMakeCache.txt','flags.make','link.txt') and not name.endswith('ConfigVersion.cmake'):continue
            p=Path(base)/name
            if p.is_symlink():continue
            text=p.read_text(errors='replace')
            relevant=[line for line in text.splitlines() if re.match(r'(CXX_(?:DEFINES|INCLUDES|FLAGS)\s*=|CMAKE_(?:CXX_COMPILER|BUILD_TYPE|SYSTEM|CXX_FLAGS)[^=]*=|set\(PACKAGE_VERSION ")',line)]
            configuration_evidence.append({'path':str(p.relative_to(archive)),'sha256':digest(p),'settings':relevant,
                'applicability':'historical evidence only; not proof this exact binary was built with these options'})
    warnings=[]
    for name,paths in availability.items():
        if not paths:warnings.append('no compiled library retained: '+name)
    for base,dirs,names in os.walk(archive/'artifacts',followlinks=False):
        for name in dirs+names:
            p=Path(base)/name
            if p.is_symlink() and (not p.exists() or not p.resolve().is_relative_to(archive.resolve())):
                warnings.append('external or broken archive symlink: '+str(p.relative_to(archive)))
    return {'schema':'vsgraysim.legacy_archive_catalogue','version':1,'sources':sources,'binaries':binaries,
            'availability':availability,'configuration_evidence':configuration_evidence,'artifact_mappings':links,'errors':errors,'warnings':warnings,
            'limitations':['Old CMake files contain absolute paths; these are historical packages, not a portable SDK.',
                          'Compiler build flags and exact source/binary correspondence are not inferred from version strings.',
                          'No archived library is executed or linked into the product by this tool.']}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--archive',type=Path,default=Path(__file__).resolve().parents[2]/'legacy_graphics')
    p.add_argument('--import-prefix',action='append',default=[])
    p.add_argument('--record',action='store_true',help='create immutable initial artifact baseline; refuses overwrite')
    p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();archive=a.archive.resolve()
    for spec in a.import_prefix:
        name,prefix=spec.split('=',1);import_prefix(archive,name,Path(prefix))
    baseline=archive/'metadata/artifact-files.json'
    actual=files(archive/'artifacts')
    if a.record:
        if baseline.exists():raise ValueError('Artifact baseline already exists; refusing silent refresh')
        baseline.write_text(json.dumps(actual,indent=2)+'\n')
    report=catalogue(archive)
    if baseline.exists():
        report['artifact_changes']=changes(json.loads(baseline.read_text()),actual)
        if any(report['artifact_changes'].values()):report['errors'].append('artifact checksum baseline differs')
    else:report['errors'].append('artifact checksum baseline missing; explicitly record after review')
    a.output.parent.mkdir(parents=True,exist_ok=True)
    a.output.write_text(json.dumps(report,indent=2,ensure_ascii=False)+'\n')
    print(json.dumps({'source_libraries':len(report['sources']),'binaries':len(report['binaries']),
                      'errors':report['errors'],'warnings':len(report['warnings'])},ensure_ascii=False))
    return 1 if report['errors'] else 0

if __name__=='__main__':sys.exit(main())
