#!/usr/bin/env python3
"""Reconstruct pavement coverage and observed markings from prepared coastal orthophotos."""

import argparse
from hashlib import sha256
import json
from pathlib import Path

import numpy as np
from PIL import Image
from pyproj import Transformer
import rasterio
from rasterio.features import rasterize
from rasterio.transform import from_origin
from scipy.ndimage import distance_transform_edt, find_objects, gaussian_filter, label, map_coordinates
from shapely.geometry import LineString, Polygon, box, shape
from shapely.ops import transform
from scipy.spatial import cKDTree


SPACING = .05
GUIDE_STEP = 2.
PROFILE_STEP = .2
SOURCE_URL = 'https://services.arcgis.com/xdsHIIxuCWByZiCB/arcgis/rest/services/LINZ_NZ_Addresses_Roads/FeatureServer/0'


def scene_rgb(directory, document, bounds, spacing, *, require_coverage=True, crop_tile=None):
    x0, z0, x1, z1 = bounds
    width = round((x1-x0)/spacing)
    height = round((z1-z0)/spacing)
    rgb = Image.new('RGB', (width, height))
    coverage = np.zeros((height, width), dtype=bool)
    for tile in document['objects']:
        if tile.get('role') != 'terrain':
            continue
        extent = tile['source']['earth']['coverage']
        left, top, right, bottom = (extent[key] for key in ('min_x', 'min_z', 'max_x', 'max_z'))
        x, z, end_x, end_z = max(x0, left), max(z0, top), min(x1, right), min(z1, bottom)
        if end_x <= x or end_z <= z:
            continue
        column, row = round((x-x0)/spacing), round((z-z0)/spacing)
        size = round((end_x-x0)/spacing)-column, round((end_z-z0)/spacing)-row
        if min(size)<=0:
            continue
        def crop(image):
            sx, sz = image.width/(right-left), image.height/(bottom-top)
            return image.crop(tuple(round(p) for p in ((x-left)*sx, (z-top)*sz, (end_x-left)*sx, (end_z-top)*sz)))
        path = directory/f'{tile["id"]}.png'
        if crop_tile:
            part = crop_tile(path,crop)
        else:
            with Image.open(path) as image:
                part = crop(image)
        if part.size != size:
            part = part.resize(size, Image.Resampling.LANCZOS)
        rgb.paste(part, (column, row))
        coverage[row:row+size[1], column:column+size[0]] = True
    if require_coverage and not coverage.all():
        raise ValueError('There is orthophoto tile coverage missing within the road study area')
    return rgb


def line_parts(geometry):
    if geometry.geom_type == 'LineString' and not geometry.is_empty:
        yield geometry
    if geometry.geom_type in {'GeometryCollection', 'MultiLineString'}:
        for part in geometry.geoms:
            yield from line_parts(part)


def choose_side(profile, distances, narrow):
    # Inspect a narrow interior-to-exterior window across each likely edge.
    # Asphalt can change tone with repairs, so use several channels and a
    # weak width prior, keeping the surface coverage dependent on evidence.
    radius = 2 if narrow else 3
    options = np.arange(max(radius, round((1.1 if narrow else 2.5)/PROFILE_STEP)),
                        min(len(distances)-radius, round((4. if narrow else 9.5)/PROFILE_STEP)))
    interior = np.array([np.median(profile[i-radius:i], axis=0) for i in options])
    exterior = np.array([np.median(profile[i:i+radius], axis=0) for i in options])
    difference = np.linalg.norm(exterior-interior, axis=1)
    color_prior = np.linalg.norm(interior-profile[0], axis=1)
    width_prior = np.abs(distances[options]-(2.3 if narrow else 6.9))
    fit = difference-.22*color_prior-.025*width_prior
    i = int(np.argmax(fit))
    return distances[options[i]], float(difference[i]), float(color_prior[i])


