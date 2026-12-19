"""Recognize connected vegetation cover and publish height-aligned GPU atlases."""

from dataclasses import dataclass
import math

import numpy as np
from PIL import Image
import rasterio
from rasterio.enums import Resampling
from rasterio.transform import from_origin
from rasterio.warp import reproject
from scipy.ndimage import (binary_closing, binary_fill_holes, distance_transform_edt,
                           gaussian_filter, label)

from terrain_ground_boundary import MAX_CLEARANCE_M, pack_clearance
from terrain_natural_ground import pack_natural_ground


@dataclass
class VegetationCover:
    coverage: np.ndarray
    kind: np.ndarray
    canopy_height: np.ndarray
    confidence: np.ndarray


def recognize_vegetation(rgb, hard, land, grade, step, height=None, known_cover=None, *,
                         gradient=None, ground=None, latitude=0.):
    rgb = rgb.astype(np.float32) / 255.
    red, green, blue = np.moveaxis(rgb, -1, 0)
    mean = (red + green + blue) / 3.
    excess = (green - .52*(red+blue)) / np.maximum(mean, .10)
    chromatic = (excess > .052) & (green > blue*1.06) & (green > red*.95) & (mean > .10)
    strength = gaussian_filter(chromatic.astype(np.float32), max(.72,.29/step), mode='nearest')
    brightness = gaussian_filter(mean, max(.85,.43/step), mode='nearest')
    variation = np.sqrt(np.maximum(0., gaussian_filter(mean*mean, max(.85,.43/step))-brightness*brightness))
    known = np.zeros(land.shape,dtype=bool) if known_cover is None else known_cover
    allowed = land & ~hard & np.isfinite(grade)
    if hard.any():
        allowed &= distance_transform_edt(~hard,sampling=step) >= .29

    supported = np.zeros(land.shape,dtype=bool) if height is None else np.isfinite(height)
    if height is not None:
        allowed &= ~supported | (height <= 5.0)
    open_colour = (strength > .53) & (brightness > .17) & (variation < .13)
    open_colour |= known & (strength > .25)
    open_ground = open_colour | (supported & (strength > .43) & (brightness > .13))
    # Allow a verified grass strip on a steep hill while rejecting the dark
    # rough returns of a cliff or closed canopy in an image-only survey.
    steep_limit = np.where(supported,1.25,1.02)
    steep_colour = (strength > .70) & (excess > .075) & (brightness > .21) & (variation < .10)
    if height is not None:
        steep_colour &= ~supported | (height < .95)
    allowed &= (grade < .77) | ((grade < steep_limit) & steep_colour)
    local_relief=None
    if ground is not None:
        local_relief=ground-gaussian_filter(ground,max(.75,1.25/step),mode='nearest')
        allowed &= (grade < .70) | (np.abs(local_relief) < .36+step*.16)
    candidate = allowed & open_ground
    # Reconnect small gaps from shade and colour variation. Open paths,
    # parking pads and long gaps remain holes in the surveyed cover.
    closed = binary_closing(candidate, iterations=max(1,round(.46/step)))
    gaps = binary_fill_holes(closed | candidate) & ~candidate & allowed
    gaps &= (strength > .20) | known | (variation < .060)
    holes, _ = label(gaps)
    small = np.bincount(holes.ravel())*step**2 <= 1.15
    small[0] = False
    filled = (candidate | small[holes]) & allowed
    components, _ = label(filled)
    size = np.bincount(components.ravel())*step**2
    keep = size >= 2.2
    keep[0] = False
    filled &= keep[components]
    hill = np.clip((grade-.16)/.78,0.,1.)
    exposed=np.zeros(land.shape,dtype=np.float32)
    if gradient is not None:
        east, south = gradient
        # Local rows increase south. A south-facing surface falls southward,
        # while equator-facing terrain in the southern hemisphere falls north.
        direction=1. if latitude>0. else -1.
        exposure=np.clip(-direction*south/np.maximum(np.hypot(east,south),.12),-1.,1.)
        exposed=exposure*min(1.,abs(latitude)/18.)*hill
    # Resolve density and height primarily from vegetation colour and local
    # texture. Aspect is a weak prior, never an additional source of grass.
    dry=np.clip((.14-excess)/.19,0.,1.)
    dry=np.clip(dry+exposed*.14,0.,1.)
    coarse=np.clip((variation-.022)/.085,0.,1.)
    shelter=np.zeros(land.shape,dtype=np.float32) if local_relief is None else np.clip(-local_relief/.19,-1.,1.)
    density=.90+.10*strength-hill*(.10+.22*dry)-.08*coarse*dry+hill*.03*shelter
    coverage = np.where(filled,np.clip(density,.52,1.),0.).astype(np.float32)
    kind = np.where(filled,1,0).astype(np.uint8)
    # Open level grass is usually a lower coherent mat. Rougher vegetated
    # terrain exposes taller tufts, except on sparse dry faces.
    short_height=.083+.031*strength+.055*coarse+.038*hill*(1.-dry)-.038*hill*dry+.014*shelter*hill
    canopy = np.where(filled,np.clip(short_height,.054,.22),0.).astype(np.float32)
    confidence = np.where(filled,.47+.35*strength+.13*known,0.).astype(np.float32)
    if height is not None:
        density = gaussian_filter((supported & (height>.58)).astype(np.float32),max(.7,.55/step))
        meadow = filled & supported & (height>.36) & (density>.25)
        shrubs = meadow & (height>=.91) & (density>.61)
        kind[meadow],kind[shrubs]=2,3
        canopy[meadow]=np.clip(height[meadow]*(.53-.12*hill[meadow]*dry[meadow]),.21,.58)
        canopy[shrubs]=np.clip(height[shrubs]*.94,.84,4.7)
        confidence = np.minimum(1.,confidence+.13*(filled & supported))
    return VegetationCover(coverage,kind,canopy,confidence)


