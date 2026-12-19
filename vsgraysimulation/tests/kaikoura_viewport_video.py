"""Drive the real Kaikoura video endpoint. Requires NVIDIA NVENC and FFmpeg."""
import concurrent.futures
import json
import math
import os
import subprocess
import time
from urllib.request import Request, urlopen

from native_kaikoura_service import Client, main


def now():
    return time.monotonic() * 1000


def stats(rows):
    def summary(values):
        values = sorted(values)
        return {f'p{p}': round(values[math.ceil(len(values) * p / 100) - 1], 3) for p in (50, 95)}
    return dict(samples=len(rows), **{k: summary(row[k] for row in rows) for k in rows[0]})


class View:
    def __init__(self, origin):
        self.client = Client(origin)
        self.stamp = ''
        self.revision = 0

    def open(self, codec='h264'):
        start = now()
        self.codec = codec
        self.stamp = ''
        self.revision = 1
        info = self.client.request('/views', dict(project_id='kaikoura', published_revision_id='initial',
            video=codec, camera=dict(preset='scene', input_revision=self.revision)), expected=201)
        self.path = '/views/' + info['view_id']
        row = self.receive(start)
        print(codec, info, row, self.headers.get('X-First-Stage-Ms'), flush=True)
        return row, info

    def receive(self, start):
        while now() - start < 180000:
            req = Request(self.client.origin+self.path+'/frame', headers={'X-Client-Id':self.client.id,
                'X-Wait-For-Frame':'1', 'X-After-Frame':self.stamp})
            with urlopen(req, timeout=10) as r:
                if r.status == 204:
                    continue
                h = r.headers
                data = r.read()
            self.stamp = h['X-Frame-Token']
            if int(h['X-Camera-Revision']) < self.revision:
                continue
            assert int(h['X-Camera-Revision']) == self.revision and h['X-Sim-Tick']=='0'
            if self.codec == 'h264':
                assert h.get_content_type()=='video/h264' and data.startswith(b'\0\0\0\1\x67'), h
                assert b'\0\0\0\1\x68' in data and b'\0\0\1\x65' in data
            else:
                assert h.get_content_type()=='image/jpeg'
            self.headers, self.packet = h, data
            return dict(total_ms=now()-start, gpu_ms=float(h['X-Gpu-Ms']), readback_ms=float(h['X-Render-Readback-Ms']),
                        encode_ms=float(h['X-Encode-Ms']), bytes=len(data))
        raise TimeoutError(self.path)

    def move(self, **camera):
        start = now()
        self.revision += 1
        self.client.request(self.path+'/camera', dict(preset='scene',input_revision=self.revision,**camera),
                            method='PUT',expected=204)
        return self.receive(start)

    def flight(self, sign=1):
        return stats([self.move(yaw_deg=sign*i*.4, pitch_deg=math.sin(i*.23)) for i in range(1,25)])

    def pick(self):
        section = dict(object='',axis=1,position=.5,reverse=False)
        self.move(section=section)
        for seq,(x,y) in enumerate([(.5,.8),(.48,.78),(.55,.86),(.25,.88),(.67,.83),(.56,.73),(.33,.75),(.4,.9)],1):
            serial = int(self.headers['X-Native-Frame'])
            self.move(section=section, section_pick=dict(seq=seq, frame_serial=serial,x=x,y=y))
            result = json.loads(self.headers['X-Section-Pick'])
            assert result['frame_serial']==serial and result['seq']==seq
            if result['status']=='hit':
                return result
        raise AssertionError('No solid picked')

    def close(self):
        self.client.request(self.path,method='DELETE',expected=204)


def probe(url, output):
    report = {}
    a,b = View(url),View(url)
    try:
        report['first'],_ = a.open()
        subprocess.run(['ffmpeg','-loglevel','error','-xerror','-y','-f','h264','-i','-','-frames:v','1',
                        str(output/'kaikoura.png')],input=a.packet,check=True)
        report['avc'] = a.flight()
        print(report,flush=True)
        report['pick'] = a.pick()
        print(report['pick'],flush=True)
        a.close()
        report['reopen'], info = a.open()
        assert info['resumed']
        a.close()
        a.open('jpeg')
        report['jpeg'] = a.flight()
        a.close()
        a.open()
        with concurrent.futures.ThreadPoolExecutor(2) as pool:
            other = pool.submit(b.open)
            while not other.done():
                a.move(yaw_deg=2)
                time.sleep(.4)
            report['second'],_ = other.result()
            audit = os.getenv('VERIFY_VIEW_RESOURCES')
            if audit:
                import psutil
                workers = [p for p in psutil.Process().children(recursive=True) if 'vsgraysim_web' in p.name()]
                assert len(workers) == 3
                for p in workers:
                    p.cpu_percent()
                start = now()
            report['both'] = list(pool.map(lambda v:v.flight(1 if v is a else -1), (a,b)))
            if audit:
                elapsed = now() - start
                cpu = sum(p.cpu_percent() for p in workers)
                views = a.client.request('/scheduler')['renderers']
                usage = {p['pid']: p['gpu_bytes'] for v in views for p in (v, v['gpu_owner'])}
                assert set(usage) == {p.pid for p in workers} and all(usage.values())
                report['both_resources'] = dict(cpu_core_pct=round(cpu, 1),
                    cpu_ms_per_pair=round(cpu * elapsed / 2400, 2),
                    process_gpu_mib=round(sum(usage.values()) / 2**20, 1),
                    rss_sum_mib=round(sum(p.memory_info().rss for p in workers) / 2**20, 1))
        b.close()
        a.move(yaw_deg=0)
        a.close()
        print(json.dumps(report,indent=2),flush=True)
        (output/'metrics.json').write_text(json.dumps(report,indent=2))
    finally:
        a.client.close()
        b.client.close()


if __name__=='__main__':
    main(probe)
