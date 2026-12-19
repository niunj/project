"""Render two visual flybys during the Taipei orbital descent."""
import argparse
import math
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

import numpy as np
from capture_taipei_orbit_films import COAST, FPS, MAP, RUNNER, WARMUP, sample_descent


def smooth(x):
    x = np.clip(x, 0, 1)
    return x * x * (3 - 2 * x)


def unit(v):
    return v / np.linalg.norm(v)


def actor(high, t):
    # Artist-authored motion for the shot. The OBJ noses point along local +Z.
    u = t - (16 if high else 39.5)
    center = np.array([6500., 8900., 2100.] if high else [85., 225., 230.])
    travel = 52 if high else 76
    bend = .26 * u
    pos = center + [travel*u, 2.3*math.sin(bend), -travel*(.19*u+.045*u*u)]
    forward = unit(np.array([travel, .598*math.cos(bend), -travel*(.19+.09*u)]))
    side = unit(np.cross([0., 1., 0.], forward))
    up = np.cross(forward, side)
    bank = (.08 if high else .33) * math.sin(.65*u)
    basis = np.column_stack((side*math.cos(bank)+up*math.sin(bank),
                             up*math.cos(bank)-side*math.sin(bank), forward))
    return pos, basis


def medium(start, end, radius, optical, sigma):
    axis = end-start
    length = np.linalg.norm(axis)
    return [*start, radius, *(axis/length), length, *optical, sigma, 0, 0, 0]


def visual_sample(high, t):
    pos, basis = actor(high, t)
    forward = basis[:, 2]
    nozzle_z = -.80 if high else -6.35
    nozzle_y = 0 if high else .08
    nozzle = pos + basis @ [0, nozzle_y, nozzle_z]
    phase = t * 11
    flame_length = (.9 if high else 1.9) * (1+.07*math.sin(phase))
    volumes = [medium(nozzle, nozzle-forward*flame_length, .087 if high else .45,
                      (1940 if high else 1680, 650, t, 1.), 2.8 if high else .9)]
    if high:
        volumes.append(medium(nozzle, nozzle-forward*.40*flame_length, .061,
                              (2260, 1250, t, 1.), 3.4))
    # Sample earlier attachment positions. Old wisps broaden and drift away
    # while their root stays attached to the nozzle or wing in the current pose.
    ages = ([0, .055, .16, .34, .62, 1.0, 1.55, 2.25, 3.1] if high
            else [0, .075, .20, .39, .66, 1.05, 1.55, 2.15])
    for side in ([0] if high else [-1, 1]):
        def wake(age):
            emitted = t-age
            old, rotation = actor(high, emitted)
            attach = [0, nozzle_y, nozzle_z-.25] if high else [side*4.45, -.10, -1.50]
            # Coherent rolling wisps. A packet retains its phase as it ages.
            phase = 1.8*emitted + side*.65
            spread = age*(1-math.exp(-2*age))
            curl = rotation[:,0]*(.53*math.sin(phase)+.19*math.sin(2.7*phase))
            curl += rotation[:,1]*(.48*math.cos(phase)+(.34 if high else -.42))
            return old + rotation @ attach + spread*curl
        for a, b in zip(ages, ages[1:]):
            overlap = .085*(b-a)
            left, right = max(0, a-overlap), b+overlap
            age = .5*(a+b)
            radius = (.16+.69*age) if high else (.15+.49*age)
            sigma = (2.95 if high else 1.30)/(1+1.75*age)**1.75
            sigma *= 1-smooth(age/ages[-1])
            if side:
                sigma *= .88+.12*math.sin(2.7*(t-age)+side*.4)
            plume = medium(wake(left), wake(right), radius, (285, 280, t, -.97), sigma)
            # The display track applies scene wind to each endpoint at playback.
            plume[13:] = [left, right, 1]
            volumes.append(plume)
    pose = np.eye(4)
    pose[:3,:3], pose[:3,3] = basis, pos
    return [*pose.T.ravel(), len(volumes), *(v for row in volumes for v in row)]


