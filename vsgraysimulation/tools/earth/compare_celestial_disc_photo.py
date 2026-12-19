"""Compare perihelion and aphelion solar discs using a photograph and native Earth captures."""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont
from scipy.optimize import least_squares

from analyze_celestial_capture import FONT


def fitted_limb(x, y):
    def residual(circle):
        cx, cy, radius = circle
        return np.hypot(x - cx, y - cy) - radius

    return least_squares(residual, [1420, 1400, 1160], loss='soft_l1').x


def photograph(path):
    image = Image.open(path).convert('RGB')
    red = np.asarray(image)[:, :, 0]
    if image.size != (2844, 2844):
        raise ValueError(f'Expected the original Dumitriu half-disc composite: {path}')
    measurements = []
    for threshold in (25, 40, 65, 90):
        halves = []
        for left, right in [(120, 1330), (1510, 2720)]:
            columns = np.arange(left, right)
            mask = red[:, columns] > threshold
            usable = mask.sum(axis=0) > 8
            columns = columns[usable]
            mask = mask[:, usable]
            top = mask.argmax(axis=0)
            bottom = len(red) - 1 - mask[::-1].argmax(axis=0)
            circle = fitted_limb(np.r_[columns, columns], np.r_[top, bottom])
            halves.append(circle.tolist())
        measurements.append(dict(threshold_red_u8=threshold, near_xy_radius_px=halves[0],
                                 far_xy_radius_px=halves[1], ratio=halves[0][2] / halves[1][2]))
    return image, measurements


def simulated(path):
    image = Image.open(path).convert('RGB')
    luminance = np.asarray(image) @ [.2126, .7152, .0722]
    height, width = luminance.shape
    y, x = np.indices((height, width))
    radius = np.hypot(y - height * .5, x - width * .5)
    inner = np.median(luminance[radius < 38])
    outer = np.median(luminance[(radius > 108) & (radius < 140)])
    if inner <= outer + 5:
        raise ValueError(f'Weak disc/background contrast: {path}')
    threshold = .5 * (inner + outer)
    y, x = np.where((radius < 140) & (luminance > threshold))
    circle = [float(x.mean()), float(y.mean()), float(np.sqrt(x.size / np.pi))]
    return image, dict(center_xy_and_equivalent_radius_px=circle, display_gray_threshold_u8=float(threshold))


def square(image, circle, side):
    x, y = circle[:2]
    side = round(side)
    left = round(x - side / 2)
    top = round(y - side / 2)
    return image.crop((left, top, left + side, top + side)).resize((460, 460), Image.Resampling.LANCZOS)


def compare(photo_path, near_path, far_path, output):
    output.mkdir(exist_ok=True, parents=True)
    photo, sweep = photograph(photo_path)
    january, near = simulated(near_path)
    july, far = simulated(far_path)
    near_circle = near['center_xy_and_equivalent_radius_px']
    far_circle = far['center_xy_and_equivalent_radius_px']
    simulation_ratio = near_circle[2] / far_circle[2]
    photo_circle = sweep[1]['near_xy_radius_px']
    photo_panel = square(photo, photo_circle, 2.54 * photo_circle[2])
    # The same native-pixel crop preserves the two rendered discs' relative size.
    engine_side = 2.54 * near_circle[2]
    engine_panel = square(january, near_circle, engine_side)
    far_panel = square(july, far_circle, engine_side)
    engine_panel.paste(far_panel.crop((230, 0, 460, 460)), (230, 0))

    board = Image.new('RGB', (974, 660), (17, 23, 31))
    draw = ImageDraw.Draw(board)

    def label(x, y, text, size, color='#eaf2f7'):
        draw.text((x, y), text, fill=color, font=ImageFont.truetype(FONT, size))

    label(20, 12, '一月与七月的日盘', 30)
    label(20, 56, '每组左半为 1 月 2 日，右半为 7 月 5 日。以各组一月半径对齐，组内比例保留。', 18, '#bfcdd7')
    board.paste(photo_panel, (20, 102))
    board.paste(engine_panel, (494, 102))
    label(20, 572, '布加勒斯特实拍 · Andrei Dumitriu', 21)
    label(494, 572, '台北 · 地球测试程序', 21)
    ratios = [item['ratio'] for item in sweep]
    label(20, 619, f'照片拟合盘径比 {min(ratios):.3f}–{max(ratios):.3f}', 17)
    label(494, 619, f'显示像素等面积盘径比 {simulation_ratio:.3f}', 17)
    board.save(output / 'photo-vulkan-sun.jpg', quality=94, subsampling=0)
    result = dict(reference=photo_path.name, photo_method='Circle fits to top and bottom red-channel limb crossings.',
                  photo_sweep=sweep, captures=dict(near=near, far=far), engine_ratio=simulation_ratio)
    (output / 'photo-disc-measurements.json').write_text(json.dumps(result, indent=2) + '\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('photo_path', 'near_path', 'far_path', 'output'):
        parser.add_argument(name, type=Path)
    compare(**vars(parser.parse_args()))
