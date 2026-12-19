#!/usr/bin/env python3
"""Publish a repeatable terrain detail package alongside an existing terrain region."""

import argparse
import os
import subprocess
from pathlib import Path
from shutil import copyfile
from tempfile import TemporaryDirectory

import numpy as np
from PIL import Image
import rasterio
from shapely.affinity import translate
from rasterio.enums import Resampling
from rasterio.warp import reproject
from shapely.geometry import box, mapping
from shapely.ops import transform

from build_terrain_region import publish_models, read
from kaikoura_pilot_buildings import Chart, digest
from prepare_coastal_terrain import dump
from terrain_detail_features import (building_models, parts, projected_features, road_features,
                                     surface_height, tree_models)
from terrain_detail_context import join_context
from terrain_curbs import curb_assets, curb_photo
from terrain_bridge_imagery import bridge_bank_textures
from terrain_detail_hydro import bridge_models, water_surface
from terrain_detail_surface import imagery_detail, shoreline
from terrain_detail_vehicles import vehicle_candidates
from terrain_feature_recognition import (Inventory, TerrainEvidence, infer_roofs, unmapped_crossings,
                                         review_unmapped_water, vegetation_zones)
from terrain_osm_features import read_osm
from terrain_region_detail import grass_tiles, grass_verges, terrain_layers
from terrain_street_appearance import load_appearance
from terrain_water_appearance import sample_water_appearance


EDITOR_OBJECT_LIMIT = 256  # Authored scene limit in VoxelScene.cpp.
EDITOR_MODEL_TEXTURE_EDGE = 256


def configured_path(root, options):
    return (root/options['source']).resolve(strict=True) if 'source' in options else None


def mapped_buildings(buildings, plot, settings, inventory):
    selected=[]
    for geometry, attrs in buildings:
        for index, polygon in enumerate(parts(geometry, {'Polygon'})):
            if polygon.area<13. or not plot.covers(polygon.centroid):
                continue
            key=attrs.get(settings.get('id_field','building_id'),attrs.get('osm_id'))
            identifier=inventory.add('building',polygon,'review','mapped footprint; height verification pending',
                                     key=f'{key}/{index}' if key is not None else None,
                                     outline='mapped',name=attrs.get('name'))
            selected.append((polygon,dict(attrs,terrain_id=identifier)))
    return selected


def write_footprints(path, outlines, inventory):
    dump(path, {'type':'FeatureCollection', 'features':[
        {'type':'Feature', 'geometry':item['geometry'], 'properties':{}}
        for _, attrs in outlines if (item:=inventory.features.get(attrs.get('terrain_id')))]})


def model_edit_proxy(asset, output):
    """Use compact textures with exactly the original OBJ vertices, UVs and material assignments."""
    stem=asset.stem
    material=asset.with_suffix('.mtl')
    if asset.suffix!='.obj' or not stem.startswith(('building-','bridge-')) or not material.is_file():
        return asset
    local=output/stem
    local.mkdir(parents=True,exist_ok=True)
    copyfile(asset,local/asset.name)
    copyfile(material,local/material.name)
    for line in material.read_text(encoding='utf-8').splitlines():
        field,_,path=line.partition(' ')
        if field!='map_Kd':
            continue
        with Image.open(material.parent/path) as original:
            image=original.copy()
            image.thumbnail((EDITOR_MODEL_TEXTURE_EDGE,EDITOR_MODEL_TEXTURE_EDGE),Image.Resampling.BOX)
            image.save(local/path)
    return local/asset.name


