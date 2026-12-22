"""Regression tests for GIS region tiling. Run with PYTHONPATH=tools/earth."""
import unittest

from prepare_coastal_terrain import terrain_layout


class TerrainLayoutTests(unittest.TestCase):
    def test_dem_can_be_the_binding_limit(self):
        self.assertEqual(terrain_layout(1400, 5, 1, .6), (2, 700, 5, 701, 1167))
        self.assertEqual(terrain_layout(1200, 5, 1, .6), (2, 600, 5, 601, 1000))

    def test_shared_border_and_resolution(self):
        self.assertEqual(terrain_layout(1024, 4, 1, .25), (1, 1024, 4, 1025, 4096))
        self.assertEqual(terrain_layout(1600, 5, 1, .3), (2, 800, 5, 801, 2667))

    def test_existing_photo_limited_layout(self):
        self.assertEqual(terrain_layout(1200, 5, 1, .05), (6, 200, 5, 201, 4000))

    def test_impossible_layout_never_silently_downsamples(self):
        with self.assertRaises(ValueError):
            terrain_layout(1031, 1, 1, .6)


if __name__ == '__main__':
    unittest.main()
