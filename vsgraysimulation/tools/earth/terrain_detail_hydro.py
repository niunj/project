"""Build water surfaces and surveyed-line-supported bridge decks in a terrain chart."""

import math

import numpy as np
from PIL import Image
from scipy.ndimage import binary_closing, label, map_coordinates
from shapely import constrained_delaunay_triangles
from shapely.geometry import Point

from build_terrain_region import read
from kaikoura_pilot_roads import scene_rgb
from prepare_coastal_terrain import dump
from terrain_detail_features import mask_geometries, parts
from terrain_feature_recognition import feature_id
from terrain_photo_registration import OrthophotoWindow


def surface_samples(chart, field, xy):
    return chart.sample(field, xy[:, 0], xy[:, 1])


def water_surface(directory, chart, evidence, plot, inputs, inventory, options):
    directory.mkdir()
    (directory/'water.mtl').write_text('newmtl river\nKd 0.083 0.186 0.207\n'
                                     'Ks 0.24 0.24 0.24\nNs 160\n')
    boundaries, assets = [], []
    for geometry, attrs in inputs:
        # Cropping to the authoring rectangle preserves the exact shared seam.
        for polygon in parts(geometry.intersection(plot), {'Polygon'}):
            if polygon.area < 5.:
                continue
            boundaries.append(polygon)
            mask = mask_geometries([polygon], chart)
            samples = np.count_nonzero(mask)
            key = attrs.get(options.get('id_field', 'osm_id'))
            if key is not None:
                key = f'{key}/{feature_id("part", polygon)}'
            name = attrs.get('name')
            if samples < 6:
                inventory.add('water', polygon, 'review', 'mapped water narrower than height grid', key=key, name=name)
                continue
            if chart.mean_sea is not None and np.count_nonzero(mask & ~evidence.land) >= .68*samples:
                inventory.add('water', polygon, 'existing-water', 'mapped water and connected coastal water mask',
                              key=key, name=name)
                continue
            vertices = np.asarray(polygon.exterior.segmentize(max(1., chart.transform.a)).coords)[:, :2]
            bank = chart.ground_at(*vertices.T)
            finite = np.isfinite(bank)
            level_field = options.get('level_field', 'level_local_m')
            if attrs.get(level_field) is not None:
                surveyed_level = float(attrs[level_field])
                centre = np.zeros(2)
                plane = np.array([surveyed_level, 0., 0.])
                basis = 'mapped shoreline and supplied local water level'
            elif finite.sum() >= 6:
                # Fit a level or gently graded water surface to the lower bank
                # envelope. Steep or strongly nonplanar reaches stay reviewable.
                vertices, bank = vertices[finite], bank[finite]
                centre = vertices.mean(axis=0)
                basis = 'mapped shoreline and DTM bank envelope; water level inferred'
                points = np.column_stack((np.ones(len(vertices)), vertices-centre))
                plane = np.linalg.lstsq(points, bank, rcond=None)[0]
                errors = bank-points@plane
                plane[0] += np.quantile(errors, .30)
                if np.linalg.norm(plane[1:]) > .065 or np.quantile(np.abs(errors), .85) > 2.2:
                    inventory.add('water', polygon, 'review', 'bank profile requires a surveyed local water level',
                                  key=key, name=name)
                    continue
            else:
                inventory.add('water', polygon, 'review', 'too few valid bank elevations', key=key, name=name)
                continue
            if not np.isfinite(plane).all():
                raise ValueError('Non-finite water elevation')
            # The land depth test still applies, so a mapped-area disagreement
            # does not erase banks or make the underlying terrain non-solid.
            centre_of_area = np.asarray(polygon.representative_point().coords[0])
            water_at_centre = float(plane[0]+(centre_of_area-centre)@plane[1:])
            identifier = inventory.add('water', polygon, 'display', basis, key=key, name=name,
                                       local_level_m=round(water_at_centre, 3))
            path = directory/f'{identifier}.obj'
            with path.open('w') as out:
                out.write('mtllib water.mtl\nusemtl river\n')
                index = 1
                for tri in constrained_delaunay_triangles(polygon).geoms:
                    coords = np.asarray(tri.exterior.coords)[:3, :2]
                    if not tri.exterior.is_ccw:
                        coords = coords[::-1]
                    height = .035+plane[0]+(coords-centre)@plane[1:]
                    for (x,n),y in zip(coords,height):
                        out.write(f'v {x:.5f} {y:.5f} {-n:.5f}\n')
                    out.write(f'f {index} {index+1} {index+2}\n')
                    index += 3
            assets.append({'id': identifier, 'path': f'{directory.name}/{path.name}'})
    return boundaries, assets


