"""Matched native Vulkan twilight views over the Kaikoura ridge and ocean."""
import argparse
import json
import subprocess

from pathlib import Path

from compare_environment_transport import FIELDS, crossing
from review_environment import group

# Fixed lens, exposure and geographic poses. Times are UTC on 2026-12-08.
def views():
    eye = (265, 680, -310)
    directions = {'west': (-1400, 685, 665), 'east': (1930, 685, -1285),
                  'ridge': (-515, 565, -1990)}
    for name, hour in [('day',4.8), ('low',7.15), ('sunset',7.72), ('dusk',8.14)]:
        for heading, aim in directions.items():
            yield (name+'-'+heading, eye, aim, hour, 1.35, .14, .02, 48000, .64, 0, 1550, 3050)

def compare(before, after, frames):
    reference=json.loads((before/'capture.json').read_text())
    if frames.keys()!=reference.keys():
        raise ValueError('twilight camera list changed')
    for key, frame in frames.items():
        old=reference[key]
        if old['input']!=frame['input'] or old['upper_layers']!=frame['upper_layers']:
            raise ValueError(f'{key}: weather or camera changed')
        for name in (*FIELDS, 'imagery-pending-pages'):
            if old['frame'][name]!=frame['frame'][name]:
                raise ValueError(f'{key}: different {name}')
    font=subprocess.check_output(['fc-match','-f','%{file}','Noto Sans CJK SC'],text=True)
    for stage in ('day','low','sunset','dusk'):
        inputs=[]
        for direction in ('west','ridge','east'):
            for path in (before,after):
                inputs.extend(['-i',path/f'{stage}-{direction}.png'])
        filters=['[0][1]hstack[a]','[2][3]hstack[b]','[4][5]hstack[c]',
                 '[a][b][c]vstack=inputs=3,scale=1920:-2:flags=lanczos,pad=1920:1672:0:52:0x101b26']
        for x,label in ((18,'修改前'),(978,'修改后')):
            filters[-1]+=f",drawtext=fontfile='{font}':fontsize=22:x={x}:y=10:fontcolor=white:text='凯库拉  /  {label}    ·    迎日、山脊、背日'"
        subprocess.run(['ffmpeg','-v','error','-nostdin','-y',*inputs,
                        '-filter_complex',';'.join(filters),'-frames:v','1',after/f'{stage}-review.png'],
                       check=True)


def sunset_sequence(viewer, output, baseline):
    # Two locked-off time lapses. The UTC sweep is independent of the
    # 24 Hz simulation clock so wind and water do not jump by minutes.
    shots={v[0]:v for v in views()}
    track=[]
    for direction, count in (('west',112), ('ridge',80)):
        _, eye, aim, _, *weather=shots['sunset-'+direction]
        for i in range(count):
            hour=7.10+1.10*i/(count-1)
            track.append((f'{direction}-{i:03}',eye,aim,hour,*weather))
    records=group(viewer,output,track,0,movie=True)
    (output/'motion.json').write_text(json.dumps(records,separators=(',',':'))+'\n')
    if baseline:
        crossing(baseline,output,output)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('viewer',type=Path)
    p.add_argument('output',type=Path)
    p.add_argument('--baseline',type=Path)
    p.add_argument('--movie',action='store_true')
    args=p.parse_args()
    if args.movie:
        sunset_sequence(args.viewer,args.output,args.baseline)
        raise SystemExit
    frames=group(args.viewer,args.output,list(views()),0)
    if any(int(frame['frame']['imagery-pending-pages']) for frame in frames.values()):
        raise RuntimeError('imagery not resident')
    (args.output/'capture.json').write_text(json.dumps(frames,indent=2)+'\n')
    if args.baseline:
        compare(args.baseline,args.output,frames)
