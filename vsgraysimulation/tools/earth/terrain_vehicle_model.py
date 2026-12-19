"""Generate a generic passenger vehicle from an observed roof colour and outline."""

import math

import numpy as np
from PIL import Image


class Mesh:
    def __init__(self, out, origin, rotation, photo_dimensions=None):
        self.out=out
        self.origin=origin
        self.rotation=rotation
        self.normal_transform=np.linalg.inv(rotation).T
        self.photo_dimensions=photo_dimensions
        self.index=1

    def skin(self, rings, materials, cap):
        rings=np.asarray(rings)
        width=rings.shape[1]
        points=rings.reshape(-1,3)
        faces=[]
        for row in range(len(rings)-1):
            band=materials(row) if callable(materials) else materials
            for j,material in enumerate(band):
                a=row*width+j
                b=row*width+(j+1)%width
                faces.append(((a,b,b+width),material))
                faces.append(((a,b+width,a+width),material))
        last=(len(rings)-1)*width
        for j in range(1,width-1):
            faces.extend((((0,j+1,j),cap),((last,last+j,last+j+1),cap)))
        normals=np.zeros_like(points)
        for (a,b,c),_ in faces:
            normal=np.cross(points[c]-points[a],points[b]-points[a])
            normals[[a,b,c]]+=normal
        normals/=np.maximum(np.linalg.norm(normals,axis=1)[:,None],.0001)
        vertices=points@self.rotation+self.origin
        normals=normals@self.normal_transform
        normals/=np.maximum(np.linalg.norm(normals,axis=1)[:,None],.0001)
        for point in vertices:
            self.out.write('v {:.5f} {:.5f} {:.5f}\n'.format(*point))
        for normal in normals:
            self.out.write('vn {:.6f} {:.6f} {:.6f}\n'.format(*normal))
        if self.photo_dimensions is not None:
            length,width=self.photo_dimensions
            for x,_,z in points:
                self.out.write(f'vt {np.clip(.5+z/width,0.,1.):.6f} {np.clip(.5-x/length,0.,1.):.6f}\n')
        previous=None
        for face,material in faces:
            if material!=previous:
                self.out.write(f'usemtl {material}\n')
                previous=material
            ids=[i+self.index for i in face]
            self.out.write('f '+' '.join(f'{i}/{i}/{i}' if material=='photo' else f'{i}//{i}'
                                       for i in reversed(ids))+'\n')
        self.index+=len(points)


def body_rings(profiles, length, width, height):
    rings=[]
    for x,wide,low,top in profiles:
        # Rings start at the rocker panel. Side shoulders, bonnet and roof are
        # bevelled as part of the geometry and share continuous vertex normals.
        half=.5*wide*width
        cross=[(.69,0.),(.93,.08),(1.,.38),(.98,.67),(.84,.92),(.55,1.),
               (-.55,1.),(-.84,.92),(-.98,.67),(-1.,.38),(-.93,.08),(-.69,0.)]
        rings.append([[x*length,(low+(top-low)*y)*height,f*half] for f,y in cross])
    return rings


def wheel_rings(x, y, z, half_width, radius):
    rings=[]
    for lateral,spread in ((-1,.82),(-.83,1.),(.83,1.),(1,.82)):
        rings.append([[x+radius*spread*math.cos(a),y+radius*spread*math.sin(a),z+lateral*half_width]
                      for a in np.arange(16)[::-1]*(math.tau/16)])
    return rings


def write_car(path, car):
    color=car.color
    linear=np.clip(np.where(color<=.04045,color/12.92,((color+.055)/1.055)**2.4),.023,.70)
    material=path.with_suffix('.mtl')
    material.write_text(f'newmtl body\nKd {linear[0]:.3f} {linear[1]:.3f} {linear[2]:.3f}\n'
                        'Ks 0.08 0.08 0.08\nNs 66\nnewmtl window\nKd .036 .054 .072\n'
                        'Ks 0.22 0.22 0.22\nNs 100\nnewmtl rubber\nKd .023 .024 .025\n'
                        'newmtl rim\nKd .34 .35 .36\nKs .12 .12 .12\nNs 78\n'
                        'newmtl grille\nKd .038 .040 .043\n'
                        'newmtl headlamp\nKd .46 .49 .51\nKs .15 .15 .15\nNs 95\n'
                        'newmtl taillamp\nKd .33 .025 .018\nKs .05 .05 .05\nNs 61\n')
    length,width=car.length,car.width
    height=car.height
    x,n=car.center
    dx,dn=car.direction
    transform=np.array(((dx,car.slope[0],-dn),(0.,1.,0.),(dn,car.slope[1],dx)))
    if car.photo is not None:
        texture=path.with_name(f'{path.stem}-top.png')
        Image.fromarray(car.photo).save(texture)
        with material.open('a') as stream:
            stream.write(f'newmtl photo\nKd 1 1 1\nKs .10 .10 .10\nNs 72\nmap_Kd {texture.name}\n')
    with path.open('w') as out:
        out.write(f'mtllib {material.name}\n')
        mesh=Mesh(out,np.array((x,car.ground,-n)),transform,(length,width) if car.photo is not None else None)
        outline=[(-.50,.71,.28,.43),(-.477,.91,.23,.53),(-.42,.97,.21,.59),(-.32,1.,.24,.62),
                 (-.14,1.,.25,.63),(.17,1.,.25,.60),(.31,.99,.23,.57),(.42,.96,.22,.53),
                 (.48,.87,.22,.48),(.502,.70,.26,.39)]
        tops=['body']*12
        if car.photo is not None:
            tops[4:7]=['photo']*3
        mesh.skin(body_rings(outline,length,width,height),tops,'body')
        cabin=[(-.355,.76,.53,.59),(-.30,.76,.56,.67),(-.22,.74,.59,.85),(-.14,.72,.60,.97),
               (-.06,.73,.59,1.),(.10,.72,.58,.984),(.17,.74,.57,.91),(.23,.78,.56,.76),
               (.30,.83,.55,.61)]
        glass=['body','body','window','window','window','body',
               'window','window','window','body','body','body']
        roof=body_rings(cabin,length,width,height)
        # Face the front and rear sloped top sections with glass. The centre
        # section remains painted roof while the side glazing follows the arch.
        glazed_ramp=glass.copy()
        glazed_ramp[5]='window'
        if car.photo is not None:
            glazed_ramp[5]=glass[5]='photo'
        mesh.skin(roof,lambda row:glazed_ramp if row<3 or row>5 else glass,'window')
        radius=min(.37,height*.222)
        for axle in (-.305,.303):
            for side in (-1,1):
                z=side*width*.448
                half_width=min(.105,width*.045)
                mesh.skin(wheel_rings(axle*length,radius,z,half_width,radius),['rubber']*16,'rubber')
                mesh.skin(wheel_rings(axle*length,radius,z+side*half_width,.006,radius*.62),['rim']*16,'rim')
        for end,light in ((-.475,'taillamp'),(.481,'headlamp')):
            for side in (-1,1):
                px=end*length
                z=side*width*.35
                # Low-profile light clusters at opposite ends of the body.
                panel=body_rings(((-.012,.78,.31,.404),(.012,.88,.31,.391)),length*.72,width*.27,height)
                mesh.skin(np.asarray(panel)+[px,height*.062,z],[light]*12,light)
