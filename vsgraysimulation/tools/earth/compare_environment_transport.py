"""Matched cloud, sky and facade review. Inputs are review_environment.py capture prefixes."""
import argparse
import json
from pathlib import Path
import subprocess

import numpy as np
from PIL import Image

# Fixed 1:1 regions of the original 1280 x 720 display attachment.
CROPS = [
    ('surfaces', 'bank', '云顶受光', 335, 197),
    ('cloud-detail', 'inside', '厚云内部', 262, 286),
    ('surfaces', 'ocean', '海面天空倒影', 428, 261),
    ('facade', 'foot', '窗框与外墙', 60, 287),
]
CLOUD_CROPS = [
    CROPS[0], CROPS[1],
    ('cloud-ascent', 'ceiling', '云内向阳', 292, 136),
    ('cloud-ascent', 'summit', '俯视云絮', 330, 200),
]
FIELDS = ('device','utc','scene-seconds','exposure','clip','sun','moon','cloud-cover',
          'wind-speed-mps','surface-wetness','hybrid-lighting')


def compare(before, after, out, clouds=False):
    out.mkdir(exist_ok=True,parents=True)
    font = subprocess.check_output(['fc-match','-f','%{file}','Noto Sans CJK SC'],text=True)
    inputs,filters,outputs=[],[],[]
    metrics={}
    for row,(group,name,title,x,y) in enumerate(CLOUD_CROPS if clouds else CROPS):
        record=[]
        for col,(prefix,label) in enumerate(((before,'修改前'),(after,'修改后'))):
            root=Path(f'{prefix}-{group}')
            frame=json.loads((root/'capture.json').read_text())[name]
            if int(frame['frame']['imagery-pending-pages']):
                raise ValueError(f'{name} has pending imagery')
            record.append((frame['input'],frame['upper_layers'],*[frame['frame'][k] for k in FIELDS]))
            source=root/(name+'.png')
            with Image.open(source) as image:
                if image.size!=(1280,720):
                    raise ValueError(f'{name} requires the reference viewport')
                rgb=np.asarray(image.convert('RGB'),dtype=np.float32)[y:y+286,x:x+672]
            luma=rgb@np.array([.2126,.7152,.0722])
            p10,p90=np.percentile(luma,[10,90])
            metrics.setdefault(name,{'xywh':[x,y,672,286]})['after' if col else 'before']={
                'display_mean':round(float(luma.mean()),2),
                'display_p90_p10':round(float(p90-p10),2),
                'clipped_white_percent':round(float(100*np.mean(luma>=254)),3)}
            index=2*row+col
            inputs.extend(['-i',str(source)])
            filters.append(f'[{index}:v]crop=672:286:{x}:{y}:exact=1,pad=680:328:4:38:0x101b26,'
                           f"drawtext=fontfile='{font}':text='{title}    /    {label}':"
                           f'fontcolor=0xe2f1f9:fontsize=19:x=14:y=8[f{index}]')
            outputs.append(f'[f{index}]')
        if record[0]!=record[1]:
            raise ValueError(f'{name} input, camera or lighting mismatch')
    filters.append(''.join(outputs)+f'xstack=inputs={len(outputs)}:layout='+
                   '|'.join(f'{(i%2)*680}_{(i//2)*328}' for i in range(len(outputs))))
    subprocess.run(['ffmpeg','-loglevel','error','-y',*inputs,'-filter_complex',';'.join(filters),
                    '-frames:v','1',out/'transport.png'],check=True)
    (out/'display.json').write_text(json.dumps(metrics,indent=2)+'\n')



