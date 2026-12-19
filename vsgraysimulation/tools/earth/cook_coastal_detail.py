#!/usr/bin/env python3
"""Prepare source-aligned road materials and separately baked coastal objects."""

import argparse
from copy import deepcopy
import json
import math
import os
from pathlib import Path
import re

import numpy as np
from PIL import Image
import rasterio
from scipy.ndimage import map_coordinates


def read(path):
    return json.loads(path.read_text(encoding='utf-8'))


def write(path, value):
    path.write_text(json.dumps(value, indent=2, ensure_ascii=False, allow_nan=False)+'\n', encoding='utf-8')


def relative(path, folder):
    return os.path.relpath(path.resolve(strict=True), folder)


def srgb_to_linear(rgb):
    rgb = np.asarray(rgb, dtype=np.float32)/255.
    return np.where(rgb <= .04045, rgb/12.92, ((rgb+.055)/1.055)**2.4)


def linear_to_srgb(rgb):
    pixels = np.where(rgb <= .0031308, rgb*12.92, 1.055*rgb**(1./2.4)-.055)
    return np.rint(255*np.clip(pixels, 0, 1)).astype(np.uint8)


def raster_box(bounds, rect, step):
    left, north = bounds[:2]
    values = [(rect[0]-left)/step, (rect[1]-north)/step, (rect[2]-left)/step, (rect[3]-north)/step]
    rounded = tuple(round(v) for v in values)
    if max(abs(v-n) for v, n in zip(values, rounded)) > 1.e-5:
        raise ValueError('road and terrain imagery are not aligned to the same pixel grid')
    return rounded


def road_materials(base, road_path, output, terrain, anchor):
    road = read(road_path)
    if road['format'] != 'coastal-road-pilot-v1' or road['geo_anchor'] != anchor:
        raise ValueError('road overlay uses a different chart than the terrain scene')
    bounds = road['bounds_xz_m']
    step = road['pixel_spacing_m']
    road_dir = road_path.parent
    overlay = Image.open(road_dir/'roads-overlay.png').convert('RGBA')
    pavement = Image.open(road_dir/'roads-pavement-mask.png').convert('L')
    markings = Image.open(road_dir/'roads-observed-paint-mask.png').convert('L')
    expected = (round((bounds[2]-bounds[0])/step), round((bounds[3]-bounds[1])/step))
    if any(image.size != expected for image in (overlay, pavement, markings)):
        raise ValueError('road overlay and mask dimensions do not match their chart extent')

    imagery = read(base/'imagery.json')
    originals = {asset['id']: base/asset['path'] for asset in imagery['assets']}
    maps, assets = {}, []
    for item in terrain['tiles']:
        name = item['id']
        coverage = item['coverage']
        tile = [coverage[k] for k in ('min_x','min_z','max_x','max_z')]
        overlap = [max(bounds[0], tile[0]),max(bounds[1], tile[1]),
                   min(bounds[2], tile[2]),min(bounds[3], tile[3])]
        if overlap[0] >= overlap[2] or overlap[1] >= overlap[3]:
            continue
        region = raster_box(bounds, overlap, step)
        patch = overlay.crop(region)
        if not patch.getchannel('A').getbbox():
            continue
        rgb = Image.open(originals[name]).convert('RGB')
        expected_tile = (round((tile[2]-tile[0])/step),round((tile[3]-tile[1])/step))
        if rgb.size != expected_tile:
            raise ValueError(f'{name} uses an incompatible terrain texel size')
        target = raster_box(tile, overlap, step)
        color = np.asarray(rgb.crop(target)).copy()
        paint = np.asarray(patch)
        painted = paint[...,3] > 0
        alpha = paint[...,3][painted,None].astype(np.float32)/255.
        color[painted] = linear_to_srgb(srgb_to_linear(color[painted])*(1.-alpha)+
                                      srgb_to_linear(paint[...,:3][painted])*alpha)
        rgb.paste(Image.fromarray(color), target)
        rgb.save(output/f'{name}-road.png', compress_level=3)

        fields = []
        for source in (pavement,markings):
            mask = Image.new('L', rgb.size)
            mask.paste(source.crop(region),target)
            fields.append(np.asarray(mask.resize((1024,1024),Image.Resampling.BOX),dtype=np.float32)/255.)
        # Linear AO, perceptual roughness and metalness. Markings are sampled
        # from the ortho and asphalt stays rough at grazing angles.
        road_fraction, paint_fraction = fields
        roughness = .86-.095*road_fraction-.14*np.minimum(road_fraction,paint_fraction)
        orm = np.empty((1024,1024,3),np.uint8)
        orm[...,0], orm[...,1], orm[...,2] = 255,np.rint(roughness*255),0
        Image.fromarray(orm).save(output/f'{name}-road-orm.png')
        assets.append({'id': name,'path': f'{name}-road.png','orm_path': f'{name}-road-orm.png'})

        # The authored scene can open with the same road colors through its
        # normal Earth map loader, using the original authoritative DEM.
        proxy_path = base/f'{name}-proxy.tif'
        with rasterio.open(proxy_path) as proxy:
            profile = proxy.profile
        proxy_rgb = np.asarray(rgb.resize((profile['width'],profile['height']),Image.Resampling.BOX))
        proxy_image = output/f'{name}-road.tif'
        with rasterio.open(proxy_image, 'w', **profile) as target:
            target.write(proxy_rgb.transpose(2,0,1))
        document = read(base/f'{name}.map.json')
        for layer in document['layers']:
            layer['uri'] = proxy_image.name if layer['type']=='GDALImage' else relative(base/layer['uri'],output)
        map_path = output/f'{name}-road.map.json'
        write(map_path,document)
        maps[name] = map_path.name
    if not assets:
        raise ValueError('observed roads do not intersect any terrain imagery pages')
    write(output/'road-materials.json', {'format':'vsgraysim-terrain-imagery-v1',
        'anchor':imagery['anchor'],'assets':assets})
    return maps


