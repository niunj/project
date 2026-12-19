"""Build low display-only curb strips on supported paved and grass boundaries."""

from collections import defaultdict
from functools import lru_cache
from itertools import groupby
from math import ceil, floor

import numpy as np
from PIL import Image
from rasterio.features import shapes
from scipy.ndimage import map_coordinates
from shapely import contains_xy
from shapely import get_coordinates, line_interpolate_point
from shapely.geometry import shape


CURB_HEIGHT_M=.085
CURB_WIDTH_M=.14


def curb_photo(terrain, tiles):
    """Sample metre-chart coordinates directly from the source imagery pages."""
    @lru_cache(maxsize=6)
    def page(key):
        with Image.open(terrain/f'{key}.png') as source:
            return np.asarray(source.convert('RGB'))

    def sample(points):
        result=np.full((*points.shape[:-1],3),np.nan,dtype=np.float32)
        for tile in tiles:
            extent=tile['coverage']
            west,north,east,south=[extent[key] for key in ('min_x','min_z','max_x','max_z')]
            x,z=points[...,0],-points[...,1]
            inside=(west<=x)&(x<east)&(north<=z)&(z<south)
            if not np.any(inside):
                continue
            rgb=page(tile['id'])
            rows=(z[inside]-north)*rgb.shape[0]/(south-north)-.5
            cols=(x[inside]-west)*rgb.shape[1]/(east-west)-.5
            result[inside]=np.stack([map_coordinates(channel,[rows,cols],order=1,mode='nearest',output=np.float32)
                                     for channel in np.moveaxis(rgb,-1,0)],axis=-1)/255.
        return result
    return sample


def curb_edges(labels, grid, chart, photo_sample, exclusions=()):
    pavement=(labels==4)|(labels==5)
    if not np.any(pavement) or not np.any(labels==1):
        return
    inverse=~grid

    def cover(points):
        columns,rows=inverse*(points[:,0],points[:,1])
        rows,columns=np.floor(rows).astype(int),np.floor(columns).astype(int)
        valid=(rows>=0)&(rows<labels.shape[0])&(columns>=0)&(columns<labels.shape[1])
        result=np.full(len(points),255,dtype=np.uint8)
        result[valid]=labels[rows[valid],columns[valid]]
        return result

    candidates=[]
    for geometry,_ in shapes(pavement.astype('uint8'),mask=pavement,transform=grid):
        polygon=shape(geometry).simplify(max(.16,grid.a*.55),preserve_topology=True)
        if polygon.area<8.:
            continue
        for ring in (polygon.exterior,*polygon.interiors):
            if ring.length<3.:
                continue
            stations=np.linspace(0.,ring.length,ceil(ring.length/.55)+1)
            xy=get_coordinates(line_interpolate_point(ring,stations))
            delta=np.gradient(xy,axis=0)
            side=delta[:,[1,0]]*[-1.,1.]/np.maximum(np.linalg.norm(delta,axis=1)[:,None],.001)
            offset=max(.47,grid.a*1.45)
            left,right=cover(xy-side*offset),cover(xy+side*offset)
            supported=((left==1)&np.isin(right,(4,5)))|((right==1)&np.isin(left,(4,5)))
            middle=chart.ground_at(*xy.T)
            a,b=chart.ground_at(*(xy-side*offset).T),chart.ground_at(*(xy+side*offset).T)
            supported&=np.isfinite(a+b+middle)&(np.abs(a-b)<.25)
            for exclusion in exclusions:
                supported&=~contains_xy(exclusion,xy[:,0],xy[:,1])
            for keep,indices in groupby(range(len(xy)),key=lambda i:supported[i]):
                if not keep:
                    continue
                ids=list(indices)
                if len(ids)<5 or len(set(left[ids]==1))!=1:
                    continue
                # Half the width is on the adjacent verge. End the strip
                # when coverage stops so an access opening remains clear.
                side_sign=-1. if left[ids[0]]==1 else 1.
                candidates.append((xy[ids],side[ids]*side_sign))
    if not candidates:
        return
    offsets=np.array([-.45,-.18,-.07,0.,.07,.18,.45])
    points=np.concatenate([xy[:,None,:]+side[:,None,:]*offsets[None,:,None] for xy,side in candidates])
    samples=photo_sample(points)
    luminance=samples@np.array([.2126,.7152,.0722])
    peak_index=luminance[:,1:-1].argmax(axis=1)+1
    index=np.arange(len(samples))
    contrast=luminance[index,peak_index]-np.maximum(luminance[:,0],luminance[:,-1])
    neutral=np.ptp(samples[index,peak_index],axis=1)<.15
    ridge=(contrast>.045)&neutral&np.isfinite(samples).all(axis=(1,2))
    start=0
    for xy,side in candidates:
        end=start+len(xy)
        measured=ridge[start:end].copy()
        if np.count_nonzero(measured)>=.57*len(measured):
            measured[1:-1]|=measured[:-2]&measured[2:]
            # Keep continuous photo support, including at access breaks.
            for keep,indices in groupby(range(len(xy)),key=lambda i:measured[i]):
                ids=list(indices)
                if keep and len(ids)>=4:
                    center=xy[ids]+side[ids]*offsets[peak_index[start:end][ids],None]
                    # Low pass the fitted position within the supported run.
                    # Do not trace every individual bright pixel as a corner.
                    center[1:-1]=.25*center[:-2]+.50*center[1:-1]+.25*center[2:]
                    yield center,side[ids],chart.ground_at(*center.T)
        start=end


