"""Estimate and remove baked ortho shade while retaining source texel detail."""

import os

import numpy as np
from PIL import Image, ImageFilter
from rasterio.enums import Resampling
from rasterio.transform import from_origin
from rasterio.warp import reproject
from scipy.ndimage import binary_opening, distance_transform_edt, gaussian_filter, label, maximum_filter


def shade_gain(rgb, labels, built, grade, step, elevated=None, protected=None):
    """Estimate a chart-wide exposure gain from nearby lit examples of each surface."""
    channels = rgb.astype(np.float32) / 255.
    light = .2126 * channels[..., 0] + .7152 * channels[..., 1] + .0722 * channels[..., 2]
    chroma = channels.max(axis=2) - channels.min(axis=2)
    cool = channels[..., 2] - channels[..., 0]
    caster = built if elevated is None else built | elevated
    gain = np.ones(light.shape, dtype=np.float32)
    if not caster.any():
        return gain

    # Constrain the inferred shadow to the vicinity of sourced structures or
    # measured above-ground objects. Bare rock, roofs and water are protected.
    distance = distance_transform_edt(~caster, sampling=step).astype(np.float32)
    # In a DSM the building edge often covers the adjacent ground in a
    # staircase. Use the planimetric outline to protect roofs. Height alone
    # is evidence of a possible caster, especially near facades.
    clear_ground = ~built & (grade < .31)
    if protected is not None:
        clear_ground &= ~protected
    measured = elevated is not None
    reliable = (np.clip((20. - distance) / 6., 0., 1.) if measured
                else .48 * np.clip((8. - distance) / 4., 0., 1.))
    near_concrete = distance_transform_edt(labels != 5, sampling=step) < 1.25 if np.any(labels == 5) else False
    for material, min_ratio, max_gain in ((4, .70, 1.94), (5, .73, 2.04), (0, .69, 1.82), (1, .70, 1.73)):
        if not measured and material in (0, 1):
            continue
        surface = labels == material
        if material == 5:
            # A cast shadow can make the concrete classifier miss part of
            # the same apron. Let the continuous light-coloured area supply
            # its reference while still excluding vegetation and bare rock.
            surface |= (labels == 0) & near_concrete & (distance < 9.) & (cool > .005)
        support = surface & clear_ground
        if material != 1:
            support &= chroma < .24
        if not np.any(support & (reliable > 0)):
            continue
        # Average before finding the lit reference so small bright objects and
        # lane markings cannot act as the exposure reference.
        sigma = max(.65 / step, 1.)
        area = gaussian_filter(support.astype(np.float32), sigma)
        average = gaussian_filter(light * support, sigma) / np.maximum(area, .01)
        ref = maximum_filter(np.where(area > .59, average, 0), size=2 * round(6. / step) + 1)
        ratio = light / np.maximum(ref, .05)
        # High-contrast dark material can be real. A cool shift in hardscape,
        # or direct proximity to a vertical caster, supports its removal.
        proximity = np.clip((9. - distance) / 5., 0., 1.)
        color_support = np.clip((cool + .045) / .105, .27, 1.) if material != 1 else 1.
        evidence = np.maximum(proximity, color_support)
        candidate = support & (ref > .27) & (ratio < min_ratio) & (reliable > 0)
        if material in (4, 5):
            candidate &= (cool > .013) | ((ratio < .54) & (distance < 3.5))
        if not measured:
            candidate &= (ratio < .64) & (cool > .01)
        if material == 0:
            candidate &= (cool > .008) | (distance < 2.3)
        # Require an area shadow rather than a single dark seam or kerb.
        broad = binary_opening(candidate, structure=np.array(((0, 1, 0), (1, 1, 1), (0, 1, 0))))
        if measured and material != 1:
            branches = candidate & (cool > .018) & (ratio < .61) & (distance < 11.)
            components, _ = label(branches, structure=np.ones((3, 3), dtype=bool))
            large = np.bincount(components.ravel()) >= max(3, round(.26 / step**2))
            large[0] = False
            broad |= large[components]
        candidate = broad
        if not candidate.any():
            continue
        strong = np.clip((.54 - ratio) / .18, 0., 1.) * np.clip((cool - .018) / .045, 0., 1.)
        upper = max_gain + .62*strong if material in (4, 5) else max_gain
        desired = np.clip(.89 / np.maximum(ratio, .12), 1., upper)
        local = np.clip((min_ratio - ratio) / .16, 0., 1.) * reliable * evidence
        # Smooth the correction itself, retaining the high frequency image.
        # Normalising prevents dark shoulders where two material labels meet.
        footprint = max(.23 / step, .55)
        amount = gaussian_filter(candidate.astype(np.float32), footprint)
        correction = gaussian_filter((desired - 1.) * local * candidate, footprint)
        correction *= np.minimum(1., amount * 3.) / np.maximum(amount, .10)
        gain = np.maximum(gain, 1. + correction * support)
    return gain


