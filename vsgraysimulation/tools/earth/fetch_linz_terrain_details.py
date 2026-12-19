#!/usr/bin/env python3
"""Crop LINZ detail sources for a prepared New Zealand terrain region."""

import argparse
import json
from pathlib import Path
from urllib.parse import urlencode
from urllib.request import urlopen

import rasterio
from rasterio.warp import transform_bounds
from rasterio.windows import from_bounds

from build_terrain_region import read
from prepare_coastal_terrain import dump

ARCGIS = 'https://services.arcgis.com/xdsHIIxuCWByZiCB/ArcGIS/rest/services/'


def stage_features(root, name, service, envelope):
    params = dict(f='geojson',geometry=','.join(map(str,envelope)),geometryType='esriGeometryEnvelope',
                  spatialRel='esriSpatialRelIntersects',where='1=1',outFields='*',
                  returnGeometry='true',inSR=4326,outSR=4326)
    url=f'{ARCGIS}{service}/FeatureServer/0/query?'+urlencode(params)
    destination=root/f'{name}.geojson'
    if not destination.is_file():
        with urlopen(url,timeout=45) as response:
            doc=json.load(response)
        if doc.get('type')!='FeatureCollection' or doc.get('exceededTransferLimit'):
            raise ValueError(f'Incomplete {name} features. Crop or page the request.')
        dump(destination,doc)
    return url


def stage_surface(root, grid, url):
    destination=root/'surface.tif'
    if destination.exists():
        return destination.name
    with rasterio.Env(GDAL_DISABLE_READDIR_ON_OPEN='EMPTY_DIR',CPL_VSIL_CURL_ALLOWED_EXTENSIONS='.tif,.tiff',
                      GDAL_HTTP_TIMEOUT='60',GDAL_HTTP_MAX_RETRY='2'):
        with rasterio.open(url) as source:
            crs=rasterio.crs.CRS.from_wkt(source.crs.wkt)
            bounds=transform_bounds(grid.crs,crs,*grid.bounds)
            window=from_bounds(*bounds,transform=source.transform).round_lengths().round_offsets()
            data=source.read(1,window=window,boundless=True,masked=True)
            if data.count()==0 or source.nodata is None:
                raise ValueError('Source DSM needs measured coverage and an explicit nodata value')
            with rasterio.open(destination,'w',driver='GTiff',width=data.shape[1],height=data.shape[0],
                 count=1,dtype=data.dtype,nodata=source.nodata,crs=crs,
                 transform=source.window_transform(window),compress='deflate',tiled=True) as dataset:
                dataset.write(data.filled(source.nodata),1)
    return destination.name


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--region',type=Path,required=True)
    parser.add_argument('--dsm-url',required=True,help='Public LINZ DSM COG in the datum of the base DTM')
    parser.add_argument('--out',type=Path,required=True)
    args=parser.parse_args()
    terrain=(args.region/read(args.region/'region.json')['terrain']).parent
    args.out.mkdir(parents=True,exist_ok=True)
    with rasterio.open(terrain/'terrain-ellipsoid.tif') as grid:
        envelope=transform_bounds(grid.crs,'EPSG:4326',*grid.bounds)
        surface=stage_surface(args.out,grid,args.dsm_url)
    urls={kind:stage_features(args.out,kind,service,envelope) for kind,service in
          (('buildings','LINZ_NZ_Building_Outlines'),('roads','LINZ_NZ_Addresses_Roads'))}
    dump(args.out/'sources.json',{'license':'CC BY 4.0','publisher':'Toitū Te Whenua Land Information New Zealand',
         'envelope_wgs84':envelope,'urls':dict(urls,surface=args.dsm_url),'surface':surface})


if __name__=='__main__':
    main()
