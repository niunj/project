"""Native Earth shot of the Taipei cloud deck from late afternoon to moonrise.

Run at the repository root. --preview samples the same path every two seconds.
The solar clock is accelerated independently of camera and wind motion.
"""
import argparse
import math
from pathlib import Path

import numpy as np
from scipy.interpolate import PchipInterpolator

from capture_coastal_showcase import record
from capture_taipei_orbit_films import COAST, FPS, MAP


def capture_dusk(folder, preview):
    folder.mkdir(parents=True, exist_ok=True)
    duration = 28
    # Camera time, Taipei local hours, linear camera gain, heading and elevation.
    keys = np.array([
        [0, 16.45, .7, 249, 4], [5, 17.02, .80, 253, 3],
        [9, 17.42, .90, 257, 1], [12, 17.74, 1., 260, 0],
        [15, 18.03, 1.2, 259, 0], [18, 18.32, 2.6, 226, 1],
        [20, 18.53, 12., 191, 2], [22, 18.75, 750., 155, 3], [25, 19.12, 3600., 115, 8],
        [28, 19.5, 6000., 107, 11],
    ])
    keys[:, 2] = np.log2(keys[:, 2])
    camera = PchipInterpolator(keys[:, 0], keys[:, 1:], axis=0)
    frames = range(0, duration * FPS + 1, 2 * FPS if preview else 1)
    route, weather = [], []
    wind = math.radians(70)
    for frame in frames:
        t = frame / FPS
        local, log_gain, heading, pitch = camera(t)
        u = t / duration
        blend = u * u * (3 - 2 * u)
        az, el = map(math.radians, (heading, pitch))
        eye = np.array([3600 - 48*t, 3450 + 130*blend, 4850 - 11*t])
        direction = np.array([math.sin(az)*math.cos(el), math.sin(el), -math.cos(az)*math.cos(el)])
        seconds = 32 + t
        route.append([seconds, *eye, *(eye + 2000*direction), 2**log_gain])
        weather.append([seconds, 2026, 9, 26, local-8, .89-.43*blend, 0, 0,
                        .74-.09*blend, 7, 70, 48000+12000*blend, 900, 2950,
                        0, 0, 350, .70-.50*blend, 0,
                        seconds*7*math.sin(wind), seconds*7*math.cos(wind)])
    weather_file = folder / 'dusk.vweather'
    np.savetxt(weather_file, weather, fmt=['%.9f', '%d', '%d', '%d'] + ['%.9f']*17, header='native-weather-track-v1', comments='')
    record(folder, route, ['--object', 'vessel', '--planetary', '--fov', 50,
           '--earth-map', MAP, '--earth-visible-tiles', 96,
           '--weather-track', weather_file, '--cloud-layer', 8200, 9550, .16], COAST, preview)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    parser.add_argument('--preview', action='store_true')
    args = parser.parse_args()
    capture_dusk(args.output, args.preview)
