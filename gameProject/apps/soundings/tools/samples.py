"""Download public regression fixtures only, and validate exact bytes."""
import hashlib
from pathlib import Path
from urllib.request import urlopen

destination = Path(__file__).resolve().parents[1]/"build/samples"
destination.mkdir(parents=True,exist_ok=True)
iho = "https://raw.githubusercontent.com/iho-ohi/S-101-Test-Datasets/6fbc77360695ba75db9b460b604cb865caaaa8f4/S-101_Test_DataSets/cells/"
sources = [
    ("https://raw.githubusercontent.com/OSGeo/gdal/master/autotest/ogr/data/s57/1B5X02NE.000","ec45b93ffaf90d62f24ee698b867f549f9e566371a6236b783a96d343971a3dc"),
    (iho+"101AA00DS0011/8/101AA00DS0011.000","633f823fd42e8ba4b8072e1d2394213872fc3d6117441134a0fbe7c6347ccc61"),
    (iho+"101AA00DS0006/10/101AA00DS0006.000","847de5f6638a276f625cee0b491f803fd962e420706a5db085bffa8453c7c784"),
]
for url,digest in sources:
    path = destination / url.split("/")[-1]
    if path.exists():
        data = path.read_bytes()
    else:
        with urlopen(url,timeout=40) as response:
            data = response.read(1048576)
    if hashlib.sha256(data).hexdigest()!=digest:
        raise RuntimeError(f"Fixture checksum mismatch: {path}")
    path.write_bytes(data)
    print(path)

import json
for filename,(digest,url) in json.loads(Path(__file__).with_name("sources.json").read_text()).items():
    path=destination/filename
    if path.exists():
        data=path.read_bytes()
    else:
        with urlopen(url,timeout=90) as response:
            data=response.read(16*1024*1024)
    if hashlib.sha256(data).hexdigest()!=digest:
        raise RuntimeError(f"Fixture checksum mismatch: {path}")
    path.write_bytes(data)
