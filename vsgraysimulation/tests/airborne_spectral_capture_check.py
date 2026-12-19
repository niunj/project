#!/usr/bin/env python3
"""Check actual airborne viewport captures, physical products and display mapping."""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image


def check(directory):
    report = json.loads((directory / 'spectral.json').read_text())
    result = {}
    assert report['tick'] == 0
    for band, frame in report['bands'].items():
        width, height = frame['size']
        sensor = frame['sensor']
        p0 = np.fromfile(directory / (band+'-p0-rgba32f.bin'), dtype='<f4').reshape(height, width, 4)
        raw = np.fromfile(directory / (band+'-raw-rgba32f.bin'), dtype='<f4').reshape(height, width, 4)
        image = np.asarray(Image.open(directory / (band+'.png')).convert('RGB'))
        assert np.isfinite(p0).all() and np.isfinite(raw).all(), band+' nonfinite physical product'
        assert frame['tick'] == 0 and np.all(image[..., 0] == image[..., 1])
        maximum = (1 << sensor['bits'])-1
        dn = raw[..., 0]
        assert np.min(dn) >= 0 and np.max(dn) <= maximum
        assert np.all(dn == np.round(dn)), band+' ADC output is not integer DN'
        # Independent reconstruction of the documented post-ADC display curve.
        # These reference profiles have zero black offset and unity analog gain.
        linear = np.maximum(0, (dn.astype('float64')/maximum-sensor['window_low']) /
                            (sensor['window_high']-sensor['window_low']))
        linear *= 2 if band in ('TV', 'SWIR') else 1
        strength = sensor['log_strength']
        if strength:
            linear = np.log1p(strength*linear)/np.log1p(strength)
        linear = np.clip(linear, 0, 1)
        predicted = 255*np.where(linear <= .0031308, linear*12.92, 1.055*linear**(1/2.4)-.055)
        error = np.max(np.abs(predicted-image[..., 0]))
        assert error <= 1, (band, 'display does not match co-captured RAW', error)
        result[band] = {'display_error_dn': float(error), 'raw_max_dn': float(np.max(dn)),
                        'integration_ms': sensor['integration_ms']}
        if band in ('MWIR', 'LWIR'):
            hot = (p0[..., 1] > 400) & (p0[..., 3] > 0)
            assert np.count_nonzero(hot) > 10, band+' hot engine surfaces are missing'
            assert 600 < np.max(p0[..., 1]) < 650, band+' nozzle material missed the visible source surface'
            assert np.all((p0[..., 2][hot] > 0) & (p0[..., 2][hot] <= 1))
            assert np.max(dn[hot]) < maximum, band+' hot surfaces saturated the ADC'
            result[band].update(hot_pixels=int(np.count_nonzero(hot)),
                                hottest_surface_k=float(np.max(p0[..., 1])),
                                hot_raw_max_dn=float(np.max(dn[hot])))
    assert report['motion_check']['tick'] == 1
    for part in ('ah64-main-rotor', 'ah64-tail-rotor'):
        assert report['motion_check'][part]['matched_rays'] == 3
    (directory/'physical-check.json').write_text(json.dumps(result, indent=2)+'\n')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    check(parser.parse_args().directory)
