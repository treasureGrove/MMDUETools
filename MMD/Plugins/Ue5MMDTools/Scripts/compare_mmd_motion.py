#!/usr/bin/env python3
"""比较工作台 MotionTrace 与 MMD 9.32 逐帧登记的首个模型物理骨骼。

默认零容差。返回 0 表示符合指定门限，1 表示超差，2 表示输入不完整。
--repeat 单独报告两份原版轨迹之间的差异，不改变对 UE 的判定。
"""
import argparse
import csv
import json
import math
from pathlib import Path
import statistics
import struct
import sys


class PMMReader:
    """PMM 2 小端格式。只读取首模型的关键帧和当前骨骼状态。"""

    def __init__(self, path):
        self.data = path.read_bytes()
        self.offset = 0

    def take(self, size):
        start = self.offset
        self.offset += size
        if size < 0 or self.offset > len(self.data):
            raise ValueError(f'PMM 在偏移 {start} 处截断或记录长度无效')
        return start

    def count(self):
        count, = struct.unpack_from('<i', self.data, self.take(4))
        if count < 0 or count > len(self.data) - self.offset:
            raise ValueError('PMM 记录数无效')
        return count

    def string(self):
        size = self.data[self.take(1)]
        start = self.take(size)
        return self.data[start:self.offset].decode('cp932')

    def physical_tracks(self, names, driven, last):
        self.take(55)
        if not self.data.startswith(b'Polygon Movie maker 0002') or self.data[54] == 0:
            raise ValueError('需要包含模型的 PMM 2 工程')
        self.take(1)  # 模型编号
        self.string()
        self.string()
        self.take(257)  # 文件路径和模型状态
        if [self.string() for _ in range(self.count())] != names:
            raise ValueError('PMM 首模型骨骼数量、顺序或名称与 UE 的 PMX 映射不同')
        morphs = self.count()
        for _ in range(morphs):
            self.string()
        ik = self.count()
        self.take(4 * ik)
        outside = self.count()
        self.take(4 * outside)
        self.take(22)  # 当前选择
        self.take(self.data[self.take(1)] + 8)  # 显示组、滚动位置、末帧

        initial = struct.Struct('<3i16x7f2x')
        added = struct.Struct('<4i16x7f2x')
        start = self.take(initial.size * len(names))
        count = self.count()
        extra = self.take(added.size * count)
        self.take(17 * morphs)
        self.take(21 * self.count())
        model_key_size = 14 + ik + 8 * outside
        self.take(model_key_size)
        self.take((4 + model_key_size) * self.count())
        state = self.take(31 * len(names))

        tracks = {}
        for bone in driven:
            frame, _, link, *value = initial.unpack_from(self.data, start + initial.size * bone)
            if frame != 0:
                raise ValueError(f'{names[bone]} 缺少初始帧')
            values = [checked_pose(value)]
            # 追加帧前驱指向同一根骨骼的上一节点，首节点回指初始骨骼槽。
            previous = bone
            while link:
                if not len(names) <= link < len(names) + count:
                    raise ValueError(f'{names[bone]} 关键帧链接越界')
                offset = extra + added.size * (link - len(names))
                number, frame, prev, following, *value = added.unpack_from(self.data, offset)
                if number != link or prev != previous:
                    raise ValueError(f'{names[bone]} 关键帧链损坏')
                if frame != len(values) or frame > last:
                    raise ValueError(f'{names[bone]} 应登记第 {len(values)} 帧，实际第 {frame} 帧')
                values.append(checked_pose(value))
                previous, link = link, following
            if len(values) != last + 1:
                raise ValueError(f'{names[bone]} 缺少第 {len(values)} 帧，需在原版逐帧登记物理骨骼')
            current = checked_pose(struct.unpack_from('<7f', self.data, state + 31 * bone))
            if difference(values[-1], current) != (0., 0.):
                raise ValueError(f'{names[bone]} 末帧关键帧与 PMM 当前姿态不同，需在片尾保存')
            tracks[bone] = values
        return tracks


def finite(value):
    return type(value) in (int, float) and math.isfinite(value)


