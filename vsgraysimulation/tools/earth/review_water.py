#!/usr/bin/env python3
"""Matched native Kaikoura captures. Inland cases change the optics on the same coast."""
import argparse
import json
import math
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

REGION = Path(__file__).resolve().parents[2] / 'models/Terrain/Regions/kaikoura/semantic'
# Eye, aim, vertical FOV, UTC hour, wind at 10 m.
VIEWS = {
    'reef': ((96, 6, 41), (137, -2, 62), 54, 0, 9),
    'wash': ((-322, 20, -17), (-255, -4, 44), 54, 0, 9),
    'swell': ((-140, 2.3, -110), (-232, -4, -75), 49, 6.7, 8),
    'shoal': ((99, 4, 42), (107, -.6, 47), 56, 0, 7),
    'bay': ((-140, 4, -110), (-232, -3, -75), 49, 0, 7),
}
VESSEL = {
    'bow': ((62, 8, -294), (17, 1, -340), 47, 0, 9),
    'stern': ((-237, 28, -259), (-158, 1, -340), 52, 0, 9),
    'pass': ((-161, 55, -159), (-74, 9, -340), 47, 0, 9),
}
VIEWS['lake'] = VIEWS['river'] = VIEWS['bay']
VIEWS['zones'] = VIEWS['open'] = ((-138, 36, -210), (-142, 0, -277), 54, 0, 9)
VIEWS['control'] = VIEWS['impact'] = ((-140, 5, -110), (-148, 0, -107), 52, 0, 3)
PROFILES = {
    'river': dict(body='river', current_xz_mps=[1.35, .38], extinction_per_m=.32),
    'lake': dict(body='lake', fetch_m=280, extinction_per_m=.065),
    'impact': dict(body='lake', fetch_m=160, extinction_per_m=.065),
}
PROFILES['control'] = PROFILES['impact']


