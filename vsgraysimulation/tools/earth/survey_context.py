"""Prepare a display-only transition between a registered survey and the globe.

All source images must use an explicit CRS. DEMs must be orthometric with
the same vertical reference. The rendered cap and its collision data are
never rewritten. The four sides are independent texture pages.
"""
from contextlib import ExitStack
import hashlib
import json
import math
import os
from pathlib import Path

import numpy as np
import rasterio
from rasterio.transform import from_origin
from PIL import Image
from scipy.ndimage import map_coordinates, distance_transform_edt

from prepare_coastal_terrain import mosaic, coastal_water
from bake_gis_biomes import ramp


def sample(grid, px, py):
    return map_coordinates(grid, [py,px], order=1, mode='nearest', output=np.float32)


def side_grid(side, radii, columns):
    along = radii[:,None]*np.linspace(-1,1,columns)[None,:]
    across = np.broadcast_to(radii[:,None], along.shape) * (1 if side%2 else -1)
    return (across,along) if side < 2 else (along,across)


def raster_grid(paths, bands, crs, width, step):
    if not paths:
        raise ValueError('no context sources')
    transform=from_origin(-width-step*.5,width+step*.5,step,step)
    n=round(2*width/step)+1
    with ExitStack() as stack:
        datasets=[stack.enter_context(rasterio.open(p)) for p in paths]
        return mosaic(datasets,bands,crs,transform,(n,n))


def build_ring(region, out, plan, manifest, recipe, outer=8000):
    src=region/'sources'
    surround=src/'context'
    west,north,east,south=plan['bounds_xz_m']
    if [-east,-east,east,east]!=[west,north,east,south] or not 0 < east < outer-150:
        raise ValueError('expected a centred square chart and positive fringe')
    if manifest['anchor'][3]!=0:
        raise ValueError('rotated survey chart unsupported')
    with rasterio.open(region/'scene/terrain/terrain-ellipsoid.tif') as terrain:
        crs=terrain.crs
        cap=terrain.read(1)
        to_cell=~terrain.transform
    coastal=recipe['water']=='coastal'
    sea=recipe.get('sea_level_m',0.)
    def read_dem(paths,width,step):
        (dem,),valid=raster_grid(paths,[1],crs,width,step)
        if coastal:
            water=coastal_water(dem,valid,recipe['water_cut_m'])
            dem[water]=sea-6.
        return dem,valid
    far=outer+20
    (geoid,),correct=raster_grid([src/'geo.tif'],[1],crs,far,10.)
    dem,covered=read_dem(sorted(surround.glob('n*.tif')),far,10.)
    tci,colour_valid=raster_grid(sorted(surround.glob('tci-*.tif')),[1,2,3],crs,far,10.)
    gaps=int(np.count_nonzero(~colour_valid))
    if gaps and gaps<=.0001*colour_valid.size:
        distance,(iy,ix)=distance_transform_edt(~colour_valid,return_indices=True)
        small=(~colour_valid)&(distance<=1.)
        tci[:,small]=tci[:,iy[small],ix[small]]
        colour_valid[small]=True
    if not correct.all() or not colour_valid.all() or (not coastal and not covered.all()):
        raise ValueError('incomplete regional DEM, geoid or satellite coverage')
    near=int(east+450)
    local,valid=read_dem([src/'dem.tif'],near,1.)
    rgb,photo_valid=raster_grid([src/'rgb.tif'],[1,2,3],crs,near,1.)
    valid &= photo_valid
    # Signed distance to the real source edge, including internal no-data.
    margin=distance_transform_edt(np.pad(valid,1))[1:-1,1:-1].astype(np.float32)
    z,x=np.ogrid[-near:near+1,-near:near+1]
    band=(np.maximum(abs(x),abs(z))>east)&(margin>20)
    if coastal:
        band &= local>sea+.5
    # Match low frequency colour in the overlap once for all four sectors.
    j,i=np.where(band)
    correction=np.zeros(3)
    if len(j)>512:
        for k in range(3):
            diff=rgb[k,j,i].astype(float)-sample(tci[k],(i-near+far)*.1,(j-near+far)*.1)
            correction[k]=np.clip(np.median(diff),-48.,48.)
    # Use the same flight's overview before the 10 m satellite layer.
    overview=surround/'ortho.tif'
    medium=4500
    if overview.exists():
        photo,mask=raster_grid([overview],[1,2,3],crs,medium,2.)
        feather=distance_transform_edt(np.pad(mask,1))[1:-1,1:-1].astype(np.float32)*2
    horizon=surround/'horizon.tif'
    if horizon.exists():
        config=surround/'horizon.json'
        radius=json.loads(config.read_text())['radius_m'] if config.exists() else 24000
        if radius%80 or not outer<radius<=80000:
            raise ValueError('horizon radius must be an 80 m multiple beyond the context')
        low,valid=read_dem(sorted(surround.glob('far-*.tif')),radius,40.)
        images=[p for p in sorted(surround.glob('horizon-*.tif')) if p.name!='horizon-geo.tif']
        large,good=raster_grid([*images,horizon],[1,2,3],crs,radius,80.)
        (datum,),geo_valid=raster_grid([surround/'horizon-geo.tif'],[1],crs,radius,40.)
        if not valid.all() or not good.all() or not geo_valid.all():
            raise ValueError(f'incomplete horizon DEM, RGB or datum coverage: {(~valid).sum()}, {(~good).sum()}, {(~geo_valid).sum()}')
        low+=datum
    # One metre samples at the inner edge, increasing spacing towards the far field.
    cols=int(east*2)+1
    rows=253
    t=np.linspace(0,1,rows*2-1)
    radii=east+(outer-east)*np.expm1(3.4*t)/math.expm1(3.4)
    if horizon.exists():
        radii=np.r_[radii,outer+(radius-outer)*np.expm1(2*np.linspace(0,1,113)[1:])/math.expm1(2)]
    if cols*len(radii[::2])>500000:
        raise ValueError('survey grid exceeds the runtime page limit')
    if not 3<=cols<=2048:
        raise ValueError('local survey side must be at most 2047 m')
    ring=dict(format='survey-ring-v1',radii_m=radii[::2].tolist(),columns=cols,sides=[])
    digest=hashlib.sha256(radii[::2].astype('<f4').tobytes())
    for side in range(4):
        x,z=side_grid(side,radii,2*cols-1)
        fx,fz=(x+far)*.1,(z+far)*.1
        nx,nz=x+near,z+near
        dr=radii[:,None]-east
        local_weight=ramp(sample(margin,nx,nz),3,110)*(1-ramp(dr,48,390))
        height=sample(dem,fx,fz)
        height+=local_weight*(sample(local,nx,nz)-height)
        height+=sample(geoid,fx,fz)-manifest['anchor'][2]
        if horizon.exists():
            hx,hz=(x+radius)/40.,(z+radius)/40.
            horizon_weight=ramp(radii[:,None],outer*.80,outer)
            height+=horizon_weight*(sample(low,hx,hz)-manifest['anchor'][2]-height)
        if overview.exists():
            mx,mz=(x+medium)*.5,(z+medium)*.5
            medium_weight=ramp(sample(feather,mx,mz),6,480)*(1-ramp(radii[:,None],2600,4400))
        height-=(x*x+z*z)/(2*6371008.8)*ramp(dr,0,380)
        # Match the exact cooked edge even where the coastline was cut.
        u,v=to_cell*(x,-z)
        height+=(1-ramp(dr,0,14))*(sample(cap,u-.5,v-.5)-manifest['anchor'][2]-height)
        height=height[::2,::2].astype('<f4')
        if not np.isfinite(height).all() or np.max(np.abs(height))>30000:
            raise ValueError('invalid ellipsoidal height')
        colour=np.empty((*x.shape,3),np.uint8)
        for k in range(3):
            c=sample(tci[k],fx,fz)+correction[k]*(1-ramp(dr,240,4700))
            if horizon.exists():
                c+=horizon_weight*(sample(large[k],hx*.5,hz*.5)-c)
            if overview.exists():
                c+=medium_weight*(sample(photo[k],mx,mz)-c)
            c+=local_weight*(sample(rgb[k],nx,nz)-c)
            colour[:,:,k]=np.clip(np.rint(c),0,255)
        path=f'fringe-{side}'
        height.tofile(out/(path+'.f32'))
        Image.fromarray(colour).save(out/(path+'.png'))
        digest.update(height.tobytes())
        digest.update(colour.tobytes())
        ring['sides'].append(dict(heights=path+'.f32',colour=path+'.png'))
    ring['revision']=int.from_bytes(digest.digest()[:8],'little')
    manifest['survey_ring']=ring
    return dict(extent_m=2*float(radii[-1]),overview=overview.exists(),interpolated_tci_pixels=gaps,source_urls=[p.read_text().strip() for p in sorted(surround.glob('*.url'))],
                colour_offset=correction.tolist(),coastal_floor_estimated=coastal)