def write_tracks(directory, indices):
    base, _, _ = sample_descent()
    base = np.asarray(base)[:, 1:]
    timebase = np.arange(len(base))/FPS
    route, tracks = [], [[], []]
    for i in indices:
        t = i/FPS
        elapsed = 12.8 + t
        original = t - np.clip(t-12, 0, 8) - np.clip(t-35.5, 0, 8)
        coords = np.array([np.interp(original, timebase, col) for col in base.T])
        eye, direction = coords[:3], unit(coords[3:]-coords[:3])
        for k,(start,stop) in enumerate([(10.4,21.6),(33.9,45.1)]):
            if not start <= t <= stop:
                continue
            high = k==0
            tracks[k].append([elapsed, *visual_sample(high, t)])
            w = smooth((t-start)/2.5)*smooth((stop-t)/2.5)
            pos, rotation = actor(high,t)
            reveal = smooth((t-start-2.8)/5.4)
            distance = (3.6+8.5*reveal) if high else (23+22*reveal)
            az = -.34 + .42*math.sin((t-start)*.37)
            chase = pos + distance*np.array([az, .32+.12*reveal, .94])
            eye = (1-w)*eye + w*chase
            focus = pos - rotation[:,2] * (distance*(.10+.13*reveal))
            direction = unit((1-w)*direction + w*unit(focus-eye))
        route.append([elapsed,*eye,*(eye+direction*max(50,eye[1]))])
    def rows(path, data, header=''):
        path.write_text(header+''.join(' '.join(f'{x:.9f}' if not isinstance(x,int) else str(x)
                                                for x in row)+'\n' for row in data))
    rows(directory/'camera.route',route)
    options=[]
    for name,model,samples in zip(['high','low'],['AGM-114','F-16'],tracks):
        if not samples:
            continue
        archive=(directory/f'{name}.vxdraw').resolve()
        source=Path('models')/model/f'{model}.obj'
        if name=='high':
            # The film prop uses the painted finish. The source diffuse map
            # already encodes the dark paint; preserve its value and markings.
            painted=directory/'painted-prop'
            painted.mkdir(exist_ok=True)
            shutil.copyfile(source,painted/source.name)
            texture=source.with_suffix('.png')
            if not (painted/texture.name).exists():
                (painted/texture.name).symlink_to(texture.resolve())
            (painted/source.with_suffix('.mtl').name).write_text(
                'newmtl AGM_114\nKd 1 1 1\nKs .08 .08 .08\nPr .42\nPm .08\n'
                'd 1\nillum 2\nmap_Kd '+texture.name+'\n')
            source=painted/source.name
        subprocess.run(['build/vsgraysim_native_export','model',source,archive,'y'],check=True)
        track=directory/f'{name}.track'
        rows(track,samples,f'native-display-track-v1 "{archive.name}" "{model}"\n')
        options.extend(['--display-track',track])
    return route, options


def capture(folder, output, preview, cloud_layers=()):
    folder.mkdir(exist_ok=True,parents=True)
    indices=([0,12*FPS,14*FPS,17*FPS,19*FPS,24*FPS,36*FPS,38*FPS,41*FPS,43*FPS,48*FPS]
             if preview else range(48*FPS+1))
    route,options=write_tracks(folder,indices)
    size = [960,540] if preview else [1920,1080]
    command=[str(RUNNER),'--native-flight',folder,*map(str,size),*map(str,route[0][1:]),
             '--fov','53','--exposure','1','--planetary','--earth-map',MAP,'--earth-visible-tiles','96',
             '--readback','display','--warmup',str(WARMUP),'--object','vessel','--utc-date','2026','9','10',
             '--utc-hour','1.5','--route',folder/'camera.route',*options,COAST]
    for layer in cloud_layers:
        command[-1:-1]=['--cloud-layer', *map(str,layer)]
    env={**os.environ,'QT_QPA_PLATFORM':'offscreen'}
    subprocess.run(command,env=env,check=True)
    finish(folder,output,preview,indices,route,size)


def finish(folder, output, preview, indices, route, size):
    for seq,(idx,row) in enumerate(zip(indices,route),WARMUP+1):
        receipt=(folder/f'frame-{seq}/frame.txt').read_text()
        for expected in ['exposure 1','utc 2026 9 10 1.5', 'size '+' '.join(map(str,size))]:
            if expected not in receipt.splitlines():raise ValueError(expected)
        # Draw IDs are culled by the current camera. Check the held tracking
        # views; an actor legitimately leaves the shot during a handoff.
        for start,stop,name in [(13,19,'AGM-114'),(36.5,42.5,'F-16')]:
            if start<=idx/FPS<=stop and f'"{name}"' not in receipt:
                raise ValueError(f'Actor missing from frame {seq}: {name}')
        time=float(next(l.split()[1] for l in receipt.splitlines() if l.startswith('scene-seconds ')))
        if abs(time-row[0])>.001:raise ValueError(f'Scene clock mismatch in frame {seq}')
    if preview or output is None:return
    output.parent.mkdir(exist_ok=True,parents=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        video=Path(tmp)/output.name
        subprocess.run(['ffmpeg','-loglevel','error','-framerate',str(FPS),'-start_number',str(WARMUP+1),
                        '-i',folder/'frame-%d/color.ppm','-frames:v',str(len(route)),'-c:v','libx264',
                        '-threads','5','-crf','17','-pix_fmt','yuv420p','-movflags','+faststart',video],check=True)
        video.replace(output)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--frames',type=Path,required=True)
    parser.add_argument('--preview',action='store_true')
    parser.add_argument('--output',type=Path,default=Path('docs/media/native-scene-quality/taipei-orbit/taipei-sea-flyby.mp4'))
    args=parser.parse_args()
    capture(args.frames,args.output,args.preview)
