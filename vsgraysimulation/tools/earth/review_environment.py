"""Locked Kaikoura Vulkan environment views. No edits to terrain or source imagery."""
import json
import os
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

REGION = Path(__file__).resolve().parents[2] / 'models/Terrain/Regions/kaikoura/semantic'
# Name, eye, target, UTC, exposure, cover, ceiling closure, visibility, humidity, rain, base, top.
VIEWS = [
    ('coast', (-147,85,65), (-228,94,281), 0, 1., .26,.02,42000,.48,0,1400,2900),
    ('sunset', (-140,90,-185), (-1120,128,-630), 7.55, 1.35,.36,.09,32000,.60,0,1700,3400),
    ('valley', (-147,56,65), (-228,49,281), 17.2, 1.45,.4,.17,1600,.97,0,580,1850),
    ('rain', (-147,85,65), (-228,94,281), 0, 1., .95,.92,4600,.96,11,550,2300),
    ('under', (-120,520,0), (750,810,840), 1, 1., .69,.35,26000,.72,0,850,2800),
    ('gap', (-120,1500,0), (750,1610,840), 1, 1., .69,.35,26000,.72,0,850,2800),
    ('above', (-120,3200,0), (750,2930,840), 1, 1., .69,.35,26000,.72,0,850,2800),
    ('high', (0,30000,0), (12000,0,-17000), 1, 1., .69,.35,26000,.72,0,850,2800),
    ('limb', (0,400000,0), (0,-405000,-1100000), 1, 1., .69,.35,26000,.72,0,850,2800),
    ('inside', (-2699,1178,1184), (-1990,1290,1620), 1, 1., .69,.35,26000,.72,0,850,2800),
    ('fringe', (-1070,1830,660), (-2700,1530,1184), 1, 1., .69,.35,26000,.72,0,850,2800),
    ('shafts', (-147,48,65), (-1080,160,507), 6.4, 1., .56,.09,3900,.95,0,750,2300),
    ('moon', (-140,40,-185), (-1120,110,-630), 11, 68000., .18,.01,34000,.55,0,1600,2900),
    ('moonlit', (-140,40,-185), (-1120,110,-630), 11, 68000., .18,.01,34000,.55,0,1600,2900),
]

LAYERED = [
    ('morning', (-146,135,-142), (975,339,460), 18.7, 1.3,.58,.06,29000,.71,0,950,3650),
    ('sunbreak', (2800,1930,-2060), (-2699,2360,1184), 6.9, 1.1,.66,.13,31000,.68,0,780,3800),
    ('summit', (-1240,2900,590), (-2900,2150,1630), 5.35, 1.,.74,.21,34000,.79,0,890,3650),
    ('dusk', (-132,130,-183), (-1120,244,362), 7.65, 1.6,.54,.10,32000,.60,0,1200,3650),
]
UPPER_LAYERS = [(4120,5310,.32),(7600,8580,.46)]


