#!/usr/bin/env python3
"""Rebuild the authored ocean validation seabed (not measured bathymetry).
Requires Pillow. Writes OBJ, MTL and terrain textures.
"""
from pathlib import Path
import math,random
from PIL import Image
root=Path(__file__).resolve().parents[2]
p=root/'models/OceanDemo'
p.mkdir(parents=True,exist_ok=True)
mtl='newmtl hull\nKd 0.15 0.24 0.31\nnewmtl deck\nKd 0.76 0.72 0.61\nnewmtl cabin\nKd 0.86 0.89 0.86\nnewmtl glass\nKd 0.07 0.22 0.28\nnewmtl orange\nKd 0.91 0.28 0.035\nnewmtl sand\nKd 0.75 0.69 0.47\nmap_Kd sand.png\n'
(p/'demo.mtl').write_text(mtl)
class Obj:
 def __init__(self):self.lines=['mtllib demo.mtl'];self.count=0;self.coordinates={}
 def v(self,x,y,z):self.lines.append(f'v {x:.7f} {y:.7f} {z:.7f}');self.count+=1;self.coordinates[self.count]=(x,y,z);return self.count
 def face(self,ids,material):self.lines.append('usemtl '+material);self.lines.append('f '+' '.join(map(str,ids)))
 def save(self,name): (p/name).write_text('\n'.join(self.lines)+'\n')
b=Obj();grid=[];N=49
for z in range(N):
 row=[]
 for x in range(N):
  px=-64+128*x/(N-1);pz=-64+128*z/(N-1);h=-14+.65*math.sin(px*.095)+.4*math.cos(pz*.13)+.2*math.sin((px+pz)*.25);idx=b.v(px,h,pz);b.lines.append(f'vt {x/(N-1)} {z/(N-1)}');row.append(idx)
 grid.append(row)
for z in range(N-1):
 for x in range(N-1):
  ids=[grid[z][x],grid[z+1][x],grid[z+1][x+1],grid[z][x+1]];b.lines.append('usemtl sand');b.lines.append('f '+' '.join(f'{v}/{v}' for v in ids))
# Close the assumed test bed, retaining the real topography source separately.
bottom=[b.v(-64,-18,-64),b.v(64,-18,-64),b.v(64,-18,64),b.v(-64,-18,64)];b.face(bottom,'sand')
edges=[grid[0], [r[-1] for r in grid],grid[-1][::-1],[r[0] for r in grid[::-1]]]
for i,edge in enumerate(edges):
 for j in range(len(edge)-1):
  a,c=b.coordinates[edge[j]],b.coordinates[edge[j+1]];lo=b.v(a[0],-18,a[2]);hi=b.v(c[0],-18,c[2]);b.face([edge[j],edge[j+1],hi,lo],'sand')
b.save('assumed-seabed.obj')
rng=random.Random(987);im=Image.new('RGB',(512,512));pix=im.load()
for z in range(512):
 for x in range(512):
  noise=rng.gauss(0,3);ripple=4*math.sin(x*.32+1.3*math.sin(z*.035));pix[x,z]=tuple(max(0,min(255,int(c+noise+ripple))) for c in (181,170,135))
im.save(p/'sand.png')
print('Created synthetic validation seabed and sand texture.')
