"""Regression coverage for evidence gates in automatic terrain authoring."""

import tempfile
import unittest
import json
from pathlib import Path
from types import SimpleNamespace

import numpy as np
import rasterio
from affine import Affine
from PIL import Image
from scipy.ndimage import map_coordinates
from shapely.geometry import LineString, box

from terrain_detail_hydro import bridge_bank_join, bridge_deck_photo, bridge_models, register_deck_edges, surveyed_approach, water_surface
from terrain_detail_surface import remove_flat_vehicles
from terrain_bridge_imagery import apply_bridge_bank_textures, bridge_bank_textures
from terrain_region_detail import classify_concrete
from terrain_ground_albedo import restore_albedo, shade_gain
from terrain_shrub_cover import shrub_sites
from terrain_ground_boundary import MAX_CLEARANCE_M, clearance_fields, pack_clearance, trim_vegetation
from terrain_natural_ground import natural_ground, pack_natural_ground
from terrain_vegetation_cover import VegetationCover, recognize_vegetation
from terrain_curbs import curb_edges
from terrain_detail_vehicles import Car, box_dimensions, register_car
from terrain_photo_registration import register_roof
from terrain_feature_recognition import Inventory, TerrainEvidence, infer_roofs, unmapped_crossings, vegetation_zones
from kaikoura_pilot_roads import scene_rgb
from terrain_water_appearance import sample_water_appearance


class Chart:
    def __init__(self):
        self.transform = Affine(1,0,0,0,-1,48)
        self.ground = np.zeros((48,48),dtype=np.float32)
        self.outline_coordinates = SimpleNamespace(target_crs='EPSG:3857')
        self.mean_sea = None

    def sample(self, field, x, north):
        c,r=(~self.transform)*(x,north)
        return map_coordinates(field,[r-.5,c-.5],order=1,mode='constant',cval=np.nan)

    def ground_at(self, x, north):
        return self.sample(self.ground,x,north)


