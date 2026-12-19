"""Cook display-only ground material and foliage layers for any prepared terrain chart."""

from collections import defaultdict
import math

import numpy as np
from PIL import Image
import rasterio
from rasterio.enums import Resampling
from rasterio.features import rasterize
from rasterio.transform import from_origin
from rasterio.vrt import WarpedVRT
from rasterio.warp import reproject, transform_geom
from scipy.ndimage import binary_opening, distance_transform_edt, gaussian_filter

from build_terrain_region import read
from prepare_coastal_terrain import dump
from terrain_ground_albedo import shade_gain, write_albedo
from terrain_ground_boundary import clearance_fields, trim_vegetation
from terrain_natural_ground import natural_ground
from terrain_vegetation_cover import grass_slope_report, publish_vegetation, recognize_vegetation


# Surface lookups are rendering parameters. Soil temperatures, optical
# signatures and rigid-body friction still come from the authored scene.
COVER = ('soil', 'vegetation', 'rock', 'shore', 'pavement', 'concrete')
ROUGHNESS = np.array([.84, .95, .77, .73, .78, .63], dtype=np.float32)
POROSITY = np.array([.47, .85, .25, .37, .09, .20], dtype=np.float32)


def polygon_mask(footprints, crs, transform, shape, *, all_touched=True, reconstructed_only=False):
    if footprints is None:
        return np.zeros(shape, dtype=bool)
    data = read(footprints)
    if data.get('type') != 'FeatureCollection':
        raise ValueError('Expected a GeoJSON FeatureCollection of polygons')
    source_crs = data.get('crs', {}).get('properties', {}).get('name', 'EPSG:4326')
    geometries = []
    for feature in data['features']:
        if reconstructed_only:
            properties = feature.get('properties', {})
            if properties.get('class') != 'building' or properties.get('status') != 'reconstructed':
                continue
        geometry = feature.get('geometry')
        if geometry and geometry['type'] in ('Polygon', 'MultiPolygon'):
            geometries.append(transform_geom(source_crs, crs, geometry))
    if not geometries:
        return np.zeros(shape, dtype=bool)
    result = rasterize(geometries, out_shape=shape, transform=transform, all_touched=all_touched, dtype='uint8')
    return result.astype(bool)


def pavement_mask(roads, anchor, crs, transform, shape):
    result = np.zeros(shape, dtype=np.uint8)
    if roads is None:
        return result.astype(bool)
    document = read(roads)
    if document.get('type') == 'FeatureCollection':
        return polygon_mask(roads, crs, transform, shape)
    if document.get('format') != 'coastal-tiled-roads-v1':
        raise ValueError('Expected a prepared tiled pavement mask')
    for path in document['tiles']:
        metadata = roads.parent/path
        tile = read(metadata)
        if any(anchor[i] != tile['geo_anchor'][key] for i, key in
               enumerate(('lat', 'lon', 'alt', 'heading_deg'))):
            raise ValueError('Pavement mask is from a different terrain chart')
        west, north, _, _ = tile['bounds_xz_m']
        step = tile['pixel_spacing_m']
        with Image.open(metadata.with_name('roads-pavement-mask.png')) as image:
            source = np.asarray(image.convert('L'))
        reproject(source, result, src_transform=from_origin(west, -north, step, step),
                  src_crs=crs, src_nodata=0, dst_transform=transform, dst_crs=crs,
                  resampling=Resampling.max, init_dest_nodata=False)
    return result > 0


def classify_concrete(rgb, land, road, built, vegetation, grade, step):
    """Identify supported hardstand outside buildings and traffic lanes."""
    shape=land.shape
    if not np.any(built):
        return np.zeros(shape,dtype=bool),np.full(shape,np.inf,dtype=np.float32)
    building_distance=distance_transform_edt(~built,sampling=step)
    road_depth=distance_transform_edt(road,sampling=step) if np.any(road) else np.zeros(shape,dtype=np.float32)
    light=rgb.mean(axis=2)
    saturation=np.ptp(rgb,axis=2)
    concrete=land & (building_distance>.20) & (building_distance<8.5) & (road_depth<.55)
    concrete &= (grade<.24) & ~vegetation & (light>=107.) & (light<=228.) & (saturation<43)
    # A single bright pixel can be paint or a parked vehicle. Require a
    # continuous hard surface before assigning a different material.
    concrete=binary_opening(concrete,structure=np.ones((3,3),dtype=bool))
    return concrete,building_distance.astype(np.float32)


