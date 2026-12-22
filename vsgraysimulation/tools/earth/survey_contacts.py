"""Project published structures and canopy onto display albedo, in chart metres."""
import math

import numpy as np
from PIL import Image

from bake_gis_biomes import ramp, read
from prepare_coastal_terrain import dump


def roof_distance(x, z, roof):
    cx, cz = roof['center_xz_m']
    u, v = roof['length_width_m']
    angle = math.radians(roof['axis_deg'])
    c, s = math.cos(angle), math.sin(angle)
    a = abs((x-cx)*c + (z-cz)*s) - u*.5
    b = abs((z-cz)*c - (x-cx)*s) - v*.5
    return np.hypot(np.maximum(a, 0), np.maximum(b, 0)) + np.minimum(np.maximum(a, b), 0)


def imprint(image, bounds, roofs, plants):
    """Evaluate a local patch per instance. No directional shadow is baked."""
    h, w = image.shape[:2]
    x0, z0 = bounds['min_x'], bounds['min_z']
    dx = (bounds['max_x']-x0)/w
    dz = (bounds['max_z']-z0)/h

    def window(cx, cz, radius):
        i = max(0, math.floor((cx-radius-x0)/dx))
        j = max(0, math.floor((cz-radius-z0)/dz))
        k = min(w, math.ceil((cx+radius-x0)/dx))
        l = min(h, math.ceil((cz+radius-z0)/dz))
        if k <= i or l <= j:
            return None
        z, x = np.ogrid[j:l, i:k]
        return np.s_[j:l,i:k], x0+(x+.5)*dx, z0+(z+.5)*dz

    # Union over canopy projections. This keeps soil colour independent of
    # instance order, even for overlapping crown footprints and tile edges.
    cover = np.zeros((h,w), np.float32)
    for tree in plants:
        cx, _, cz = tree['position_m']
        a, b = tree['crown_width_m']
        patch = window(cx, cz, max(a,b)*.8)
        if patch is None:
            continue
        area, x, z = patch
        r = np.hypot((x-cx)*2/a, (z-cz)*2/b)
        windfall = .09*np.sin(x*3.7+z*.4) + .07*np.cos(z*2.1-x*1.9)
        np.maximum(cover[area], 1-ramp(r+windfall, .28, 1.2), out=cover[area])
    j, i = np.nonzero(cover)
    if len(j):
        pix = image[j,i].astype(np.float32)
        x, z = x0+(i+.5)*dx, z0+(j+.5)*dz
        variation = 5*np.sin(5.1*x+1.9*z)*np.cos(3.4*z-x) + 3*np.sin(1.2*x+.35*z)
        litter = (.43*pix.mean(axis=1)+32+variation)[:,None]*[1.01,.98,.76]
        image[j,i] = np.clip(pix + .65*cover[j,i,None]*(litter-pix), 0, 255)
    for roof in roofs:
        radius = math.hypot(*roof['length_width_m'])*.5+3
        patch = window(*roof['center_xz_m'], radius)
        if patch is None:
            continue
        area, x, z = patch
        distance = roof_distance(x, z, roof)
        pix = image[area].astype(np.float32)
        # Recessed expansion joint at the foundation, aggregate strip at
        # the outer edge. The apron beyond the reveal retains its markings.
        mix = 1-ramp(distance, .48, 1.42)
        aggregate = 6*np.sin(7*x+z)*np.cos(x-5*z)
        shade = (1-.35*(1-ramp(distance, .04, .48))
                 -.16*np.exp(-((distance-.71)/.13)**2))
        pad = (144+aggregate)[:,:,None]*shade[:,:,None]*[1.,.975,.936]
        image[area] = np.clip(pix + mix[:,:,None]*(pad-pix), 0, 255)
    return int(len(j))



