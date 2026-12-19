"""Sample a prepared orthophoto in its local east/north coordinates."""

import numpy as np
from scipy.ndimage import map_coordinates
from shapely.affinity import translate

from kaikoura_pilot_roads import scene_rgb


class OrthophotoWindow:
    def __init__(self, terrain, document, bounds, step, **options):
        west, south, east, north = bounds
        self.west, self.north, self.step = west, north, step
        # Make the physical bounds an integral multiple of the sampling step.
        # This avoids a different rounding of the last pixel in the UV projection.
        east = west + max(1,np.ceil((east-west)/step))*step
        south = north - max(1,np.ceil((north-south)/step))*step
        self.image = np.asarray(scene_rgb(terrain,document,(west,-north,east,-south),
                                          step,require_coverage=False,**options),dtype=np.float32)/255.

    def sample(self, positions):
        coords = [(self.north-positions[...,1])/self.step-.5,
                  (positions[...,0]-self.west)/self.step-.5]
        return np.stack([map_coordinates(band,coords,order=1,mode='constant',cval=np.nan)
                         for band in np.moveaxis(self.image,-1,0)],axis=-1)


def register_roof(outline, photo, height_at, other_outlines):
    """Translate a mapped roof only when several facades and the DSM corroborate it."""
    p = np.asarray(outline.exterior.coords)
    edges = np.diff(p,axis=0)
    lengths = np.linalg.norm(edges,axis=1)
    sites, sides, weights = [], [], []
    for start, edge, length in zip(p,edges,lengths):
        if length < 1.7:
            continue
        for point in start+np.linspace(.16,.84,max(3,min(20,round(length/.7))))[:,None]*edge:
            sites.append(point)
            sides.append(np.array([edge[1],-edge[0]])/length*(1 if outline.exterior.is_ccw else -1))
            weights.append(1./np.sqrt(length))
    if len(sites) < 12:
        return outline, None
    sites, sides, weights = np.asarray(sites),np.asarray(sides),np.asarray(weights)
    offsets = np.array([(0.,0.)]+[(x,n) for x in (-1.2,-.8,-.4,0.,.4,.8,1.2)
                       for n in (-1.2,-.8,-.4,0.,.4,.8,1.2) if .3<=np.hypot(x,n)<=1.25])
    points = sites[None,:,:]+offsets[:,None,:]
    inside = photo.sample(points-.28*sides)
    outside = photo.sample(points+.28*sides)
    valid = np.isfinite(inside+outside).all(axis=-1) & (inside.max(axis=-1)>.06) & (outside.max(axis=-1)>.06)
    contrast = np.linalg.norm(np.nan_to_num(inside-outside),axis=-1)/np.sqrt(3.)
    scores = np.average(np.clip(contrast,0.,.26)*valid,axis=1,weights=weights)
    # A change must explain perpendicular boundaries as well as the longest edge.
    for choice in np.argsort(scores)[-1:0:-1]:
        if choice==0:
            break
        correction = offsets[choice]
        if scores[choice] < max(.057,scores[0]+.016,scores[0]*1.24):
            break
        for component in (0,1):
            axis = np.abs(sides[:,component])>.62
            if axis.sum()<4 or np.mean((contrast[choice]-contrast[0])[axis])<.008:
                break
        else:
            inside_sites = sites-sides*.60
            a,b = height_at(inside_sites),height_at(inside_sites+correction)
            if np.mean(np.isfinite(b)&(b>=1.9)) < max(.66,np.mean(np.isfinite(a)&(a>=1.9))-.05):
                continue
            fitted = translate(outline,*correction)
            if any(fitted.intersection(other).area > max(.4,outline.intersection(other).area+.2)
                   for other in other_outlines if fitted.intersects(other)):
                continue
            return fitted, {'delta_east_north_m':correction.tolist(),
                            'boundary_contrast_before':round(float(scores[0]),4),
                            'boundary_contrast_after':round(float(scores[choice]),4)}
    return outline,None