def terrain_layers(terrain, imagery, provenance, output, roads=None, footprints=None, cover=None, *,
                   detailed=False, imagery_root=None, wetness=None, albedo=None, vegetation=None,
                   reconstructed=None):
    # One common chart grid across all texture pages. Filtering once before
    # slicing makes neighbouring tile edges agree. It also caps texture memory.
    west, north, east, south = provenance['bounds_xz_m']
    step = max(.27, (east-west)/3000.) if detailed else max(.5, (east-west)/2400.)
    if provenance['ortho_source_m'] > 1.:
        step = max(step, provenance['ortho_source_m'])
    shape = (math.ceil((south-north)/step), math.ceil((east-west)/step))
    transform = from_origin(west, -north, step, step)
    labels = np.full(shape, 255, dtype=np.uint8)
    rgb = np.zeros((*shape, 3), dtype=np.uint8)
    raw_photo = np.zeros_like(rgb) if vegetation is not None else None
    descriptions = {tile['id']:tile['coverage'] for tile in provenance['tiles']}
    with rasterio.open(terrain/'terrain-ellipsoid.tif') as dem:
        crs = dem.crs
        with WarpedVRT(dem, transform=transform, width=shape[1], height=shape[0],
                       resampling=Resampling.bilinear) as view:
            height = view.read(1)
    with rasterio.open(terrain/'land-mask.tif') as mask:
        with WarpedVRT(mask, transform=transform, width=shape[1], height=shape[0],
                       resampling=Resampling.nearest) as view:
            land = view.read(1) > 0
    for asset in imagery['assets']:
        tile = descriptions[asset['id']]
        x0, z0, x1, z1 = [tile[key] for key in ('min_x', 'min_z', 'max_x', 'max_z')]
        a, b = round((z0-north)/step), round((z1-north)/step)
        c, d = round((x0-west)/step), round((x1-west)/step)
        source=imagery_root/asset['path'] if imagery_root else terrain/f'{asset["id"]}.png'
        with Image.open(source) as image:
            rgb[a:b, c:d] = np.asarray(image.convert('RGB').resize((d-c,b-a), Image.Resampling.BOX))
        if raw_photo is not None:
            original=terrain/f'{asset["id"]}.png'
            if original.is_file() and original!=source:
                with Image.open(original) as image:
                    raw_photo[a:b,c:d]=np.asarray(image.convert('RGB').resize((d-c,b-a),Image.Resampling.BOX))
            else:
                raw_photo[a:b,c:d]=rgb[a:b,c:d]
    red, green, blue = [channel.astype(np.float32)/255. for channel in np.moveaxis(rgb, -1, 0)]
    dz, dx = np.gradient(height, step)
    grade = np.hypot(dx, dz)
    green_cover = (green - .52*(red+blue) > .043) & (green > .20) & (green < .78)
    road = pavement_mask(roads, provenance['anchor'], crs, transform, shape)
    built = polygon_mask(footprints, crs, transform, shape)
    labels[land] = 0
    labels[land & green_cover & (grade < .85)] = 1
    labels[land & ~green_cover & (grade > .40)] = 2
    if not land.all():
        coast_distance = distance_transform_edt(land, sampling=step)
        labels[land & ~green_cover & (coast_distance < 9.) & (grade < .39)] = 3
    labels[land & (road | built)] = 4
    if detailed:
        concrete,building_distance=classify_concrete(rgb,land,road,built,green_cover,grade,step)
        labels[concrete]=5
    supplied_rock = None
    if cover:
        with rasterio.open(cover) as dataset:
            if not dataset.crs:
                raise ValueError('Ground cover requires a georeferenced categorical raster')
            with WarpedVRT(dataset, crs=crs, transform=transform, width=shape[1], height=shape[0],
                           resampling=Resampling.nearest, nodata=255) as view:
                supplied = view.read(1)
        if not np.all(np.isin(supplied, (*range(len(COVER)), 255))):
            raise ValueError('Ground cover must use classes 0–5 with nodata 255')
        known = land & (supplied < (len(COVER) if detailed else 5)) & ~(road|built)
        labels[known] = supplied[known]
        supplied_rock = known & (supplied==2)

    # Keep surfaces continuous at category boundaries and preserve the source
    # RGB. Packed alpha is pore fraction; the legacy value of 1 is reserved.
    valid = labels < len(COVER)
    lookup = np.minimum(labels, len(COVER)-1)
    weighted = gaussian_filter(valid.astype(np.float32), .8, mode='nearest')
    roughness=ROUGHNESS if detailed else np.array([.84,.95,.77,.73,.72,.63],dtype=np.float32)
    green = gaussian_filter(roughness[lookup]*valid, .8, mode='nearest')
    alpha = gaussian_filter(POROSITY[lookup]*valid, .8, mode='nearest')
    np.divide(green, np.maximum(weighted,.001), out=green)
    np.divide(alpha, np.maximum(weighted,.001), out=alpha)
    packed = np.empty((*shape, 4), dtype=np.uint8)
    packed[...,0], packed[...,2] = 255, 0
    packed[...,1] = np.rint(np.where(weighted>.01,green,.76)*255).astype(np.uint8)
    packed[...,3] = np.rint(np.where(weighted>.01,alpha,.22)*255).astype(np.uint8)
    if detailed:
        # Material role is carried by blue in profile 1. AO and roughness
        # remain linear. The renderer supplies zero ground metalness.
        packed[...,2]=np.rint(255*gaussian_filter((labels==5).astype(np.float32),.69,mode='nearest')).astype(np.uint8)
        if albedo is None:
            shade=.16*np.exp(-building_distance/.88)
            packed[...,0]=np.rint(255*(1.-shade*land)).astype(np.uint8)
    if wetness is not None:
        source_wet,source_grid=wetness
        damp=np.zeros(shape,dtype=np.float32)
        reproject(source_wet,damp,src_transform=source_grid,src_crs=crs,
                  dst_transform=transform,dst_crs=crs,resampling=Resampling.bilinear)
        packed[...,1]=np.rint(packed[...,1]*(1.-.24*damp)).astype(np.uint8)
        packed[...,3]=np.rint(packed[...,3]*(1.-.29*damp)).astype(np.uint8)
    vegetation_report=None
    natural_report=None
    profile=(2 if albedo is not None else 1) if detailed else 0
    if vegetation is not None:
        chart,above,known_path,exclusions=vegetation
        known_grass=None
        if known_path and known_path.is_file():
            known_grass=np.zeros(shape,dtype=np.uint8)
            with rasterio.open(known_path) as source:
                reproject(rasterio.band(source,1),known_grass,dst_transform=transform,dst_crs=crs,
                          resampling=Resampling.nearest)
            known_grass=known_grass==1
        above_chart=None
        if above is not None:
            above_chart=np.full(shape,np.nan,dtype=np.float32)
            reproject(above,above_chart,src_transform=chart.transform,src_crs=crs,src_nodata=np.nan,
                      dst_transform=transform,dst_crs=crs,dst_nodata=np.nan,resampling=Resampling.bilinear)
        pavement=((labels==4)|(labels==5)) & ~built
        hard=pavement|built|(labels==3)
        if exclusions:
            hard |= rasterize(exclusions,out_shape=shape,transform=transform,dtype='uint8').astype(bool)
        plants=recognize_vegetation(raw_photo,hard,land,grade,step,above_chart,known_grass,
                                    gradient=(dx,dz),ground=height,latitude=provenance['anchor'][0])
        walls=polygon_mask(footprints,crs,transform,shape,all_touched=False)
        modeled=polygon_mask(reconstructed,crs,transform,shape,all_touched=False,reconstructed_only=True)
        boundary=clearance_fields(walls,pavement,modeled,step)
        trim_vegetation(plants,*boundary[:2])
        natural,natural_report=natural_ground(raw_photo,labels==0,labels==2,supplied_rock,
                                              hard|~land,grade,step,plants,boundary)
        packed[...,0]=np.rint(plants.coverage*255).astype(np.uint8)
        vegetation_report=publish_vegetation(output.parent/'vegetation',imagery,descriptions,
                                             chart,transform,height,plants,boundary,natural)
        vegetation_report['height_source']='surface minus bare ground' if above is not None else 'image only'
        vegetation_report['grass_slope_classes']=grass_slope_report(plants,grade,step)
        profile=4
    output.mkdir(parents=True, exist_ok=True)
    material_side = min(512, max(8, int(math.sqrt((48<<20)/(4*len(descriptions))))))
    for asset in imagery['assets']:
        tile = descriptions[asset['id']]
        x0, z0, x1, z1 = [tile[key] for key in ('min_x', 'min_z', 'max_x', 'max_z')]
        w = min(material_side, max(2, round((x1-x0)/step)))
        h = min(material_side, max(2, round((z1-z0)/step)))
        dst = np.empty((4,h,w), dtype=np.uint8)
        reproject(np.moveaxis(packed,-1,0), dst, src_crs=crs, src_transform=transform,
                  dst_crs=crs, dst_transform=from_origin(x0,-z0,(x1-x0)/w,(z1-z0)/h),
                  resampling=Resampling.bilinear)
        path = output/f'{asset["id"]}-surface.png'
        # Preserve linear RGB independently of alpha. Pillow filters RGBA
        # using premultiplied alpha when resizing, so all filtering is above.
        Image.fromarray(np.moveaxis(dst,0,-1)).save(path)
        asset['ground_orm_path'] = f'{output.name}/{path.name}'
        if profile:
            asset['ground_material_profile']=profile
    with rasterio.open(output/'ground-cover.tif', 'w', driver='GTiff', crs=crs, transform=transform,
                       width=shape[1], height=shape[0], count=1, dtype='uint8', nodata=255,
                       compress='deflate') as dst:
        dst.write(labels,1)
    turf=rgb[labels==1]
    report = {
        'grid_m': step,
        'class_area_m2': {name: round(float(np.count_nonzero(labels==i))*step**2, 2)
                          for i,name in enumerate(COVER)},
        'classification': 'Inferred from imagery, ground gradient and shoreline; prepared pavement and footprints override.',
        'pavement_mask': bool(roads), 'building_mask': bool(footprints), 'supplied_cover': bool(cover),
        'material_profile': profile,
        'vegetation':vegetation_report,
        'natural_ground':natural_report,
        'turf_srgb8':np.rint(np.median(turf,axis=0)).astype(int).tolist() if len(turf) else None,
        'preview_only': True,
    }
    if albedo is not None:
        casters, caster_grid, excluded, release = albedo
        elevated = None
        if casters is not None:
            elevated = np.zeros(shape, dtype=np.uint8)
            reproject(casters.astype(np.uint8), elevated, src_transform=caster_grid, src_crs=crs,
                      dst_transform=transform, dst_crs=crs, resampling=Resampling.nearest)
            elevated = elevated > 0
        protected = rasterize(excluded, out_shape=shape, transform=transform, fill=0,
                              default_value=1, dtype='uint8').astype(bool) if excluded else None
        gain = shade_gain(rgb, labels, built, grade, step, elevated=elevated, protected=protected)
        paved = ((labels == 4) | (labels == 5)) & ~built
        if protected is not None:
            paved &= ~protected
        write_albedo(output.parent/'albedo', release, imagery_root, imagery, descriptions, gain,
                     paved.astype(np.uint8)*255, transform, crs)
        report['albedo'] = {'adjusted_m2': round(float(np.count_nonzero(gain>1.04))*step**2, 2),
                            'maximum_gain': round(float(gain.max()), 3),
                            'measured_caster_mask': elevated is not None and bool(elevated.any()),
                            'source_spacing_m': provenance['ortho_source_m']}
    return labels, transform, report


