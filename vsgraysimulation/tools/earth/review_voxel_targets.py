#!/usr/bin/env python3
"""Render local target exteriors and sections against the same Kaikoura archive."""
import argparse
import json
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]
REGION = ROOT / 'models/Terrain/Regions/kaikoura/semantic'
MODELS = ROOT / 'models'
# Local test placements, not surveyed objects. Mesh filling is only an
# occupancy approximation, not a reconstruction of manufactured components.
SHOTS = {
    'car': ('Mercedes-AMG-G63/mercedes-amg-g63.glb', [-174, 4.84, 150],
            [4.1, 2.75, 5.2], [0, 1.1, 0], 1,
            dict(units_to_metres=99.6212198196, voxel_size_m=0.024559380595649348, fill_interior=False)),
    'air': ('F-16/F-16.obj', [-130, 105, -80], [12, 6, 15], [0, 0, 0], 4,
            dict(max_dimension=128, display_glass_map=dict(path=str(MODELS/'F-16/F-16.mcm'),
                 material_id=2069, transmission=0.88, roughness=0.16))),
    'building': ('Bunker/Bunker.obj', [-490, 71.54, 444], [10, 5, 12], [0, 1.5, 0], 1,
                 dict(max_dimension=192)),
    'ship': ('CG-57/RadarRig/hull.obj', [60, 0, -270], [162, 66, 126], [0, 10, 0], 2,
             dict(max_dimension=512)),
}


# Local bounds of source detail, not inferred cabins or extra solid material.
DETAIL_REGIONS = {
    'car': dict(min_m=[-.86, .72, .29], max_m=[.86, 1.54, 1.18], subdivision=4),
    'air': dict(min_m=[-.7, .1, 2.2], max_m=[.7, 1.3, 5.25], subdivision=8),
    'ship': dict(min_m=[-9., 11., 20.], max_m=[9., 20., 32.], subdivision=4),
}

# Three disjoint partitions of the same cabin bounds. Each factor is
# relative to the physical pitch, not relative to the 2x exterior.
CAR_CONTROL_REGIONS = [
    dict(min_m=[-.86, .72, .29], max_m=[-.055, 1.54, .72], subdivision=8),
    dict(min_m=[-.86, .72, .72], max_m=[-.055, 1.54, 1.18], subdivision=4),
    dict(min_m=[-.055, .72, .29], max_m=[.86, 1.54, 1.18], subdivision=4),
]

# Example fixtures, not measured OEM lighting. Positions are in model-local
# metres and intensities use the renderer's linear RGB convention.
LIGHTS = {
    'car': [(-.15, 1.68, .34, 1.35, 1., .76, .16, 2.6),
            (-.36, .94, .41, .17, .125, .066, .12, 1.2),
            (-.08, 1.65, -.72, 1.15, .88, .67, .11, 2.15)],
    'building': [(-.6, 2.28, -1.38, 9., 6.3, 4.2, .18, 5.5)],
}
INTERIORS = {
    'car': [('dash', '仪表台', (.15, 1.48, -.32), (-.37, 1.08, 1.3), 77),
            ('seats', '前后排座椅', (.02, 1.61, .93), (-.21, 1.13, -.47), 79)],
    'building': [('hall', '掩体内部', (.72, 1.47, .58), (-.36, 1.41, -2.8), 81)],
}


def fixtures(name):
    return [dict(object=name, position_m=b[:3], intensity_linear_rgb=b[3:6],
                 radius_m=b[6], range_m=b[7]) for b in LIGHTS.get(name, [])]


