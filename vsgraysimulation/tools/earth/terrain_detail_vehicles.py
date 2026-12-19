"""Recognize likely parked vehicle footprints and publish visual instances."""

import math
from dataclasses import dataclass
from functools import lru_cache

import numpy as np
from affine import Affine
from PIL import Image
from rasterio.features import geometry_mask
from shapely import union_all
from shapely.geometry import Polygon, box

from build_terrain_region import read
from kaikoura_pilot_roads import scene_rgb
from terrain_detail_features import mask_geometries
from terrain_feature_recognition import pixel_polygons
from terrain_photo_registration import OrthophotoWindow
from terrain_vehicle_model import write_car
from terrain_street_appearance import place_vehicle_asset


@dataclass
class Car:
    score: float
    center: np.ndarray
    direction: np.ndarray
    length: float
    width: float
    height: float
    ground: float
    color: np.ndarray
    box: Polygon
    photo: np.ndarray | None = None
    slope: tuple[float,float] = (0.,0.)


def box_dimensions(rectangle):
    points = np.asarray(rectangle.exterior.coords)[:4,:2]
    edges = np.roll(points,-1,axis=0)-points
    sizes = np.linalg.norm(edges,axis=1)
    length,width = float(max(sizes)),float(min(sizes))
    return points.mean(axis=0),edges[int(np.argmax(sizes))]/max(length,.001),length,width


def register_car(car, chart, photo):
    dx,dn=car.direction
    cross=np.array([dn,-dx])
    # The wheel centres use the same coordinates as the mesh generator.
    wheels=np.array([(x*car.length,z*car.width) for x in (-.305,.303) for z in (-.448,.448)])
    wheel_xy=car.center+wheels[:,:1]*car.direction+wheels[:,1:]*cross
    support=chart.ground_at(*wheel_xy.T)
    if np.isfinite(support).all():
        plane=np.linalg.lstsq(np.column_stack((np.ones(4),wheels)),support,rcond=None)[0]
        if np.max(np.abs(plane[1:]))<=.36:
            car.ground=float(plane[0])
            car.slope=tuple(plane[1:])
    u=(np.arange(48)+.5)/48-.5
    v=(np.arange(96)+.5)/96-.5
    coords=car.center+v[:,None,None]*car.length*car.direction+u[None,:,None]*car.width*cross
    rgb=photo.sample(coords)
    if np.isfinite(rgb).all():
        car.photo=np.rint(np.clip(rgb,0.,1.)*255).astype('uint8')


def photo_cars(terrain, chart, evidence, plot, roads, exclusions, model_path, options):
    from ultralytics import YOLO

    weights = YOLO(str(model_path),task='obb')
    classes = [index for index,name in weights.names.items()
               if name.lower().replace('_',' ').replace('-',' ') in {'small vehicle','car','passenger vehicle'}]
    if not classes:
        raise ValueError('The OBB detector must expose a small vehicle or car class')
    score_min = float(options.get('confidence',.45))
    if not .25<=score_min<=.95:
        raise ValueError('Vehicle detector confidence must be between 0.25 and 0.95')
    document=read(terrain/'coast.vscene.json')
    pavements=union_all([line.buffer(32.) for line in roads])
    blocked=union_all(exclusions)
    candidates=[]
    tile_m, step = 72., .1125

    @lru_cache(maxsize=6)
    def load_tile(path):
        with Image.open(path) as image:
            return image.convert('RGB')

    def inspect(photos, extents):
        detections=weights.predict(photos,imgsz=640,classes=classes,conf=score_min,
                                   device=options.get('device','cpu'),verbose=False)
        for estimate,(x0,n0) in zip(detections,extents):
            if estimate.obb is None:
                continue
            for points,score in zip(estimate.obb.xyxyxyxy.cpu().numpy(),estimate.obb.conf.cpu().numpy()):
                area=Polygon(points*[step,-step]+[x0,n0])
                if not area.is_valid or not plot.covers(area) or blocked.intersection(area).area > .22*area.area:
                    continue
                center,direction,length,width=box_dimensions(area)
                if not (2.55<=length<=6.5 and 1.15<=width<=3.0 and 1.25<=length/width<=3.9):
                    continue
                x,n=center.reshape(2,1)
                col,row=(~chart.transform)*(x[0],n[0])
                if not (0<=int(row)<evidence.land.shape[0] and 0<=int(col)<evidence.land.shape[1]
                        and evidence.land[int(row),int(col)] and evidence.slope[int(row),int(col)]<.40):
                    continue
                ground=float(chart.ground_at(x,n)[0])
                if not np.isfinite(ground):
                    continue
                u,v=np.rint(points.mean(axis=0)).astype(int)
                photo=estimate.orig_img
                # Image arrays are BGR for the detector. Take the roof colour
                # from the centre, leaving the model to apply glass and tyres.
                roof=photo[max(0,v-3):v+4,max(0,u-3):u+4,::-1]
                if not roof.size:
                    continue
                color=np.median(roof.reshape(-1,3),axis=0)/255.
                height=float(np.clip(1.43+.20*(length-4.),1.28,1.92))
                candidates.append(Car(float(score),center,direction,length,width,height,ground,color,area))
    west,south,east,north=plot.bounds
    photos,extents=[],[]
    for y in np.arange(south-7.,north,60.):
        for x in np.arange(west-7.,east,60.):
            if not pavements.intersects(box(x,y,x+tile_m,y+tile_m)):
                continue
            n=y+tile_m
            source=scene_rgb(terrain,document,(x,-n,x+tile_m,-y),step,require_coverage=False,
                             crop_tile=lambda path,crop:crop(load_tile(path)))
            photos.append(np.ascontiguousarray(np.asarray(source)[...,::-1]))
            extents.append((x,n))
            if len(photos)==4:
                inspect(photos,extents)
                photos,extents=[],[]
    if photos:
        inspect(photos,extents)
    selected=[]
    for car in sorted(candidates,key=lambda item:(-item.score,*item.center)):
        if any(np.linalg.norm(car.center-other.center)<1.15 or
               car.box.intersection(other.box).area>.4*min(car.box.area,other.box.area) for other in selected):
            continue
        selected.append(car)
    return selected