class BridgeMesh:
    def __init__(self, out, xz, material_file='bridge.mtl'):
        self.out = out
        self.xz = xz
        self.offset = 1
        self.out.write(f'mtllib {material_file}\n')

    def beam(self, centre, side, width, bottom, top, material, deck_uv=None):
        half_width=np.broadcast_to(width,(len(centre),))[:,None]*.5
        points = np.stack((centre-side*half_width, centre+side*half_width), axis=1)
        self.out.write(f'usemtl {material}\n')
        for left_right, low, high in zip(points, bottom, top):
            for (x,n),y in zip(left_right[[0,1,1,0]], (low,low,high,high)):
                self.out.write(f'v {x-self.xz[0]:.5f} {y:.5f} {self.xz[1]-n:.5f}\n')
        if deck_uv is not None:
            for u,v in deck_uv(points.reshape(-1,2)):
                self.out.write(f'vt {u:.8f} {v:.8f}\n')
        def face(indices, uv=None):
            values=[str(self.offset+index) for index in indices]
            if uv:
                values=[f'{position}/{texture}' for position,texture in zip(values,uv)]
            self.out.write('f '+' '.join(reversed(values))+'\n')
        face((0,1,2,3))
        for i in range(len(centre)-1):
            for side_id in range(4):
                a,b = 4*i+side_id,4*i+(side_id+1)%4
                if deck_uv is not None and side_id==2:
                    self.out.write('usemtl deck\n')
                    face((a+4,b+4,b,a),(2*i+4,2*i+3,2*i+1,2*i+2))
                    self.out.write(f'usemtl {material}\n')
                else:
                    face((a+4,b+4,b,a))
        end = 4*(len(centre)-1)
        face((end+3,end+2,end+1,end))
        self.offset += 4*len(centre)


def bridge_deck_photo(terrain, document, xy, side, width, spacing, output):
    """Project the authoritative orthophoto in the same chart as the road tiles."""
    half_width=np.broadcast_to(width,(len(xy),))[:,None]*.5
    corners=np.vstack((xy-half_width*side,xy+half_width*side))
    step=max(.05,spacing,float(np.ptp(corners,axis=0).max())/3072.)
    west,south=np.floor(corners.min(axis=0)/step)*step-2*step
    east,north=np.ceil(corners.max(axis=0)/step)*step+2*step
    photo=scene_rgb(terrain,document,(west,-north,east,-south),step,require_coverage=False)
    photo.save(output,compress_level=3)
    size=np.array(photo.size)*step
    origin=np.array([west,north-size[1]])
    return lambda points:(points-origin)/size


