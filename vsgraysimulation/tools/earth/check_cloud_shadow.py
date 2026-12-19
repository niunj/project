"""Compare the native shadow tile schedule with full refresh over the same moving clouds."""
import argparse
from collections import Counter
import json
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
from unittest.mock import patch

import numpy as np
from compare_environment_transport import FIELDS
from review_environment import CONTEXT, UPPER_LAYERS, VIEWS, group


def check(viewer, output):
    route = []
    for shot in ('under', 'bank'):
        _, eye, target, *weather = next(v for v in VIEWS + CONTEXT if v[0] == shot)
        for index in range(16):
            route.append((shot + str(index), (eye[0] + .6 * index, *eye[1:]),
                          (target[0] + .3 * index, *target[1:]), *weather))

    def capture(root, full):
        import os
        with patch.dict(os.environ):
            os.environ.pop('VSGRAYSIM_NATIVE_CLOUD_FULL_SHADOW', None)
            if full:
                os.environ['VSGRAYSIM_NATIVE_CLOUD_FULL_SHADOW'] = '1'
            records = group(viewer, root, route, 0, UPPER_LAYERS, movie=True)
        raw = subprocess.check_output(['ffmpeg', '-nostdin', '-v', 'error', '-i', root / 'motion.mkv',
                                       '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-'])
        return records, np.frombuffer(raw, dtype=np.uint8).reshape(len(route), 720, 1280, 3)

    output.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=output.parent) as tmp:
        a, x = capture(Path(tmp) / 'incremental', False)
        b, y = capture(Path(tmp) / 'full', True)
    results = []
    for i, key in enumerate(a):
        if any(a[key]['frame'][n] != b[key]['frame'][n] for n in FIELDS):
            raise ValueError(f'{key}: unmatched shadow reference')
        tiles, total = [int(v[key]['frame']['cloud-shadow-tiles-updated']) for v in (a, b)]
        if total <= 0 or tiles > total:
            raise ValueError(f'{key}: expected an active full shadow reference')
        diff = np.abs(x[i].astype(np.int16) - y[i])
        results.append(dict(key=key, tiles=tiles, full=total, MAE=round(float(diff.mean()), 6),
                            max=int(diff.max()), pixels_over_2=int((diff.max(axis=2) > 2).sum())))
    output.write_text(json.dumps(results, indent=2) + '\n')
    print('shadow tiles', Counter(r['tiles'] for r in results), 'mean display error',
          np.mean([r['MAE'] for r in results]), 'peak', max(r['max'] for r in results))
    if not any(0 < r['tiles'] < r['full'] for r in results):
        raise ValueError('shadow test did not exercise partial refresh')
    if any(r['MAE'] > .05 or r['pixels_over_2'] > 921 for r in results):
        raise ValueError('incremental shadow drift exceeded the 720p display tolerance')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('viewer', type=Path)
    parser.add_argument('report', type=Path)
    args = parser.parse_args()
    check(args.viewer, args.report)
