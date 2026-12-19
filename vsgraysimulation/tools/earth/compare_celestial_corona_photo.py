"""Compare equal-angle display images. Preserve exposure and use the published photograph's scale."""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont
from scipy.ndimage import gaussian_filter1d


FOV = 8.0
FONT = '/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc'
WORKING_SIZE = 960


def read_image(path):
    with Image.open(path) as im:
        image = im.convert('RGB')
    width, height = image.size
    if width < height:
        raise ValueError(f'Expected landscape or square input: {path}')
    x = (width-height)//2
    crop = image.crop((x, 0, x+height, height))
    return crop, (width, height)


def rings(image):
    array = np.asarray(image.resize((WORKING_SIZE, WORKING_SIZE), Image.Resampling.BOX)) / 255.0
    yy, xx = np.indices(array.shape[:2])
    center = (WORKING_SIZE - 1) / 2
    luminance = array @ [.2126, .7152, .0722]
    central = np.hypot(xx-center, yy-center) <= 0.4 * WORKING_SIZE / FOV
    # Centroid of the bright, nearly neutral disc in a fixed aperture; use the
    # brightest portion of that aperture when the disc retains its markings.
    bright = central & (luminance >= .8) & (np.ptp(array,axis=2) < .045)
    if bright.sum() < 12:
        bright = central & (luminance >= np.quantile(luminance[central],.94))
    mx, my = np.mean(xx[bright]), np.mean(yy[bright])
    radius = np.degrees(np.arctan(2*np.tan(np.radians(FOV/2))*np.hypot(xx-mx, yy-my)/WORKING_SIZE))
    stats = []
    for lo in np.arange(.25, 3.75, .025):
        rgb = np.median(array[(radius >= lo) & (radius < lo+.025)], axis=0)
        stats.append([round(float(lo+.0125),4), *(float(v) for v in rgb), float((rgb[0]-rgb[2])/max(rgb.sum(),1e-6))])
    bands = np.asarray(stats)
    # Use a 0.05 degree Gaussian to reduce quantization plateaus. Compare
    # both sides of the crest, including the inner aureole and outer sky.
    signal = gaussian_filter1d(bands[:,4], 2)
    k = int(np.argmax(np.where((bands[:,0]>.5)&(bands[:,0]<3.4),signal,-np.inf)))
    core = float(np.median(signal[(bands[:,0]>=.37)&(bands[:,0]<=.55)]))
    outskirts = float(np.median(signal[(bands[:,0]>=3.0)&(bands[:,0]<=3.6)]))
    peak = None
    if signal[k]>.015 and signal[k]-max(core,outskirts)>.02:
        peak=round(float(bands[k,0]),2)
    return {'center_xy_960':[round(float(mx),2),round(float(my),2)],'positive_red_fringe_peak_degrees':peak,
            'crest_red_blue':float(signal[k]),'inner_red_blue':core,'outer_red_blue':outskirts,
            'radial_medians':stats}


def render(photo,before,after,output):
    output.mkdir(parents=True, exist_ok=True)
    inputs={'photograph':photo,'before':before,'after':after}
    width=450; pad=22; pitch=width+12
    board=Image.new('RGB',(2*pad+3*pitch-12,width+174),(17,23,31)); draw=ImageDraw.Draw(board)
    def label(x,y,text,size=19,fill='#eef4f9'):
        draw.text((x,y),text,font=ImageFont.truetype(FONT,size),fill=fill,stroke_width=0)
    label(pad,12,'薄云月华实拍与台北引擎画面',30)
    label(pad,59,'各画面竖直视场约 8°，中央裁为等角尺度方图。',18,'#bbcad6')
    records={}
    labels=['实拍 · Bautsch','台北 · 修改前','台北 · 修改后']
    for n,(key,p) in enumerate(inputs.items()):
        crop,size=read_image(p);record=rings(crop);records[key]={'file':p.name,'original_pixels':size,**record}
        x=pad+n*pitch;y=104
        board.paste(crop.resize((width,width),Image.Resampling.LANCZOS),(x,y))
        label(x,y+width+8,labels[n],22)
        peak=record['positive_red_fringe_peak_degrees']
        caption='暖色峰约 %.1f°，红蓝指数 %+.3f'%(peak,record['crest_red_blue']) if peak else '未检出独立暖色峰'
        label(x,y+width+41,caption,17,'#cad9e4')
        scale=round(width*np.tan(np.radians(1))/(2*np.tan(np.radians(FOV/2))))
        pos=x+width-75;draw.line((pos,y+width+22,pos+scale,y+width+22),fill='#e9f0f7',width=2)
        label(pos,y+width+29,'1°',15,'#bdcdd9')
    board.save(output/'photo-vulkan-moon.jpg',quality=94,subsampling=0)
    result={'camera_vertical_fov_degrees':FOV,'metric':'Annular median display-encoded RGB, signed red-blue chromaticity (R−B)/(R+G+B). No per-image tonal remapping. The source FOV is approximate.', 'columns':['angular_radius_deg','R','G','B','signed_red_blue'],'inputs':records}
    (output/'photo-ring-measurements.json').write_text(json.dumps(result,ensure_ascii=False,indent=2)+'\n')
    return {k:r['positive_red_fringe_peak_degrees'] for k,r in records.items()}


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    for k in ['photo','before','after','output']:
        parser.add_argument(k,type=Path)
    print(render(**vars(parser.parse_args())))