def settle_plants(region, stage, manifest, objects, plants, roofs=()):
    """Screen root support on the DTM and grow low scrub in NIR-supported gaps."""
    import rasterio
    from scipy.ndimage import map_coordinates
    from scipy.spatial import cKDTree
    from hashlib import blake2b

    base = region/'scene'/'terrain'
    with rasterio.open(base/'terrain-ellipsoid.tif') as dem, rasterio.open(base/'land-mask.tif') as land:
        if dem.crs != land.crs or dem.transform != land.transform or dem.shape != land.shape:
            raise ValueError('misregistered land mask')
        terrain = dem.read(1)
        dry = land.read(1)
        inv = ~dem.transform
    fields = []
    for asset in manifest['assets']:
        if 'biome_weights_path' in asset:
            box = objects[asset['id']]['source']['earth']['coverage']
            with Image.open(stage/asset['biome_weights_path']) as src:
                fields.append((box,np.array(src.getchannel('A'))))

    def suitable(x, z):
        for box, cover in fields:
            u = (x-box['min_x'])/(box['max_x']-box['min_x'])
            v = (z-box['min_z'])/(box['max_z']-box['min_z'])
            if 0 <= u < 1 and 0 <= v < 1:
                return cover[int(v*cover.shape[0]),int(u*cover.shape[1])] >= 120
        return False

    def root(x, z, width):
        radius = min(1.65, max(.65, width*.18))
        u, v = inv*(x+radius*np.array([0.,1.,-1.,0.,0.]),-z+radius*np.array([0.,0.,0.,1.,-1.]))
        coords = [v-.5,u-.5]
        if not map_coordinates(dry,coords,order=0,cval=0).all():
            return None
        h = map_coordinates(terrain,coords,order=1,cval=np.nan)
        if not np.isfinite(h).all() or np.ptp(h)>radius*1.52:
            return None
        return float(h[0] - manifest['anchor'][2] - min(.45,.14+.22*(h[0]-h.min())))

    supported, low = [], []
    for plant in plants:
        x, _, z = plant['position_m']
        y = root(x,z,max(plant['crown_width_m']))
        if y is not None:
            plant['position_m'] = [x,y,z]
            supported.append(plant)
    if not supported:
        return [],0
    tree = cKDTree([p['position_m'][::2] for p in supported])
    occupied = set()
    for plant in sorted(supported,key=lambda p:p['id']):
        if plant['species']=='scrub':
            continue
        x, _, z = plant['position_m']
        seed = int.from_bytes(blake2b(plant['id'].encode(),digest_size=8).digest(),'little')
        rng = np.random.default_rng(seed)
        for k in range(4):
            yaw = rng.uniform(0,2*math.pi)
            distance = rng.uniform(.31,.8)*plant['crown_width_m'][0]
            a,b = x+math.cos(yaw)*distance,z+math.sin(yaw)*distance
            cell = (math.floor(a/2),math.floor(b/2))
            if cell in occupied or not suitable(a,b) or tree.query([a,b])[0]<1.25:
                continue
            width = rng.uniform(1.1,2.6)
            y = root(a,b,width)
            if y is None or any(roof_distance(a,b,r)<.6*width+.65 for r in roofs):
                continue
            occupied.add(cell)
            low.append(dict(id=f"fringe-{plant['id']}-{k}",position_m=[a,y,b],
                            crown_width_m=[width,width*rng.uniform(.7,1.2)],species='scrub',
                            top_agl_m=rng.uniform(.55,1.65),crown_base_agl_m=.04))
    return supported+low,len(low)


def bake_contacts(region, stage, manifest, scene):
    roofs, plants = [], []
    trace = region/'roof-traces.json'
    objects = {o['id']:o for o in scene['objects']}
    if trace.exists():
        doc = read(trace)
        if doc['anchor'] != manifest['anchor']:
            raise ValueError('roof traces out of chart')
        for roof in doc['roofs']:
            obj = objects.get(roof['id'])
            if obj and obj['role']=='structure':
                if not np.allclose(obj['position_m'][::2], roof['center_xz_m'], rtol=0, atol=.01):
                    raise ValueError('roof footprint does not match structure')
                roofs.append(roof)
    removed = unsupported = low = 0
    if 'display_crowns_path' in manifest:
        source = stage/manifest['display_crowns_path']
        canopy = read(source)
        if canopy['anchor'] != manifest['anchor']:
            raise ValueError('canopy out of chart')
        for plant in canopy['observations']:
            x, _, z = plant['position_m']
            widths = plant['crown_width_m']
            if not all(0 < span < 100 for span in widths):
                raise ValueError('invalid crown footprint')
            if any(roof_distance(x,z,r) < .5*max(widths)+.65 for r in roofs):
                removed += 1
            else:
                plants.append(plant)
        before = len(plants)
        plants,low = settle_plants(region,stage,manifest,objects,plants,roofs)
        unsupported = before+low-len(plants)
        if plants:
            canopy['observations'] = plants
            dump(stage/'contact-canopy.json', canopy)
            manifest['display_crowns_path'] = 'contact-canopy.json'
        else:
            del manifest['display_crowns_path']
    count = 0
    if plants or roofs:
        for index, asset in enumerate(manifest['assets']):
            bounds = objects[asset['id']]['source']['earth']['coverage']
            with Image.open(region/'detail'/asset['path']) as src:
                pixels = np.array(src.convert('RGB'))
            count += imprint(pixels, bounds, roofs, plants)
            result = Image.fromarray(pixels)
            for key in ('path', 'detail_path', 'medium_path'):
                if key not in asset:
                    continue
                with Image.open(region/'detail'/asset[key]) as src:
                    extent = src.size
                asset[key] = f'contact-{index}-{key}.png'
                result.resize(extent, Image.Resampling.BOX).save(stage/asset[key])
    return dict(footprints=len(roofs), plants=len(plants), excluded=removed,
                unstable_roots=unsupported, understory=low, understory_pixels=count, inferred=True)