def grass_slope_report(cover, grade, step):
    grass=(cover.kind==1)|(cover.kind==2)
    report={}
    for name,lo,hi in (('level',0.,8.),('rolling',8.,24.),('steep',24.,90.)):
        selected=grass&(grade>=math.tan(math.radians(lo)))&(grade<math.tan(math.radians(hi)))
        if selected.any():
            report[name]={'area_m2':round(float(np.count_nonzero(selected))*step**2,2),
                          'mean_cover':round(float(cover.coverage[selected].mean()),3),
                          'median_canopy_m':round(float(np.median(cover.canopy_height[selected])),3)}
    return report


def ground_in_chart(chart, grid, ellipsoid):
    result=np.empty(ellipsoid.shape,dtype=np.float32)
    columns=np.arange(ellipsoid.shape[1],dtype=np.float64)+.5
    for row in range(0,ellipsoid.shape[0],128):
        rows=np.arange(row,min(row+128,ellipsoid.shape[0]),dtype=np.float64)+.5
        n,x=np.broadcast_arrays(grid.f+grid.e*rows[:,None],grid.c+grid.a*columns)
        result[row:row+len(rows)]=chart.local_height(x.ravel(),n.ravel(),
            ellipsoid[row:row+len(rows)].ravel()).reshape(x.shape)
    return result


