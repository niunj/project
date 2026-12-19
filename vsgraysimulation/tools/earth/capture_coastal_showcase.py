"""Record the Taipei descent, a staged deck effect and a separately geolocated Kaikoura close-up."""
import argparse
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile

import numpy as np
from PIL import Image, ImageDraw, ImageFont
from capture_taipei_sea_flyby import capture, medium, smooth
from capture_taipei_orbit_films import COAST, FPS, MAP, RUNNER, WARMUP

LAYERS = ((3750, 4750, .22), (7900, 9000, .27))
REGION = Path('models/Terrain/Regions/kaikoura/semantic')
LAYER_ARGS = [value for layer in LAYERS for value in ('--cloud-layer', *map(str, layer))]


def record(folder, route, options, archive, preview):
    folder.mkdir(parents=True, exist_ok=True)
    np.savetxt(folder/'camera.route', route, fmt='%.9f')
    size = (960, 540) if preview else (1920, 1080)
    args = [RUNNER, '--native-flight', folder, *size, *route[0][1:7], '--readback', 'display',
            '--warmup', WARMUP, '--route', folder/'camera.route', *options, archive]
    subprocess.run(list(map(str,args)), env={**os.environ,'QT_QPA_PLATFORM':'offscreen'},check=True)


def deck(folder, prop, preview):
    # Camera blocking and display-only keyframes in the ship shot's local chart.
    folder.mkdir(parents=True,exist_ok=True)
    samples, route = [], []
    take = range(0, 6*FPS, 12 if preview else 1)
    origin = np.array([0., 10., 62.])
    for frame in take:
        t = frame/FPS
        clock = 60.8+t
        age = t-1.1
        u = max(0., age)
        height = 104.*(u/3.4)**1.56
        look = smooth(u/3.15)
        eye = np.array([54.+5.*look, 28.+4.*look, 113.+9.*look])
        focus = origin + [-2., 1.6 + 42.*look, -2.]
        route.append([clock,*eye,*focus])
        if age<=0: continue
        pos = origin + [0., height, 0.]
        pose = np.eye(4)
        pose[:3,:3] = np.array([[1,0,0],[0,0,1],[0,-1,0]])*2.3
        pose[:3,3] = pos
        # Painted prop and keyframed optical media; the lowest plume billows
        # persist and drift even after the moving prop has left the frame.
        volumes = []
        root = pos - [0,1.8,0]
        if height>2.3:
            length = min(height-1.8, 5.7+.45*math.sin(17*t))
            volumes.append(medium(root,root-[0,length,0],.42,(1900,780,clock,1.),1.4))
        heights = np.linspace(0, min(u,3.8), 10)
        for a,b in zip(heights,heights[1:]):
            def parcel(at):
                h=104.*(max(0,u-at)/3.4)**1.56
                return origin + [0.75*at*math.sin(3.1*(t-at)),max(.15,h-2.),.65*at*math.cos(2.8*(t-at))]
            start,end = parcel(a),parcel(b)
            delta=end-start
            if np.linalg.norm(delta)<.05: continue
            width=.30+1.62*b
            fade=1-smooth(b/3.8)
            wisp=medium(start-.08*delta,end+.08*delta,width,(285,280,clock,-(.70+.20*smooth(b/2.8))),3.1*fade/(1+1.25*b)**1.4)
            wisp[13:]=[a,b,1]
            volumes.append(wisp)
        for k in range(4):
            lifetime=u-.16*k
            if not 0<lifetime<3.9: continue
            phi=k*2.4
            center=origin+[.85*lifetime*math.cos(phi),.65+.34*lifetime,.93*lifetime*math.sin(phi)]
            radius=.5+1.5*math.sqrt(lifetime)
            puff=medium(center,center+np.array([.62,.40,.21])*radius,radius,
                        (290,280,clock,-.78),1.65*(1-smooth(lifetime/3.9))/(1+lifetime))
            puff[13:]=[lifetime,lifetime+.06,1]
            volumes.append(puff)
        samples.append([clock,*pose.T.ravel(),len(volumes),*(v for item in volumes for v in item)])
    track = folder/'deck.track'
    with track.open('w') as stream:
        stream.write(f'native-display-track-v1 "{prop.resolve()}" "display-prop"\n')
        for row in samples:
            stream.write(' '.join(str(x) for x in row)+'\n')
    record(folder,route,['--object','vessel','--fov',47,'--planetary','--exposure',1,
           '--earth-map',MAP,'--earth-visible-tiles',96,'--utc-date',2026,9,10,'--utc-hour',1.5,
           '--display-track',track,*LAYER_ARGS],COAST,preview)


