#!/usr/bin/env python3
"""Regression tests for false-clean outcomes in the independent migration tools."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'tools/migration'))
import legacy_dependencies as dep
import legacy_archive as arc
import legacy_assets as asset

class AuditTests(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory();self.addCleanup(self.tmp.cleanup)
        self.root=Path(self.tmp.name)

    def test_comments_strings_and_owned_environment_are_not_dependencies(self):
        text='// vsg::Viewer\n/* #include <rocky/Foo.h> */\nconst char* s="vsg::Foo";\nrockyenv::Cloud cloud;\n'
        self.assertEqual(dep.references(text),[])

    def test_include_forward_declaration_and_bullet_bridge_are_detected(self):
        findings=dep.references('#include <vsg/core/Object.h>\nnamespace vsg { class Node; }\nvsgbDynamics::World* p;\n')
        self.assertEqual({x['kind'] for x in findings},{'include','namespace_declaration','type_or_call'})
        self.assertEqual(findings[-1]['line'],3)

    def test_make_artifacts_are_relative_to_target_subdirectory(self):
        d=self.root/'app/CMakeFiles/product.dir';d.mkdir(parents=True)
        (self.root/'CMakeFiles').mkdir()
        (self.root/'CMakeFiles/TargetDirectories.txt').write_text(str(d)+'\n')
        (d/'DependInfo.cmake').write_text('set(CMAKE_TARGET_LINKED_INFO_FILES "'+str(self.root/'lib/CMakeFiles/engine.dir/DependInfo.cmake')+'")')
        (d/'link.txt').write_text('/usr/bin/c++ main.o -o product ../libengine.a\n')
        graph,artifacts,errors,_=dep.read_graph(self.root)
        self.assertEqual(artifacts['product'],self.root/'app/product')
        self.assertIn('engine',graph['product'])
        self.assertFalse(errors)

    def test_ninja_product_closure_reaches_static_legacy_library(self):
        (self.root/'CMakeFiles').mkdir()
        (self.root/'CMakeFiles/TargetDirectories.txt').write_text('\n'.join(str(self.root/f'CMakeFiles/{x}.dir') for x in ('product','engine','vsg')))
        (self.root/'build.ninja').write_text('build product: phony app/product\nbuild app/product: CXX_EXECUTABLE_LINKER__product CMakeFiles/product.dir/main.cpp.o | libengine.a\nbuild libengine.a: CXX_STATIC_LIBRARY_LINKER__engine CMakeFiles/engine.dir/x.cpp.o || libvsg.a\nbuild libvsg.a: CXX_STATIC_LIBRARY_LINKER__vsg CMakeFiles/vsg.dir/y.cpp.o\nbuild engine: phony libengine.a\nbuild vsg: phony libvsg.a\n')
        graph,artifacts,errors,_=dep.read_graph(self.root)
        self.assertIn('vsg',dep.closure(graph,'product'))
        self.assertEqual(artifacts['product'],self.root/'app/product')

    def test_missing_old_header_still_counts_as_dependency_evidence(self):
        build=self.root/'build';d=build/'CMakeFiles/product.dir';d.mkdir(parents=True)
        (build/'CMakeFiles/TargetDirectories.txt').write_text(str(d)+'\n')
        (d/'DependInfo.cmake').write_text('set(CMAKE_TARGET_LINKED_INFO_FILES)')
        (d/'link.txt').write_text('c++ a.o -o product\n');(build/'product').touch()
        source=self.root/'a.cpp';source.write_text('int main(){}')
        obj=d/'a.cpp.o';obj.touch()
        missing=self.root/'legacy_graphics/sources/vsg/include/vsg/Node.h'
        Path(str(obj)+'.d').write_text(f'{obj}: {source} {missing}\n')
        (build/'compile_commands.json').write_text(json.dumps([{'directory':str(build),'file':str(source),'arguments':['c++','-o',str(obj),'-c',str(source)]}]))
        result=dep.build_evidence(build,self.root,('product',),False)
        self.assertEqual(len(result['legacy_header_hits']),1)
        self.assertTrue(any(s['reason']=='header_dependency_missing' for s in result['stale_or_missing_objects']))

    def test_missing_products_cannot_pass_gate(self):
        report={'required_products':list(dep.PRODUCTS),'sources':[],'builds':[{'errors':[], 'flags':{'VSGRAYSIM_ENABLE_VSG':'OFF'},'legacy_targets':[], 'compile_path_hits':[], 'stale_or_missing_objects':[], 'binary_inspection_requested':True,'binaries':{}}]}
        self.assertTrue(any('required_product_not_inspected' in x for x in dep.gate(report)))

    def test_stripped_binary_is_incomplete_not_clean(self):
        binary=self.root/'product';binary.write_bytes(b'fixture')
        with patch.object(dep,'run',return_value=(0,'','no symbols')):
            result=dep.binary_check(binary)
        self.assertTrue(result['errors'])

    def test_static_library_vsg_symbol_is_detected_without_dynamic_needed(self):
        source=self.root/'x.cpp';source.write_text('namespace vsg { void legacyMarker() {} }')
        obj=self.root/'x.o';archive=self.root/'libfixture.a'
        subprocess.run(['c++','-c',str(source),'-o',str(obj)],check=True)
        subprocess.run(['ar','rcs',str(archive),str(obj)],check=True)
        result=dep.binary_check(archive)
        self.assertGreater(result['symbol_count'],0)
        self.assertFalse(result['errors'])

    def test_runtime_dependency_chain_finds_indirect_vsg(self):
        product=self.root/'product';wrapper=self.root/'libwrapper.so';vsg=self.root/'libvsg.so.1'
        for f in (product,wrapper,vsg):f.touch()
        def fake(args,timeout=90):
            if args[0]=='ldconfig':
                return 0,f' libwrapper.so (libc6,x86-64) => {wrapper}\n libvsg.so.1 (libc6,x86-64) => {vsg}\n',''
            if args[-1]==str(product):return 0,'(NEEDED) Shared library: [libwrapper.so]',''
            if args[-1]==str(wrapper):return 0,'(NEEDED) Shared library: [libvsg.so.1]',''
            return 0,'',''
        with patch.object(dep,'run',side_effect=fake):result=dep.runtime_chain([product])
        self.assertEqual(result['legacy_edges'][0]['needed'],['libvsg.so.1'])
        self.assertFalse(result['errors'])

    def test_inactive_production_code_is_not_hidden_by_build_exclusion(self):
        report={'required_products':[],'builds':[],'sources':[{'file':'gui/old.cpp','status':'no_build_evidence_not_proven_unused','public_header':False}]}
        self.assertIn('legacy_production_source_outside_archive_including_inactive_code',dep.gate(report))

    def test_archive_delta_detects_removed_added_and_modified_files(self):
        d=arc.changes({'a':'1','b':'2'},{'b':'3','c':'4'})
        self.assertEqual(d,{'missing':['a'],'added':['c'],'modified':['b']})

    def test_archive_reimport_never_overwrites(self):
        prefix=self.root/'prefix';(prefix/'lib').mkdir(parents=True)
        archive=self.root/'archive';(archive/'metadata').mkdir(parents=True)
        (prefix/'lib/librocky.so').write_bytes(b'fixture')
        arc.import_prefix(archive,'rocky',prefix)
        with self.assertRaises(ValueError):arc.import_prefix(archive,'rocky',prefix)
        self.assertEqual((prefix/'lib/librocky.so').read_bytes(),b'fixture')

    def test_sibling_obj_does_not_imply_a_native_replacement(self):
        model=self.root/'ship.vsgb';model.touch();model.with_suffix('.obj').touch()
        self.assertEqual(asset.sidecar(model),(None,None))
        explicit=Path(str(model)+'.native.glb');explicit.touch()
        self.assertEqual(asset.sidecar(model),(explicit,'explicit_native_sidecar'))

    def test_osg_fallback_requires_intermediate_and_explicit_sidecar(self):
        model=self.root/'ship.osgb';model.touch()
        side=self.root/'ship.vsgb.native.glb';side.touch()
        self.assertEqual(asset.sidecar(model),(None,None))
        (self.root/'ship.vsgb').touch()
        self.assertEqual(asset.sidecar(model),(side,'via_vsg_sidecar'))

    def test_ambiguous_basename_is_not_exact_reference(self):
        paths={str(self.root/'models/a/ship.vsgb'):'models/a/ship.vsgb',str(self.root/'models/b/ship.vsgb'):'models/b/ship.vsgb'}
        matches,status=asset.resolve_reference('ship.vsgb',self.root/'config/scene.json',self.root,paths)
        self.assertEqual(status,'basename_candidate');self.assertEqual(len(matches),2)

if __name__=='__main__':unittest.main()
