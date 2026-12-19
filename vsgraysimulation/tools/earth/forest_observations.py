#!/usr/bin/env python3
"""Recover display-only tree envelopes omitted by the rigid-body asset budget."""
import argparse
import json
import os
from pathlib import Path

import numpy as np
from PIL import Image
from scipy.spatial import cKDTree
import rasterio
from kaikoura_pilot_trees import (observed_vegetation, reconstruct_crowns, tree_key,
                                  sample_raster, read_surface)


def build(manifest, dem_path, surface_path, files):
    imagery=json.loads(manifest.read_text())
    original=manifest.parent/imagery['tree_observations_path']
    catalogue=json.loads(original.read_text())
    if catalogue['anchor']!=imagery['anchor']:
        raise ValueError('tree chart mismatch')
    bounds=catalogue['bounds_xz_m']
    with rasterio.open(dem_path) as dem, rasterio.open(surface_path) as terrain:
        points,h,classes,counts,records=observed_vegetation(files,dem,terrain.crs,bounds)
        crowns=reconstruct_crowns(points,h,classes,bounds,len(points))
        centers=np.array([c.center for c in crowns])
        ground=sample_raster(terrain,read_surface(terrain),centers[:,0],-centers[:,1])-catalogue['anchor'][2]
    # Preserve existing IDs, even for the earlier pilot survey. Exclude roads,
    # buildings and hard surfaces. Never fill gaps without classified returns.
    existing=catalogue['observations']
    known=cKDTree([[a['position_m'][0],a['position_m'][2]] for a in existing])
    valid=known.query(centers)[0]>1.5
    accepted=np.zeros(len(centers),bool)
    for a in imagery['assets']:
        if 'ground_boundary_path' not in a or 'vegetation' not in a:
            continue
        with Image.open(manifest.parent/a['ground_boundary_path']) as src:
            mask=np.asarray(src)
        x,z,right,bottom=a['vegetation']['bounds_xz_m']
        ix,iz=np.floor((centers-[x,z])/[right-x,bottom-z]*np.array(mask.shape[1::-1])).astype(int).T
        active=np.where(valid & (ix>0)&(iz>0)&(ix<mask.shape[1]-1)&(iz<mask.shape[0]-1))[0]
        clearance=mask[iz[active],ix[active],:2].min(axis=1)*(2.4/255)-.8
        accepted[active]|=clearance>.38
    extra=[]
    ids={a['id'] for a in existing}
    for c,y,ok in zip(crowns,ground,accepted):
        key=tree_key(c.center)
        if not ok or key in ids or not np.isfinite(y):continue
        x,z=c.center
        extra.append(dict(id=key,position_m=[round(float(t),4) for t in (x,y,z)],**c.measurements))
        ids.add(key)
    output=original.with_name('display-crowns.json')
    data=dict(version=1,anchor=catalogue['anchor'],bounds_xz_m=bounds,
              sources=dict(catalogue['sources'],lidar=records,classified_returns_in_bounds=counts),
              use='Supplementary display only. Crown envelopes from LiDAR. Species and stems inferred.',
              observations=extra)
    output.write_text(json.dumps(data,indent=2,allow_nan=False)+'\n')
    imagery['display_crowns_path']=os.path.relpath(output,manifest.parent)
    manifest.write_text(json.dumps(imagery,indent=2)+'\n')
    print(len(existing),'preserved,',len(crowns),'candidates,',len(extra),'additional display trees')


if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__)
    for k in ['manifest','dem','terrain']:ap.add_argument(k,type=Path)
    ap.add_argument('las',nargs='+',type=Path)
    args=ap.parse_args()
    build(args.manifest,args.dem,args.terrain,args.las)
