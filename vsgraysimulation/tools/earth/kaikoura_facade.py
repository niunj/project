"""Build deterministic, inferred coastal facade textures on surveyed roof shells."""

import math

import numpy as np
from PIL import Image, ImageDraw
from terrain_street_appearance import photo_wall


PIXELS_PER_METRE = 20
GUTTER = 4
PALETTES = (
    ('painted weatherboard', (187, 164, 134), (216, 206, 184), .19),
    ('painted weatherboard', (180, 192, 181), (223, 222, 208), .20),
    ('painted weatherboard', (208, 198, 178), (230, 224, 205), .18),
    ('painted weatherboard', (157, 169, 176), (216, 219, 206), .20),
    ('plaster', (197, 190, 174), (223, 216, 192), 0.),
    ('sheet cladding', (160, 165, 153), (201, 205, 193), -.31),
)


def facade_runs(vertices, edges):
    """Keep a straight wall's lighting and UV continuous through roof ridge splits."""
    outgoing = dict(edges)
    remaining = set(edges)
    runs = []
    while remaining:
        start, end = min(remaining)
        ring = [(start, end)]
        remaining.remove((start, end))
        while end != start:
            other = outgoing[end]
            ring.append((end, other))
            remaining.remove((end, other))
            end = other
        direction = np.array([vertices[b, [0, 2]]-vertices[a, [0, 2]] for a,b in ring])
        lengths = np.linalg.norm(direction, axis=1)
        direction /= lengths[:, None]
        corners = np.einsum('ij,ij->i', direction, np.roll(direction, 1, axis=0)) < .996
        first = int(np.argmax(corners))
        for position, index in enumerate((np.arange(len(ring))+first) % len(ring)):
            if position == 0 or corners[index]:
                runs.append([])
            runs[-1].append(ring[index])
    return runs


def draw_opening(draw, position, opening, trim, metres, variant):
    left, bottom, right, top = position
    gutter = .10 if opening == 'window' else .085

    def rect(x0, y0, x1, y1, colour):
        a,b = metres(x0, y1)
        c,d = metres(x1, y0)
        draw.rectangle((a,b,c,d), fill=colour)

    shade = tuple(int(value*.40) for value in trim)
    highlight = tuple(min(245, int(value*1.06)) for value in trim)
    rect(left-.07, bottom-.10, right+.07, top+.045, shade)
    rect(left, bottom, right, top, trim)
    rect(left, top-.036, right, top+.02, highlight)
    rect(left+gutter, bottom+gutter, right-gutter, top-gutter, (44, 60, 65))
    if opening == 'window':
        dusk = [(60,80,94), (76,96,112), (51,69,80)][variant]
        for i in range(5):
            floor = bottom+gutter
            clear = top-bottom-2*gutter
            band = tuple(value-16+4*i for value in dusk)
            rect(left+gutter, floor+i*.20*clear, right-gutter, floor+(i+1)*.20*clear, band)
        # Shade the top reveal and colour near the sill. Glazing remains opaque
        # because its visibility is inferred from the exterior roof geometry.
        rect(left+gutter, top-gutter-.07, right-gutter, top-gutter, (33,48,55))
        if variant == 1:
            rect(left+gutter, .51*bottom+.49*top, right-gutter, .46*bottom+.54*top, trim)
        elif variant == 2:
            for i in range(3):
                band = bottom+(top-bottom)*(.31+.11*i)
                rect(left+gutter+.03, band, right-gutter-.03, band+.022, (95,101,99))
        if right-left >= 1.25:
            mid = .5*(left+right)
            rect(mid-.042, bottom+gutter, mid+.042, top-gutter, trim)
        rect(left-.045, bottom-.012, right+.045, bottom+.044, highlight)
    else:
        rect(left+.10, bottom+.095, right-.10, .48*bottom+.52*top, (78, 88, 84))
        rect(left+.12, .34*bottom+.66*top, right-.12, top-.14, (86, 106, 115))
        rect(right-.245, bottom+.86, right-.17, bottom+.905, (167, 157, 128))
        rect(left-.14, bottom-.048, right+.14, bottom+.022, (119,112,101))


