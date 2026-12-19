"""Estimate display water reflectance from chart-aligned orthophoto samples."""

import argparse
from pathlib import Path

import numpy as np
from PIL import Image
import rasterio
from rasterio.enums import Resampling
from rasterio.features import rasterize
from rasterio.transform import from_origin
from rasterio.warp import reproject
from scipy.ndimage import distance_transform_edt, gaussian_filter

from build_terrain_region import read
from kaikoura_pilot_roads import scene_rgb
from prepare_coastal_terrain import dump
from terrain_osm_features import read_osm


GRID = 64
SAMPLE_GRID = 512


def sample_water_appearance(terrain, provenance, water_features, output, river_display_gain=None):
    if river_display_gain is not None:
        river_display_gain=np.asarray(river_display_gain,dtype=np.float32)
        if river_display_gain.shape!=(3,) or not np.isfinite(river_display_gain).all() or np.any(
                (river_display_gain<.1)|(river_display_gain>1.2)):
            raise ValueError('River display gain requires three finite RGB values between 0.1 and 1.2')
    reflectance_range=.24 if river_display_gain is not None else .08
    bounds=provenance['bounds_xz_m']
    west,north,east,south=bounds
    step=(east-west)/SAMPLE_GRID
    if not np.isclose(south-north,east-west):
        raise ValueError('Water appearance requires a square local Earth chart')
    transform=from_origin(west,-north,step,step)
    with rasterio.open(terrain/'land-mask.tif') as source:
        managed=np.full((SAMPLE_GRID,SAMPLE_GRID),255,dtype='uint8')
        reproject(source.read(1),managed,src_transform=source.transform,src_crs=source.crs,
                  dst_transform=transform,dst_crs=source.crs,dst_nodata=255,resampling=Resampling.nearest)
    sea=managed==0
    if not np.any(sea) or np.all(sea):
        return None
    distance=distance_transform_edt(sea)*step
    source_image=np.asarray(scene_rgb(terrain,read(terrain/'coast.vscene.json'),bounds,step,require_coverage=False))
    rgb=source_image.astype(np.float32)/255.
    # Ignore filled sea, uncovered tiles, and bright foam/glint. At the
    # shore keep enough distance from the terrain mask to avoid land pixels.
    filled=np.max(np.abs(source_image.astype(np.int16)-[66,97,112]),axis=2)<=3
    valid=sea & (distance>=max(2.,2*step)) & ~filled & (rgb.mean(axis=2)>.06) & (rgb.max(axis=2)<.61)
    channels=np.where(rgb<=.04045,rgb/12.92,((rgb+.055)/1.055)**2.4)
    waterways=[geom for geom,attributes in water_features
               if attributes.get('water') in {'river','canal','stream','estuary','riverbank'} or
               attributes.get('waterway') in {'river','canal','riverbank'}]
    river=rasterize(waterways,out_shape=sea.shape,transform=transform,dtype='uint8').astype(bool) if waterways else np.zeros_like(sea)
    result=np.zeros((*sea.shape,4),dtype=np.float32)
    diagnostics={}

    def add_zone(name, area, sample_range, priority, display_gain=.18):
        candidates=area & sample_range & valid
        if np.count_nonzero(candidates)<32:
            return
        color=np.median(channels[candidates],axis=0)
        # Orthophotos have unknown exposure, specular fraction and turbidity.
        # Use a conservative display scale in linear light, not optical coefficients.
        sigma=max(1.,12./step)
        source_support=gaussian_filter(candidates.astype(np.float32),sigma)
        bounds=np.quantile(channels[candidates],[.08,.92],axis=0)
        clipped=np.clip(channels,bounds[0],bounds[1])*candidates[...,None]
        filtered=gaussian_filter(clipped,(sigma,sigma,0))
        measured=(filtered+color*.12)/(source_support[...,None]+.12)
        maximum=.065 if np.isscalar(display_gain) else .22
        reflectance=np.clip(measured*display_gain,.004,maximum)/reflectance_range
        local=gaussian_filter(area.astype(np.float32),max(1.,5./step))
        coverage=local*priority
        result[...,:3]=result[...,:3]*(1.-coverage[...,None])+reflectance*coverage[...,None]
        result[...,3]=result[...,3]*(1.-coverage)+coverage
        diagnostics[name]={'sample_count':int(candidates.sum()),
                           'orthophoto_srgb8':np.rint(np.median(source_image[candidates],axis=0)).astype(int).tolist(),
                           'estimated_reflectance_rgb':np.round(np.clip(color*display_gain,.004,maximum),5).tolist()}

    # The nearshore profile is continuous around reefs and bays. It also
    # stays local when the orthophoto ends shortly beyond the shore.
    support=distance_transform_edt(~valid)*step if np.any(valid) else np.full(sea.shape,np.inf)
    confidence=np.clip(1.-support/70.,0.,1.)
    add_zone('coastal',sea & ~river, distance>=24., .79*confidence)
    add_zone('nearshore',sea & ~river & (distance<40.), distance<28., .88*confidence)
    add_zone('river_estuary',sea & river,np.ones_like(sea),.97*confidence,
             display_gain=river_display_gain if river_display_gain is not None else .18)
    if not diagnostics:
        return None
    edge=np.minimum(np.arange(SAMPLE_GRID),np.arange(SAMPLE_GRID)[::-1])
    fade=np.minimum(edge[:,None],edge[None,:])*step/max(10.,3*(east-west)/GRID)
    result*=np.clip(fade,0.,1.)[...,None]
    pixels=np.stack([np.asarray(Image.fromarray(channel.copy()).resize((GRID,GRID),Image.Resampling.BOX))
                     for channel in np.moveaxis(result,-1,0)],axis=-1)
    pixels[[0,-1],:]=0.
    pixels[:,[0,-1]]=0.
    bytes_=np.rint(np.clip(pixels,0.,1.)*255).astype(np.uint32)
    packed=bytes_ @ np.array([1,256,65536,16777216],dtype=np.uint32)
    dump(output,{'format':'vsgraysim-water-appearance-v1','grid_size':GRID,'bounds_xz_m':bounds,
                 'reflectance_range':reflectance_range,
                 'anchor':provenance['anchor'],'estimation':'orthophoto display reflectance, no water-quality measurement',
                 'samples':diagnostics,'rgba8':packed.ravel().tolist()})
    return diagnostics


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('terrain',type=Path,help='Prepared terrain folder with original image pages')
    parser.add_argument('output',type=Path)
    parser.add_argument('--osm',type=Path)
    parser.add_argument('--river-display-gain',type=float,nargs=3)
    args=parser.parse_args()
    if args.osm:
        with rasterio.open(args.terrain/'land-mask.tif') as chart:
            waterways=read_osm(args.osm,chart.crs)['water']
    else:
        waterways=[]
    if sample_water_appearance(args.terrain,read(args.terrain/'provenance.json'),waterways,args.output,
                               args.river_display_gain) is None:
        parser.error('insufficient supported water imagery')
