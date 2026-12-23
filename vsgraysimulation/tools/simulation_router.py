"""Loopback gateway with pinned sessions and opt-in multi-node identities."""
import argparse
import asyncio
import hashlib
import json
from pathlib import Path
import re
import time

from aiohttp import ClientError, ClientSession, ClientTimeout, web

API = '/api/v1/'
LOGIN = API + 'sessions'


def load_nodes(config):
    data = json.loads(config.read_text())
    shared = data.get('shared_accounts') is True
    nodes, owners, users = {}, {}, {}
    for name, spec in data['nodes'].items():
        if not re.fullmatch('[A-Za-z0-9_-]{1,64}', name):
            raise ValueError('Invalid routing name')
        port = spec['port']
        if type(port) is not int or not 1 <= port <= 65535 or port in nodes:
            raise ValueError('A different local port is required for each compute node')
        nodes[port] = (name, spec.get('native_ipc') is True)
        for account, digest in json.loads((config.parent / spec['accounts_file']).read_text()).items():
            if (not re.fullmatch('[a-z0-9][a-z0-9_-]{0,47}', account)
                    or not re.fullmatch('[0-9a-f]{64}', digest)
                    or (account in users and (not shared or users[account] != digest))
                    or (digest in owners and owners[digest][0] != account)):
                raise ValueError('Invalid or duplicate account mapping')
            users[account] = digest
            owners.setdefault(digest, (account, {}))[1][name] = port
    if not nodes or not owners:
        raise ValueError('No assigned accounts')
    return nodes, owners


def error(status, code, message):
    return web.json_response(dict(code=code, message=message), status=status,
                             headers={'Cache-Control':'no-store'})


def create_app(config):
    nodes, owners = load_nodes(config)
    sessions = {}
    app = web.Application(client_max_size=24*1024*1024)
    pool = None

    async def connect(_):
        nonlocal pool
        async with ClientSession(timeout=ClientTimeout(total=30, connect=2),
                                 auto_decompress=False, skip_auto_headers={'Accept-Encoding'}) as client:
            pool = client
            yield

    async def route(request):
        local_port = request.transport.get_extra_info('sockname')[1]
        if (request.host not in ('localhost:' + str(local_port), '127.0.0.1:' + str(local_port))
                or request.headers.get('Origin', 'http://' + request.host) != 'http://' + request.host
                or request.headers.get('Sec-Fetch-Site') == 'cross-site'):
            return error(403, 'invalid_origin', '仅允许同源访问')
        path, method = request.path, request.method
        now = time.monotonic()
        for sid in [s for s, (_, deadline) in sessions.items() if deadline <= now]:
            del sessions[sid]
        headers = {k:v for k,v in request.headers.items() if k.lower().startswith('x-')
                   or k.lower() in ('content-type', 'idempotency-key', 'accept')}
        client = request.headers.get('X-Client-Id', '')
        login = path == LOGIN and method == 'POST'
        if login:
            auth = request.headers.get('Authorization', '')
            digest = hashlib.sha256(auth[7:].encode()).hexdigest()
            if not auth.startswith('Bearer ') or digest not in owners:
                return error(401,'account_required','请输入有效的仿真访问令牌')
            account, allowed = owners[digest]
            requested = request.headers.get('X-World-Node')
            if requested and requested not in allowed:
                return error(403,'node_forbidden','当前账号无权连接该节点')
            headers['Authorization'] = auth
            # Only initial discovery can pick another host. A bound session or
            # an explicitly addressed world is never redirected on failure.
            ports = [allowed[requested]] if requested else list(allowed.values())
        elif client in sessions:
            port = sessions[client][0]
            sessions[client] = (port, now+60)
            ports = [port]
        elif method == 'GET' and (path == API+'capabilities' or path in ('/', '/workspace', '/design', '/simulation',
                '/manager', '/display', '/models') or path.startswith(('/assets/','/model-thumbnails/'))):
            ports = list(nodes)
        else:
            return error(401,'session_required','请重新连接仿真服务')
        body = await request.read()
        for port in ports:
            name, native = nodes[port]
            if not native and 'native-preview' in path.split('/'):
                return error(409,'remote_display','远程节点请使用浏览器显控')
            endpoint = f'http://127.0.0.1:{port}' + request.raw_path
            try:
                async with pool.request(method, endpoint, data=body, headers=headers, allow_redirects=False) as res:
                    if res.content_type in ('application/vnd.voxel.avc-stream','text/event-stream'):
                        stream = web.StreamResponse(status=res.status,headers={
                            'Content-Type':res.content_type,'Cache-Control':'private, no-store','X-Accel-Buffering':'no'})
                        await stream.prepare(request)
                        async for chunk in res.content.iter_any():
                            await stream.write(chunk)
                        await stream.write_eof()
                        return stream
                    data = await res.read()
                    if login and res.status == 201:
                        info = json.loads(data)
                        if info.get('account') != account:
                            return error(502,'node_account','计算节点账号配置不一致')
                        if len(allowed)>1 and info.get('node') != name:
                            return error(502,'node_identity','场景节点标识不一致')
                        sessions[info['client_id']] = (port, time.monotonic()+60)
                        return web.json_response(dict(info, remote=not native, node=name, lobby_nodes=list(allowed)),status=201,
                                                 headers={'Cache-Control':'no-store'})
                    if res.status == 401 or (method == 'DELETE' and path == LOGIN+'/'+client):
                        sessions.pop(client, None)
                    outgoing = {k:v for k,v in res.headers.items() if k.lower().startswith('x-') or
                                k.lower() in ('content-type','cache-control','content-security-policy',
                                              'content-encoding','referrer-policy','content-disposition')}
                    return web.Response(body=data, status=res.status, headers=outgoing)
            except (ClientError, asyncio.TimeoutError):
                continue
        return error(503, 'node_offline', '计算节点不可用，任务未迁移')

    app.cleanup_ctx.append(connect)
    app.router.add_route('*','/{tail:.*}',route)
    return app


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('config',type=Path)
    parser.add_argument('--port',type=int,default=8765)
    args = parser.parse_args()
    if args.port in load_nodes(args.config)[0]:
        parser.error('Gateway cannot forward to itself')
    web.run_app(create_app(args.config), host='127.0.0.1',port=args.port,access_log=None,
                print=lambda line: print(line, flush=True))