def checked_pose(values):
    if not isinstance(values, (tuple, list)) or len(values) != 7 or not all(map(finite, values)):
        raise ValueError('骨骼变换必须含七个有限数值')
    size = math.hypot(*values[3:])
    if abs(size - 1) > .01:
        raise ValueError('骨骼旋转不是有效的单位四元数')
    return tuple(values[:3]) + tuple(v / size for v in values[3:])


def conjugate(q):
    return -q[0], -q[1], -q[2], q[3]


def multiply(a, b):
    x, y, z, w = a
    i, j, k, t = b
    return (w * i + x * t + y * k - z * j, w * j - x * k + y * t + z * i,
            w * k + x * j - y * i + z * t, w * t - x * i - y * j - z * k)


def local_pose(child, parent, ref):
    # 先把组件坐标还原为父骨局部坐标，再去除参考姿态。向量旋转必须保留长度。
    delta = tuple(c - p for c, p in zip(child[:3], parent[:3]))
    inv = conjugate(parent[3:])
    pos = multiply(multiply(inv, delta + (0.,)), parent[3:])
    x, y, z = (p - r for p, r in zip(pos[:3], ref[:3]))
    qx, qy, qz, qw = multiply(conjugate(ref[3:]), multiply(inv, child[3:]))
    return checked_pose((x / 8., z / 8., -y / 8., qx, qz, -qy, qw))


def difference(a, b):
    # 使用单位四元数的弦长，兼容 q 与 -q，避免 acos 在极小角度下损失精度。
    q, r = a[3:], b[3:]
    short, long = sorted((math.dist(q, r), math.dist(q, tuple(-v for v in r))))
    mm = 80. * math.dist(a[:3], b[:3])
    if not math.isfinite(mm):
        raise ValueError('位移差超出有限数值范围')
    return mm, math.degrees(4. * math.atan2(short, long))


def read_trace(path):
    with path.open(encoding='utf-8') as stream:
        header = json.loads(stream.readline())
        bones, last = header['bones'], header['last']
        if header['fps'] != 30 or type(last) is not int or last < 1:
            raise ValueError('需要 30 fps 且至少含两帧的 UE 轨迹')
        mapping = {}
        driven = []
        for index, bone in enumerate(bones):
            pmx, parent = bone['pmx'], bone['parent']
            if (type(pmx) is not int or type(parent) is not int or type(bone['driven']) is not bool
                    or type(bone['index']) is not int or bone['index'] != index
                    or (parent == -1) != (index == 0) or not -1 <= parent < index
                    or pmx < -1 or pmx in mapping):
                raise ValueError(f'UE 骨骼 {index} 映射错误')
            bone['ref'] = checked_pose(bone['ref'])
            if pmx >= 0:
                mapping[pmx] = index
            if bone['driven']:
                if pmx < 0 or parent < 0:
                    raise ValueError('物理驱动骨骼缺少 PMX 索引或父骨骼')
                driven.append(pmx)
        if not driven or sorted(mapping) != list(range(len(mapping))):
            raise ValueError('缺少物理骨骼或 PMX 索引不连续')
        names = [bones[mapping[i]]['name'] for i in range(len(mapping))]
        tracks = {pmx: [] for pmx in sorted(driven)}
        for enabled in (False, True):
            for frame in range(last + 1):
                line = stream.readline()
                if not line:
                    raise ValueError(f'UE 缺少第 {frame} 帧，physics={enabled}')
                row = json.loads(line)
                if (row['physics'] is not enabled or type(row['frame']) is not int or row['frame'] != frame
                        or not finite(row['time']) or abs(row['time'] * 30 - frame) > .001
                        or len(row['pose']) != len(bones)):
                    raise ValueError(f'UE 第 {frame} 帧时间、顺序或骨骼数量错误，physics={enabled}')
                pose = [checked_pose(t) for t in row['pose']]
                if enabled:
                    for pmx in tracks:
                        index = mapping[pmx]
                        bone = bones[index]
                        tracks[pmx].append(local_pose(pose[index], pose[bone['parent']], bone['ref']))
        if stream.readline():
            raise ValueError('UE 轨迹片尾有多余记录')
        return names, tracks, last


