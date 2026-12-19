"""Bake only the paved and coastal parts of the source orthophoto and material pages."""

import math

import numpy as np
from PIL import Image
import rasterio
from rasterio.enums import Resampling
from rasterio.features import rasterize
from rasterio.transform import from_origin
from rasterio.warp import reproject
from scipy.ndimage import distance_transform_edt, gaussian_filter
from shapely.geometry import box

from kaikoura_pilot_roads import pavement_and_paint
from prepare_coastal_terrain import dump
from terrain_bridge_imagery import apply_bridge_bank_textures


def shoreline(terrain, grid, land, width):
    if not np.any(land) or land.all() or not (terrain/'mean-sea-ellipsoid.tif').is_file():
        return np.zeros(land.shape,dtype=np.float32)
    with rasterio.open(terrain/'mean-sea-ellipsoid.tif') as sea:
        water = sea.read(1)
        if sea.transform!=grid.transform or water.shape!=land.shape:
            raise ValueError('The shoreline and ground use different sampling grids')
    distance=distance_transform_edt(land,sampling=grid.transform.a)
    low=np.clip((1.25-(grid.ground-water))/.9,0.,1.)
    wet = (np.clip((width-distance)/width,0.,1.)**1.5)*low*land
    return gaussian_filter(wet.astype(np.float32),.55,mode='nearest')*land


def remove_flat_vehicles(rgb, vehicles, transform):
    import cv2

    for vehicle in vehicles:
        west,south,east,north=vehicle.bounds
        c0,r0=(~transform)*(west-.38,north+.38)
        c1,r1=(~transform)*(east+.38,south-.38)
        rows=slice(max(0,math.floor(r0)),min(rgb.shape[0],math.ceil(r1)))
        cols=slice(max(0,math.floor(c0)),min(rgb.shape[1],math.ceil(c1)))
        patch=rgb[rows,cols]
        if min(patch.shape[:2])<3:
            continue
        x,n=transform*(cols.start,rows.start)
        grid=from_origin(x,n,transform.a,-transform.e)
        roof=rasterize([vehicle.buffer(.06)],out_shape=patch.shape[:2],transform=grid,dtype='uint8')
        if not np.any(roof):
            continue
        # Restore only the printed vehicle footprint. White lane paint and
        # imagery outside that footprint remain exactly on the source page.
        cleaned=cv2.inpaint(patch,roof,max(2.,.22/transform.a),cv2.INPAINT_TELEA)
        distance=distance_transform_edt(roof)*transform.a
        blend=np.clip(distance/.10,0.,1.)[...,None]
        patch[:]=np.rint(patch*(1.-blend)+cleaned*blend).astype('uint8')


