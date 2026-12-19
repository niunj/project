"""Linear float image interchange for native and Cycles captures."""
import numpy as np


def read_pfm(path):
    with path.open("rb") as stream:
        channels = {"PF": 3, "Pf": 1}[stream.readline().decode().strip()]
        width, height = map(int, stream.readline().split())
        scale = float(stream.readline())
        dtype = "<f4" if scale < 0 else ">f4"
        pixels = np.fromfile(stream, dtype=dtype).reshape(height, width, channels)
        return pixels[::-1] * abs(scale)


def write_pfm(path, pixels):
    height, width, channels = pixels.shape
    with path.open("wb") as stream:
        stream.write(f"{'PF' if channels == 3 else 'Pf'}\n{width} {height}\n-1\n".encode())
        pixels[::-1].astype("<f4").tofile(stream)