def review_interiors(args, folder, name, plan):
    position=SHOTS[name][1]
    def located(offset):
        return [a+b for a,b in zip(position,offset)]
    views=[dict(name=label,eye_m=located(eye),target_m=located(aim),fov_y=fov)
           for _,label,eye,aim,fov in INTERIORS[name]]
    archive=name
    if name=='car' and args.fine_car:
        archive='car-controls' if args.fine_controls else 'car-detail'
    interior=dict(plan, object_overlay=archive+'.vxdraw', viewpoints=views+plan['viewpoints'],
                  lights_on=True, solid_budget_mib=384)
    # The interior cameras look into the uncut asset. Do not offer thickness
    # measurements on a visually subdivided skin.
    interior.pop('inspection')
    (folder/f'{name}.interior.roam.json').write_text(json.dumps(interior,ensure_ascii=False,indent=2)+'\n')
    if args.only_bake or args.plans_only:
        return
    for (key,*_),camera in zip(INTERIORS[name],views):
        for enabled in (False,True):
            out=folder/args.label/key/('lit' if enabled else 'off')
            out.mkdir(exist_ok=True,parents=True)
            command=[args.view or args.build/'lib/rendering/vsgraysim_native_view',out,
                     args.height*16//9,args.height,*camera['eye_m'],*camera['target_m'],
                     '--fov',camera['fov_y'],'--readback','display','--warmup',3,'--exposure',1,
                     '--utc-date',2026,12,8,'--utc-hour',0,'--weather','clear',
                     '--terrain-imagery-tiers',plan['terrain_imagery_tiers'],'--solid-budget-mib',384,
                     '--object-overlay',folder/(archive+'.vxdraw')]
            if args.render_scale<1:
                command+=['--render-scale',args.render_scale]
            if enabled:
                for bulb in LIGHTS[name]:
                    command+=['--object-light',name,*bulb]
            command.append(plan['voxel'])
            subprocess.run(list(map(str,command)),env=dict(os.environ,VSGRAYSIM_SYNC_IMAGERY='1'),check=True)
            info=(out/'frame-4/frame.txt').read_text().splitlines()
            count=len(LIGHTS[name]) if enabled else 0
            if 'solid-surface-fallback-objects 0' not in info or f'point-lights {count}' not in info:
                raise RuntimeError(f'{key}: light or voxel residency check failed')
            print(key, 'on' if enabled else 'off', *(v for v in info if v.startswith('device ')),flush=True)