def compare(names, last, reference, actual, limits):
    metrics = ('position_mm', 'rotation_deg')
    errors = {key: [] for key in metrics}
    first = None
    for frame in range(last + 1):
        for pmx, native in reference.items():
            values = difference(native[frame], actual[pmx][frame])
            for key, value in zip(metrics, values):
                errors[key].append((value, frame, pmx))
                if not first and value > limits[key]:
                    first = dict(frame=frame, pmx=pmx, bone=names[pmx], **dict(zip(metrics, values)))
    result = dict(passed=first is None, first_exceed=first)
    for key, samples in errors.items():
        worst, frame, pmx = max(samples, key=lambda s: s[0])
        qs = statistics.quantiles([s[0] for s in samples], n=100, method='inclusive')
        result[key] = dict(p50=qs[49], p95=qs[94], max=worst, frame=frame, pmx=pmx, bone=names[pmx],
                           over_limit=sum(value > limits[key] for value, _, _ in samples))
    return result


def write_errors(path, names, native, ue, repeat, last):
    with path.open('x', encoding='utf-8-sig', newline='') as stream:
        writer = csv.writer(stream)
        columns = ['frame', 'pmx', 'bone', 'ue_position_mm', 'ue_rotation_deg']
        if repeat is not None:
            columns.extend(['repeat_position_mm', 'repeat_rotation_deg'])
        writer.writerow(columns)
        for frame in range(last + 1):
            for pmx, track in native.items():
                name = names[pmx]
                if name.lstrip().startswith(('=', '+', '-', '@')):
                    name = "'" + name
                row = [frame, pmx, name, *difference(track[frame], ue[pmx][frame])]
                if repeat is not None:
                    row.extend(difference(track[frame], repeat[pmx][frame]))
                writer.writerow(row)


def describe(result):
    print(f"{result['frames']} 帧，{result['driven_bones']} 根物理骨骼，{result['samples']} 个样本")
    for label, report in [('UE 与原版', result), ('原版重复采样', result.get('repeat'))]:
        if not report:
            continue
        print(label, '通过' if report['passed'] else '超差')
        for key in ('position_mm', 'rotation_deg'):
            item = report[key]
            print(f"  {key} P50={item['p50']:.8g} P95={item['p95']:.8g} max={item['max']:.8g}"
                  f"，第 {item['frame']} 帧 {item['bone']}，门限 {result['limits'][key]:g}，超差 {item['over_limit']} 个")
        first = report['first_exceed']
        if first:
            print(f"  首个超差在第 {first['frame']} 帧 {first['bone']}，"
                  f"{first['position_mm']:.8g} mm，{first['rotation_deg']:.8g}°")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('trace', type=Path, help='工作台 MotionTrace JSONL')
    parser.add_argument('native', type=Path, help='原版 MMD 9.32 在片尾保存的 PMM 2')
    parser.add_argument('--repeat', type=Path, help='同一输入的第二份原版 PMM 2')
    parser.add_argument('--position-mm', type=float, default=0.)
    parser.add_argument('--rotation-deg', type=float, default=0.)
    parser.add_argument('--json', action='store_true')
    parser.add_argument('--csv', type=Path, help='逐帧逐骨误差明细，输出路径须不存在')
    args = parser.parse_args(argv)
    try:
        limits = dict(position_mm=args.position_mm, rotation_deg=args.rotation_deg)
        if any(not math.isfinite(x) or x < 0 for x in limits.values()):
            raise ValueError('门限必须是非负有限数值')
        names, ue, last = read_trace(args.trace)
        native = PMMReader(args.native).physical_tracks(names, ue, last)
        result = compare(names, last, native, ue, limits)
        result.update(frames=last + 1, driven_bones=len(ue), samples=(last + 1) * len(ue), limits=limits)
        repeat = None
        if args.repeat:
            repeat = PMMReader(args.repeat).physical_tracks(names, ue, last)
            result['repeat'] = compare(names, last, native, repeat, limits)
        if args.csv:
            write_errors(args.csv, names, native, ue, repeat, last)
    except (OSError, ValueError, OverflowError, TypeError, KeyError, IndexError) as exc:
        if args.json:
            print(json.dumps(dict(passed=False, error=str(exc))))
        else:
            print(f'无法比较，输入错误 {exc}', file=sys.stderr)
        return 2
    if args.json:
        print(json.dumps(result, allow_nan=False))
    else:
        describe(result)
    return 0 if result['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
