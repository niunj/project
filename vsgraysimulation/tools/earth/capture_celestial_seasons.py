"""Render and measure two fixed-camera four-season series in the native Taipei Earth viewport."""
import argparse
from datetime import date, datetime, time, timedelta, timezone
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess

import numpy as np
from PIL import Image

from analyze_celestial_capture import frame_data, make_plate
from capture_celestial_appearance import ARCHIVE, EYE, ROOT


TAIPEI = timezone(timedelta(hours=8))
SEASONS = ('春', '夏', '秋', '冬')
# Local civil dates. The lunar samples bracket the full Moons in the
# US Naval Observatory 2026 phase table; all four are outside eclipses.
DATES = {
    'sun': (date(2026, 3, 20), date(2026, 6, 21), date(2026, 9, 23), date(2026, 12, 22)),
    'moon': (date(2026, 4, 2), date(2026, 6, 29), date(2026, 9, 26), date(2026, 12, 24)),
}
LOCAL_TIME = {'sun': time(6, 15), 'moon': time(20, 30)}
EXPOSURE = {'sun': .64, 'moon': 7000.}
FOV = 62
REPORT_ROOT = ROOT/'docs/media/native-scene-quality/celestial-season-weather'


def direction(azimuth, elevation):
    az, el = np.deg2rad([azimuth, elevation])
    return np.array([math.sin(az)*math.cos(el), math.sin(el), -math.cos(az)*math.cos(el)])


def sha256(path):
    digest = hashlib.sha256()
    with path.open('rb') as source:
        for chunk in iter(lambda: source.read(1 << 20), b''):
            digest.update(chunk)
    return digest.hexdigest()


def capture_series(executable, scene, working, device):
    env = os.environ.copy()
    env.setdefault('QT_QPA_PLATFORM', 'offscreen')
    camera = [*EYE, *(EYE + 4096*direction(104, 17))]
    for body, dates in DATES.items():
        for day in dates:
            local = datetime.combine(day, LOCAL_TIME[body], TAIPEI)
            utc = local.astimezone(timezone.utc)
            track_time = utc.hour + utc.minute/60
            shot = working / f'{body}-{day}'
            shot.mkdir(exist_ok=True, parents=True)
            route = shot / 'observer.route'
            route.write_text(' '.join(map(str, [90, *camera]))+'\n')
            weather = shot / 'forcing.vweather'
            forcing = [90, utc.year, utc.month, utc.day, track_time, 0, 0, 0, .74, 8, 70,
                       36000, 850, 2700, 0, 0, 450, 0, 0, 676.578686965854, 246.25450319448154]
            weather.write_text('native-weather-track-v1\n'+' '.join(map(str, forcing))+'\n')
            command = [str(executable), '--native-flight', str(shot), '1920', '1080',
                       *map(str, camera), '--component', 'combined', '--fov', str(FOV),
                       '--exposure', str(EXPOSURE[body]), '--warmup', '3', '--readback', 'all',
                       '--route', str(route), '--weather-track', str(weather), str(scene)]
            with (shot/'capture.log').open('w') as log:
                subprocess.run(command, check=True, env=env, stdout=log, stderr=subprocess.STDOUT)
            if device not in (shot/'frame-4/frame.txt').read_text().splitlines()[0]:
                raise RuntimeError(f'{body} {day} was not rendered on the requested device {device}')
            (shot/'shot.json').write_text(json.dumps({'body': body, 'vFov': FOV, 'camera': camera,
                'local': local.isoformat(), 'utc': utc.isoformat(), 'exposure': EXPOSURE[body],
                'weatherTrack': forcing}, indent=2)+'\n')
            print(f'{body} {local.isoformat()}', flush=True)


