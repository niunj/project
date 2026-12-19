"""Derive editable buildings, roads and crowns from a prepared terrain and surveys."""

from collections import defaultdict, deque
from contextlib import ExitStack
from hashlib import sha256
import math

import numpy as np
from pyproj import Transformer
from shapely import contains_xy, make_valid, union_all
from shapely.geometry import box, mapping, shape
from shapely.ops import transform as project_shape
import rasterio
from rasterio.features import rasterize
from scipy.ndimage import gaussian_filter, maximum_filter, distance_transform_edt

from build_terrain_region import raster_paths, read
from kaikoura_facade import FacadeTrim, facade_atlas
from kaikoura_pilot_buildings import Chart, compile_mesh, fit_roof, roof_photo
from kaikoura_pilot_roads import PROFILE_STEP, extract_pavement, line_parts, scene_rgb
from kaikoura_pilot_trees import Crown, Mesh, palette, write_trees
from prepare_coastal_terrain import dump, mosaic
from terrain_photo_registration import OrthophotoWindow, register_roof


def projected_features(source, crs):
    doc = read(source)
    if doc.get('type') != 'FeatureCollection':
        raise ValueError(f'Expected GeoJSON features in {source}')
    source_crs = doc.get('crs', {}).get('properties', {}).get('name', 'EPSG:4326')
    project = Transformer.from_crs(source_crs, crs, always_xy=True).transform
    for feature in doc['features']:
        if feature.get('geometry'):
            geometry = make_valid(project_shape(project, shape(feature['geometry'])))
            if not geometry.is_empty:
                yield geometry, feature.get('properties', {})


def surface_height(chart, region_data, surface, data_root, use_relative):
    with ExitStack() as stack:
        source = stack.enter_context(rasterio.open(surface))
        dsms, valid = mosaic([source], [1], chart.outline_coordinates.target_crs,
                             chart.transform, chart.ground.shape)
        if use_relative:
            height = dsms[0]
        else:
            # DSM and bare-earth survey must be declared in the same vertical datum.
            # Subtract before ellipsoidal conversion to exclude the geoid from AGL.
            inputs = [stack.enter_context(rasterio.open(path))
                      for path in raster_paths(data_root, region_data['elevation'])]
            bare, bare_valid = mosaic(inputs, [1], chart.outline_coordinates.target_crs,
                                      chart.transform, chart.ground.shape)
            height = dsms[0]-bare[0]
            valid &= bare_valid
    return np.where(valid & (height >= -.8) & (height < 160.), np.maximum(0.,height), np.nan)


def surface_points(chart, height):
    rows, cols = np.indices(height.shape, dtype=np.float32)
    x, n = chart.transform*(cols+.5, rows+.5)
    return x, n


def parts(geometry, allowed):
    if geometry.geom_type in allowed:
        yield geometry
    elif hasattr(geometry, 'geoms'):
        for member in geometry.geoms:
            yield from parts(member, allowed)