def write_grass(path, tufts, seed, blade_count, short=False):
    with path.open('w') as mesh:
        mesh.write('mtllib grass.mtl\nusemtl grass\n')
        index = 1
        for tuft, (x, y, z) in enumerate(tufts):
            rng = np.random.default_rng(seed+tuft)
            for blade in range(blade_count):
                angle = rng.uniform(0, math.tau)
                u, v = math.cos(angle), math.sin(angle)
                height = rng.uniform(.043,.13) if short else rng.uniform(.15,.42)
                scatter=.15 if short else .19
                root_x, root_z = x+rng.uniform(-scatter,scatter), z+rng.uniform(-scatter,scatter)
                width = rng.uniform(.004,.010) if short else rng.uniform(.010,.023)
                lean = height*rng.uniform(.25,.7)
                vertices = ((root_x-v*width,y-.04,root_z+u*width),
                            (root_x+v*width,y-.04,root_z-u*width),
                            (root_x+u*lean*.48-v*width*.5,y+height*.57,root_z+v*lean*.48+u*width*.5),
                            (root_x+u*lean*.48+v*width*.5,y+height*.57,root_z+v*lean*.48-u*width*.5),
                            (root_x+u*lean,y+height,root_z+v*lean))
                for px,py,pz in vertices:
                    mesh.write(f'v {px:.5f} {py:.5f} {pz:.5f}\n')
                mesh.write(f'f {index} {index+1} {index+2}\nf {index+2} {index+1} {index+3}\n'
                           f'f {index+2} {index+3} {index+4}\n')
                index += len(vertices)