def sky(folder,preview):
    # Cross the upper bank obliquely. Its across-wind span and the
    # middle deck below remain visible in the same field of view.
    route=[]
    for i in range(0,5*FPS,12 if preview else 1):
        t=i/FPS
        w=i/(5*FPS-1)
        eye=np.array([3700.-980.*w,9660.-420.*w,4920.-1150.*w])
        target=np.array([1370.-390.*w,8270.+105.*w,585.+190.*w])
        route.append([31.+t,*eye,*target])
    record(folder,route,['--object','vessel','--planetary','--fov',56,'--exposure',1,
           '--earth-map',MAP,'--earth-visible-tiles',96,'--utc-date',2026,9,10,
           '--utc-hour',1.5,*LAYER_ARGS],COAST,preview)


def terrain(folder,preview):
    plan=json.loads((REGION/'roam.json').read_text())
    # Glide across the surveyed hillside to an oblique look at the coast.
    a,b=plan['viewpoints'][3],plan['viewpoints'][0]
    route=[]
    for i in range(0,8*FPS,12 if preview else 1):
        t=i/FPS
        w=smooth(i/(8*FPS-1))
        eye=(1-w)*np.array(a['eye_m'])+w*np.array(b['eye_m'])
        target=(1-w)*np.array(a['target_m'])+w*np.array(b['target_m'])
        route.append([t,*eye,*target])
    record(folder,route,['--fov',53,'--weather',plan['weather'],'--exposure',plan['exposure'],
        '--utc-date',2026,12,8,'--utc-hour',0,'--terrain-imagery-tiers',REGION/plan['terrain_imagery_tiers'],
        '--water-appearance',REGION/plan['water_appearance'],'--earth-map',REGION/plan['earth_map'],
        '--earth-patch-bounds',*plan['bounds_xz_m'],'--earth-patch-blend-m',plan.get('earth_patch_blend_m',100),
        '--earth-visible-tiles',120,'--earth-tile-wait-ms',900,
        '--estimated-shore-floor-cutoff',plan['estimated_shore_floor_cutoff_m']],REGION/plan['voxel'],preview)