def bake(folder, name, exporter):
    asset, position, _, _, subdivision, options = SHOTS[name]
    base = json.loads((REGION/'detail.vscene.json').read_text())
    scene = {k: base[k] for k in ('format', 'fixed_step_seconds', 'geo_anchor', 'utc_origin')}
    source = dict(type='mesh', path=str(MODELS/asset), up_axis='y', surface_detail='source_clipped',
                  fill_interior=True, import_workers=4)
    source.update(options)
    scene['objects'] = [dict(id=name, role='target', position_m=position,
                             native_voxel_surface=True, visual_surface_texels=True, visual_surface_fine_texels=True,
                             visual_voxel_subdivision=subdivision, physics=dict(motion='prescribed'), source=source)]
    if subdivision > 1 and name in DETAIL_REGIONS:
        scene['objects'][0]['visual_detail_region'] = DETAIL_REGIONS[name]
    config = folder/f'{name}.vscene.json'
    config.write_text(json.dumps(scene, indent=2)+'\n')
    subprocess.run([exporter, 'scene', config, folder/f'{name}.vxdraw'], check=True)
    if subdivision > 1:
        subprocess.run([exporter, 'scene-section', config, folder/f'{name}-physical.vxdraw', name], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path)
    parser.add_argument('--build', type=Path, default=ROOT/'build/no-vsg-product')
    parser.add_argument('--view', type=Path)
    parser.add_argument('--label', default='after')
    parser.add_argument('--targets', nargs='+', choices=list(SHOTS), default=list(SHOTS))
    parser.add_argument('--interiors',action='store_true',help='capture uncut interior views with lamps off/on')
    parser.add_argument('--fine-car',action='store_true',help='refine the cabin skin 2x and controls 4x without changing physical occupancy')
    parser.add_argument('--fine-controls',action='store_true',
                        help='G 63 interior with 2x body, 4x dash and 8x driver region')
    parser.add_argument('--bake', action='store_true')
    parser.add_argument('--only-bake', action='store_true')
    parser.add_argument('--plans-only', action='store_true')
    parser.add_argument('--modes', nargs='+', choices=['outer','cut','grid'], default=['outer','cut','grid'])
    parser.add_argument('--height', type=int, default=720)
    parser.add_argument('--render-scale',type=float,default=1.,
                        help='internal resolution ratio for display captures (0.5..1). Sections remain native')
    args = parser.parse_args()
    if args.fine_controls:
        if not args.interiors or 'car' not in args.targets:
            parser.error('--fine-controls requires --interiors and the car target')
        args.fine_car=True
    if not .5 <= args.render_scale <= 1:
        parser.error('--render-scale must be between 0.5 and 1')
    folder = args.folder.resolve()
    folder.mkdir(exist_ok=True, parents=True)
    roam = json.loads((REGION/'roam.json').read_text())
    for name in args.targets:
        if args.bake or args.only_bake:
            bake(folder, name, args.build/'vsgraysim_native_export')
        _, position, offset, aim, _, _ = SHOTS[name]
        eye = [p+x for p,x in zip(position,offset)]
        target = [p+x for p,x in zip(position,aim)]
        # The inspection window always uses the physical archive, including
        # when C toggles back to the exterior. Beauty shots may refine the skin.
        physical = name+'-physical' if SHOTS[name][4]>1 else name
        plan = dict(title='凯库拉 · '+name, voxel=str(REGION/roam['voxel']),
                    terrain_imagery_tiers=str(REGION/roam['terrain_imagery_tiers']),
                    object_overlay=physical+'.vxdraw', utc=roam['utc'], weather='clear', exposure=1,
                    inspection=dict(object=name, axis=0, position=.5, reverse=True, occupancy=True, enabled=True),
                    viewpoints=[dict(name='剖面检查',eye_m=eye,target_m=target,fov_y=39)])
        plan.update(point_lights=fixtures(name),lights_on=False)
        (folder/f'{name}.roam.json').write_text(json.dumps(plan,ensure_ascii=False,indent=2)+'\n')
        if args.interiors:
            if name in INTERIORS:
                if args.fine_car and name=='car' and (args.bake or args.only_bake):
                    data=json.loads((folder/'car.vscene.json').read_text())
                    data['objects'][0]['visual_voxel_subdivision']=2
                    # Source model coordinates. The neutral pose has +Z forward.
                    if args.fine_controls:
                        data['objects'][0]['visual_detail_regions']=CAR_CONTROL_REGIONS
                    else:
                        data['objects'][0]['visual_detail_region']=DETAIL_REGIONS[name]
                    stem='car-controls' if args.fine_controls else 'car-detail'
                    config=folder/f'{stem}.vscene.json'
                    config.write_text(json.dumps(data,indent=2)+'\n')
                    subprocess.run([args.build/'vsgraysim_native_export','scene',config,folder/f'{stem}.vxdraw'],check=True)
                review_interiors(args,folder,name,plan)
            continue
        if args.only_bake or args.plans_only:
            continue
        for mode in args.modes:
            archive = physical if mode!='outer' else name
            output = folder/args.label/name/mode
            output.mkdir(parents=True, exist_ok=True)
            command = [args.view or args.build/'lib/rendering/vsgraysim_native_view',output,
                       args.height*16//9,args.height,*eye,*target,'--fov',39,'--readback','display',
                       '--warmup',3,'--exposure',1,'--utc-date',2026,12,8,'--utc-hour',0,
                       '--weather','clear','--terrain-imagery-tiers',REGION/roam['terrain_imagery_tiers'],
                       '--solid-budget-mib',384,'--object-overlay',folder/f'{archive}.vxdraw']
            if mode=='outer' and args.render_scale<1:
                command+=['--render-scale',args.render_scale]
            if mode!='outer':
                command += ['--section', name,0,.50,'--section-reverse']
            if mode=='grid':
                command.append('--section-occupancy')
            command.append(REGION/roam['voxel'])
            subprocess.run(list(map(str,command)),env=dict(os.environ,VSGRAYSIM_SYNC_IMAGERY='1'),check=True)
            info = (output/'frame-4/frame.txt').read_text().splitlines()
            if 'solid-surface-fallback-objects 0' not in info:
                raise RuntimeError(f'{name} {mode}: surface fallback detected')
            if mode=='grid' and 'section-occupancy 1' not in info:
                raise RuntimeError(f'{name}: physical cut missing')
            print(name,mode,*(v for v in info if v.startswith(('device ','section-'))),flush=True)


if __name__ == '__main__':
    main()