def paint_wall(length, elevations, stations, footing, palette, rng, entrance, *, residential=True):
    kind, colour, trim, pitch = palette
    height = float(max(elevations))
    scale = PIXELS_PER_METRE
    width = max(2, math.ceil(length*scale))
    rows = max(2, math.ceil(height*scale))
    s = (np.arange(width)+.5)*length/width
    y = height-(np.arange(rows)+.5)*height/rows
    roof = np.interp(s, stations, elevations)
    ground = np.interp(s, stations, footing)
    under_eave = roof[None,:]-y[:,None]
    above_grade = y[:,None]-ground[None,:]
    # Broad material variation plus seams in metres survive target atlas filtering.
    variation = rng.normal(0., .62, (rows,width))
    variation += np.sin(.71*s+rng.uniform(0,6.3))[None,:]*2.4
    variation += 2.8*np.sin(.37*s[None,:]+1.49*y[:,None]+rng.uniform(0,6.3))
    if pitch:
        profile = y[:,None] if pitch > 0 else s[None,:]
        phase = (profile/abs(pitch)) % 1.
        variation -= (phase < .23)*11.5
        variation += ((phase >= .23) & (phase < .39))*3.5
    moisture = 21.+6.*np.sin(1.11*s+rng.uniform(0,6.3))
    variation -= moisture[None,:]*np.exp(-np.maximum(above_grade, 0.)/.45)
    variation -= 23.*np.exp(-np.maximum(under_eave, 0.)/.18)
    board = np.array(colour)[None,None,:]+variation[:,:,None]
    base = (.04 <= above_grade) & (above_grade < .32)
    board[base] = np.array([138,134,121])+variation[base,None]*.55
    eaves = (under_eave < .24) & (under_eave >= -.03)
    board[eaves] = np.array(trim)+variation[eaves,None]*.32
    reveal = (under_eave >= .24) & (under_eave < .31)
    board[reveal] *= .76
    corner = (s < .13) | (length-s < .13)
    if length > 1.5:
        board[:,corner] = .80*np.array(trim)+.20*board[:,corner]
    image = Image.fromarray(np.uint8(np.clip(np.rint(board), 0, 255)))
    draw = ImageDraw.Draw(image)

    def metres(x, elevation):
        return (int(np.clip(x/length*width, 0, width-1)),
                int(np.clip((height-elevation)/height*rows, 0, rows-1)))

    openings = []
    lower_clearance = float(min(np.array(elevations)-np.array(footing)))
    if residential and length >= 4.4 and lower_clearance >= 2.18:
        bays = int(np.clip(round(length/3.95), 1, 8))
        last_door = bays-1 if rng.integers(0,2) else 0
        for bay in range(bays):
            s0 = (bay+.5)*length/bays + rng.uniform(-.20,.20)
            at_grade = float(np.interp(s0, stations, footing))
            # Leave corners, low eaves and steep terrain clear of openings.
            is_door = entrance and bay == last_door and lower_clearance >= 2.47
            if not is_door and bays >= 4 and rng.random() < .14:
                continue
            variant = int(rng.integers(3))
            breadth = 1.04 if is_door else float(min([1.28, 1.94, 1.04][variant],.55*length/bays))
            bottom = at_grade+(.04 if is_door else [.82,.76,1.02][variant])
            top = bottom+(2.04 if is_door else [.96,.99,.81][variant])
            s_left, s_right = s0-breadth*.5, s0+breadth*.5
            clearance = min(np.interp([s_left, s_right], stations, elevations))
            if clearance-top < .31 or min(s_left, length-s_right) < .39:
                continue
            draw_opening(draw, (s_left,bottom,s_right,top), 'door' if is_door else 'window', trim, metres, variant)
            openings.append((s_left,s_right,bottom,top,is_door))
    return image, openings


