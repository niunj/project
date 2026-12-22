#!/usr/bin/env python3
"""Publish optional survey materials and inferred canopy for a cooked region.

Input: build_terrain_region output, its registered RGB+NIR orthophoto, and
an explicit terrain class. Vegetation envelopes are visual estimates only.
"""
import argparse
import math
import os
from pathlib import Path
import subprocess
import tempfile

import numpy as np
from PIL import Image
import rasterio
from rasterio.warp import reproject, Resampling
from scipy.ndimage import gaussian_filter, maximum_filter

from prepare_coastal_terrain import dump
from build_terrain_region import read


def ramp(x, a, b):
    t = np.clip((x-a)/(b-a), 0., 1.)
    return t*t*(3.-2.*t)


def classify(rgbn, ground, land, kind, step):
    r, g, b, nir = rgbn
    dz, dx = np.gradient(ground, step)
    slope = np.hypot(dx, dz)
    ndvi = (nir-r)/np.maximum(nir+r, .03)
    # Dark cast shadows, bright snow and water are not sufficient plant evidence.
    green = ramp(ndvi, .13, .38)*ramp(nir, .10, .24)*ramp(g-.75*r, .01, .095)
    green *= (1.-ramp(slope, .65, 1.25))*land
    snow = np.zeros_like(g)
    sand = np.zeros_like(g)
    if kind == 'alpine':
        snow = np.maximum(ramp(np.minimum(g,b), .54, .86),
                          ramp(b-r, .06, .24)*ramp(b, .28, .56))
        ice = ramp(b-r, .05, .20)*ramp(b,.32,.59)
        snow *= (1.-ramp(slope, .85, 2.4)*(1.-.83*ice))*(1.-green)*land
    if kind == 'dunes':
        sand = ramp(r-b, .014, .13)*ramp(r, .33, .62)*(1.-green)*land
    rock = ramp(slope, .36, 1.22)*(1.-snow)*(1.-green)*land
    return np.stack([sand, snow, rock, green], axis=-1)


def canopy(weights, bounds, step, height, anchor, kind):
    if kind not in ('island', 'airfield'):
        return []
    field = weights[..., 3]
    # Pick repeatable local maxima of NIR-supported cover, including broken
    # margins. Use a common grid before splitting into tiles to avoid seams.
    cover = gaussian_filter(field, 1.5/step)
    rng = np.random.default_rng(811)
    peaks = cover + rng.uniform(0, .14, field.shape)
    spacing = 4 if kind == 'island' else 8
    rows, cols = np.where((peaks == maximum_filter(peaks, 2*round(spacing/step/2)+1)) &
                          (cover > .31) & (field > .50))
    result = []
    for j, i in zip(rows, cols):
        x, z = bounds[0]+(i+.5)*step, bounds[1]+(j+.5)*step
        s = float(cover[j,i])
        if kind == 'island':
            tall = s > .52 and rng.random() < min(.9, s+.15)
            h = rng.uniform(8.,16.)*(.5+.6*s) if tall else rng.uniform(1.2,4.1)
            w = rng.uniform(5.3,9.2) if tall else rng.uniform(2.4,5.2)
            species = 'pine' if tall and rng.random() < .75 else 'broadleaf' if tall else 'scrub'
        else:
            h = rng.uniform(1.1,4.8)*s
            w = rng.uniform(2.2,5.8)*s
            species = 'scrub'
        result.append(dict(id=f'cover-{j}-{i}', position_m=[x,float(height[j,i]-anchor[2]-.14),z],
                           crown_width_m=[w,w*rng.uniform(.78,1.25)], species=species,
                           top_agl_m=h, crown_base_agl_m=h*(.18 if species=='pine' else .07)))
    return result


def relative(path, root):
    return os.path.relpath(path, root)


