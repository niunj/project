#!/usr/bin/env python3
"""Check the actual published Taipei GPU volume via both production status endpoints."""
import argparse
import hashlib
import json
import struct
import time
from urllib.request import Request, urlopen

from validate_simulation_service import Client, wait


def validate(origin, inspect_clients=None):
    controller = Client(origin)
    reader = Client(origin)

    def job(result):
        def finished():
            state = controller.request('/jobs/' + result['job_id'])
            assert state['state'] != 'failed', state
            return state if state['state'] == 'succeeded' else None
        wait(finished, timeout=180, tick=controller.renew)

    try:
        run = controller.request('/runs', {'project_id': 'taipei-coast', 'published_revision_id': 'initial'}, expected=202)
        job(run)
        path = '/runs/' + run['run_id']
        clock = controller.lease(run, 'run_control')
        controller.lease(run, 'world')  # headless task lifetime is independent of display leases

        def command(name):
            job(controller.request(path + '/commands', {'expected_generation_id': run['generation_id'],
                'control_lease_id': clock, 'command': name}, expected=202))

        def field(client, status):
            cloud = status['local_cloud']
            url = client.origin + path + '/local-cloud/' + cloud['generation'] + '/' + cloud['revision']
            with urlopen(Request(url, headers={'X-Client-Id': client.id}), timeout=10) as response:
                raw = response.read()
            nx, ny, nz = cloud['shape_xyz']
            assert len(raw) == nx*ny*nz*16 == cloud['bytes']
            assert hashlib.sha256(raw).hexdigest() == cloud['sha256']
            centre = ((nz//2*ny + ny//2)*nx + nx//2)*16
            assert struct.unpack_from('<f', raw, centre+4)[0] == cloud['centre_liquid_kg_m3']
            return cloud

        def advance():
            before = controller.request(path)
            command('play')
            wait(lambda: int(controller.request(path)['clock']['tick']) >= int(before['clock']['tick'])+12,
                 tick=controller.renew)
            command('pause')
            after = controller.request(path)
            assert after['state'] == 'paused'
            assert int(after['local_cloud']['revision']) > int(before['local_cloud']['revision'])
            assert after['local_cloud']['sha256'] != before['local_cloud']['sha256']
            return after

        initial = field(controller, controller.request(path))
        after = advance()
        qt = controller.request(path + '/native-preview')
        browser = reader.request(path)
        assert qt['clock'] == browser['clock'] == after['clock']
        assert field(controller, qt) == field(reader, browser) == after['local_cloud']
        time.sleep(.45)
        repeated = reader.request(path)
        assert repeated['clock'] == after['clock']
        assert field(reader, repeated) == after['local_cloud']
        if inspect_clients:
            inspect_clients(origin, run, after, controller.renew)
        final = advance()
        field(controller, final)
        command('stop')
        return {'initial': initial, 'paused_tick': after['tick'], 'paused': after['local_cloud'],
                'no_view_tick': final['tick'], 'no_view_field': final['local_cloud']}
    finally:
        reader.close()
        controller.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('origin')
    print(json.dumps(validate(parser.parse_args().origin), indent=2))
