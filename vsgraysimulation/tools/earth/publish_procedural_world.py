"""Cook display-only procedural inputs from a published, registered survey."""
import argparse
import hashlib
import io
import math
import os
import shutil
import tempfile
from pathlib import Path

import numpy as np
import rasterio
from PIL import Image
from scipy.ndimage import gaussian_filter, map_coordinates

from build_terrain_region import read
from prepare_coastal_terrain import dump
from survey_contacts import roof_distance


def swatch(name, rgb, seed):
    """Deterministic sRGB surface finishes, decoupled from geo imagery."""
    size = 512 if name in ('siding','shutter','concrete','paving') else 128
    rng = np.random.default_rng(seed)
    y,x = np.mgrid[:size,:size]/size
    def noise(sigma):
        raw = gaussian_filter(rng.standard_normal(x.shape),sigma,mode='wrap')
        return raw/max(.001,raw.std())

    level = 1 + .012*noise(.45) + .012*noise(6)
    if name in ('siding','shutter'):
        along = x if name=='siding' else y
        phase = (along*(14 if name=='siding' else 29))%1
        level += .072*np.exp(-((phase-.21)/.071)**2)-.145*np.exp(-((phase-.10)/.075)**2)
        level -= .17*np.exp(-np.minimum(x,1-x)*135)
        level -= .16*np.exp(-y*9)+.19*np.exp(-(1-y)*14)
        level += .035*noise(1).mean(axis=0)*12.*y**3
        if name=='siding':
            rivet = np.hypot((phase-.48)*.28,(y*4+.5)%1-.5)
            level -= .23*(rivet<.012)
    elif name=='glazing':
        level += .35-.61*y-.29*(x<.055)-.31*(y<.11)
        level -= .16*np.exp(-((y-.56-.06*x)/.026)**2)
    elif name=='paving':
        joint = np.minimum(np.minimum(x,1-x),np.minimum(y,1-y))
        level += .069*noise(.6)+.03*noise(13)+.016*noise(38)
        level -= .34*np.exp(-joint*520)+.08*np.exp(-joint*54)
    elif name in ('stone','ice','bark','concrete'):
        level += .087*noise(.65)+.05*noise(3)+.081*noise(9)
        if name=='concrete':
            level -= .27*y*y+.21*(x<.005)
    return Image.fromarray(np.clip(level[...,None]*rgb,0,255).astype(np.uint8))


def publish_finishes(dest, rules):
    """Publish each encoded texture once, independent of scene and material overrides."""
    store = dest.parent.parent/'shared'/'procedural'
    store.mkdir(parents=True, exist_ok=True)
    materials = {}
    for index,(name,(rgb,rough,metal)) in enumerate(sorted(rules['materials'].items())):
        if not (0 <= rough <= 1 and 0 <= metal <= 1 and len(rgb)==3 and
                all(0 <= c <= 255 for c in rgb)):
            raise ValueError('invalid procedural finish')
        buf = io.BytesIO()
        swatch(name,rgb,rules['seed']+index).save(buf,format='PNG')
        data = buf.getvalue()
        path = store/(hashlib.sha256(data).hexdigest()+'.png')
        if not path.exists():
            with tempfile.NamedTemporaryFile(dir=store) as f:
                f.write(data)
                f.flush()
                os.chmod(f.name,0o644)
                try:
                    os.link(f.name,path)
                except FileExistsError:
                    pass  # Another publisher may have won the race.
        if path.read_bytes()!=data:
            raise ValueError('damaged shared texture '+str(path))
        materials[name] = dict(albedo=os.path.relpath(path,dest),roughness=rough,metalness=metal)
    return materials


def compile_halls(folder, anchor, objects, height, module):
    trace = folder/'roof-traces.json'
    if not trace.exists():
        return []
    source = read(trace)
    if source['anchor'] != anchor:
        raise ValueError('structure chart mismatch')
    halls = []
    for roof in source['roofs']:
        obj = objects.get(roof['id'])
        if not obj or obj['role']!='structure' or obj['physics']['motion']!='static':
            continue
        x,y,z = obj['position_m']
        if not np.allclose([x,z],roof['center_xz_m'],rtol=0,atol=.01):
            raise ValueError('moved footprint needs a new survey')
        length,width = roof['length_width_m']
        yaw = math.radians(roof['axis_deg'])
        c,s = math.cos(yaw),math.sin(yaw)
        ground = [float(height(x+c*u-s*v,z+s*u+c*v))
                  for v in (-width/2,width/2) for u in (-length/2,length/2)]
        if not np.isfinite(ground).all() or max(abs(h-y) for h in ground)>=25:
            raise ValueError('invalid surveyed support')
        halls.append(dict(id=obj['id'],center=[x,y,z],length=length,width=width,
                          yaw=yaw,eaves=roof['estimated_eaves_m'],module=module,ground=ground))
    return halls