def building_models(directory, terrain, provenance, chart, outlines, height, plot, options):
    directory.mkdir()
    x_grid, n_grid = surface_points(chart, height) if height is not None else (None,None)
    records, rejected, used, trim_assets = [], [], set(), []
    spacing = float(provenance['ortho_source_m'])
    photo_scene=read(terrain/'coast.vscene.json') if options.get('photo_registration') and height is not None and spacing<=.30 else None
    neighbours=[part for geometry,_ in outlines for part in parts(geometry,{'Polygon'})]
    for geometry, attrs in outlines:
        key = attrs.get(options.get('id_field', 'building_id'), sha256(geometry.wkb).hexdigest()[:16])
        for component, outline in enumerate(parts(geometry, {'Polygon'})):
            if outline.area < 13. or not plot.covers(outline.centroid):
                continue
            identity = attrs.get('terrain_id') if component == 0 else None
            identity = identity or 'building-'+sha256(f'{key}/{component}'.encode()).hexdigest()[:14]
            if identity in used:
                raise ValueError(f'Duplicate building source key {key}')
            used.add(identity)
            roof_file = directory/f'{identity}-roof.png'
            facade_file = directory/f'{identity}-facade.png'
            obj = directory/f'{identity}.obj'
            material = directory/f'{identity}.mtl'
            trim_path=directory/f'{identity}-trim.obj'
            trim=None
            try:
                registration=None
                if photo_scene is not None:
                    window=OrthophotoWindow(terrain,photo_scene,outline.buffer(2.).bounds,max(.12,spacing))
                    original=outline
                    outline,registration=register_roof(outline,window,lambda xy:chart.sample(height,*xy.T),
                                                       [other for other in neighbours if other is not original])
                if not plot.buffer(10.).covers(outline):
                    raise ValueError('outline extends past the measured chart')
                center = outline.centroid.coords[0]
                footing = chart.ground_at(*np.asarray(outline.exterior.segmentize(1.).coords).T)
                if not np.isfinite(footing).all() or np.ptp(footing)>9.:
                    raise ValueError('unusable bare-earth foundation')
                bottom = float(np.min(footing)-.22)
                if 'height_field' in options and attrs.get(options['height_field']) is not None:
                    agl = float(attrs[options['height_field']])
                    points = np.empty((0,3))
                    evidence = 'Supplied building height attribute in metres'
                    level = float(np.median(footing)+agl)
                    if not 1.8<=agl<=150.:
                        raise ValueError('building height attribute outside accepted range')
                elif height is not None:
                    interior = outline.buffer(-min(.75,max(.3,chart.transform.a*.48)))
                    if interior.is_empty:
                        raise ValueError('outline is too narrow for supported interior samples')
                    west,south,east,north=interior.bounds
                    c0,r0=(~chart.transform)*(west,north)
                    c1,r1=(~chart.transform)*(east,south)
                    rows=slice(max(0,int(r0)),min(height.shape[0],math.ceil(r1)))
                    cols=slice(max(0,int(c0)),min(height.shape[1],math.ceil(c1)))
                    x,n,above=x_grid[rows,cols],n_grid[rows,cols],height[rows,cols]
                    support = contains_xy(interior,x,n)
                    mask = support & np.isfinite(above) & (above>=1.9)
                    agl = above[mask]
                    if len(agl)<5 or len(agl)<.55*support.sum():
                        raise ValueError('insufficient raised DSM support within the mapped outline')
                    xy = np.column_stack((x[mask],n[mask]))
                    points = np.column_stack((xy,chart.ground_at(*xy.T)+agl))
                    points = points[np.isfinite(points).all(axis=1)]
                    if len(points)<5:
                        raise ValueError('invalid height samples')
                    level = float(np.median(points[:,2]))
                    evidence = 'LiDAR DSM elevations relative to the paired bare-earth DTM'
                else:
                    raise ValueError('provide a DSM or a mapped building height attribute')
                pieces = [outline]
                elevation = lambda xy: np.full(len(xy),level)
                fit = {'model':'median-supported horizontal roof','samples':len(points)}
                if len(points)>=15:
                    try:
                        fitted, fitted_height, measured = fit_roof(outline,points)
                        eaves = fitted_height(np.asarray(outline.exterior.coords))
                        if np.min(eaves)>=bottom+1.35 and np.ptp(eaves)<12.:
                            pieces,elevation,fit = fitted,fitted_height,measured
                    except ValueError:
                        pass
                uv, color = roof_photo(terrain,provenance['tiles'],outline,roof_file,max(.05,spacing))
                use=str(attrs.get('building',attrs.get('use',''))).lower()
                industrial=use in {'industrial','warehouse','retail','commercial','service'} or (
                    outline.area>=475. and level-bottom<13. and use in {'','yes','building'})
                if options.get('visual_trim', False) and len(trim_assets)<64:
                    trim=FacadeTrim()
                    trim.origin=np.array([center[0],bottom,-center[1]])
                def facade(vertices, xyz, edges):
                    ground = chart.ground_at(*np.asarray(xyz).T)-bottom
                    seed = int(identity[-8:],16)
                    return facade_atlas(facade_file,vertices,edges,ground,color,seed,trim,industrial=industrial,
                                        photo=options.get('photo_facades',{}).get(identity))
                top, triangles, walls = compile_mesh(obj,pieces,elevation,bottom,center,uv,facade)
                if trim and trim.surfaces:
                    trim.save(trim_path)
                    trim_assets.append({'id':f'{identity}-trim','path':f'{directory.name}/{trim_path.name}'})
                material.write_text(
                    f'newmtl roof\nKd 1 1 1\nPr 0.74\nPm 0\nvsim_specular 0.64\nmap_Kd {roof_file.name}\n'
                    f'newmtl facade\nKd 1 1 1\nPr 0.85\nPm 0\nvsim_specular 0.44\nmap_Kd {facade_file.name}\n'
                    'newmtl foundation\nKd 0.42 0.43 0.41\nPr 0.91\nPm 0\nvsim_specular 0.44\n',
                    encoding='utf-8')
            except (KeyError,TypeError,ValueError) as exc:
                for file in (roof_file,facade_file,obj,material):
                    file.unlink(missing_ok=True)
                rejected.append({'source_id':key,'reason':str(exc)})
                continue
            records.append({'id':identity,'building_id':key,'obj':obj.name,
                            'position_m':[center[0],bottom,-center[1]],'voxel_size_m':options['cell_m'],
                            'height_evidence':evidence,'roof':fit,'top_m':top,'triangles':triangles,
                            'facade':walls, 'photo_registration':registration})
    manifest=directory/'models.json'
    dump(manifest,{'anchor':provenance['anchor'],'objects':records,'skipped':rejected,
                  'display_trim':trim_assets,
                  'detail_provenance':'Roof colors are orthophoto samples. Walls, cladding and windows are generated.'})
    return manifest,len(records),len(rejected)