def write_editable_scene(scene, published, output):
    """Keep the existing terrain authority and add the same physical sector objects."""
    document = read(scene)
    appearances={asset['id']:asset['path'] for asset in read(published/'terrain-imagery-tiers.json')['assets']
                 if Path(asset['path']).parts[0]=='imagery'}
    maps=published/'authoring-maps'
    maps.mkdir(exist_ok=True)
    for item in document['objects']:
        source = item['source']
        # Editing uses compact color proxies within the simulator's resident
        # Earth budget. The height grid and terrain occupation stay identical.
        source['earth']['imagery_size']=min(source['earth']['imagery_size'],256)
        original=(scene.parent/source['map']).resolve(strict=True)
        new_color=appearances.get(item['id'])
        if new_color:
            mapped=read(original)
            for layer in mapped['layers']:
                raster=(original.parent/layer['uri']).resolve(strict=True)
                if layer['type']=='GDALImage':
                    with rasterio.open(raster) as proxy:
                        profile=proxy.profile
                    with Image.open(published/new_color) as photo:
                        pixels=np.asarray(photo.convert('RGB').resize((profile['width'],profile['height']),
                                                                       Image.Resampling.BOX))
                    layer['uri']=f'{item["id"]}.tif'
                    with rasterio.open(maps/layer['uri'],'w',**profile) as out:
                        out.write(np.moveaxis(pixels,-1,0))
                else:
                    layer['uri']=os.path.relpath(raster,maps)
            name=f'{item["id"]}.map.json'
            dump(maps/name,mapped)
            source['map']=f'{maps.name}/{name}'
        else:
            source['map']=os.path.relpath(original,output)
        if sea_mask := source.get('sea_surface_mask'):
            sea_mask['map']=os.path.relpath((scene.parent/sea_mask['map']).resolve(strict=True),output)
    if reference := document.get('ocean',{}).get('reference_surface'):
        reference['map']=os.path.relpath((scene.parent/reference['map']).resolve(strict=True),output)
    objects=[]
    editable=[]
    if (published/'model-sectors.json').is_file():
        for entry in read(published/'model-sectors.json')['sectors']:
            sector = published/entry['scene']
            parts=read(sector)['objects']
            for item in parts:
                asset=(sector.parent/item['source']['path']).resolve(strict=True)
                asset=model_edit_proxy(asset,published/'authoring-models')
                item['source']['path']=os.path.relpath(asset,published)
                # Voxelization bakes a texel tile per occupied surface cell.
                # Cap that second atlas in editor projects, independently of
                # the source photo proxy and the model's collision cell size.
                item['source']['source_atlas_tile_texels']=4
                item.pop('visual_voxel_subdivision',None)
            objects.extend(parts)
            contextual=document['objects']
            if len(contextual)>=EDITOR_OBJECT_LIMIT:
                x,_,z=parts[0]['position_m']
                def distance(item):
                    bounds=item['source']['earth']['coverage']
                    return (x-(bounds['min_x']+bounds['max_x'])/2)**2+(z-(bounds['min_z']+bounds['max_z'])/2)**2
                contextual=sorted(contextual,key=distance)[:32]
            capacity=EDITOR_OBJECT_LIMIT-len(contextual)
            for part, begin in enumerate(range(0,len(parts),capacity)):
                group=parts[begin:begin+capacity]
                name=f'edit-{sector.name.removesuffix(".vscene.json")}-{part}.vscene.json'
                dump(published/name,dict(document,objects=contextual+group))
                editable.append({'scene':name,'objects':[item['id'] for item in group]})
    if len(document['objects'])+len(objects)<=EDITOR_OBJECT_LIMIT:
        focus=objects
    else:
        focus=[item for item in objects if item['id'].startswith('building-')]
        if len(document['objects'])+len(focus)>EDITOR_OBJECT_LIMIT:
            focus=objects[:EDITOR_OBJECT_LIMIT-len(document['objects'])]
    dump(published/'detail.vscene.json',dict(document,objects=document['objects']+focus))
    dump(published/'editor-sectors.json',{'scene':'detail.vscene.json','default_feature_count':len(focus),
         'total_feature_count':len(objects),'sector_scenes':editable})