def bake(base, photo, kind, dest, library, structures, exporter):
    terrain = base/'terrain'
    scene = read(terrain/'coast.vscene.json')
    plan = read(base/'roam.json')
    manifest = read(base/plan['terrain_imagery_tiers'])
    anchor = manifest['anchor']
    bounds = plan['bounds_xz_m']
    step = 1.
    size = int(round((bounds[2]-bounds[0])/step))
    if (size < 2 or size*size*4 > (48<<20) or not math.isclose(size*step,bounds[2]-bounds[0])
            or not math.isclose(size*step,bounds[3]-bounds[1])):
        raise ValueError('expected square metre-aligned region within the 48 MiB coverage budget')
    grid = rasterio.transform.from_origin(bounds[0], -bounds[1], step, step)
    with rasterio.open(terrain/'terrain-ellipsoid.tif') as dem:
        crs = dem.crs
    def resample(path, bands, nearest=False):
        array = np.zeros((len(bands),size,size),np.float32)
        with rasterio.open(path) as dataset:
            for k,band in enumerate(bands):
                reproject(rasterio.band(dataset,band),array[k],dst_transform=grid,dst_crs=crs,
                          resampling=Resampling.nearest if nearest else Resampling.bilinear)
        return array
    heights = resample(terrain/'terrain-ellipsoid.tif',[1])[0]
    land = resample(terrain/'land-mask.tif',[1],True)[0] > .5
    with rasterio.open(photo) as dataset:
        if dataset.count < 4 or dataset.dtypes[:4] != ('uint8',)*4 or dataset.colorinterp[3]==rasterio.enums.ColorInterp.alpha:
            raise ValueError('supply registered 8-bit RGB and near-infrared, not RGBA')
    pixels = resample(photo,[1,2,3,4])/255.
    if np.any(land & (pixels.max(axis=0)==0)):
        raise ValueError('the four-band image does not cover all land samples')
    weights = classify(pixels, heights, land, kind, step)
    plants = canopy(weights, bounds, step, heights, anchor, kind)
    area = {k:round(float(v),1) for k,v in zip(('sand','snow','rock','vegetation'),
                                                weights.sum(axis=(0,1),dtype=np.float64)*step**2)}
    if dest.exists():
        raise FileExistsError(dest)
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        out = Path(tmp)/'publish'
        out.mkdir()
        objects = {obj['id']:obj for obj in scene['objects']}
        for asset in manifest['assets']:
            name = asset['id']
            src = objects[name]['source']
            box = src['earth']['coverage']
            x0,x1,z0,z1 = [round((box[k]-bounds[axis])/step) for k,axis in
                           [('min_x',0),('max_x',0),('min_z',1),('max_z',1)]]
            for key in ('path','medium_path','detail_path','low_path'):
                if key in asset:
                    asset[key] = relative(base/asset[key],dest)
            page = weights[z0:z1,x0:x1]
            asset['biome_weights_path'] = name+'-weights.png'
            Image.fromarray(np.rint(255*page).astype(np.uint8)).save(out/asset['biome_weights_path'])
            src['map'] = relative(terrain/src['map'],dest)
            if 'sea_surface_mask' in src:
                mask = src['sea_surface_mask']
                mask['map'] = relative(terrain/mask['map'],dest)
        if plants:
            dump(out/'inferred-canopy.json',dict(anchor=anchor,observations=plants,
                 provenance='Display-only. Crown locations inferred from NDVI, sizes and species estimated.'))
            manifest['display_crowns_path']='inferred-canopy.json'
            manifest['woodland_path']=relative(library,dest)
        if 'reference_surface' in scene.get('ocean',{}):
            sea = scene['ocean']['reference_surface']
            sea['map']=relative(terrain/sea['map'],dest)
        plan['voxel']=relative(base/plan['voxel'],dest)
        if 'earth_map' in plan:
            plan['earth_map']=relative(base/plan['earth_map'],dest)
        if structures:
            from survey_hangars import hangars
            extra=hangars(read(structures),heights,anchor,bounds,step,out)
            overlay=out/'structures.vscene.json'
            dump(overlay,dict(scene,objects=extra))
            subprocess.run([exporter,'scene',overlay,out/'structures.vxdraw'],check=True)
            subprocess.run([exporter,'assemble-overlays',out/'detail.vxdraw',base/read(base/'roam.json')['voxel'],
                            out/'structures.vxdraw'],check=True)
            (out/'structures.vxdraw').unlink()
            scene['objects'].extend(extra)
            plan['voxel']='detail.vxdraw'
        scene['world_assets']='roam.json'
        dump(out/'detail.vscene.json',scene)
        if (base/'scene.topic.json').is_file():
            topic=read(base/'scene.topic.json')
            topic['scene']='detail.vscene.json'
            topic['earth_map']=relative(base/topic['earth_map'],dest)
            dump(out/'scene.topic.json',topic)
        plan['terrain_imagery_tiers']='terrain-imagery-tiers.json'
        dump(out/plan['terrain_imagery_tiers'],manifest)
        dump(out/'roam.json',plan)
        dump(out/'survey-report.json',dict(classification=kind,estimated_area_m2=area,estimated_plants=len(plants),
             source=relative(photo,dest),weights='linear RGBA = sand, snow, exposed rock, green cover',
             added_structures=len(scene['objects'])-len(objects)))
        out.rename(dest)
    print(dest,area,len(plants))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('base',type=Path)
    p.add_argument('photo',type=Path)
    p.add_argument('kind',choices=['alpine','dunes','airfield','island'])
    p.add_argument('dest',type=Path)
    p.add_argument('--library',type=Path,default=Path('models/Terrain/Materials/woodland.json'))
    p.add_argument('--structures',type=Path)
    p.add_argument('--exporter',type=Path,default=Path('build/no-vsg-product/vsgraysim_native_export'))
    a=p.parse_args()
    bake(a.base.resolve(),a.photo.resolve(),a.kind,a.dest.resolve(),a.library.resolve(),a.structures,a.exporter)
