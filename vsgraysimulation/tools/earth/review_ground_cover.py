#!/usr/bin/env python3
"""Reproduce the Kaikoura ground and foliage review with the native Earth viewer."""
import argparse
import json
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[2]
REGION = ROOT / 'models/Terrain/Regions/kaikoura/semantic'
EYE = (-494, 72.27, 447.3)
AIM = (-494, 71.4, 443.5)
# One continuous camera move per shot. First frame matches the static review.
PULLS = {
    'forestPull': ('forest', (-239, 121., 466.)),
    'scrubPull': ('scrub', (-283., 104.6, 459.)),
    'grovePull': ('grove', (-565, 38., 52.)),
    'pinePull': ('pine', (-479., 43., -281.)),
    'bladesPull': ('blades', (-493.2, 74.5, 454.3)),
    'meadowPull': ('turf', (-494., 82., 474.)),
}
VIEWS = {
    'forest': ((-232.4, 77.4, 386.1), (-233., 74.2, 379.75), 57),
    'stand': ((-236., 101., 425.), (-233., 74.2, 379.75), 57),
    'grassRim': ((-494., 71.94, 447.3), (-497.6, 71.71, 448.7), 53),
    'distantWind': (PULLS['meadowPull'][1], AIM, 58),
    'blades': ((-494., 71.89, 447.3), (-494., 71.53, 445.6), 56),
    'turf': (EYE, AIM, 58),
    'cliff': ((97.6, 30.8, 174.8), (97.6, 29.9, 178.8), 56),
    'verge': ((-567.6, 9.1, -71.2), (-564.8, 7.5, -75.5), 60),
    'evening': ((-494, 72.95169, 447.3), (-494, 71.81169, 443.5), 58),
    'wind': (EYE, AIM, 58),
    'leaf': ((-553.9, 10.43, -21.5), (-559.7, 13.06, -19.7), 51),
    'chips': ((154, 7.27, 142.1), (154, 6.76, 140.4), 47),
    'backlight': ((-551.5, 9.7, -19), (-559.7, 12.6, -19.7), 60),
    'root': ((-558.84, 8.87, -17.99), (-559.7, 8.49, -19.7), 56),
    'trunk': ((-559.16, 9.4, -19.08), (-559.7, 9.4, -19.7), 52),
    'coastal': ((341.8, 13.1, 74.7), (341.2, 9.8, 63.3), 56),
    'pineTip': ((-534.01, 23.07, -195.5), (-534.58, 23.02, -195.32), 35),
    'leafTip': ((-556.56, 13.85, -21.61), (-556.97, 13.86, -21.42), 42),
    'dapple': ((-561.8, 11.45, -15.8), (-559.8, 8.12, -17.83), 54),
    'spray': ((-533.53, 23.3, -195.91), (-534.92, 23.19, -195.12), 46),
    'lamina': ((-556.17, 13.61, -21.81), (-557.42, 13.66, -21.2), 51),
    'floor': ((-558.4, 9.67, -18.25), (-560.18, 8.14, -20.36), 68),
    'needles': ((-535.4, 16.75, -197.3), (-538.8, 17.1, -192.8), 54),
    'shade': ((-562.4, 9.45, -17.6), (-559.45, 8.08, -19.5), 60),
    'pine': ((-526.5, 10.75, -211), (-532.8, 16.9, -184), 53),
    'crown': ((-558.2, 12.8, -17.23), (-559.9, 13.9, -19.85), 58),
    'grove': ((-560, 9.38, -10), (-559.7, 11.6, -19.7), 58),
    'branches': ((-558, 10, -25), (-559.7, 12.1, -19.7), 62),
    'gravel': ((154, 7.58, 142.4), (154, 6.9, 139.2), 52),
    'scrub': ((-291., 98.75, 452.), (-295.3, 98.6, 447.85), 44),
    'thicket': ((-560., 8.94, -13.), (-556.5, 8.50, -16.8), 52),
    'shrubs': ((-291, 98.75, 452), (-295, 98.6, 451), 55),
    'gust': ((-560, 9.38, -10), (-559.7, 11.6, -19.7), 58),
}

# Paired material reviews use the local terrain without the optional global
# backdrop. A cold first frame does not yet have the reference probe field.
MATERIAL_VIEWS = {
    'roofline': ((-174, 11, 150), (-181, 8, 174), 52),
    'casement': ((-174, 6.5, 156), (-181, 5.9, 172), 52),
    'industrial': ((-302.3, 8.1, 113.2), (-312.95, 7.6, 106.86), 58),
    'entrance': ((-186, 6.13, 175), (-183.44, 5.69, 169.61), 52),
    'canopyBase': ((-216.9, 12.5, 283), (-218, 13.7, 291), 52),
    'leafBed': ((-216.9, 12.4, 283), (-218, 10.8, 285.7), 52),
    'woodland': ((-147.5, 37, 85), (-181, 28, 174), 52),
    'crownLight': ((-558.2, 12.8, -17.23), (-559.9, 13.9, -19.85), 58),
    'distantStand': ((-236., 101., 425.), (-233., 74.2, 379.75), 57),
    'groundCover': ((-494., 71.89, 447.3), (-494., 71.53, 445.6), 56),
}
MATERIAL_WARMUP = 48
VIEWS['rimWind'] = VIEWS['grassRim']
WIND_CLIPS = {'wind', 'gust', 'distantWind', 'rimWind'}


