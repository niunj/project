#!/usr/bin/env python3
"""Cook the first variant of each licensed glTF into reusable visual pages.
Run with source directory, meshoptimizer shared library and output directory.
Only the tightly packed float glTF attributes in the documented sources are supported.
"""
import ctypes as ct
import json
from pathlib import Path
import struct
import sys

import numpy as np
from scipy.ndimage import gaussian_filter, map_coordinates


def geometry(source, document, prim):
    def read(index):
        a = document["accessors"][index]
        v = document["bufferViews"][a["bufferView"]]
        if v["buffer"] or "byteStride" in v or "sparse" in a:
            raise ValueError("only packed data in buffer zero supported")
        return np.memmap(source, mode="r", dtype={5126:"<f4",5125:"<u4",5123:"<u2"}[a["componentType"]],
                         offset=v.get("byteOffset",0)+a.get("byteOffset",0),
                         shape=(a["count"], {"VEC3":3,"VEC2":2,"SCALAR":1}[a["type"]]))
    tex = document["materials"][prim["material"]]["pbrMetallicRoughness"]["baseColorTexture"]
    tr = tex.get("extensions",{}).get("KHR_texture_transform",{})
    attrs = prim["attributes"]
    uv = read(attrs["TEXCOORD_"+str(tex.get("texCoord",0))]).copy()
    uv *= tr.get("scale",[1,1])
    uv += tr.get("offset",[0,0])
    return read(attrs["POSITION"]), read(attrs["NORMAL"]), uv, read(prim["indices"]).reshape(-1,3)


def simplify(lib, x, uv, idx, count):
    if len(idx) <= count:
        return np.arange(len(x)), idx
    f = lib.meshopt_simplifyWithAttributes
    p, s = ct.c_void_p, ct.c_size_t
    f.argtypes = [p,p,s,p,s,s,p,s,p,s,p,s,ct.c_float,ct.c_uint,p]
    f.restype = s
    triangles = idx.astype(np.uint32,copy=False)
    out = np.empty(triangles.size,np.uint32)
    weights = np.array([.08,.08],np.float32)
    size = f(out.ctypes.data,triangles.ctypes.data,triangles.size,x.ctypes.data,len(x),12,
             uv.ctypes.data,8,weights.ctypes.data,2,None,count*3,.018,0,None)
    if not size or size%3:
        raise ValueError("invalid simplified page")
    keep, remap = np.unique(out[:size],return_inverse=True)
    return keep, remap.reshape(-1,3)


def optical_field(x, triangles):
    # Accumulate actual lamina area, not vertex counts (which depend on LOD).
    # Six axial integrals approximate the unobstructed diffuse hemisphere.
    low, span = x.min(0), np.ptp(x,axis=0)
    resolution = 48
    density = np.zeros((resolution,)*3)
    for start in range(0,len(triangles),100000):
        t = x[triangles[start:start+100000]]
        area = .5*np.linalg.norm(np.cross(t[:,1]-t[:,0],t[:,2]-t[:,0]),axis=1)
        cell = np.clip((t.mean(1)-low)/span*resolution,0,resolution-1).astype(int)
        np.add.at(density,tuple(cell.T),area)
    density = gaussian_filter(density,1.45)
    exposure = 0
    for axis in range(3):
        optical = density * (.5*resolution**2*span[axis]/np.prod(span))
        below = optical.cumsum(axis)-.5*optical
        above = optical.sum(axis,keepdims=True)-below
        exposure += (.48 if axis==1 else .12)*np.exp(-above)
        exposure += (.04 if axis==1 else .12)*np.exp(-below)
    return lambda points: map_coordinates(exposure,((points-low)/span*resolution-.5).T,order=1,mode="nearest")


def bake(src, lib, dest, name, leaf, budgets):
    doc = json.loads((src/(name+".gltf")).read_text())
    prims = doc["meshes"][0]["primitives"]
    def part(i):
        return geometry(src/(name+".bin"),doc,prims[i])
    x, _, _, triangles = part(leaf)
    sample = optical_field(x,triangles)
    span = np.ptp(x,axis=0)
    span[1] = x[:,1].max()
    # Match the measured envelope while keeping the stem rooted on the survey point.
    centre = (x.max(0)+x.min(0))*.5
    centre[1] = 0
    start = x[:,1].min()/span[1]
    for i, budget in enumerate(budgets):
        pos, normal, uv, indices = part(i)
        keep, idx = simplify(lib,pos,uv,indices,budget)
        xyz = pos[keep]/span
        t = np.clip(xyz[:,1]/start,0,1)
        xyz -= (t*t*(3-2*t))[:,None]*centre/span
        xyz[:,1] -= .012*(1-t)**3
        if name=="tree_small_02" and i==2:
            # The library sapling is cut off at grade. Flare the original
            # bark rings around the root, retaining seam and fork continuity.
            angle=np.arctan2(xyz[:,2],xyz[:,0])
            foot=np.clip(1.-xyz[:,1]/.082,0.,1.15)
            ridge=(.5+.5*np.cos(5*angle+foot+1.1*np.sin(3*angle)))**3
            spread=1.+foot**3*(.45+1.28*ridge)
            xyz[:,[0,2]]*=spread[:,None]
        # Normal length stores sky access, decoded before normal transformation.
        enc = normal[keep]*(.5+.5*sample(pos[keep])[:,None])
        if name=="tree_small_02" and i==2:
            # Refit the normals of the deformed collar, keeping optical access.
            txyz=xyz[idx]
            normals=np.cross(txyz[:,1]-txyz[:,0],txyz[:,2]-txyz[:,0])
            smooth=np.zeros_like(enc)
            for axis in range(3):
                np.add.at(smooth,idx[:,axis],normals)
            norm=np.linalg.norm(smooth,axis=1)
            update=(foot>0)&(norm>1.e-10)
            enc[update]=smooth[update]*(np.linalg.norm(enc[update],axis=1)/norm[update])[:,None]
        packed = np.rint(np.column_stack((xyz*30000,enc*30000,uv[keep]*4096)))
        if not np.all(np.abs(packed)<32768):
            raise ValueError("chart or stem out of range")
        print(name,i,len(keep),len(idx),flush=True)
        with (dest/f"{name}-{i}.tree").open("wb") as out:
            out.write(struct.pack("<4sII",b"TR01",len(keep),idx.size))
            packed.astype("<i2").tofile(out)
            idx.astype("<u4").tofile(out)


if __name__ == "__main__":
    source, library, target = map(Path,sys.argv[1:])
    target.mkdir(parents=True,exist_ok=True)
    optimizer = ct.CDLL(str(library.resolve()))
    bake(source,optimizer,target,"tree_small_02",1,[90000,460000,30000])
    bake(source,optimizer,target,"island_tree_02",1,[30000,245000,125000])
    bake(source,optimizer,target,"pine_tree_01",2,[25000,82000,1780000,5000])
