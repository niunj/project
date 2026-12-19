#!/usr/bin/env python3
"""Add reusable F-16/AH-64 EOIR material charts to the existing Taipei/G63 topic."""
import argparse
import copy
import json
import shutil
from pathlib import Path
from prepare_ah64_voxel import read_mesh, split_mesh, write_obj, PIVOTS, MODEL

ROOT=Path(__file__).resolve().parents[1]

def load(path):return json.loads(Path(path).read_text())
def write(path,data):Path(path).write_text(json.dumps(data,indent=2,ensure_ascii=False)+'\n')
def absolute_sources(obj,base):
 for container in [obj.get('source',{}),obj.get('source',{}).get('display_glass_map',{})]:
  for key in ['path','map']:
   if key in container and not Path(container[key]).is_absolute():container[key]=str((base/container[key]).resolve())
def material(value):return {k:v for k,v in value.items() if k!='name'}
def chart(profile):return {k:profile[k] for k in ['palette','regions']}

def prepare(base_topic,output,background='land',with_ship=False):
 output.mkdir(parents=True,exist_ok=True)
 topic=load(base_topic); scene_file=(base_topic.parent/topic['scene']).resolve(); scene=load(scene_file)
 for obj in scene['objects']:
  absolute_sources(obj,scene_file.parent)
  if obj.get('source',{}).get('type')=='mesh':
   # The airborne view does not need eight atlas texels per 2.46 cm car cell.
   # Keep occupancy and clipped geometry; resample only this scene's display atlas.
   obj['source']['source_atlas_tile_texels']=6
 if background=='ocean':
  # A separate offshore topic: remove land fixtures instead of painting them blue.
  coast=load(ROOT/'config/earth/taipei-coast-ocean.vscene.json')
  scene['objects']=[]
  scene['geo_anchor']=dict(coast['geo_anchor'],lat=25.35,lon=121.85)
  scene['ocean']=copy.deepcopy(coast['ocean'])
  scene['ocean']['half_extent_m']=64000
  # The curved mean sea surface drops below the local tangent plane at range.
  # This is a computational water-volume limit, not a surveyed seabed.
  scene['ocean']['bottom_m']=-1000
  scene['ocean']['reference_surface']['map']=str(ROOT/'config/earth/taipei-sea-level.map.json')
  scene['ocean']['provenance']={
   'sea_level':'EGM2008 mean-sea reference; not measured tide or bathymetry',
   'bottom':'-1000 m local computational limit for the 64 km curved sea extent, not seabed geometry',
   'water_optics':'Existing ocean default coefficients and 291 K; uncalibrated local water properties',
   'scene':'Airborne model comparison offshore northeast of Taipei; no ground fixtures'}
 else:
  terrain=next(o for o in scene['objects'] if o.get('role')=='terrain')
  for name,x0,x1,z0,z1 in [('west',-2048,-128,-2048,2048),('east',128,2048,-2048,2048),
                         ('south',-128,128,-2048,-128),('north',-128,128,128,2048)]:
   ground=copy.deepcopy(terrain);ground['id']='context-'+name
   ground['source']['earth'].update(coverage=dict(min_x=x0,max_x=x1,min_z=z0,max_z=z1),grid_size=129,imagery_size=512)
   ground['source']['cell_size_m']=32;ground['source']['bottom_m']=-100
   scene['objects'].append(ground)
 for key in ['earth_map']:
  topic[key]=str((base_topic.parent/topic[key]).resolve())
 topic.pop('equipment',None)
 topic.update(name='台北 · 空中 F-16 / AH-64 多波段',paused=True,scene='airborne.vscene.json')
 if background=='ocean':
  topic['name']='台北外海 · F-16 / AH-64 海面背景多波段'
  topic.setdefault('earth',{})['scene_context']=False
 topic['clouds']={'cover':.18,'volume':True,'cumulus_count':20}
 scene['loading']={'workers':3,'target_jobs':2}
 f16=load(ROOT/'models/F-16/optical-reference.json')
 ah64=load(ROOT/'models/AH-64/optical-reference.json')
 fighter={'id':'air-f16','role':'target','position_m':[-12,156,2], 'velocity_mps':[0,0,130],
  'physics':{'motion':'prescribed','fracture':True,'support':'none'},
  'source':{'type':'mesh','path':str(ROOT/'models/F-16/F-16.obj'),'up_axis':'y','units_to_metres':1,
            'max_dimension':128,'fill_interior':True,'surface_detail':'source_clipped','source_atlas_tile_texels':6},
  'material':dict(material(f16['palette'][0]),color_rgba=[1,1,1,1]),'sensor_materials':chart(f16)}
 if with_ship: fighter['optical_exhaust']=load(ROOT/'models/F-16/optical-exhaust.json')
 scene['objects'].append(fighter)
 parts_dir=output/'ah64';parts_dir.mkdir(exist_ok=True)
 tables=read_mesh(MODEL/'AH-64.obj');parts=split_mesh(tables[0],tables[3])
 for name,faces in parts.items():write_obj(parts_dir/(name+'.obj'),name,faces,tables[:3])
 for asset in ['AH-64.mtl','AH-64.jpg']:shutil.copy2(MODEL/asset,parts_dir/asset)
 for part,cell in [('body',.09),('main-rotor',.065),('tail-rotor',.027)]:
  obj={'id':'ah64-'+part,'role':'target','physics':{'motion':'prescribed'},
   'source':{'type':'mesh','path':str(parts_dir/(part+'.obj')),'up_axis':'y','units_to_metres':1,
             'voxel_size_m':cell,'surface_detail':'source_clipped','import_workers':2,'source_atlas_tile_texels':6}}
  if part=='body':
   obj.update(position_m=[12,148,0],velocity_mps=[0,0,22],material=dict(material(ah64['palette'][0]),color_rgba=[1,1,1,1]),sensor_materials=chart(ah64))
  else:
   obj['material']=dict(material(ah64['rotors'][part]),color_rgba=[1,1,1,1])
   obj['rotor_drive']={'carrier':'ah64-body','pivot_m':PIVOTS[part], 'axis':[0,1,.024] if part=='main-rotor' else [1,0,0],
                       'rpm':286 if part=='main-rotor' else -1130,'phase_deg':17 if part=='main-rotor' else 25}
  scene['objects'].append(obj)
 if with_ship:
  if background!='ocean':raise ValueError('--ship requires --background ocean')
  vessel=copy.deepcopy(next(o for o in coast['objects'] if o['id']=='vessel'))
  vessel['source'].update(path=str(ROOT/'models/CG-57/cg57.vsgb'),surface_detail='source_clipped',source_atlas_tile_texels=6)
  vessel['physics'].update(motion='prescribed',fracture=False);vessel['position_m']=[0,0,115];vessel['rotation_deg']=[0,0,0]
  # This source model's bow is +Z. Advance bow-first so the wake trails its stern.
  vessel['velocity_mps']=[0,0,8]
  vessel['pose_track']=[dict(seconds=t,position_m=[0,0,115+8*t],rotation_xyzw=[0,0,0,1]) for t in [0,60]]
  vessel['motion_response']='waves'
  vessel['material'].update(rho_tv=1,rho_swir=.24,eps_mwir=.9,eps_lwir=.95,
    thermal_response=dict(solar_gain_k=5,inertia_h=3))
  scene['objects'].append(vessel)
 write(output/'airborne.vscene.json',scene)
 views={'overview':([29,148,-37],[0,152,0]),'fighter':([-22,159,-9],[-12,156,0]),'helicopter':([22,153,-11],[12,150,0])}
 if with_ship:
  views['overview']=([210,195,-240],[0,60,70])
  views['ship']=([85,34,-5],[0,10,110])
 for name,(eye,target) in views.items():
  view=copy.deepcopy(topic);view['name']+=' · '+name
  view['camera']={'eye_m':eye,'target_m':target,'sensor_resolution':[960,600]}
  if with_ship:
   write(output/'capture-cameras.json',{k:dict(eye_m=e,target_m=t,follow_object={'fighter':'air-f16','helicopter':'ah64-body','ship':'vessel'}.get(k,'')) for k,(e,t) in views.items()})
  write(output/(name+'.vtopic.json'),view)
 write(output/'provenance.json',{'reference_type':'Synthetic in-flight surface radiometry; not calibrated signatures',
  'material_profiles':[str(ROOT/'models/F-16/optical-reference.json'),str(ROOT/'models/AH-64/optical-reference.json')],
  'source_models':'Bundled textured models at original metre scale, not certified geometry',
  'F16_source_dimensions_m':[9.6172,4.6568,15.062],'AH64_source_dimensions_m':[11.2085,5.8153,15.9491],
  'background':background,'ship':with_ship,'exhaust_model':('grey-gas LTE, uncalibrated' if with_ship else None),
  'mesh_atlas_tile_texels':6,'terrain_context':('Ocean only; existing wave model, EGM2008 mean sea level, original Taipei globe data retained.' if background=='ocean' else 'Four new non-overlapping GLO-30 context blocks, 32 m occupancy, original 4 m centre retained; display interpolation adds no surveyed detail.'),'atlas_note':'Six texels per clipped patch; source textures are resampled without changing occupancy precision.',
  'animation':'Prescribed forward velocity and existing authoritative rotor_drive; snapshots at tick 0',
  'not_modeled':[('measured exhaust line spectrum and CFD' if with_ship else 'exhaust gas spectral emission'),'multi-element lens ghosts','airframe conjugate heat transfer','measured spectral calibration'],
  'base_topic':str(base_topic),'existing_geometry_and_collision_precision_preserved':True})
 print(output/'overview.vtopic.json')

if __name__=='__main__':
 p=argparse.ArgumentParser(description=__doc__);p.add_argument('output',type=Path)
 p.add_argument('--base',type=Path,default=ROOT/'build/taipei-spectral-camera/taipei-g63-eoir.vtopic.json')
 p.add_argument('--ship',action='store_true',help='Add the existing CG-57 with scene-clock wake motion and the F-16 optical exhaust')
 p.add_argument('--background',choices=['land','ocean'],default='land')
 a=p.parse_args();prepare(a.base.resolve(),a.output.resolve(),a.background,a.ship)
