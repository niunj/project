"""Compare solar and lunar ice halos in matched Earth captures with an attributed photograph."""
import argparse
import io
import json
import math
from pathlib import Path

import numpy as np
from PIL import Image, ImageCms, ImageDraw, ImageFont
from scipy.ndimage import map_coordinates

from analyze_celestial_capture import FONT, frame_data, sample_ring


def photographic_reference(path):
    # van Duns, GFX100S portrait, focal length 30 mm, no lens shift, no crop.
    with Image.open(path) as image:
        profile = ImageCms.getOpenProfile(io.BytesIO(image.info['icc_profile']))
        image = ImageCms.profileToProfile(image, profile, ImageCms.createProfile('sRGB'))
    rgb = np.asarray(image.convert('RGB'))
    h, w = rgb.shape[:2]
    focal = 30 * 11648 / 43.8 * w / 8838
    # Locate the disc inside the clipped aureole. Its saturation boundary
    # moves a few pixels with exposure; angle estimates have ~0.5° precision.
    patch = rgb[round(.62*h):round(.8*h), round(.42*w):round(.65*w)]
    ys, xs = np.nonzero(patch.min(axis=2) >= np.percentile(patch.min(axis=2), 99))
    cx, cy = np.mean(xs) + round(.42*w), np.mean(ys) + round(.62*h)
    y, x = np.indices((h, w))
    directions = np.stack(((x-(w-1)/2)/focal, ((h-1)/2-y)/focal, np.ones_like(x)), axis=-1)
    directions /= np.linalg.norm(directions, axis=-1, keepdims=True)
    solar = directions[round(cy),round(cx)]
    distance = np.degrees(np.arccos(np.clip(directions @ solar,-1,1)))
    color = rgb.astype(float)
    chroma = (color[:,:,0]-color[:,:,2]) / np.maximum(1, color.sum(axis=2))
    centers = np.arange(17.1, 27, .2)
    measured = [np.median(chroma[(np.abs(distance-r)<.1) & (y<cy)]) for r in centers]
    peak = float(centers[np.argmax(measured)])
    return rgb,solar,focal,dict(red_fringe_deg=round(peak,1), center_xy=[cx,cy],
                                angle_deg=centers.round(2).tolist(), upper_sky_median_red_blue=measured)


def project_square(image,axis,focal,size=405):
    # Same angular scale in all panels, preserving the original display
    # values. Mask locations beyond the source photograph's observed field.
    y, x = np.indices((size,size))
    f_out = (size/2)/math.tan(math.radians(27))
    right = np.cross([0.,1.,0.],axis)
    right /= np.linalg.norm(right)
    up = np.cross(axis,right)
    rays = axis + ((x-(size-1)/2)/f_out)[:,:,None]*right + (((size-1)/2-y)/f_out)[:,:,None]*up
    h,w = image.shape[:2]
    coords = np.array([(h-1)/2 - focal*rays[:,:,1]/rays[:,:,2], (w-1)/2 + focal*rays[:,:,0]/rays[:,:,2]])
    return Image.fromarray(np.stack([map_coordinates(image[:,:,c], coords, order=1, mode='constant', cval=18)
                                     for c in range(3)], axis=2))


