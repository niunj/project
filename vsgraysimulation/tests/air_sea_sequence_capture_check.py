#!/usr/bin/env python3
"""Independently check same-tick sequence products and the post-ADC display mapping."""
import argparse,json
from pathlib import Path
import numpy as np
from PIL import Image

def check(root):
 report=json.loads((root/'spectral.json').read_text())['visual_sequence'];results=[]
 assert report['mass_conserved'] and report['maximum_pieces']>=2 and report['frames']==300
 previous=-1
 for stage in report['stages']:
  assert stage['tick']>previous;previous=stage['tick'];products={}
  for band,entry in stage['bands'].items():
   p=entry['sensor'];w,h=p['width'],p['height'];folder=root/stage['stage']
   raw=np.fromfile(folder/(band+'-raw-rgba32f.bin'),dtype='<f4').reshape(h,w,4)
   scene=np.fromfile(folder/(band+'-p0-rgba32f.bin'),dtype='<f4').reshape(h,w,4)
   assert np.isfinite(raw).all() and np.isfinite(scene).all()
   maximum=(1<<p['bits'])-1;dn=raw[...,0].astype(float)
   assert dn.min()>=0 and dn.max()<=maximum and np.all(dn==np.round(dn))
   linear=np.maximum(0,(dn/maximum-p['window_low'])/(p['window_high']-p['window_low']))
   linear*=2 if band in ('TV','SWIR') else 1
   if p['log_strength']:linear=np.log1p(p['log_strength']*linear)/np.log1p(p['log_strength'])
   linear=np.clip(linear,0,1);display=255*np.where(linear<=.0031308,12.92*linear,1.055*linear**(1/2.4)-.055)
   png=np.asarray(Image.open(folder/(band+'.png')).convert('RGB'))
   assert np.all(png[...,0]==png[...,1]) and np.all(png[...,1]==png[...,2])
   error=np.abs(display-png[...,0]).max();assert error<=1,(stage['stage'],band,error)
   products[band]=dict(display_error=float(error),radiance_max=float(scene[...,0].max()),raw_max=float(dn.max()),saturated_pixels=int(np.count_nonzero(dn==maximum)))
  results.append(dict(stage=stage['stage'],tick=stage['tick'],bands=products))
 assert report['stages'][-1]['height_m']<50
 (root/'sequence-physical-check.json').write_text(json.dumps(results,indent=2)+'\n')
 print('PASS:',len(results),'stages /',len(results)*4,'band products; finite radiance, integer RAW and matching display')
if __name__=='__main__':
 p=argparse.ArgumentParser();p.add_argument('directory',type=Path);check(p.parse_args().directory)