def facade_atlas(path, vertices, boundary, ground, roof_colour, seed, trim_builder=None, *, industrial=False, photo=None):
    vertices = np.array(vertices)
    runs = facade_runs(vertices, boundary)
    ground = np.array(ground)
    rng = np.random.default_rng(seed)
    spans = [np.array([a for a,b in run]+[run[-1][1]]) for run in runs]
    distances = [np.concatenate(([0.],np.cumsum(np.linalg.norm(np.diff(vertices[span][:,[0,2]],axis=0),axis=1))))
                 for span in spans]
    candidates = [i for i,span in enumerate(spans)
                  if distances[i][-1] >= 5.2 and min(vertices[span,1]-ground[span]) >= 2.47]
    entrance = max(candidates,key=lambda i: distances[i][-1],default=-1)
    kind, base, trim, pitch = PALETTES[seed % len(PALETTES)]
    roof_swatch = np.clip(roof_colour, [108,108,105], [200,203,192])
    if industrial:
        kind='industrial sheet cladding'
        base,trim,pitch=(154,157,154),(172,175,174),-.46
    weight=.30 if industrial else .16
    colour = tuple(np.rint((1.-weight)*np.array(base)+weight*roof_swatch).astype(int))
    palette = kind, colour, trim, pitch
    panels, openings, photo_panels = [], 0, 0
    center=vertices[:,[0,2]].mean(axis=0)*[1,-1]
    for i, span in enumerate(spans):
        panel, placed = paint_wall(float(distances[i][-1]), vertices[span,1], distances[i],
                                   ground[span], palette, rng, i == entrance,residential=not industrial)
        if photo:
            endpoints=vertices[span[[0,-1]]][:,[0,2]]*[1,-1]
            direction=endpoints[1]-endpoints[0]
            length=np.linalg.norm(direction)
            normal=np.array([direction[1],-direction[0]])/max(length,.001)
            if normal@(endpoints.mean(axis=0)-center)<0:
                normal=-normal
            rectified=photo_wall(photo['path'],panel,(direction,length),normal,photo) if length>.01 else None
            if rectified is not None:
                panel,placed=rectified,[]
                photo_panels+=1
        if trim_builder:
            trim_builder.wall(vertices[span], distances[i], placed, trim, roof_swatch)
        panels.append(panel)
        openings += len(placed)

    max_width = max(panel.width+2*GUTTER for panel in panels)
    area = sum((panel.width+2*GUTTER)*(panel.height+2*GUTTER) for panel in panels)
    width = 2**math.ceil(math.log2(max(128., max_width, math.sqrt(area))))
    x, y, row_height = 0, 0, 0
    offsets = {}
    for i in sorted(range(len(panels)), key=lambda index: (-panels[index].height,index)):
        panel = panels[i]
        block_width, block_height = panel.width+2*GUTTER, panel.height+2*GUTTER
        if x+block_width > width:
            x, y, row_height = 0, y+row_height, 0
        offsets[i] = x+GUTTER, y+GUTTER
        x += block_width
        row_height = max(row_height, block_height)
    height = y+row_height
    atlas = Image.new('RGB', (width, height), colour)
    coordinates = {}
    for i, (panel, span, station) in enumerate(zip(panels, spans, distances)):
        x, y = offsets[i]
        padded = np.pad(np.asarray(panel), ((GUTTER,GUTTER),(GUTTER,GUTTER),(0,0)), mode='edge')
        atlas.paste(Image.fromarray(padded), (x-GUTTER,y-GUTTER))
        top = max(vertices[span,1])

        def uv(s, level):
            u = (x+(.5+(panel.width-1)*s/station[-1]))/width
            v = 1.-(y+.5+(panel.height-1)*(1.-level/top))/height
            return u, v

        for k, (a,b) in enumerate(zip(span,span[1:])):
            coordinates[a,b] = (uv(station[k+1], vertices[b,1]), uv(station[k], vertices[a,1]),
                                  uv(station[k],0.), uv(station[k+1],0.))
    atlas.save(path, compress_level=3)
    details={'treatment':kind,'generated_openings':openings,'atlas_resolution':[width,height],
             'photographed_walls':photo_panels}
    if photo_panels:
        details['photo_source']={key:photo[key] for key in ('source','author','license','date')}
    return coordinates,details


class FacadeTrim:
    """Render-only trim. Its projected surfaces leave building occupancy intact."""

    def __init__(self):
        self.surfaces = []
        self.origin = np.zeros(3)

    def band(self, p, q, projection, height, colour):
        direction = q-p
        span = math.hypot(direction[0],direction[2])
        if span < .09:
            return
        exterior = projection*np.array([-direction[2],0.,direction[0]])/span
        drop = np.array([0.,height,0.])
        corners = np.array([p,q,p+exterior,q+exterior,p-drop,q-drop,p+exterior-drop,q+exterior-drop])
        # Order vertex normals for the upper, lower and exposed fascia faces.
        faces = [(0,2,3,1),(2,6,7,3),(4,5,7,6),(0,4,6,2),(1,3,7,5)]
        self.surfaces.append((corners+self.origin,faces,tuple(np.rint(colour).astype(int))))

    def wall(self, vertices, station, openings, trim, roof):
        for a,b in zip(vertices,vertices[1:]):
            if np.linalg.norm((b-a)[[0,2]]) >= .72:
                shade = .52*np.array(trim)+.48*roof
                self.band(a-[0.,.055,0.],b-[0.,.055,0.],.13,.15,shade)

        def point(s, y):
            return np.array([np.interp(s,station,vertices[:,0]),y,np.interp(s,station,vertices[:,2])])

        for left,right,bottom,top,door in openings:
            shade = .93*np.array(trim)
            if not door:
                self.band(point(left-.06,bottom+.033),point(right+.06,bottom+.033),.088,.083,shade)
            self.band(point(left-.035,top+.02),point(right+.035,top+.02),.06,.05,shade)

    def save(self, path):
        materials = {}
        with path.open('w') as obj:
            print(f'mtllib {path.stem}.mtl\ns off', file=obj)
            offset = 1
            for vertices,faces,colour in self.surfaces:
                material = materials.setdefault(colour, f'trim-{len(materials)}')
                print(f'usemtl {material}', file=obj)
                for x,y,z in vertices:
                    print(f'v {x:.6f} {y:.6f} {z:.6f}', file=obj)
                for face in faces:
                    print('f '+' '.join(str(offset+value) for value in face), file=obj)
                offset += len(vertices)
        with path.with_suffix('.mtl').open('w') as mtl:
            for colour, name in materials.items():
                rgb = ' '.join(f'{value/255.:.5f}' for value in colour)
                print(f'newmtl {name}\nKd {rgb}\nPr 0.78\nPm 0\nvsim_specular 0.52\n', file=mtl)