def model_objects(manifests, output):
    objects, bindings, display = {}, [], []
    for path in manifests:
        for record in read(path)['objects']:
            name = record['id']
            if not re.fullmatch(r'[a-zA-Z0-9._-]{1,127}',name) or name in objects:
                raise ValueError(f'invalid or duplicate coastal object ID {name}')
            source = {'type':'mesh','path':relative(path.parent/record['obj'],output),
                      'voxel_size_m':record['voxel_size_m'],'surface_detail':'source_clipped',
                      'fill_interior':record.get('fill_interior',True),'import_workers':1}
            instance = {'id':name,'role':'structure','position_m':record['position_m'],'source':source,
                        'physics':{'motion':'static','fracture':False,'support':'all'},
                        'material':{'color_rgba':[1,1,1,1]},'native_voxel_surface':True}
            if record.get('facade',{}).get('photographed_walls'):
                source['source_atlas_tile_texels']=24
                instance['visual_voxel_subdivision']=2
            if 'building_id' in record or record.get('visual_surface_texels'):
                # Preserve the source wall and roof texture inside each
                # display voxel. Keep the original occupied cells for physics.
                instance.update(visual_surface_texels=True,visual_surface_fine_texels=record.get('fine_surface',True))
            if 'rotation_deg' in record:
                instance['rotation_deg'] = record['rotation_deg']
            if wind := record.get('foliage_wind'):
                instance['foliage_wind'] = wind
                fields = [*wind['pivot_m'],wind.get('sway_deg',4.),wind.get('flutter_hz',1.2)]
                bindings.append(name+' '+' '.join(format(v,'.12g') for v in fields))
            if 'display_obj' in record:
                item = {'id':name,'path':relative(path.parent/record['display_obj'],output),
                        'replace_surface':True}
                if 'display_lod_obj' in record:
                    item['lod_path'] = relative(path.parent/record['display_lod_obj'],output)
                    item['lod_error_m'] = record.get('display_lod_error_m',.12)
                display.append(item)
            objects[name] = instance
    return list(objects.values()),bindings,display


def imagery_tiers(base, output):
    source = read(base/'imagery.json')
    road_file = output/'road-materials.json'
    roads = {entry['id']:entry for entry in read(road_file)['assets']} if road_file.exists() else {}
    preview_dir = output/'imagery-medium'
    preview_dir.mkdir(exist_ok=True)
    tiles, road_overview = [], []
    for entry in source['assets']:
        identifier = entry['id']
        road = roads.get(identifier)
        high = output/road['path'] if road else base/entry['path']
        medium = preview_dir/f'{identifier}.png'
        with Image.open(high) as image:
            image.convert('RGB').resize((1000,1000),Image.Resampling.BOX).save(medium,compress_level=3)
        tiles.append(dict(entry,path=relative(high,output),medium_path=relative(medium,output)))
        if road:
            low = preview_dir/f'{identifier}-overview.png'
            with rasterio.open(output/f'{identifier}-road.tif') as raster:
                Image.fromarray(raster.read().transpose(1,2,0)).save(low)
            road_overview.append(dict(road,path=relative(low,output)))
    write(output/'terrain-imagery-tiers.json',dict(source,assets=tiles))
    if road_overview:
        write(output/'road-overview-materials.json',dict(source,assets=road_overview))


