"""Join a surveyed shore to its geodetic display context at metre-scale sampling."""

from contextlib import ExitStack
from pathlib import Path
import math
import os
import shutil

import numpy as np
import rasterio
from rasterio.enums import Resampling
from rasterio.transform import from_origin
from rasterio.warp import reproject, transform_bounds
from scipy.ndimage import binary_propagation, distance_transform_edt

from build_coastal_earth_context import coarse_tile, smoothstep, tile_range, write_tile
from build_terrain_region import read
from kaikoura_pilot_buildings import digest
from prepare_coastal_terrain import dump, mosaic


def join_context(terrain_map, output, chart, survey_path, geoid_path, shore, *, radius, max_level):
    if not 600.<=radius<=4500. or not 14<=max_level<=17:
        raise ValueError('Context radius or maximum level is outside the detail budget')
    document=read(terrain_map)
    old_dem=terrain_map.parent/Path(document['dem']['uri'].split('/{z}',1)[0])
    old_rgb=terrain_map.parent/Path(document['imagery']['uri'].split('/{z}',1)[0])
    if not old_dem.is_dir() or not old_rgb.is_dir():
        raise ValueError('Context terrain needs a published local geodetic catalog')
    output.mkdir()
    dem_root=output/'dem'
    dem_root.mkdir()
    (output/'rgb').symlink_to(os.path.relpath(old_rgb.resolve(),output),target_is_directory=True)
    previous=int(document['dem']['max_level'])
    first=max(12,min(previous,13))
    for src in old_dem.iterdir():
        if not src.name.isdecimal():
            continue
        dst=dem_root/src.name
        if int(src.name)>=first:
            shutil.copytree(src,dst,symlinks=True)
        else:
            dst.symlink_to(os.path.relpath(src.resolve(),dem_root),target_is_directory=True)
    # Reproject the measured DEM into a chart with one consistent land/water
    # mask. Missing cells connected to the sea support the visual water cut.
    crs=chart.outline_coordinates.target_crs
    samples=math.ceil(2*radius/4.)
    step=2*radius/samples
    transform=from_origin(-radius,radius,step,step)
    with ExitStack() as stack:
        survey=stack.enter_context(rasterio.open(survey_path))
        geoid=stack.enter_context(rasterio.open(geoid_path))
        bare,valid=mosaic([survey],[1],crs,transform,(samples,samples))
        offset,covered=mosaic([geoid],[1],crs,transform,(samples,samples))
    water_candidate=~valid|(bare[0]<=shore['water_cut_m'])
    border=np.zeros(valid.shape,dtype=bool)
    border[[0,-1],:]=water_candidate[[0,-1],:]
    border[:,[0,-1]]=water_candidate[:,[0,-1]]
    ocean=binary_propagation(border,mask=water_candidate)
    if not np.any(valid & ~ocean) or not np.any(ocean):
        raise ValueError('Surveyed context requires a coastal chart')
    distance=distance_transform_edt(ocean,sampling=step)
    wet_depth=np.clip(.25+distance*.12,.35,16.)
    vertical=(offset[0]+np.where(ocean,shore['sea_level_m']-wet_depth,bare[0])).astype(np.float32)
    axis=-radius+(np.arange(samples)+.5)*step
    edge=np.minimum(radius-abs(axis[:,None]),radius-abs(axis[None,:]))
    weight=smoothstep(edge/min(radius*.24,620.))
    weight=np.where(covered & (valid | ocean),weight,0.).astype(np.float32)
    bounds=transform_bounds(crs,'EPSG:4326',-radius,-radius,radius,radius)
    written={}
    for level in range(first,max_level+1):
        span=180/(1<<level)
        x0,x1,y0,y1=tile_range(bounds,level)
        spacing=span/32
        count=0
        for x in range(x0,x1):
            for y in range(y0,y1):
                west,north=-180+x*span,90-y*span
                destination=from_origin(west-spacing/2,north+spacing/2,spacing,spacing)
                result,blend=np.zeros((2,33,33),dtype=np.float32)
                for layer,data in ((result,vertical),(blend,weight)):
                    reproject(data,layer,src_crs=crs,src_transform=transform,dst_crs='EPSG:4326',
                              dst_transform=destination,resampling=Resampling.bilinear)
                if not np.any(blend>.0001):
                    continue
                coarse=coarse_tile(old_dem,level,x,y,1,33,max_parent_level=previous)[0]
                pixels=(coarse*(1.-blend)+result*blend).astype(np.float32)
                write_tile(dem_root,level,x,y,pixels[None],destination)
                count+=1
        written[str(level)]=count
    document['dem']['uri']='dem/{z}/{x}/{-y}.tif'
    document['imagery']['uri']='rgb/{z}/{x}/{-y}.tif'
    document['dem']['max_level']=max_level
    document['earth']['max_lod']=max_level
    provenance=document['earth']['data_provenance']
    if 'surveys' in provenance:
        provenance['surveys']=[os.path.relpath((terrain_map.parent/path).resolve(),output)
                               for path in provenance['surveys']]
    provenance['surveyed_coastal_transition']='transition.json'
    dump(output/'earth.map.json',document)
    report={'original':os.path.relpath(terrain_map,output),'survey':os.path.relpath(survey_path,output),
            'survey_sha256':digest(survey_path),'geoid':os.path.relpath(geoid_path,output),
            'local_display_sampling_m':step,'levels':written,
            'model':'LiDAR coastal support. Water cut is a render-only continuation under the authored mean sea surface.'}
    dump(output/'transition.json',report)
    return report