def road_features(terrain, document, chart, plot, sources, output, options):
    west,south,east,north = plot.bounds
    bounds = west-16.,-north-16.,east+16.,-south+16.
    imagery = np.asarray(scene_rgb(terrain,document,bounds,PROFILE_STEP,require_coverage=False),
                         dtype=np.float32)/255.
    patches, stations, evidence = [], [], []
    inverse = Transformer.from_crs(chart.outline_coordinates.target_crs,4326,always_xy=True).transform
    for geometry, attrs in sources:
        route = geometry.intersection(plot.buffer(2.))
        lines = [line for line in line_parts(route) if line.length>=2.]
        if not lines:
            continue
        narrow = str(attrs.get(options.get('class_field','road_name_type'),'')).lower() in {'accessway','path','track','lane'}
        polygons, measured = extract_pavement(lines,imagery,(bounds[0],-bounds[1]),narrow)
        if not polygons:
            continue
        pavement = union_all(polygons).buffer(.18).buffer(-.18).intersection(plot)
        patches.extend(parts(pavement,{'Polygon'}))
        stations.extend(measured)
        total = sum(item[3].length for item in measured)
        evidence.append({'id':attrs.get(options.get('id_field','road_id')),
                         'name':attrs.get(options.get('name_field','full_road_name')),
                         'centreline_m':round(route.length,2),'pavement_supported_m':round(total,2),
                         'both_edges_supported_m':round(sum(item[3].length for item in measured if item[4]),2),
                         'inferred_width_median_m':round(float(np.median([item[2] for item in measured])),2)})
    dump(output,{'type':'FeatureCollection','features':[
        {'type':'Feature','geometry':mapping(project_shape(inverse,polygon)),'properties':{}}
        for polygon in patches]})
    return patches,stations,evidence


def mask_geometries(geometries, grid, touched=False):
    if not geometries:
        return np.zeros(grid.ground.shape,dtype=bool)
    return rasterize(geometries,out_shape=grid.ground.shape,transform=grid.transform,
                     all_touched=touched,dtype='uint8').astype(bool)


def canopy_stands(directory, crowns, chart):
    """Publish lightweight, independently pageable foliage around the detailed trees."""
    directory.mkdir()
    palette(directory/'vegetation.mtl')
    groups=defaultdict(Mesh)
    for crown in crowns:
        x,z=crown.center
        support=float(chart.ground_at(np.array([x]),np.array([-z]))[0])
        if not np.isfinite(support):
            continue
        group=groups[(math.floor(x/100.),math.floor(z/100.))]
        seed=int.from_bytes(sha256(crown.center.tobytes()).digest()[:4],'little')
        rng=np.random.default_rng(seed)
        height=crown.height
        base=crown.lower_height
        span=height-base
        branch=np.array([x,support,z])
        group.tube(np.array([branch,branch+[0.,height*.75,0.]]),np.array([.13,.045]),'bark',sides=5)
        for cluster in range(7):
            direction=cluster*2.399963+rng.uniform(-.3,.3)
            radius=.12+(cluster%3)*.085
            reach=crown.axes@(crown.width*radius*np.array([math.cos(direction),math.sin(direction)]))
            top_fraction=1.-.098*cluster
            center=branch+[reach[0],base+span*(top_fraction-.11),reach[1]]
            root=branch+[0.,base+span*(top_fraction-.26),0.]
            group.tube(np.array([root,center]),np.array([.055,.014]),'branch',sides=4)
            spread=crown.width*rng.uniform(.10,.18)
            for lobe in range(3):
                angle=direction+lobe*math.tau/3
                arm=crown.axes@(spread*.65*np.array([math.cos(angle),math.sin(angle)]))
                inner=center+[arm[0],span*rng.uniform(-.075,.075),arm[1]]
                radii=np.array([spread[0],span*rng.uniform(.09,.145),spread[1]])
                group.foliage_spray(inner,radii,crown.axes,angle,rng,f'leaf_{(cluster+lobe)%5}')
                group.leaf(inner+[arm[0]*.55,radii[1]*.5,arm[1]*.55],
                           float(min(.28,spread.mean()*.43)),angle,.34,'leaf_1')
    assets=[]
    for (x,z),mesh in sorted(groups.items()):
        name=f'stand-{x:+d}-{z:+d}'
        path=directory/f'{name}.obj'
        mesh.save(path)
        assets.append({'id':name,'path':f'{directory.name}/{path.name}'})
    return assets


