"""Render paired celestial appearances with the existing native Earth test program.

The thin-deck camera is the 70 s position on the Taipei daytime/night-time cloud
climb. Clear and humid shots preserve its observer and UTC. The angular-size
comparison tracks the selected body at the same nominal elevation on each date.
"""
import argparse
import hashlib
import json
import math
import os
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ARCHIVE = ROOT / 'build/native-visual-modules/scenes/taipei-80km-ocean.vxdraw'
EYE = (-16154.391662544, 1623.18, 1757.296943228)
# These constant directions only point the camera. The engine independently
# computes the ephemeris for all emitted lighting, disc size, and phase.
SEASON = {
    'jan-sun': ('sun', (2021, 1, 2), 7 + 4 / 60, (-.671091199, .406840503, .619772017)),
    'jul-sun': ('sun', (2021, 7, 5), 8 + 50 / 60, (-.882453919, .406570286, -.236591741)),
    'oct-moon': ('moon', (2020, 10, 31), 20 + 23 / 60, (-.913134933, .406042785, -.036247924)),
    # The UTC time is after the 26 May eclipse, on the setting side in Taipei.
    'may-moon': ('moon', (2021, 5, 26), 19 + 15 / 60, (-.674295127, .407334983, .615958035)),
}
CLIMB = {
    'sun': ('sun', (2026, 9, 25), 23.45 + 70 / 3600, (.899128974, .387428969, .203631669)),
    'moon': ('moon', (2026, 9, 26), 11.2 + 70 / 3600, (.904156566, .401696235, .145399451)),
}

PHASE_AND_HEIGHT = {
    'crescent': ('moon',(2026,3,22),11.55,(-.887225866,.409843713,-.211798012)),
    'quarter': ('moon',(2026,3,25),14.80,(-.853265524,.405636758,-.327714562)),
    'full': ('moon',(2026,4,2),12.40,(.825954795,.407040387,.390021533)),
    'low': ('sun',(2026,9,25),22+2/60,(.996876895,.060838692,.050349310)),
    'high': ('sun',(2026,9,26),1.40,(.574908733,.732043266,.365503252)),
}

def shots(supplement=False,ice=False):
    if ice:
        for body,utc,direction,exposure in [('sun',1.4,(.574908733,.732043266,.365503252),.64),
            ('moon',13.,(.624043822,.726381302,.287992090),7000.)]:
            for weather in ('ice-clear','ice','ice-upper'):
                yield f'{body}-{weather}',(body,(2026,9,26),utc,direction),62,exposure,weather
        return
    if supplement:
        for key, body in PHASE_AND_HEIGHT.items():
            yield key,body,3.5,12. if body[0]=='moon' else .28,'clear'
        return
    for key, body in SEASON.items():
        yield key, body, 3.5, .28 if body[0] == 'sun' else 12., 'clear'
    # A fixed easterly view at 08:00 Taipei time keeps seasonal motion in
    # the frame instead of tracking the light as the diameter shots do.
    for tag,date in [('jan-fixed',(2021,1,2)),('jul-fixed',(2021,7,5))]:
        yield tag, ('sun',date,0.0,None), 62, .64, 'clear'
    for name, body in CLIMB.items():
        for fov, lens in [(62, 'wide'), (8, 'aureole')]:
            for weather in ('clear', 'haze', 'edge'):
                yield f'{name}-{lens}-{weather}', body, fov, .64 if name == 'sun' else 7000., weather


def capture(args):
    root = args.output.resolve()
    root.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env.setdefault('QT_QPA_PLATFORM', 'offscreen')
    env['VSGRAYSIM_NATIVE_GPU_PASS_TIMINGS'] = '1'
    def sha(path):
        digest = hashlib.sha256()
        with path.open('rb') as source:
            for chunk in iter(lambda:source.read(1<<20),b''):
                digest.update(chunk)
        return digest.hexdigest()
    provenance={'binary_sha256':sha(args.executable),'scene_sha256':sha(args.scene)}
    for tag, body, fov, exposure, weather in shots(args.supplement,args.ice):
        if args.only and tag not in args.only:
            continue
        target = root / tag
        target.mkdir(exist_ok=True)
        name, date, utc, direction = body
        # In a wide view put some of the horizon below the tracked body. For
        # the two narrower lenses place the disc on the optical axis.
        if fov > 30 and not args.ice:
            az = math.radians(102) if direction is None else math.atan2(direction[0], -direction[2]) + math.radians(7)
            alt = math.radians(19) if direction is None else math.asin(direction[1]) - math.radians(12)
            direction = (math.sin(az)*math.cos(alt), math.sin(alt), -math.cos(az)*math.cos(alt))
        eye = (7000.,5750.,-6000.) if weather == 'ice-upper' else ((-500.,1623.,12000.) if args.ice else EYE)
        look = [axis + 4096*d for axis, d in zip(eye, direction)]
        camera = [*eye, *look]
        cam = target / 'observer.route'
        cam.write_text(' '.join(str(v) for v in [90, *camera])+'\n')
        # The comparison changes only the cloud forcing between clear and
        # cloud edge. Haze increases humidity and reduces visibility.
        cloudy = weather == 'edge'
        humidity = .66 if args.ice else (.94 if weather == 'haze' else .74)
        visibility = 5500 if weather == 'haze' else 36000
        cover = .92 if weather == 'ice-upper' or cloudy else (.76 if weather == 'ice' else 0)
        overcast = .11 if weather in ('ice','ice-upper') else (.78 if cloudy else 0)
        base,top = (6000,7600) if args.ice else (850,2700)
        wind_speed = 15 if weather == 'ice-upper' else 8
        forcing = [90, *date, utc, cover, 0, 0, humidity, wind_speed, 70,
                   visibility, base, top, 0, 0, 450, overcast, 0,
                   676.578686965854, 246.25450319448154]
        track = target / 'forcing.vweather'
        track.write_text('native-weather-track-v1\n'+' '.join(map(str,forcing))+'\n')
        command = [str(args.executable.resolve()), '--native-flight', str(target), '1920', '1080',
                   *map(str,camera), '--component', 'combined', '--fov', str(fov),
                   '--exposure', str(exposure), '--warmup', '3', '--readback', 'all',
                   '--route', str(cam), '--weather-track', str(track), str(args.scene.resolve())]
        with (target/'capture.log').open('w') as output:
            subprocess.run(command, env=env, stdout=output, stderr=subprocess.STDOUT, check=True)
        receipt = (target/'frame-4/frame.txt').read_text()
        if args.device and args.device not in receipt.splitlines()[0]:
            raise RuntimeError(f'{tag}: expected {args.device} in device receipt')
        (target/'shot.json').write_text(json.dumps({'name':tag,'body':name,'vFov':fov,'exposure':exposure,
            'weather':weather,'utcDate':date,'utcHours':utc,'camera':camera,'command':command,**provenance},indent=2))
        print(tag, flush=True)


if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output',type=Path)
    parser.add_argument('--executable',type=Path,default=ROOT/'build/lib/rendering/vsgraysim_native_view')
    parser.add_argument('--scene',type=Path,default=ARCHIVE)
    parser.add_argument('--device',help='required native Vulkan device substring')
    extra=parser.add_mutually_exclusive_group()
    extra.add_argument('--supplement',action='store_true',help='capture the lunar phases and solar elevations')
    extra.add_argument('--ice',action='store_true',help='centre the 62-degree lens on the light for the 22-degree ice halo')
    parser.add_argument('--only',nargs='+',choices=[s[0] for s in (*shots(),*shots(True),*shots(ice=True))])
    capture(parser.parse_args())
