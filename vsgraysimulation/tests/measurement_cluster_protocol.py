"""Local protocol tests, independent of Vulkan, Qt, the service and credentials."""
import contextlib
import io
import json
import os
from pathlib import Path
import socket
import sys
import tempfile
import threading
import types
import unittest

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools/measurement_cluster'))
from hub import Hub, Node, HEARTBEAT_TIMEOUT
from agent import Session, select_device
from protocol import SceneSender, line, payload_size, read, receive_scene


class ClusterTests(unittest.TestCase):
    def setUp(self):
        tmp=tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root=Path(tmp.name)
        self.node=self.root/'node'
        self.node.mkdir()
        self.sender=SceneSender()

    def test_device_choice(self):
        gpu=[dict(uuid='a',free_mib=2048,radar=False),dict(uuid='b',free_mib=4096,radar=True)]
        self.assertEqual(select_device(gpu,{},[],False),'b')
        self.assertEqual(select_device(gpu,{},['b'],False),'a')
        self.assertEqual(select_device(gpu,{},['b'],True),'b')
        self.assertEqual(select_device(gpu,{'a':(10,512),'b':(90,4096)},[],False),'a')
        with self.assertRaises(ValueError):
            select_device(gpu[:1],{},[],True)

    def test_load_and_maintenance(self):
        h=object.__new__(Hub)
        h.path=self.root/'hub.sock'
        h.draining=set()
        a=Node('a',2,{'vulkan'},None,channels={0:None,1:None},metrics={'gpu_pct':83})
        b=Node('b',1,{'vulkan'},None,channels={0:None},metrics={'gpu_pct':14})
        h.nodes=h.secrets={'a':a,'b':b}
        job=dict(backend='vulkan',ram=512)
        self.assertIs(h.preferred(job),b)
        a.radar=True
        self.assertIs(h.preferred(dict(job,requires_atomic=True)),a)
        b.available_mib=12
        self.assertIs(h.preferred(job),a)
        b.available_mib=2048
        policy=self.root/'hub.sock.drain'
        policy.write_text('b')
        h.draining=h.maintenance_policy()
        self.assertIs(h.preferred(job),a)
        policy.write_text('nonexistent')
        self.assertEqual(h.maintenance_policy(),{'b'})
        a.heartbeat-=HEARTBEAT_TIMEOUT
        self.assertIsNone(h.preferred(job))
        policy.unlink()
        h.draining=h.maintenance_policy()
        self.assertIs(h.preferred(job),b)
        b.active[0]=job
        self.assertIsNone(h.preferred(job))

    def manifest(self,revision,volume):
        name=self.root/f'geometry-{revision}-{revision}.json'
        data=dict(format='voxel-live-geometry-v1',earth_refs={'tile':1},
                  checkpoint=dict(objects=[dict(volume_ref=volume)]))
        name.write_bytes(line(data))
        for k in (1,volume):
            (self.root/f'component-{k}.json').write_bytes(line(dict(id=k)))
        return dict(checkpoint_file=str(name),world_assets='/world/visual-only')

    def packet(self,message):
        data=io.BytesIO()
        self.sender.send(types.SimpleNamespace(sendall=data.write),message,'test')
        data.seek(0)
        return read(data),data

    def test_snapshot_dedup_and_revision(self):
        init,stream=self.packet(dict(initial=self.manifest(1,2)))
        self.assertEqual(len(init['assets']),3)
        original=receive_scene(stream,init,self.node)['initial']
        self.assertNotIn('world_assets',original)
        self.assertEqual(Path(original['checkpoint_file']).parent,self.node)
        steady,stream=self.packet(dict(descriptor=dict(self.manifest(1,2),base_tick=2,changed_poses={})))
        self.assertFalse(steady['assets'])
        self.assertEqual(receive_scene(stream,steady,self.node)['descriptor']['base_tick'],2)
        update,stream=self.packet(dict(descriptor=self.manifest(2,3)))
        self.assertEqual({a[0] for a in update['assets']},{'geometry-2-2.json','component-3.json'})
        receive_scene(stream,update,self.node)
        self.assertFalse((self.node/'component-2.json').exists())
        self.assertTrue((self.node/'component-1.json').exists())

    def test_integrity_limits_and_traversal(self):
        packet,stream=self.packet(dict(initial=self.manifest(1,2)))
        packet['assets'][0][2]='bad'
        with self.assertRaisesRegex(ValueError,'checksum'):
            receive_scene(stream,packet,self.node)
        self.assertFalse((self.node/'geometry-1-1.json').exists())
        packet['assets'][0][0]='../escape.json'
        with self.assertRaises(ValueError):
            receive_scene(stream,packet,self.node)
        with self.assertRaises(ValueError):
            payload_size(dict(payload_sizes=[16*1024*1024]*5))
        with self.assertRaises(ValueError):
            read(io.BytesIO(b'{}'),64)

    def pair(self):
        a,b=socket.socketpair()
        for s in (a,b):
            self.addCleanup(s.close)
            s.settimeout(3)
        return a,b

    def reader(self,s):
        stream=s.makefile('rb')
        self.addCleanup(stream.close)
        return stream

    def test_old_lease_and_wrong_tick(self):
        for stale in [True,False]:
            owner,world=self.pair()
            conn,node=self.pair()
            assignment=dict(slot=1,epoch=7,generation='g')
            init=dict(assignment=assignment,initial=self.manifest(1,2))
            job=dict(socket=owner,stream=self.reader(owner),init=init)
            errors=[]
            def serve():
                try:
                    Hub.serve(None,job,types.SimpleNamespace(name='a',shared_pages=False),conn,self.reader(conn))
                except Exception as exc:
                    errors.append(str(exc))
            t=threading.Thread(target=serve,daemon=True)
            t.start()
            stream=self.reader(node)
            first=read(stream)
            receive_scene(stream,first,self.node)
            lease=first['lease']
            node.sendall(line(dict(lease=lease,reply=dict(ok=True,pid=2,assignment=assignment))))
            self.assertEqual(read(self.reader(world))['lease'],lease)
            task=dict(assignment,tick=77)
            world.sendall(line(dict(sequence=1,task=task,lease=lease,descriptor=self.manifest(1,2))))
            read(stream)
            node.sendall(line(dict(lease='old' if stale else lease,
                                   reply=dict(sequence=1,task=dict(task,tick=76),ok=True))))
            t.join(3)
            self.assertFalse(t.is_alive())
            self.assertEqual(errors,['stale compute response' if stale else 'stale result'])

    def test_cancel_during_worker_initialization(self):
        # A local sleeping stub never writes a ready record. Channel closure
        # must reap the process immediately instead of waiting for startup.
        exe=self.root/'worker'
        exe.write_text('#!/bin/sh\nexec sleep 60\n')
        exe.chmod(0o700)
        args=types.SimpleNamespace(service=exe,binary=exe.stat(),backends=['vulkan'],
            local_root=None,devices=[dict(uuid='gpu1',free_mib=2048,radar=True)],gpu_metrics={})
        session=Session(args,'session')
        conn,agent=self.pair()
        self.sender.send(conn,dict(initial=self.manifest(1,2),assignment=dict(backend='vulkan'),config={}), 'x')
        conn.shutdown(socket.SHUT_RDWR)
        with contextlib.closing(agent.makefile('rb')) as stream:
            session.run_job(agent,stream,self.node)
        self.assertTrue((self.node/'equipment.json').exists())
        self.assertFalse(session.children)


if __name__=='__main__':
    unittest.main()
