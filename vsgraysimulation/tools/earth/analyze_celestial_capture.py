"""Measure linear HDR disc edges and angular profiles; publish paired native screenshots."""
import argparse
import json
import math
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont
from scipy.ndimage import gaussian_filter1d, map_coordinates

ROOT = Path(__file__).resolve().parents[2]
FONT = '/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc'
DISC_TAGS = ('jan-sun', 'jul-sun', 'may-moon', 'oct-moon')
DISC_LABELS = ('太阳 · 2021-01-02 UTC', '太阳 · 2021-07-05 UTC', '月亮 · 2021-05-26 UTC', '月亮 · 2020-10-31 UTC')
ANGLES = (0, .20, .32, .4, .50, .75, 1, 1.25, 1.5, 1.8, 2, 2.5, 3, 3.5, 4, 6, 8, 10, 15, 20, 22, 25)


def frame_data(directory):
    shot = json.loads((directory/'shot.json').read_text())
    frame = directory/'frame-4'
    receipt = dict(line.split(' ',1) for line in (frame/'frame.txt').read_text().splitlines() if ' ' in line)
    width, height = map(int, receipt['size'].split())
    body = shot['body']
    matrix = np.fromstring(receipt['clip'], sep=' ').reshape(4,4).T
    projected = matrix @ np.array([*map(float,receipt[body].split()),0])
    center = (projected[:2]/projected[3]+1)*np.array([width/2,height/2])-.5
    with (frame/'linear-color.pfm').open('rb') as f:
        if f.readline().strip()!=b'PF' or list(map(int,f.readline().split()))!=[width,height] or float(f.readline())!=-1:
            raise ValueError('Expected a little-endian RGB PFM')
        rgb = np.fromfile(f,'<f4').reshape(height,width,3)[::-1]
    focal = height/(2*math.tan(math.radians(shot['vFov']/2)))
    return shot, receipt, center, focal, rgb


def sample_ring(plane, xy, focal, angles, azimuths):
    radii = focal*np.tan(np.deg2rad(angles))
    x = xy[0] + np.cos(azimuths[:,None])*radii
    y = xy[1] + np.sin(azimuths[:,None])*radii
    return map_coordinates(plane, np.stack((y,x)), order=1, mode='constant', cval=np.nan)


def disc_edge(luminance, center, focal):
    # Fit the strongest outward limb gradient independently of the angular
    # radius in the native receipt. A broad search also admits a wrong size.
    rays = np.linspace(0,2*np.pi,192,endpoint=False)
    angles = np.arange(.17,.36,.0005)
    xy = center.copy()
    for _ in range(3):
        radial = sample_ring(luminance,xy,focal,angles,rays)
        blurred = gaussian_filter1d(radial, math.degrees(1/focal)*.60/.0005, axis=1)
        edge = angles[np.argmin(np.gradient(blurred,axis=1),axis=1)]
        rx = focal*np.tan(np.deg2rad(edge))
        design = np.column_stack((np.ones_like(rays),np.cos(rays),np.sin(rays)))
        keep = np.ones_like(rays,dtype=bool)
        for _ in range(3):
            coeff = np.linalg.lstsq(design[keep], rx[keep],rcond=None)[0]
            residual = rx-design@coeff
            mad = np.median(abs(residual-np.median(residual)))
            keep = abs(residual-np.median(residual))<max(1.5,4*mad)
        xy += coeff[1:]
    if keep.sum() < len(rays)*.75:
        raise ValueError('Too few independent rays agree on the visible limb')
    return {'fit_center_px':xy.tolist(), 'diameter_arcmin':math.degrees(2*math.atan(coeff[0]/focal))*60,
            'diameter_px':2*coeff[0], 'retained_angles':int(keep.sum()),
            'limb_median_abs_residual_px':float(np.median(abs(residual[keep])))}


def analyze(directory):
    shot, receipt, center, focal, rgb = frame_data(directory)
    luminance = rgb @ np.asarray([.2126,.7152,.0722],np.float32)
    body = shot['body']
    diameter_field = receipt.get(f'{body}-angular-radius')
    row = {'body':body, 'receipt_angular_diameter_arcmin':None if diameter_field is None else math.degrees(2*float(diameter_field))*60,
           **{k:receipt[k] for k in ('device','sun','moon','size','utc','overcast','visibility-m','moon-phase','exposure','clip','gpu-ms','render-readback-wall-ms')},
           'projected_center_px':center.tolist(), 'fov_deg':shot['vFov']}
    if directory.name in DISC_TAGS:
        row['disc']=disc_edge(luminance,center,focal)
    # The narrow lenses are body-centred. Normal-view rays have perspective
    # distortion off axis and are used only for screenshots here.
    if '-aureole-' in directory.name:
        azimuths=np.linspace(0,2*np.pi,160,endpoint=False)
        angles=[a for a in ANGLES if a<.48*shot['vFov']]
        ring=sample_ring(luminance,center,focal,angles,azimuths)
        row['ring_luminance']=[{'deg':a,'median':float(np.median(values)),
                                'p10':float(np.quantile(values,.1)),'p90':float(np.quantile(values,.9))}
                               for a,values in zip(angles,ring.T)]
    return row


