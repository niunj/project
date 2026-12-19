#!/usr/bin/env python3
"""Check matched-camera environment captures without changing their images."""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image


def check(root):
    before = json.loads((root / 'before/spectral.json').read_text())
    after = json.loads((root / 'after-final/spectral.json').read_text())
    for key in ('utc_origin', 'tick', 'eye', 'target', 'up', 'fov_rad'):
        assert before[key] == after[key], ('unmatched capture', key)
    results = {}
    for band in ('SWIR', 'MWIR', 'LWIR'):
        products = {}
        for name, report in (('before', before), ('after-final', after)):
            frame = report['bands'][band]
            w, h = frame['size']
            p = frame['sensor']
            folder = root / name
            scene = np.fromfile(folder / (band+'-p0-rgba32f.bin'), '<f4').reshape(h, w, 4)
            raw = np.fromfile(folder / (band+'-raw-rgba32f.bin'), '<f4').reshape(h, w, 4)
            assert np.isfinite(scene).all() and np.isfinite(raw).all()
            assert scene[..., 0].min() >= 0
            maximum = (1 << p['bits'])-1
            dn = raw[..., 0].astype(float)
            assert dn.min() >= 0 and dn.max() <= maximum and np.all(dn == np.round(dn))
            linear = np.maximum(0, (dn/maximum-p['window_low'])/(p['window_high']-p['window_low']))
            linear *= 2 if band == 'SWIR' else 1
            if p['log_strength']:
                linear = np.log1p(p['log_strength']*linear)/np.log1p(p['log_strength'])
            linear = np.clip(linear, 0, 1)
            expected = 255*np.where(linear <= .0031308, 12.92*linear, 1.055*linear**(1/2.4)-.055)
            image = np.asarray(Image.open(folder/(band+'.png')).convert('RGB'))
            assert np.all(image[..., 0] == image[..., 1]) and np.all(image[..., 1] == image[..., 2])
            error = np.max(np.abs(expected-image[..., 0]))
            assert error <= 1, (band, name, error)
            products[name] = dict(display_error_dn=float(error), raw_saturated=int(np.count_nonzero(dn == maximum)),
                                  viewport_median_ms=frame['viewport_frame_median_ms'],
                                  viewport_p95_ms=frame['viewport_frame_p95_ms'])
            if name == 'before':
                ranges = scene[..., 3].copy()
            else:
                assert np.array_equal(ranges, scene[..., 3]), 'radiometry changed geometry/ranges'
                water = scene[..., 1] > 0
                assert water.any() and np.ptp(scene[..., 1][water]) < .001, 'invented wave-phase water temperature'
                assert frame['environment']['ocean_harmonics'] > 0
                products[name]['water_temperature_k'] = float(scene[..., 1][water][0])
        results[band] = products
    (root/'validation.json').write_text(json.dumps(results, indent=2)+'\n')
    print('PASS: matched UTC/camera, unchanged ranges, constant water skin temperature, finite radiance, ADC and ISP')
    print(json.dumps(results, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    check(parser.parse_args().directory)