def drive_route(base, destination, start, end, seconds, fps, eye_height):
    anchor = read(base/'provenance.json')['anchor']
    with rasterio.open(base/'terrain-ellipsoid.tif') as dem:
        heights = dem.read(1,masked=True).filled(np.nan)
        inverse = ~dem.transform
    east, south = np.asarray(end)-start
    length = math.hypot(east,south)
    if length < 1. or eye_height <= 0. or int(seconds*fps) < 2:
        raise ValueError('invalid driver route length, duration or eye height')
    direction = np.array([east,south])/length
    # A left-hand lane and a small glance toward the houses along the road.
    left = np.array([direction[1],-direction[0]])
    towards_houses = -left
    count = int(seconds*fps)
    along = np.linspace(0.,length,count,endpoint=False)
    xz = np.asarray(start)+along[:,None]*direction+1.7*left
    column,row = inverse*(xz[:,0],-xz[:,1])
    height = map_coordinates(heights,[row-.5,column-.5],order=1,cval=np.nan)-anchor[2]+eye_height
    if not np.isfinite(height).all():
        raise ValueError('driver path leaves the measured terrain')
    yaw = np.radians(4.+24.*np.sin(np.pi*along/length)**4)
    ahead = np.cos(yaw[:,None])*direction+np.sin(yaw[:,None])*towards_houses
    target = xz+38.*ahead
    values = np.column_stack((np.arange(count)/fps,xz[:,0],height,xz[:,1],target[:,0],height-.95,target[:,1]))
    np.savetxt(destination,values,fmt='%.8f',header='seconds eye_x eye_y eye_z target_x target_y target_z')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--coast',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--roads',type=Path)
    parser.add_argument('--models',type=Path,nargs='*',default=[])
    parser.add_argument('--imagery-tiers',action='store_true',help='Write lazy terrain texture sources and a road overview manifest.')
    parser.add_argument('--display-manifest',type=Path,action='append',default=[],
                        help='Append independently authored display-only assets.')
    parser.add_argument('--drive',type=float,nargs=4,metavar=('START_X','START_Z','END_X','END_Z'))
    parser.add_argument('--drive-seconds',type=float,default=10.)
    parser.add_argument('--drive-fps',type=int,default=30)
    parser.add_argument('--eye-height',type=float,default=1.65)
    args = parser.parse_args()
    output,base = args.output.resolve(),args.coast.resolve(strict=True)
    output.mkdir(parents=True,exist_ok=True)
    if output == base:
        parser.error('choose a separate output directory for the derived scene')
    if args.drive:
        drive_route(base,output/'driver.route',args.drive[:2],args.drive[2:],
                    args.drive_seconds,args.drive_fps,args.eye_height)
    if not args.roads and not args.models:
        if not args.drive:
            parser.error('specify at least roads, models, or a driver route')
        return
    original = read(base/'coast.vscene.json')
    terrain = read(base/'provenance.json')
    maps = {}
    if args.roads:
        roads = read(args.roads)
        if roads['format']=='coastal-tiled-roads-v1':
            combined = None
            for tile in roads['tiles']:
                tile_maps = road_materials(base,args.roads.parent/tile,output,terrain,original['geo_anchor'])
                if maps.keys() & tile_maps.keys():
                    raise ValueError('tiled roads claim the same terrain page twice')
                maps.update(tile_maps)
                manifest = read(output/'road-materials.json')
                if combined is None:
                    combined = manifest
                else:
                    combined['assets'].extend(manifest['assets'])
            if combined is None:
                raise ValueError('tiled roads contain no material pages')
            write(output/'road-materials.json',combined)
        else:
            maps = road_materials(base,args.roads,output,terrain,original['geo_anchor'])
    objects,foliage,display = model_objects(args.models,output)
    for path in args.display_manifest:
        manifest=read(path)
        if manifest['format']!='vsgraysim-display-assets-v1' or (
                'anchor' in manifest and manifest['anchor']!=terrain['anchor']):
            raise ValueError(f'incompatible coastal display manifest {path}')
        for entry in manifest['assets']:
            asset = dict(entry,path=relative(path.parent/entry['path'],output))
            if 'lod_path' in asset:
                asset['lod_path'] = relative(path.parent/asset['lod_path'],output)
            display.append(asset)
    if display:
        write(output/'display-assets.json',{'format':'vsgraysim-display-assets-v1',
            'anchor':terrain['anchor'],'assets':display})
    if args.imagery_tiers:
        imagery_tiers(base,output)

    coast = deepcopy(original)
    for item in coast['objects']:
        source = item['source']
        source['map'] = maps.get(item['id']) or relative(base/source['map'],output)
        if 'sea_surface_mask' in source:
            mask = source['sea_surface_mask']
            mask['map'] = relative(base/mask['map'],output)
    reference = coast['ocean']['reference_surface']
    reference['map'] = relative(base/reference['map'],output)
    coast['objects'].extend(objects)
    if len(coast['objects'])>256:
        raise ValueError('the authored coastal scene exceeds the existing 256-object budget')
    write(output/'coast-detail.vscene.json',coast)
    if objects:
        calm = {key:original[key] for key in ('format','fixed_step_seconds','geo_anchor','utc_origin','loading')}
        calm['weather'] = {'initial':{'preset':'clear','wind_speed_mps':0.}}
        calm['objects'] = objects
        write(output/'coast-detail-objects.vscene.json',calm)
    if foliage:
        (output/'foliage.bindings').write_text('native-foliage-bindings-v1\n'+'\n'.join(foliage)+'\n',encoding='utf-8')
    write(output/'coast-detail-sources.json',{'road_manifest':str(args.roads.resolve()) if args.roads else None,
        'model_manifests':[str(path.resolve()) for path in args.models],
        'terrain_manifest':str(base/'provenance.json'),'derived_terrain_material_pages':len(maps),
        'new_model_instances':len(objects),'wind_driven_parts':len(foliage),'terrain_occupancy_m':terrain['occupancy_cell_m']})


if __name__ == '__main__':
    main()