def publish_series(working, output, executable, scene):
    output.mkdir(exist_ok=True, parents=True)
    raw = output/'season-frames'
    raw.mkdir(exist_ok=True)
    reference = json.loads((REPORT_ROOT/'horizons-season-observations.json').read_text())['series']
    report = {'scene': str(scene), 'scene_sha256': sha256(scene),
              'binary_sha256': sha256(executable), 'frames': []}
    clip = None
    for body, dates in DATES.items():
        views = []
        for season, day in zip(SEASONS, dates):
            folder = working / f'{body}-{day}'
            shot, frame, center, _, rgb = frame_data(folder)
            if clip is None:
                clip = frame['clip']
            if frame['clip'] != clip or frame['size'] != '1920 1080' or float(frame['exposure']) != EXPOSURE[body]:
                raise ValueError(f'{folder.name}: camera or exposure drifted')
            x,y,z = np.fromstring(frame[body], sep=' ')
            elevation = math.degrees(math.asin(y))
            azimuth = math.degrees(math.atan2(x,-z))%360
            phase = float(frame['moon-phase'])
            if body == 'moon' and phase < .99:
                raise ValueError(f'{day} is too far from a full-Moon comparison')
            # Sample the same sky patch for every season and UTC. Directions
            # and accumulated radiance refer to the scene chart, east/up/south.
            matrix = np.fromstring(frame['clip'], sep=' ').reshape(4,4).T
            projected = matrix @ np.array([*direction(120, 8),0])
            sx,sy = ((projected[:2]/projected[3]+1)*np.array([960,540])-.5).round().astype(int)
            linear = np.median(rgb[sy-3:sy+4,sx-3:sx+4], axis=(0,1))
            # Measure the display source at the ephemeris-projected location.
            # The search window also contains the bending of the near-horizon
            # disc. A patch centred below the horizon samples the foreground.
            cx,cy = np.round(center).astype(int)
            y,x = np.ogrid[cy-28:cy+29,cx-28:cx+29]
            radius_sq = (x-center[0])**2+(y-center[1])**2
            patch = rgb[cy-28:cy+29,cx-28:cx+29] @ np.array([.2126,.7152,.0722],np.float32)
            peak = float(patch[radius_sq<100].max())
            background = float(np.median(patch[(radius_sq>18**2)&(radius_sq<25**2)]))
            if elevation>0 and peak<2*background:
                raise ValueError(f'{day}: expected a visible clear-sky disc near its predicted position')
            truth = next(row for row in reference[body]['observations'] if row['utc']==shot['utc'])
            diameter = math.degrees(2*float(frame[f'{body}-angular-radius']))*60
            residual = {'azimuth_deg': azimuth-truth['azimuth_deg'], 'elevation_deg': elevation-truth['elevation_deg'],
                        'diameter_arcsec': 60*diameter-truth['diameter_arcsec']}
            if abs(residual['azimuth_deg'])>.1 or abs(residual['elevation_deg'])>.1 or abs(residual['diameter_arcsec'])>1:
                raise ValueError(f'{day}: ephemeris failed the topocentric Horizons comparison {residual}')
            plate = raw / f'{folder.name}.png'
            with Image.open(folder/'frame-4/color.ppm') as picture:
                picture.save(plate)
                sample = np.asarray(picture.crop((sx-3,sy-3,sx+4,sy+4)))
            report['frames'].append({**shot, 'center_px': center.tolist(), 'elevation_deg': elevation,
                'azimuth_deg_north_east': azimuth, 'moon_illuminated_fraction': phase,
                'diameter_arcmin': diameter, 'engine_minus_horizons': residual,
                'disc_region_hdr_peak':peak, 'nearby_ring_hdr_median':background,
                'sky_sample_azimuth_elevation_deg': [120,8], 'sky_rgb_linear': linear.tolist(),
                'sky_rgb_display_u8': np.median(sample,axis=(0,1)).astype(int).tolist(),
                'device': frame['device'], 'clip': frame['clip'], 'frame': str(plate.relative_to(output))})
            label = f'{season} · {day:%m/%d}   高度 {elevation:.1f}°   方位 {azimuth:.1f}°'
            if body == 'moon':
                label += f'   照亮 {100*phase:.1f}%'
            views.append((plate,label,None))
        title = ('台北晴空 · 四季早晨 06:15' if body=='sun' else '台北晴空 · 四季近满月 20:30') + ' · 固定机位与曝光'
        make_plate(output/f'seasons-{body}.jpg', title, [views[:2],views[2:]], 2, (680,383))
    (output/'season-observations.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n')


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--executable',type=Path,default=ROOT/'build/lib/rendering/vsgraysim_native_view')
    parser.add_argument('--scene',type=Path,default=ARCHIVE)
    parser.add_argument('--work',type=Path,default=ROOT/'build/celestial-season-weather/seasons')
    parser.add_argument('--output',type=Path,default=REPORT_ROOT)
    parser.add_argument('--device',default='RTX 4060')
    args = parser.parse_args()
    capture_series(args.executable.resolve(),args.scene.resolve(),args.work.resolve(),args.device)
    publish_series(args.work.resolve(),args.output.resolve(),args.executable.resolve(),args.scene.resolve())
