#!/usr/bin/env python3
"""Capture corresponding clear-sky native Vulkan frames from two survey releases."""
import argparse
from datetime import datetime, timezone
import os
from pathlib import Path
import subprocess
import tempfile

from PIL import Image

from build_terrain_region import read
from prepare_coastal_terrain import dump


def capture(viewer, manifest, index, output, label):
    plan = read(manifest)
    root = manifest.parent
    camera = plan['viewpoints'][index]
    time = datetime.fromisoformat(plan['utc'].replace('Z','+00:00')).astimezone(timezone.utc)
    if plan.get('weather','clear') != 'clear':
        raise ValueError('this diagnostic expects clear weather')
    if not os.environ.get('VSGRAYSIM_SYNC_IMAGERY') == '1':
        raise ValueError('synchronous imagery required for comparing survey pages')
    hour = time.hour + time.minute/60 + time.second/3600
    with tempfile.TemporaryDirectory(dir=output) as tmp:
        cmd = [viewer, tmp, 1600, 900, *camera['eye_m'], *camera['target_m'],
               '--fov', camera['fov_y'], '--exposure', plan['exposure'],
               '--utc-date', time.year, time.month, time.day, '--utc-hour', hour,
               '--readback', 'display', '--terrain-imagery-tiers', root/plan['terrain_imagery_tiers']]
        if 'estimated_shore_floor_cutoff_m' in plan:
            cmd.extend(['--estimated-shore-floor-cutoff',plan['estimated_shore_floor_cutoff_m']])
        subprocess.run(list(map(str,[*cmd, root/plan['voxel']])),check=True)
        frame = Path(tmp)
        if not (frame/'color.ppm').is_file():
            frame = frame/'frame-1'
        with Image.open(frame/'color.ppm') as picture:
            picture.save(output/(label+'.png'))
        stats = (frame/'frame.txt').read_text()
        (output/(label+'.txt')).write_text(stats)
        return dict(scene=str(manifest),device=stats.splitlines()[0])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('original',type=Path)
    parser.add_argument('refined',type=Path)
    parser.add_argument('output',type=Path)
    parser.add_argument('--camera',type=int,default=0)
    parser.add_argument('--viewer',type=Path,default=Path('build/no-vsg-product/lib/rendering/vsgraysim_native_view'))
    args = parser.parse_args()
    before, after = read(args.original), read(args.refined)
    for field in ('utc','weather','exposure','bounds_xz_m','estimated_shore_floor_cutoff_m'):
        if before.get(field)!=after.get(field):
            parser.error('mismatched '+field)
    view = before['viewpoints'][args.camera]
    if view != after['viewpoints'][args.camera]:
        parser.error('camera mismatch')
    def anchor(path, plan):
        return read(path.parent/plan['terrain_imagery_tiers'])['anchor']
    if anchor(args.original,before)!=anchor(args.refined,after):
        parser.error('mismatched geographic anchor')
    os.environ['VSGRAYSIM_SYNC_IMAGERY']='1'
    args.output.mkdir(parents=True,exist_ok=False)
    result = dict(camera=view,utc=before['utc'],exposure=before['exposure'])
    for label, manifest in [('before',args.original),('after',args.refined)]:
        result[label] = capture(args.viewer,manifest.resolve(),args.camera,args.output,label)
    dump(args.output/'capture.json',result)


if __name__ == '__main__':
    main()