def capture(executable, name, scene, folder, resolution=(1280, 720)):
    if name in PULLS:
        eye,target,fov=VIEWS[PULLS[name][0]]
    elif name in MATERIAL_VIEWS:
        eye, target, fov = MATERIAL_VIEWS[name]
    elif name in VIEWS:
        eye, target, fov = VIEWS[name]
    else:
        v = scene['viewpoints'][2 if name == 'ridge' else 0]
        eye, target, fov = v['eye_m'], v['target_m'], v['fov_y']
    out = folder / 'frames'
    out.mkdir(parents=True)
    command = [executable, out, *resolution, *eye, *target, '--fov', fov,
               '--readback', 'display', '--exposure', 1, '--utc-date', 2026, 12, 8,
               '--utc-hour', 5.8 if name in ('leaf', 'chips') else 6.7 if name in ('evening', 'backlight', 'grassRim', 'rimWind') else 0,
               '--wind-speed-mps', 8 if name in PULLS or name in WIND_CLIPS or name in ('evening', 'grassRim') else 0,
               '--weather', 'clear', '--terrain-imagery-tiers', REGION / scene['terrain_imagery_tiers']]
    if name in MATERIAL_VIEWS:
        command.extend(['--warmup', MATERIAL_WARMUP])
    else:
        command.extend(['--water-appearance', REGION / scene['water_appearance'], '--earth-map', REGION / scene['earth_map'],
               '--earth-patch-bounds', *scene['bounds_xz_m'], '--earth-patch-blend-m', 100,
               '--earth-visible-tiles', 120, '--earth-tile-wait-ms', 5000,
               '--estimated-shore-floor-cutoff', scene['estimated_shore_floor_cutoff_m']])
    if name in PULLS:
        route=folder/'pull.txt'
        end=PULLS[name][1]
        with route.open('w') as stream:
            for i in range(144):
                u=i/143
                factor=u*u*(3-2*u)
                pos=[a+(b-a)*factor for a,b in zip(eye,end)]
                print(i/24,*pos,*target,file=stream)
        command.extend(['--route',route])
    elif name in WIND_CLIPS:
        route = folder / 'wind.txt'
        route.write_text(''.join(' '.join(map(str, (i / 24, *eye, *target))) + '\n' for i in range(96)))
        command.extend(['--route', route])
    command.append(REGION / scene['voxel'])
    subprocess.run(list(map(str, command)), env=dict(os.environ, VSGRAYSIM_SYNC_IMAGERY='1'), check=True)
    frame = out / f'frame-{1 + (MATERIAL_WARMUP if name in MATERIAL_VIEWS else 0)}'
    report = (frame / 'frame.txt').read_text()
    for line in report.splitlines():
        if line.startswith(("world-radiance-patches ", "device ")): print(name, executable.name, line, flush=True)
    if name in MATERIAL_VIEWS:
        for counter in ('pending-lighting-geometry', 'pending-lighting-probes'):
            if f'{counter} 0\n' not in report:
                raise RuntimeError(f'{name}: unsettled {counter}')
    if 'imagery-pending-pages 0\n' not in report:
        raise RuntimeError('incomplete imagery at ' + name)
    if name in ('turf', 'wind') and '/grass-canopy' not in report:
        raise RuntimeError('missing grass coverage')
    return out if name in PULLS or name in WIND_CLIPS else frame


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('viewer', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--baseline', type=Path, help='old viewer for left-hand side')
    parser.add_argument('--resolution', type=int, nargs=2, metavar=('WIDTH', 'HEIGHT'),
                        default=(1280, 720), help='native render size of each view')
    parser.add_argument('--shots', nargs='+', choices=[*VIEWS,*PULLS,*MATERIAL_VIEWS, 'ridge', 'coast'],
                        default=[*VIEWS, 'ridge', 'coast'])
    args = parser.parse_args()
    if any(n < 2 or n % 2 for n in args.resolution):
        parser.error('use positive even pixel dimensions')
    scene = json.loads((REGION / 'roam.json').read_text())
    args.output.mkdir(parents=True, exist_ok=True)
    for shot in args.shots:
        with TemporaryDirectory(dir=args.output) as work:
            cmd = ['ffmpeg', '-y', '-loglevel', 'error']
            for label, viewer in [('before', args.baseline), ('after', args.viewer)]:
                if viewer is None:
                    continue
                frames = capture(viewer.resolve(), shot, scene, Path(work) / label, args.resolution)
                if shot in PULLS or shot in WIND_CLIPS:
                    cmd.extend(['-framerate', '24', '-start_number', '1', '-i', frames / 'frame-%d/color.ppm'])
                else:
                    cmd.extend(['-i', frames / 'color.ppm'])
            if args.baseline:
                cmd.extend(['-filter_complex', 'hstack'])
            if shot in PULLS or shot in WIND_CLIPS:
                cmd.extend(['-c:v', 'libx264', '-crf', '15', '-pix_fmt', 'yuv420p', '-movflags', '+faststart'])
                suffix = '.mp4'
            else:
                cmd.extend(['-frames:v', '1'])
                suffix = '.png'
            subprocess.run([*cmd, args.output / (shot + suffix)], check=True)


if __name__ == '__main__':
    main()
