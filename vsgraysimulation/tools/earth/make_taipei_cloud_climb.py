"""Generate matched native-flight camera/weather tracks for a daytime and moonlit climb."""
import argparse
import json
import math
import os
from pathlib import Path
import subprocess


STEP_SECONDS = 0.125
FRAME_COUNT = round(144.0 / STEP_SECONDS) + 1


def ease(value):
    t = min(1.0, max(0.0, value))
    return t * t * (3.0 - 2.0 * t)


def generate(output):
    output.mkdir(parents=True, exist_ok=True)
    # Songshan area. Local chart east/up/south, relative to 25.078 N, 121.772 E.
    # Keep the eye above both the sampled DSM and its coarse display surface.
    x, y, z = -22297.41, -15.82 + 7.0, 912.28
    route = []
    tracks = {name: ['native-weather-track-v1'] for name in ('day', 'night')}
    step = STEP_SECONDS
    for i in range(FRAME_COUNT):
        t = i * step
        sim = 20.0 + t
        mid = t - step * 0.5
        speed = 4.0 + 68.0 * ease(mid / 16.0) + 55.0 * ease((mid - 16.0) / 46.0)
        climb = 34.0 * ease((mid - 16.0) / 12.0) * (1 - ease((mid - 122.0) / 19.0))
        bearing = math.radians(98.0 - 10.0 * ease((mid - 56.0) / 54.0))
        if i:
            x += step * speed * math.sin(bearing)
            z -= step * speed * math.cos(bearing)
            y += step * climb
        # On clearing the deck, look over the starboard side, then back at
        # the forward horizon. Head movement is independent of the flight path.
        glance = ease((t - 76) / 22) * (1 - ease((t - 110) / 26))
        azimuth = bearing + math.radians(68) * glance
        pitch = math.radians(2 + 14 * ease((t - 13) / 14) - 18 * ease((t - 78) / 46) - 22 * glance)
        look = [x + 2000 * math.cos(pitch) * math.sin(azimuth),
                y + 2000 * math.sin(pitch), z - 2000 * math.cos(pitch) * math.cos(azimuth)]
        route.append(' '.join(f'{v:.9f}' for v in (sim, x, y, z, *look)))
        for name, day, utc in [('day', 25, 23.45), ('night', 26, 11.20)]:
            wind = math.radians(70)
            values = [sim, 2026, 9, day, utc + t / 3600, .92, 0, 0, .74, 8, 70,
                      36000, 850, 2700, 0, 0, 450, .78, 0,
                      sim * 8 * math.sin(wind), sim * 8 * math.cos(wind)]
            tracks[name].append(' '.join(str(v) for v in values))
    (output / 'climb.route').write_text('\n'.join(route) + '\n')
    for name, lines in tracks.items():
        (output / f'{name}.vweather').write_text('\n'.join(lines) + '\n')


def capture(output, program, archive, exposures):
    route = output / 'climb.route'
    first_camera = route.read_text().splitlines()[0].split()[1:]
    environment = os.environ.copy()
    environment.setdefault('QT_QPA_PLATFORM', 'offscreen')
    environment['VSGRAYSIM_NATIVE_GPU_PASS_TIMINGS'] = '1'
    for name, exposure in exposures.items():
        destination = output / name
        destination.mkdir(exist_ok=True)
        command = [
            str(program.resolve()), '--native-flight', str(output / name), '1920', '1080',
            *first_camera, '--fov', '62', '--component', 'combined',
            '--exposure', str(exposure), '--warmup', '8', '--route', str(route),
            '--weather-track', str(output / f'{name}.vweather'),
            '--readback', 'display', str(archive),
        ]
        subprocess.run(command, check=True, env=environment)
        (destination / 'receipts.json').write_text(json.dumps({'args': command}) + '\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    parser.add_argument('--capture', type=Path, metavar='SCENE.vxdraw', help='also render the flights using this Taipei terrain archive')
    parser.add_argument('--earth-test', type=Path, default=Path('build/lib/rendering/vsgraysim_native_view'))
    parser.add_argument('--day-exposure', type=float, default=.64)
    parser.add_argument('--night-exposure', type=float, default=7000)
    args = parser.parse_args()
    generate(args.output)
    if args.capture:
        capture(args.output, args.earth_test, args.capture,
                {'day': args.day_exposure, 'night': args.night_exposure})
