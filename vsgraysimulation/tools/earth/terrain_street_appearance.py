"""Bind documented street photos and vehicle assets to terrain feature IDs."""

import json
import struct

import numpy as np
from PIL import Image, ImageOps


def load_appearance(path):
    if path is None:
        return {}, {}
    data=json.loads(path.read_text(encoding='utf-8'))
    def entries(section):
        return {key:dict(entry,path=(path.parent/entry['path']).resolve(strict=True))
                for key,entry in data.get(section,{}).items()}
    return entries('facades'),entries('vehicles')


def photo_wall(photo, panel, wall, outward, sample):
    """Rectify a photographed wall into its own facade atlas panel."""
    import cv2

    normal=np.asarray(sample['outward'],dtype=float)
    normal/=np.linalg.norm(normal)
    if normal@outward<.94 or wall[1]<.70*sample.get('minimum_span_m',0.):
        return None
    with Image.open(photo) as original:
        rgb=np.asarray(ImageOps.exif_transpose(original).convert('RGB'))
    quad=np.asarray(sample['quad'],dtype=np.float32)*np.array([rgb.shape[1],rgb.shape[0]],np.float32)
    horizontal=min(np.linalg.norm(quad[1]-quad[0]),np.linalg.norm(quad[2]-quad[3]))
    vertical=min(np.linalg.norm(quad[3]-quad[0]),np.linalg.norm(quad[2]-quad[1]))
    w=min(3*panel.width,max(panel.width,int(horizontal)))
    h=min(3*panel.height,max(panel.height,int(vertical)))
    target=np.float32([[0,0],[w-1,0],[w-1,h-1],[0,h-1]])
    matrix=cv2.getPerspectiveTransform(quad,target)
    rectified=cv2.warpPerspective(rgb,matrix,(w,h),flags=cv2.INTER_CUBIC)
    source_mask=np.ones(rgb.shape[:2],dtype='uint8')
    for polygon in sample.get('occlusions',[]):
        pixels=np.rint(np.asarray(polygon)*[rgb.shape[1],rgb.shape[0]]).astype('int32')
        cv2.fillPoly(source_mask,[pixels],0)
    valid=cv2.warpPerspective(source_mask,matrix,(w,h),flags=cv2.INTER_NEAREST).astype(bool)
    if wall[0]@np.array([-normal[1],normal[0]])<0.:
        rectified=rectified[:,::-1]
        valid=valid[:,::-1]
    if np.mean(valid)<.40:
        return None
    distance=cv2.distanceTransform(valid.astype('uint8'),cv2.DIST_L2,3)
    weight=np.clip(distance/7.,0.,1.)[...,None]
    obscured=np.ascontiguousarray((~valid).astype('uint8'))
    fill=cv2.inpaint(np.ascontiguousarray(rectified),obscured,5.,cv2.INPAINT_TELEA)
    depth=cv2.distanceTransform(obscured,cv2.DIST_L2,3)[...,None]
    # Estimate the finish at each storey's height from visible photo pixels.
    # Avoid baking the placeholder wall's cladding over occluded masonry.
    rows=np.flatnonzero(valid.sum(axis=1)>w*.22)
    if not len(rows):
        return None
    measured=np.stack([np.median(rectified[row,valid[row]],axis=0) for row in rows])
    band=np.column_stack([np.interp(np.arange(h),rows,channel) for channel in measured.T])
    neutral=cv2.GaussianBlur(band[:,None,:],(1,17),0)
    reliability=np.clip(1.-depth/max(30.,w*.11),.0,1.)
    restored=fill*reliability+neutral*(1.-reliability)
    result=rectified*weight+restored*(1.-weight)
    # A light, bounded luma correction restores local contrast lost to
    # resampling. Restrict it to verified pixels away from occlusion seams.
    luma=rectified.astype(np.float32)@[.2126,.7152,.0722]
    detail=np.clip(luma-cv2.GaussianBlur(luma,(0,0),1.1),-12.,12.)
    result+=.24*detail[...,None]*np.clip((distance-3.)/7.,0.,1.)[...,None]
    # Reduce the baked-in shade before the renderer lights the facade again.
    # Scale RGB together to preserve masonry and signage hues.
    luma=np.clip((result@[.2126,.7152,.0722])/255.,0.,1.)
    result*=1.+.55*(1.-luma[...,None])**2
    return Image.fromarray(np.rint(np.clip(result,0,255)).astype('uint8'))


def place_vehicle_asset(entry, car, output):
    """Place the source glTF hierarchy on the surveyed pavement with a new scene root."""
    with entry['path'].open('rb') as source:
        magic,version,_=struct.unpack('<4sII',source.read(12))
        length,kind=struct.unpack('<I4s',source.read(8))
        if magic!=b'glTF' or version!=2 or kind!=b'JSON':
            raise ValueError('Expected a binary glTF 2.0 vehicle')
        document=json.loads(source.read(length))
        remaining=source.read()
    low,high=np.asarray(entry['bounds'],dtype=float)
    axis=np.eye(3)
    if entry.get('source_long_axis')=='x':
        axis=np.array([[0.,0.,-1.],[0.,1.,0.],[1.,0.,0.]])
    center=.5*(low+high)
    center[1]=low[1]
    scale=np.array([car.width,entry.get('height_m', car.height),car.length])/(np.abs(axis)@(high-low))
    dx,dn=car.direction*entry['heading_sign']*entry.get('source_front_sign',1)
    # Column vectors convert glTF +X/+Y/+Z to lateral/up/forward.
    orientation=np.array([[-dn,0.,dx],[-car.slope[1],1.,car.slope[0]],[-dx,0.,-dn]])
    forward=entry['heading_sign']*entry.get('source_front_sign',1)
    orientation[1,[0,2]]*=forward
    matrix=np.eye(4)
    matrix[:3,:3]=(orientation*scale)@axis
    matrix[:3,3]=np.array([car.center[0],car.ground,-car.center[1]])-matrix[:3,:3]@center
    scene=document['scenes'][document.get('scene',0)]
    roots=scene['nodes']
    scene['nodes']=[len(document['nodes'])]
    document['nodes'].append({'name':'Survey-local vehicle pose','children':roots,'matrix':matrix.T.ravel().tolist()})
    color=np.clip(np.where(car.color<=.04045,car.color/12.92,((car.color+.055)/1.055)**2.4),.027,.76)
    for material in document.get('materials',[]):
        if material.get('name','').lower().startswith('paint'):
            pbr=material['pbrMetallicRoughness']
            pbr.pop('baseColorTexture',None)
            pbr['baseColorFactor']=[*color.tolist(),1.]
    encoding=json.dumps(document,separators=(',',':')).encode()
    encoding+=b' '*((-len(encoding))%4)
    with output.open('wb') as stream:
        stream.write(struct.pack('<4sII',b'glTF',2,20+len(encoding)+len(remaining)))
        stream.write(struct.pack('<I4s',len(encoding),b'JSON'))
        stream.write(encoding)
        stream.write(remaining)
