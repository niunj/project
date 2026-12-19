"""Prepare shared metric clearances for grass and ground shading."""

import numpy as np
from scipy.ndimage import distance_transform_edt


MIN_CLEARANCE_M = -.8
MAX_CLEARANCE_M = 1.6


def signed_clearance(mask, pixel_m):
    if not mask.any():
        return np.full(mask.shape, MAX_CLEARANCE_M, dtype=np.float32)
    if mask.all():
        return np.full(mask.shape, MIN_CLEARANCE_M, dtype=np.float32)
    # Samples are at cell centres. A boundary between two adjacent cells
    # is half a cell from each sample. Keep negative values inside.
    distance = distance_transform_edt(~mask, sampling=pixel_m).astype(np.float32)
    distance -= .5 * pixel_m
    interior = distance_transform_edt(mask, sampling=pixel_m)
    distance[mask] = .5 * pixel_m - interior[mask]
    return np.clip(distance, MIN_CLEARANCE_M, MAX_CLEARANCE_M, out=distance)


def clearance_fields(buildings, pavement, modeled, pixel_m):
    return tuple(signed_clearance(mask, pixel_m) for mask in (buildings, pavement, modeled))


def smooth_range(value, start, end):
    t = np.clip((value - start) / (end - start), 0., 1.)
    return t * t * (3. - 2. * t)


def trim_vegetation(cover, wall, pavement):
    # Short grass can approach walls and curbs. Tall leaves and shrub crowns
    # need room for their lateral spread. Never add cover where none existed.
    spread = smooth_range(cover.canopy_height, .24, 1.15)
    room = np.minimum(smooth_range(wall, .10, .64 + .64 * spread),
                      smooth_range(pavement, .07, .42 + .57 * spread))
    cover.coverage *= room
    cover.canopy_height *= .56 + .44 * room
    hidden = cover.coverage < .02
    cover.coverage[hidden] = 0.
    cover.canopy_height[hidden] = 0.
    cover.kind[hidden] = 0
    cover.confidence[hidden] = 0.


def pack_clearance(distance):
    scale = MAX_CLEARANCE_M - MIN_CLEARANCE_M
    return np.rint(np.clip((distance - MIN_CLEARANCE_M) / scale, 0., 1.) * 255.).astype(np.uint8)
