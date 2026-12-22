"""Cook reviewed, rectangular roof traces as static, source-clipped voxel structures."""
import math
import re

import numpy as np


def hangars(spec, heights, anchor, bounds, step, out):
    if spec['anchor'] != anchor:
        raise ValueError('roof traces and terrain must use the same chart')
    result = []
    names = set()
    footprints = []
    for record in spec['roofs']:
        key = record['id']
        if not re.fullmatch(r'[a-z0-9_-]+', key) or key in names:
            raise ValueError('invalid or duplicate roof id')
        names.add(key)
        cx, cz = record['center_xz_m']
        length, width = record['length_width_m']
        height = record['estimated_eaves_m']
        angle = math.radians(record['axis_deg'])
        if not (1 < length < 300 and 1 < width <= length and 2 <= height < 60 and math.isfinite(angle)):
            raise ValueError('invalid hangar dimensions')
        cosine, sine = math.cos(angle), math.sin(angle)

        def rotate(x, z):
            return cosine*x-sine*z, sine*x+cosine*z

        a,b = length/2,width/2
        # Project the oriented footprints onto both sets of local axes.
        # Independent static buildings cannot share floor space.
        axes = np.array([[cosine,sine],[-sine,cosine]])
        center = np.array([cx,cz])
        corners = center + np.array([[-a,-b],[a,-b],[a,b],[-a,b]]) @ axes
        for other, other_axes, other_corners in footprints:
            directions = np.vstack((axes,other_axes)).T
            lhs, rhs = corners @ directions, other_corners @ directions
            overlap = np.minimum(lhs.max(0),rhs.max(0))-np.maximum(lhs.min(0),rhs.min(0))
            if np.all(overlap > 1.e-5):
                raise ValueError(f'overlapping survey roofs: {key}, {other}')
        footprints.append((key,axes,corners))
        grade = []
        for x in np.linspace(-a,a,9):
            for z in [-b,0,b]:
                dx,dz = rotate(x,z)
                row = math.floor((cz+dz-bounds[1])/step)
                col = math.floor((cx+dx-bounds[0])/step)
                if not (0 <= row < heights.shape[0] and 0 <= col < heights.shape[1]):
                    raise ValueError('building outside terrain')
                grade.append(float(heights[row,col])-anchor[2])
        datum = float(np.median(grade))
        bottom = min(grade)-datum-.22
        roof = height+min(1.6,b*.14)
        lines = [f'mtllib {key}.mtl']
        vertices = 0

        def face(material, *points):
            nonlocal vertices
            indices = []
            for x,y,z in points:
                dx,dz = rotate(x,z)
                vertices += 1
                lines.append(f'v {dx:.4f} {y:.4f} {dz:.4f}')
                indices.append(str(vertices))
            lines.extend(['usemtl '+material, 'f '+' '.join(indices)])

        # Continuous closed shell. Vertical cladding and panel seams are
        # independent of the source footprint and its ground elevation.
        face('concrete',(-a,bottom,-b),(a,bottom,-b),(a,bottom,b),(-a,bottom,b))
        for side in [-1,1]:
            z=side*b
            l,r=-side*a,side*a
            face('wall',(l,bottom,z),(r,bottom,z),(r,height,z),(l,height,z))
            face('roof',(l,height,z),(r,height,z),(r,roof,0),(l,roof,0))
            # Ridge cap and standing seams follow the slope. Keep the trim
            # subtly darker to avoid high-contrast stripes at a distance.
            for sx in np.linspace(l,r,1+max(2,round(length/3.6)))[1:-1]:
                u,v=sx-side*.055,sx+side*.055
                face('rib',(u,height+.055,z),(v,height+.055,z),(v,roof+.055,0),(u,roof+.055,0))
            face('rib',(l,roof+.035,side*.22),(r,roof+.035,side*.22),(r,roof+.07,0),(l,roof+.07,0))
            x=side*a
            face('wall',(x,bottom,z),(x,bottom,-z),(x,height,-z),(x,height,z))
            face('wall',(x,height,z),(x,height,-z),(x,roof,0))
            def end_panel(mat,u,v,y0,y1,offset):
                d=x+side*offset
                face(mat,(d,y0,side*v),(d,y0,side*u),(d,y1,side*u),(d,y1,side*v))
            end_panel('base',-b,b,bottom,.32,.09)
            end_panel('trim',-b,b,height-.20,height,.11)
            if b>3 and height>3.4:
                end_panel('trim',-b+1.,-b+2.48,.04,2.55,.13)
                end_panel('door',-b+1.14,-b+2.34,.10,2.42,.17)
                end_panel('glass',-b+1.34,-b+2.14,1.4,2.19,.21)
                for i in range(3):
                    y=height-.52+i*.17
                    end_panel('trim',-.94,.94,y,y+.09,.16)
            def panel(mat,x0,x1,y0,y1,offset):
                u,v = (x0,x1) if side>0 else (x1,x0)
                d=z+side*offset
                face(mat,(u,y0,d),(v,y0,d),(v,y1,d),(u,y1,d))
            count=max(1,round(length/15))
            for bay in range(count):
                start=-a+bay*length/count+.4
                end=-a+(bay+1)*length/count-.4
                panel('door',start,end,.09,height-.69,.08)
                panel('trim',start,end,height-.70,height-.48,.13)
                for j in range(1,4):
                    seam=start+(end-start)*j/4
                    panel('trim',seam-.06,seam+.06,.09,height-.70,.13)
                for j in range(4):
                    pane=start+(end-start)*(j+.5)/4
                    panel('glass',pane-.77,pane+.77,height-1.75,height-1.16,.14)
            panel('base',-a,a,bottom,.12,.09)
            panel('trim',-a,a,height-.18,height+.02,.18)
        tone = record['estimated_roof_rgb']
        if len(tone)!=3 or not all(0<=v<=1 for v in tone):
            raise ValueError('invalid roof colour')
        palette={'roof':tone,'rib':[c*.83 for c in tone],'wall':[.61,.60,.56],'trim':[.24,.24,.22],
                 'glass':[.14,.21,.26],'base':[.34,.33,.31],
                 'concrete':[.43,.42,.4],'door':[.48,.51,.515]}
        (out/(key+'.mtl')).write_text(''.join('newmtl '+k+'\nKd '+' '.join(map(str,v))+'\nKs .06 .06 .06\nNs 20\n'
                                              for k,v in palette.items()))
        (out/(key+'.obj')).write_text('\n'.join(lines)+'\n')
        result.append(dict(id=key,role='structure',position_m=[cx,datum,cz],
             source=dict(type='mesh',path=key+'.obj',voxel_size_m=.38,surface_detail='source_clipped',
                         fill_interior=True,import_workers=1),
             physics=dict(motion='static',fracture=False,support='all'),material=dict(color_rgba=[1,1,1,1]),
             native_voxel_surface=True,visual_surface_texels=True,visual_surface_fine_texels=True))
    return result