def join_supported_widths(widths, center_supported, step, narrow):
    observed = np.isfinite(widths).all(axis=1)
    maximum_gap = (8. if narrow else 38.)/step
    for side in range(2):
        confirmed = np.flatnonzero(np.isfinite(widths[:,side]))
        if len(confirmed)<2:
            continue
        for i in np.flatnonzero(np.isnan(widths[:,side])&center_supported):
            place = np.searchsorted(confirmed, i)
            previous = confirmed[place-1] if place else None
            following = confirmed[place] if place<len(confirmed) else None
            if previous is not None and following is not None and following-previous<=maximum_gap:
                if np.all(center_supported[previous:following+1]):
                    widths[i,side] = np.interp(i,[previous,following],widths[[previous,following],side])
            elif not narrow:
                neighbor = following if previous is None else previous if following is None else None
                if neighbor is not None and abs(i-neighbor)*step<=11.:
                    if np.all(center_supported[min(i,neighbor):max(i,neighbor)+1]):
                        widths[i,side] = widths[neighbor,side]
    return observed


def extract_pavement(roads, imagery, raster_origin, narrow=False):
    polygons, stations = [], []
    offsets = np.arange(-12., 12.+1.e-6, PROFILE_STEP)
    middle = len(offsets)//2
    # Centres in raster coordinates. World Z increases down; projected Y is north.
    left, top = raster_origin
    for road in roads:
        count = max(2, int(np.ceil(road.length/GUIDE_STEP))+1)
        along = np.linspace(0., road.length, count)
        centres = np.array([road.interpolate(d).coords[0] for d in along])
        tangent = np.array([np.subtract(road.interpolate(min(road.length, d+.75)).coords[0],
                                        road.interpolate(max(0., d-.75)).coords[0]) for d in along])
        tangent /= np.linalg.norm(tangent, axis=1, keepdims=True)
        normal = np.column_stack((-tangent[:, 1], tangent[:, 0]))
        swath = centres[:, None, None, :]+normal[:, None, None, :]*offsets[None, :, None, None]
        swath = swath+tangent[:, None, None, :]*np.linspace(-.65, .65, 5)[None, None, :, None]
        column = (swath[..., 0]-left)/PROFILE_STEP-.5
        row = (top-swath[..., 1])/PROFILE_STEP-.5
        rgb = np.stack([map_coordinates(channel, (row, column), order=1, mode='constant', cval=np.nan)
                        for channel in imagery.transpose(2, 0, 1)], axis=-1)
        swath_rgb = np.median(rgb, axis=2)
        widths = np.full((count, 2), np.nan)
        center_supported = np.zeros(count, dtype=bool)
        for i, colors in enumerate(swath_rgb):
            if not np.isfinite(colors).all():
                continue
            center = np.median(colors[middle-3:middle+4], axis=0)
            # Bare green vegetation strongly conflicts with this material.
            if center.max()-center.min()>.25 or center[1]-center[2]>.055 or not .13<center.mean()<.76:
                continue
            center_supported[i] = True
            sides = [colors[middle::-1], colors[middle:]]
            for side, profile in enumerate(sides):
                width, difference, color_prior = choose_side(profile, offsets[middle:], narrow)
                if difference>.035 and color_prior<.29:
                    widths[i, side] = width
        observed = join_supported_widths(widths, center_supported, along[1]-along[0], narrow)
        for i in range(count-1):
            if not np.isfinite(widths[i:i+2]).all():
                continue
            # Stabilize genuine smooth pavement edges through repaired asphalt
            # and parked vehicles while retaining observed turns.
            smooth_width = [(np.nanmedian(widths[max(0, j-2):j+3], axis=0)*.7+widths[j]*.3)
                            for j in (i, i+1)]
            a, b = centres[i:i+2]
            na, nb = normal[i:i+2]
            wa, wb = smooth_width
            polygon = Polygon([a-na*wa[0], b-nb*wb[0], b+nb*wb[1], a+na*wa[1]])
            if polygon.is_valid and polygon.area>0.:
                polygons.append(polygon)
                stations.append((.5*(a+b), tangent[i], float(wa.sum()), LineString([a,b]),
                                 bool(observed[i] and observed[i+1])))
    return polygons, stations