def publish_vegetation(folder, imagery, descriptions, chart, grid, ellipsoid, cover, boundary, natural):
    folder.mkdir()
    crs=chart.outline_coordinates.target_crs
    exported_bands = (cover.coverage,cover.kind.astype(np.float32)/255.,cover.canopy_height/5.,cover.confidence)
    with rasterio.open(folder/'coverage.tif','w',driver='GTiff',crs=crs,transform=grid,
                       width=cover.kind.shape[1],height=cover.kind.shape[0],count=4,dtype='uint8',
                       compress='deflate') as output:
        for i,(band,description) in enumerate(zip(exported_bands,('coverage fraction', 'vegetation class',
            'canopy height normalized to 5 m','classification confidence')),1):
            output.write(np.rint(np.clip(band,0.,1.)*255).astype(np.uint8),i)
            output.set_band_description(i,description)
    height=ground_in_chart(chart,grid,ellipsoid)
    step=grid.a
    blocks=boundary_pages=0
    limit=min(512,max(8,int(math.sqrt((40<<20)/(4*len(imagery['assets']))))))-2
    for asset in imagery['assets']:
        tile=descriptions[asset['id']]
        x0,z0,x1,z1=(tile[key] for key in ('min_x','min_z','max_x','max_z'))
        w,h=min(limit,max(2,round((x1-x0)/step))),min(limit,max(2,round((z1-z0)/step)))
        tx,tz=(x1-x0)/w,(z1-z0)/h
        # A shared chart sample outside each image edge keeps bilinear height
        # and coverage continuous where the camera crosses neighbouring pages.
        affine=from_origin(x0-tx,-z0+tz,tx,tz)
        def warp(source, outside=0.):
            dst=np.full((h+2,w+2),outside,dtype=np.float32)
            reproject(source,dst,src_crs=crs,src_transform=grid,dst_crs=crs,dst_transform=affine,
                      resampling=Resampling.bilinear,init_dest_nodata=False)
            return dst
        clearances=[pack_clearance(warp(field,MAX_CLEARANCE_M)) for field in boundary]
        natural_page=pack_natural_ground(warp(natural))
        if any(np.any(channel < 255) for channel in clearances) or np.any(natural_page != 128):
            path=folder/f'{asset["id"]}-boundary.png'
            Image.fromarray(np.stack((*clearances,natural_page),axis=-1)).save(path,compress_level=3)
            asset['ground_boundary_path']=f'{folder.name}/{path.name}'
            boundary_pages+=1
        coverage=warp(cover.coverage)
        if float(np.max(coverage))<.10:
            continue
        terrain_y=warp(height)
        top=warp(cover.canopy_height)
        valid=np.isfinite(terrain_y)&(coverage>.04)
        # Extend into the shaded height range to keep conservative bounds for
        # the tallest instances and for interpolating roots on cover edges.
        y0=round(float(terrain_y[valid].min())-1.0,3)
        y1=round(float((terrain_y[valid]+top[valid]).max())+1.3,3)
        encoded=np.rint(np.clip((np.nan_to_num(terrain_y,nan=y0)-y0)/(y1-y0),0.,1.)*65535).astype(np.uint16)
        rgb=np.stack(((encoded>>8).astype(np.uint8),(encoded&255).astype(np.uint8),
                      np.rint(coverage*255).astype(np.uint8),
                      np.rint(np.clip(top/5.,0.,1.)*255).astype(np.uint8)),axis=-1)
        entries=[]
        for z in np.arange(z0,z1,8.):
            for x in np.arange(x0,x1,8.):
                end_x,end_z=min(x+8.,x1),min(z+8.,z1)
                ss=np.s_[int((z-z0)/tz):math.ceil((end_z-z0)/tz)+2,
                         int((x-x0)/tx):math.ceil((end_x-x0)/tx)+2]
                if np.max(coverage[ss])<.13:
                    continue
                mask=valid[ss]
                ground=terrain_y[ss][mask]
                if not ground.size:
                    continue
                low=max(y0,float(ground.min())-.23)
                high=min(y1,float((ground+top[ss][mask]).max())+.46)
                entries.append([float(x),float(z),float(end_x-x),float(end_z-z),round(low,3),round(high,3)])
        if not entries:
            continue
        path=folder/f'{asset["id"]}-plants.png'
        Image.fromarray(rgb).save(path,compress_level=3)
        asset['vegetation']={'path':f'{folder.name}/{path.name}','bounds_xz_m':[x0-tx,z0-tz,x1+tx,z1+tz],
                             'height_range_m':[y0,y1],'patches':entries}
        blocks+=len(entries)
    return {'coverage_raster':f'{folder.name}/coverage.tif','patches':blocks,'boundary_pages':boundary_pages,
            'height_source':'paired surface heights if present',
            'area_m2':{kind:round(float(np.count_nonzero(cover.kind==i))*step**2,2)
                       for i,kind in enumerate(('short_grass','tall_grass','shrubs'),1)}}
