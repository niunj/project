"""Reproduce the Taipei orbital day and continuous cloud-to-coast descent."""
import argparse
from datetime import datetime, timedelta
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile

from scipy.interpolate import PchipInterpolator


FPS = 24
WARMUP = 5
EARTH = Path('build/native-visual-modules/scenes/atmosphere-smoke.vxdraw')
COAST = Path('build/hd-current/extra-data/deck/tick-0000000640.vxdraw')
MAP = Path('config/earth/global-voxel.map.json')
RUNNER = Path('build/lib/rendering/vsgraysim_native_view')


def sample_day(directory):
    # Earth-fixed camera. Use the route clock for elapsed time and a UTC
    # weather track for the civil date rollover, including both endpoints.
    start = datetime(2026, 9, 9, 22)
    rows, weather = [], ['native-weather-track-v1']
    for i in range(12 * FPS + 1):
        seconds = i * 86400 / (12 * FPS)
        utc = start + timedelta(seconds=seconds)
        hour = utc.hour + utc.minute / 60 + utc.second / 3600
        rows.append([seconds, 0, 11000000, 1600000, 0, -6300000, 0])
        wind = math.radians(70)
        weather.append(' '.join(map(str, [seconds, utc.year, utc.month, utc.day, hour,
            .25, 0, 0, .55, 4, 70, 40000, 1400, 3200, 0, 0, 450, 0, 0,
            4 * seconds * math.sin(wind), 4 * seconds * math.cos(wind)])))
    track = directory / 'day.weather'
    track.write_text('\n'.join(weather) + '\n')
    return rows, ['--weather-track', str(track)], EARTH


def sample_descent():
    # Seconds on screen, eye east/up/south (m), azimuth and depression (deg).
    # Cross the low cloud near (-2911,1830,9223) above the coastal hills.
    # Follow the surveyed slopes down to the fishing coast before moving
    # offshore. End alongside the ship in the same local coordinate chart.
    keys = [
        (0, 850000, 11000000, 1330000, -32, 84.8),
        (3, 270000, 2300000, 410000, -32, 80),
        (6, 86000, 400000, 123000, -34, 59),
        (9, 19000, 60000, 34000, -33, 55),
        (12, 3200, 9000, 15700, -53, 38),
        (14, -1300, 3300, 10600, -65, 31),
        (15.8, -2911, 1830, 9223, -75, 26),
        (17.5, -5200, 750, 9570, -55, 29),
        (19.2, -6280, 400, 9300, -7, 27),
        (21.2, -5850, 310, 7650, 31, 18),
        (23.4, -4200, 280, 5300, 37, 9),
        (25.5, -1700, 255, 2390, 35, 7),
        (27.5, -400, 130, 620, 33, 11),
        (29.8, -139, 70, 210, 34, 14),
        (32, -89, 55, 142, 32, 17),
    ]
    times = [r[0] for r in keys]
    # Interpolate log altitude and the two angles independently. This
    # preserves scale from orbital distance to deck height without cuts.
    curves = [PchipInterpolator(times, [math.log(r[c]) if c == 2 else r[c] for r in keys])
              for c in range(1, 6)]
    rows = []
    for i in range(round(times[-1] * FPS) + 1):
        t = i / FPS
        x, log_y, z, az, pitch = (float(f(t)) for f in curves)
        y, az, pitch = math.exp(log_y), math.radians(az), math.radians(pitch)
        ray = max(1000, y)
        horizontal = math.cos(pitch) * ray
        rows.append([12.8 + t, x, y, z, x + horizontal * math.sin(az),
                     y - ray * math.sin(pitch), z - horizontal * math.cos(az)])
    return rows, ['--object', 'vessel', '--utc-date', '2026', '9', '10', '--utc-hour', '1.5'], COAST


def render(name, directory, movies, width, height, tiles):
    directory.mkdir(exist_ok=True, parents=True)
    movies.mkdir(exist_ok=True, parents=True)
    rows, options, archive = sample_day(directory) if name == 'day' else sample_descent()
    route = directory / 'camera.route'
    route.write_text(''.join(' '.join(f'{v:.9f}' for v in row) + '\n' for row in rows))
    command = [str(RUNNER.resolve()), '--native-flight', str(directory), str(width), str(height),
               *map(str, rows[0][1:]), '--fov', '53', '--exposure', '1', '--planetary',
               '--earth-map', str(MAP), '--earth-visible-tiles', str(tiles), '--warmup', str(WARMUP),
               '--readback', 'display', '--route', str(route), *options, str(archive)]
    (directory / 'command.json').write_text(json.dumps(command, indent=2))
    env = os.environ.copy()
    env.setdefault('QT_QPA_PLATFORM', 'offscreen')
    env.setdefault('VSGRAYSIM_NATIVE_CPU_STAGE_TIMINGS', '1')
    subprocess.run(command, check=True, env=env)
    for i, row in enumerate(rows, start=WARMUP + 1):
        frame = directory / f'frame-{i}'
        receipt = dict(line.split(' ', 1) for line in (frame / 'frame.txt').read_text().splitlines() if ' ' in line)
        if abs(float(receipt['scene-seconds']) - row[0]) > .001 or receipt['exposure'] != '1':
            raise ValueError(f'incorrect time or exposure in {frame}')
        year, month, day, hour = receipt['utc'].split()
        utc = datetime(int(year), int(month), int(day)) + timedelta(hours=float(hour))
        expected = (datetime(2026, 9, 9, 22) + timedelta(seconds=row[0]) if name == 'day'
                    else datetime(2026, 9, 10, 1, 30))
        if abs((utc - expected).total_seconds()) > .001:
            raise ValueError(f'incorrect UTC in {frame}')
    with tempfile.TemporaryDirectory(dir=movies) as working:
        encoded = Path(working) / f'taipei-{name}.mp4'
        subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-framerate', str(FPS),
                        '-start_number', str(WARMUP + 1), '-i', str(directory / 'frame-%d/color.ppm'),
                        '-frames:v', str(len(rows)), '-c:v', 'libx264', '-threads', '4', '-crf', '17',
                        '-pix_fmt', 'yuv420p', '-movflags', '+faststart', str(encoded)], check=True)
        encoded.replace(movies / encoded.name)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('shot', choices=['day', 'descent'])
    parser.add_argument('--frames', type=Path, default=Path('build/taipei-cloud-cinema/movies'))
    parser.add_argument('--movies', type=Path, default=Path('docs/media/native-scene-quality/taipei-orbit'))
    parser.add_argument('--size', nargs=2, type=int, default=(1920, 1080))
    parser.add_argument('--tiles', type=int, default=96, help='visible Earth tile budget')
    args = parser.parse_args()
    render(args.shot, args.frames / args.shot, args.movies, *args.size, args.tiles)
