# SPDX-License-Identifier: GPL-3.0-or-later
"""Unpacks InstallShield 5 cabinets (single volume, header inside data1.cab).

  iscab.py <data1.cab> [<output folder>]     without a folder, only lists
"""
import struct, sys, zlib
from pathlib import Path


def entries(b):
    if b[:4] != b'ISc(':
        raise ValueError('not an InstallShield cabinet')
    version, _, desc = struct.unpack_from('<III', b, 4)
    major = (version >> 12) & 15
    if major not in (0, 5):
        raise ValueError('unsupported InstallShield version %d' % major)
    text = lambda o: b[o:b.index(b'\0', o)].decode('latin1')
    table, = struct.unpack_from('<I', b, desc + 12)
    ndirs, = struct.unpack_from('<I', b, desc + 28)
    nfiles, = struct.unpack_from('<I', b, desc + 40)
    base = desc + table
    offsets = struct.unpack_from('<%dI' % (ndirs + nfiles), b, base)
    dirs = [text(base + o) for o in offsets[:ndirs]]
    for o in offsets[ndirs:]:
        name, folder, flags, size, packed = struct.unpack_from('<IIHII', b, base + o)
        data, = struct.unpack_from('<I', b, base + o + 38)
        if flags & 8:                       # a blank entry; its name points nowhere
            continue
        yield dirs[folder], text(base + name), flags, size, packed, data


def content(b, flags, size, packed, data):
    if flags & 2:
        raise ValueError('scrambled files are not supported')
    if not flags & 4:
        return b[data:data + size]
    out, at, end = bytearray(), data, data + packed
    while at < end:
        n, = struct.unpack_from('<H', b, at)
        out += zlib.decompressobj(-15).decompress(b[at + 2:at + 2 + n])
        at += 2 + n
    if len(out) != size:
        raise ValueError('damaged file: %d of %d bytes' % (len(out), size))
    return bytes(out)


def unpack(cab, folder):
    b, folder = Path(cab).read_bytes(), Path(folder).resolve()
    for d, name, flags, size, packed, data in entries(b):
        if not data:                        # listed but not in the cabinet
            continue
        target = (folder / d.replace('\\', '/') / name).resolve()
        if folder not in target.parents:
            raise ValueError('unsafe name ' + name)
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(content(b, flags, size, packed, data))


if __name__ == '__main__':
    if len(sys.argv) > 2:
        unpack(sys.argv[1], sys.argv[2])
    else:
        for e in entries(Path(sys.argv[1]).read_bytes()):
            print(e)
