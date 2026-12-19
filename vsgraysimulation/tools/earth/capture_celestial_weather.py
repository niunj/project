"""Compare Sun/Moon visibility through six types of weather with the Taipei Earth test."""
import argparse
import hashlib
import json
import math
import os
import subprocess
from dataclasses import asdict, dataclass, replace
from pathlib import Path

import numpy as np

from analyze_celestial_capture import frame_data, make_plate
from capture_celestial_appearance import ARCHIVE, CLIMB, EYE, ROOT


@dataclass(frozen=True)
class Weather:
    label: str
    cover: float
    overcast: float
    visibility: float
    humidity: float
    base: float
    top: float
    rain: float = 0
    snow: float = 0
    wetness: float = 0
    snow_cover: float = 0


PRESETS = {
    'clear': Weather('晴空', 0, 0, 36000, .48, 2400, 3600),
    'haze': Weather('霾', 0, 0, 5500, .84, 2400, 3600),
    'thin-cloud': Weather('云顶薄边', .92, .78, 36000, .74, 850, 2700),
    'overcast': Weather('阴天', .96, .97, 18000, .84, 2150, 4300),
    'rain': Weather('降雨', .97, .98, 5800, .94, 2070, 5400, rain=12, wetness=.75),
    'snow': Weather('降雪（设定）', .97, .99, 2800, .95, 2070, 4400, snow=3.6, snow_cover=.55),
}
LENSES = {'wide': (54., 101., 11.), 'detail': (8., 101., 23.2)}
BODIES = {'sun': ('太阳', .64), 'moon': ('月亮', 7000.)}
ALTITUDES = (EYE[1], 3200., 5200.)


def file_digest(path):
    digest=hashlib.sha256()
    with path.open('rb') as source:
        for chunk in iter(lambda:source.read(1<<20),b''):
            digest.update(chunk)
    return digest.hexdigest()


def capture_setups(altitudes):
    if altitudes:
        for height in ALTITUDES:
            weather = ('matched-open',) if height==ALTITUDES[0] else ('matched-open','overcast')
            yield 'detail', (EYE[0],height,EYE[2]), ('moon',), weather, f'-{height:.0f}m'
    else:
        for lens in LENSES:
            yield lens, EYE, BODIES, PRESETS, ''


def capture(args):
    env = {**os.environ, 'QT_QPA_PLATFORM': 'offscreen', 'VSGRAYSIM_NATIVE_GPU_PASS_TIMINGS': '1'}
    checksums = {'binary_sha256': file_digest(args.executable), 'scene_sha256': file_digest(args.scene)}
    for lens, eye, bodies, weather_list, suffix in capture_setups(args.altitudes):
        fov, azimuth, altitude = LENSES[lens]
        az, el = map(math.radians, (azimuth, altitude))
        direction = (math.sin(az)*math.cos(el), math.sin(el), -math.cos(az)*math.cos(el))
        camera = [*eye, *(a+4096*b for a, b in zip(eye, direction))]
        for body in bodies:
            _, exposure = BODIES[body]
            _, date, utc, _ = CLIMB[body]
            for weather in weather_list:
                if weather=='matched-open':
                    preset=replace(PRESETS['overcast'],label='同空气无云',cover=0.,overcast=0.)
                else:
                    preset=PRESETS[weather]
                tag = f'{body}-{lens}-{weather}{suffix}'
                if args.only and tag not in args.only:
                    continue
                out = (args.output/tag).resolve()
                out.mkdir(exist_ok=True, parents=True)
                route, track = out/'observer.route', out/'forcing.vweather'
                route.write_text(' '.join(map(str, [90, *camera]))+'\n')
                forcing = [90, *date, utc, preset.cover, preset.rain, preset.snow,
                           preset.humidity, 8, 70, preset.visibility, preset.base, preset.top,
                           preset.wetness, preset.snow_cover, 450, preset.overcast, 0,
                           676.578686965854, 246.25450319448154]
                track.write_text('native-weather-track-v1\n'+' '.join(map(str, forcing))+'\n')
                command = [str(args.executable.resolve()), '--native-flight', str(out), '1920', '1080',
                           *map(str, camera), '--component', 'combined', '--fov', str(fov), '--exposure',
                           str(exposure), '--warmup', '3', '--readback', 'all' if lens=='detail' else 'display',
                           '--route', str(route), '--weather-track', str(track), str(args.scene.resolve())]
                with (out/'capture.log').open('w') as log:
                    subprocess.run(command, check=True, env=env, stdout=log, stderr=subprocess.STDOUT)
                receipt = (out/'frame-4/frame.txt').read_text()
                if args.device not in receipt.splitlines()[0]:
                    raise RuntimeError(f'{tag}: expected device {args.device!r}')
                shot = {'name': tag, 'body': body, 'weather': asdict(preset), 'vFov': fov,
                        'camera': camera, 'utcDate': date, 'utcHours': utc, 'exposure': exposure,
                        'command': command, **checksums}
                (out/'shot.json').write_text(json.dumps(shot, indent=2, ensure_ascii=False)+'\n')
                print(tag, flush=True)