def simulated_pair(before,after,name):
    shot,_,center,focal,old = frame_data(before/name)
    newshot,info,xy,newf,new = frame_data(after/name)
    for key in ('camera','vFov','utcDate','utcHours','weather','exposure'):
        if shot[key]!=newshot[key]:raise ValueError(f'{name} camera/weather mismatch: {key}')
    if not np.allclose(xy,center) or focal!=newf or old.shape!=new.shape:
        raise ValueError(f'{name}: inconsistent geometry')
    panels=[]
    detail=None
    for directory in (before,after):
        with Image.open(directory/name/'frame-4/color.ppm') as image:
            panels.append(project_square(np.asarray(image),np.array([0.,0.,1.]),focal))
            if directory == after:
                # A 16° detail from the actual post-tonemap frame, centred on
                # the upper arc. Crop native pixels before resizing.
                region=2*focal*math.tan(math.radians(8))
                arc_y=center[1]-focal*math.tan(math.radians(22))
                detail=image.crop((round(center[0]-region/2),round(arc_y-region/2),
                                   round(center[0]+region/2),round(arc_y+region/2)))
                detail=detail.resize((405,405),Image.Resampling.LANCZOS)
    # Only part of the circle may intersect ice. Quantiles across azimuths
    # detect actual arcs and retain zero values from regions of clear sky.
    difference = new-old
    angles=np.arange(17.0,29.01,.05)
    rays=np.deg2rad(np.arange(0,360,.5))
    samples=np.stack([sample_ring(difference[:,:,i], center, focal, angles, rays) for i in range(3)],axis=-1)
    luma=samples@np.array([.2126,.7152,.0722])
    q90=np.percentile(samples,90,axis=0)
    bright=np.percentile(luma,90,axis=0)
    window=(angles>20)&(angles<25)
    def peak(series):
        if np.max(series[window])<=0:return None
        return round(float(angles[window][np.argmax(series[window])]),2)
    delta=difference@np.array([.2126,.7152,.0722],dtype=np.float32)
    return panels,detail,dict(device=info['device'],band_angular_step_deg=.05,
        q90_positive_luminance_peak_deg=peak(bright), q90_positive_rgb_peak_deg=[peak(q90[:,i]) for i in range(3)],
        q90_luminance_max=float(np.max(bright)), max_abs_hdr_change=float(np.max(np.abs(delta))),
        angle_deg=angles.round(2).tolist(), azimuth_q90_rgb_linear=q90.tolist(), azimuth_q90_luminance=bright.tolist())


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ('photo','before','after','output'): parser.add_argument(name,type=Path)
    args=parser.parse_args()
    args.output.mkdir(exist_ok=True,parents=True)
    rgb,axis,photo_focal,photo_stats=photographic_reference(args.photo)
    sun,sun_detail,sun_stats=simulated_pair(args.before,args.after,'sun-ice-upper')
    moon,_,moon_stats=simulated_pair(args.before,args.after,'moon-ice-upper')
    clear={}
    sparse={}
    for body in ('sun','moon'):
        _,_,stats=simulated_pair(args.before,args.after,f'{body}-ice-clear')
        clear[body]=stats['max_abs_hdr_change']
        _,_,sparse[body]=simulated_pair(args.before,args.after,f'{body}-ice')
    events=[(project_square(rgb,axis,photo_focal),'多特蒙德实拍 · Franz van Duns'),
            (sun[0],'台北 · 关闭冰晶折射晕'),(sun[1],'台北 · 开启冰晶折射晕'),
            (sun_detail,'台北日晕上弧 · 原曝光局部放大'),(moon[0],'台北近满月 · 关闭冰晶折射晕'),
            (moon[1],'台北近满月 · 开启冰晶折射晕')]
    board=Image.new('RGB',(1272,1034),(17,23,31));draw=ImageDraw.Draw(board)
    def write(x,y,s,size,fill='#e9eff5'):
        draw.text((x,y),s,font=ImageFont.truetype(FONT,size),fill=fill)
    write(20,10,'卷层云中的 22° 冰晶晕',31)
    write(20,58,'等角尺度 54° × 54°，左下为上弧放大。摄影未覆盖的方向以深灰显示。',18,'#bfd1df')
    for i,(image,label) in enumerate(events):
        x=20+(i%3)*414; y=107+(i//3)*455
        board.paste(image,(x,y));write(x,y+408,label,19)
    write(20,1008,'实拍资料 CC BY 4.0。台北同机位、同曝光、同云场，六幅保留画面原始色调。',16,'#bfd1df')
    board.save(args.output/'photo-vulkan-ice-halo.jpg',quality=94,subsampling=0)
    output=dict(photo=photo_stats, sun=sun_stats, moon=moon_stats,sparse_ice=sparse,
                cloud_free_max_abs_luminance_delta=clear)
    (args.output/'ice-halo-measurements.json').write_text(json.dumps(output,indent=2)+'\n')
    for name,stats in (('solar',sun_stats),('lunar',moon_stats)):
        print(name,stats['q90_positive_luminance_peak_deg'],stats['q90_positive_rgb_peak_deg'],
              stats['q90_luminance_max'])
    print('Photo red peak',photo_stats['red_fringe_deg'],'clear-air max delta',clear)


if __name__=='__main__':
    main()
