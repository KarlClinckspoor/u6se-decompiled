#!/usr/bin/env python3
"""List Savage Empire's objects and NPCs with their names and places, to design test sessions
(where the grenades, the clay or a given NPC are, for the debug commands' "go to x,y,z").

    python tools/se/objdump.py [-d GAMEDATA] [--save DIR] [--name SUBSTR] [--type HEX] [--npcs]

Reads the saved game (the game folder's SAVEGAME, or --save DIR): its OBJBLK* files (a 16-bit
count, then 8-byte records: status, x/y/z in 3 bytes, type and frame, quantity, quality; the
format GAME.EXE's OBJ_LoadArea reads) and OBJLIST (the NPCs: positions at 100h, types at 400h).
An object's name is LOOK.LZC's description of its tile, BASETILE[type] + frame, as GAME.EXE's
GetTileString finds it. Status bits 18h: 0 on the map, 08h in an inventory, 10h in a container
(x,y are then the holder's index), 18h readied.
"""
import argparse, os, struct, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import lzw  # noqa: E402

WHERE = {0: 'map', 0x08: 'inventory', 0x10: 'container', 0x18: 'readied'}


def gamefile(d, name):
    for f in os.listdir(d):
        if f.upper() == name.upper():
            return os.path.join(d, f)
    raise FileNotFoundError(name)


def lzc_entry(path, index):
    """entry index of an .lzc library (LZC.C): dword size, then dword offsets whose high byte is
    the type (1: Origin's LZW, the unpacked size first)"""
    d = open(path, 'rb').read()
    size = struct.unpack_from('<I', d, 0)[0]
    n = (struct.unpack_from('<I', d, 4)[0] & 0xFFFFFF) // 4 - 1
    offs = [struct.unpack_from('<I', d, 4 + 4 * i)[0] for i in range(n)]
    typ, start = offs[index] >> 24, offs[index] & 0xFFFFFF
    end = (offs[index + 1] & 0xFFFFFF) if index + 1 < n else size
    raw = d[start:end]
    if typ == 1:
        out = lzw.decompress(raw)
        raw = bytes(out[0] if isinstance(out, tuple) else out)
    return raw


class Names:
    def __init__(self, data):
        self.base = struct.unpack('<1024H', open(gamefile(data, 'BASETILE'), 'rb').read()[:2048])
        look = lzc_entry(gamefile(data, 'LOOK.LZC'), 0)
        self.look, i = [], 0
        while i + 2 <= len(look):
            tile = struct.unpack_from('<H', look, i)[0]
            j = look.index(b'\0', i + 2)
            self.look.append((tile, look[i + 2:j].decode('latin-1')))
            i = j + 1
            if tile >= 0x7ff:
                break

    def tile(self, t):
        for first, s in self.look:
            if first >= t:
                return s or 'nothing'
        return '?'

    def obj(self, typ, frame):
        return self.tile(self.base[typ & 0x3ff] + frame)


def records(path):
    d = open(path, 'rb').read()
    if len(d) < 2:
        return
    n = struct.unpack_from('<H', d, 0)[0]
    for k in range(n):
        r = d[2 + 8 * k:10 + 8 * k]
        if len(r) < 8:
            break
        status = r[0]
        x = r[1] | (r[2] & 0x03) << 8
        y = (r[2] >> 2) | (r[3] & 0x0F) << 6
        z = r[3] >> 4
        tf = struct.unpack_from('<H', r, 4)[0]
        yield k, status, x, y, z, tf & 0x3FF, tf >> 10, r[6], r[7]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('-d', '--data', default=os.environ.get('SE_GAMEDATA', os.path.join(ROOT, 'gamedata', 'SAVAGE')))
    ap.add_argument('--save', help='a SAVEGAME folder (default: the game folder\'s)')
    ap.add_argument('--name', help='only objects whose name contains this (case-insensitive)')
    ap.add_argument('--type', help='only this type (hex)')
    ap.add_argument('--npcs', action='store_true', help='the NPCs of OBJLIST instead')
    a = ap.parse_args()
    names = Names(a.data)
    save = a.save or gamefile(a.data, 'SAVEGAME')
    want = int(a.type, 16) if a.type else None
    if a.npcs:
        ol = open(gamefile(save, 'OBJLIST'), 'rb').read()
        for i in range(256):
            p = ol[0x100 + 3 * i:0x103 + 3 * i]
            x = p[0] | (p[1] & 0x03) << 8
            y = (p[1] >> 2) | (p[2] & 0x0F) << 6
            z = p[2] >> 4
            tf = struct.unpack_from('<H', ol, 0x400 + 2 * i)[0]
            typ, frm = tf & 0x3FF, tf >> 10
            if typ == 0 or (want is not None and typ != want):
                continue
            n = names.obj(typ, frm)
            if a.name and a.name.lower() not in n.lower():
                continue
            print('npc %02X  type %03X  %-28s at %03X,%03X,%X' % (i, typ, n, x, y, z))
        return 0
    for f in sorted(os.listdir(save)):
        if not f.upper().startswith('OBJBLK'):
            continue
        for k, st, x, y, z, typ, frm, q, ql in records(os.path.join(save, f)):
            if want is not None and typ != want:
                continue
            n = names.obj(typ, frm)
            if a.name and a.name.lower() not in n.lower():
                continue
            w = WHERE.get(st & 0x18, '?')
            at = '%03X,%03X,%X' % (x, y, z) if w == 'map' else '(holder %d)' % (x | (y & 0x3F) << 10)
            print('%s #%-4d type %03X fr %2d  %-28s %-9s %s  qty %d qual %d' % (f.upper(), k, typ, frm, n, w, at, q, ql))
    return 0


if __name__ == '__main__':
    sys.exit(main())
