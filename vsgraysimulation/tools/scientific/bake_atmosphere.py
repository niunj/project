"""Offline release engineering only. Supply pinned HITRAN 160-column exports and HAPI on PYTHONPATH."""
import argparse
import hashlib
import json
from pathlib import Path

import hapi
import numpy as np
from scipy.special import voigt_profile

# One rank ordering shared by all heights and both absorbers. Each grid
# coefficient is extinction/km at the REFERENCE abundance and number density.
profiles = [(288.15, 1.), (268.65, .692), (236.15, .351), (216.65, .119)]
mix = {1: .01, 2: .000420, 3: 40e-9, 4: .335e-6, 5: .1e-6, 6: 1.9e-6}
bands = {'lw': (710, 1250, 680, 1280, '1,7,16,26,32,36',105833),
         'mw': (2000, 3340, 1975, 3360, '1,7,21,26,32',169975),
         'sw': (3330, 10000, 3305, 10025, '1,7,32',358776)}


def bake(raw, band, out):
    start, stop, lo, hi, ids, count = bands[band]
    lines = raw.splitlines()
    if len(lines) != count or any(len(row) != 160 or row[2:3] != b'1' for row in lines):
        raise ValueError('incomplete or unexpected HITRAN records '+band)
    m, nu, intensity, air, energy, n, shift = np.array([
        [float(row[a:b]) for a,b in [(0,2),(3,15),(15,25),(35,40),(45,55),(55,59),(59,67)]]
        for row in lines]).T
    if not (nu.min() >= lo and nu.max() <= hi and np.all(np.diff(nu)>=0)):
        raise ValueError('unexpected spectral coverage/order')
    grid = start + (np.arange((stop-start)*40)+.5)/40
    levels = []
    diagnostics = []
    for temp, pressure in profiles:
        result = np.zeros((2,len(grid)))
        for iso in map(int,ids.split(',')):
            mol, _, _, _, mass, _ = hapi.ISO_ID[iso]
            mask = m == mol
            if not np.any(mask):
                continue
            v = nu[mask]
            q = hapi.partitionSum(mol,1,296.)/hapi.partitionSum(mol,1,temp)
            strength = intensity[mask]*q*np.exp(-1.438776877*energy[mask]*(1/temp-1/296.))
            strength *= np.expm1(-1.438776877*v/temp)/np.expm1(-1.438776877*v/296.)
            strength *= mix[mol]*101325/(1.380649e-23*288.15)*.1
            sigma = v*np.sqrt(1.380649e-23*temp/(mass*1.66053906660e-27))/299792458
            gamma = air[mask]*pressure*(296./temp)**n[mask]
            center = v+shift[mask]*pressure
            wing = np.clip(np.sqrt(strength*gamma/(np.pi*1e-8)), .25, 20.)
            left,right = np.searchsorted(grid,[center-wing,center+wing])
            dst = result[int(mol==1)]
            for i in np.flatnonzero((strength>1e-9)&(right>left)):
                span = slice(left[i],right[i])
                dst[span] += strength[i]*voigt_profile(grid[span]-center[i],sigma[i],gamma[i])
        if not levels:
            ranks = np.argsort(result.sum(axis=0).reshape(-1,400),kind='stable')[:,12::25]
        k = np.stack([np.take_along_axis(a.reshape(-1,400),ranks,axis=1) for a in result],axis=-1)
        levels.append(k)
        for water in (.25,1.,2.):
            for km in (.1,1.,10.):
                scale = pressure*288.15/temp*km
                full = np.exp(-scale*(result[0]+water*result[1]))
                reduced = np.exp(-scale*(k[:,:,0]+water*k[:,:,1]))
                diagnostics.append(abs(full.mean()-reduced.mean()))
    data = np.array(levels,dtype='<f4')
    if not np.all(np.isfinite(data)) or np.min(data)<0 or max(diagnostics)>.01:
        raise ValueError((band, max(diagnostics)))
    data.tofile(out/(band+'.bin'))
    return dict(url=f'https://hitran.org/lbl/api?iso_ids_list={ids}&numin={lo}&numax={hi}',
                sha256=hashlib.sha256(raw).hexdigest(), rows=len(lines), molecules=sorted(set(map(int,m))),
                limits_cm=[start,stop], max_mean_transmission_error=max(diagnostics))


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input',type=Path)
    parser.add_argument('output',type=Path)
    args=parser.parse_args()
    args.output.mkdir(exist_ok=True,parents=True)
    manifest=dict(profiles_K_atm=profiles, reference_mole_fraction=mix,
                  hapi_sha256=hashlib.sha256(Path(hapi.__file__).read_bytes()).hexdigest(),bands={})
    for key in bands:
        manifest['bands'][key]=bake((args.input/(key+'.data')).read_bytes(),key,args.output)
        print(key,manifest['bands'][key],flush=True)
    (args.output/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
