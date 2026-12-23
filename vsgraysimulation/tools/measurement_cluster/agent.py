"""Compute agent. Use loopback or an SSH local forward to the controller."""
import argparse
import json
import contextlib
import os
from pathlib import Path
import select
import signal
import socket
import subprocess
import sys
import tempfile
import threading
from protocol import (NODE, PROTOCOL, close_link, fingerprint, line, payload_size,
                      read, receive_scene, require, transfer)


def connect(port):
    sock=socket.create_connection(('127.0.0.1',port),timeout=4)
    sock.setsockopt(socket.IPPROTO_TCP,socket.TCP_NODELAY,1)
    return sock


def available_mib():
    with open('/proc/meminfo') as f:
        return next(int(s.split()[1])//1024 for s in f if s.startswith('MemAvailable:'))


def select_device(devices,metrics,leases,requires_atomic):
    # A lease owns its streams until the epoch ends. Never migrate a CPI or
    # an exposure in progress. UUIDs refer exclusively to the agent host.
    def score(d):
        uid=d['uuid']
        busy,free=metrics.get(uid,(50,d['free_mib']))
        return leases.count(uid),busy//10,-free//256,uid
    candidates=[d for d in devices if d['radar'] or not requires_atomic]
    require(candidates,'no compatible GPU on this node')
    return min(candidates,key=score)['uuid']


def monitor_resources(args,stop):
    # Driver queries must not delay heartbeats. Report a node-wide peak load
    # and the largest free memory on any one device, never a summed VRAM budget.
    last=None
    while not stop.is_set():
        sample={}
        try:
            with open('/proc/stat') as f:
                fields=list(map(int,next(f).split()[1:9]))
            total,idle=sum(fields),fields[3]+fields[4]
            if last and total>last[0]:
                sample['cpu_pct']=max(0,min(100,round(100*(1-(idle-last[1])/(total-last[0])))))
            last=total,idle
        except (OSError,ValueError,IndexError,StopIteration):
            pass
        try:
            if 'vulkan' in args.backends and os.access('/usr/bin/nvidia-smi',os.X_OK):
                text=subprocess.check_output(['/usr/bin/nvidia-smi','--query-gpu=uuid,utilization.gpu,memory.free',
                    '--format=csv,noheader,nounits'],stderr=subprocess.DEVNULL,text=True,timeout=2)
                known={d['uuid'] for d in args.devices}
                cards={}
                for row in text.splitlines():
                    uid,usage,free=row.split(',')
                    uid=uid.strip().removeprefix('GPU-').replace('-','').lower()
                    if uid in known:
                        cards[uid]=(int(usage),int(free))
                args.gpu_metrics=cards
                if cards:
                    sample['gpu_pct']=min(v[0] for v in cards.values())
                    sample['gpu_free_mib']=max(v[1] for v in cards.values())
        except (OSError,subprocess.SubprocessError,ValueError,IndexError):
            pass
        args.sample=sample
        stop.wait(4)


class Session:
    def __init__(self,args,session):
        self.args=args
        self.session=session
        self.cancel=threading.Event()
        self.lock=threading.Lock()
        self.channels=set()
        self.children=set()

    def stop(self):
        self.cancel.set()
        with self.lock:
            for sock in self.channels:
                close_link(sock)
            for proc in self.children:
                proc.kill()

    @contextlib.contextmanager
    def worker(self,folder,message):
        config=folder/'equipment.json'
        initial=folder/'initial.json'
        config.write_bytes(line(dict(assignment=message['assignment'],config=message['config'])))
        initial.write_bytes(line(message['initial']))
        command=[str(self.args.service),'--measurement-worker',str(config),str(initial),str(os.getpid())]
        env=os.environ.copy()
        env.pop('VSGRAYSIM_MEASUREMENT_HUB',None)
        with self.lock:
            if self.cancel.is_set():
                raise EOFError()
            require(os.path.samestat(self.args.binary,self.args.service.stat()),
                    'installed service changed, restart the agent')
            uid=None
            if message['assignment']['backend']=='vulkan':
                uid=select_device(self.args.devices,self.args.gpu_metrics,
                                  [child.device_id for child in self.children],
                                  message['assignment'].get('requires_atomic',False))
                env['VSGRAYSIM_SENSOR_GPU']=uid
            proc=subprocess.Popen(command,stdin=subprocess.PIPE,stdout=subprocess.PIPE,env=env)
            proc.device_id=uid
            self.children.add(proc)
        try:
            yield proc
        finally:
            # EOF on a clean idle worker lets Vulkan persist its pipeline cache.
            with contextlib.suppress(BrokenPipeError):
                proc.stdin.close()
            try:
                proc.wait(timeout=2 if getattr(proc,'idle',False) else 0)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
            proc.stdout.close()
            with self.lock:
                self.children.discard(proc)

    def run_job(self,sock,stream,folder):
        sock.settimeout(120)
        first=read(stream)
        lease=first['lease']
        message=receive_scene(stream,first,folder,self.args.local_root)
        require(message['assignment']['backend'] in self.args.backends,'incompatible worker')
        with self.worker(folder,message) as proc:
            while not self.cancel.is_set():
                # Only one job is in flight. An owning world can disconnect
                # before the native worker has even finished Vulkan setup.
                readable=select.select([sock,proc.stdout],[],[],230)[0]
                if sock in readable or proc.stdout not in readable:
                    return
                reply=read(proc.stdout)
                sock.sendall(line(dict(lease=lease,reply=reply)))
                transfer(proc.stdout,sock.sendall,payload_size(reply))
                proc.idle=True
                while not select.select([sock],[],[],.3)[0]:
                    if proc.poll() is not None or self.cancel.is_set():
                        return
                packet=read(stream)
                require(packet['lease']==lease,'wrong assignment lease')
                request=receive_scene(stream,packet,folder,self.args.local_root)
                proc.idle=False
                proc.stdin.write(line(request))
                proc.stdin.flush()

    def lane(self,slot):
        while not self.cancel.is_set():
            try:
                with connect(self.args.port) as sock, sock.makefile('rb') as stream:
                    with self.lock:
                        if self.cancel.is_set():
                            return
                        self.channels.add(sock)
                    try:
                        sock.sendall(line(dict(protocol=PROTOCOL,op='claim',node=self.args.node,
                                               session=self.session,slot=slot)))
                        if select.select([sock],[],[])[0]:
                            with tempfile.TemporaryDirectory(dir=self.args.work_dir) as folder:
                                self.run_job(sock,stream,Path(folder))
                    finally:
                        with self.lock:
                            self.channels.discard(sock)
            except EOFError:
                pass
            except (OSError,ValueError,TypeError,KeyError) as exc:
                print('Measurement slot',slot,'disconnected',type(exc).__name__,file=sys.stderr,flush=True)
            self.cancel.wait(.15)


def run(args,stop):
    with connect(args.port) as sock,sock.makefile('rb') as stream:
        sock.sendall(line(dict(protocol=PROTOCOL,op='register',node=args.node,token=args.token,
                               slots=args.slots,backends=args.backends,build=args.build,
                               radar=any(d['radar'] for d in args.devices),
                               hub_identity=args.hub_identity)))
        welcome=read(stream,2048)
        session=Session(args,welcome['session'])
        lanes=[]
        try:
            while not stop.is_set():
                sock.sendall(line(dict(op='heartbeat',session=session.session,available_mib=available_mib(),metrics=args.sample)))
                require(read(stream,2048).get('ok'),'heartbeat rejected')
                if not lanes:
                    for i in range(args.slots):
                        thread=threading.Thread(target=session.lane,args=(i,))
                        thread.start()
                        lanes.append(thread)
                stop.wait(1)
        finally:
            session.stop()
            for thread in lanes:
                thread.join()


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--node',required=True)
    parser.add_argument('--token-file',required=True,type=Path)
    parser.add_argument('--service',required=True,type=Path)
    parser.add_argument('--work-dir',required=True,type=Path)
    parser.add_argument('--local-hub-socket',type=Path,
                        help='Share immutable components with this same-host controller')
    parser.add_argument('--port',type=int,default=8871)
    parser.add_argument('--slots',type=int,choices=range(1,17),help='default one slot per eligible GPU')
    parser.add_argument('--backend',choices=['vulkan','coastal_preview','both'],default='vulkan')
    args=parser.parse_args()
    os.umask(0o077)
    require(NODE.fullmatch(args.node),'invalid node name')
    require(not args.token_file.stat().st_mode&0o077,'token file must be private')
    args.token=args.token_file.read_text().strip()
    require(32<=len(args.token)<=256,'invalid token')
    args.service=args.service.resolve(strict=True)
    args.binary=args.service.stat()
    args.build=fingerprint(args.service)
    args.work_dir=args.work_dir.absolute()
    args.work_dir.mkdir(mode=0o700,parents=True,exist_ok=True)
    require(args.work_dir.stat().st_uid==os.geteuid() and not args.work_dir.stat().st_mode&0o077,
            'work directory must be private')
    args.local_root=args.hub_identity=None
    if args.local_hub_socket:
        local=args.local_hub_socket.absolute()
        require(local.is_socket() and not local.is_symlink() and
                local.parent.stat().st_uid==os.geteuid() and not local.parent.stat().st_mode&0o077,
                'local hub must be a socket in a private directory')
        stat=local.stat()
        if stat.st_dev==args.work_dir.stat().st_dev:
            args.local_root=local.parent
            args.hub_identity=[stat.st_dev,stat.st_ino]
    args.backends=['vulkan','coastal_preview'] if args.backend=='both' else [args.backend]
    args.devices=[]
    args.gpu_metrics={}
    if 'vulkan' in args.backends:
        args.devices=json.loads(subprocess.check_output([str(args.service),'--gpu-devices'],timeout=30))
        require(args.devices,'no measurement device')
    if args.slots is None:
        args.slots=max(1,min(16,len(args.devices)))
    stop=threading.Event()
    for sig in (signal.SIGINT,signal.SIGTERM):
        signal.signal(sig,lambda *_:stop.set())
    args.sample={}
    threading.Thread(target=monitor_resources,args=(args,stop),daemon=True).start()
    while not stop.is_set():
        try:
            run(args,stop)
        except (OSError,EOFError,ValueError,KeyError) as exc:
            print('Measurement controller unavailable',type(exc).__name__,file=sys.stderr,flush=True)
            stop.wait(2)


if __name__=='__main__':
    main()
