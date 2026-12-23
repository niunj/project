"""Controller-side measurement coordinator. Only local worlds may submit work."""
import argparse
import contextlib
from dataclasses import dataclass,field
import json
import os
from pathlib import Path
import secrets
import select
import signal
import socket
import socketserver
import struct
import sys
import threading
import tempfile
import time
from protocol import (NODE, MIB, PROTOCOL, SceneSender, descriptors, close_link, fingerprint,
                      line, payload_size, read, require, transfer)

HEARTBEAT_TIMEOUT=4.0
CLOCK=time.monotonic


@dataclass
class Node:
    name:str
    slots:int
    backends:set
    control:socket.socket
    session:str=field(default_factory=lambda:secrets.token_hex(24))
    heartbeat:float=field(default_factory=CLOCK)
    channels:dict=field(default_factory=dict)
    active:dict=field(default_factory=dict)
    available_mib:int=0
    assigned:int=0
    metrics:dict=field(default_factory=dict)
    shared_pages:bool=False
    radar:bool=False


class Hub:
    def __init__(self,root,credentials,service):
        self.path=root
        require(not credentials.stat().st_mode&0o077,'credential file must be private')
        self.secrets=json.loads(credentials.read_bytes())
        require(0<len(self.secrets)<=128 and all(NODE.fullmatch(k) and isinstance(v,str) and
                32<=len(v)<=256 for k,v in self.secrets.items()),'invalid node credentials')
        require(len(set(self.secrets.values()))==len(self.secrets),'use a separate secret for each node')
        self.build=fingerprint(service)
        self.binary=service.stat()
        self.nodes={}
        self.pending=[]
        self.draining=set()
        self.changed=threading.Condition()
        self.quit=threading.Event()

    def revoke(self,node):
        with self.changed:
            if self.nodes.get(node.name) is not node:
                return
            del self.nodes[node.name]
            close_link(node.control)
            for channel in node.channels.values():
                close_link(channel)
            for job in node.active.values():
                close_link(job['socket'])
            self.changed.notify_all()

    def preferred(self,job):
        # Re-evaluate under the same lock as claim. Only idle live channels
        # compete, so a busy node cannot prevent assignment to the next one.
        now=CLOCK()
        def eligible(n):
            return (n.name not in self.draining and now-n.heartbeat < HEARTBEAT_TIMEOUT*.75
                    and job['backend'] in n.backends and len(n.channels)>len(n.active)
                    and (not job.get('requires_atomic') or n.radar)
                    and (not n.available_mib or n.available_mib>=job['ram']))
        def rank(n):
            m=n.metrics
            gpu=job['backend']=='vulkan'
            busy=m.get('gpu_pct' if gpu else 'cpu_pct',50)
            free=m.get('gpu_free_mib',2048) if gpu else n.available_mib
            # Slot occupancy first. Metrics are hints, never capacity guarantees.
            return (len(n.active)/n.slots, busy//10, -min(free,8192)//512, n.assigned, n.name)
        return min((n for n in self.nodes.values() if eligible(n)),key=rank,default=None)

    def maintenance_policy(self):
        policy=Path(str(self.path)+'.drain')
        try:
            if policy.stat().st_size>16384:
                return self.draining
            names=set(policy.read_text().split())
            return names if names<=self.secrets.keys() else self.draining
        except FileNotFoundError:
            return set()
        except (OSError,UnicodeError):
            return self.draining

    def maintain(self):
        while not self.quit.is_set():
            policy=self.maintenance_policy()
            with self.changed:
                if self.draining!=policy:
                    self.draining=policy
                    self.changed.notify_all()
                for node in list(self.nodes.values()):
                    if CLOCK()-node.heartbeat>HEARTBEAT_TIMEOUT:
                        self.revoke(node)
                # No run IDs, account names, leases or credentials in the public fleet summary.
                nodes=[dict(id=n.name,draining=n.name in self.draining,slots=n.slots,active=len(n.active),assigned=n.assigned,
                            backends=sorted(n.backends),available_mib=n.available_mib,
                            heartbeat_ms=round(1000*(CLOCK()-n.heartbeat)),**n.metrics) for n in self.nodes.values()]
                data=dict(protocol=PROTOCOL,enabled=True,online=True,nodes=nodes,queued=len(self.pending))
            tmp=Path(str(self.path)+'.pending')
            tmp.write_bytes(line(data))
            tmp.replace(str(self.path)+'.json')
            self.quit.wait(.5)

    def register(self,sock,stream,hello):
        name=hello['node']
        require(isinstance(name,str) and isinstance(hello['token'],str),'invalid registration')
        require(name in self.secrets and secrets.compare_digest(hello['token'],self.secrets[name]),
                'node authentication rejected')
        require(hello['build']==self.build,'node build mismatch')
        slots=hello['slots']
        backends=set(hello['backends'])
        require(type(slots) is int and 1<=slots<=16 and backends and
                backends<={'vulkan','coastal_preview'},'invalid resource declaration')
        node=Node(name,slots,backends,sock)
        node.radar=hello.get('radar') is True
        stat=self.path.stat()
        node.shared_pages=hello.get("hub_identity")==[stat.st_dev,stat.st_ino]
        with self.changed:
            require(name not in self.nodes,'node already registered')
            self.nodes[name]=node
        try:
            sock.sendall(line(dict(session=node.session,heartbeat_s=1)))
            sock.settimeout(HEARTBEAT_TIMEOUT)
            while True:
                beat=read(stream,2048)
                require(beat.get('op')=='heartbeat' and beat.get('session')==node.session,'bad heartbeat')
                with self.changed:
                    require(self.nodes.get(name) is node,'expired node')
                    node.available_mib=int(beat['available_mib'])
                    metrics=beat.get('metrics',{})
                    require(isinstance(metrics,dict),'invalid metrics')
                    node.metrics={k:metrics[k] for k,limit in [('cpu_pct',100),('gpu_pct',100),('gpu_free_mib',1<<24)]
                                  if type(metrics.get(k)) is int and 0<=metrics[k]<=limit}
                    node.heartbeat=CLOCK()
                    if self.pending:self.changed.notify_all()
                sock.sendall(line(dict(ok=True)))
        finally:
            self.revoke(node)

    def claim(self,sock,stream,hello):
        slot=hello['slot']
        with self.changed:
            n=self.nodes.get(hello['node'])
            require(n and secrets.compare_digest(n.session,hello['session']),'expired session')
            require(type(slot) is int and 0<=slot<n.slots and slot not in n.channels,'slot already used')
            n.channels[slot]=sock
            self.changed.notify_all()
        try:
            with self.changed:
                while self.nodes.get(n.name) is n:
                    job=next((j for j in self.pending if self.preferred(j) is n),None)
                    if job:
                        self.pending.remove(job)
                        n.active[slot]=job
                        n.assigned+=1
                        job['claimed']=True
                        self.changed.notify_all()
                        break
                    self.changed.wait(.5)
                    if select.select([sock],[],[],0)[0]:
                        return
                else:
                    return
            try:
                self.serve(job,n,sock,stream)
            finally:
                close_link(job['socket'])
                job['done'].set()
        finally:
            with self.changed:
                n.channels.pop(slot,None)
                n.active.pop(slot,None)
                self.changed.notify_all()

    def serve(self,job,node,sock,stream):
        owner=job['socket']
        incoming=job['stream']
        lease=secrets.token_hex(24)
        sender=SceneSender()
        product_bytes=0
        message=job['init']
        assignment=message['assignment']
        seq=0
        sock.settimeout(225)
        # Every lease binds a single worker, epoch and ordered stream.
        while True:
            with contextlib.ExitStack() as grants:
                directory=None
                if node.shared_pages and any(Path(d["checkpoint_file"])!=sender.current for d in descriptors(message)):
                    directory=Path(grants.enter_context(tempfile.TemporaryDirectory(
                        prefix="pages-",dir=self.path.parent)))
                sender.send(sock,message,lease,links=directory)
                readable=select.select([owner,sock],[],[],sock.gettimeout())[0]
                if owner in readable or sock not in readable:
                    return
                packet=read(stream)
            require(packet['lease']==lease,'stale compute response')
            reply=packet['reply']
            if not reply.get('ok'):
                owner.sendall(line(dict(ok=False,error='remote measurement worker rejected task')))
                return
            if not seq:
                require(reply['assignment']==assignment and type(reply['pid']) is int and reply['pid']>0,
                        'unsolicited compute assignment')
                reply['node']=node.name
                sock.settimeout(30)
            else:
                require(reply['sequence']==seq and reply['task']==message['task'],'stale result')
            size=payload_size(reply)
            product_bytes+=size
            reply.update(lease=lease,snapshot_bytes=sender.bytes,result_bytes=product_bytes)
            owner.sendall(line(reply))
            transfer(stream,owner.sendall,size)
            # Do not time out a paused world. A dead node must still invalidate its lane.
            ready=select.select([sock,owner],[],[])[0]
            if sock in ready:
                return
            message=read(incoming)
            seq+=1
            require(message.pop('lease')==lease and message['sequence']==seq and
                    all(message['task'][k]==assignment[k] for k in ('slot','generation','epoch')),
                    'invalid world submission')

    def world(self,sock,stream):
        pid,uid,_=struct.unpack('3i',sock.getsockopt(socket.SOL_SOCKET,socket.SO_PEERCRED,12))
        require(uid==os.geteuid() and os.path.samestat(self.binary,os.stat(f'/proc/{pid}/exe')),
                'untrusted local world')
        sock.settimeout(30)
        init=read(stream,4*MIB)
        backend=init['assignment']['backend']
        require(backend in ('vulkan','coastal_preview'),'invalid backend')
        # Neither path is used for measurement. No controller asset root is required.
        init['config']['topic']='local.vtopic.json'
        for platform in init['config'].get('platforms',[]):
            platform.pop('m1a2_display_rig',None)
        job=dict(socket=sock,stream=stream,init=init,backend=backend,claimed=False,
                 requires_atomic=init['assignment'].get('requires_atomic',False),
                 ram=512 if backend=='vulkan' else 2048,done=threading.Event())
        with self.changed:
            require(len(self.pending)<128,'world queue full')
            self.pending.append(job)
            self.changed.notify_all()
        deadline=CLOCK()+10
        while not job['done'].wait(.2):
            with self.changed:
                if job['claimed']:
                    break
                expired=CLOCK()>=deadline
                if expired or select.select([sock],[],[],0)[0]:
                    self.pending.remove(job)
                    if expired:
                        sock.sendall(line(dict(ok=False,error='no eligible compute slot within 10 s')))
                    return
        job['done'].wait()


class Handler(socketserver.StreamRequestHandler):
    def handle(self):
        try:
            if self.request.family==socket.AF_UNIX:
                self.server.hub.world(self.request,self.rfile)
                return
            self.request.setsockopt(socket.IPPROTO_TCP,socket.TCP_NODELAY,1)
            self.request.settimeout(5)
            hello=read(self.rfile,4096)
            require(hello['protocol']==PROTOCOL,'unsupported protocol')
            if hello['op']=='register':
                self.server.hub.register(self.request,self.rfile,hello)
            elif hello['op']=='claim':
                self.server.hub.claim(self.request,self.rfile,hello)
        except (OSError,EOFError):
            pass
        except (ValueError,KeyError,TypeError) as exc:
            print('Rejected measurement channel:',type(exc).__name__,file=sys.stderr,flush=True)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--socket',required=True,type=Path)
    parser.add_argument('--credentials',required=True,type=Path)
    parser.add_argument('--service',required=True,type=Path)
    parser.add_argument('--port',type=int,default=8871)
    args=parser.parse_args()
    os.umask(0o077)
    args.socket=args.socket.absolute()
    require(args.socket.parent.stat().st_uid==os.geteuid() and not args.socket.parent.stat().st_mode&0o077,
            'place the socket in a private user directory')
    hub=Hub(args.socket,args.credentials,args.service)
    with contextlib.ExitStack() as stack:
        tcp=stack.enter_context(socketserver.ThreadingTCPServer(('127.0.0.1',args.port),Handler))
        local=stack.enter_context(socketserver.ThreadingUnixStreamServer(str(args.socket),Handler))
        stack.callback(args.socket.unlink,missing_ok=True)
        stack.callback(Path(str(args.socket)+'.json').unlink,missing_ok=True)
        for server in (tcp,local):
            server.daemon_threads=True
            server.hub=hub
            threading.Thread(target=server.serve_forever,daemon=True).start()
            stack.callback(server.shutdown)
        for sig in (signal.SIGINT,signal.SIGTERM):
            signal.signal(sig,lambda *_:hub.quit.set())
        print(f'LISTENING 127.0.0.1:{tcp.server_address[1]}',flush=True)
        hub.maintain()
        for node in list(hub.nodes.values()):
            hub.revoke(node)


if __name__=='__main__':
    main()
