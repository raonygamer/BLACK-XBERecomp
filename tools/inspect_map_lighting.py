#!/usr/bin/env python3
"""Inventory Xbox Unit v24 celestial textures and additive geometry.

These are structural candidates, not a classification of every mesh as a light.
Offsets refer to the unmodified Unit file. No game assets are written.
"""
import argparse
import json
import math
from pathlib import Path
import struct


def inspect(path):
    data = path.read_bytes()
    def u32(at):
        return struct.unpack_from('<I', data, at)[0]
    def vec(at, count=4):
        return list(struct.unpack_from('<' + 'f' * count, data, at))
    def fits(at, size):
        return 0 <= at <= len(data) and size <= len(data) - at
    if not fits(0, 0x94) or u32(0) != 24:
        return {'file': str(path), 'error': 'Unsupported Unit header'}
    textures = {}
    dictionary = u32(0x24)
    if fits(dictionary, 16) and data[dictionary:dictionary+8] == bytes.fromhex('d56420e0b74edfbc'):
        count = u32(dictionary + 8)
        table = dictionary + u32(dictionary + 12)
        if fits(table, count * 16):
            for i in range(count):
                at = dictionary + u32(table + i * 16 + 8)
                if fits(at, 0x68) and u32(at) == 0x40001:
                    textures[at] = data[at+0x44:at+0x64].split(b'\0')[0].decode('ascii', 'replace')
    def draws(at):
        result = []
        while fits(at, 48) and u32(at + 32) == 6:
            count = u32(at + 36)
            indices = at + struct.unpack_from('<i', data, at + 40)[0]
            high, low = vec(at, 3), vec(at + 16, 3)
            if not 3 <= count <= 1048576 or not fits(indices, count * 2):
                break
            if not all(math.isfinite(x) for x in high + low) or any(a < b for a, b in zip(high, low)):
                break
            result.append({'offset': hex(at), 'indices': count, 'minimum': low, 'maximum': high,
                           'center': [(a+b)/2 for a,b in zip(high,low)]})
            at += 48
        return result
    additive, celestial = [], []
    for at in range(48, len(data) - 64, 4):
        tag = u32(at)
        if tag in (0x0100050a, 0x0100150a):
            geometry = draws(at + 16)
            values = vec(at - 48) + vec(at - 32) + vec(at - 16, 1)
            if geometry and all(math.isfinite(x) for x in values):
                additive.append({'binding': hex(at), 'tag': hex(tag), 'color_start': values[:4],
                                 'color_end': values[4:8], 'range': values[8], 'draws': geometry})
        elif tag in (0x01001000, 0x01000000):
            texture = at + struct.unpack_from('<i', data, at + 4)[0]
            if textures.get(texture, '').lower() in ('moon', 'sun'):
                celestial.append({'texture': textures[texture], 'binding': hex(at), 'tag': hex(tag), 'draws': draws(at+16)})
    world = u32(4)
    bounds = {'minimum': vec(world, 3), 'maximum': vec(world+16, 3)} if fits(world, 32) else None
    return {'file': str(path), 'world_bounds': bounds, 'texture_names': sorted(set(textures.values())),
            'celestials': celestial, 'additive_materials': additive}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('assets', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    levels = []
    for level in sorted((args.assets / 'levels').glob('level_*')):
        units = [inspect(p) for p in sorted(level.glob('Unit_*.bin'))]
        # Stage formats differ from Unit v24; inventory them without interpreting
        # arbitrary floats as lighting settings.
        metadata = []
        for pattern in ('LevelDat.bin', 'stg_*/StLevel.bin', 'stg_*/StUnit*.bin'):
            for path in sorted(level.glob(pattern)):
                data = path.read_bytes()
                metadata.append({'file': str(path), 'bytes': len(data),
                                 'version': struct.unpack_from('<I', data)[0] if len(data) >= 4 else None})
        levels.append({'level': level.name, 'units': units, 'other_map_files': metadata})
        materials = [m for u in units for m in u.get('additive_materials', [])]
        celestial = [c for u in units for c in u.get('celestials', [])]
        far = [m for m in materials if m['range'] >= 1000]
        print(f"{level.name}: {len(units)} units, {len(materials)} additive materials, "
              f"{sum(len(m['draws']) for m in materials)} draws, "
              f"{len(celestial)} celestial bindings, {len(far)} materials with range >= 1000")
    args.output.write_text(json.dumps(levels, indent=2, allow_nan=False) + '\n')


if __name__ == '__main__':
    main()
