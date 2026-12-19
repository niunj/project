#!/usr/bin/env python3
"""Independent ADC/HDR/ISP check of two actual matched Vulkan captures."""
import argparse
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw


def inspect(before_dir, after_dir, output):
    reports = [json.loads((d/'spectral.json').read_text()) for d in (before_dir, after_dir)]
    for key in ('utc_origin', 'tick', 'eye', 'target', 'up', 'fov_rad'):
        assert reports[0][key] == reports[1][key], ('unmatched camera/time', key)
    result = {}
    sheet = Image.new('RGB', (960, 3*326), '#151b22')
    draw = ImageDraw.Draw(sheet)
    for row, band in enumerate(('SWIR', 'MWIR', 'LWIR')):
        frames = []
        for index, (folder, report) in enumerate(zip((before_dir, after_dir), reports)):
            frame = report['bands'][band]
            p = frame['sensor']; w, h = frame['size']; maximum = (1 << p['bits'])-1
            scene = np.fromfile(folder/(band+'-p0-rgba32f.bin'), '<f4').reshape(h,w,4)
            raw = np.fromfile(folder/(band+'-raw-rgba32f.bin'), '<f4').reshape(h,w,4)[...,0].astype(float)
            assert np.isfinite(scene).all() and np.isfinite(raw).all() and scene[...,0].min() >= 0
            assert np.all(raw == np.round(raw)) and raw.min() >= 0 and raw.max() <= maximum
            signal = raw/maximum; ratio = p.get('dual_exposure_ratio', 1)
            water = np.isclose(scene[...,1],291,atol=.01) & (np.indices((h,w))[0] > h*.65)
            details = {'short_raw_water_levels':int(np.unique(raw[water]).size)}
            if ratio > 1:
                long_raw = np.fromfile(folder/(band+'-long-raw-rgba32f.bin'), '<f4').reshape(h,w,4)[...,0].astype(float)
                assert np.isfinite(long_raw).all() and np.all(long_raw == np.round(long_raw))
                assert long_raw.min() >= 0 and long_raw.max() <= maximum
                long_signal = long_raw/maximum
                x = np.clip((long_signal-.70)/.20,0,1); weight = 1-x*x*(3-2*x)
                signal = (1-weight)*signal + weight*long_signal/ratio
                details['long_raw_water_levels'] = int(np.unique(long_raw[water]).size)
                details['long_saturated_pixels'] = int(np.sum(long_raw == maximum))
                details['exposure_ratio'] = ratio
            bins = None
            if p.get('display_agc','').startswith('GPU'):
                samples = signal.ravel()[::4]
                if ratio > 1:
                    bins = np.rint(np.log2(1+65535*samples)/16*65535)
                    values = (np.exp2(bins/65535*16)-1)/65535
                else:
                    bins = np.rint(samples*65535)
                    values = bins/65535
                values.sort(); lo = values[int(len(values)*.005)]; hi = values[int(len(values)*.995)]
                span = max(hi-lo, 32/(maximum*ratio), .02*max(hi,.01/ratio))
                centre=(lo+hi)/2; lo=max(0,centre-span/2); hi=min(1,max(lo+span,centre+span/2))
                assert abs(p['window_low']-lo)<2e-6 and abs(p['window_high']-hi)<2e-6, (band,'GPU window mismatch')
                assert p['window_sample_count'] == len(samples)
            linear = np.maximum(0,(signal-p['window_low'])/(p['window_high']-p['window_low']))
            strength=p.get('histogram_contrast',0)
            if strength:
                all_bins=np.rint(np.log2(1+65535*signal)/16*65535) if ratio>1 else np.rint(signal*65535)
                histogram=np.bincount(bins.astype(int),minlength=65536)
                cumulative=np.cumsum(histogram)
                rank=(cumulative[all_bins.astype(int)]-.5*histogram[all_bins.astype(int)])/len(bins)
                linear=(1-strength)*np.clip(linear,0,1)+strength*np.clip((rank-.005)/.99,0,1)
            linear *= 2 if band == 'SWIR' else 1
            if p['log_strength']:
                linear = np.log1p(p['log_strength']*linear)/np.log1p(p['log_strength'])
            linear = np.clip(linear,0,1)
            expected=255*np.where(linear<=.0031308,12.92*linear,1.055*linear**(1/2.4)-.055)
            image = Image.open(folder/(band+'.png')).convert('RGB'); pixels=np.asarray(image)
            error=float(np.max(np.abs(expected-pixels[...,0])))
            assert error<=1, (band,'PNG does not match full ADC/ISP chain',error)
            details.update(display_max_error_dn=error, render_readback_median_ms=frame['render_readback_median_ms'],
                           render_readback_p95_ms=frame['render_readback_p95_ms'],
                           viewport_median_ms=frame['viewport_frame_median_ms'],
                           gpu_stages=frame.get('gpu_stages_trace_shade_lens_detector_isp'))
            frames.append((scene,raw,details))
            draw.text((index*480+8,row*326+5),f'{band} - {"Before" if index==0 else "After"}',fill='white')
            sheet.paste(image.resize((480,300)),(index*480,row*326+26))
        assert np.array_equal(frames[0][0][...,3],frames[1][0][...,3]), 'geometry/range changed'
        relative=np.abs(frames[1][0][...,0]-frames[0][0][...,0])/np.maximum(1,np.abs(frames[0][0][...,0]))
        result[band]={'before':frames[0][2],'after':frames[1][2],
                      'p0_max_relative_error':float(relative.max()),
                      'short_raw_max_difference_dn':float(np.max(np.abs(frames[0][1]-frames[1][1])))}
        assert relative.max()<1e-5, (band,'cloud culling altered radiance',relative.max())
    output.parent.mkdir(parents=True,exist_ok=True)
    output.write_text(json.dumps(result,indent=2)+'\n')
    sheet.save(output.with_suffix('.png'))
    print(json.dumps(result,indent=2))
    print('PASS: same UTC/camera, unchanged geometry and radiance, integer RAWs, CPU histogram/HDR/ISP oracle')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('before',type=Path);parser.add_argument('after',type=Path);parser.add_argument('output',type=Path)
    args=parser.parse_args();inspect(args.before,args.after,args.output)
