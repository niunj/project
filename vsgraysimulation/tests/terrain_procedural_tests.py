"""Offline presentation cook checks. Run with PYTHONPATH=tools/earth."""
import tempfile
import unittest
from pathlib import Path

import numpy as np
from PIL import Image

from publish_procedural_world import compile_sites, fit_aprons, publish, publish_finishes


class PresentationCook(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.directory = Path(folder.name)
        self.objects = {'t': {'source': {'earth': {'coverage': dict(
            min_x=-25, max_x=25, min_z=-25, max_z=25)}}}}
        self.chart = dict(assets=[dict(id='t', path='photo.png', biome_weights_path='cover.png')])
        self.rules = dict(seed=81, max_sites=200, site_spacing_m=5)
        self.hall = dict(center=[0,0,0], yaw=0, length=24, width=12)

    @staticmethod
    def zero(x, z):
        return x*0.

    @staticmethod
    def dry(x, z):
        return np.ones_like(x,dtype=bool)

    def test_hardstand_evidence_and_height(self):
        image = np.full((200,200,3),160,dtype=np.uint8)
        image[:,:100] = (30,110,30)
        Image.fromarray(image).save(self.directory/'photo.png')
        def pads(height, land):
            fit_aprons(self.directory,self.chart,self.objects,[self.hall],height,land)
            return self.hall['aprons']
        left,right = pads(self.zero,self.dry)
        self.assertIsNone(left)
        self.assertEqual(len(right['heights']),(1+right['columns'])*(1+right['rows']))
        self.assertEqual(pads(lambda x,z:z*.12,self.dry),[None,None])
        self.assertEqual(pads(self.zero,lambda x,z:z<4),[None,None])
        self.assertEqual(pads(lambda x,z:np.full_like(x,np.nan),self.dry),[None,None])

    def test_sites_follow_cover_and_survive_retiling(self):
        Image.new('RGBA',(100,100),(0,0,240,0)).save(self.directory/'cover.png')
        def sites(land):
            return compile_sites(self.directory,self.chart,self.objects,self.rules,[],self.zero,land)
        initial = sites(self.dry)
        self.assertGreater(len(initial),50)
        self.assertEqual(sites(lambda x,z:x!=x),[])
        self.objects['t']['source']['earth']['coverage']['max_x'] = 1
        self.objects['b'] = {'source': {'earth': {'coverage': dict(
            min_x=1, max_x=25, min_z=-25, max_z=25)}}}
        self.chart['assets'].append(dict(id='b',biome_weights_path='cover.png'))
        self.assertEqual(sites(self.dry),initial)
        Image.new('RGBA',(100,100),(200,0,180,0)).save(self.directory/'cover.png')
        self.assertEqual(sites(self.dry),[])

    def test_dedup_and_corruption(self):
        rule = dict(seed=91, materials=dict(bark=[[101,92,50],.86,0]))
        a,b = (self.directory/r/'modeled' for r in ['a','b'])
        for directory in [a,b]:
            directory.mkdir(parents=True)
        def texture(d):
            return (d/publish_finishes(d,rule)['bark']['albedo']).resolve()
        tex = texture(a)
        rule['materials']['bark'][1] = .72
        self.assertEqual(texture(b),tex)
        tex.write_bytes(b'incomplete')
        with self.assertRaises(ValueError):
            texture(a)

    def test_preserve_previous_release(self):
        (self.directory/'horizon').mkdir()
        for name in ('horizon','../other'):
            with self.assertRaises(ValueError):
                publish(self.directory,name,{})


if __name__ == '__main__':
    unittest.main()
