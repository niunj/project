"""Measure wind-advected cloud-only camera segments over the full Kaikoura scene."""
import argparse
import json
from pathlib import Path
from math import ceil, isfinite
from collections import Counter
from review_environment import VIEWS, CONTEXT, UPPER_LAYERS, group


def cloud_pass(key):
    return key.startswith('gpu-pass-') and ('cloud' in key or key=='gpu-pass-filter-bank-radiance-ms')


def cloud_total(row):
    # Sum within each frame before computing percentiles across the route.
    return sum(t for k,t in row.items() if cloud_pass(k))


def compare_segments(before, after):
    """Reject unmatched time/lighting/camera before summarizing any timing."""
    def load(folder,name):
        return json.loads((folder/(name+'.json')).read_text())
    result={}
    for name in ('inside','bank','under'):
        a,b=load(before,name),load(after,name)
        if not a or a.keys()!=b.keys():
            raise ValueError('incomplete segment '+name)
        for k in a:
            if any(a[k][f]!=b[k][f] for f in ('input','upper_layers')):
                raise ValueError('different weather or route at '+k)
            for f in ('device','clip','exposure','sun','moon','utc','scene-seconds','surface-wetness',
                      'hybrid-lighting','wind-speed-mps','cloud-cover','imagery-pending-pages'):
                if a[k]['frame'][f]!=b[k]['frame'][f]:
                    raise ValueError(f'{k} mismatch in {f}')
        item=result[name]=dict(frames=len(a),device=b[name+'0']['frame']['device'])
        for label,records in (('before',a),('after',b)):
            if 'cloud-shadow-tiles-updated' in records[name+'0']['frame']:
                item[label+'-tiles-per-frame']=dict(Counter(
                    int(r['frame']['cloud-shadow-tiles-updated']) for r in records.values()))
        if 'cloud-coarse-light-objects' in b[name+'0']['frame']:
            # Per refresh upper bound. Empty nodes still reject before ray marching.
            tiers=[(int(v['frame']['cloud-coarse-light-objects']),int(v['frame']['cloud-field-objects']))
                   for v in b.values()]
            if any(not 0<=coarse<=count for coarse,count in tiers):
                raise ValueError('invalid optical tier count in '+name)
            total=sum(count for coarse,count in tiers)
            item['mean-far-slots']=round(sum(n for n,_ in tiers)/len(tiers),2)
            if total:
                item['full-refresh-optical-node-reduction']=round(.75*sum(n for n,_ in tiers)/total,4)
        for key in ('gpu-ms','render-readback-wall-ms','cloud-total',
                    'gpu-pass-integrate-object-space-cloud-light-transport-ms',
                    'gpu-pass-integrate-cloud-guide-rays-ms','gpu-pass-integrate-compacted-cloud-rays-ms',
                    'gpu-pass-propagate-cloud-scattering-ms',
                    'gpu-pass-resolve-cloud-radiance-moment-ms','gpu-pass-filter-bank-radiance-ms',
                    'gpu-pass-resolve-advected-cloud-history-and-composite-HDR-ms',
                    'gpu-pass-integrate-directional-cloud-transmittance-ms',
                    'gpu-pass-integrate-stratified-fog-and-light-shafts-ms'):
            # The local medium is clipped entirely above its height range.
            values=[load(folder,'p95')[name].get(key) for folder in (before,after)]
            if values==[None,None] and key.endswith('light-shafts-ms'):
                continue
            if key.endswith(('cloud-radiance-moment-ms','filter-bank-radiance-ms')) and None in values:
                # Earlier builds had no directional-moment or bank filter pass.
                if values[1] is not None:
                    item[key]=dict(before=None,after=values[1])
                continue
            if None in values:
                raise ValueError(f'{name}: missing timing for {key}')
            item[key]=dict(before=values[0],after=values[1])
    (after/'matched-p95.json').write_text(json.dumps(result,indent=2)+'\n')
    return result


def run(viewer, output, frames, baseline=None):
    if frames<2:
        raise ValueError('at least two frames required')
    output.mkdir(parents=True,exist_ok=True)
    cameras={v[0]:v for v in VIEWS+CONTEXT}
    summary={}
    for key,travel in [('inside',32.),('bank',140.),('under',48.)]:
        _,eye,target,*weather=cameras[key]
        route=[]
        for i in range(frames):
            dx=(i/(frames-1)-.5)*travel
            route.append((key+str(i),(eye[0]+dx,*eye[1:]),(target[0]+dx*.4,*target[1:]),*weather))
        data=group(viewer,output,route,0,UPPER_LAYERS,profile=True)
        if len(data)!=frames or any(not isfinite(record['ms'].get(metric,0.)) or
                                    record['ms'].get(metric,0.)<=0. for record in data.values()
                                    for metric in ('gpu-ms','render-readback-wall-ms',
                                                   'gpu-pass-integrate-cloud-guide-rays-ms')):
            raise ValueError('missing GPU timings in '+key)
        keys=set().union(*(v['ms'] for v in data.values()))
        rows=[v['ms'] for v in data.values()]
        for row in rows:
            row['cloud-total']=cloud_total(row)
        (output/(key+'.json')).write_text(json.dumps(data,indent=2)+'\n')
        p95={k:round(sorted(row.get(k,0.) for row in rows)[ceil(.95*frames)-1],3)
             for k in sorted(keys|{'cloud-total'})}
        # Report work counts separately from milliseconds. A larger guide
        # stride can reduce pilot rays but require more exact edge rays.
        counts={k for k in data[key+'0']['frame'] if k.startswith('cloud-rays-')}
        for counter in counts:
            p95[counter]=sorted(int(v['frame'][counter]) for v in data.values())[ceil(.95*frames)-1]
        summary[key]=p95
        print(key,{k:t for k,t in p95.items() if cloud_pass(k) or not k.startswith('gpu-pass-')},flush=True)
        (output/'p95.json').write_text(json.dumps(summary,indent=2)+'\n')
    if baseline:
        compare_segments(baseline,output)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--baseline',type=Path)
    parser.add_argument('viewer',type=Path)
    parser.add_argument('output',type=Path)
    parser.add_argument('--frames',type=int,default=48)
    run(**vars(parser.parse_args()))