def register_deck_edges(photo, xy, side, width):
    """Prefer continuous edges near the mapped deck; require independent support on each side."""
    section=slice(max(1,len(xy)//7),-max(1,len(xy)//7))
    xy,side=xy[section],side[section]
    if len(xy)<6:
        return np.zeros(2)
    offsets=np.arange(-6,7)*max(.08,min(.24,width*.025))
    step=max(.12,min(.28,width*.06))
    changes=[]
    for sign in (-1,1):
        edge=xy[None,:,:]+side[None,:,:]*(sign*width*.5+offsets[:,None,None])
        inner=photo.sample(edge-side*sign*step)
        outer=photo.sample(edge+side*sign*step)
        gradient=np.linalg.norm(np.nan_to_num(inner-outer),axis=-1)/np.sqrt(3.)
        valid=np.isfinite(inner+outer).all(axis=-1)&(inner.max(axis=-1)>.07)&(outer.max(axis=-1)>.04)
        scores=np.median(np.minimum(gradient,.32)*valid,axis=1)
        best=int(np.argmax(scores-.013*np.abs(offsets)))
        continuous=np.mean((gradient[best]>.058)&valid[best])
        gain=scores[best]-scores[len(offsets)//2]
        changes.append(offsets[best] if scores[best]>.064 and gain>.023 and continuous>=.62 else 0.)
    return np.array(changes)


def bridge_photo_support(terrain, document, xy, side, width, spacing):
    if spacing > .45:
        return None
    pad = width*1.4+2.
    x0,n0 = xy.min(axis=0)-pad
    x1,n1 = xy.max(axis=0)+pad
    step=max(.12,spacing)
    photo=np.asarray(scene_rgb(terrain,document,(x0,-n1,x1,-n0),step,require_coverage=False),
                     dtype=np.float32)/255.
    def strip(offsets):
        positions=xy[None,:,:]+side[None,:,:]*(width*np.asarray(offsets)[:,None,None])
        cols=(positions[...,0]-x0)/step-.5
        rows=(n1-positions[...,1])/step-.5
        sample=np.stack([map_coordinates(channel,[rows,cols],order=1,mode='constant',cval=np.nan)
                         for channel in np.moveaxis(photo,-1,0)],axis=-1)
        return sample.mean(axis=0)
    center=strip([-.24,0.,.24])
    left=strip([-.92,-.76,-.63])
    right=strip([.63,.76,.92])
    gradient1=center-left
    gradient2=center-right
    contrast=np.minimum(np.linalg.norm(gradient1,axis=1),np.linalg.norm(gradient2,axis=1))/math.sqrt(3.)
    cosine=np.sum(gradient1*gradient2,axis=1)
    valid=np.isfinite(contrast)&(center.max(axis=1)>.12)&(left.max(axis=1)>.04)&(right.max(axis=1)>.04)
    matches=valid & (contrast>.052) & (cosine>.003)
    # Require contrast on both edges across the span, including the middle.
    # A map tag and an elevated survey return cannot by themselves pass this gate.
    interior=slice(max(1,len(xy)//9),-max(1,len(xy)//9))
    matched=matches[interior]
    if not len(matched) or matched.mean()<.54:
        return None
    segments,count=label(binary_closing(matched,iterations=1))
    longest=max(np.bincount(segments)[1:],default=0) if count else 0
    if longest < .38*len(matched) or not matched[len(matched)//4:len(matched)*3//4+1].any():
        return None
    return {'edge_support':round(float(matched.mean()),3),'median_contrast':round(float(np.median(contrast[matches])),3)}


def approach_centreline(endpoint, forward, roads, maximum=32.):
    """Follow mapped road connections outward from the bridge end."""
    remaining=list(roads)
    sampled=[endpoint]
    extent=0.
    while remaining and extent<maximum:
        point=Point(sampled[-1])
        connections=[]
        for index,line in enumerate(remaining):
            gap=line.distance(point)
            if gap>.85:
                continue
            station=line.project(point)
            for sign in (-1.,1.):
                available=station if sign<0. else line.length-station
                if available<1.0:
                    continue
                look=np.array(line.interpolate(station+sign*min(3.,available)).coords[0])-sampled[-1]
                direction=look/max(np.linalg.norm(look),.001)
                alignment=float(forward@direction)
                if alignment>.87:
                    connections.append((alignment-.18*gap,index,station,sign,available))
        if not connections:
            break
        _,index,station,sign,available=max(connections)
        line=remaining.pop(index)
        distance=min(available,maximum-extent)
        previous=len(sampled)
        for step in np.linspace(0.,distance,max(2,int(math.ceil(distance))+1))[1:]:
            sampled.append(np.array(line.interpolate(station+sign*step).coords[0]))
        extent+=distance
        turn=sampled[-1]-sampled[max(previous-1,len(sampled)-3)]
        forward=turn/max(np.linalg.norm(turn),.001)
    return np.array(sampled)


def surveyed_approach(chart, height, plot, endpoint, forward, deck_level, roads):
    if height is None or not roads:
        return None
    xy=approach_centreline(endpoint,forward,roads)
    if len(xy)<8 or not plot.covers(Point(xy[-1])):
        return None
    distance=np.r_[0.,np.cumsum(np.linalg.norm(np.diff(xy,axis=0),axis=1))]
    ground=chart.ground_at(*xy.T)
    above=surface_samples(chart,height,xy)
    if not np.isfinite(ground[:4]+above[:4]).all() or np.median(above[:4])<.65:
        return None
    join=np.flatnonzero((distance[1:]>=6.) & (above[:-1]<.35) & (above[1:]<.35))
    if not len(join):
        return None
    end=int(join[0])+1
    distance,ground,above=distance[:end+1],ground[:end+1],above[:end+1]
    source=ground+above
    if not np.isfinite(source).all() or abs(source[0]-deck_level)>.55:
        return None
    fraction=distance/distance[-1]
    linear=deck_level+(ground[-1]-deck_level)*fraction
    # Limit to a measured corridor and tie into its measured grade. Smooth
    # out isolated laser returns without changing the original road terrain.
    fit=np.linalg.lstsq((fraction*(1.-fraction))[:,None],source-linear,rcond=None)[0][0]
    top=linear+fit*fraction*(1.-fraction)
    if np.quantile(np.abs(top-source),.85)>.36 or np.max(np.abs(np.gradient(top,distance)))>.18:
        return None
    return xy[:end+1],top


def bridge_bank_join(path, chart, evidence, xy, side, widths, underside, on_span):
    """Fit a display-only wing surface inside the supported approach footprint."""
    shore=evidence.land.astype(np.float32)
    faces=[]
    for handedness in (-1,1):
        edge=xy+side*(handedness*(widths[:,None]/2.-.07))
        ground=chart.ground_at(*edge.T)
        land=surface_samples(chart,shore,edge)>.94
        clearance=underside-ground
        eligible=~on_span & land & np.isfinite(ground) & (clearance>-.10) & (clearance<1.6)
        top=underside+.045
        base=np.minimum(ground-.08,top)
        changes=np.flatnonzero(np.diff(np.r_[False,eligible,False]))
        for start,stop in changes.reshape(-1,2):
            span=slice(start,stop)
            arc=np.r_[0.,np.cumsum(np.linalg.norm(np.diff(edge[span],axis=0),axis=1))]
            fade=np.clip((.10+np.minimum(arc,arc[-1]-arc))/1.6,0.,1.)
            # Taper the two display ends into the existing underside instead
            # of introducing a new vertical cut at the last valid DTM sample.
            lower=top[span]+(base[span]-top[span])*fade
            for i in range(start,stop-1):
                j=i+1
                if max(clearance[i],clearance[j])<.08:
                    continue
                face=[(edge[i],lower[i-start]),(edge[j],lower[j-start]),(edge[j],top[j]),(edge[i],top[i])]
                faces.append(face[::-1] if handedness>0 else face)
    if not faces:
        return False
    material=path.with_suffix('.mtl')
    material.write_text('newmtl footing\nKd .36 .35 .32\nKs .025 .025 .025\nNs 1\n',encoding='utf-8')
    with path.open('w') as out:
        out.write(f'mtllib {material.name}\nusemtl footing\n')
        for index,face in enumerate(faces):
            for (x,n),height in face:
                out.write(f'v {x:.5f} {height:.5f} {-n:.5f}\n')
            i=4*index+1
            out.write(f'f {i} {i+1} {i+2} {i+3}\n')
    return True


def bridge_models(directory, terrain, chart, evidence, plot, bridges, inventory, options, provenance, road_sources=(),
                  bank_profiles=None):
    directory.mkdir()
    (directory/'bridge.mtl').write_text('newmtl concrete\nKd 0.38 0.37 0.34\nKs 0.03 0.03 0.03\nNs 17\n'
                                       'newmtl rail\nKd 0.51 0.53 0.53\nKs 0.05 0.05 0.05\nNs 28\n')
    records = []
    display_joins = []
    exclusion = []
    document=read(terrain/'coast.vscene.json')
    roads=[(line,attrs) for geometry,attrs in road_sources for line in parts(geometry,{'LineString'})]
    for geometry, attrs in bridges:
        for line in parts(geometry, {'LineString'}):
            if line.length < 5. or not plot.intersects(line):
                continue
            identifier = feature_id('bridge', line, attrs.get(options.get('id_field', 'osm_id')))
            name = attrs.get('name')
            basis = 'mapped bridge with paired DSM deck profile'
            def review(reason):
                inventory.add('bridge', line, 'review', reason, key=identifier, name=name)
            if not plot.buffer(1.e-8).covers(line):
                review('mapped span is clipped by the authoring bounds')
                continue
            if line.length > 300.:
                review('long or complex span needs an engineered deck profile')
                continue
            way_type = attrs.get('highway', '')
            default_width = (2.1 if way_type in {'footway','cycleway','path','pedestrian'} else
                             4.2 if 'railway' in attrs else 7.6)
            width = attrs.get(options.get('width_field', 'width'))
            try:
                width = float(str(width).removesuffix(' m'))
                if not 1.2 <= width <= 32.:
                    raise ValueError
                width_evidence = 'mapped width attribute'
            except (TypeError,ValueError):
                width, width_evidence = default_width, 'inferred from the bridge class'
            fraction = np.linspace(0., 1., max(5,math.ceil(line.length/1.3)+1))
            xy = np.array([point.coords[0][:2] for point in line.interpolate(fraction, normalized=True)])
            tangent = np.gradient(xy, axis=0)
            side = tangent[:, [1,0]]*[-1,1]/np.maximum(np.linalg.norm(tangent,axis=1)[:,None],.001)
            spacing=provenance['ortho_source_m']
            proof=bridge_photo_support(terrain,document,xy,side,width,spacing)
            if proof is None and width_evidence=='inferred from the bridge class':
                for factor in (1.15,1.32,1.50,1.65,.85):
                    candidate=width*factor
                    proof=bridge_photo_support(terrain,document,xy,side,candidate,spacing)
                    if proof is not None:
                        width=candidate
                        width_evidence='width estimated from visible deck edges'
                        break
            if proof is None:
                review('continuous deck and both edges not confirmed in the orthophoto')
                continue
            edge_offsets=np.zeros(2)
            if width>=3. and spacing<=.30:
                window=OrthophotoWindow(terrain,document,line.buffer(width+3.).bounds,max(.09,spacing))
                edge_offsets=register_deck_edges(window,xy,side,width)
            ground = chart.ground_at(*xy.T)
            if not np.isfinite(ground).all():
                review('incomplete bare-earth profile')
                continue
            deck_field = options.get('deck_field', 'deck_local_m')
            if attrs.get(deck_field) is not None:
                top = np.full(len(xy),float(attrs[deck_field]))
                basis = 'mapped bridge and supplied local deck elevation'
            elif evidence.height is not None:
                # A narrow centre strip avoids trees and water beside the span.
                samples = []
                for fraction_of_width in (0., -.22, .22):
                    offset = xy+side*(width*fraction_of_width)
                    samples.append(chart.ground_at(*offset.T)+surface_samples(chart,evidence.height,offset))
                samples = np.array(samples)
                valid = np.any(np.isfinite(samples), axis=0)
                if valid.sum() < .70*len(xy) or not valid.any():
                    review('too few supported DSM deck samples')
                    continue
                top = np.interp(fraction,fraction[valid],np.nanmedian(samples[:,valid],axis=0))
                # A robust low-degree fit bridges isolated high objects on the deck.
                keep = np.ones(len(top),dtype=bool)
                for _ in range(3):
                    fit = np.polynomial.polynomial.polyfit(fraction[keep],top[keep],2)
                    fitted = np.polynomial.polynomial.polyval(fraction,fit)
                    keep = np.abs(top-fitted) <= max(.32,np.median(np.abs(top-fitted))*2.5)
                    if keep.sum() < 3:
                        break
                if np.quantile(np.abs(top-fitted),.75) > .9:
                    review('DSM does not support a coherent deck profile')
                    continue
                top = fitted
            else:
                review('bridge deck requires DSM or a local elevation attribute')
                continue
            clearance = top-ground
            if (not np.isfinite(top).all() or np.max(np.abs(np.gradient(top, fraction*line.length)))>.22
                    or np.quantile(clearance,.55)<.80 or np.min(clearance)<-.60):
                review('deck clearance or grade is inconsistent with verified terrain')
                continue
            centre=xy[len(xy)//2].copy()
            approaches=[]
            # Keep railway and walkway decks independent from adjacent road lanes.
            drive_classes={'primary','secondary','tertiary','trunk','residential','unclassified'}
            if way_type in drive_classes:
                neighbours=[road for road,attributes in roads if attributes.get('highway') in drive_classes
                            and (attributes.get('name')==name or attributes.get('highway')==way_type)]
                for start,direction in ((True,-tangent[0]),(False,tangent[-1])):
                    endpoint=0 if start else -1
                    candidate=surveyed_approach(chart,evidence.height,plot,xy[endpoint],
                                              direction/np.linalg.norm(direction),top[endpoint],neighbours)
                    if candidate is None:
                        continue
                    approach, grade = candidate
                    approaches.append(round(float(np.linalg.norm(np.diff(approach,axis=0),axis=1).sum()),2))
                    if start:
                        xy=np.vstack((approach[:0:-1],xy))
                        top=np.r_[grade[:0:-1],top]
                    else:
                        xy=np.vstack((xy,approach[1:]))
                        top=np.r_[top,grade[1:]]
                tangent=np.gradient(xy,axis=0)
                side=tangent[:,[1,0]]*[-1,1]/np.maximum(np.linalg.norm(tangent,axis=1)[:,None],.001)
            on_span=np.array([line.distance(Point(point))<.05 for point in xy])
            span_indices=np.flatnonzero(on_span)
            approach_taper=np.interp(np.arange(len(xy)),span_indices,np.ones(len(span_indices)),left=0.,right=0.)
            if span_indices[0]>0:
                approach_taper[:span_indices[0]]=np.linspace(0.,1.,span_indices[0]+1)[:-1]
            if span_indices[-1]+1<len(xy):
                approach_taper[span_indices[-1]+1:]=np.linspace(1.,0.,len(xy)-span_indices[-1])[1:]
            fitted_xy=xy+side*(np.mean(edge_offsets)*approach_taper[:,None])
            widths=width+(edge_offsets[1]-edge_offsets[0])*approach_taper
            if bank_profiles is not None and way_type in drive_classes:
                bank_profiles.append((fitted_xy,side,widths,top))
            identity = inventory.add('bridge',line,'reconstructed',f'orthophoto with visible deck; {basis}',key=identifier,name=name,
                                     width_m=round(float(np.median(widths[on_span])),2),width_evidence=width_evidence,
                                     span_m=round(line.length,2),median_clearance_m=round(float(np.median(clearance)),2),
                                     orthophoto=proof,deck_surface='orthophoto projected in the same chart as the road',
                                     measured_approaches_m=approaches,
                                     photo_edge_offsets_m=edge_offsets.tolist())
            path = directory/f'{identity}.obj'
            deck=path.with_name(f'{identity}-deck.png')
            deck_uv=bridge_deck_photo(terrain,document,fitted_xy,side,widths,spacing,deck)
            material=path.with_suffix('.mtl')
            # Match dry asphalt at the join. A low Phong exponent maps to a
            # broad, subdued lobe in the existing voxel material importer.
            material.write_text((directory/'bridge.mtl').read_text()+
                                f'newmtl deck\nKd 1 1 1\nKs .025 .025 .025\nNs 1\nmap_Kd {deck.name}\n')
            deck_thickness = .42 if width>=4. else .30
            with path.open('w') as out:
                mesh = BridgeMesh(out,centre,material.name)
                mesh.beam(fitted_xy, side, widths, top-deck_thickness, top, 'concrete',deck_uv=deck_uv)
                for sign in (-1,1):
                    edge = fitted_xy+side*(sign*(widths[:,None]/2-.10))
                    rails, normals, rail_top = edge[on_span], side[on_span], top[on_span]
                    mesh.beam(rails, normals, .16, rail_top+.83, rail_top+.99, 'rail')
                    for index in range(0,len(rails)-1,2):
                        span = slice(index,index+2)
                        posts = rails[span].copy()
                        posts[1] = posts[0]+(posts[1]-posts[0])*.11
                        mesh.beam(posts, normals[span], .16, rail_top[span]-.04, rail_top[span]+.86, 'rail')
            records.append({'id':identity,'obj':path.name,'position_m':[float(centre[0]),0.,-float(centre[1])],
                            'voxel_size_m':.22,'fill_interior':False,'height_evidence':basis,'visual_surface_texels':True})
            join=path.with_name(f'{identity}-bank.obj')
            if approaches and bridge_bank_join(join,chart,evidence,fitted_xy,side,widths,top-deck_thickness,on_span):
                display_joins.append({'id':f'{identity}-bank','path':f'{directory.name}/{join.name}'})
                inventory.features[identity]['properties']['bank_finish']='display-only approach fitted to local DTM'
            exclusion.append(type(line)(fitted_xy).buffer(float(np.max(widths))*.60))
    manifest = directory/'models.json'
    dump(manifest, {'anchor':provenance['anchor'],'objects':records,'display_joins':display_joins})
    return manifest, len(records), exclusion