def publish(region,dest,atlas):
    from tempfile import TemporaryDirectory
    from build_terrain_region import read
    from prepare_coastal_terrain import dump
    import shutil
    original=region/'detail'
    if dest.exists() or not dest.name or dest.parent.resolve()!=region.resolve():
        raise ValueError('publish into a new sibling of detail')
    plan=read(original/'roam.json')
    topic=read(original/'scene.topic.json')
    manifest=read(original/plan['terrain_imagery_tiers'])
    if not (original/plan['voxel']).is_file():
        raise FileNotFoundError(original/plan['voxel'])
    with TemporaryDirectory(dir=region) as tmp:
        stage=Path(tmp)/'new'
        shutil.copytree(original,stage,ignore=shutil.ignore_patterns('*.vxdraw'))
        plan['voxel']=os.path.relpath(original/plan['voxel'],dest)
        plan['earth_map']=topic['earth_map']
        manifest['surface_detail_path']=os.path.relpath(atlas.resolve(strict=True),dest)
        stats=build_ring(region,stage,plan,manifest,read(region/'region.json'))
        from survey_contacts import bake_contacts
        stats['contacts']=bake_contacts(region,stage,manifest,read(original/topic['scene']))
        stats['ring_revision']=str(manifest['survey_ring']['revision'])
        dump(stage/'context-report.json',stats)
        dump(stage/plan['terrain_imagery_tiers'],manifest)
        dump(stage/'roam.json',plan)
        if (original/'inspect-roam.json').exists():
            # Reuse only the close camera. The archive path is relative to
            # the release and must follow the same rewrite as the main camera.
            cameras=read(original/'inspect-roam.json')['viewpoints']
            dump(stage/'inspect-roam.json',dict(plan,viewpoints=cameras))
        stage.rename(dest)
        print(dest,stats['colour_offset'],flush=True)


if __name__=='__main__':
    import argparse
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('regions',nargs='+',type=Path)
    parser.add_argument('--output',default='horizon')
    parser.add_argument('--atlas',type=Path,default=Path('models/Terrain/Materials/surface-v1.png'))
    args=parser.parse_args()
    for path in args.regions:
        publish(path,path/args.output,args.atlas)