def measure(directory):
    shot, receipt, centre, focal, rgb = frame_data(directory)
    width, height = map(int, receipt['size'].split())
    # Use actual camera rays at each pixel. Both bodies are slightly off axis,
    # and both share the same camera even though their directions differ.
    clip = np.fromstring(receipt['clip'], sep=' ').reshape(4,4).T
    extent = math.ceil(focal * math.tan(math.radians(1.1)))
    x, y = np.meshgrid(np.arange(round(centre[0])-extent, round(centre[0])+extent+1),
                       np.arange(round(centre[1])-extent, round(centre[1])+extent+1))
    if x.min()<0 or x.max()>=width or y.min()<0 or y.max()>=height:
        raise ValueError(f'Off-frame photometry aperture: {directory}')
    ndc = np.stack((2*(x+.5)/width-1, 2*(y+.5)/height-1, np.ones_like(x)), axis=-1)
    rays = ndc @ np.linalg.inv(clip[[0,1,3],:3]).T
    rays /= np.linalg.norm(rays, axis=-1, keepdims=True)
    axis = np.fromstring(receipt[shot['body']], sep=' ')
    distance = np.degrees(np.arccos(np.clip(rays @ (axis/np.linalg.norm(axis)), -1, 1)))
    patch = rgb[y,x]
    ypatch = patch @ np.array([.2126,.7152,.0722])
    core, annulus = distance<.11, (.50<distance)&(distance<.70)
    core_y, sky_y = (float(np.median(ypatch[m])) for m in (core,annulus))
    # Measure the limb separately. A broad forward-scattering maximum can
    # raise the core/sky ratio without leaving any visible disc outline.
    disc_radius=math.degrees(float(receipt[shot['body']+'-angular-radius']))
    inner_limb=(distance>.88*disc_radius)&(distance<.94*disc_radius)
    outer_limb=(distance>1.12*disc_radius)&(distance<1.18*disc_radius)
    rim_y, surrounding_y=(float(np.median(ypatch[m])) for m in (inner_limb,outer_limb))
    return {**{key: receipt[key] for key in ('device','utc','clip','size','exposure','sun','moon',
                    'moon-phase','visibility-m','cloud-base-m','cloud-top-m','rain-mm-hour','snow-mm-hour')},
            **{key:shot[key] for key in ('binary_sha256','scene_sha256','weather')},
            'projected_centre_px': centre.tolist(), 'core_linear_Y': core_y,
            'annulus_linear_Y': sky_y, 'core_to_annulus': core_y/sky_y,
            'inner_to_outer_limb': rim_y/surrounding_y, 'disc_radius_deg': disc_radius,
            'core_linear_RGB': np.median(patch[core],axis=0).tolist(),
            'core_px':int(core.sum()), 'annulus_px':int(annulus.sum())}