def imagery_detail(output, terrain, imagery, provenance, chart, shore, roads, stations, vehicles=(),
                   bridge_corridors=(), bridge_banks=()):
    output.mkdir()
    crs=chart.outline_coordinates.target_crs
    source_extent={tile['id']:tile['coverage'] for tile in provenance['tiles']}
    shore_pages,road_pages,paint_marks,vehicle_pages=0,0,0,0
    bank_pixels=0
    for asset in imagery['assets']:
        key=asset['id']
        tile=source_extent[key]
        x0,z0,x1,z1=[tile[k] for k in ('min_x','min_z','max_x','max_z')]
        site=box(x0,-z1,x1,-z0)
        pavement=[polygon for polygon in roads if polygon.intersects(site)]
        cars=[polygon for polygon in vehicles if polygon.intersects(site)]
        shared_photo=[polygon.buffer(1.) for polygon in bridge_corridors if polygon.buffer(1.).intersects(site)]
        banks=[patch for patch in bridge_banks if patch.extent.intersects(site)]
        # Check the sparse shoreline island at a low resolution before opening
        # the potentially large source texture.
        wet=np.zeros((64,64),dtype=np.float32)
        def warp(array,which):
            reproject(shore,array,src_crs=crs,src_transform=chart.transform,dst_crs=crs,
                      dst_transform=which,resampling=Resampling.bilinear)
        warp(wet,from_origin(x0,-z0,(x1-x0)/64,(z1-z0)/64))
        if np.max(wet)<.006 and not pavement and not cars and not banks:
            continue
        with Image.open(terrain/f'{key}.png') as source:
            image=source.convert('RGB')
        dx,dz=(x1-x0)/image.width,(z1-z0)/image.height
        if not math.isclose(dx,dz,abs_tol=.0001):
            raise ValueError('Terrain image pages need square texel footprints for detail baking')
        transform=from_origin(x0,-z0,dx,dz)
        rgb=np.array(image)
        tile_wet=np.zeros(rgb.shape[:2],dtype=np.float32)
        warp(tile_wet,transform)
        bridge_mask=None
        if shared_photo:
            bridge_mask=rasterize(shared_photo,out_shape=rgb.shape[:2],transform=transform,dtype='uint8').astype(bool)
            tile_wet[bridge_mask]=0.
        affected=tile_wet>.006
        if np.any(affected):
            shore_pages+=1
            rgb[affected]=np.rint(rgb[affected]*(1.-.16*tile_wet[affected,None])).astype('uint8')
        if pavement:
            mask=rasterize(pavement,out_shape=rgb.shape[:2],transform=transform,dtype='uint8').astype(bool)
            if bridge_mask is not None:
                mask &= ~bridge_mask
            rows,cols=np.nonzero(mask)
            if len(rows):
                left,right=max(0,cols.min()-12),min(image.width,cols.max()+13)
                top,bottom=max(0,rows.min()-12),min(image.height,rows.max()+13)
                crop=np.s_[top:bottom,left:right]
                base=rgb[crop]
                patch, _,marks=pavement_and_paint(base,mask[crop],stations,
                     (x0+left*dx,z0+top*dz,x0+right*dx,z0+bottom*dz),spacing=dx)
                painted=np.asarray(patch)
                alpha=painted[...,3:4].astype(np.float32)/255.
                rgb[crop]=np.rint(base*(1.-alpha)+painted[...,:3]*alpha).astype(np.uint8)
                road_pages+=1
                paint_marks+=marks
        if cars:
            remove_flat_vehicles(rgb,cars,transform)
            vehicle_pages+=1
        bank_pixels+=apply_bridge_bank_textures(rgb,transform,site,banks)
        image=Image.fromarray(rgb)
        for label,width in (('path',image.width),('medium_path',1024),('detail_path',2048)):
            if label!='path' and width>=image.width:
                asset.pop(label,None)
                continue
            dest=output/f'{key}-{label}.png'
            ratio=width/image.width
            (image if ratio==1. else image.resize((width,round(image.height*ratio)),
                  Image.Resampling.BOX)).save(dest,compress_level=1)
            asset[label]=f'{output.name}/{dest.name}'
        # Fourth channel stores the existing surface pore fraction. Only
        # display roughness and pore fraction change in the wetted area.
        orm_path=output.parent/asset['ground_orm_path']
        with Image.open(orm_path) as file:
            orm=np.array(file)
        coverage=np.array(Image.fromarray(tile_wet).resize((orm.shape[1],orm.shape[0]),Image.Resampling.BOX))
        orm[...,1]=np.rint(orm[...,1]*(1.-.24*coverage)).astype(np.uint8)
        orm[...,3]=np.rint(orm[...,3]*(1.-.29*coverage)).astype(np.uint8)
        Image.fromarray(orm).save(orm_path)
    return {'pavement_pages':road_pages,'marking_candidates':paint_marks,'shore_pages':shore_pages,
            'vehicle_replacement_pages':vehicle_pages,
            'bridge_bank_corrected_texels':bank_pixels,
            'shore_wet_area_m2':round(float((shore>.01).sum()*chart.transform.a**2),2),
            'source':'connected shoreline mask and measured ground elevations',
            'model':'render-only damp band. Surveyed coast/terrain heights and water level are reused.'}