def fronts(before, after, out):
    """Compare uncropped Vulkan output only after checking all camera and weather fields."""
    from review_environment import FRONTS
    out.mkdir(exist_ok=True,parents=True)
    roots=[Path(f'{prefix}-fronts') for prefix in (before,after)]
    records=[json.loads((root/'capture.json').read_text()) for root in roots]
    font=subprocess.check_output(['fc-match','-f','%{file}','Noto Sans CJK SC'],text=True)
    names=[v[0] for v in FRONTS]
    titles=['低空薄雾','海岸云隙','山谷受光','破碎云底','侧望云墙','近处云顶','云海上方','远景云带','平流层俯视']
    report={}
    for name in names:
        a,b=[r[name] for r in records]
        if any(a[key]!=b[key] for key in ('input','upper_layers')) or any(
                a['frame'][key]!=b['frame'][key] for key in FIELDS):
            raise ValueError(f'{name}: unmatched camera, time, weather or device')
        report[name]=[]
        for root,record in zip(roots,(a,b)):
            if int(record['frame']['imagery-pending-pages']):
                raise ValueError(f'{name}: terrain still loading')
            with Image.open(root/f'{name}.png') as image:
                if image.size!=(1280,720):
                    raise ValueError(f'{name}: unexpected viewport')
                y=np.asarray(image.convert('RGB'),dtype=np.float32)@np.array([.2126,.7152,.0722])
                report[name].append(dict(mean=round(float(y.mean()),2),
                    white_percent=round(float(100*(y>=254).mean()),3)))
    for page in range(3):
        sources,filters=[],[]
        for row in range(3):
            i=page*3+row
            for col,label in enumerate(('修改前','修改后')):
                index=2*row+col
                sources.extend(['-i',roots[col]/f'{names[i]}.png'])
                filters.append(f'[{index}:v]scale=800:450:flags=lanczos,pad=808:490:4:36:0x101b26,'
                               f"drawtext=fontfile='{font}':text='{titles[i]}    /    {label}':"
                               f'fontcolor=0xe2f1f9:fontsize=19:x=14:y=7[f{index}]')
        filters.append(''.join(f'[f{i}]' for i in range(6))+'xstack=inputs=6:layout='+
                       '|'.join(f'{(i%2)*808}_{(i//2)*490}' for i in range(6)))
        subprocess.run(['ffmpeg','-loglevel','error','-y',*sources,'-filter_complex',';'.join(filters),
                        '-frames:v','1',out/f'fronts-{page+1}.png'],check=True)
    (out/'display.json').write_text(json.dumps(report,indent=2)+'\n')


def crossing(before, after, out):
    """Check matched flight inputs before combining the original display frames."""
    folders = (before, after)
    a, b = [json.loads((folder/'motion.json').read_text()) for folder in folders]
    if list(a) != list(b) or len(a) != 192:
        raise ValueError('incomplete cloud crossing')
    for key in a:
        for attr in ('input', 'upper_layers'):
            if a[key][attr] != b[key][attr]:
                raise ValueError(f'{key}: unmatched {attr}')
        for field in FIELDS:
            if a[key]['frame'][field] != b[key]['frame'][field]:
                raise ValueError(f'{key}: unmatched {field}')
    out.mkdir(exist_ok=True, parents=True)
    source = []
    for folder in folders:
        clip = folder/'motion.mkv'
        probe = ['ffprobe','-v','error','-count_frames','-select_streams','v:0',
                 '-show_entries','stream=width,height,r_frame_rate,nb_read_frames','-of','json',clip]
        stream = json.loads(subprocess.check_output(probe))['streams'][0]
        if (stream['width'],stream['height'],stream['r_frame_rate'],int(stream['nb_read_frames'])) != (1280,720,'24/1',len(a)):
            raise ValueError(f'{clip}: unmatched stream')
        source.extend(['-i',clip])
    font = subprocess.check_output(['fc-match','-f','%{file}','Noto Sans CJK SC'],text=True)
    filters = ['[0:v][1:v]hstack']
    for x, label in ((20,'优化前'),(1300,'优化后')):
        filters.append(f"drawtext=fontfile='{font}':text='{label}':fontsize=30:x={x}:y=20:"
                       "fontcolor=white:box=1:boxcolor=black@0.6:boxborderw=9")
    subprocess.run(['ffmpeg','-loglevel','error','-y',*source,'-filter_complex',','.join(filters),
                    '-c:v','libx264','-crf','16','-threads','5','-preset','fast','-pix_fmt','yuv420p',
                    '-movflags','+faststart',out/'crossing.mp4'],check=True)
    print(f'{len(a)} matched frames')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    for option in ('before','after','out'):
        parser.add_argument(option,type=Path)
    group=parser.add_mutually_exclusive_group()
    group.add_argument('--clouds',action='store_true',help='compare cloud-detail, cloud-ascent and surfaces')
    group.add_argument('--fronts',action='store_true',help='compare two --fronts captures')
    group.add_argument('--crossing',action='store_true',help='compare two --cloud-crossing captures')
    args=parser.parse_args()
    if args.fronts:
        fronts(args.before,args.after,args.out)
    elif args.crossing:
        crossing(args.before,args.after,args.out)
    else:
        compare(args.before,args.after,args.out,args.clouds)
