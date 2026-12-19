#!/usr/bin/env python3
"""Authored cinematic paths and existing rigid-body breakup, not weapon guidance or lethality modelling."""
import argparse,copy,json,math
from pathlib import Path
from prepare_taipei_airborne_spectral import ROOT,prepare,load,write

def quat_from_forward(d):
 # The bundled prop points along local +Z.
 n=math.sqrt(sum(v*v for v in d));x,y,z=[v/n for v in d]
 if z<-.999999:return [0,1,0,0]
 q=[-y,x,0,1+z];m=math.sqrt(sum(v*v for v in q));return [v/m for v in q]
def emitter(point,axis,radius,length,temp,kind='jet',start=0,end=12,space='object',**extra):
 return dict(nozzle_local_m=point,axis_local=axis,radius_m=radius,length_m=length,temperature_k=temp,
   speed_mps=90,power=1,extinction_per_m=([.7,.35,.22,.16] if kind=='smoke' else [.12,.05,.07,.04]),
   kind=kind,start_seconds=start,end_seconds=end,space=space,**extra)
def build(output):
 prepare(ROOT/'build/taipei-spectral-camera/taipei-g63-eoir.vtopic.json',output,'ocean',True)
 scene=load(output/'airborne.vscene.json');objects={o['id']:o for o in scene['objects']}
 scene['fixed_step_seconds']=.005 # preserve fine rotating collision shapes without exceeding the existing substep budget
 f=objects['air-f16'];f.update(position_m=[-70,125,-20],velocity_mps=[0,0,25])
 f['material']['density_kg_m3']=350 # effective occupied-volume density, not solid metal or a calibrated flight mass
 h=objects['ah64-body'];h.update(position_m=[35,100,140],velocity_mps=[0,0,6])
 h['material']['density_kg_m3']=200
 h['physics'].update(fracture=True,support='none',linear_damping=.04,angular_damping=.15)
 # Demonstration heat sources use the existing thermal time response, not image tinting.
 for i in (2,3):
  h['sensor_materials']['palette'][i].setdefault('thermal_response',{}).update(
   source_gain_k=180,source_start_s=5.2,source_run_s=4.2,source_tau_s=.7)
 for part in ('ah64-main-rotor','ah64-tail-rotor'):
  objects[part]['material']['density_kg_m3']=200
  objects[part]['rotor_drive'].update(stop_seconds=5.2,spin_down_seconds=4.)
 h['optical_emitters']=[
  emitter([.8,2.3,0],[0,1,0],2.,3.5,2500,'fire',start=4.8,end=5.12,fade_seconds=.2,axis_space='scene'),
  emitter([.6,2.7,-.7],[0,1,0],.9,3.4,2300,'fire',start=5.2,end=10.0,fade_seconds=1.5,axis_space='scene',extinguish_underwater=True),
  emitter([0,2,-1],[0,1,0],1.4,12,620,'smoke',start=5.2,end=12,axis_space='scene',cooling_seconds=4,fade_seconds=1,extinguish_underwater=True)]
 ship=objects['vessel'];ship['optical_emitters']=[]
 routes={
  'ship-prop':[(0,[0,9,153]),(1,[0,9,161]),(1.4,[0,28,164]),(2.3,[6,67,166]),(3.4,[21,94,169]),(4.8,[35,100,168.8])],
  'air-prop':[(0,[-72,123,-20]),(2.8,[-72,123,50]),(3.2,[-66,121,65]),(4.,[-35,110,110]),(5.2,[35,100,171.2])]
 }
 events=[]
 for name,points in routes.items():
  start=points[1][0];end=points[-1][0];keys=[]
  for i,(t,p) in enumerate(points):
   a=points[max(0,i-1)][1];b=points[min(len(points)-1,i+1)][1];direction=[b[k]-a[k] for k in range(3)]
   if i<2:direction=[0,1,0] if name=='ship-prop' else [0,0,1]
   keys.append(dict(seconds=t,position_m=p,rotation_xyzw=quat_from_forward(direction)))
  missile=dict(id=name,role='target',position_m=points[0][1],physics=dict(motion='prescribed',fracture=False),
   source=dict(type='mesh',path=str(ROOT/'models/AGM-114/AGM-114.obj'),up_axis='y',units_to_metres=1,
    voxel_size_m=.035,fill_interior=True,surface_detail='source_clipped',source_atlas_tile_texels=6),
   material=dict(density_kg_m3=500,temperature_k=310,color_rgba=[1,1,1,1],rho_swir=.3,eps_mwir=.85,eps_lwir=.9),
   pose_track=keys,optical_exhaust=emitter([0,0,-.85],[0,0,-1],.14,3,2300,start=start,end=end))
  scene['objects'].append(missile)
  events.append(dict(kind='damage',object=name,tick=round(end/.005),space='object',point_m=[0,0,0],radius_m=5))
  # Persistent smoke occupies past positions, drifts and cools after the prop moves on.
  for (t,a),(t1,b) in zip(points[1:-1],points[2:]):
   d=[b[k]-a[k] for k in range(3)];length=math.sqrt(sum(x*x for x in d))
   ship['optical_emitters'].append(emitter(a,d,.65,min(length,95),650,'smoke',start=t,end=t1+4,
    space='scene',growth_seconds=t1-t,expansion_mps=.45,drift_mps=[1.4,.7,.3],cooling_seconds=1.8,fade_seconds=1.2,single_scattering_albedo=.8))
 # Authored break plane: preserve matter and let existing gravity/contact physics take over.
 events.append(dict(kind='fracture',object='ah64-body',tick=1040,space='object',point_m=[0,0,-3.2],normal=[0,0,1],radius_m=8,energy_j=1000000))
 events.append(dict(kind='impulse',object='ah64-body',tick=1042,space='object',point_m=[0,2,1],impulse_ns=[10000,-1000,500]))
 scene['events']=events
 write(output/'airborne.vscene.json',scene)
 topic=load(output/'overview.vtopic.json');topic['name']='台北外海 · 发射与坠落视觉时序（非制导仿真）';topic['camera'].update(eye_m=[130,110,5],target_m=[0,45,150])
 write(output/'sequence.vtopic.json',topic)
 write(output/'sequence-cameras.json',{
  'ship-launch':dict(eye_m=[55,38,210],target_m=[0,29,157],follow_object='vessel'),
  'air-launch':dict(eye_m=[-82,131,-36],target_m=[-70,125,-18],follow_object='air-f16'),
  'impact':dict(eye_m=[55,107,116],target_m=[35,101,140],follow_object='ah64-body'),
  'falling':dict(eye_m=[69,120,98],target_m=[35,100,140],follow_object='ah64-body')})
 write(output/'sequence-provenance.json',dict(purpose='Cinematic presentation only; authored paths and times, no guidance, seeker, interception or weapon-effect prediction',
  props='Bundled AGM-114 geometry used as visual props for both shots; not a claim of real CG-57 or F-16 weapon compatibility',
  timing_seconds=dict(ship_launch=1,air_launch=2.8,first_flash=4.8,structural_break=5.2),
  physics='Existing occupied-cell structural separation and rigid gravity; break plane and energy are authored artistic controls, not a calibrated warhead model',
  optics='Shared approximate grey media and uncalibrated surface properties',precision_preserved=True))
 print(output/'sequence.vtopic.json')
if __name__=='__main__':
 p=argparse.ArgumentParser(description=__doc__);p.add_argument('output',type=Path);a=p.parse_args();build(a.output.resolve())