def fit_aprons(src, manifest, objects, halls, height, land):
    """Keep slabs on the contiguous, neutral hardstand beyond each gable."""
    pages = []
    for asset in manifest['assets']:
        b = objects[asset['id']]['source']['earth']['coverage']
        with Image.open(src/asset['path']) as image:
            pages.append((b, np.asarray(image.convert('RGB'))))

    def evidence(x,z):
        color = np.zeros((*x.shape,3),np.float32)
        for b,page in pages:
            u = (x-b['min_x'])/(b['max_x']-b['min_x'])
            v = (z-b['min_z'])/(b['max_z']-b['min_z'])
            ok = (u>=0)&(u<1)&(v>=0)&(v<1)
            color[ok] = page[(v[ok]*page.shape[0]).astype(int),(u[ok]*page.shape[1]).astype(int)]
        return ((color.mean(axis=2)>129)&(color.max(axis=2)<221)&
                (np.ptp(color,axis=2)<55)&land(x,z))

    def fit(h,side):
        x,y,z = h['center']
        c,s = math.cos(h['yaw']), math.sin(h['yaw'])
        def world(across, depth):
            u,v = side*(h['length']*.5+depth),-side*across
            return x+c*u-s*v,z+s*u+c*v
        along = np.linspace(-.46,.46,23)*h['width']
        probes = np.arange(1.5,7.,.25)
        a,b = world(along[None,:],probes[:,None])
        valid = evidence(a,b)
        for other in halls:
            if other is h:
                continue
            spec = dict(center_xz_m=other['center'][::2],axis_deg=math.degrees(other['yaw']),
                        length_width_m=[other['length'],other['width']])
            valid[roof_distance(a,b,spec)<.4] = False
        stop = np.flatnonzero(valid.mean(axis=1)<.72)
        depth = probes[stop[0] if stop.size else -1]-.25
        if depth<2.:
            return None
        cols = max(4,round(h['width']/3.15)*4)
        rows = max(4,round(depth/3.)*4)
        a,b = world(np.linspace(-.5,.5,cols+1)[None,:]*h['width'],
                    np.linspace(0.,depth,rows+1)[:,None])
        heights = height(a,b)
        if (not land(a,b).all() or not np.isfinite(heights).all()
                or np.ptp(heights)>.84 or np.max(np.abs(heights-y))>.9):
            return None
        return dict(columns=cols,rows=rows,depth=float(depth),heights=heights.round(4).ravel().tolist())
    for h in halls:
        h['aprons']=[fit(h,side) for side in (-1,1)]


def compile_sites(src, manifest, objects, rules, halls, height, land):
    """Candidate lattice fixed in metres, filtered by actual occupancy and cover."""
    step = int(rules['site_spacing_m'])
    limit = int(rules['max_sites'])
    if step<4 or not 1<=limit<=20000:
        raise ValueError('invalid scatter limits')
    seeds = []
    for asset in manifest['assets']:
        box = objects[asset['id']]['source']['earth']['coverage']
        x0,z0,x1,z1 = (box[k] for k in ['min_x','min_z','max_x','max_z'])
        with Image.open(src/asset['biome_weights_path']) as layer:
            cover = np.asarray(layer)
        # Jitter before clipping to half-open tiles. A change of tile boundaries
        # cannot displace a site or create two copies of a boundary site.
        j,i = np.mgrid[math.floor(z0/step):math.ceil(z1/step),math.floor(x0/step):math.ceil(x1/step)]
        key = ((i*73856093)^(j*19349663)^rules['seed']) & 0xffffffff
        key = (key*1664525 + 1013904223) & 0xffffffff
        x = step*(i+(.1+.8*(key&65535)/65536))
        z = step*(j+(.1+.8*(key>>16)/65536))
        ok = (x>=x0)&(x<x1)&(z>=z0)&(z<z1)
        x,z,key = x[ok],z[ok],key[ok]
        row = ((z-z0)*cover.shape[0]/(z1-z0)).astype(int)
        col = ((x-x0)*cover.shape[1]/(x1-x0)).astype(int)
        sand,ice,rock,green = cover[row,col].T
        kind = np.select([(rock>110)&(sand<64),ice>160],[0,1],-1)
        ok = (kind>=0)&(green<85)
        for h in halls:
            spec = dict(center_xz_m=h['center'][::2],axis_deg=math.degrees(h['yaw']),
                        length_width_m=[h['length'],h['width']])
            ok &= roof_distance(x,z,spec)>5
        for n in np.where(ok)[0]:
            size = (.26,.28)[kind[n]]*(.54+((key[n]>>8)&255)/255.)
            seeds.append((x[n],z[n],size,kind[n],key[n]))
    if 'display_crowns_path' in manifest:
        data = read(src/manifest['display_crowns_path'])
        if data['anchor']!=manifest['anchor']:
            raise ValueError('tree chart mismatch')
        for t in data['observations']:
            if t['species']=='scrub':
                continue
            x,_,z = t['position_m']
            seeds.append((x,z,min(1.52,.16*min(t['crown_width_m'])),2,
                          (round(x*127)^round(z*91)^rules['seed'])&0xffffffff))
    if not seeds:
        return []
    x,z,r,kind,key = np.asarray(seeds).T
    y = height(x,z)
    dx = (height(x+r,z)-height(x-r,z))/(2*r)
    dz = (height(x,z+r)-height(x,z-r))/(2*r)
    good = np.isfinite(y)&(np.hypot(dx,dz)<1.32)
    for u,v in [(0,0),(-1,-1),(-1,1),(1,1),(1,-1)]:
        good &= land(x+u*r,z+v*r)
        residual = height(x+u*r,z+v*r)-(y+r*(dx*u+dz*v))
        good &= np.abs(residual)<np.maximum(.025,.25*r)
    candidates = np.where(good)[0]
    order = candidates[np.argsort(key[candidates],kind='stable')[:limit]]
    sites = [[round(float(a[n]),4) for a in (x,y,z,dx,dz,r)]+[int(kind[n]),int(key[n])] for n in order]
    return sorted(sites,key=lambda p:(math.floor(p[0]/64),math.floor(p[2]/64),p[7]))


