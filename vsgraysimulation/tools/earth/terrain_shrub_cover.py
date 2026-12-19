"""Publish display foliage in small patches supported by ortho and canopy height."""

from collections import defaultdict
import math

import numpy as np
from scipy.ndimage import distance_transform_edt, gaussian_filter, maximum_filter

from kaikoura_pilot_trees import Mesh


def shrub_sites(labels, height, grid):
    """Find supported crowns and estimate their height and width in chart metres."""
    step = grid.a
    green = labels == 1
    clear = distance_transform_edt((labels != 4) & (labels != 5) & (labels != 255), sampling=step) > 1.6
    observed = green & clear & np.isfinite(height) & (height >= .82) & (height <= 8.)
    field = gaussian_filter(np.where(observed, height, 0.), max(.65, .46 / step))
    radius = max(2, math.ceil(1.5 / step))
    peaks = np.argwhere(observed & (field > .58) & (field == maximum_filter(field, size=2 * radius + 1)))
    for row, col in peaks:
        local_rows = slice(max(0, row-radius), row+radius+1)
        local_cols = slice(max(0, col-radius), col+radius+1)
        local = height[local_rows, local_cols]
        supported = observed[local_rows, local_cols] & (local >= height[row,col]*.42)
        if np.count_nonzero(supported)*step**2 < 1.35:
            continue
        x, north = grid * (col+.5, row+.5)
        spread = np.ptp(np.argwhere(supported), axis=0)*step+step
        reach = np.clip(spread[::-1]*.5, .39, 1.65)
        top = float(np.percentile(local[supported], 85))
        yield x, north, reach, top


def shrub_geometry(mesh, root, reach, top, seed, near):
    rng = np.random.default_rng(seed)
    phase = rng.uniform(0.,math.tau)
    headings = phase + rng.uniform(-.28, .28, 10) + np.arange(10)*2.399963
    heights = np.array((.33,.39,.42,.47,.50,.55,.59,.65,.73,.81))
    heights += rng.uniform(-.045,.045,10)
    directions = np.column_stack((np.cos(headings), np.sin(headings)))
    for i, (theta, direction) in enumerate(zip(headings, directions)):
        if not near and i in (1, 4, 7):
            continue
        tier=heights[i]
        radial = math.sqrt(max(.0,1.-((tier-.51)/.49)**2))
        reach_local = reach*direction*radial
        center = root + np.array((.52*reach_local[0], top*tier, .52*reach_local[1]))
        base = root + (0., -.18, 0.)
        elbow=base+(center-base)*.48+np.array((-.10*reach_local[0],0.,-.10*reach_local[1]))
        mesh.tube(np.asarray((base,elbow,center)),np.array((.028,.017,.005))*min(top,2.),'shrub',sides=4)
        radii = np.array((reach[0]*.50, top*.21, reach[1]*.50))
        samples=np.random.default_rng(seed+i+1)
        # Leaf clusters fill the inside of each stem's spread. Keep their
        # dimensions smaller than the crown so the outline stays porous.
        for cluster in range(5 if near else 3):
            yaw=theta+cluster*2.399963
            shift=np.array((.55*math.cos(yaw),-.53+.24*cluster,.55*math.sin(yaw)))*radii
            spread=np.minimum(radii*samples.uniform(.36,.57,3), (.31,.36,.31))
            mesh.foliage_spray(center+shift,spread,np.eye(2),yaw,samples,'shrub')
        for _ in range(25 if near else 10):
            phi=samples.uniform(0.,math.tau)
            y=samples.uniform(-1.,1.)
            distance=samples.uniform(.18,1.)**.4*math.sqrt(1.-y*y)
            offset=np.array((math.cos(phi)*distance,y,math.sin(phi)*distance))*radii
            tilt=samples.uniform(-.88,.82)
            leaf=min(.32,.14+.11*float(reach.mean()))*samples.uniform(.55,1.35)
            # Small curved leaves overlap into clusters without solid
            # polygon lumps at either visibility tier.
            mesh.leaf(center+offset,leaf if near else min(.44,leaf*1.54),theta+phi,tilt,'shrub')


def shrub_tiles(directory, chart, labels, agl, grid, bounds, colour, *, limit=420):
    if agl is None or colour is None:
        return [], 0
    west,north,east,south = bounds
    chunks=defaultdict(list)
    for x,z,radius,top in shrub_sites(labels, agl, grid):
        if west+2. < x < east-2. and north+2. < -z < south-2.:
            chunks[(math.floor(x/52.),math.floor(-z/52.))].append((x,z,radius,top))
    if not chunks:
        return [], 0
    rng=np.random.default_rng(58621)
    for records in chunks.values():
        rng.shuffle(records)
    # Round robin keeps a large hillside from consuming all town allocations.
    selected=defaultdict(list)
    count=0
    while chunks and count<limit:
        for tile in sorted(chunks):
            selected[tile].append(chunks[tile].pop())
            if not chunks[tile]:
                del chunks[tile]
            count+=1
            if count>=limit:
                break
    directory.mkdir()
    rgb=np.asarray(colour,dtype=np.float32)/255.
    kd=np.clip(np.where(rgb<=.04045,rgb/12.92,((rgb+.055)/1.055)**2.4),.024,.38)
    red,green,blue=kd*np.array((.76,.94,.72))
    (directory/'vegetation.mtl').write_text(
        f'newmtl shrub\nKd {red:.5f} {green:.5f} {blue:.5f}\nPr 0.85\nvsim_specular 0.43\n')
    assets=[]
    for (col,row),points in sorted(selected.items()):
        high,low=Mesh(),Mesh()
        altitudes=chart.ground_at(np.asarray([p[0] for p in points]),np.asarray([p[1] for p in points]))
        for (x,north,reach,top),altitude in zip(points,altitudes):
            if not np.isfinite(altitude):
                count-=1
                continue
            base=np.array((x,altitude-.06,-north))
            seed=int(rng.integers(2**32))
            for mesh,near in ((high,True),(low,False)):
                shrub_geometry(mesh,base,reach,top,seed,near)
        if not high.faces:
            continue
        identifier=f'ground-shrub-x{col:+d}-z{row:+d}'
        high.save(directory/f'{identifier}.obj')
        low.save(directory/f'{identifier}-lod.obj')
        assets.append({'id':identifier,'path':f'{directory.name}/{identifier}.obj',
                       'lod_path':f'{directory.name}/{identifier}-lod.obj','lod_error_m':.32})
    return assets,count
