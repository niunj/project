#!/usr/bin/env python3
"""Place display grass on low, open vegetation inferred from the survey."""

import argparse
from collections import defaultdict
import json
import math
from pathlib import Path

import numpy as np
from scipy.spatial import cKDTree
from shapely import contains_xy, union_all
from shapely.geometry import shape
from shapely.ops import transform

from kaikoura_pilot_buildings import Chart
from kaikoura_pilot_roads import scene_rgb


def write_blades(path, points, rng):
    with path.open('w') as mesh:
        mesh.write('mtllib grass.mtl\n')
        vertex = 1
        for x,y,z,shade in points:
            mesh.write(f'usemtl grass{int(shade)}\n')
            for _ in range(5):
                azimuth = rng.uniform(0, math.tau)
                u,v = math.cos(azimuth),math.sin(azimuth)
                height = rng.uniform(.12,.31)
                root_x,root_z = x+rng.uniform(-.12,.12),z+rng.uniform(-.12,.12)
                half = rng.uniform(.014,.028)
                lean = height*rng.uniform(.27,.75)
                blade = [
                    (root_x-v*half,y-.028,root_z+u*half),
                    (root_x+v*half,y-.028,root_z-u*half),
                    (root_x+u*lean*.38-v*half*.66,y+height*.63,root_z+v*lean*.38+u*half*.66),
                    (root_x+u*lean*.38+v*half*.66,y+height*.63,root_z+v*lean*.38-u*half*.66),
                    (root_x+u*lean,y+height,root_z+v*lean),
                ]
                for px,py,pz in blade:
                    mesh.write(f'v {px:.5f} {py:.5f} {pz:.5f}\n')
                mesh.write(f'f {vertex} {vertex+1} {vertex+2}\n'
                           f'f {vertex+2} {vertex+1} {vertex+3}\n'
                           f'f {vertex+2} {vertex+3} {vertex+4}\n')
                vertex += 5


def cook(args):
    anchor = json.loads((args.coast/'provenance.json').read_text())['anchor']
    scene = json.loads((args.coast/'coast.vscene.json').read_text())
    chart = Chart(args.coast, anchor)
    roads = json.loads(args.roads.read_text())['roads']
    segments = []
    for road in roads:
        for line in road['chart_xz_m']:
            for a,b in zip(np.array(line)[:-1],np.array(line)[1:]):
                count = max(2, math.ceil(np.linalg.norm(b-a)/2)+1)
                segments.extend(np.linspace(a,b,count))
    roads_tree = cKDTree(segments)
    footprints = union_all([transform(chart.outline_coordinates.transform,shape(f['geometry']))
                            for f in json.loads(args.outlines.read_text())['features']]).buffer(.9)
    observations = [tree['position_m'] for p in args.trees for tree in json.loads(p.read_text())['observations']]
    tree_positions = cKDTree(np.asarray(observations)[:,[0,2]])

    spacing = .5
    x0,z0,x1,z1 = args.bounds
    rgb = np.asarray(scene_rgb(args.coast,scene,args.bounds,spacing,require_coverage=False),dtype=np.float32)/255.
    red,green,blue = np.moveaxis(rgb,-1,0)
    green_excess = green-.52*(red+blue)
    rows,columns = np.nonzero((green_excess>.043)&(green>.20)&(green<.74))
    rng = np.random.default_rng(91358)
    chosen = rng.random(len(rows)) < .026
    rows,columns = rows[chosen],columns[chosen]
    x = x0+spacing*(columns+rng.uniform(.1,.9,len(rows)))
    z = z0+spacing*(rows+rng.uniform(.1,.9,len(rows)))
    ground = chart.ground_at(x,-z)
    grade = np.hypot(chart.ground_at(x+.5,-z)-chart.ground_at(x-.5,-z),
                     chart.ground_at(x,-z+.5)-chart.ground_at(x,-z-.5))
    coordinates = np.column_stack((x,z))
    road_dist,_ = roads_tree.query(coordinates)
    tree_dist,_ = tree_positions.query(coordinates)
    suitable = ((ground>.77)&(grade<.38)&(road_dist>6.5)&(road_dist<59.)&
                (tree_dist>2.6)&~contains_xy(footprints,x,-z))
    shade = np.clip(np.floor((green[rows,columns]-.20)*5.),0,2)
    groups = defaultdict(list)
    for point in np.column_stack((x,ground,z,shade))[suitable]:
        cell = (int((point[0]-x0)//64),int((point[2]-z0)//64))
        groups[cell].append(point)

    target = args.out
    target.mkdir(parents=True,exist_ok=True)
    (target/'grass.mtl').write_text(''.join(
        f'newmtl grass{i}\nKd {r} {g} {b}\nKs 0.012 0.012 0.012\nNs 7\n\n'
        for i,(r,g,b) in enumerate(((.16,.23,.073),(.205,.30,.098),(.27,.36,.12)))))
    assets, count = [], 0
    for cell,points in sorted(groups.items()):
        if len(points)<3:
            continue
        name = f'kaikoura-grass-{cell[0]:02}-{cell[1]:02}'
        filename = name+'.obj'
        write_blades(target/filename,points,rng)
        assets.append({'id':name,'path':filename})
        count += len(points)
    if not assets or len(assets)>256:
        raise ValueError('Grass chunks exceed the coastal display asset budget')
    (target/'display.json').write_text(json.dumps({'format':'vsgraysim-display-assets-v1','anchor':anchor,
        'assets':assets}, indent=2)+'\n')
    (target/'grass.json').write_text(json.dumps({
        'bounds_xz_m':args.bounds,'patches':len(assets),'tufts':count,
        'source':'Orthophoto colour, DTM slope, occupied roof outlines and LiDAR tree separation',
        'limitations':'Grass cover and blades are inferred display details on open ground near roads.',
    }, indent=2)+'\n')
    print(f'{count} inferred tufts in {len(assets)} ground patches')


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--coast',type=Path,required=True)
    parser.add_argument('--bounds',type=float,nargs=4,required=True)
    parser.add_argument('--roads',type=Path,required=True)
    parser.add_argument('--outlines',type=Path,required=True)
    parser.add_argument('--trees',type=Path,nargs='+',required=True)
    parser.add_argument('--out',type=Path,required=True)
    cook(parser.parse_args())