def capture(viewer, name, output, size, count, vessel=None, dry_track=False):
    scene = json.loads((REGION / 'roam.json').read_text())
    eye, target, fov, hour, wind = VESSEL[name] if name in VESSEL else VIEWS[name]
    with TemporaryDirectory(dir=output) as tmp:
        work = Path(tmp)
        frames = work / 'frames'
        frames.mkdir()
        route = work / 'camera.route'
        route.write_text(''.join(' '.join(map(str, (i / 24, *eye, *target))) + '\n' for i in range(count)))
        cmd = [viewer, frames, *size, *eye, *target, '--fov', fov, '--route', route,
               '--readback', 'display', '--exposure', 1, '--utc-date', 2026, 12, 8, '--utc-hour', hour,
               '--wind-speed-mps', wind, '--weather', 'clear', '--terrain-imagery-tiers', REGION / scene['terrain_imagery_tiers'],
               '--water-appearance', REGION / scene['water_appearance'], '--earth-map', REGION / scene['earth_map'],
               '--earth-patch-bounds', *scene['bounds_xz_m'], '--earth-patch-blend-m', 100,
               '--earth-visible-tiles', 120, '--earth-tile-wait-ms', 5000,
               '--estimated-shore-floor-cutoff', scene['estimated_shore_floor_cutoff_m']]
        if name in VESSEL:
            if not vessel:
                raise ValueError('ship views require --vessel with a local-space +Z-forward CG-57')
            track = work / 'camera.ship'
            with track.open('w') as file:
                print('native-display-track-v1', json.dumps(str(vessel.resolve()), ensure_ascii=False), 'CG57', file=file)
                for i in range(count):
                    t = i / 24
                    roll = .009 * math.sin(t * 1.95)
                    c, s = math.cos(roll), math.sin(roll)
                    print(t, 0,s,-c,0, 0,c,s,0, 1,0,0,0, -80+10*t,.065*math.sin(t*1.4),-340,1, 0, file=file)
            cmd.extend(['--display-track', track])
            if not dry_track:
                cmd.append('--water-hull')
        if name == 'zones':
            # Diagnostic overlap on known water. Do not add these test
            # footprints to the region's real hydrology or world state.
            zones = work / 'layers.json'
            zones.write_text(json.dumps(dict(format='voxel-landscape-v1', plants=[], ground=[], water=[
                dict(id=1, priority=1, optics=PROFILES['lake'],
                     nodes=[[x,z,0,4,1,0] for x,z in [(-197,-306),(-143,-308),(-120,-270),(-192,-244)]]),
                dict(id=2, priority=2, optics=dict(body='river', extinction_per_m=.6),
                     nodes=[[-205,-250,0,4,12,2],[-158,-273,0,4,14,2],[-85,-279,0,4,18,1]])
            ])))
            cmd.extend(['--water-zones', zones])
        if name in PROFILES:
            profile = work / 'nature.json'
            profile.write_text(json.dumps(dict(water=PROFILES[name])))
            cmd.extend(['--nature', profile])
        if name == 'impact':
            cmd.extend(['--water-impact', -148, -107, .35, .6, 3.8])
        cmd.append(REGION / scene['voxel'])
        subprocess.run(list(map(str, cmd)), env=dict(os.environ, VSGRAYSIM_SYNC_IMAGERY='1'), check=True)
        evidence = []
        for i in range(count):
            report = (frames / f'frame-{i+1}/frame.txt').read_text()
            if 'imagery-pending-pages 0\n' not in report or 'ocean-compute 1\n' not in report:
                raise RuntimeError(f'incomplete imagery or inactive water at {name} frame {i+1}')
            if name == 'impact' and ('water-wakes 1\n' not in report or 'water-foam 1\n' not in report):
                raise RuntimeError('missing impact packet')
            stats = {line.split()[0]: int(line.split()[1]) for line in report.splitlines()
                     if line.startswith(('water-shoal ', 'water-hulls ', 'water-trail-segments ',
                                         'water-sprays ', 'water-zones ', 'water-gpu-steps '))}
            if name in VESSEL and not dry_track:
                if stats.get('water-hulls') != 1 or (i > 0 and not stats.get('water-trail-segments')):
                    raise RuntimeError(f'missing live vessel field at {name} frame {i+1}')
            if name == 'zones' and stats and stats.get('water-zones') != 2:
                raise RuntimeError('missing spatial water profiles')
            if ('water-gpu-steps' in stats and name in ('reef', 'shoal', 'bow', 'pass')
                    and not dry_track):
                expected = 97 if i == 0 else 2  # seed + 2 s, then 48 Hz at 24 fps
                if stats['water-gpu-steps'] != expected:
                    raise RuntimeError(f'{name} frame {i+1}: expected {expected} shallow passes, got {stats}')
            evidence.append(stats)
            t = next(line.split()[1] for line in report.splitlines() if line.startswith('scene-seconds '))
            if abs(float(t) - i/24) > 1.e-5:
                raise RuntimeError(f'unexpected simulation time at {name} frame {i+1}')
        if evidence[0]:
            ranges = {k: [min(f[k] for f in evidence), max(f[k] for f in evidence)] for k in evidence[0]}
            (output / (name + '.json')).write_text(json.dumps(ranges, indent=2)+'\n')
        ff = ['ffmpeg', '-y', '-loglevel', 'error']
        subprocess.run(ff + ['-i', frames / 'frame-1/color.ppm', output / (name+'.png')], check=True)
        if count > 1:
            subprocess.run(ff + ['-framerate', '24', '-start_number', '1', '-i', frames / 'frame-%d/color.ppm',
                                '-vframes', str(count), '-c:v', 'libx264', '-crf', '15', '-pix_fmt', 'yuv420p',
                                output / (name+'.mp4')], check=True)
        print(name, flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('viewer', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--resolution', type=int, nargs=2, default=(1280, 720))
    parser.add_argument('--frames', type=int, default=1)
    parser.add_argument('--shots', nargs='+', choices=list(VIEWS)+list(VESSEL), default=list(VIEWS))
    parser.add_argument('--vessel', type=Path)
    parser.add_argument('--dry-track', action='store_true', help='baseline motion without water interaction')
    args = parser.parse_args()
    if args.frames < 1 or any(x < 2 or x % 2 for x in args.resolution):
        parser.error('use positive frames and even dimensions')
    args.output.mkdir(exist_ok=True, parents=True)
    for shot in args.shots:
        capture(args.viewer, shot, args.output, args.resolution, args.frames, args.vessel, args.dry_track)