def raised_objects(chart, evidence, plot, roads, exclusions):
    if evidence.height is None or chart.transform.a > 1.05:
        return []
    pavement = mask_geometries([road.buffer(16.) for road in roads], chart)
    clear = ~mask_geometries([item.buffer(1.4) for item in exclusions], chart)
    height = evidence.height
    active = clear & pavement & evidence.land & (evidence.slope<.25) & (evidence.green<.23)
    raised = active & (height>=.72) & (height<=2.65) & mask_geometries([plot.buffer(-2.)],chart)
    candidates = []
    for polygon in pixel_polygons(raised,chart,2.8):
        rectangle = polygon.minimum_rotated_rectangle
        center,direction,length,width = box_dimensions(rectangle)
        if not (2.8<=length<=6.5 and 1.25<=width<=3. and 1.33<=length/width<=3.7
                and polygon.area/rectangle.area>=.69):
            continue
        c0,r0 = (~chart.transform)*(polygon.bounds[0]-2.,polygon.bounds[3]+2.)
        c1,r1 = (~chart.transform)*(polygon.bounds[2]+2.,polygon.bounds[1]-2.)
        rows=slice(max(0,math.floor(r0)),math.ceil(r1))
        cols=slice(max(0,math.floor(c0)),math.ceil(c1))
        local_grid = chart.transform*Affine.translation(cols.start,rows.start)
        photo = evidence.rgb[rows,cols]
        core = geometry_mask([polygon], photo.shape[:2], local_grid, invert=True)
        outer = geometry_mask([polygon.buffer(2.)], photo.shape[:2], local_grid, invert=True)
        ring = outer & ~core & active[rows,cols] & (height[rows,cols]<.55)
        if core.sum()<3 or ring.sum()<5:
            continue
        color = np.median(photo[core],axis=0)
        contrast = float(np.linalg.norm(color-np.median(photo[ring],axis=0))/math.sqrt(3.))
        if contrast < .074:
            continue
        support = float(chart.ground_at(*center.reshape(2,1))[0])
        if not np.isfinite(support):
            continue
        top = float(np.clip(np.nanmedian(height[rows,cols][core])+.33,1.25,2.5))
        candidates.append(Car(contrast,center,direction,length,width,top,support,color,rectangle))
    return candidates


def vehicle_candidates(directory, terrain, chart, evidence, plot, roads, exclusions, inventory,
                       limit, model_path, options, visual_assets=None):
    if not roads or limit==0:
        return []
    if model_path:
        candidates = photo_cars(terrain,chart,evidence,plot,roads,exclusions,model_path,options)
        basis = 'oriented vehicle detection in aerial imagery; position/width inferred; height from vehicle class'
    else:
        candidates = raised_objects(chart,evidence,plot,roads,exclusions)
        basis = 'vehicle-sized raised object near pavement; independent photo verification required'
    assets = []
    directory.mkdir()
    document=read(terrain/'coast.vscene.json') if model_path else None
    visual_assets=visual_assets or {}
    for index, car in enumerate(sorted(candidates,key=lambda item:(-item.score,*item.center))):
        # Different acquisition dates and parked objects make this ephemeral.
        # Publish as display geometry only, with the same evidence in the audit.
        fitted = model_path is not None and index < limit
        if fitted:
            photo=OrthophotoWindow(terrain,document,car.box.buffer(.3).bounds,.07)
            register_car(car,chart,photo)
        identifier = inventory.add('vehicle',car.box,'display' if fitted else 'review',basis,
              length_m=round(car.length,2),width_m=round(car.width,2),height_m=round(car.height,2),
              roof_rgb=np.rint(car.color*255).astype(int).tolist(),
              evidence_score=round(car.score,3),top_photo_registered=car.photo is not None,
              ground_slope=list(car.slope),
              appearance='generic body profile aligned to the aerial vehicle box')
        if not fitted:
            continue
        if selected:=visual_assets.get(identifier):
            path=directory/f'{identifier}.glb'
            place_vehicle_asset(selected,car,path)
            inventory.features[identifier]['properties'].update(
                appearance='documented body-style match; specific make and trim unverified',
                asset_source={key:selected[key] for key in ('name','source','author','license')},
                top_photo_registered=False)
        else:
            path = directory/f'{identifier}.obj'
            write_car(path,car)
        assets.append({'id':identifier,'path':f'{directory.name}/{path.name}'})
    return assets