def group(viewer, output, views, offset, layers=(), wetness=None, movie=False, profile=False):
    scene = json.loads((REGION/'roam.json').read_text())
    output.mkdir(parents=True,exist_ok=True)
    with TemporaryDirectory(dir=output) as tmp:
        work=Path(tmp)
        route,track=work/'camera.route',work/'forcing.vweather'
        with route.open('w') as camera,track.open('w') as weather:
            print('native-weather-track-v1',file=weather)
            for i,(name,eye,target,hour,ev,cover,gray,vis,rh,rain,base,top) in enumerate(views):
                t=90+(offset+i)/24
                print(t,*eye,*target,ev,file=camera)
                print(t,2026,12,24 if name=='moonlit' else 8,hour,cover,rain,0,rh,8,70,vis,base,top,min(1,rain*.08) if wetness is None else wetness,0,
                      120 if vis<2000 else 450,gray,0,676.58,246.25,file=weather)
        options=[v for layer in layers for v in ('--cloud-layer',*layer)]
        cmd=[viewer,work,1280,720,*views[0][1],*views[0][2],'--fov',55,*options,'--route',route,
             '--exposure',views[0][4],'--readback','display','--weather-track',track,'--terrain-imagery-tiers',REGION/scene['terrain_imagery_tiers'],
             '--water-appearance',REGION/scene['water_appearance'],'--earth-map',REGION/scene['earth_map'],
             '--earth-patch-bounds',*scene['bounds_xz_m'],'--earth-patch-blend-m',100,'--earth-visible-tiles',120,
             '--earth-tile-wait-ms',5000,'--estimated-shore-floor-cutoff',scene['estimated_shore_floor_cutoff_m'],
             REGION/scene['voxel']]
        env=dict(os.environ,VSGRAYSIM_SYNC_IMAGERY='1')
        if profile:
            cmd[-1:-1]=['--warmup',4,'--serial']
            env['VSGRAYSIM_NATIVE_GPU_PASS_TIMINGS']='1'
        subprocess.run(list(map(str,cmd)),check=True,env=env)
        report={}
        for i,view in enumerate(views,1):
            root=work/f'frame-{i+4 if profile else i}'
            values=dict(line.split(' ',1) for line in (root/'frame.txt').read_text().splitlines() if ' ' in line)
            report[view[0]]={'input':view,'upper_layers':layers,'frame':{k:values[k] for k in ('device','surface-wetness','hybrid-lighting','utc','moon','moon-phase','moon-normal-irradiance','exposure','clip','sun','scene-seconds','imagery-pending-pages','cloud-cover','wind-speed-mps','fog-history-reused','cloud-history-reused',
                       'cloud-temporal','cloud-checkerboard','cloud-field-objects','cloud-shadow-tiles-updated','cloud-field-updates','cloud-coarse-light-objects','cloud-visible-objects','cloud-transport-bytes') if k in values}}
            if profile:
                if int(values['imagery-pending-pages']):
                    raise RuntimeError('pending imagery at '+view[0])
                report[view[0]]['frame'].update({k:v for k,v in values.items()
                                                if k.startswith('cloud-rays-')})
                timings={}
                for line in (root/'frame.txt').read_text().splitlines():
                    k,_,v=line.partition(' ')
                    if k in ('gpu-ms','render-readback-wall-ms') or k.startswith('gpu-pass-'):
                        timings[k]=timings.get(k,0.)+float(v)
                report[view[0]]['ms']=timings
            elif movie:
                if int(values['imagery-pending-pages']):
                    raise RuntimeError('missing imagery at '+view[0])
            else:
                subprocess.run(['ffmpeg','-loglevel','error','-y','-i',root/'color.ppm',output/(view[0]+'.png')],check=True)
        if movie:
            subprocess.run(['ffmpeg','-loglevel','error','-y','-framerate','24','-start_number','1',
                            '-i',work/'frame-%d/color.ppm','-c:v','libx264rgb','-crf','0',
                            '-preset','veryfast',output/'motion.mkv'],check=True)
        return report


# Fixed optics across builds. Last three poses are consecutive frames for
# history reconstruction. The orbit views use the original single layer.
BIOMES = [
    ('ocean',(430,37,-350),(1380,-82,-485),1,1.,.57,.10,38000,.68,0,780,3500),
    ('glint',(-140,22,-185),(-1120,106,-630),7.15,1.24,.53,.08,26000,.76,0,750,3100),
    ('district',(-147,44,65),(-213,9,235),.7,1.,.57,.09,31000,.64,0,920,3880),
    ('town',(-147,38,65),(-221,19,241),6.5,1.14,.58,.10,12000,.8,0,920,3880),
    ('forest',(-222,49,255),(-240,80,389),.6,1.,.58,.11,36000,.65,0,780,3570),
    ('trees',(-232.4,77.4,386.1),(-233,74.2,379.75),5.6,1.1,.53,.08,3900,.95,0,780,3570),
    ('reef',(96,6,41),(137,-2,62),.4,1.,.53,.06,38000,.63,0,850,3300),
    ('surge',(-322,20,-17),(-255,-4,44),17.9,1.35,.63,.14,7600,.89,0,700,3400),
    ('tower',(2700,1270,-1920),(-2699,2780,1184),4.8,1.,.75,.22,28000,.86,0,650,6800),
    ('bank',(-1240,2900,590),(-2900,2150,1630),5.35,1.,.74,.21,34000,.79,0,890,3650),
    ('backlit',(2800,1930,-2060),(-2699,2360,1184),6.9,1.1,.66,.13,31000,.68,0,780,3800),
    *[(f'light{i}',(-147+i*.18,48,65),(-1080,160,507),6.4,1.,.56,.09,3900,.95,0,750,2300)
      for i in range(3)],
]
ORBIT = [next(v for v in VIEWS if v[0]==key) for key in ('inside','high','limb')] + [
    ('horizon',(0,400000,0),(-1190000,-275000,160000),6.5,1.,.52,.07,36000,.65,0,920,3400),
]


