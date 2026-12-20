"""在 Scripts 目录执行 python -B -m unittest test_compare_mmd_motion。"""
from contextlib import redirect_stdout
import csv
import io
import json
import math
from pathlib import Path
import struct
from tempfile import TemporaryDirectory
import unittest

import compare_mmd_motion as motion


IDENTITY = (0, 0, 0, 0, 0, 0, 1)


def pmm(last=2, current=2, prev=1):
    # 最小 PMM 2 首模型。初始位移非零，两个追加帧，最后保存一份独立的当前姿态。
    data = bytearray(b'Polygon Movie maker 0002'.ljust(54, bytes(1)))
    data += bytes([1, 0, 0, 0]) + bytes(257)
    data += struct.pack('<iB4s', 1, 4, b'Hair')
    data += bytes(12 + 22 + 1 + 8)
    data += struct.pack('<3i16x7f2x', 0, 0, 1, 1, 0, 0, 0, 0, 0, 1)
    data += struct.pack('<i', 2)
    data += struct.pack('<4i16x7f2x', 1, 1, 0, 2, 1.5, 0, 0, 0, 0, 0, 1)
    data += struct.pack('<4i16x7f2x', 2, last, prev, 0, last, 0, 0, 0, 0, 0, -1)
    data += bytes(4 + 14 + 4)
    data += struct.pack('<7f3x', current, 0, 0, 0, 0, 0, 1)
    return data


class MotionTests(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.native = Path(folder.name) / 'native.pmm'
        self.native.write_bytes(pmm())
        self.trace = Path(folder.name) / 'motion.jsonl'
        bones = [dict(index=0, parent=-1, pmx=-1, ref=IDENTITY, name='', driven=False),
                 dict(index=1, parent=0, pmx=0, ref=(3, 0, 0, 0, 0, 0, 1), name='Hair', driven=True)]
        self.rows = [dict(fps=30, last=2, bones=bones)]
        for enabled in (False, True):
            for frame in range(3):
                pose = [IDENTITY, [11 + 4 * frame, 0, 0, 0, 0, 0, 1]]
                self.rows.append(dict(physics=enabled, frame=frame, time=frame / 30, pose=pose))

    def check_cli(self, expected, *args):
        self.trace.write_text('\n'.join(map(json.dumps, self.rows)), encoding='utf-8')
        output = io.StringIO()
        with redirect_stdout(output):
            status = motion.main([str(self.trace), str(self.native), '--json', *args])
        self.assertEqual(status, expected, output.getvalue())
        report = json.loads(output.getvalue())
        self.assertEqual(report['passed'], expected == 0)
        return report

    def test_initial_pose_and_quaternion_sign(self):
        result = self.check_cli(0, '--repeat', str(self.native))
        self.assertTrue(result['repeat']['passed'])
        self.assertEqual(result['samples'], 3)
        self.assertEqual(result['rotation_deg']['max'], 0.)

    def test_tolerance_and_worst(self):
        self.rows[-1]['pose'][1][0] += 1
        self.rows[-2]['pose'][1][3:] = [0, 0, 1, 0]
        result = self.check_cli(1)
        self.assertEqual(result['position_mm']['max'], 10.)
        self.assertEqual(result['position_mm']['frame'], 2)
        self.assertEqual(result['position_mm']['over_limit'], 1)
        self.assertEqual(result['rotation_deg']['max'], 180.)
        self.assertEqual(result['first_exceed']['frame'], 1)
        self.check_cli(0, '--position-mm', '10', '--rotation-deg', '180')
        self.check_cli(2, '--position-mm', 'nan')

    def test_csv_includes_repeat_and_does_not_replace(self):
        path = self.trace.with_suffix('.csv')
        self.rows[-1]['pose'][1][0] += 1
        self.check_cli(1, '--csv', str(path), '--repeat', str(self.native))
        with path.open(encoding='utf-8-sig', newline='') as stream:
            rows = list(csv.DictReader(stream))
        self.assertEqual(len(rows), 3)
        self.assertEqual(rows[-1]['bone'], 'Hair')
        self.assertEqual(float(rows[-1]['ue_position_mm']), 10.)
        self.assertEqual(float(rows[-1]['repeat_position_mm']), 0.)
        before = path.read_bytes()
        self.check_cli(2, '--csv', str(path))
        self.assertEqual(before, path.read_bytes())

    def test_rotated_parent_and_axis_mapping(self):
        parent = (2, 3, 4, 0, 0, 1, 0)
        child = (-9, -13, 28, 0, 0, 1, 0)
        self.assertEqual(motion.local_pose(child, parent, (3, 0, 0, 0, 0, 0, 1)),
                         (1, 3, -2, 0, 0, 0, 1))
        q = math.sqrt(.5)
        rotated = motion.local_pose((0, 0, 0, 0, q, 0, q), IDENTITY, IDENTITY)
        self.assertAlmostEqual(rotated[5], -q)
        self.assertAlmostEqual(motion.difference(rotated, IDENTITY)[1], 90.)

    def test_pmm_incomplete(self):
        for payload in (pmm(last=3), pmm(prev=0), pmm(current=0), pmm()[:-1]):
            with self.subTest(length=len(payload)):
                self.native.write_bytes(payload)
                self.check_cli(2)

    def test_ue_incomplete(self):
        self.rows[1]['time'] = .01
        self.check_cli(2)
        self.rows[1]['time'] = 0.
        self.rows[0]['bones'][1]['name'] = 'Face'
        self.check_cli(2)
        self.rows[0]['bones'][1]['name'] = 'Hair'
        self.rows[-1]['frame'] = 1
        self.check_cli(2)
        self.rows.pop()
        self.check_cli(2)


if __name__ == '__main__':
    unittest.main()