def report(args):
    src = {'before':args.before, 'after':args.after}
    out = args.output
    out.mkdir(exist_ok=True,parents=True)
    rows = {}
    for version, root in src.items():
        rows[version] = {body: {weather: measure(root/f'{body}-detail-{weather}') for weather in PRESETS}
                         for body in BODIES}
    for body in BODIES:
        reference = rows['after'][body]['clear']
        for weather in PRESETS:
            for version in src:
                sample = rows[version][body][weather]
                for key in ('utc','clip','size','exposure','scene_sha256','device'):
                    if sample[key]!=reference[key]:raise ValueError(f'{body} photometry {key} mismatch')
    (out/'weather-readings.json').write_text(json.dumps(rows,indent=2,ensure_ascii=False,allow_nan=False)+'\n')
    for body,(label,_) in BODIES.items():
        tiles=[]
        for weather,preset in PRESETS.items():
            path=args.after/f'{body}-wide-{weather}'/'frame-4/color.ppm'
            tiles.append((path,preset.label,None))
        make_plate(out/f'{body}-weather.jpg',f'台北 · {label} · 同机位、同时间、同曝光 · 54° 视场',
                   [tiles[:3],tiles[3:]],3,(480,270))

    # Use a shared crop, preserving the off-axis location of the body and
    # all display values in each captured exposure.
    for body,(label,_) in BODIES.items():
        detail = []
        for v,vlabel in [('before','修改前'),('after','修改后')]:
            cells=[]
            for weather,preset in PRESETS.items():
                row=rows[v][body][weather]
                path=src[v]/f'{body}-detail-{weather}'/'frame-4/color.ppm'
                centre=tuple(round(c) for c in row['projected_centre_px'])
                cells.append((path,f'{vlabel} · {preset.label}',centre))
            detail.extend([cells[:3],cells[3:]])
        make_plate(out/f'{body}-weather-detail.jpg',f'台北 · {label}近景 · 8° 视场 · 原像素裁切',detail,3,(400,210))
    altitude_rows = report_altitudes(args.after, out)
    write_report(out, rows, altitude_rows)
    print('body weather before-core/sky after-core/sky')
    for body in BODIES:
        for weather in PRESETS:
            print(body,weather,*(round(rows[v][body][weather]['core_to_annulus'],3) for v in src))


def report_altitudes(root, out):
    rows, plate = {}, {'clear': [], 'overcast': []}
    for height in ALTITUDES:
        pair = {}
        for weather in plate:
            tag = 'matched-open' if weather=='clear' else weather
            suffix = '' if weather=='overcast' and height==ALTITUDES[0] else f'-{height:.0f}m'
            source = root/f'moon-detail-{tag}{suffix}'
            row = measure(source)
            pair[weather] = row
            centre = tuple(round(c) for c in row['projected_centre_px'])
            label = '晴空' if weather=='clear' else '闭合云层'
            plate[weather].append((source/'frame-4/color.ppm',f'{height:.0f} m · {label}',centre))
        for key in ('clip','utc','exposure','device','scene_sha256','binary_sha256','visibility-m','cloud-base-m','cloud-top-m'):
            if pair['clear'][key]!=pair['overcast'][key]:raise ValueError(f'Mismatched altitude control: {key}')
        clear, cloud = pair['clear'], pair['overcast']
        pair['cloud_disc_excess_relative_to_clear'] = ((cloud['core_linear_Y']-cloud['annulus_linear_Y']) /
                                                      (clear['core_linear_Y']-clear['annulus_linear_Y']))
        rows[f'{height:.0f}'] = pair
    make_plate(out/'moon-altitude.jpg','台北近满月 · 同一 UTC、镜头、曝光 · 云底 2150 m，云顶 4300 m',
               list(plate.values()),3,(420,240))
    (out/'moon-altitude-measurements.json').write_text(json.dumps(rows,indent=2,ensure_ascii=False,allow_nan=False)+'\n')
    return rows


