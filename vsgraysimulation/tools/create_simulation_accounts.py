"""Create a new private directory of service credential hashes and per-user tokens."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import secrets


def provision(folder, users):
    if not users or len(set(users)) != len(users) or any(
            not re.fullmatch('[a-z0-9][a-z0-9_-]{0,47}', user) for user in users):
        raise ValueError('Expected distinct lowercase account names (a-z, 0-9, _, -)')
    folder.mkdir(mode=0o700, parents=True, exist_ok=False)
    hashes = {}
    for user in users:
        token = secrets.token_urlsafe(32)
        with os.fdopen(os.open(folder/(user+'.token'), os.O_WRONLY|os.O_CREAT|os.O_EXCL, 0o600),'w') as output:
            output.write(token+'\n')
        hashes[user] = hashlib.sha256(token.encode()).hexdigest()
    with os.fdopen(os.open(folder/'accounts.json', os.O_WRONLY|os.O_CREAT|os.O_EXCL, 0o600),'w') as output:
        json.dump(hashes,output,indent=2)


if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path)
    parser.add_argument('users', nargs='+')
    args=parser.parse_args()
    provision(args.folder,args.users)
    print('Service file:',args.folder/'accounts.json')
    print('Distribute each private .token file separately. Do not store these files in Git.')