def curb_assets(directory, labels, grid, chart, photo_sample, exclusions=(), limit_m=650.):
    strips=sorted(curb_edges(labels,grid,chart,photo_sample,exclusions),key=lambda line:-len(line[0]))
    if not strips:
        return [],0.
    chunks=defaultdict(list)
    total=0.
    for xy,side,ground in strips:
        length=float(np.linalg.norm(np.diff(xy,axis=0),axis=1).sum())
        if total+length>limit_m:
            continue
        center=xy.mean(axis=0)
        key=(floor(center[0]/120),floor(-center[1]/120))
        if len(chunks)>=48 and key not in chunks:
            continue
        chunks[key].append((xy,side,ground))
        total+=length
    directory.mkdir(parents=True,exist_ok=True)
    (directory/'curb.mtl').write_text('newmtl curb\nKd .38 .36 .32\nKs .022 .022 .022\nNs 3\n',encoding='utf-8')
    assets=[]
    for (x,z),lines in sorted(chunks.items()):
        identifier=f'ground-curb-x{x:+d}-z{z:+d}'
        asset=directory/f'{identifier}.obj'
        with asset.open('w') as out:
            out.write('mtllib curb.mtl\nusemtl curb\n')
            first=1
            for xy,side,ground in lines:
                outside=xy+side*CURB_WIDTH_M
                # Bury the base slightly in the same terrain authority that
                # supplied the edge. No collision volume is published.
                rise=np.full(len(xy),CURB_HEIGHT_M)
                rise[[0,-1]]=.012
                for left,right,h,top in zip(xy,outside,ground,ground+rise):
                    for (east,north),y in ((left,h-.15),(left,top),(right,top),(right,h-.15)):
                        out.write(f'v {east:.5f} {y:.5f} {-north:.5f}\n')
                for i in range(len(xy)-1):
                    base=first+4*i
                    direction=xy[i+1]-xy[i]
                    reverse=direction[0]*side[i,1]>direction[1]*side[i,0]
                    for a,b in ((0,1),(1,2),(2,3)):
                        indices=(base+a,base+b,base+b+4,base+a+4)
                        # Reverse the shared ring to face the exposed strip
                        # when the grass lies on the right of traversal.
                        if reverse:
                            indices=indices[::-1]
                        out.write('f '+' '.join(map(str,indices))+'\n')
                first+=4*len(xy)
        assets.append({'id':identifier,'path':f'{directory.name}/{asset.name}'})
    return assets,round(total,2)
