"""Private v1 streams. Control uses JSON lines and data uses bounded binary tails."""
import hashlib
import os
import json
from pathlib import Path
import re
import socket

MIB = 1024 * 1024
MAX_SCENE = 256 * MIB
MAX_LINE = 9 * MIB
MAX_PRODUCTS = 64 * MIB
CHUNK = 256 * 1024
PROTOCOL = 1
NODE = re.compile(r'[A-Za-z0-9_.-]{1,48}')
ASSET = re.compile(r'(?:component-[0-9]+|geometry-[0-9]+-[0-9]+|geometry_[0-9]+|prepare-[0-9]+)\.json')


def require(condition, message):
    if not condition:
        raise ValueError(message)


def line(value):
    data = json.dumps(value, separators=(',', ':'), ensure_ascii=False, allow_nan=False).encode()+b'\n'
    require(len(data) <= MAX_LINE, 'control packet exceeds limit')
    return data


def read(stream, limit=MAX_LINE):
    data = stream.readline(limit+1)
    if not data:
        raise EOFError('peer disconnected')
    require(len(data) <= limit and data.endswith(b'\n'), 'invalid control record')
    value = json.loads(data)
    require(isinstance(value, dict), 'expected control object')
    return value


def payload_size(response):
    sizes = response.get('payload_sizes', [])
    require(isinstance(sizes,list) and len(sizes)<=256 and
            all(type(n) is int and 0<n<=16*MIB for n in sizes) and sum(sizes)<=MAX_PRODUCTS,
            'invalid binary product sizes')
    return sum(sizes)


def transfer(source, write, size, digest=None):
    while size:
        chunk = source.read(min(size, CHUNK))
        if not chunk:
            raise EOFError('truncated data block')
        if digest is not None:
            digest.update(chunk)
        write(chunk)
        size -= len(chunk)


def fingerprint(path):
    digest = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda:f.read(CHUNK),b''):
            digest.update(chunk)
    return digest.hexdigest()


def close_link(sock):
    try:
        sock.shutdown(socket.SHUT_RDWR)
    except OSError:
        pass


def descriptors(message):
    if 'initial' in message:
        yield message['initial']
    else:
        if 'resume' in message:
            yield message['resume']
        yield from message.get('prefix',[])
        yield message['descriptor']


class SceneSender:
    """Each connection owns one immutable component namespace. Never send a host path."""
    def __init__(self):
        self.known = {}
        self.current = None
        self.bytes = 0

    def send(self, sock, message, lease, *, links=None):
        files = {}
        for desc in descriptors(message):
            path = Path(desc['checkpoint_file'])
            require(path.is_absolute() and ASSET.fullmatch(path.name), 'invalid geometry name')
            desc['checkpoint_file'] = path.name
            # Only the optional render-page catalog uses world_assets.
            # Sensor materials, textures and occupancy are in the checkpoint.
            desc.pop('world_assets',None)
            require('local_cloud' not in desc,'local-only presentation resource on measurement lane')
            # A failed topology transaction may reuse a prepare filename.
            transient=path.name.startswith('prepare-')
            if path == self.current and not transient:
                continue
            self.current = path
            require(not path.is_symlink() and path.stat().st_size<=MAX_SCENE, 'invalid geometry size')
            refs = set()
            if path.name.startswith('geometry-'):
                manifest = json.loads(path.read_bytes())
                require(manifest['format']=='voxel-live-geometry-v1', 'unknown geometry format')
                refs.update(manifest['earth_refs'].values())
                for item in manifest['checkpoint']['objects']:
                    refs.add(item['volume_ref'])
                    if 'appearance_ref' in item:
                        refs.add(item['appearance_ref'])
            require(len(refs)<=2048 and all(type(k) is int and k>0 for k in refs), 'invalid component list')
            parts = [path]+[path.with_name(f'component-{k}.json') for k in sorted(refs)]
            total = 0
            for part in parts:
                require(not part.is_symlink() and part.is_file(), 'missing scene resource')
                size = part.stat().st_size
                total += size
                require(total<=MAX_SCENE, 'scene revision exceeds limit')
                if transient or part not in self.known:
                    self.known[part] = fingerprint(part)
                    files[part.name] = (part, size, self.known[part])
            # Retain only the most recently referenced component set.
            self.known = {part:self.known[part] for part in parts}
            if len(self.known)>2049:
                raise ValueError('component limit')
            desc['_keep'] = [p.name for p in parts]
        meta = [[name,size,digest] for name,(_,size,digest) in files.items()]
        require(len(meta)<=2049 and sum(entry[1] for entry in meta)<=MAX_SCENE,'batch exceeds transfer limit')
        # A grant lives until the worker acknowledges this exact packet.
        # Only immutable live components are eligible. Keep the regular byte
        # stream for remote agents, checkpoints and cross-device directories.
        grant = {}
        if links is not None and files:
            for name,(part,_,_) in files.items():
                if not name.startswith('component-'):
                    continue
                try:
                    os.link(part, links/name, follow_symlinks=False)
                    grant[name] = links.name
                except OSError:
                    continue
        packet = dict(lease=lease, body=message, assets=meta)
        if grant:
            packet['shared_components']=grant
        sock.sendall(line(packet))
        for name,(part,size,_) in files.items():
            if name in grant:
                continue
            with part.open('rb') as data:
                transfer(data,sock.sendall,size)
            self.bytes += size


def receive_scene(stream, packet, folder, local_root=None):
    entries = packet['assets']
    require(isinstance(entries,list) and len(entries)<=2049,'component limit')
    total=0
    seen=set()
    for name,size,expected in entries:
        require(name not in seen,'duplicate snapshot file')
        seen.add(name)
        require(ASSET.fullmatch(name) and type(size) is int and 0<size<=MAX_SCENE,'invalid asset')
        total+=size
        require(total<=MAX_SCENE,'revision exceeds limit')
        target=folder/name
        tmp=folder/'incoming.tmp'
        grant=packet.get('shared_components',{}).get(name)
        if grant is not None:
            require(local_root is not None and name.startswith('component-') and
                    isinstance(grant,str) and re.fullmatch(r'pages-[a-z0-9_]{8,64}',grant),
                    'invalid local page grant')
            directory=local_root/grant
            source=directory/name
            require(not directory.is_symlink() and not source.is_symlink() and
                    source.is_file() and source.stat().st_size==size,'invalid local page')
            os.link(source,tmp,follow_symlinks=False)
            actual=fingerprint(tmp)
        else:
            digest=hashlib.sha256()
            with tmp.open('xb') as f:
                transfer(stream,f.write,size,digest)
            actual=digest.hexdigest()
        require(actual==expected,'snapshot checksum mismatch')
        tmp.replace(target)
    message=packet['body']
    keep=None
    for desc in descriptors(message):
        name=desc['checkpoint_file']
        require(ASSET.fullmatch(name) and (folder/name).is_file(),'unavailable checkpoint')
        if '_keep' in desc:
            keep=set(desc.pop('_keep'))
            require(name in keep and len(keep)<=2049 and all(ASSET.fullmatch(p) for p in keep),'invalid retention set')
        desc['checkpoint_file']=str(folder/name)
    if keep is not None:
        for part in folder.iterdir():
            if ASSET.fullmatch(part.name) and part.name not in keep:
                part.unlink()
    return message