def make_plate(path, title, rows, cols, tile_size):
    width,height=tile_size
    tw,th=width,height+43
    bg=(17,25,35)
    out=Image.new('RGB',(tw*cols,68+th*len(rows)),bg)
    draw=ImageDraw.Draw(out)
    draw.text((16,9),title,font=ImageFont.truetype(FONT,30),fill=(239,243,248))
    for j,row in enumerate(rows):
        for i,(frame,label,crop) in enumerate(row):
            with Image.open(frame) as source:
                if crop:
                    cx,cy=crop
                    source=source.crop((cx-width//2,cy-height//2,cx+width//2,cy+height//2))
                else:
                    source=source.resize(tile_size,Image.Resampling.LANCZOS)
                out.paste(source,(tw*i,68+th*j))
            draw.text((tw*i+12,68+th*j+height+5),label,font=ImageFont.truetype(FONT,20),fill=(221,230,238))
    out.save(path,quality=94,subsampling=0)


def package(before,after,out):
    out.mkdir(exist_ok=True,parents=True)
    sources={'before':before,'after':after}
    rows={n:{d.name:analyze(d) for d in sorted(root.iterdir()) if d.is_dir() and (d/'shot.json').exists()}
          for n,root in sources.items()}
    if len(rows['before'])!=18 or rows['before'].keys()!=rows['after'].keys():
        raise ValueError('Expected 18 matching fixtures for each executable')
    for tag in rows['after']:
        pairs=[rows[n][tag] for n in sources]
        for key in ('size','device','utc','exposure','clip','overcast','visibility-m'):
            if pairs[0][key]!=pairs[1][key]:raise ValueError(f'A/B mismatch in {tag}: {key}')
    (out/'measurements.json').write_text(json.dumps(rows,indent=2)+'\n')
    def picture(version,tag,label,crop=False):
        center=rows[version][tag]['projected_center_px']
        return sources[version]/tag/'frame-4/color.ppm',label,tuple(round(v) for v in center) if crop else None
    disc=[]
    for version,vlabel in [('before','旧版'),('after','新版')]:
        disc.append([picture(version,tag,f"{vlabel} {label} · {rows[version][tag]['disc']['diameter_arcmin']:.2f}′",True)
                     for tag,label in zip(DISC_TAGS,DISC_LABELS)])
    make_plate(out/'orbital-discs.jpg','台北日月盘 · 同一长焦视场 · 原始像素裁切',disc,4,(380,228))
    fixed = [[picture('after',tag,label) for tag,label in
              [('jan-fixed','1 月 2 日 · 台北 08:00'),('jul-fixed','7 月 5 日 · 台北 08:00')]]]
    if rows['after']['jan-fixed']['clip']!=rows['after']['jul-fixed']['clip']:
        raise ValueError('Seasonal comparison moved its observer or camera')
    make_plate(out/'seasonal-sky.jpg','同一机位朝东偏南 · 同一钟点 · 同一曝光',fixed,2,(768,432))
    weather=[('clear','晴空'),('haze','霾'),('edge','云顶薄边')]
    for prefix, lens in [('wide','62° 常规视场'),('aureole','8° 光晕特写')]:
        plate=[]
        for body,blabel in [('sun','太阳'),('moon','月亮')]:
            for version,vlabel in [('before','旧版'),('after','新版')]:
                plate.append([picture(version,f'{body}-{prefix}-{w}',f'{blabel} · {vlabel} · {label}') for w,label in weather])
        make_plate(out/f'weather-{prefix}.jpg',f'台北云顶 · {lens} · 每组固定曝光',plate,3,(432,244))

def package_phase_height(root,out):
    rows={d.name:analyze(d) for d in root.iterdir() if d.is_dir()}
    if set(rows)!={'crescent','quarter','full','low','high'}:
        raise ValueError('Expected three lunar phases and two solar altitudes.')
    def entry(tag,label):
        row=rows[tag]
        return (root/tag/'frame-4/color.ppm',label,tuple(round(v) for v in row['projected_center_px']))
    moon=[]
    for tag,label in [('crescent','盈月牙'),('quarter','近上弦'),('full','近满月')]:
        moon.append(entry(tag,f"{label} · 照亮面 {100*float(rows[tag]['moon-phase']):.1f}%"))
    make_plate(out/'lunar-phases.jpg','同一台北观察点 · 月面曝光 12 · 3.5° 长焦原像素裁切',[moon],3,(432,248))
    sun=[]
    for tag in ('low','high'):
        shot,receipt,center,focal,rgb=frame_data(root/tag)
        # Solar radiance near the outer limb is lower, so measure the upper
        # quartile of a fixed angular aperture, large enough for refraction.
        yy,xx=np.ogrid[:rgb.shape[0],:rgb.shape[1]]
        window=(yy-center[1])**2+(xx-center[0])**2<(focal*math.tan(math.radians(.44)))**2
        rows[tag]['aperture_p85_linear_rgb']=np.quantile(rgb[window],.85,axis=0).tolist()
        elevation=math.degrees(math.asin(float(receipt['sun'].split()[1])))
        sun.append(entry(tag,f"台北当地 {('06:02' if tag=='low' else '09:24')} · 太阳高度 {elevation:.2f}°"))
    make_plate(out/'solar-elevation.jpg','同一天 · 同一台北观察点 · 场景线性曝光 0.28',[sun],2,(500,284))
    (out/'phase-height-measurements.json').write_text(json.dumps(rows,indent=2)+'\n')

if __name__=='__main__':
    cli=argparse.ArgumentParser(description=__doc__)
    for name in ('before','after','output'):cli.add_argument(name,type=Path)
    cli.add_argument('--phase-height',type=Path,help='also publish a five-shot phase and elevation capture')
    args=cli.parse_args()
    package(args.before,args.after,args.output)
    if args.phase_height:
        package_phase_height(args.phase_height,args.output)
