"""Infer renderer-only soil and rock weights and soften supported grass edges."""

import numpy as np
from scipy.ndimage import distance_transform_edt, gaussian_filter

from terrain_ground_boundary import smooth_range


def natural_ground(rgb, soil, rock, supplied_rock, excluded, grade, step, plants, clearance):
    # Keep the existing wall/road margins and respect all other exclusions.
    # Shadows and clipped black image edges are weak evidence for bare ground.
    red, green, blue = np.moveaxis(rgb.astype(np.float32) / 255., -1, 0)
    light = (red + green + blue) / 3.
    green_excess = green - .52 * (red + blue)
    wall, paving, _ = clearance
    protected = excluded | (np.minimum(wall, paving) < 1.25) | ~np.isfinite(grade)
    exposed = (plants.coverage < .02) & ~protected
    soil_sample = soil & exposed & (light > .13) & (green_excess < .054)
    rock_sample = rock & exposed & (light > .14) & (green_excess < .052)
    rock_evidence = rock_sample.astype(np.float32) * (.57 + .43 * smooth_range(grade, .39, 1.15))
    if supplied_rock is not None:
        rock_evidence[supplied_rock & ~protected] = 1.
    soil_evidence = soil_sample.astype(np.float32) * smooth_range(light, .13, .28)
    if supplied_rock is not None:
        soil_evidence[supplied_rock] = 0.
    bare = (soil_evidence > .34) | (rock_evidence > .49)
    shortened = np.zeros(bare.shape, dtype=bool)
    if bare.any():
        distance = distance_transform_edt(~bare, sampling=step).astype(np.float32) - .5 * step
        grass = ((plants.kind == 1) | (plants.kind == 2)) & ~protected
        # Grass retreats on its own side of an observed soil/rock boundary.
        # The original color and unsurveyed gaps still come from the ortho.
        edge = smooth_range(distance, .10, .69 + .28 * smooth_range(grade, .15, .85))
        shortened = grass & (edge < 1.)
        plants.coverage[shortened] *= .22 + .78 * edge[shortened]
        plants.canopy_height[shortened] *= .55 + .45 * edge[shortened]
    # One signed texture channel. Negative is soil, positive is rock and
    # neutral leaves the existing terrain material alone. Filter on the
    # shared ground grid before slicing tiles.
    material = gaussian_filter(rock_evidence - soil_evidence, max(.64, .24 / step), mode='nearest')
    material[protected] = 0.
    report = {
        'soil_evidence_m2': round(float(np.count_nonzero(soil_evidence > .34)) * step**2, 2),
        'rock_evidence_m2': round(float(np.count_nonzero(rock_evidence > .49)) * step**2, 2),
        'grass_transition_m2': round(float(np.count_nonzero(shortened)) * step**2, 2),
    }
    return material, report


def pack_natural_ground(material):
    return np.clip(np.rint(128. + 127. * material), 1., 255.).astype(np.uint8)
