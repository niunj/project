"""Exercise offline survey classification without downloading any GIS fixtures."""
from pathlib import Path
import tempfile
import unittest

import numpy as np
from PIL import Image
import rasterio
from rasterio.enums import ColorInterp

from bake_gis_biomes import bake, canopy, classify, dump, read
from survey_hangars import hangars
from survey_contacts import imprint, roof_distance, settle_plants
from survey_context import side_grid


class SurveyTests(unittest.TestCase):
    def test_ring_correspondence(self):
        r = np.array([12., 13., 20., 45.])
        for i in range(2):
            for j in range(2):
                a = side_grid(i, r, 25)
                b = side_grid(2+j, r, 25)
                for x, y in zip(a, b):
                    np.testing.assert_array_equal(x[:, -j], y[:, -i])

    def test_procedural_contacts_tile_independence(self):
        roof = dict(center_xz_m=[.25, 2.], length_width_m=[7., 2.], axis_deg=90.)
        self.assertAlmostEqual(roof_distance(.25, 5.5, roof), 0.)
        self.assertTrue(roof_distance(.25, 2., roof) < 0.)
        plants = [dict(position_m=[0., 0., -5.], crown_width_m=[5., 3.]),
                  dict(position_m=[1., 0., -4.], crown_width_m=[3., 3.])]
        def tile(x, n, crowns):
            rgb = np.full((160, n, 3), 190, np.uint8)
            imprint(rgb, dict(min_x=x, max_x=x+.1*n, min_z=-8., max_z=8.), [roof], crowns)
            return rgb
        result = tile(-8., 160, plants)
        np.testing.assert_array_equal(result, np.concatenate(
            (tile(-8., 80, plants[::-1]),tile(0., 80, plants)), axis=1))
        self.assertLess(int(result[30,80,1]), 190)
        self.assertLess(int(result[100,90,0]), 190)
        self.assertTrue(np.all(result[:,:30]==190))

    def test_tree_support_and_shore_rejection(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder=Path(tmp)/'scene'/'terrain'
            folder.mkdir(parents=True)
            dem=np.full((32,32), 30., np.float32)
            land=np.ones_like(dem, dtype=np.uint8)
            land[:,:6]=0
            dem[:,20:]=52.
            for name,values in [('land-mask',land), ('terrain-ellipsoid',dem)]:
                with rasterio.open(folder/(name+'.tif'), 'w', driver='GTiff', width=32,
                                   height=32, count=1, dtype=values.dtype, crs='EPSG:32610',
                                   transform=rasterio.transform.from_origin(-16,16,1,1)) as dst:
                    dst.write(values,1)
            trees=[dict(id=str(i), position_m=[x, 123., 0.], species='scrub', crown_width_m=[6.,6.])
                   for i,x in enumerate([-10., 0., 4.])]
            kept,added=settle_plants(Path(tmp),folder,dict(anchor=[0,0,20.,0],assets=[]),{},trees)
            self.assertEqual((len(kept),added),(1,0))
            self.assertEqual(kept[0]['id'],'1')
            self.assertAlmostEqual(kept[0]['position_m'][1],9.86,places=5)

    def test_material_evidence_and_land_gate(self):
        land = np.ones((8, 8), bool)
        land[0] = False
        h = np.zeros(land.shape)
        for kind, color, channel in [
                ('dunes', (.83, .76, .55, .7), 0),
                ('alpine', (.95, .97, .98, .80), 1),
                ('island', (.10, .26, .15, .65), 3)]:
            pixels = np.broadcast_to(np.asarray(color)[:, None, None], (4, 8, 8))
            w = classify(pixels, h, land, kind, 1.)
            self.assertTrue(np.all(w[1:, :, channel] > .95))
            self.assertFalse(w[0].any())
            steep = classify(pixels, np.indices(h.shape)[0]*3., land, kind, 1.)
            self.assertFalse(steep[..., 3].any())

    def test_canopy_anchor_and_exclusion(self):
        mask = np.zeros((64,64,4))
        mask[:,:32,3] = 1.
        args = mask, [-32,-32,32,32], 1., np.full((64,64), 95.), [0,0,80,0], 'island'
        plants = canopy(*args)
        self.assertGreater(len(plants), 5)
        self.assertEqual(plants, canopy(*args))
        for plant in plants:
            x, y, z = plant['position_m']
            self.assertTrue(-32 < x < 0 and -32 < z < 32)
            self.assertAlmostEqual(y, 14.86)
        self.assertEqual(canopy(*args[:-1], 'alpine'), [])

    def test_coastal_relocation(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src = root/'scene'
            t = src/'terrain'
            t.mkdir(parents=True)
            out = root/'published'
            def raster(name, data):
                with rasterio.open(name,'w',driver='GTiff',width=8,height=8,count=len(data),
                                   dtype='uint8',crs='EPSG:32610',
                                   transform=rasterio.transform.from_origin(-4,4,1,1)) as ds:
                    ds.write(np.broadcast_to(np.array(data,dtype='uint8')[:,None,None],(len(data),8,8)))
            raster(t/'terrain-ellipsoid.tif',[10])
            raster(t/'land-mask.tif',[1])
            photo = root/'image.tif'
            raster(photo,[200,162,100,160])
            obj = dict(id='tile',source=dict(map='terrain.json',sea_surface_mask=dict(map='cut.json'),
                       earth=dict(coverage=dict(min_x=-4,max_x=4,min_z=-4,max_z=4))))
            dump(t/'coast.vscene.json',dict(objects=[obj],ocean=dict(reference_surface=dict(map='sea.json'))))
            dump(src/'roam.json',dict(voxel='raw.vxdraw',bounds_xz_m=[-4,-4,4,4],terrain_imagery_tiers='pages.json'))
            dump(src/'pages.json',dict(anchor=[0,0,10,0],assets=[dict(id='tile',path='surface.png')]))
            def publish():
                bake(src,photo,'dunes',out,None,None,None)
            with rasterio.open(photo,'r+') as image:
                image.colorinterp = (ColorInterp.red,ColorInterp.green,ColorInterp.blue,ColorInterp.alpha)
            with self.assertRaises(ValueError):
                publish()
            self.assertFalse(out.exists())
            with rasterio.open(photo,'r+') as image:
                image.colorinterp = (ColorInterp.red,ColorInterp.green,ColorInterp.blue,ColorInterp.undefined)
                image.set_band_description(4,'NIR')
            publish()
            scene = read(out/'detail.vscene.json')
            mask = scene['objects'][0]['source']['sea_surface_mask']
            self.assertEqual((out/mask['map']).resolve(), t/'cut.json')
            self.assertEqual((out/scene['ocean']['reference_surface']['map']).resolve(), t/'sea.json')
            with Image.open(out/'tile-weights.png') as page:
                self.assertEqual(page.mode,'RGBA')
                self.assertEqual(page.getpixel((0,0)), (255,0,0,0))
            with self.assertRaises(FileExistsError):
                publish()

    def test_roof_chart_and_bounds(self):
        with tempfile.TemporaryDirectory() as tmp:
            anchor = [40, -120, 100, 0]
            roof = dict(id='reviewed', center_xz_m=[0,0], length_width_m=[20,9],
                        estimated_eaves_m=4., axis_deg=45, estimated_roof_rgb=[.7,.7,.7])
            args = (np.full((48,48),110.), anchor, [-24,-24,24,24], 1., Path(tmp))
            with self.assertRaises(ValueError):
                hangars(dict(anchor=[0,0,0,0], roofs=[roof]), *args)
            spec = dict(anchor=anchor, roofs=[roof])
            self.assertEqual(hangars(spec,*args)[0]['position_m'], [0,10.,0])
            with self.assertRaisesRegex(ValueError,'overlapping survey roofs'):
                hangars(dict(anchor=anchor, roofs=[roof,dict(roof,id='crossed',axis_deg=135)]),*args)
            roof['center_xz_m'] = [20,20]
            with self.assertRaises(ValueError):
                hangars(spec,*args)


if __name__ == '__main__':
    unittest.main()