def write_report(out, rows, altitude_rows):
    lines = [
        '# 台北 · 六种天气下的太阳与月亮', '',
        '两组观察均位于松山起飞穿云航线的同一处，局部坐标东 −16154.39 m、上 1623.18 m、南 1757.30 m。'
        '日间为台北当地 2026-09-26 07:28:10，夜间为当天 19:13:10。夜间接近满月。'
        '常规镜头朝 101°、仰 11°，垂直视场 54°。日间曝光 0.64，夜间曝光 7000，各自跨天气、版本固定。'
        '夜景曝光用于观察微弱云光，晴空中明亮月面会在显示图里过曝；下列测量均取曝光之前的浮点原图。'
        '三维地形使用台北 80 km 新数据，天气均为受控设定。降雪专用于检查雪幕遮光，未使用台北当时的降雪观测。', '',
        '[日间常规视场](sun-weather.jpg) · [夜间常规视场](moon-weather.jpg) · '
        '[太阳修改前后特写](sun-weather-detail.jpg) · [月亮修改前后特写](moon-weather-detail.jpg)', '',
        '## 盘缘对比', '',
        '8° 镜头仍使用同一观察位置与曝光，朝 101°、仰 23.2°。'
        '每个像素通过实际相机投影还原视线，按与太阳或月亮方向的夹角取样。'
        '下表取视半径 88–94% 的内环与 112–118% 的外环，给出两圈线性 HDR 亮度中位数之比。'
        '接近 1 表示盘缘与周围云层难以区分。宽广的云底亮斑可能在盘缘消失后依旧可见。'
        '完整数据另附盘心 0.11° 内与半径 0.50–0.70° 环带的亮度、RGB 及相机记录。[逐帧测量](weather-readings.json)', '',
        '| 天气 | 能见度 km | 云底／云顶 m | 太阳旧版 → 新版 | 月亮旧版 → 新版 |',
        '| --- | ---: | ---: | ---: | ---: |',
    ]
    for key, preset in PRESETS.items():
        contrast = []
        for body in BODIES:
            contrast.append(' → '.join(f"{rows[v][body][key]['inner_to_outer_limb']:,.3f}" for v in ('before','after')))
        deck = '—' if not preset.cover else f'{preset.base:.0f}／{preset.top:.0f}'
        lines.append(f'| {preset.label} | {preset.visibility/1000:g} | {deck} | {contrast[0]} | {contrast[1]} |')
    lines.extend(['', '## 同一月亮在云下、云中和云上', '',
                  '只沿同一地点的竖直方向移动相机，保持仰角、焦距、曝光、UTC 和云场相同。'
                  '每个高度另拍一帧晴空，保留同样的空气湿度、18 km 能见度、风和云层高度参数，仅将云量和阴天覆盖设零，作为同海拔分母。'
                  '表中相对信号为（闭合云盘心 − 周围云天）／（晴空盘心 − 周围晴空），'
                  '包括视线上成片云和局部体积云的影响，强散射时局部背景也会影响估计。'
                  '[三高度对照](moon-altitude.jpg) · [线性 HDR 数据](moon-altitude-measurements.json)', '',
                  '| 高度 | 云层位置 | 相对同海拔晴空的盘心净信号 |',
                  '| ---: | --- | ---: |'])
    for (height, data), location in zip(altitude_rows.items(), ('云下','云内','云顶上方')):
        lines.append(f"| {height} m | {location} | {100*data['cloud_disc_excess_relative_to_clear']:.3f}% |")
    lines.extend(['', '降雨量为 12 mm/h，降雪输入为 3.6 mm/h，六组水平风速均为 8 m/s。'
                  '薄云镜头取自原航线实际穿过的一片云边。阴、雨、雪均从云底下方观察。', '',
                  '## 复现', '',
                  '在仓库根目录执行。需要已构建的两个地球测试程序、原场景归档、独显、NumPy、SciPy、Pillow 和 Noto Sans CJK 字体。', '',
                  '```sh',
                  'python3 tools/earth/capture_celestial_weather.py capture build/celestial-season-weather/weather-before --executable build/celestial-season-weather/earth-before',
                  'python3 tools/earth/capture_celestial_weather.py capture build/celestial-season-weather/weather-after',
                  'python3 tools/earth/capture_celestial_weather.py capture build/celestial-season-weather/weather-after --altitudes',
                  'python3 tools/earth/capture_celestial_weather.py report build/celestial-season-weather/weather-before build/celestial-season-weather/weather-after docs/media/native-scene-quality/celestial-season-weather',
                  '```', ''])
    (out/'weather.md').write_text('\n'.join(lines))


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    operations=parser.add_subparsers(dest='operation',required=True)
    photo=operations.add_parser('capture')
    photo.add_argument('output',type=Path)
    photo.add_argument('--executable',type=Path,default=ROOT/'build/lib/rendering/vsgraysim_native_view')
    photo.add_argument('--scene',type=Path,default=ARCHIVE)
    photo.add_argument('--device',default='RTX 4060')
    photo.add_argument('--only',nargs='+')
    photo.add_argument('--altitudes',action='store_true',help='add in-cloud and above-cloud Moon controls at the same UTC')
    review=operations.add_parser('report')
    for name in ('before','after','output'):review.add_argument(name,type=Path)
    args=parser.parse_args()
    (capture if args.operation=='capture' else report)(args)