def tree_models(directory, terrain, provenance, chart, height, outlines, roads, land, plot, options,
                vegetation_fraction=None):
    x,z0 = surface_points(chart,height)
    if vegetation_fraction is None:
        rgb = np.asarray(scene_rgb(terrain,read(terrain/'coast.vscene.json'),
                              (chart.transform.c,-chart.transform.f,
                               chart.transform.c+chart.ground.shape[1]*chart.transform.a,
                               -chart.transform.f+chart.ground.shape[0]*chart.transform.a),
                              chart.transform.a,require_coverage=False),dtype=np.float32)/255.
        red,green,blue=np.moveaxis(rgb,-1,0)
        chromatic=(green>red*1.025)&(green>blue*1.06)&(green-.5*(red+blue)>.017)
        vegetation_fraction=gaussian_filter(chromatic.astype(np.float32),max(.7,1.4/chart.transform.a))
    vegetation=vegetation_fraction>.52
    clear = ~mask_geometries([item.buffer(2.) for item in (*outlines,*roads)],chart)
    padding = distance_transform_edt(land,sampling=chart.transform.a)>1.8
    observed = clear & padding & np.isfinite(height) & (height>2.8) & (height<35.) & vegetation
    observed &= contains_xy(plot.buffer(-2.),x,z0)
    field = gaussian_filter(np.where(observed,height,0.),max(.65,.75/chart.transform.a))
    window = max(3,2*round(2.25/chart.transform.a)+1)
    peaks = np.argwhere((maximum_filter(field,size=window)==field)&(field>1.9)&observed)
    # Distribute a finite tree budget among terrain sectors before picking the
    # next tallest supported crown within each sector.
    grids=defaultdict(deque)
    for r,c in sorted(peaks,key=lambda p:(-float(field[tuple(p)]),int(p[0]),int(p[1]))):
        grids[(math.floor(x[r,c]/50.),math.floor(z0[r,c]/50.))].append((r,c))
    chosen=[]
    total=options['max_trees']+options.get('stand_crowns',0)
    while grids and len(chosen)<total:
        for key in list(grids):
            chosen.append(grids[key].popleft())
            if not grids[key]:
                del grids[key]
            if len(chosen)==total:
                break
    crowns=[]
    radius_px = max(3,math.ceil(5./chart.transform.a))
    for r,c in chosen:
        rr = slice(max(0,r-radius_px),r+radius_px+1)
        cc = slice(max(0,c-radius_px),c+radius_px+1)
        origin = np.array([x[r,c],-z0[r,c]])
        local_x,local_z=x[rr,cc]-origin[0],-z0[rr,cc]-origin[1]
        use = observed[rr,cc] & (np.hypot(local_x,local_z)<=5.) & (height[rr,cc]>.45*height[r,c])
        if use.sum()<5:
            continue
        coordinates=np.column_stack((local_x[use],local_z[use]))
        heights=height[rr,cc][use]
        axes=np.linalg.eigh(np.cov(coordinates.T))[1]
        spread=np.clip(np.ptp(np.quantile(coordinates@axes,[.08,.92],axis=0),axis=0)+chart.transform.a,2.5,10.)
        top=float(np.percentile(heights,94))
        bottom=max(.8,min(top*.56,float(np.percentile(heights,20))*.7))
        center=np.clip(np.median(coordinates,axis=0),-1.,1.)
        samples=np.column_stack((coordinates[:,0],heights,coordinates[:,1]))
        crowns.append(Crown(origin,center,axes,spread,top,bottom,
                      {'top_agl_m':round(top,2),'crown_width_m':np.round(spread,2).tolist(),
                       'crown_base_agl_m':round(bottom,2),'DSM_pixels':int(use.sum())},samples))
    manifest=directory/'models.json'
    directory.mkdir()
    individual = crowns[:options['max_trees']]
    stand_crowns = crowns[options['max_trees']:]
    with rasterio.open(terrain/'terrain-ellipsoid.tif') as ground:
        models,observations=write_trees(directory,individual,ground,provenance['anchor'][2],None,
                                      compact=True) if individual else ([],[])
    dump(manifest,{'anchor':provenance['anchor'],'objects':models,'observations':observations,
                  'detail_provenance':'DSM canopy height and orthophoto support guide placement. Trunks, branches and leaves are generated.'})
    stands = directory/'stands-display.json'
    if stand_crowns:
        assets=canopy_stands(directory/'stands',stand_crowns,chart)
        dump(stands,{'format':'vsgraysim-display-assets-v1','anchor':provenance['anchor'],'assets':assets})
    return manifest,len(individual),stands if stand_crowns else None,len(stand_crowns)