def restore_albedo(rgb, gain):
    """Apply the estimate in image exposure space and protect bright pigments."""
    value = rgb.astype(np.float32)
    light = .2126 * value[..., 0] + .7152 * value[..., 1] + .0722 * value[..., 2]
    # Apply a common exposure increment to the still-visible texel colours.
    # Hold white/yellow paint and bright specular source samples out.
    paint = np.maximum(np.clip((light - 141.) / 64., 0., 1.),
                       np.clip((np.minimum(value[..., 0], value[..., 1]) - value[..., 2] - 30.) / 45., 0., 1.))
    correction = (gain - 1.) * (1. - paint)
    exposed = value + (value + 14.025) * correction[..., None]
    # Skylight leaves a blue cast in washed-out shadows after exposure
    # matching. Remove only part of the excess, keeping the local hue.
    cool = np.clip(value[..., 2] - value[..., 0], 0., 32.) * correction
    exposed += cool[..., None] * np.array((.32, .05, -.56), dtype=np.float32)
    return np.rint(exposed.clip(0., 255.)).astype(np.uint8)


def write_albedo(output, root, original_root, imagery, descriptions, gain, paved, grid, crs):
    output.mkdir()
    preview_side = min(256, int((16 * 1024**2 / (4 * len(imagery['assets'])))**.5))
    for asset in imagery['assets']:
        tile = descriptions[asset['id']]
        x0, z0, x1, z1 = (tile[key] for key in ('min_x', 'min_z', 'max_x', 'max_z'))
        high = None
        for key in ('path', 'detail_path', 'medium_path', 'low_path'):
            if key not in asset and key != 'low_path':
                continue
            if key == 'low_path':
                image = high.resize((min(high.width, preview_side), min(high.height, preview_side)),
                                    Image.Resampling.LANCZOS)
                image.save(output / f'{asset["id"]}-{key}.png', compress_level=3)
            else:
                source = (original_root / asset[key]).resolve(strict=True)
                with Image.open(source) as original:
                    image = original.convert('RGB')
                w, h = image.size
                extent = from_origin(x0, -z0, (x1-x0)/w, (z1-z0)/h)
                page_gain = np.ones((h, w), dtype=np.float32)
                reproject(gain, page_gain, src_crs=crs, src_transform=grid,
                          dst_crs=crs, dst_transform=extent, dst_nodata=1., resampling=Resampling.bilinear)
                pavement = np.zeros((h, w), dtype=np.uint8)
                if key == 'path':
                    reproject(paved, pavement, src_crs=crs, src_transform=grid, dst_crs=crs, dst_transform=extent,
                              resampling=Resampling.bilinear)
                if np.max(page_gain) < 1.008 and not np.any(pavement):
                    asset[key] = os.path.relpath(source, root)
                    if key == 'path':
                        high = image
                    continue
                image = Image.fromarray(restore_albedo(np.asarray(image), page_gain))
                if key == 'path':
                    # Reconstruct local edge contrast at the original survey
                    # sampling without manufacturing higher-res road markings.
                    crisp = image.filter(ImageFilter.UnsharpMask(radius=.85, percent=36, threshold=2))
                    image = Image.composite(crisp, image, Image.fromarray(pavement))
                    high = image
                image.save(output / f'{asset["id"]}-{key}.png', compress_level=3)
            asset[key] = f'{output.name}/{asset["id"]}-{key}.png'