def contact_sheet(work,output):
    views=[('flight',9.0,'台北上空 · 高空俯视'),('sky',2.3,'高层冰云 · 斜向穿行'),
           ('flight',21.8,'台北近海 · 低云云顶'),('flight',38.8,'低空 · 飞机与船'),
           ('deck',2.8,'甲板 · 火焰与尾烟'),('terrain',6.7,'凯库拉 · 实测海岸')]
    sheet=Image.new('RGB',(1440,604),'#15212b')
    draw=ImageDraw.Draw(sheet)
    font=ImageFont.truetype('/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc',19)
    for n,(shot,seconds,label) in enumerate(views):
        with Image.open(work/shot/f'frame-{WARMUP+1+round(seconds*FPS)}'/'color.ppm') as frame:
            x,y=(n%3)*480,(n//3)*302
            sheet.paste(frame.resize((480,270),Image.Resampling.LANCZOS),(x,y))
            draw.text((x+12,y+272),label,fill='white',font=font)
    sheet.save(output,quality=92)


def assemble(work, output):
    shots=[('flight',0,12*FPS,'台北近海  ·  从太空下降'),
           ('sky',0,5*FPS,'台北上空  ·  9 公里高度侧望云层'),
           ('flight',12*FPS,24*FPS,'台北近海  ·  从高云到低云'),
           ('flight',34*FPS,48*FPS+1,'台北近海  ·  海空飞越'),
           ('deck',0,6*FPS,'台北近海  ·  甲板升空尾烟'),
           ('terrain',0,8*FPS,'新西兰凯库拉  ·  5 cm 正射影像 / 1 m LiDAR 地形')]
    report={}
    all_timings=[]
    output.parent.mkdir(exist_ok=True,parents=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        clips=[]
        for name,first,end,title in shots:
            count=end-first
            segment=f'{name}-{first}'
            folder=work/name
            timings=[]
            route=np.loadtxt(folder/'camera.route')
            if len(route)<end: raise ValueError(f'{name}: incomplete route')
            for i,row in enumerate(route[first:end],first):
                text=(folder/f'frame-{WARMUP+1+i}/frame.txt').read_text()
                d=dict(line.split(' ',1) for line in text.splitlines() if ' ' in line)
                expected_utc='2026 12 8 0' if name=='terrain' else '2026 9 10 1.5'
                if (abs(float(d['scene-seconds'])-row[0])>.001 or d['size']!='1920 1080'
                        or d['utc']!=expected_utc or d['exposure']!='1'):
                    raise ValueError(f'{name}: invalid receipt {i}')
                if name=='deck' and 1.5<i/FPS<3.7 and '"display-prop"' not in text:
                    raise ValueError(f'deck prop missing at {i}')
                timings.append([float(d['gpu-ms']),float(d['render-readback-wall-ms'])])
            all_timings.extend(timings)
            index=math.ceil(.95*count)-1
            gpu,wall=np.sort(timings,axis=0)[index]
            report[segment]=dict(frames=count,device=d['device'],utc=d['utc'],exposure=float(d['exposure']),
                                 gpu_p95_ms=gpu,render_readback_p95_ms=wall)
            clip=Path(tmp)/(segment+'.mp4')
            textfilter=("drawtext=fontfile=/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc:"
                        f"text='{title}':x=48:y=h-th-38:fontsize=30:fontcolor=white:box=1:boxcolor=black@0.5:"
                        "boxborderw=10:enable='lt(t,3)'")
            subprocess.run(['ffmpeg','-loglevel','error','-framerate',str(FPS),'-start_number',str(WARMUP+1+first),
                            '-i',folder/'frame-%d/color.ppm','-frames:v',str(count),'-vf',textfilter,
                            '-c:v','libx264','-threads','6','-crf','18','-pix_fmt','yuv420p',clip],check=True)
            clips.append(clip)
        manifest=Path(tmp)/'clips.txt'
        manifest.write_text(''.join(f"file '{clip.name}'\n" for clip in clips))
        video=Path(tmp)/'film.mp4'
        subprocess.run(['ffmpeg','-loglevel','error','-f','concat','-safe','0','-i',manifest,'-c','copy',
                        '-movflags','+faststart',video],check=True)
        probe=subprocess.check_output(['ffprobe','-v','error','-select_streams','v:0','-show_entries',
            'stream=nb_frames,width,height,r_frame_rate','-of','json',video],text=True)
        stream=json.loads(probe)['streams'][0]
        if (int(stream['nb_frames'])!=len(all_timings) or (stream['width'],stream['height'])!=(1920,1080)
                or stream['r_frame_rate']!=f'{FPS}/1'):
            raise ValueError('encoded showcase does not match recorded frames')
        video.replace(output)
    contact_sheet(work,output.with_suffix('.jpg'))
    gpu,wall=np.sort(all_timings,axis=0)[math.ceil(.95*len(all_timings))-1]
    meta=dict(overall=dict(frames=len(all_timings),gpu_p95_ms=gpu,render_readback_p95_ms=wall),fps=FPS,size=[1920,1080],percentile='nearest rank, recorded source frames only',
              taipei=dict(source='Sentinel-2B 2024-02-14 / Copernicus GLO-30 DSM',
                          primary_base_top_m=[1400,3200], upper_visual_layers_base_top_m_cover=LAYERS),
              kaikoura=dict(source='LINZ orthophoto / LiDAR bare-earth DEM',source_ortho_m=.05,source_dem_m=1),
              shots=report)
    output.with_suffix('.json').write_text(json.dumps(meta,indent=2)+'\n')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('shot',choices=['flight','sky','deck','terrain','assemble','all'])
    parser.add_argument('--work',type=Path,default=Path('build/coastal-showcase'))
    parser.add_argument('--output',type=Path,default=Path('docs/media/native-scene-quality/taipei-orbit/coastal-showcase.mp4'))
    parser.add_argument('--preview',action='store_true')
    args=parser.parse_args()
    work=args.work/('preview' if args.preview else 'full')
    if args.shot in ('flight','all'):
        capture(work/'flight',None,args.preview,LAYERS)
    if args.shot in ('sky','all'):sky(work/'sky',args.preview)
    if args.shot in ('deck','all'):deck(work/'deck',work/'flight/high.vxdraw',args.preview)
    if args.shot in ('terrain','all'):terrain(work/'terrain',args.preview)
    if args.shot in ('assemble','all') and not args.preview:assemble(work,args.output)