class TerrainRecognition(unittest.TestCase):
    def setUp(self):
        self.chart=Chart()
        rgb=np.full((48,48,3),.3,dtype=np.float32)
        field=np.zeros((48,48),dtype=np.float32)
        self.evidence=TerrainEvidence(rgb,field.copy(),field.copy(),np.ones_like(field,dtype=bool),field)
        self.plot=box(0,0,48,48)
        self.inventory=Inventory(self.chart)

    def test_grass_retreats_from_walls_and_pavement(self):
        shape = (12, 24)
        walls = np.zeros(shape, dtype=bool)
        roads = walls.copy()
        walls[:, :4] = True
        roads[:, 17:] = True
        wall, road, modeled = clearance_fields(walls, roads, np.zeros_like(walls), .25)
        self.assertAlmostEqual(float(wall[0, 4]), .125)
        self.assertAlmostEqual(float(wall[0, 3]), -.125)
        self.assertTrue(np.allclose(modeled, MAX_CLEARANCE_M))
        self.assertTrue(np.all(pack_clearance(modeled) == 255))
        full = np.ones(shape, dtype=np.float32)
        height = np.full(shape, .14, dtype=np.float32)
        height[6:] = 1.2
        plants = VegetationCover(full.copy(), full.astype(np.uint8), height, full.copy())
        trim_vegetation(plants, wall, road)
        self.assertTrue(np.all(plants.coverage[walls | roads] == 0.))
        self.assertTrue(np.all(plants.kind[walls | roads] == 0))
        self.assertTrue(np.all(np.diff(plants.coverage[0, 3:8]) >= 0.))
        self.assertLess(plants.coverage[7, 5], plants.coverage[0, 5])
        self.assertLess(plants.coverage[0, 16], plants.coverage[0, 14])
        self.assertEqual(plants.coverage[0, 10], 1.)

    def test_natural_grass_transition_respects_installed_surfaces(self):
        shape = (16, 28)
        soil, rock, excluded = [np.zeros(shape, dtype=bool) for _ in range(3)]
        soil[:, :8] = True
        rock[:, 20:] = True
        excluded[:, 24:26] = True
        supplied = rock.copy()
        rgb = np.full((*shape, 3), (130, 107, 85), dtype=np.uint8)
        rgb[:6, :8] = (25, 24, 23)  # weakly lit pixels lack bare-soil evidence
        kind = np.zeros(shape, dtype=np.uint8)
        kind[:, 8:20] = 1
        coverage = kind.astype(np.float32)
        plants = VegetationCover(coverage.copy(), kind, .16 * coverage, coverage.copy())
        far = np.full(shape, MAX_CLEARANCE_M, dtype=np.float32)
        wall = far.copy()
        wall[7:10, 8:12] = .35
        material, report = natural_ground(rgb, soil, rock, supplied, excluded,
                                           np.zeros(shape), .25, plants, (wall, far, far))
        self.assertGreater(report['grass_transition_m2'], 0.)
        self.assertEqual(plants.coverage[8, 8], 1.)
        self.assertLess(plants.coverage[-1, 8], 1.)
        self.assertEqual(plants.coverage[-1, 13], 1.)
        self.assertTrue(np.all(plants.coverage[soil | rock] == 0.))
        self.assertTrue(np.all(pack_natural_ground(material)[excluded] == 128))
        self.assertEqual(pack_natural_ground(material)[1, 2], 128)
        self.assertLess(pack_natural_ground(material)[-2, 4], 96)
        self.assertGreater(pack_natural_ground(material)[-2, 22], 190)

    def test_ortho_shade_correction_keeps_paint_and_protected_surfaces(self):
        image = np.full((100, 100, 3), 139, dtype=np.uint8)
        labels = np.full(image.shape[:2], 4, dtype=np.uint8)
        grade = np.zeros_like(labels, dtype=np.float32)
        buildings = np.zeros_like(labels, dtype=bool)
        protected = np.zeros_like(buildings)
        buildings[18:40, 26:46] = True
        image[40:65, 20:50] = (57, 62, 70)
        image[52, 29:40] = (255, 216, 22)
        image[40:65, 55:60] = (58, 63, 72)
        protected[40:65, 55:60] = True
        labels[:, :12] = 255
        image[:, :12] = (32, 54, 75)
        image[45:59, 72] = 54
        gain = shade_gain(image, labels, buildings, grade, .25,
                          elevated=np.zeros_like(buildings), protected=protected)
        albedo = restore_albedo(image, gain)
        self.assertGreater(albedo[48, 37, 0], 97)
        uncertain = shade_gain(image, labels, buildings, grade, .25, protected=protected)
        self.assertLess(uncertain.max(), gain.max())
        for area in ((slice(None), slice(0, 12)), (slice(40, 65), slice(55, 60)),
                     (52, slice(29, 40)), (slice(45, 59), 72), (28, 32), (90, 68)):
            np.testing.assert_array_equal(albedo[area], image[area])

    def test_shrub_envelope_requires_elevated_green_cover_outside_road(self):
        labels = np.full((52, 52), 1, dtype=np.uint8)
        labels[:, :8] = 4
        heights = np.zeros((52, 52), dtype=np.float32)
        heights[21:28, 20:29] = 2.4
        heights[24, 24] = 2.7
        heights[10:16, 3:7] = 3.5
        heights[40, 44] = 2.5
        grid = Affine(.5, 0, 0, 0, -.5, 26)
        candidates = list(shrub_sites(labels, heights, grid))
        self.assertEqual(len(candidates), 1)
        x, y, width, height = candidates[0]
        self.assertAlmostEqual(x, 12.25)
        self.assertTrue(np.all(width > 0))
        self.assertGreater(height, 2.)

    def test_vegetation_cover_retains_a_continuous_lawn_and_protects_exclusions(self):
        rgb=np.full((96,112,3),(95,129,72),dtype=np.uint8)
        hard=np.zeros(rgb.shape[:2],dtype=bool)
        hard[:,53:59]=True
        land=np.ones_like(hard)
        land[:,101:]=False
        grade=np.zeros(hard.shape,dtype=np.float32)
        rgb[36:39,30:33]=(85,82,83)  # small gap in the lawn
        rgb[62:73,22:38]=(143,141,137)  # broad bare patch
        height=np.zeros(hard.shape,dtype=np.float32)
        height[10:30,12:35]=.7
        height[10:32,74:90]=2.3
        cover=recognize_vegetation(rgb,hard,land,grade,.25,height)
        self.assertGreater(float(cover.coverage[35:52,12:49].mean()),.86)
        self.assertEqual(float(cover.coverage[:,53:59].max()),0.)
        self.assertEqual(float(cover.coverage[:,101:].max()),0.)
        self.assertEqual(float(cover.coverage[66:70,26:34].max()),0.)
        self.assertEqual(cover.kind[20,23],2)
        self.assertEqual(cover.kind[22,82],3)
        image_only=recognize_vegetation(rgb,hard,land,grade,.25)
        self.assertEqual(image_only.kind.max(),1)

    def test_hillside_grass_needs_imagery_and_uses_the_correct_hemisphere(self):
        rgb=np.full((48,72,3),(123,133,102),dtype=np.uint8)
        rgb[:,55:]=(111,109,106)
        hard=np.zeros(rgb.shape[:2],dtype=bool)
        land=np.ones_like(hard)
        east=np.zeros(hard.shape,dtype=np.float32)
        south=np.full_like(east,.91)
        south[:,22:44]*=-1
        south[:,44:55]=0.
        grade=np.abs(south)
        survey=np.zeros_like(grade)
        north=recognize_vegetation(rgb,hard,land,grade,.25,survey,gradient=(east,south),latitude=36.)
        south_hemi=recognize_vegetation(rgb,hard,land,grade,.25,survey,gradient=(east,south),latitude=-36.)
        self.assertGreater(north.coverage[24,13],north.coverage[24,32])
        self.assertLess(south_hemi.coverage[24,13],south_hemi.coverage[24,32])
        self.assertAlmostEqual(north.coverage[24,49],south_hemi.coverage[24,49])
        self.assertEqual(float(north.coverage[:,60:].max()),0.)
        self.assertGreater(north.coverage[24,49],north.coverage[24,32])

    def test_roof_requires_elevation_and_excludes_tree_cover(self):
        self.evidence.height[10:19,11:25]=3.5
        self.evidence.height[26:35,25:39]=5.
        self.evidence.green[26:35,25:39]=.9
        models=infer_roofs(self.chart,self.evidence,self.plot,[],[],[],self.inventory,publish=True)
        self.assertEqual(len(models),1)
        self.assertEqual(self.inventory.counts(),{'building':{'reconstructed':1}})
        self.evidence.height=None
        self.assertEqual(infer_roofs(self.chart,self.evidence,self.plot,[],[],[],self.inventory,publish=True),[])

    def test_mapped_bridge_and_water_are_distinct_objects(self):
        stream=box(12,3,24,44)
        known=LineString([(4,20),(36,20)])
        self.evidence.height[24:32,3:37]=3.
        with tempfile.TemporaryDirectory() as run:
            output=Path(run)
            (output/'coast.vscene.json').write_text(json.dumps({'objects':[
                {'id':'photo','role':'terrain','source':{'earth':{'coverage':{
                    'min_x':0,'max_x':48,'min_z':-48,'max_z':0}}}}]}))
            photo=np.full((240,240,3),[48,66,74],dtype=np.uint8)
            Image.fromarray(photo).save(output/'photo.png')
            bridge=[(known,{'highway':'primary','width':8.})]
            provenance={'anchor':[0,0,0,0],'ortho_source_m':.2}
            _,unsupported,_=bridge_models(output/'unsupported',output,self.chart,self.evidence,self.plot,
                                            bridge,self.inventory,{},provenance)
            self.assertEqual(unsupported,0)
            photo[120:160,20:180]=[150,147,141]
            Image.fromarray(photo).save(output/'photo.png')
            water,assets=water_surface(output/'water',self.chart,self.evidence,self.plot,
                                       [(stream,{'level_local_m':.4})],self.inventory,{})
            self.assertEqual(len(assets),1)
            self.assertTrue((output/assets[0]['path']).is_file())
            _,bridges,_=bridge_models(output/'bridges',output,self.chart,self.evidence,self.plot,
                                      bridge,self.inventory,{},provenance)
            self.assertEqual(bridges,1)
            atlas=next((output/'bridges').glob('*-deck.png'))
            with Image.open(atlas) as paint:
                self.assertGreater(np.asarray(paint)[...,0].mean(),120)
            self.assertIn('\nvt ', next((output/'bridges').glob('*.obj')).read_text())
            unmapped_crossings([(LineString([(5,37),(34,37)]),{})],water,[known],self.inventory)
            self.assertEqual(self.inventory.counts()['bridge'],{'reconstructed':1,'review':1})
            self.chart.mean_sea=self.chart.ground
            self.evidence.land[:]=False
            _,duplicate=water_surface(output/'coast',self.chart,self.evidence,self.plot,[(stream,{})],self.inventory,{})
            self.assertEqual(duplicate,[])

    def test_vehicle_box_recovers_heading_and_length(self):
        from shapely.affinity import rotate
        center,axis,length,width=box_dimensions(rotate(box(-2,-1,2,1),32.))
        self.assertTrue(np.allclose(center,[0,0]))
        self.assertAlmostEqual(length,4.)
        self.assertAlmostEqual(width,2.)
        self.assertAlmostEqual(abs(axis[0]),np.cos(np.deg2rad(32.)))

    def test_cached_vehicle_window_has_the_same_photography(self):
        with tempfile.TemporaryDirectory() as run:
            directory=Path(run)
            image=Image.fromarray(np.arange(192,dtype=np.uint8).reshape(8,8,3))
            image.save(directory/'photo.png')
            document={'objects':[{'id':'photo','role':'terrain','source':{'earth':{'coverage':{
                'min_x':0,'max_x':8,'min_z':0,'max_z':8}}}},
                {'id':'subpixel','role':'terrain','source':{'earth':{'coverage':{
                'min_x':2,'max_x':2.1,'min_z':2,'max_z':6}}}}]}
            args=(directory,document,(2,2,6,6),1.)
            self.assertTrue(np.array_equal(scene_rgb(*args),scene_rgb(*args,crop_tile=lambda _,crop:crop(image))))

    def test_bridge_approach_requires_surveyed_grade_to_join_existing_road(self):
        road=LineString([(8,20),(40,20)])
        self.chart.ground[:,:20]=np.clip(4.-(20-(np.arange(20)+.5))*.19,1.,4.)
        self.chart.ground[:,20:]=4.
        above=4.-self.chart.ground
        result=surveyed_approach(self.chart,above,self.plot,np.array([8.,20.]),np.array([1.,0.]),4.,[road])
        self.assertIsNotNone(result)
        points,profile=result
        self.assertAlmostEqual(profile[-1],self.chart.ground_at(*points[-1:].T)[0])
        self.assertIsNone(surveyed_approach(self.chart,above,self.plot,np.array([8.,20.]),np.array([1.,0.]),4.,[]))

    def test_bridge_side_finish_requires_a_land_approach(self):
        xy=np.array([[12.,20.],[13.,20.],[14.,20.],[15.,20.]])
        side=np.tile([0.,1.],(4,1))
        with tempfile.TemporaryDirectory() as run:
            finish=Path(run)/'bank.obj'
            args=(finish,self.chart,self.evidence,xy,side,np.full(4,4.),np.full(4,1.),
                  np.array([False,False,True,True]))
            self.assertTrue(bridge_bank_join(*args))
            self.assertEqual(finish.read_text().count('\nf '),2)
            self.evidence.land[:]=False
            self.assertFalse(bridge_bank_join(*args))

    def test_water_appearance_keeps_separate_river_and_coast_colours(self):
        width=64
        with tempfile.TemporaryDirectory() as run:
            base=Path(run)
            mask=np.ones((width,width),dtype=np.uint8)
            mask[:,8:56]=0
            with rasterio.open(base/'land-mask.tif','w',driver='GTiff',height=width,width=width,
                               count=1,dtype=mask.dtype,crs='EPSG:3857',
                               transform=Affine(1,0,0,0,-1,width)) as dataset:
                dataset.write(mask,1)
            provenance={'anchor':[0,0,0,0],'bounds_xz_m':[0,-width,width,0]}
            coverage=dict(min_x=0,min_z=-width,max_x=width,max_z=0)
            (base/'coast.vscene.json').write_text(json.dumps({'objects':[
                {'role':'terrain','id':'photo','source':{'earth':{'coverage':coverage}}}]}))
            rgb=np.empty((width,width,3),dtype=np.uint8)
            rgb[:,:32]=[90,125,85]
            rgb[:,32:]=[45,84,132]
            Image.fromarray(rgb).save(base/'photo.png')
            output=base/'water.json'
            samples=sample_water_appearance(base,provenance,[(box(0,0,32,64),{'water':'river'})],output)
            self.assertGreater(samples['river_estuary']['orthophoto_srgb8'][1],
                               samples['river_estuary']['orthophoto_srgb8'][2])
            self.assertLess(samples['nearshore']['orthophoto_srgb8'][1],
                            samples['nearshore']['orthophoto_srgb8'][2])
            field=np.array(json.loads(output.read_text())['rgba8'],dtype=np.uint32).reshape(64,64)
            self.assertEqual(field[32,0],0)
            self.assertGreater((field[32,20]>>24)&255,200)
            corrected=sample_water_appearance(base,provenance,[(box(0,0,32,64),{'water':'river'})],
                                              output,[.69,.65,.94])
            self.assertGreater(corrected['river_estuary']['estimated_reflectance_rgb'][1],
                               samples['river_estuary']['estimated_reflectance_rgb'][1])
            self.assertEqual(corrected['nearshore'],samples['nearshore'])
            self.assertEqual(json.loads(output.read_text())['reflectance_range'],.24)

    def test_bridge_texture_changes_only_supported_land_below_the_deck(self):
        self.chart.ground[:,24:]=3.
        self.evidence.slope[:]=.3
        self.evidence.land[22:25]=False  # water along the projected deck
        with tempfile.TemporaryDirectory() as run:
            base=Path(run)
            rgb=np.full((480,480,3),[94,110,76],dtype=np.uint8)
            rgb[200:280,100:380]=[164,161,156]
            Image.fromarray(rgb).save(base/'photo.png')
            coverage=dict(min_x=0,min_z=-48,max_x=48,max_z=0)
            document={'objects':[{'role':'terrain','id':'photo','source':{'earth':{'coverage':coverage}}}]}
            xy=np.array([[10.,24.],[38.,24.]])
            side=np.array([[0.,1.],[0.,1.]])
            profiles=[(xy,side,np.array([8.,8.]),np.array([3.,3.]))]
            patch=bridge_bank_textures(base,document,self.chart,self.evidence,self.plot,profiles,[],.1)
            fixed=rgb.copy()
            apply_bridge_bank_textures(fixed,Affine(.1,0,0,0,-.1,48),self.plot,patch)
            self.assertFalse(np.array_equal(fixed[260,180],rgb[260,180]))
            self.assertTrue(np.array_equal(fixed[235,180],rgb[235,180]))
            self.assertTrue(np.array_equal(fixed[260,330],rgb[260,330]))
            self.assertTrue(np.array_equal(fixed[290],rgb[290]))
            # A measured raised deck can also obscure the flat toe of a bank.
            self.evidence.slope[:]=0.
            self.evidence.height[20:28,10:24]=3.
            patch=bridge_bank_textures(base,document,self.chart,self.evidence,self.plot,profiles,[],.1)
            fixed=rgb.copy()
            apply_bridge_bank_textures(fixed,Affine(.1,0,0,0,-.1,48),self.plot,patch)
            self.assertFalse(np.array_equal(fixed[260,180],rgb[260,180]))
            self.assertTrue(np.array_equal(fixed[260,330],rgb[260,330]))

    def test_concrete_mask_preserves_road_interiors_and_vegetation(self):
        land=np.ones((48,48),dtype=bool)
        built=np.zeros_like(land)
        built[8:38,2:9]=True
        lanes=np.zeros_like(land)
        lanes[:,18:29]=True
        vegetation=np.zeros_like(land)
        vegetation[28:38,10:18]=True
        grade=np.zeros(land.shape,dtype=np.float32)
        grade[8:19,10:18]=.4
        rgb=np.full((*land.shape,3),170,dtype=np.uint8)
        concrete,distance=classify_concrete(rgb,land,lanes,built,vegetation,grade,.35)
        self.assertTrue(concrete[22,13])
        self.assertFalse(concrete[22,22])
        self.assertFalse(concrete[33,13])
        self.assertFalse(concrete[12,13])
        self.assertEqual(distance[22,6],0.)

    def test_display_curbs_require_continuous_photo_evidence(self):
        labels=np.full((48,48),1,dtype=np.uint8)
        labels[:,:20]=4
        def photo(points):
            edge=np.abs(points[...,0]-20.)<.11
            return np.repeat(np.where(edge,.68,.33)[...,None],3,axis=-1)
        curves=list(curb_edges(labels,self.chart.transform,self.chart,photo))
        self.assertTrue(curves)
        for points,_,heights in curves:
            self.assertLess(np.max(np.abs(points[:,0]-20.)),.2)
            self.assertTrue(np.allclose(heights,0.))
        uniform=lambda points:np.full((*points.shape[:-1],3),.40)
        self.assertEqual(list(curb_edges(labels,self.chart.transform,self.chart,uniform)),[])

    def test_vehicle_cleanup_changes_only_the_observed_footprint(self):
        photo=np.full((100,100,3),100,dtype=np.uint8)
        photo[40:60,30:70]=210
        photo[:,80:82]=248
        base=photo.copy()
        remove_flat_vehicles(photo,[box(3,4,7,6)],Affine(.1,0,0,0,-.1,10))
        self.assertLess(float(photo[46:54,40:60].mean()),135)
        self.assertTrue(np.array_equal(photo[:,75:],base[:,75:]))

    def test_grass_classification_runs_with_tree_generation_paused(self):
        self.evidence.green[8:36,8:36]=.85
        self.evidence.height[22:36,8:36]=7.
        with tempfile.TemporaryDirectory() as run:
            raster=Path(run)/'cover.tif'
            grass=vegetation_zones(self.chart,self.evidence,self.plot,[],self.inventory,raster)
            with rasterio.open(raster) as classes:
                self.assertTrue(grass[12,12])
                self.assertFalse(grass[27,12])
                self.assertFalse(np.any(classes.read(1)==2))
            self.assertNotIn('tree-cover',self.inventory.counts())

    def test_building_registration_requires_dsm_and_perpendicular_roof_edges(self):
        class Photo:
            def sample(self, points):
                x,y=points[...,0],points[...,1]
                roof=(x>8.8)&(x<17.8)&(y>9.4)&(y<16.4)
                return np.repeat(np.where(roof,.65,.22)[...,None],3,axis=-1)
        footprint=box(8,9,17,16)
        height=lambda xy:np.full(len(xy),4.)
        fitted,registration=register_roof(footprint,Photo(),height,[])
        self.assertIsNotNone(registration)
        self.assertGreater(fitted.centroid.x,footprint.centroid.x)
        self.assertGreater(fitted.centroid.y,footprint.centroid.y)
        self.assertIsNone(register_roof(footprint,Photo(),lambda xy:np.zeros(len(xy)),[])[1])

    def test_bridge_and_car_follow_their_photo_and_ground_coordinates(self):
        class Photo:
            def sample(self,points):
                values=np.where(np.abs(points[...,1]-20.4)<3.4,.60,.22)
                return np.repeat(values[...,None],3,axis=-1)
        xy=np.column_stack((np.arange(6.,42.),np.full(36,20.)))
        side=np.tile([0.,1.],(len(xy),1))
        edges=register_deck_edges(Photo(),xy,side,6.)
        self.assertGreater(edges[1],.45)
        self.chart.ground[:]=np.arange(48)*.1
        car=Car(.8,np.array([24.,20.]),np.array([1.,0.]),5.,2.,1.5,0.,np.ones(3),box(21.5,19.,26.5,21.))
        register_car(car,self.chart,Photo())
        self.assertAlmostEqual(car.slope[0],.10,places=5)
        self.assertEqual(car.photo.shape,(96,48,3))

    def test_bridge_uv_uses_world_pixels_at_the_approaches(self):
        with tempfile.TemporaryDirectory() as run:
            folder=Path(run)
            east,north=np.meshgrid(np.arange(160),np.arange(160)[::-1])
            pixels=np.stack((east,north,np.full_like(east,90)),axis=-1).astype('uint8')
            Image.fromarray(pixels).save(folder/'source.png')
            document={'objects':[{'id':'source','role':'terrain','source':{'earth':{'coverage':{
                'min_x':0,'max_x':40,'min_z':-40,'max_z':0}}}}]}
            xy=np.array([[6.,15.],[13.,16.],[20.,20.],[29.,20.]])
            side=np.tile([0.,1.],(len(xy),1))
            output=folder/'deck.png'
            project=bridge_deck_photo(folder,document,xy,side,np.array([3.,5.,5.,3.]),.25,output)
            with Image.open(output) as image:
                for point,uv in zip(xy,project(xy)):
                    actual=image.getpixel((int(uv[0]*image.width),int((1.-uv[1])*image.height)))
                    self.assertLessEqual(abs(actual[0]-point[0]*4),2)
                    self.assertLessEqual(abs(actual[1]-point[1]*4),2)


if __name__=='__main__':
    unittest.main()
