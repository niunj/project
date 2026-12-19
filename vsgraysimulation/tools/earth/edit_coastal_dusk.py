"""Edit the coastal showcase and a full native dusk capture into a chaptered film."""
import argparse
import json
import math
import subprocess
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

from capture_taipei_orbit_films import FPS, WARMUP

FONT = '/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc'
# In/out frames in the published day reel. Keep the two surveyed regions labeled.
DAY_SHOTS = [
    (1177, 1369, '凯库拉  ·  日间海岸'),
    (858, 1014, '台北近海  ·  海空同框'),
    (1033, 1177, '台北近海  ·  舰面'),
    (288, 384, '台北上空  ·  白天云层'),
]


def encode(command):
    subprocess.run(['ffmpeg', '-v', 'error', '-y', '-filter_threads', '3', *map(str, command)],
                   check=True)


def subtitle(text):
    return (f"drawtext=fontfile={FONT}:text='{text}':fontsize=31:fontcolor=white:"
            "shadowcolor=black:shadowx=1:shadowy=1:box=1:boxcolor=black@0.38:boxborderw=10:"
            "x=68:y=h-87")


def stamp(local):
    minute = round(local*60)
    return f'{minute//60:02d}:{minute%60:02d}'


def edit(capture, day_film, output):
    output.parent.mkdir(parents=True, exist_ok=True)
    weather = np.loadtxt(capture / 'dusk.vweather', skiprows=1)
    count = len(weather)
    if count != 28*FPS+1:
        raise ValueError('expected the full 24 fps dusk capture')
    stats = []
    for i, sample in enumerate(weather, WARMUP+1):
        receipt = (capture / f'frame-{i}/frame.txt').read_text().splitlines()
        fields = dict(line.split(' ', 1) for line in receipt if ' ' in line)
        if fields['size'] != '1920 1080' or abs(float(fields['utc'].split()[-1])-sample[4]) > .0001:
            raise ValueError(f'capture receipt mismatch at frame {i}')
        stats.append([float(fields[name]) for name in ('gpu-ms','render-readback-wall-ms')])
    codec = ['-an', '-c:v', 'libx264', '-threads', '6', '-preset', 'fast', '-crf', '17',
             '-pix_fmt', 'yuv420p']
    chapters = []
    cursor = 0
    with tempfile.TemporaryDirectory(dir=capture) as temp:
        scratch = Path(temp)
        parts = []
        for start, end, label in DAY_SHOTS:
            part = scratch/f'part-{len(parts)}.mp4'
            encode(['-ss', start/FPS, '-i', day_film, '-frames:v', end-start, '-vf',
                    subtitle(label), *codec, part])
            parts.append(part)
            chapters.append([cursor, label])
            cursor += end-start
        # Keep the west-facing sunset continuous. Dissolve to the east-facing
        # night view across the pan, as a camera operator would for a reverse angle.
        reverse = 24*FPS
        dissolve_at = 18*FPS
        dissolve_length = FPS*3//2
        cut = reverse - dissolve_at
        edited_count = count-cut
        stages = [(0, 0, '台北云上  ·  午后'), (8, 8, '西望  ·  日落'),
                  (15, 15, '日落后  ·  暮光'), (20, 26, '东望  ·  月夜')]
        labels = []
        for k, (t, source_t, title) in enumerate(stages):
            end = stages[k+1][0] if k+1 < len(stages) else edited_count/FPS
            local_clock = stamp(weather[source_t*FPS,4]+8).replace(':', '：')
            label = f'{title}    {local_clock} 起'
            labels.append(subtitle(label)+f":enable='gte(t,{t})*lt(t,{end})'")
            chapters.append([cursor+t*FPS, title])
        part = scratch/'dusk.mp4'
        sequence = capture/'frame-%d/color.ppm'
        west_end = dissolve_at + dissolve_length
        composite = (f'[0:v]trim=end_frame={west_end},setpts=PTS-STARTPTS[west];'
                     '[1:v]setpts=PTS-STARTPTS[east];'
                     f'[west][east]xfade=duration={dissolve_length/FPS}:offset={dissolve_at/FPS},'
                     + ','.join(labels))
        encode(['-framerate', FPS, '-start_number', WARMUP+1, '-i', sequence,
                '-framerate', FPS, '-start_number', WARMUP+1+reverse, '-i', sequence,
                '-filter_complex_threads','3','-filter_complex',composite,
                '-frames:v', edited_count, *codec, part])
        parts.append(part)
        cursor += edited_count
        playlist = scratch/'roll.txt'
        playlist.write_text(''.join(f"file '{p.name}'\n" for p in parts))
        meta = scratch/'meta.txt'
        meta.write_text(';FFMETADATA1\n'+''.join(
            f'[CHAPTER]\nTIMEBASE=1/{FPS}\nSTART={start}\nEND={end}\ntitle={name}\n'
            for (start,name),(end,_) in zip(chapters, chapters[1:]+[[cursor,'']])))
        encode(['-f','concat','-safe','0','-i',playlist,'-f','ffmetadata','-i',meta,
                '-map','0:v:0','-map_chapters','1','-c:v','copy','-movflags','+faststart',output])
    times = [0, 7, 11, 14, 17, 28]
    sheet = Image.new('RGB',(1440,630),'#101921')
    draw = ImageDraw.Draw(sheet)
    font = ImageFont.truetype(FONT,19)
    for index,t in enumerate(times):
        with Image.open(capture / f'frame-{WARMUP+1+t*FPS}/color.ppm') as im:
            x,y=index%3*480,index//3*315
            sheet.paste(im.resize((480,270),Image.Resampling.LANCZOS),(x,y))
        draw.text((x+14,y+279),f"台北  {stamp(weather[t*FPS,4]+8)}",font=font,fill='#dde3eb')
    sheet.save(output.with_suffix('.jpg'),quality=93)
    p95 = np.sort(stats,axis=0)[math.ceil(.95*count)-1]
    output.with_suffix('.json').write_text(json.dumps(dict(
        source_day=day_film.name, reused_day_ranges=DAY_SHOTS, chapters_start_frames=chapters,
        frames=cursor, fps=FPS, captured_frames=count, new_cut_frames=edited_count,
        uncut_source_frame_ranges=[[0,west_end],[reverse,count]], dissolve_frames=dissolve_length, device=fields['device'], size=[1920,1080],
        date_local='2026-09-26', local_hours=[weather[0,4]+8,weather[-1,4]+8],
        exposure='native camera gain ramp; accelerated solar clock, wind in shot seconds',
        new_shot_gpu_p95_ms=p95[0], new_shot_render_readback_p95_ms=p95[1]),
        ensure_ascii=False,indent=2)+'\n')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ('capture','day_film','output'):
        parser.add_argument(name,type=Path)
    args=parser.parse_args()
    edit(args.capture,args.day_film,args.output)