def pavement_and_paint(rgb, mask, stations, bounds, spacing=SPACING):
    # Use observed colour and fine paint pixels, with narrow low-amplitude
    # filtering that compensates for mip loss. No markings are synthesized.
    r, g, b = np.moveaxis(rgb, -1, 0)
    luminance = (.2126*r+.7152*g+.0722*b).astype(np.float32)
    contrast = luminance-gaussian_filter(luminance, .18/spacing)
    interior = distance_transform_edt(mask)*spacing
    neutral = (np.maximum(np.maximum(r,g), b).astype(np.int16)-np.minimum(np.minimum(r,g), b))<34
    candidate = (contrast>9.)&(luminance>112.)&neutral&(interior>.45)
    labels, _ = label(candidate, structure=np.ones((3, 3), dtype=np.uint8))
    paint = np.zeros(mask.shape, dtype=bool)
    tree = cKDTree([station[0] for station in stations])
    x0, z0, _, _ = bounds
    segments = 0
    for i, window in enumerate(find_objects(labels), 1):
        rr, cc = window
        area = (rr.stop-rr.start)*(cc.stop-cc.start)
        if not .05<=area*spacing**2<=45.:
            continue
        segment = labels[window]==i
        y, x = np.nonzero(segment)
        if len(y)<3 or not .04<=len(y)*spacing**2<=3.75:
            continue
        lengths, vectors = np.linalg.eigh(np.cov(np.array([x, -y])))
        length, width = np.sqrt(np.maximum(lengths[::-1],0.))*spacing*np.sqrt(12.)
        if not (.65<length<16. and width<.36 and length>4.*width):
            continue
        point = [x0+(cc.start+x.mean()+.5)*spacing, -(z0+(rr.start+y.mean()+.5)*spacing)]
        _, station = tree.query(point)
        if abs(vectors[:,1]@stations[station][1]) < .955:
            continue
        paint[window] |= segment
        segments += 1
    corrected = luminance*.986+np.clip(contrast*.18,-4.,4.)
    corrected[paint] = luminance[paint]+np.clip(contrast[paint]*.34,3.,8.)
    rgb_delta = corrected-luminance
    result = np.empty((*mask.shape, 4), dtype=np.uint8)
    for index, channel in enumerate((r,g,b)):
        result[..., index] = np.clip(np.rint(channel+rgb_delta),0,255).astype(np.uint8)
    alpha = np.clip((interior-.1)/.4, 0., 1.)
    result[..., 3] = np.rint(alpha*255).astype(np.uint8)
    result[~mask] = 0
    rgba = Image.fromarray(result)
    return rgba, paint, segments


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--scene', type=Path, required=True, help='Published coastal .vscene.json with original RGB pages')
    parser.add_argument('--centerlines', type=Path, required=True, help='LINZ NZ Addresses Roads in WGS84 GeoJSON')
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--bounds', type=float, nargs=4, required=True, metavar=('MIN_X','MIN_Z','MAX_X','MAX_Z'))
    args = parser.parse_args()
    x0, z0, x1, z1 = args.bounds
    if not (x0<x1 and z0<z1):
        raise ValueError('Road study bounds are unordered')
    bearing_extent = (x0-16., z0-16., x1+16., z1+16.)
    document = json.loads(args.scene.read_text())
    file = args.scene.parent/'terrain-ellipsoid.tif'
    mask_transform = from_origin(x0, -z0, SPACING, SPACING)
    ortho = scene_rgb(args.scene.parent, document, args.bounds, SPACING)
    analysis = scene_rgb(args.scene.parent, document, bearing_extent, PROFILE_STEP)
    imagery = np.asarray(analysis).astype(np.float32)/255.
    with rasterio.open(file) as dtm:
        project = Transformer.from_crs('EPSG:4326', dtm.crs, always_xy=True).transform
        polygons, all_stations, measurements = [], [], []
        study = box(x0, -z1, x1, -z0)
        for feature in json.loads(args.centerlines.read_text())['features']:
            attributes = feature['properties']
            road = transform(project, shape(feature['geometry']))
            if not road.intersects(study):
                continue
            # Keep enough out-of-frame swath to estimate a full pavement width
            # for roads crossing the exterior of the delivered crop.
            clipped = road.intersection(study)
            candidates = list(line_parts(road.intersection(study.buffer(2.))))
            pieces, stations = extract_pavement(candidates, imagery, (bearing_extent[0], -bearing_extent[1]),
                                                attributes.get('road_name_type')=='Accessway')
            in_study = [(station, station[3].intersection(study).length) for station in stations]
            in_study = [(station, length) for station, length in in_study if length>0.]
            if in_study:
                heights = np.array([sample[0] for sample in dtm.sample([s[0] for s,_ in in_study])])
                measurements.append({'linz_road_id': attributes.get('road_id'), 'name': attributes['full_road_name'],
                                     'addressing_centerline_length_m': round(clipped.length,2),
                                     'centerline_chart_xz_m': [[(round(x,3),round(-y,3)) for x,y in part.coords]
                                                               for part in line_parts(clipped)],
                                     'pavement_mask_length_m': round(sum(length for _,length in in_study),2),
                                     'both_edges_directly_supported_m': round(sum(length for s,length in in_study if s[4]),2),
                                     'ortho_inferred_pavement_width_median_m': round(float(np.median([s[2] for s,_ in in_study])),1),
                                     'ellipsoid_dtm_height_m': [float(min(heights)),float(max(heights))]})
            polygons.extend(pieces)
            all_stations.extend(stations)
        crs = dtm.crs.to_wkt()
    if not polygons:
        raise ValueError('No road area supported by both official centrelines and the orthophoto')
    mask = rasterize(polygons, out_shape=(ortho.height,ortho.width), transform=mask_transform, dtype='uint8').astype(bool)
    overlay, paint, paint_segments = pavement_and_paint(np.asarray(ortho), mask, all_stations, args.bounds)
    args.out.mkdir(parents=True, exist_ok=True)
    def publish_png(image, name):
        output = args.out/name
        staged = output.with_suffix('.part')
        image.save(staged, format='PNG', compress_level=3)
        staged.replace(output)

    publish_png(overlay, 'roads-overlay.png')
    publish_png(Image.fromarray(mask.astype(np.uint8)*255), 'roads-pavement-mask.png')
    publish_png(Image.fromarray(paint.astype(np.uint8)*255), 'roads-observed-paint-mask.png')
    alpha = np.array(overlay.getchannel('A'))
    raw = np.asarray(overlay)
    with rasterio.open(args.out/'roads-overlay.part', 'w', driver='GTiff', crs=crs, transform=mask_transform,
                       width=ortho.width, height=ortho.height, count=4, dtype='uint8',
                       photometric='RGB', ALPHA='NON-PREMULTIPLIED', compress='deflate', tiled=True) as output:
        output.write(raw.transpose(2,0,1))
    (args.out/'roads-overlay.part').replace(args.out/'roads-overlay.tif')
    metadata = {'format': 'coastal-road-pilot-v1', 'bounds_xz_m': args.bounds, 'pixel_spacing_m': SPACING,
                'width': ortho.width, 'height': ortho.height, 'geo_anchor': document['geo_anchor'],
                'raster_origin': 'top-left, X increasing east and Z increasing south', 'raster_crs_wkt': crs,
                'roads': measurements, 'pavement_area_m2': round(float(mask.sum()*SPACING**2),3),
                'observed_paint_components': paint_segments,
                'observed_paint_area_m2': round(float(paint.sum()*SPACING**2),3),
                'active_alpha_pixels': int(np.count_nonzero(alpha)),
                'source_centerlines': {'path': str(args.centerlines.resolve()), 'service': SOURCE_URL,
                                       'sha256': sha256(args.centerlines.read_bytes()).hexdigest(),
                                       'license': 'CC BY 4.0, LINZ NZ Addresses: Roads'},
                'source_orthophoto': 'Kaikōura 0.05 m Urban Aerial Photos (2023); Environment Canterbury, Aerial Surveys, SKYCAN and LINZ (CC BY 4.0)',
                'source_height': 'Canterbury Kaikōura and Waimakariri 1 m bare-earth LiDAR (2022), sampled in ellipsoidal height',
                'method': 'Pavement limits inferred from orthophoto cross sections. Weak flanks are joined along the official line only where the orthophoto still shows connected pavement; Accessway allows shorter gaps. Paint candidates are elongated image details aligned with observed roads.',
                'limitations': 'Road width estimates are approximate and no road grades or bridge levels are synthesized. Terrain, occupancy, collision and sensor data are unchanged.'}
    (args.out/'roads-overlay.json').write_text(json.dumps(metadata, ensure_ascii=False, indent=2)+'\n')
    publish_png(Image.alpha_composite(ortho.convert('RGBA'), overlay).resize((1000,1000),Image.Resampling.LANCZOS),
                'roads-preview.png')
    print(json.dumps({'output':str(args.out),'roads':measurements,'paint':paint_segments},ensure_ascii=False))


if __name__ == '__main__':
    main()
