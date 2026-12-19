"""Compare two ungraded --motion captures. Usage: before_dir after_dir output.mp4"""
import json
from pathlib import Path
import subprocess
import sys

import numpy as np

SHOTS = [('grove','近景枝叶'), ('forest','山地林冠'), ('street','街区与湿地面'),
         ('reef','近岸波浪'), ('bank','云顶与云影')]
LENGTH = 48
FPS = 24


def check(before, after):
    a,b = [json.loads((root/'motion.json').read_text()) for root in (before,after)]
    expected = [name+str(i) for name,_ in SHOTS for i in range(LENGTH)]
    if list(a)!=expected or list(b)!=expected:
        raise ValueError('Missing or re-ordered camera frames')
    for name in expected:
        for key in ('input','upper_layers'):
            if a[name][key]!=b[name][key]:
                raise ValueError(f'{name} mismatched {key}')
        left,right = a[name]['frame'],b[name]['frame']
        for key in ('device','surface-wetness','hybrid-lighting','utc','exposure','clip','sun',
                    'scene-seconds','cloud-cover','wind-speed-mps','imagery-pending-pages'):
            if left[key]!=right[key]:
                raise ValueError(f'{name} mismatched {key}')
        if int(left['imagery-pending-pages']) or left['hybrid-lighting']!='1':
            raise ValueError(f'{name} incomplete render')


def temporal(path):
    # Fixed screen ROIs. Acceleration also contains real wind and parallax.
    # Report with spatial contrast to catch a drop caused by excessive blur.
    regions={'grove':np.s_[75:310,380:890], 'forest':np.s_[150:400,130:1120],
             'street':np.s_[427:560,156:820]}
    result={}
    command=['ffmpeg','-v','error','-i',path,'-f','rawvideo','-pix_fmt','gray','pipe:1']
    with subprocess.Popen(command,stdout=subprocess.PIPE) as stream:
        for key,_ in SHOTS:
            previous=[]
            acceleration,contrast=[],[]
            for _ in range(LENGTH):
                frame=stream.stdout.read(720*1280)
                if len(frame)!=720*1280:
                    raise ValueError('Short video')
                if key not in regions:
                    continue
                y=np.frombuffer(frame,dtype=np.uint8).reshape(720,1280)[regions[key]].astype(np.float32)
                if len(previous)==2:
                    acceleration.append(np.abs(y-2*previous[1]+previous[0]).mean())
                    previous.pop(0)
                contrast.append(y.std())
                previous.append(y)
            if acceleration:
                result[key]={'mean_abs_second_difference':float(np.mean(acceleration)),
                             'spatial_std':float(np.mean(contrast))}
        if stream.stdout.read(1) or stream.wait():
            raise ValueError('Unexpected frame count or decode error')
    return result


def compose(before,after,destination):
    check(before,after)
    paths=[root/'motion.mkv' for root in (before,after)]
    print(json.dumps(dict(zip(('before','after'),map(temporal,paths))),indent=2))
    font=subprocess.check_output(['fc-match','-f','%{file}','Noto Sans CJK SC'],text=True)
    def caption(text,x):
        return f"drawtext=fontfile='{font}':text='{text}':fontsize=24:fontcolor=0xe2f1f9:x={x}:y=13"
    # Keep 1:1 pixels. Both versions receive exactly the same centre crop.
    filters = [f'[{i}:v]crop=960:720:160:0,pad=960:772:0:52:0x101b26,'+
               caption(label,24)+f'[v{i}]' for i,label in enumerate(('修改前','修改后'))]
    labels=[caption('凯库拉   /   '+label,f'(w/2-tw)/2+{side}*w/2')+
            f":enable='between(n,{i*LENGTH},{(i+1)*LENGTH-1})'" for i,(_,label) in enumerate(SHOTS) for side in range(2)]
    filters.append('[v0][v1]hstack=inputs=2,'+','.join(labels))
    destination.parent.mkdir(exist_ok=True,parents=True)
    subprocess.run(['ffmpeg','-loglevel','error','-y','-i',paths[0],'-i',paths[1],
                    '-filter_complex',';'.join(filters),'-c:v','libx264','-crf','14',
                    '-pix_fmt','yuv420p','-movflags','+faststart',destination],check=True)


if __name__=='__main__':
    compose(*map(Path,sys.argv[1:]))
