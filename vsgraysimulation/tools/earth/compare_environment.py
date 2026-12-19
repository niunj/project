"""Check a matched environment pair and assemble ungraded Vulkan frame sheets."""
from pathlib import Path
import json
import subprocess
import sys


GROUPS = {
    'coast': [('coast','正午海岸'),('sunset','海岸日落'),('shafts','低角度逆光'),('valley','山谷晨雾')],
    'clouds': [('under','云底'),('fringe','云冠边缘'),('inside','厚云内部'),('above','云层上方')],
    'altitude': [('gap','云隙'),('high','30 km 俯视'),('limb','400 km 地球边缘')],
    'weather': [('rain','降雨'),('moon','新月附近'),('moonlit','满月附近')],
}


def brightness(path):
    # Encoded display levels only. This is not HDR irradiance or cloud cover.
    from PIL import Image
    import numpy as np
    with Image.open(path) as im:
        rgb=np.asarray(im.convert('RGB'),dtype=np.float32)
    y=rgb@np.array([.2126,.7152,.0722],dtype=np.float32)
    # Central half excludes black space on the upper edge of the nadir shot.
    h,w=y.shape
    roi=y[h//4:3*h//4,w//4:3*w//4]
    lo,med,hi=np.percentile(roi,[10,50,90])
    return dict(width=w,height=h,median=round(float(med),2),
                p90_p10=round(float(hi-lo),2),
                above_210_pct=round(float(100*np.mean(roi>=210)),3))


def wet_street_stats(folder):
    # Count local bright outliers on the same road patch, not highlights
    # over the entire image. Includes legitimate edges and glints too.
    from PIL import Image
    import numpy as np
    with Image.open(folder/'wet_street.png') as image:
        patch=np.asarray(image.convert('RGB'),dtype=np.float32)[427:560,156:820]
    luma=patch@np.array([.2126,.7152,.0722])
    median=np.median(np.lib.stride_tricks.sliding_window_view(luma,(3,3)),axis=(-1,-2))
    return dict(outliers_above_40=int((luma[1:-1,1:-1]-median>40).sum()),
                mean_luma=float(luma.mean()),spatial_std=float(luma.std()))


def surface_details(before, after, destination, font):
    """Unscaled crops for edges and shadows lost in a reduced overview."""
    areas = [('street','建筑墙脚',0,255), ('wet_street','雨后铺装',140,351),
             ('grove','透光枝叶',340,0), ('floor','树根与林下',248,60)]
    inputs,filters,stack=[],[],[]
    for row,(key,title,x,y) in enumerate(areas):
        for side,(folder,label) in enumerate(((before,'修改前'),(after,'修改后'))):
            i=2*row+side
            inputs+=['-i',str(folder/(key+'.png'))]
            filters.append(f'[{i}:v]crop=640:252:{x}:{y}:exact=1,pad=646:290:3:35:0x101b26,'
                           f"drawtext=fontfile='{font}':text='{title}   /   {label}':"
                           f'fontcolor=0xe2f1f9:fontsize=18:x=12:y=7[im{i}]')
            stack.append(f'[im{i}]')
    filters.append(''.join(stack)+'xstack=inputs=8:layout='+
                   '|'.join(f'{(j%2)*646}_{(j//2)*290}' for j in range(len(stack))))
    subprocess.run(['ffmpeg','-loglevel','error','-y',*inputs,'-filter_complex',';'.join(filters),
                    '-frames:v','1',str(destination/'details.png')],check=True)


def compare(before, after, destination):
    destination.mkdir(parents=True, exist_ok=True)
    samples = [json.loads((folder/'capture.json').read_text()) for folder in (before, after)]
    if samples[0].keys() != samples[1].keys():
        raise ValueError("incomplete capture pair")
    font = subprocess.check_output(['fc-match','-f','%{file}','Noto Sans CJK SC:lang=zh-cn'],text=True)
    report = {}
    groups = GROUPS
    surfaces='wet_street' in samples[0]
    if 'ceiling' in samples[0]:
        groups={'ascent':[('ceiling','云内仰视'),('cavity','云内斜视'),('lip','上层侧望'),('summit','上层俯视')]}
    elif 'foot' in samples[0]:
        groups={'facades':[('foot','窗框与檐口'),('eave','斜看墙基')]}
    elif samples[0].keys()=={k for k,_ in GROUPS['clouds']}:
        groups={'clouds':GROUPS['clouds']}
    elif surfaces:
        ground=[('street','街区墙脚'),('lane','庭院'),('grove','林冠透射'),
                ('floor','林下光斑'),('rock','滨海坡地'),('slope','草坡')]
        groups = {
            'street':ground[:2]+[('wet_'+key,'雨后'+name) for key,name in ground[:2]],
            'canopy':ground[2:4]+[('wet_'+key,'雨后'+name) for key,name in ground[2:4]],
            'ground':ground[4:]+[('wet_'+key,'雨后'+name) for key,name in ground[4:]],
            'land':[('district','滨海街区'),('forest','山坡林带'),('reef','礁石浅滩')],
            'sea':[('ocean','外海'),('bank','云冠'),('backlit','云隙逆光')],
        }
        for sample in samples:
            for key,_ in ground:
                dry,wet=sample[key],sample['wet_'+key]
                if dry['input'][1:]!=wet['input'][1:] or dry['upper_layers']!=wet['upper_layers']:
                    raise ValueError(f'{key} inconsistent dry/wet conditions')
                for field in ('clip','sun','utc','exposure','scene-seconds'):
                    if dry['frame'][field]!=wet['frame'][field]:
                        raise ValueError(f'{key} dry/wet mismatch in {field}')
                if float(dry['frame']['surface-wetness']) or abs(float(wet['frame']['surface-wetness'])-.92)>1.e-5:
                    raise ValueError(f'{key} wrong water film')
    elif 'district' in samples[0]:
        groups = {
            'sea': [('ocean','外海'), ('glint','落日反光'), ('reef','礁石浅滩'), ('surge','晨光海岸')],
            'land': [('district','滨海街区'), ('town','低角度阳光'), ('forest','山坡林带'), ('trees','树冠下方')],
            'volume': [('tower','深对流云'), ('bank','云冠'), ('backlit','云隙逆光'), ('inside','云内')],
            'space': [('high','30 km 俯视'), ('limb','400 km 俯视'), ('horizon','400 km 晨昏线方向')],
            'shafts': [(f'light{i}',f'山坡逆光 连续帧 {i+1}') for i in range(3)],
        }
    elif 'morning' in samples[0]:
        groups = {'layered': [('morning','清晨云底'),('sunbreak','云间逆光'),
                              ('summit','云顶侧望'),('dusk','日落海岸')]}
    if {key for rows in groups.values() for key,_ in rows} != samples[0].keys():
        raise ValueError("unexpected camera selection")
    for sheet, rows in groups.items():
        filters, frames, stacked = [], [], []
        for index,(key,title) in enumerate(rows):
            a,b = [sample[key] for sample in samples]
            if a['input'] != b['input'] or a.get('upper_layers',[]) != b.get('upper_layers',[]):
                raise ValueError(f'{key} route mismatch')
            for field in ('device','utc','clip','exposure','scene-seconds','sun','moon',
                          'cloud-cover','wind-speed-mps','imagery-pending-pages'):
                if a['frame'][field]!=b['frame'][field]:
                    raise ValueError(f'{key} differs in {field}')
            if surfaces and any(v['frame']['hybrid-lighting']!='1' for v in (a,b)):
                raise ValueError(f'{key} lacks local contact and GI pass')
            if int(a['frame']['imagery-pending-pages']):
                raise ValueError(f'{key} has unfinished imagery')
            report[key]=b['frame']
            for side,(folder,label) in enumerate(((before,'修改前'),(after,'修改后'))):
                i=index*2+side
                frames += ['-i',str(folder/(key+'.png'))]
                filters.append(f'[{i}:v]scale=800:450:flags=lanczos,pad=806:492:3:39:0x101b26,'
                               f"drawtext=fontfile='{font}':text='{title}   /   {label}':"
                               f'fontcolor=0xe2f1f9:fontsize=20:x=14:y=8[im{i}]')
                stacked.append(f'[im{i}]')
        # Place consecutive before/after pairs on a row without any tone or exposure edits.
        filters.append(''.join(stacked)+f'xstack=inputs={len(stacked)}:layout='+'|'.join(
            f'{(j%2)*806}_{(j//2)*492}' for j in range(len(stacked))))
        subprocess.run(['ffmpeg','-loglevel','error','-y',*frames,'-filter_complex',';'.join(filters),
                        '-frames:v','1','-q:v','2',str(destination/(sheet+'.jpg'))],check=True)
    if surfaces:
        surface_details(before,after,destination,font)
        pavement={'before':wet_street_stats(before),'after':wet_street_stats(after)}
        (destination/'pavement.json').write_text(json.dumps(pavement,indent=2)+'\n')
    if 'light0' in report:
        # A small same-view move immediately follows a hard cut in this route.
        history=[report[f'light{i}'].get('fog-history-reused') for i in range(3)]
        if any(v is not None for v in history) and history!=['0','1','1']:
            raise ValueError(f'unexpected fog history after cut: {history}')
    if 'district' in report:
        # Four representative ungraded frames at their original aspect ratio.
        selection=([('street',0),('canopy',0),('land',2),('sea',1)] if surfaces else
                   [('sea',0),('land',0),('land',2),('sea',2)])
        overview=[groups[g][i] for g,i in selection]
        frames=[]
        filters=[]
        for i,(key,title) in enumerate(overview):
            frames+=['-i',str(after/(key+'.png'))]
            filters.append(f'[{i}:v]scale=736:414:flags=lanczos,pad=742:456:3:39:0x101b26,'
                           f"drawtext=fontfile='{font}':text='{title}':"
                           f'fontcolor=0xe2f1f9:fontsize=20:x=14:y=8[t{i}]')
        filters.append('[t0][t1][t2][t3]xstack=inputs=4:layout=0_0|742_0|0_456|742_456')
        subprocess.run(['ffmpeg','-loglevel','error','-y',*frames,'-filter_complex',';'.join(filters),
                        '-frames:v','1','-q:v','2',str(destination/'overview.jpg')],check=True)
        metrics={}
        for key in report:
            metrics[key]=[brightness(folder/(key+'.png')) for folder in (before,after)]
            if any((m['width'],m['height'])!=(1280,720) for m in metrics[key]):
                raise ValueError(f'{key} unexpected resolution')
        (destination/'display.json').write_text(json.dumps(metrics,indent=2)+'\n')
    (destination/'matched.json').write_text(json.dumps(report,indent=2)+'\n')


if __name__ == '__main__':
    compare(*(Path(name) for name in sys.argv[1:]))