def prepare_details(region, data, recipe, stage, output, exporter):
    receipt = read(region/'region.json')
    terrain = (region/receipt['terrain']).parent
    provenance = read(region/receipt['provenance'])
    base_plan = region/receipt['roam']
    roam = read(base_plan)
    if roam['bounds_xz_m'] != provenance['bounds_xz_m']:
        raise ValueError('The roam plan and source terrain use different bounds')
    base_manifest = (base_plan.parent/roam['terrain_imagery_tiers']).resolve(strict=True)
    imagery = read(base_manifest)
    if imagery['anchor'] != provenance['anchor']:
        raise ValueError('The prepared images and terrain use different anchors')
    for asset in imagery['assets']:
        for key in ('path','medium_path','detail_path','orm_path'):
            if key in asset:
                asset[key]=os.path.relpath((base_manifest.parent/asset[key]).resolve(strict=True),output)

    chart = Chart(terrain,provenance['anchor'])
    crs = chart.outline_coordinates.target_crs
    scene = terrain/'coast.vscene.json'
    west,north,east,south = provenance['authoring_bounds_xz_m']
    plot = box(west,-south,east,-north)
    building = {'cell_m':.38, 'visual_trim':'recognition' in recipe,
                'photo_registration':'recognition' in recipe, **recipe.get('buildings',{})}
    appearance_sources=configured_path(data,recipe.get('appearance_sources',{}))
    building['photo_facades'],vehicle_appearance=load_appearance(appearance_sources)
    road = recipe.get('roads',{})
    vegetation = recipe.get('trees',{})
    buildings_file = configured_path(data,building)
    roads_file = configured_path(data,road)
    above_file = configured_path(data,recipe.get('surface',{}))
    buildings = list(projected_features(buildings_file,crs)) if buildings_file else []
    sources = list(projected_features(roads_file,crs)) if roads_file else []
    cover = configured_path(data,recipe.get('cover',{}))
    semantic = recipe.get('recognition')
    water_file = configured_path(data,recipe.get('water',{}))
    bridge_file = configured_path(data,recipe.get('bridges',{}))
    osm_file = configured_path(data,recipe.get('osm',{}))
    detector = configured_path(data,recipe.get('vehicle_detector',{}))
    mode = recipe.get('surface',{}).get('mode')
    if above_file and mode not in {'paired-dsm','above-ground'}:
        raise ValueError('Surface source mode must be paired-dsm or above-ground')
    region_recipe = read((data/recipe['terrain_recipe']).resolve(strict=True)) if mode=='paired-dsm' else {}
    above = surface_height(chart,region_recipe,above_file,data,mode=='above-ground') if above_file else None
    if vegetation and above is None and semantic is None:
        raise ValueError('Tree placement requires surface heights')
    if not .15<=float(building['cell_m'])<=1.2:
        raise ValueError('Building occupancy cell must be between 0.15 and 1.2 m')
    if vegetation and not 1<=int(vegetation['max_trees'])<=1024:
        raise ValueError('Tree budget must be between 1 and 1024')
    if not 0<=int(vegetation.get('stand_crowns',0))<=3000:
        raise ValueError('Canopy stand budget must be between 0 and 3000')
    with rasterio.open(terrain/'land-mask.tif') as mask:
        land=mask.read(1).astype(bool)
    manifests,display_assets=[],[]
    wet_areas,bridge_exclusion,bank_profiles=[],[],[]
    hydro=[]
    inventory=evidence=None
    footprint_path=buildings_file
    bridge_count=0
    if semantic is not None:
        osm = read_osm(osm_file,crs) if osm_file else {}
        if not buildings_file:
            buildings = osm.get('buildings',[])
        if not roads_file:
            sources = osm.get('roads',[])
            road = {'id_field':'osm_id','name_field':'name','class_field':'highway',**road}
        hydro = list(projected_features(water_file,crs)) if water_file else osm.get('water',[])
        bridges = list(projected_features(bridge_file,crs)) if bridge_file else osm.get('bridges',[])
        inventory = Inventory(chart)
        evidence = TerrainEvidence.load(chart,terrain,land,above)
        wet_areas,assets = water_surface(stage/'water',chart,evidence,plot,hydro,inventory,recipe.get('water',{}))
        display_assets.extend(assets)
        manifest,bridge_count,bridge_exclusion = bridge_models(stage/'bridges',terrain,chart,evidence,plot,bridges,
            inventory,recipe.get('bridges',{}),provenance,sources,bank_profiles)
        if bridge_count:
            manifests.append(manifest)
            display_assets.extend(read(manifest)['display_joins'])
        roads_here = [(geometry.intersection(plot),attrs) for geometry,attrs in sources if geometry.intersects(plot)]
        unmapped_crossings(roads_here,wet_areas,[geometry for geometry,_ in bridges],inventory)
        buildings = mapped_buildings(buildings,plot,building,inventory)
        inference = semantic.get('unmapped_buildings','review')
        if inference not in {'off','review','publish'}:
            raise ValueError('unmapped_buildings must be off, review or publish')
        if inference!='off':
            buildings += infer_roofs(chart,evidence,plot,[geometry for geometry,_ in buildings],
                                     [geometry for geometry,_ in roads_here],wet_areas,inventory,publish=inference=='publish')
        review_unmapped_water(chart,evidence,plot,wet_areas,[geometry for geometry,_ in roads_here],
                              [geometry for geometry,_ in buildings],inventory)
        footprint_path=stage/'recognized-buildings.geojson'
    building_count,rejected=0,0
    if buildings:
        manifest,building_count,rejected=building_models(stage/'buildings',terrain,provenance,chart,
                                                           buildings,above,plot,building)
        if building_count:
            manifests.append(manifest)
        building_results=read(manifest)
        display_assets.extend(building_results['display_trim'])
        if inventory is not None:
            modeled={record['id']:record for record in building_results['objects']}
            for index,(outline,attrs) in enumerate(buildings):
                identifier=attrs['terrain_id']
                properties=inventory.features[identifier]['properties']
                if identifier in modeled:
                    properties.update(status='reconstructed',height_evidence=modeled[identifier]['height_evidence'])
                    if modeled[identifier]['facade'].get('photographed_walls'):
                        properties['facade_photo']=modeled[identifier]['facade']['photo_source']
                    if registration:=modeled[identifier]['photo_registration']:
                        outline=translate(outline,*registration['delta_east_north_m'])
                        buildings[index]=(outline,attrs)
                        inventory.features[identifier]['geometry']=mapping(transform(inventory.to_geographic,outline))
                        properties['photo_registration']=registration
                else:
                    properties.update(status='review',height_evidence='insufficient geometry or height support')
    if inventory is not None:
        write_footprints(footprint_path,buildings,inventory)
    pavement_path = stage/'pavement.geojson' if sources else None
    patches,stations,road_report=road_features(terrain,read(scene),chart,plot,sources,pavement_path,road) if sources else ([],[],[])
    tree_count,stand_count,stands=0,0,None
    if vegetation and above is not None:
        manifest,tree_count,stands,stand_count=tree_models(stage/'trees',terrain,provenance,chart,above,
                       [geometry for geometry,_ in buildings]+wet_areas+bridge_exclusion,patches,land,plot,vegetation,
                       evidence.green if evidence is not None else None)
        manifests.append(manifest)
    if stands:
        display_assets.extend(dict(asset,path=f'trees/{asset["path"]}') for asset in read(stands)['assets'])
    grass_count,verge_count,vehicle_count=0,0,0
    curb_length=0.
    if recipe.get('ground_material_detail',False):
        curbs,curb_length=curb_assets(stage/'curbs',labels,grid,chart,curb_photo(terrain,provenance['tiles']),
                                     bridge_exclusion)
        display_assets.extend(curbs)
    vehicle_footprints=[]
    width = float(recipe.get('shoreline',{}).get('wet_band_m',6.))
    if not np.isfinite(width) or not .5<=width<=25.:
        raise ValueError('Shore damp width must be between 0.5 m and 25 m')
    labels,grid,ground=terrain_layers(terrain,imagery,provenance,stage/'ground',pavement_path,footprint_path,cover,
                                      detailed=recipe.get('ground_material_detail',False))
    if semantic is not None:
        exclusions=[polygon for polygon,_ in buildings]+wet_areas+bridge_exclusion
        roads_local=[geometry for geometry,_ in roads_here]
        grass=vegetation_zones(chart,evidence,plot,exclusions+patches+[line.buffer(2.8) for line in roads_local],
                              inventory,stage/'recognized-vegetation.tif',include_tree_cover=bool(vegetation))
        if profile := semantic.get('grass'):
            allowed=np.zeros(labels.shape,dtype='uint8')
            reproject(grass.astype('uint8'),allowed,src_transform=chart.transform,src_crs=crs,
                      dst_transform=grid,dst_crs=crs,resampling=Resampling.nearest)
            grass_assets,grass_count=grass_tiles(terrain,stage/'grass',allowed,grid,
                                                provenance['authoring_bounds_xz_m'],provenance,profile)
            display_assets.extend(grass_assets)
            if recipe.get('ground_material_detail',False):
                verges,verge_count=grass_verges(terrain,stage/'verges',labels,allowed==1,grid,provenance,
                                                ground['turf_srgb8'])
                display_assets.extend(verges)
        vehicle_budget=semantic.get('max_vehicles',0)
        if type(vehicle_budget) is not int or not 0<=vehicle_budget<=256:
            raise ValueError('max_vehicles must be an integer between 0 and 256')
        cars=vehicle_candidates(stage/'vehicles',terrain,chart,evidence,plot,roads_local,exclusions,inventory,
                                vehicle_budget,detector,recipe.get('vehicle_detector',{}),vehicle_appearance)
        vehicle_count=len(cars)
        display_assets.extend(cars)
        inventory.write(stage/'recognized-features.geojson')
        if vehicle_count:
            vehicle_footprints=[polygon for polygon,props in projected_features(stage/'recognized-features.geojson',crs)
                                if props['class']=='vehicle' and props['status']=='display']
    wet = shoreline(terrain,chart,land,width)
    banks=bridge_bank_textures(terrain,read(scene),chart,evidence,plot,bank_profiles,patches,
                               provenance['ortho_source_m'])
    appearance = imagery_detail(stage/'imagery',terrain,imagery,provenance,chart,wet,patches,stations,vehicle_footprints,
                               bridge_exclusion,banks)
    context=None
    if settings := recipe.get('surroundings'):
        terrain_config=read((data/recipe['terrain_recipe']).resolve(strict=True))
        context=join_context((base_plan.parent/roam['earth_map']).resolve(strict=True),stage/'earth-transition',
                             chart,(data/settings['survey']).resolve(strict=True),
                             (data/terrain_config['elevation']['geoid']).resolve(strict=True),
                             {'water_cut_m':terrain_config.get('water_cut_m',.12),
                              'sea_level_m':terrain_config.get('sea_level_m',0.)},
                             radius=float(settings.get('radius_m',1750.)),max_level=int(settings.get('max_level',16)))
    for key in ('earth_map','object_overlay','foliage_bindings','proxy_voxel','water_appearance'):
        if key in roam:
            roam[key]=os.path.relpath((base_plan.parent/roam[key]).resolve(strict=True),output)
    water_profile=None
    if (terrain/'mean-sea-ellipsoid.tif').is_file():
        water_profile=sample_water_appearance(terrain,provenance,hydro,stage/'water-appearance.json',
                                              recipe.get('water',{}).get('river_display_gain'))
    if water_profile:
        roam['water_appearance']='water-appearance.json'
    if context:
        roam['earth_map']='earth-transition/earth.map.json'
    if manifests:
        base = (base_plan.parent/roam['voxel']).resolve(strict=True)
        roam['voxel']=str(base)
        publish_models(exporter,stage,terrain,roam,manifests)
        if roam['voxel']==str(base):
            roam['voxel']=os.path.relpath(base,output)
        else:
            roam.pop('proxy_voxel',None)
    else:
        roam['voxel']=os.path.relpath((base_plan.parent/roam['voxel']).resolve(strict=True),output)
    if display_assets:
        archive=Path(roam['voxel'])
        if not archive.is_absolute():
            archive=stage/archive if (stage/archive).is_file() else (output/archive).resolve()
        for start in range(0,len(display_assets),256):
            display_manifest=stage/f'recognized-display-{start//256}.json'
            complete=stage/('with-details.vxdraw' if start+256>=len(display_assets)
                            else f'display-batch-{start//256}.vxdraw')
            dump(display_manifest,{'format':'vsgraysim-display-assets-v1','anchor':provenance['anchor'],
                                   'assets':display_assets[start:start+256]})
            subprocess.run([exporter,'append-display',archive,display_manifest,complete],check=True)
            if archive.parent == stage:
                archive.unlink()
            archive=complete
        roam['voxel']=archive.name
        roam.pop('proxy_voxel',None)
    roam['title'] += ' · 精细地形'
    roam['terrain_imagery_tiers']='terrain-imagery-tiers.json'
    dump(stage/roam['terrain_imagery_tiers'],imagery)
    dump(stage/'roam.json',roam)
    write_editable_scene(scene,stage,output)
    files={kind:{'path':os.path.relpath(path,output),'sha256':digest(path),
                 'catalog':recipe[kind].get('catalog')}
           for kind,path in (('buildings',buildings_file),('roads',roads_file),('osm',osm_file),
                             ('water',water_file),('bridges',bridge_file),('vehicle_detector',detector),
                             ('surface',above_file),('cover',cover),('appearance_sources',appearance_sources)) if path}
    if appearance_sources:
        attrs=appearance_sources.parent/'ATTRIBUTION.md'
        if attrs.is_file():
            copyfile(attrs,stage/'APPEARANCE-ATTRIBUTION.md')
        appearance['photographed_buildings']=sum(
            'facade_photo' in f['properties'] for f in inventory.features.values()) if inventory else 0
        appearance['matched_vehicle_assets']=sum(
            'asset_source' in f['properties'] for f in inventory.features.values()) if inventory else 0
    dump(stage/'detail-report.json',{'format':'vsgraysim-terrain-detail-v1','region':receipt['name'],
         'base_region':os.path.relpath(region,output),'anchor':provenance['anchor'],
         'bounds_xz_m':provenance['authoring_bounds_xz_m'],
         'ground_occupancy_m':provenance['occupancy_cell_m'],'inputs':files,
         'buildings':{'modeled':building_count,'insufficient_support':rejected},
         'roads':road_report,'trees':{'crowns':tree_count,'stand_crowns':stand_count,
                                     'wind_bindings':(stage/'new-foliage.bindings').exists(),
                                     'enabled':bool(vegetation)},
         'ground':ground,'appearance':appearance,'surroundings':context,'water_appearance':water_profile,
         'display_curb_m':curb_length,
         'recognition':{'format':'vsgraysim-terrain-recognition-v1','features':'recognized-features.geojson',
                        'vegetation':'recognized-vegetation.tif','counts':inventory.counts(),
                        'bridge_objects':bridge_count,'grass_tufts':grass_count,'verge_tufts':verge_count,
                        'vehicle_assets':vehicle_count,
                        'above_ground_grid_m':chart.transform.a if above is not None else None}
                        if inventory is not None else None,
         'roam':'roam.json','editable_scene':'detail.vscene.json','editor_sectors':'editor-sectors.json',
         'model_sectors':'model-sectors.json' if (stage/'model-sectors.json').is_file() else None})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('recipe',type=Path)
    parser.add_argument('--region',type=Path,required=True,help='Prepared base terrain directory')
    parser.add_argument('--data-root',type=Path,required=True)
    parser.add_argument('--out',type=Path,required=True)
    parser.add_argument('--exporter',type=Path,default=Path('build/vsgraysim_native_export'))
    args = parser.parse_args()
    recipe = read(args.recipe)
    if recipe.get('format')!='vsgraysim-terrain-detail-v1':
        parser.error('Expected a vsgraysim-terrain-detail-v1 recipe')
    output = args.out.resolve()
    if output.exists():
        parser.error('Choose a new output directory')
    output.parent.mkdir(parents=True,exist_ok=True)
    with TemporaryDirectory(prefix=f'.{output.name}-',dir=output.parent) as temporary:
        stage=Path(temporary)
        prepare_details(args.region.resolve(strict=True),args.data_root.resolve(strict=True),recipe,
                        stage,output,args.exporter.resolve(strict=True))
        stage.rename(output)


if __name__=='__main__':
    main()