# Repeat the same route with only the residual film changed (no rainfall,
# no time offset and no temporal history shared between dry and wet passes).
GROUND = [
    ('street',(-175,7.2,141),(-205,7.3,153),4.2,1.,.41,.07,32000,.65,0,830,3450),
    ('lane',(-235,8.2,180),(-260,7.6,189),1.7,1.,.46,.08,32000,.65,0,830,3450),
    ('grove',(-560,9.38,-10),(-559.7,11.6,-19.7),5.3,1.,.4,.06,31000,.66,0,890,3500),
    ('floor',(-561.8,11.45,-15.8),(-559.8,8.12,-17.83),.7,1.,.4,.06,31000,.66,0,890,3500),
    ('rock',(341.8,13.1,74.7),(341.2,9.8,63.3),3.8,1.,.45,.06,31000,.66,0,890,3500),
    ('slope',(-494,72.95169,447.3),(-494,71.81169,443.5),5.6,1.,.46,.08,31000,.66,0,890,3500),
]
CONTEXT = [v for v in BIOMES if v[0] in ('district','forest','reef','ocean','bank','backlit')]


# Locked low-sun, broken deck, high cloud sea and regional/planetary
# handoff. Use the same Kaikoura world and additional layers throughout.
FRONTS = [
    ('shafts',(-147,48,65),(-1080,160,507),6.4,1.,.56,.09,3900,.95,0,750,2300),
    ('coastal_gaps',(355,90,-420),(-1040,245,56),6.65,1.,.72,.25,11200,.86,0,780,3400),
    ('valley_light',(-191,215,360),(-1300,95,530),5.5,1.,.69,.25,13200,.82,0,720,3100),
    ('breaking',(318,510,-370),(-1850,180,72),5.9,1.,.81,.46,18900,.84,0,850,4100),
    ('side',(-1530,1520,215),(-4600,1620,1940),5.6,1.,.74,.21,34000,.79,0,890,3650),
    ('bank',(-1240,2900,590),(-2900,2150,1630),5.35,1.,.74,.21,34000,.79,0,890,3650),
    ('sea',(2200,3980,-950),(-11060,1730,3550),4.9,1.,.86,.44,44000,.87,0,810,3650),
    ('front',(0,7800,0),(-14900,500,8800),2.4,1.,.85,.39,46000,.84,0,870,3540),
    ('stratosphere',(0,30000,0),(12000,0,-17000),1,1.,.69,.35,26000,.72,0,850,2800),
]


def shaft_sweep():
    """Four sites, five solar positions per site, same exposure throughout."""
    sites = [((240,300,-920),430,.70,.28,9000,570,2200),
             ((-450,175,700),130,.85,.41,14000,760,3500),
             ((-770,240,-200),430,.79,.17,17500,880,2900),
             ((110,86,-480),130,.83,.33,8400,610,2600)]
    views=[]
    for j,(eye,dz,cover,gray,visibility,base,top) in enumerate(sites):
        target=(eye[0]-1040,eye[1]+130,eye[2]+dz)
        for k,hour in enumerate((3.7,4.5,5.15,5.7,6.16)):
            views.append((f'h{j}{k}',eye,target,hour,1.,cover,gray,visibility,.91,0,base,top))
    return views


def cloud_front_flight(viewer, output):
    """Two matched four-second tracks, one above the bank and one below it."""
    route=[]
    shots=[(next(v for v in FRONTS if v[0]=='front'),(-820.,-290.,-540.),1900.),
           (('inlet',(240,110,-360),(-760,230,80),6.38,1.,.70,.17,7900,.93,0,490,3180),
            (-89.,28.,-116.),-310.)]
    for (key,eye,target,*weather),travel,pan in shots:
        for i in range(96):
            t=(i-48)/96.
            point=tuple(a+b*t for a,b in zip(eye,travel))
            aim=tuple(a+b*t for a,b in zip(target,travel))
            route.append((f'{key}{i:03}',point,(*aim[:2],aim[2]+pan*t),*weather))
    report=group(viewer,output,route,0,UPPER_LAYERS,movie=True)
    (output/'motion.json').write_text(json.dumps(report,separators=(',',':'))+'\n')


def cloud_crossing(viewer, output):
    """Climb through the locked cloud-detail column, then look back over the bank."""
    weather=next(v[3:] for v in VIEWS if v[0]=='inside')
    route=[]
    for frame in range(192):
        t=frame/191
        # A constant-rate climb is useful for checking LOD changes. Ease the
        # pitch down only as the camera passes the condensation boundary.
        u=min(1.,max(0.,(t-.26)/.65))
        pitch=.34-1.02*u*u*(3.-2.*u)
        eye=(-2860.+410.*t,740.+1960.*t,1090.+236.*t)
        target=(eye[0]+710.,eye[1]+710.*pitch,eye[2]+360.)
        route.append((f'climb{frame:03}',eye,target,*weather))
    report=group(viewer,output,route,0,UPPER_LAYERS,movie=True)
    (output/'motion.json').write_text(json.dumps(report,separators=(',',':'))+'\n')


