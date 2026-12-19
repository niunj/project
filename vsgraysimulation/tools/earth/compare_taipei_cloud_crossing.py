"""Compare Earth-test recordings of the Taipei descent on the original clock."""
import argparse
import json
import math
import subprocess
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont
from scipy.ndimage import gaussian_filter

FPS = 24
CLOUD_START = 12 * FPS
CLOUD_END = int(17.5 * FPS)


def read_capture(root):
    files = sorted(root.glob('frame-*/frame.txt'), key=lambda p: int(p.parent.name[6:]))
    rows = [dict(line.split(' ', 1) for line in p.read_text().splitlines() if ' ' in line)
            for p in files]
    if len(rows) != 32 * FPS + 1 or any(int(r['serial']) != 6 + i for i, r in enumerate(rows)):
        raise ValueError(f'Incomplete descent recording in {root}')
    return rows


def summarize(rows):
    keys = sorted({k for row in rows for k in row if
                   k.startswith('gpu-pass-') and k.endswith('-ms')})
    metrics = {}
    for key in ['gpu-ms', 'render-readback-wall-ms', *keys]:
        # A pass omitted by the frame graph contributes zero to that frame.
        samples = sorted(float(row.get(key, 0)) for row in rows)
        metrics[key] = round(samples[math.ceil(.95 * len(rows)) - 1], 4)
    return {'frames': len(rows), 'p95-ms': metrics}


def detail_comparison(before, after, output):
    regions = [('薄云边缘', 330, (715, 420, 1075, 690)),
               ('厚云中心', 350, (893, 277, 1453, 697)),
               ('云内透光', 378, (554, 480, 1174, 945))]
    sheet = Image.new('RGB', (880, 369 * len(regions)), (17, 25, 32))
    pen = ImageDraw.Draw(sheet)
    fontfile = subprocess.check_output(['fc-match', '-f', '%{file}', 'Noto Sans CJK SC'], text=True)
    font = ImageFont.truetype(fontfile, 21)
    stats = []
    for row, (label, serial, box) in enumerate(regions):
        region = {'serial': serial, 'xyxy': box}
        for column, (root, title, key) in enumerate([(before, '修改前', 'before'), (after, '修改后', 'after')]):
            with Image.open(root / f'frame-{serial}/color.ppm') as frame:
                crop = frame.crop(box)
            origin = (440 * column, 369 * row)
            pen.text((origin[0] + 7, origin[1] + 4), label + ' · ' + title, font=font)
            sheet.paste(crop.resize((440, 330), Image.Resampling.LANCZOS), (origin[0], origin[1] + 39))
            y = np.asarray(crop.convert('L'), dtype='float32')
            region[key] = {'mean-y8': round(float(y.mean()), 4),
                           'low-frequency-std-y8': round(float(gaussian_filter(y, 5).std()), 4),
                           'high-frequency-mean-abs-y8': round(float(np.abs(y - gaussian_filter(y, 1.5)).mean()), 4)}
        stats.append(region)
    sheet.save(output / 'cloud-details.jpg', quality=95)
    return stats


def compare(args):
    captures = {'before': read_capture(args.before), 'after': read_capture(args.after)}
    if args.profile_before:
        captures['before-with-pass-timestamps'] = read_capture(args.profile_before)
    if args.profile_after:
        captures['after-with-pass-timestamps'] = read_capture(args.profile_after)
    keys = ('serial', 'utc', 'exposure', 'scene-seconds', 'clip', 'size', 'device',
            'tick', 'content', 'sun', 'wind-speed-mps', 'rain-mm-hour', 'cloud-cover')
    for label, rows in captures.items():
        for a, b in zip(captures['before'], rows):
            for key in keys:
                if a[key] != b[key]:
                    raise ValueError(f'{label}: frame {a["serial"]} differs in {key}')
    args.output.mkdir(parents=True, exist_ok=True)
    report = {label: {'full': summarize(rows), 'crossing': summarize(rows[CLOUD_START:CLOUD_END])}
              for label, rows in captures.items()}
    report['settings'] = {key: captures['before'][0][key] for key in ('device', 'size', 'exposure', 'utc')}
    report['settings'].update({'fps': FPS, 'crossing-seconds': [12, 17.5],
                               'warmup': 5, 'vertical-fov-degrees': 53,
                               'tile-budget': 96, 'percentile': 'nearest rank'})
    # Keep both original 1920x1080 views, including fine wisps at the screen edge.
    labels = []
    for i, name in enumerate(['修改前', '修改后']):
        labels.append(f'[{i}:v]drawtext=font=Noto Sans CJK SC:text={name}:'
                      f'fontsize=34:x=22:y=18:fontcolor=white:box=1:boxcolor=black@0.6:boxborderw=8[v{i}]')
    filters = ';'.join(labels + ['[v0][v1]hstack=inputs=2[out]'])
    with tempfile.TemporaryDirectory(dir=args.output) as folder:
        tmp = Path(folder) / 'taipei-descent-comparison.mp4'
        command = ['ffmpeg', '-hide_banner', '-loglevel', 'error']
        for capture in [args.before, args.after]:
            command += ['-framerate', str(FPS), '-start_number', '6', '-i', str(capture / 'frame-%d/color.ppm')]
        subprocess.run(command + ['-filter_complex', filters, '-map', '[out]', '-frames:v', '769',
                                  '-c:v', 'libx264', '-crf', '19', '-threads', '5',
                                  '-pix_fmt', 'yuv420p', '-movflags', '+faststart', str(tmp)], check=True)
        tmp.replace(args.output / tmp.name)
    report['display-luma-regions'] = detail_comparison(args.before, args.after, args.output)
    (args.output / 'crossing-timings.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ('before', 'after', 'output'):
        parser.add_argument('--' + option, type=Path, required=True)
    parser.add_argument('--profile-before', type=Path)
    parser.add_argument('--profile-after', type=Path)
    compare(parser.parse_args())
