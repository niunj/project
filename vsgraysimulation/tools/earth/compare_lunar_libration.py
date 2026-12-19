"""Compare two matched native Moon portraits against their projected LROC atlas."""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont
from scipy.ndimage import map_coordinates

from analyze_celestial_capture import FONT, ROOT, frame_data


def measure(old, new, atlas):
    old_shot, previous, _, _, old_pixels = frame_data(old)
    shot, receipt, centre, _, pixels = frame_data(new)
    if old_shot['scene_sha256'] != shot['scene_sha256'] or any(
            receipt[key] != previous[key] for key in ('clip', 'utc', 'exposure', 'moon-angular-radius')):
        raise ValueError('Captures differ in camera, time, geometry or exposure')
    def vector(field):
        return np.fromstring(receipt[field], sep=' ')
    width, height = map(int, receipt['size'].split())
    x0, y0 = np.rint(centre).astype(int) - 108
    span = 216
    ys, xs = np.mgrid[y0:y0+span, x0:x0+span]
    # Invert the direction-only camera projection using its x, y and w
    # rows. The third eye-space component fixes a positive homogeneous w.
    matrix = vector('clip').reshape(4, 4).T
    ndc = np.stack((2*(xs+.5)/width-1, 2*(ys+.5)/height-1, np.ones_like(xs)), axis=-1)
    rays = ndc @ np.linalg.inv(matrix[[0, 1, 3], :3]).T
    rays /= np.linalg.norm(rays, axis=-1)[:,:,None]
    moon = vector('moon')
    moon /= np.linalg.norm(moon)
    prime, pole = vector('lunar-prime'), vector('lunar-pole')
    east = np.cross(pole, prime)
    solar = vector('sun')-float(receipt['lunar-observer-range-ratio'])*moon
    solar /= np.linalg.norm(solar)
    sin_radius = np.sin(float(receipt['moon-angular-radius']))
    # The camera tracks the geometric Moon at 24 degrees elevation here,
    # above the engine's refraction taper. Compute front-surface normals.
    cos_ray = rays @ moon
    offset = (rays-cos_ray[:,:,None]*moon)/sin_radius
    rho2 = np.sum(offset**2, axis=-1)
    mu = np.sqrt(np.maximum(0., 1.-rho2))
    normal = (cos_ray-sin_radius*mu)[:,:,None]*offset - (sin_radius*rho2+cos_ray*mu)[:,:,None]*moon
    lon = np.arctan2(normal @ east, normal @ prime)
    lat = np.arcsin(np.clip(normal @ pole, -1., 1.))
    u = (lon/(2.*np.pi)+.5)*atlas.shape[1]-.5
    v = (.5-lat/np.pi)*atlas.shape[0]-.5
    albedo = map_coordinates(atlas, (v, u), order=1, mode='nearest')
    incidence = np.maximum(normal @ solar, 0.)
    prediction = albedo*(.76*2.*incidence/np.maximum(.026, incidence+mu)+.24*incidence)
    valid = (mu>.35) & (incidence>.4)
    roi = np.s_[y0:y0+span, x0:x0+span, 1]
    def correlation(image):
        return float(np.corrcoef(image[roi][valid], prediction[valid])[0, 1])
    return (x0, y0, x0+span, y0+span), {
        'utc': receipt['utc'], 'vFov': shot['vFov'], 'exposure': float(receipt['exposure']),
        'gpu': receipt['device'], 'source_scene': shot['scene_sha256'], 'before_binary': old_shot['binary_sha256'],
        'after_binary': shot['binary_sha256'], 'lit_pixels': int(np.count_nonzero(valid)),
        'east_lon_deg': float(np.rad2deg(np.arctan2(-moon@east, -moon@prime))),
        'north_lat_deg': float(np.rad2deg(np.arcsin(-moon@pole))),
        'old_lroc_correlation': correlation(old_pixels), 'new_lroc_correlation': correlation(pixels),
    }


def compare(before, after, output):
    path = ROOT/'env_modules/data/MoonAlbedo.inc'
    raw = np.fromstring(''.join(path.read_text().splitlines()[1:]).rstrip(','), sep=',').reshape(256, 512)/255.
    atlas = np.rint(255.*np.where(raw<=.04045, raw/12.92, ((raw+.055)/1.055)**2.4))/255.
    canvas = Image.new('RGB', (900, 560), '#121923')
    draw = ImageDraw.Draw(canvas)
    title = ImageFont.truetype(FONT, 27)
    font = ImageFont.truetype(FONT, 18)
    draw.text((15, 10), '台北近满月 · 同机位同曝光的原始像素裁切', font=title)
    result = {}
    for index, key in enumerate(('may-moon', 'oct-moon')):
        rect, metrics = measure(before/key, after/key, atlas)
        if metrics['lit_pixels'] < 1000 or metrics['new_lroc_correlation'] < .98:
            raise ValueError(f'{key}: lunar surface does not match its predicted atlas coordinates')
        result[key] = metrics
        y = 57+index*245
        year,month,day = map(int, metrics['utc'].split()[:3])
        draw.text((16, y+50), f'{year}-{month:02}-{day:02}', font=title)
        draw.text((16, y+97), '月盘中心', font=font)
        lon,lat = metrics['east_lon_deg'],metrics['north_lat_deg']
        draw.text((16, y+126), f"{'东经' if lon>=0 else '西经'} {abs(lon):.2f}°", font=font)
        draw.text((16, y+154), f"{'北纬' if lat>=0 else '南纬'} {abs(lat):.2f}°", font=font)
        for i, (directory, label) in enumerate(((before, '修改前'), (after, '修改后'))):
            x = 185+i*350
            with Image.open(directory/key/'frame-4/color.ppm') as image:
                canvas.paste(image.crop(rect), (x+66, y))
            draw.text((x+125,y+216),label,font=font)
    output.mkdir(parents=True, exist_ok=True)
    canvas.save(output/'lunar-libration.jpg', quality=94, subsampling=0)
    (output/'lunar-libration.json').write_text(json.dumps(result, indent=2)+'\n')
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('before','after','output'):
        parser.add_argument(name,type=Path)
    print(compare(**vars(parser.parse_args())))