def grass_tiles(terrain, output, labels, transform, bounds, provenance, profile, *, priority=None):
    from pyproj import Transformer
    from scipy.ndimage import map_coordinates

    density = profile.get('density_m2', .055)
    short=profile.get('short_blades',False)
    maximum_density=20. if short else 3.
    if not math.isfinite(density) or not 0 < density <= maximum_density:
        raise ValueError(f'Grass density must be positive and at most {maximum_density} tufts per square metre')
    if provenance['ortho_source_m'] > 1.:
        return [], 0
    stable_seed = profile.get('seed', 91358)
    limit = profile.get('max_tufts', 12000)
    if type(limit) is not int or not 1 <= limit <= 50000:
        raise ValueError('Grass budget must be between 1 and 50000 tufts')
    rng = np.random.default_rng(stable_seed)
    # Keep grass away from built surfaces and pavement after reprojection.
    allowed = distance_transform_edt(labels==1, sampling=transform.a) > profile.get('edge_clearance_m',.75)
    rows, cols = np.nonzero(allowed)
    visits = density*transform.a**2
    if visits*len(rows)>4_000_000:
        # Oversample a finite candidate pool on very wide charts before
        # applying the same placement priorities and final page budget.
        candidates=rng.integers(0,len(rows),size=limit*6)
        rows,cols=rows[candidates],cols[candidates]
    else:
        repeats = int(visits)+(rng.random(len(rows)) < visits%1.)
        rows, cols = np.repeat(rows,repeats), np.repeat(cols,repeats)
    x,z = transform*(cols+rng.uniform(.15,.85,len(cols)), rows+rng.uniform(.15,.85,len(rows)))
    z = -z
    west,north,east,south = bounds
    in_bounds = (x>=west)&(x<east)&(z>=north)&(z<south)
    x,z = x[in_bounds],z[in_bounds]
    if len(x)>limit:
        weights = None
        if priority is not None:
            weights = priority[rows[in_bounds],cols[in_bounds]].astype(np.float64)
            weights /= weights.sum()
        keep = np.sort(rng.choice(len(x),size=limit,replace=False,p=weights))
        x,z = x[keep],z[keep]
    latitude,longitude,altitude,_ = provenance['anchor']
    with rasterio.open(terrain/'terrain-ellipsoid.tif') as dem:
        col,row = (~dem.transform)*(x,-z)
        ellipsoid = map_coordinates(dem.read(1),[row-.5,col-.5],order=1,mode='constant',cval=np.nan)
        to_geodetic = Transformer.from_crs(dem.crs,4326,always_xy=True)
    to_cartesian = Transformer.from_crs(4979,4978,always_xy=True)
    lon,lat = to_geodetic.transform(x,-z)
    ecef = np.asarray(to_cartesian.transform(lon,lat,ellipsoid))
    origin = np.asarray(to_cartesian.transform(longitude,latitude,altitude))
    lat,lon = np.radians([latitude,longitude])
    up = np.array([np.cos(lat)*np.cos(lon),np.cos(lat)*np.sin(lon),np.sin(lat)])
    ground = up @ (ecef-origin[:,None])
    chunks = defaultdict(list)
    tile_size=profile.get('tile_size_m',64.)
    for px,py,pz in zip(x,ground,z):
        if math.isfinite(py):
            chunks[math.floor(px/tile_size),math.floor(pz/tile_size)].append((px,py,pz))
    while len(chunks)>256:
        combined = defaultdict(list)
        for (col,row), tufts in chunks.items():
            combined[col//2,row//2].extend(tufts)
        chunks = combined
    output.mkdir(parents=True, exist_ok=True)
    colour=profile.get('colour_srgb8')
    kd=[.19,.24,.085]
    if colour is not None:
        rgb=np.asarray(colour,dtype=np.float32)/255.
        kd=np.clip(np.where(rgb<=.04045,rgb/12.92,((rgb+.055)/1.055)**2.4),.035,.39)
    (output/'grass.mtl').write_text(f'newmtl grass\nKd {kd[0]:.6f} {kd[1]:.6f} {kd[2]:.6f}\n'
                                   'Pr 0.91\nPm 0\nvsim_specular 0.38\n')
    entries, count = [], 0
    for (col,row), tufts in sorted(chunks.items()):
        if len(tufts) < 3:
            continue
        prefix=profile.get('identifier','ground-verge' if short else 'ground-grass')
        identifier = f'{prefix}-x{col:+d}-z{row:+d}'
        seed = stable_seed + (col+1024)*4096 + row+1024
        high, low = output/f'{identifier}.obj',output/f'{identifier}-lod.obj'
        write_grass(high,tufts,seed,profile.get('blade_count',7 if short else 5),short)
        write_grass(low,tufts,seed,2,short)
        entries.append({'id':identifier,'path':f'{output.name}/{high.name}',
                        'lod_path':f'{output.name}/{low.name}','lod_error_m':profile.get('lod_error_m',.12)})
        count += len(tufts)
    return entries, count


def grass_verges(terrain, output, ground, turf_evidence, transform, provenance, colour):
    hard=(ground==4)|(ground==5)
    if not np.any(hard) or colour is None:
        return [],0
    adjacent=distance_transform_edt(~hard,sampling=transform.a)<9.
    turf=(ground==1) & turf_evidence & adjacent
    return grass_tiles(terrain,output,turf,transform,provenance['authoring_bounds_xz_m'],provenance,
                       {'density_m2':2.6,'max_tufts':7200,'short_blades':True,'colour_srgb8':colour})


def grass_lawns(terrain, output, ground, turf_evidence, transform, provenance, colour):
    if colour is None:
        return [], 0
    turf = (ground == 1) & turf_evidence
    hard = (ground == 4) | (ground == 5)
    priority = 1. + 38.*np.exp(-distance_transform_edt(~hard,sampling=transform.a)/13.) if hard.any() else None
    return grass_tiles(terrain, output, turf, transform, provenance['authoring_bounds_xz_m'], provenance,
                       {'density_m2':13.0, 'max_tufts':32000, 'short_blades':True,
                        'colour_srgb8':colour, 'identifier':'ground-lawn', 'tile_size_m':32.,
                        'edge_clearance_m':.38,'blade_count':9,'lod_error_m':.085},priority=priority)


def grass_clumps(terrain, output, ground, agl, transform, provenance, colour):
    if colour is None or agl is None:
        return [], 0
    allowed = (ground == 1) & np.isfinite(agl) & (agl >= .42) & (agl < 1.15)
    return grass_tiles(terrain, output, allowed, transform, provenance['authoring_bounds_xz_m'], provenance,
                       {'density_m2':2.7,'max_tufts':4200,'colour_srgb8':colour,
                        'identifier':'ground-meadow','tile_size_m':48.,'edge_clearance_m':.38,
                        'blade_count':10,'lod_error_m':.18})