def publish(region, output, rules):
    src = region/'horizon'
    dest = region/output
    if dest.exists() or dest.parent.resolve()!=region.resolve():
        raise ValueError('use a new release directory next to horizon')
    if rules['format']!='survey-procedural-rules-v1':
        raise ValueError('unsupported rules')
    plan = read(src/'roam.json')
    if not (src/plan['voxel']).is_file():
        raise ValueError('missing source voxel archive')
    scene = read(src/read(src/'scene.topic.json')['scene'])
    objects = {o['id']:o for o in scene['objects']}
    manifest = read(src/plan['terrain_imagery_tiers'])
    anchor = manifest['anchor']
    terrain = region/'scene/terrain'
    with rasterio.open(terrain/'terrain-ellipsoid.tif') as dem, rasterio.open(terrain/'land-mask.tif') as mask:
        if dem.crs!=mask.crs or dem.shape!=mask.shape or dem.transform!=mask.transform:
            raise ValueError('invalid land mask')
        grid = dem.read(1,masked=True).astype(np.float64).filled(np.nan)-anchor[2]
        dry = mask.read(1,masked=True).filled(0)
        inv = ~dem.transform

    def sample(layer,x,z,order):
        i,j = inv*(np.atleast_1d(x),-np.atleast_1d(z))
        return map_coordinates(layer,[j-.5,i-.5],order=order,cval=np.nan if order else 0)
    def height(x,z):
        result = sample(grid,x,z,1)
        return result[0] if np.ndim(x)==0 else result
    def land(x,z):
        return sample(dry,x,z,0)>0

    halls = compile_halls(region,anchor,objects,height,rules['bay_module_m'])
    if halls:
        fit_aprons(src,manifest,objects,halls,height,land)
    sites = compile_sites(src,manifest,objects,rules,halls,height,land)
    with tempfile.TemporaryDirectory(dir=region) as tmp:
        stage = Path(tmp)/'publish'
        # Keep paths to immutable chart and albedo pages in the source release.
        # Only the small scene descriptors and referenced structure files move.
        stage.mkdir()
        for f in src.iterdir():
            if f.suffix in ('.obj','.mtl','.json'):
                shutil.copy2(f,stage/f.name)
        for asset in manifest['assets']:
            for k,value in asset.items():
                if k=='path' or k.endswith('_path'):
                    asset[k]=str(Path('..')/'horizon'/value)
        for side in manifest['survey_ring']['sides']:
            for k in ('colour','heights'):
                side[k]='../horizon/'+side[k]
        materials = publish_finishes(dest,rules)
        if (stage/'inspect-roam.json').exists():
            topic = read(stage/'scene.topic.json')
            view = read(stage/'inspect-roam.json')['viewpoints'][0]
            topic['camera'] = {k:view[k] for k in ('eye_m','target_m')}
            dump(stage/'inspect.topic.json',topic)
        manifest['procedural_world']='procedural.json'
        dump(stage/'procedural.json',dict(format='procedural-world-v1',anchor=anchor,
             halls=halls,sites=sites,materials=materials,seed=rules['seed'],
             inference='Visual only. Secondary details are estimated from static footprints and terrain evidence.'))
        dump(stage/plan['terrain_imagery_tiers'],manifest)
        stage.rename(dest)
    print(dest,'halls',len(halls),'clusters',len(sites),flush=True)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('regions',type=Path,nargs='+')
    parser.add_argument('--output',default='modeled')
    parser.add_argument('--recipe',type=Path,default=Path('config/earth/survey-procedural.json'))
    args=parser.parse_args()
    for p in args.regions:
        publish(p,args.output,read(args.recipe))
