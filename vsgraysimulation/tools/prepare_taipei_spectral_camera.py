#!/usr/bin/env python3
"""Prepare matched TV monochrome, SWIR, MWIR and LWIR camera captures."""
import argparse
from copy import deepcopy
import json
from pathlib import Path

from prepare_taipei_eoir import prepare_reference, ROOT, write_json


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    directory = args.output.resolve()
    directory.mkdir(parents=True, exist_ok=True)
    prepare_reference(directory, 4)
    path = directory / 'taipei-g63-eoir.vequipment.json'
    equipment = json.loads(path.read_text())
    reference = equipment['equipment'][0]
    profiles = json.loads((ROOT / 'config/equipment/taipei-visible-camera-profiles.json').read_text())
    devices = []
    # Synthetic engineering inputs, independently specified per detector.
    for index, (band, pitch, exposure, well, gain) in enumerate([
        ('TV',4.8,.065,54,3.2), ('SWIR',15,.2,1000,3.2),
        ('MWIR',15,4,20000,8), ('LWIR',15,.2,20000,1.3),
    ]):
        spec = deepcopy(profiles['base'])
        spec.update(id=7701+index,name=band+' 单色成像',band=band,output='P4')
        for key in ('platform_id','platform_name','platform_kind','aperture'):
            spec[key] = reference[key]
        spec['detector'].update(pixel_pitch_um=pitch,integration_ms=exposure,well_ke=well,
                                netd_mk=35 if band in ('MWIR','LWIR') else 0)
        camera = spec['camera_model']
        camera.update(profile_id='reference-'+band.lower()+'-mono',channels='mono')
        camera['lens'].update(diffraction=True,temperature_k=293.15,emissivity=.04)
        camera['readout']['qe_rgb'] = [.62,.62,.62]
        camera['isp'] = {'display_gain':gain}
        devices.append(spec)
    equipment['equipment'] = devices
    write_json(path,equipment)
    write_json(directory/'spectral-camera-provenance.json',{
        'parameters':'Synthetic, uncalibrated optics, detectors and material spectra',
        'input':'Taipei GLO-30 and Sentinel-2B via existing EOIR scene preparation',
        'output':'P4 mono display, physical P0 followed by lens, detector, ADC and ISP',
    })


if __name__ == '__main__':
    main()
