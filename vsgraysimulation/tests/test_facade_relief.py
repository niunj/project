"""Display-only roof reconstruction from the paired-triangle OBJ exporter."""
from pathlib import Path
from tempfile import TemporaryDirectory
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools' / 'earth'))
from compile_facade_relief import roof_caps, roof_folds, window_components
import numpy as np


class WindowKit(unittest.TestCase):
    def test_reusable_casements(self):
        root = Path(__file__).resolve().parents[1] / 'models/Environment/ModularUrbanApartments'
        kit = root / 'modular_urban_apartments_facade_2k.gltf'
        if not kit.is_file():
            self.skipTest("optional facade kit is not installed")
        recipe = window_components(kit, root)
        self.assertEqual(set(recipe['maps']), {'color', 'normal', 'orm'})
        self.assertEqual(len(recipe['frames']), 2)
        parts = recipe['fittings']
        self.assertEqual(set(parts['maps']), {'color', 'normal', 'orm'})
        for path in parts['maps'].values():
            self.assertTrue((root / path).is_file())
        self.assertEqual(len(parts['alternates']), 2)
        for mesh in [*recipe['frames'], *parts['alternates'], parts['door'], parts['cornice'], parts['base']]:
            points = np.array(mesh['vertices'])
            indices = np.array(mesh['indices'])
            self.assertEqual(points.shape[1], 8)
            self.assertTrue(np.all(np.ptp(points[:, :3], axis=0) > .001))
            self.assertTrue(np.all(np.ptp(points[:, 6:], axis=0) > .001))
            np.testing.assert_allclose(np.linalg.norm(points[:, 3:6], axis=1), 1., atol=.002)
            self.assertEqual(indices.size % 3, 0)
            self.assertTrue(np.all((indices >= 0) & (indices < len(points))))
        self.assertGreater(len(recipe['frames'][1]['indices']), len(recipe['frames'][0]['indices']))


class RoofCaps(unittest.TestCase):
    def caps(self, height=2, faces='f 1 2 3\nf 2 1 4', material='roof'):
        with TemporaryDirectory() as directory:
            obj = Path(directory) / 'shell.obj'
            obj.write_text(f'v 0 {height} 0\nv 4 {height} 0\nv 0 1 2\nv 0 1 -2\n'
                           f'usemtl {material}\n{faces}\n')
            return roof_caps(obj)

    def test_signed_ridge_and_valley(self):
        self.assertEqual(self.caps()[0][2], [0.5, -0.5])
        self.assertEqual(self.caps(0.5)[0][2], [-0.25, 0.25])
        self.assertEqual(self.caps(faces='f 1/1 2/2 3/3\nf 1/1 2/2 4/4'), self.caps())

    def test_shared_panel_grid(self):
        # A sloping rectangle split diagonally. Every joint must span exactly
        # two metres, regardless of triangulation or vertex winding.
        corners = np.array([[0.,2.,0.], [2.,2.,0.], [2.,1.,2.], [0.,1.,2.]])
        normal = np.array([0.,2.,1.])/np.sqrt(5.)
        for faces in [([0,1,2],[2,3,0]), ([1,0,3],[3,2,1])]:
            cuts = {}
            for face in faces:
                for a,b in roof_folds(corners[face],normal,.5):
                    self.assertEqual(a[0], b[0])
                    for point in [a,b]:
                        self.assertAlmostEqual(point[1]+point[2]*.5, 2.)
                    cuts[a[0]]=cuts.get(a[0],0.)+abs(b[2]-a[2])
            self.assertEqual(cuts, {.25:2., .75:2., 1.25:2., 1.75:2.})
        self.assertFalse(list(roof_folds(corners[:3],np.array([0.,1.,0.]))))

    def test_no_false_caps(self):
        self.assertEqual(self.caps(1), [])
        self.assertEqual(self.caps(material='wall'), [])
        for faces in ['f 1 2 3', 'f 1 2 3\nf 1 2 3', 'f 1 2 3\nf 2 1 4\nf 1 2 3']:
            self.assertEqual(self.caps(faces=faces), [])


if __name__ == '__main__':
    unittest.main()
