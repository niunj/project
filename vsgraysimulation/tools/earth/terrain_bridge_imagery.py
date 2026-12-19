"""Recover the visible approach slopes beneath registered bridge decks."""

from dataclasses import dataclass
from math import ceil, floor

import numpy as np
from rasterio.features import rasterize
from rasterio.transform import from_origin
from scipy.ndimage import binary_dilation, binary_propagation, distance_transform_edt, gaussian_filter, map_coordinates
from scipy.spatial import cKDTree
from shapely.geometry import Polygon, box

from terrain_photo_registration import OrthophotoWindow


@dataclass
class BankTexture:
    west: float
    north: float
    step: float
    pixels: np.ndarray

    @property
    def extent(self):
        h,w=self.pixels.shape[:2]
        return box(self.west,self.north-h*self.step,self.west+w*self.step,self.north)


def bridge_bank_textures(terrain, document, chart, evidence, plot, profiles, pavement, source_step):
    repairs=[]
    if not profiles:
        return repairs
    step=max(.10,source_step)
    land=evidence.land.astype(np.float32)
    bank=binary_dilation(evidence.slope>.12).astype(np.float32)
    for xy,side,widths,top in profiles:
        median_width=float(np.median(widths))
        donor_radius=np.clip(1.15*median_width+2.5,8.,24.)
        side_points=side*(widths[:,None]*.5)
        deck=Polygon(np.vstack((xy-side_points,(xy+side_points)[::-1]))).buffer(.22).intersection(plot)
        if deck.is_empty:
            continue
        vicinity=deck.buffer(donor_radius+2.)
        west,south,east,north=vicinity.intersection(plot).bounds
        window=OrthophotoWindow(terrain,document,(west,south,east,north),step)
        shape=window.image.shape[:2]
        transform=from_origin(west,north,step,step)
        projected=rasterize([deck],out_shape=shape,transform=transform).astype(bool)
        if not np.any(projected):
            continue
        ground_xy=np.stack(np.meshgrid(west+(np.arange(shape[1])+.5)*step,north-(np.arange(shape[0])+.5)*step),axis=-1)
        x,n=np.moveaxis(ground_xy,-1,0)
        ground=chart.ground_at(x.ravel(),n.ravel()).reshape(shape)
        support=chart.sample(land,x.ravel(),n.ravel()).reshape(shape)>.90
        slope=chart.sample(bank,x.ravel(),n.ravel()).reshape(shape)>.5
        # Resample the registered longitudinal grade across the full deck width.
        length=np.r_[0.,np.cumsum(np.linalg.norm(np.diff(xy,axis=0),axis=1))]
        stations=np.linspace(0.,length[-1],ceil(length[-1]/.30)+1)
        centers=np.column_stack([np.interp(stations,length,column) for column in xy.T])
        near_edge=distance_transform_edt(~projected)*step
        reach=min(6.,median_width*.60)
        search=near_edge<=reach
        indices=cKDTree(centers).query(ground_xy[search])[1]
        clearance=np.zeros(shape,dtype=np.float32)
        clearance[search]=np.interp(stations[indices],length,top)-ground[search]
        target=projected & slope
        above=None
        if evidence.height is not None:
            above=chart.sample(evidence.height,x.ravel(),n.ravel()).reshape(shape)
            vegetation=chart.sample(evidence.green,x.ravel(),n.ravel()).reshape(shape)
            # A deck can project beyond the fitted edge in the ortho mosaic.
            # Extend only along returns that connect to the measured deck
            # and agree with its height. Ground paths and bank vegetation
            # are excluded from the additional margin.
            raised=search & support & (clearance>1.) & (above>1.2)
            raised &= (np.abs(above-clearance)<1.9) & (vegetation<.38)
            # A low, nearly flat bank can carry the same false road image as
            # its slope. Paired height evidence still identifies the deck.
            target |= binary_propagation(projected,mask=projected|raised) & raised
        target &= support & (clearance>.65)
        if np.count_nonzero(target)*step**2<.4:
            continue
        nearby=[feature for feature in pavement if feature.intersects(vicinity)]
        roads=rasterize(nearby,out_shape=shape,transform=transform).astype(bool) if nearby else np.zeros(shape,dtype=bool)
        photo=window.image
        donors=support & ~roads & (distance_transform_edt(~(projected|target))*step>.70)
        donors &= (photo.max(axis=2)>.20) & (photo.max(axis=2)<.79)
        if above is not None:
            donors &= (above<.60) | ~np.isfinite(above)
        if np.count_nonzero(donors)*step**2<2.:
            continue
        distance,nearest=distance_transform_edt(~donors,return_indices=True)
        selected=target & (distance*step<donor_radius)
        rows,cols=np.nonzero(selected)
        nearest_rows,nearest_cols=nearest[:,rows,cols]
        # Continue the nearby material away from the deck, using actual
        # orthophoto texture. Only read confirmed land beyond the road edge.
        mapped_rows=np.clip(nearest_rows+np.rint(.55*(nearest_rows-rows)).astype(int),0,shape[0]-1)
        mapped_cols=np.clip(nearest_cols+np.rint(.55*(nearest_cols-cols)).astype(int),0,shape[1]-1)
        valid=donors[mapped_rows,mapped_cols]
        u=np.where(valid,mapped_rows,nearest_rows)
        v=np.where(valid,mapped_cols,nearest_cols)
        sigma=max(1.,.55/step)
        support_weight=gaussian_filter(donors.astype(np.float32),sigma)
        source=gaussian_filter(photo*donors[...,None],(sigma,sigma,0))
        source/=np.maximum(support_weight[...,None],1.e-4)
        detail=np.clip(photo[u,v]-source[u,v],-.06,.06)
        texture=np.clip(.65*source[u,v]+.35*source[nearest_rows,nearest_cols]+detail,0.,1.)
        patch=np.zeros((*shape,4),dtype=np.float32)
        alpha=np.clip(distance_transform_edt(target)[rows,cols]*step/.30,0.,1.)
        alpha*=np.clip((clearance[rows,cols]-.65)/.34,0.,1.)
        alpha*=np.clip((donor_radius-distance[rows,cols]*step)/1.4,0.,1.)
        patch[rows,cols,:3]=texture*alpha[:,None]
        patch[rows,cols,3]=alpha
        if np.any(alpha>.1):
            repairs.append(BankTexture(west,north,step,patch))
    return repairs


def apply_bridge_bank_textures(rgb, transform, site, repairs):
    changed=0
    height,width=rgb.shape[:2]
    for patch in repairs:
        clip=site.intersection(patch.extent)
        if clip.is_empty or clip.area==0.:
            continue
        west,south,east,north=clip.bounds
        c0,r0=(~transform)*(west,north)
        c1,r1=(~transform)*(east,south)
        cols=np.arange(max(0,floor(c0)),min(width,ceil(c1)))
        rows=np.arange(max(0,floor(r0)),min(height,ceil(r1)))
        coord_x=transform.c+(cols+.5)*transform.a
        coord_n=transform.f+(rows+.5)*transform.e
        sample=np.meshgrid((coord_x-patch.west)/patch.step-.5,(patch.north-coord_n)/patch.step-.5)
        overlay=np.stack([map_coordinates(channel,sample[::-1],order=1,mode='constant',cval=0.)
                          for channel in np.moveaxis(patch.pixels,-1,0)],axis=-1)
        area=np.ix_(rows,cols)
        rgb[area]=np.rint(rgb[area]*(1.-overlay[...,3:])+255.*overlay[...,:3]).astype(np.uint8)
        changed+=int(np.count_nonzero(overlay[...,3]>.03))
    return changed
