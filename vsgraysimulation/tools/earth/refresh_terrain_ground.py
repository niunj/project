#!/usr/bin/env python3
"""Publish near-ground materials on an existing terrain package."""

import argparse
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

import rasterio

from build_terrain_region import read
from kaikoura_pilot_buildings import Chart
from prepare_coastal_terrain import dump
from terrain_curbs import curb_assets, curb_photo
from terrain_detail_features import projected_features, surface_height
from terrain_detail_surface import shoreline
from terrain_region_detail import terrain_layers


def refresh(region, published, output, recipe, exporter, source_root):
    wet_band = float(recipe.get('shoreline', {}).get('wet_band_m', 6.))
    if not .5 <= wet_band <= 25.:
        raise ValueError('Shore damp width must be between 0.5 m and 25 m')
    base=read(region/'region.json')
    terrain=(region/base['terrain']).parent
    provenance=read(region/base['provenance'])
    plan=read(published/'roam.json')
    imagery_path=(published/plan.get('ground_source_imagery_tiers',plan['terrain_imagery_tiers'])).resolve(strict=True)
    imagery=read(imagery_path)
    if imagery['anchor']!=provenance['anchor']:
        raise ValueError('The base terrain and existing scene use different charts')
    chart=Chart(terrain,provenance['anchor'])
    with rasterio.open(terrain/'land-mask.tif') as source:
        land=source.read(1).astype(bool)
    wet=shoreline(terrain,chart,land,wet_band)
    report=read(published/'detail-report.json')
    supplied=report.get('inputs',{}).get('cover',{}).get('path')
    site_sources=report.get('inputs',{}).get('surface',{}).get('path')
    mode=recipe.get('surface',{}).get('mode')
    agl=None
    if site_sources and mode in ('paired-dsm','above-ground'):
        surface=(published/site_sources).resolve(strict=True)
        elevation_recipe=read((source_root/recipe['terrain_recipe']).resolve(strict=True)) if mode=='paired-dsm' else {}
        agl=surface_height(chart,elevation_recipe,surface,source_root,mode=='above-ground')
    elevated=agl>1.65 if agl is not None else None
    features=published/'recognized-features.geojson'
    spans=[]
    vehicles=[]
    for geometry,attrs in projected_features(features,chart.outline_coordinates.target_crs) if features.is_file() else ():
        if attrs.get('class')=='bridge' and attrs.get('status')=='reconstructed':
            spans.append(geometry.buffer(.5*float(attrs.get('width_m',8.))+1.5))
        if attrs.get('class')=='vehicle':
            vehicles.append(geometry.buffer(.35))
    paths=[published/name for name in ('pavement.geojson','recognized-buildings.geojson')]
    references=[path if path.is_file() else None for path in paths]
    with TemporaryDirectory(dir=output.parent,prefix=f'.{output.name}-') as temporary:
        stage=Path(temporary)
        labels,grid,stats=terrain_layers(terrain,imagery,provenance,stage/'ground',*references,
                                        cover=(published/supplied) if supplied else None,detailed=True,
                                        imagery_root=imagery_path.parent,wetness=(wet,chart.transform),
                                        albedo=(elevated,chart.transform,spans+vehicles,output),
                                        vegetation=(chart,agl,published/'recognized-vegetation.tif',spans+vehicles),
                                        reconstructed=features if features.is_file() else None)
        curb_length=0.
        details=[]
        if exporter:
            curbs,curb_length=curb_assets(stage/'curbs',labels,grid,chart,curb_photo(terrain,provenance['tiles']),spans)
            details.extend(curbs)
        old_grass=[]
        if exporter:
            for inventory in sorted(published.glob('recognized-display-*.json')):
                old_grass.extend(asset['id'] for asset in read(inventory)['assets']
                                 if asset['id'].startswith('ground-grass-'))
        archive=published/plan.get('ground_source_voxel',plan['voxel'])
        for start in range(0,max(len(details),int(bool(old_grass))),256):
            manifest=stage/f'ground-display-{start//256}.json'
            batch={'format':'vsgraysim-display-assets-v1','anchor':provenance['anchor'],
                   'assets':details[start:start+256]}
            if start==0 and old_grass:
                batch['remove_display']=old_grass
            dump(manifest,batch)
            result=stage/f'batch-{start//256}.vxdraw'
            subprocess.run([exporter,'append-display',archive,manifest,result],check=True)
            if archive.parent==stage:
                archive.unlink()
            archive=result
        buildings=published/'buildings/models.json'
        if exporter and buildings.is_file():
            subprocess.run([exporter,'matte-survey-buildings',archive,buildings,stage/'with-ground-detail.vxdraw'],
                           check=True)
            if archive.parent==stage:
                archive.unlink()
        elif archive.parent==stage:
            archive.rename(stage/'with-ground-detail.vxdraw')
        detail=Path(__file__).resolve().parents[2]/'models/Terrain/Regions/shared/vegetation/leafy-grass.png'
        if detail.is_file():
            imagery['turf_microstructure_path']=os.path.relpath(detail,output)
        surface=Path(__file__).resolve().parents[2]/'models/Terrain/Materials/surface-v1.png'
        if surface.is_file():
            imagery['surface_detail_path']=os.path.relpath(surface,output)
            biome=surface.with_name('natural-v1.png')
            if biome.is_file():
                imagery['natural_detail_path']=os.path.relpath(biome,output)
        woodland=surface.with_name('woodland.json')
        if woodland.is_file():
            imagery['woodland_path']=os.path.relpath(woodland,output)
        trees=published.parent/'detail/trees/trees.json'
        if trees.is_file() and read(trees).get('anchor')==imagery['anchor']:
            imagery['tree_observations_path']=os.path.relpath(trees,output)
            extra=trees.with_name('display-crowns.json')
            if extra.is_file() and read(extra).get('anchor')==imagery['anchor']:
                imagery['display_crowns_path']=os.path.relpath(extra,output)
        dump(stage/'terrain-imagery-tiers.json',imagery)
        dump(stage/'ground-material-report.json',{'anchor':provenance['anchor'],'profile':stats,
                                                 'display_curb_m':curb_length})
        stage.rename(output)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--region',type=Path,required=True)
    parser.add_argument('--published',type=Path,required=True)
    parser.add_argument('--out',type=Path,required=True)
    parser.add_argument('--recipe',type=Path,required=True)
    parser.add_argument('--data-root',type=Path,help='Root of the survey files named by the recipe')
    parser.add_argument('--exporter',type=Path,help='Bake building materials and curbs, and retire older grass display objects')
    args=parser.parse_args()
    output=args.out.resolve()
    if output.exists():
        parser.error('Choose a new material directory')
    output.parent.mkdir(parents=True,exist_ok=True)
    region=args.region.resolve(strict=True)
    refresh(region,args.published.resolve(strict=True),output,read(args.recipe),
            args.exporter.resolve(strict=True) if args.exporter else None,
            args.data_root.resolve(strict=True) if args.data_root else region.parent/'sources')