def motion_review(viewer, output):
    # Camera cuts exercise history invalidation. All stretches have an 8 m/s wind.
    poses = {v[0]: v for v in GROUND+CONTEXT}
    route=[]
    for key,travel in [('grove',1.4),('forest',10.),('street',3.),('reef',1.6),('bank',140.)]:
        _,eye,target,*weather=poses[key]
        for i in range(48):
            dx=(i/47-.5)*travel
            route.append((key+str(i),(eye[0]+dx,*eye[1:]),(target[0]+dx*.4,*target[1:]),*weather))
    report=group(viewer,output,route,0,UPPER_LAYERS,.92,True)
    (output/'motion.json').write_text(json.dumps(report,separators=(',',':'))+'\n')


def capture(viewer, output, layered=False, biomes=False, surfaces=False, cloud_detail=False, facade=False, cloud_ascent=False):
    # Separate precision groups so that the previous renderer, too, captures
    # the night at FP32. The scene, UTC and display exposure stay identical.
    if cloud_ascent:
        # Tilt through the same sky column as "inside", then climb through
        # the upper boundary without changing the weather or exposure.
        weather=next(v[3:] for v in VIEWS if v[0]=='inside')
        views=[('ceiling',(-2699,1178,1184),(-2830,1830,925),*weather),
               ('cavity',(-2699,1450,1184),(-2220,1650,1350),*weather),
               ('lip',(-2699,1770,1184),(-2180,1800,1300),*weather),
               ('summit',(-2699,2100,1184),(-2240,1820,1350),*weather)]
        report=group(viewer,output,views,0,UPPER_LAYERS)
    elif facade:
        views=[('foot',(-184,6.75,152.6),(-187.3,6.93,156.8),*GROUND[0][3:]),
               ('eave',(-189,6.45,152.8),(-187.3,7.08,156.8),*GROUND[0][3:])]
        report=group(viewer,output,views,0,UPPER_LAYERS)
    elif cloud_detail:
        views=[v for v in VIEWS if v[0] in ('under','fringe','inside','above')]
        report=group(viewer,output,views,0,UPPER_LAYERS)
    elif surfaces:
        report=group(viewer,output,GROUND,0,UPPER_LAYERS,0.)
        wet=[('wet_'+v[0],*v[1:]) for v in GROUND]
        report.update(group(viewer,output,wet,0,UPPER_LAYERS,.92))
        report.update(group(viewer,output,CONTEXT,0,UPPER_LAYERS))
    elif biomes:
        report=group(viewer,output,BIOMES,0,UPPER_LAYERS)
        report.update(group(viewer,output,ORBIT,len(BIOMES)))
    elif layered:
        report=group(viewer,output,LAYERED,0,UPPER_LAYERS)
    else:
        report=group(viewer,output,VIEWS[:-2],0)
        report.update(group(viewer,output,VIEWS[-2:],len(VIEWS)-2))
    (output/'capture.json').write_text(json.dumps(report,indent=2)+'\n')

if __name__=='__main__':
    from argparse import ArgumentParser
    parser=ArgumentParser(description=__doc__)
    parser.add_argument("viewer",type=Path)
    parser.add_argument("output",type=Path)
    modes=parser.add_mutually_exclusive_group()
    for name in ("motion","fronts","shaft-sweep","cloud-front-flight","cloud-crossing","layered","biomes","surfaces","cloud-detail","facade","cloud-ascent"):
        modes.add_argument("--"+name,action="store_true")
    args=parser.parse_args()
    if args.cloud_front_flight:
        cloud_front_flight(args.viewer,args.output)
    elif args.fronts or args.shaft_sweep:
        report=group(args.viewer,args.output,FRONTS if args.fronts else shaft_sweep(),0,UPPER_LAYERS)
        (args.output/'capture.json').write_text(json.dumps(report,indent=2)+'\n')
    elif args.cloud_crossing:
        cloud_crossing(args.viewer,args.output)
    elif args.motion:
        motion_review(args.viewer,args.output)
    else:
        capture(args.viewer,args.output,layered=args.layered,biomes=args.biomes,
                surfaces=args.surfaces,cloud_detail=args.cloud_detail,facade=args.facade,cloud_ascent=args.cloud_ascent)
