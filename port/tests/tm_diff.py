#!/usr/bin/env python3
"""Differential test: port/savage/tm.c against TM.DRV's VGA entry (SAVAGE.EXE's driver).

The original (entry 0 of TM.DRV, unpacked at test time from the game data in $SE_GAMEDATA,
by default gamedata/SAVAGE of this repository) runs in unicorn in an emulated real-mode
megabyte, with a VGA DAC behind ports 3C7h-3C9h and a retrace bit at 3DAh; the C (built with
port/tests/tm_shim.c and port/gfx/vgadac.c into a shared library) runs on its own DOS arena.
Both get the same memory: the screen at A000, a back buffer and a surface with a window off
the origin as SAVAGE.EXE's AllocSurface makes them, the screen's text window, the game's
shape tables (TITLE.LZC, CREATE.LZC, INTRO.LZC, ENDGAME.LZC, SECURSOR.PTR) and synthetic
ones, the font SAVAGE.FNT. Every entry SAVAGE.EXE calls is called on both with the same
arguments (the original's DOS structs in its DGROUP, the C's host structs over the same line
tables), the way the game calls them and with random and edge-case arguments, and after each
call the arena from 30000h to B0000h (screen, surfaces, buffers), low memory, DGROUP's
buffers, the driver's segment (its variables at their offsets), the DAC, the text cursor,
the EMS_map calls, the retraces waited for and the returned values are compared.

  python3 port/tests/tm_diff.py [--ops N] [--seed S] [--quick]

Run it where unicorn is installed and cc builds a shared library (WSL: the u6tests venv).
Exit status 0 when everything matched.
"""
import argparse
import ctypes
import os
import random
import struct
import subprocess
import sys
import tempfile

from unicorn import Uc, UC_ARCH_X86, UC_MODE_16, UC_HOOK_CODE, UC_HOOK_INTR, UC_HOOK_BLOCK, UC_HOOK_INSN
from unicorn.x86_const import (UC_X86_REG_AX, UC_X86_REG_BX, UC_X86_REG_CX, UC_X86_REG_DX,
                               UC_X86_REG_SI, UC_X86_REG_DI, UC_X86_REG_BP, UC_X86_REG_SP,
                               UC_X86_REG_CS, UC_X86_REG_DS, UC_X86_REG_ES, UC_X86_REG_SS,
                               UC_X86_REG_EFLAGS, UC_X86_REG_IP, UC_X86_INS_IN, UC_X86_INS_OUT)

HERE = os.path.dirname(os.path.abspath(__file__))
PORT = os.path.dirname(HERE)
ROOT = os.path.dirname(PORT)
RT = os.path.join(ROOT, 'runtime')
RT_FLAGS = ['-I', os.path.join(RT, 'sys'), '-I', os.path.join(RT, 'platform'), '-I', os.path.join(PORT, 'gfx')]
GAMEDATA = os.environ.get('SE_GAMEDATA', os.path.join(ROOT, 'gamedata', 'SAVAGE'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'se'))
import lzw  # noqa: E402  (tools/se/lzw.py: Origin's LZW)

DRIVER_SIZE = 19935

# ---- memory layout (linear addresses are seg * 16 + off) ----
DGROUP = 0x1000          # DS = SS
DRVSEG = 0x2000          # the driver image
BACKSEG = 0x3000         # the back buffer: 320x200
WINSEG = 0x4000          # a surface with its window at 40..279, 30..169 (AllocSurface's way)
FONTSEG = 0x4900         # SAVAGE.FNT
PTRSEG = 0x4B00          # SECURSOR.PTR
SYNSEG = 0x0080          # synthetic shape tables (32 KB)
SYN2SEG = 0x0880         # the same with packed runs of filled sub-runs only (30 KB, to DGROUP)
BUFSEG = 0x5000          # TM_10's save buffer (64 KB)
LIBSEG = 0x6000          # a shape library (up to A000)
STUBSEG = 0xF000         # EMS_map and the return trap
EMS_STUB, RET_TRAP = 0x0000, 0x0100
CMP_LO, CMP_HI = 0x30000, 0xB0000
# DGROUP offsets
LINES = {'screen': 0x8000, 'back': 0x8200, 'win': 0x8400}
SURF_AT = 0x9000         # DOS structs, 16 bytes each (not compared: the C has host structs)
TEXT_AT = 0x9800
STRUCTS = (0x9000, 0x9C00)
RGB_AT = 0xA000          # TM_0A's struct tRGB
USED_AT = 0xA100         # TM_08's used[256]

# the driver's variables the C cannot hold (host pointers, DS)
DRV_EXCLUDE = [(0x002E, 0x0032), (0x01AA, 0x01AC), (0x491D, 0x4921), (0x4B58, 0x4B5C)]
# the driver's data (the rest is code) for the built-in copy
DATA_RANGES = [(0x0000, 0x0E86), (0x1151, 0x1153), (0x4819, 0x4925), (0x4B44, 0x4BF6), (DRIVER_SIZE, 0x10000)]

# entries: header offset -> (convention, C restype, C argtypes)
I16, U16, VP = ctypes.c_int16, ctypes.c_uint16, ctypes.c_void_p
PROTOS = {
    0x02: ('reg', None, [I16, VP, U16, U16, U16]),
    0x04: ('reg', None, [U16, VP, I16, I16, I16, I16]),
    0x06: ('reg', None, [U16, VP, I16, I16, I16, I16]),
    0x08: ('pascal', None, [VP, VP]),
    0x0A: ('pascal', None, [I16, VP]),
    0x0C: ('pascal', None, [I16, VP]),
    0x0E: ('cdecl', None, [VP, I16, I16, VP, U16]),
    0x10: ('cdecl', None, [VP, VP, I16, I16, VP, U16]),
    0x12: ('cdecl', None, [VP, VP, I16, I16, VP, U16]),
    0x14: ('cdecl', None, [VP, I16, I16, VP, U16, I16]),
    0x16: ('cdecl', None, [VP, VP]),
    0x18: ('cdecl', None, [VP, I16]),
    0x1A: ('cdecl', None, [VP, I16, I16, I16]),
    0x1C: ('cdecl', I16, [VP, I16, I16]),
    0x1E: ('cdecl', None, [VP] + [I16] * 5),
    0x20: ('cdecl', None, [VP, VP, I16]),
    0x22: ('cdecl', None, [VP, VP, I16, I16, I16]),
    0x24: ('cdecl', None, [VP] + [I16] * 5),
    0x26: ('cdecl', None, [VP] + [I16] * 5),
    0x28: ('cdecl', None, [VP] + [I16] * 5),
    0x2A: ('cdecl', None, [VP] + [I16] * 5),
    0x2C: ('cdecl', None, [VP, VP, I16]),
    0x32: ('cdecl', None, [VP, I16, I16, VP, U16, I16]),
}
NOT_PORTED = (0x1E, 0x20, 0x22, 0x28, 0x2A)   # tested with the busy flag set only


def gamefile(name):
    want = name.lower()
    for f in os.listdir(GAMEDATA):
        if f.lower() == want:
            with open(os.path.join(GAMEDATA, f), 'rb') as fh:
                return fh.read()
    raise FileNotFoundError(name)


_LZC = {}


def lzc_entry(name, index):
    """entry index of an .lzc library (as LZC_load reads it): dword file size, then dword
    offsets whose high byte is the type (1: Origin's LZW; else stored)"""
    key = (name.lower(), index)
    if key not in _LZC:
        d = gamefile(name)
        size = struct.unpack_from('<I', d, 0)[0]
        n = (struct.unpack_from('<I', d, 4)[0] & 0xFFFFFF) // 4 - 1
        offs = [struct.unpack_from('<I', d, 4 + 4 * i)[0] for i in range(n)]
        typ, start = offs[index] >> 24, offs[index] & 0xFFFFFF
        end = (offs[index + 1] & 0xFFFFFF) if index + 1 < n else size
        raw = d[start:end]
        if typ == 1:
            out = lzw.decompress(raw)
            raw = bytes(out[0] if isinstance(out, tuple) else out)
        _LZC[key] = raw
    return _LZC[key]


def build_lib(tmp):
    out = os.path.join(tmp, 'libtm_test.so')
    srcs = [os.path.join(PORT, 'savage', 'tm.c'), os.path.join(PORT, 'gfx', 'vgadac.c'),
            os.path.join(HERE, 'tm_shim.c')]
    cc = os.environ.get('CC', 'cc')
    subprocess.check_call([cc, '-std=c99', '-Wall', '-Wextra', '-Werror', '-O2', '-shared', '-fPIC',
                           '-o', out] + RT_FLAGS + srcs)
    return out


class Mismatch(Exception):
    pass


# ---- the original, in unicorn ----

class Emu:
    def __init__(self, image):
        self.mu = mu = Uc(UC_ARCH_X86, UC_MODE_16)
        mu.mem_map(0, 0x110000)
        mu.mem_write(DRVSEG * 16, image)
        mu.mem_write(STUBSEG * 16 + EMS_STUB, b'\xCB')   # RETF (cdecl)
        mu.mem_write(STUBSEG * 16 + RET_TRAP, b'\xF4')
        self.w16(DRVSEG * 16 + 0x2E, EMS_STUB)
        self.w16(DRVSEG * 16 + 0x30, STUBSEG)
        mu.hook_add(UC_HOOK_CODE, self._ems, begin=STUBSEG * 16 + EMS_STUB, end=STUBSEG * 16 + EMS_STUB)
        mu.hook_add(UC_HOOK_CODE, self._retrace, begin=DRVSEG * 16 + 0x4D99, end=DRVSEG * 16 + 0x4D99)
        mu.hook_add(UC_HOOK_INTR, self._intr)
        mu.hook_add(UC_HOOK_INSN, self._out, None, 1, 0, UC_X86_INS_OUT)
        mu.hook_add(UC_HOOK_INSN, self._in, None, 1, 0, UC_X86_INS_IN)
        self.covered = bytearray(0x10000)
        mu.hook_add(UC_HOOK_BLOCK, self._block, begin=DRVSEG * 16, end=DRVSEG * 16 + 0xFFFF)
        self.pal = bytearray(768)
        self.wpos = self.rpos = 0
        self.status = 0
        self.ems_null = False
        self.log = []
        self.retraces = 0
        self.error = None

    def _block(self, mu, address, size, user):
        o = address - DRVSEG * 16
        self.covered[o:o + size] = b'\1' * size

    def r16(self, lin):
        return struct.unpack('<H', self.mu.mem_read(lin, 2))[0]

    def w16(self, lin, v):
        self.mu.mem_write(lin, struct.pack('<H', v & 0xFFFF))

    def read(self, lin, n):
        return bytes(self.mu.mem_read(lin, n))

    def write(self, lin, data):
        self.mu.mem_write(lin, bytes(data))

    def _ems(self, mu, address, size, user):
        sp = mu.reg_read(UC_X86_REG_SP)
        ss = mu.reg_read(UC_X86_REG_SS)
        off, seg = self.r16(ss * 16 + sp + 4), self.r16(ss * 16 + sp + 6)
        self.log.append(('ems', seg * 16 + off))
        if self.ems_null:
            off = seg = 0
        mu.reg_write(UC_X86_REG_AX, off)
        mu.reg_write(UC_X86_REG_DX, seg)

    def _retrace(self, mu, address, size, user):
        self.retraces += 1

    def _out(self, mu, port, size, value, user):
        v = value & 0xFF
        if port == 0x3C8:
            self.wpos = v * 3
        elif port == 0x3C7:
            self.rpos = v * 3
        elif port == 0x3C9:
            self.pal[self.wpos % 768] = v & 0x3F
            self.wpos = (self.wpos + 1) % 768
        else:
            self.error = 'out %04X' % port
            mu.emu_stop()

    def _in(self, mu, port, size, user):
        if port == 0x3C9:
            v = self.pal[self.rpos % 768]
            self.rpos = (self.rpos + 1) % 768
            return v
        if port == 0x3DA:
            self.status ^= 0x09
            return self.status
        self.error = 'in %04X' % port
        mu.emu_stop()
        return 0

    def _intr(self, mu, intno, user):
        self.error = 'unexpected int %02Xh' % intno
        mu.emu_stop()

    def call(self, ip, words, regs=None, limit=0):
        """words: the 16-bit arguments in push order. Returns AX, SP balance."""
        mu = self.mu
        sp = 0xFFF0
        for w in words:
            sp -= 2
            self.w16(DGROUP * 16 + sp, w)
        sp -= 4
        self.w16(DGROUP * 16 + sp, RET_TRAP)
        self.w16(DGROUP * 16 + sp + 2, STUBSEG)
        init = {UC_X86_REG_CS: DRVSEG, UC_X86_REG_DS: DGROUP, UC_X86_REG_SS: DGROUP,
                UC_X86_REG_ES: DGROUP, UC_X86_REG_SP: sp, UC_X86_REG_EFLAGS: 0x0002,
                UC_X86_REG_AX: 0, UC_X86_REG_BX: 0, UC_X86_REG_CX: 0, UC_X86_REG_DX: 0,
                UC_X86_REG_SI: 0, UC_X86_REG_DI: 0, UC_X86_REG_BP: 0}
        init.update(regs or {})
        for reg, v in init.items():
            mu.reg_write(reg, v & 0xFFFF)
        self.log = []
        self.error = None
        mu.emu_start(DRVSEG * 16 + ip, STUBSEG * 16 + RET_TRAP, count=limit)
        if self.error:
            raise RuntimeError(self.error)
        if mu.reg_read(UC_X86_REG_CS) != STUBSEG or mu.reg_read(UC_X86_REG_IP) != RET_TRAP:
            raise RuntimeError('entry at %04X did not return' % ip)
        return mu.reg_read(UC_X86_REG_AX), mu.reg_read(UC_X86_REG_SP) - 0xFFF0


# ---- the C ----

class CSurface(ctypes.Structure):
    _pack_ = 1
    _fields_ = [('seg', ctypes.c_uint16), ('lines', ctypes.c_void_p), ('left', ctypes.c_int16),
                ('top', ctypes.c_int16), ('right', ctypes.c_int16), ('bottom', ctypes.c_int16),
                ('pixels', ctypes.c_void_p)]


class CText(ctypes.Structure):
    _pack_ = 1
    _fields_ = [('surface', ctypes.c_void_p), ('curX', ctypes.c_int16), ('curY', ctypes.c_int16),
                ('font', ctypes.c_void_p), ('fg', ctypes.c_uint8), ('bg', ctypes.c_uint8),
                ('buffer', ctypes.c_void_p), ('bufPtr', ctypes.c_void_p), ('justify', ctypes.c_char)]


# (a c_void_p result of a callback is cut to 32 bits by ctypes: c_size_t, the same register)
EMSFN = ctypes.CFUNCTYPE(ctypes.c_size_t, ctypes.c_void_p)


class CDrv:
    def __init__(self, libpath):
        self.lib = lib = ctypes.CDLL(libpath)
        lib.shim_arena.restype = VP
        lib.tm_segment.restype = VP
        lib.TM_attach.argtypes = [VP]
        lib.shim_init()
        assert lib.shim_surface_size() == ctypes.sizeof(CSurface), 'struct TmSurface layout'
        assert lib.shim_text_size() == ctypes.sizeof(CText), 'struct TmText layout'
        self.arena = lib.shim_arena()
        self.pal = (ctypes.c_uint8 * 768).in_dll(lib, 'vga_palette')
        self.fns = {}
        for e, (_, res, args) in PROTOS.items():
            f = getattr(lib, 'TM_%02X' % e)
            f.restype = res
            f.argtypes = args
            self.fns[e] = f
        self.ems_null = False
        self.log = []
        self.emsfn = EMSFN(self._ems)

    def _ems(self, p):
        self.log.append(('ems', p - self.arena if p and self.arena <= p < self.arena + 0x110000 else p))
        return 0 if self.ems_null or not p else p

    def ptr(self, lin):
        return self.arena + lin

    def read(self, lin, n):
        return ctypes.string_at(self.arena + lin, n)

    def write(self, lin, data):
        data = bytes(data)
        ctypes.memmove(self.arena + lin, data, len(data))

    def seg(self):
        return self.lib.tm_segment()

    def install_ems(self):
        self.lib.TM_set_ems_map(self.emsfn)


# ---- a session: both drivers side by side ----

def ranges_minus(ranges, exclude):
    out = []
    for lo, hi in ranges:
        cur = [(lo, hi)]
        for elo, ehi in exclude:
            nxt = []
            for a, b in cur:
                if ehi <= a or elo >= b:
                    nxt.append((a, b))
                else:
                    if a < elo:
                        nxt.append((a, elo))
                    if ehi < b:
                        nxt.append((ehi, b))
            cur = nxt
        out += cur
    return out


class Surf:
    """a surface: its DOS struct (near pointer at) and the C's host struct"""
    def __init__(self, name, at, seg, lines_name, left, top, right, bottom, c):
        self.name, self.at, self.seg = name, at, seg
        self.left, self.top, self.right, self.bottom = left, top, right, bottom
        self.lines_off = LINES[lines_name]
        self.c = CSurface(seg, c.ptr(DGROUP * 16 + self.lines_off), left, top, right, bottom, None)

    def dos(self):
        return struct.pack('<HHhhhhI', self.seg, self.lines_off, self.left, self.top, self.right,
                           self.bottom, 0)

    def cptr(self):
        return ctypes.addressof(self.c)


class Session:
    def __init__(self, libpath, image, attach):
        self.emu = Emu(image)
        self.c = CDrv(libpath)
        self.attach = attach
        if attach:
            self.c.write(DRVSEG * 16, image)
            self.c.lib.TM_attach(self.c.ptr(DRVSEG * 16))
            self.arena_ranges = ranges_minus([(CMP_LO, CMP_HI)], [(DRVSEG * 16 + a, DRVSEG * 16 + b) for a, b in DRV_EXCLUDE])
            self.drv_ranges = ranges_minus([(0, DRIVER_SIZE)], DRV_EXCLUDE)
        else:
            self.c.lib.TM_attach(None)
            self.arena_ranges = [(CMP_LO, CMP_HI)]
            self.drv_ranges = ranges_minus(DATA_RANGES, DRV_EXCLUDE)
        self.c.install_ems()
        self.count = {}
        self.calls = 0
        self.history = []
        self.surf = {}
        self.text = None

    def put(self, lin, data):
        self.emu.write(lin, data)
        self.c.write(lin, data)

    def set_busy(self, v):
        self.emu.w16(DRVSEG * 16, v)
        ctypes.memmove(self.c.seg(), struct.pack('<H', v), 2)

    def ems_null(self, v):
        self.emu.ems_null = self.c.ems_null = v

    def compare(self, what):
        e, c = self.emu, self.c
        for lo, hi in self.arena_ranges + [(0, 0x1000), (DGROUP * 16, DGROUP * 16 + STRUCTS[0]),
                                           (DGROUP * 16 + STRUCTS[1], DGROUP * 16 + 0xF000)]:
            a, b = e.read(lo, hi - lo), c.read(lo, hi - lo)
            if a != b:
                self.fail(what, 'memory', a, b, lo)
        de = e.read(DRVSEG * 16, 0x10000)
        dc = ctypes.string_at(c.seg(), 0x10000 if not self.attach else DRIVER_SIZE)
        for lo, hi in self.drv_ranges:
            if de[lo:hi] != dc[lo:hi]:
                self.fail(what, 'driver segment', de[lo:hi], dc[lo:hi], lo)
        if bytes(e.pal) != bytes(c.pal):
            self.fail(what, 'DAC', bytes(e.pal), bytes(c.pal), 0)
        if self.text is not None:
            cx_e = struct.unpack('<h', e.read(DGROUP * 16 + TEXT_AT + 2, 2))[0]
            if cx_e != self.text.curX:
                raise Mismatch('%s: text curX %d vs %d' % (what, cx_e, self.text.curX))
        if e.retraces != c.lib.shim_retraces():
            raise Mismatch('%s: retraces %d vs %d' % (what, e.retraces, c.lib.shim_retraces()))

    def fail(self, what, region, a, b, base):
        diffs = [i for i in range(min(len(a), len(b))) if a[i] != b[i]]
        i = diffs[0]
        raise Mismatch('%s: %s differs at %05X (%d bytes): DOS %s / C %s' % (
            what, region, base + i, len(diffs), a[i:i + 16].hex(), b[i:i + 16].hex()))

    def call(self, entry, *args, regs=None):
        """args, C order: ints, ('surf', name), ('far', lin) (seg = lin >> 4), ('near', off)
        (a DGROUP buffer), ('text',), None (a near 0)"""
        conv = PROTOS[entry][0]
        ew, ca = [], []
        for a in args:
            if isinstance(a, tuple) and a[0] == 'surf':
                s = self.surf[a[1]]
                ew.append([s.at])
                ca.append(s.cptr())
            elif isinstance(a, tuple) and a[0] == 'far':
                lin = a[1]
                ew.append([lin >> 4, lin & 15])      # pushed seg, then offset
                ca.append(self.c.ptr(lin))
            elif isinstance(a, tuple) and a[0] == 'near':
                ew.append([a[1]])
                ca.append(self.c.ptr(DGROUP * 16 + a[1]))
            elif isinstance(a, tuple) and a[0] == 'text':
                ew.append([TEXT_AT])
                ca.append(ctypes.addressof(self.text))
            elif a is None:
                ew.append([0])
                ca.append(None)
            else:
                ew.append([a & 0xFFFF])
                ca.append(a)
        if conv == 'cdecl':
            words = [w for grp in reversed(ew) for w in grp]
        elif conv == 'pascal':
            words = [w for grp in ew for w in grp]
        else:
            words = []
        what = 'TM_%02X%r' % (entry, tuple(args))
        self.history.append(what)
        before = self.emu.read(0xA0000, 64000)
        d0 = self.c.lib.shim_dirty_count()
        ax, spd = self.emu.call(HEADER[entry], words, regs)
        self.c.log = []
        r = self.c.fns[entry](*ca)
        if self.emu.log != self.c.log:
            raise Mismatch('%s: EMS_map calls DOS %r / C %r' % (what, self.emu.log, self.c.log))
        expect = -2 * len(words) if conv != 'pascal' else 0
        if spd != expect:
            raise Mismatch('%s: stack %d, expected %d' % (what, spd, expect))
        if PROTOS[entry][1] is not None and (r & 0xFFFF) != ax:
            raise Mismatch('%s: returned %04X / %04X' % (what, ax, r & 0xFFFF))
        self.compare(what)
        if self.emu.read(0xA0000, 64000) != before and self.c.lib.shim_dirty_count() == d0:
            raise Mismatch('%s: screen changed without plat_video_dirty()' % what)
        self.count[entry] = self.count.get(entry, 0) + 1
        self.calls += 1
        return ax


HEADER = {}


# ---- setting up ----

def make_lines(top, h, ofs, left, width):
    """AllocSurface's line table: index y from 0, lines top..top+h-1 = ofs - left + i * width"""
    t = [0] * (top + h)
    for i in range(h):
        t[top + i] = (ofs - left + i * width) & 0xFFFF
    return struct.pack('<%dH' % len(t), *t)


def session_init(sess, r):
    S = sess
    S.put(0x463, struct.pack('<H', 0x3D4))           # BIOS: the CRTC's port
    S.put(DGROUP * 16 + LINES['screen'], make_lines(0, 200, 0, 0, 320))
    S.put(DGROUP * 16 + LINES['back'], make_lines(0, 200, 0, 0, 320))
    S.put(DGROUP * 16 + LINES['win'], make_lines(30, 140, 0, 40, 240))
    defs = [('screen', 0xA000, 'screen', 0, 0, 319, 199),
            ('back', BACKSEG, 'back', 0, 0, 319, 199),
            ('win', WINSEG, 'win', 40, 30, 279, 169),
            ('text', 0xA000, 'screen', 8, 150, 311, 191),      # the text window's area
            ('bwin', BACKSEG, 'back', 100, 60, 219, 139)]       # a window of the back buffer
    for i, (name, seg, ln, left, top, right, bottom) in enumerate(defs):
        s = Surf(name, SURF_AT + 16 * i, seg, ln, left, top, right, bottom, S.c)
        S.surf[name] = s
        S.emu.write(DGROUP * 16 + s.at, s.dos())
        S.c.write(DGROUP * 16 + s.at, s.dos())   # (not read by the C; keeps the bytes alike)
    rnd = lambda n: bytes(r.randrange(256) for _ in range(n))  # noqa: E731
    S.put(0xA0000, rnd(0x10000))
    S.put(BACKSEG * 16, rnd(0x10000))
    S.put(WINSEG * 16, rnd(240 * 140))
    S.put(FONTSEG * 16, lzc_entry('SAVAGE.FNT', 0))
    S.put(PTRSEG * 16, lzc_entry('SECURSOR.PTR', 0))
    S.put(BUFSEG * 16, bytes(0x10000))
    S.syn = synthetic_shapes(r, True, (SYN2SEG - SYNSEG) * 16)
    S.put(SYNSEG * 16, S.syn)
    S.syn2 = synthetic_shapes(r, False, (DGROUP - SYN2SEG) * 16)
    S.put(SYN2SEG * 16, S.syn2)
    pal = rnd(768)
    S.emu.pal[:] = bytes(x & 0x3F for x in pal)
    ctypes.memmove(S.c.pal, bytes(x & 0x3F for x in pal), 768)
    S.text = CText(S.surf['text'].cptr(), 8, 150, S.c.ptr(FONTSEG * 16), 0x48, 0x31, None, None, b'\0')
    S.emu.write(DGROUP * 16 + TEXT_AT, struct.pack('<HhhHHBBHHB', S.surf['text'].at, 8, 150, 0, FONTSEG,
                                                   0x48, 0x31, 0, 0, 0))
    S.lib = None
    S.compare('init')


def synthetic_shapes(r, literal_subruns, room):
    """a shape table with extents on every side and literal / packed runs (packed rows mix
    literal and filled sub-runs, or filled ones only), runs up to 300 pixels"""
    while True:
        blob = synthetic_table(r, literal_subruns)
        if len(blob) <= room:
            return blob


def synthetic_table(r, literal_subruns):
    shapes = []
    for n in range(10):
        big = n >= 7
        er, el = r.randrange(0, 150 if big else 30), r.randrange(0, 150 if big else 30)
        eu, ed = r.randrange(0, 30 if big else 20), r.randrange(0, 30 if big else 20)
        body = struct.pack('<4H', er, el, eu, ed)
        for y in range(-eu, ed + 1):
            if r.random() < 0.15:
                continue
            x = r.randrange(-el, er + 1)
            length = r.randrange(1, er - x + 2)
            if r.random() < 0.4:
                body += struct.pack('<3H', length * 2, x & 0xFFFF, y & 0xFFFF)
                body += bytes(r.randrange(256) for _ in range(length))
            else:
                data, left = b'', length
                while left:
                    k = r.randrange(1, min(left, 127) + 1)
                    if r.random() < 0.5 or not literal_subruns:
                        data += bytes([k << 1 | 1, r.randrange(256)])
                    else:
                        data += bytes([k << 1]) + bytes(r.randrange(256) for _ in range(k))
                    left -= k
                body += struct.pack('<3H', length * 2 + 1, x & 0xFFFF, y & 0xFFFF) + data
        body += struct.pack('<H', 0)
        shapes.append(body)
    table_len = 4 + 4 * len(shapes)
    out, offs = b'', []
    for b in shapes:
        offs.append(table_len + len(out))
        out += b
    return struct.pack('<I', table_len + len(out)) + b''.join(struct.pack('<I', o) for o in offs) + out


LIBS = [('TITLE.LZC', i) for i in range(13)] + [('CREATE.LZC', i) for i in range(8)] + \
       [('INTRO.LZC', i) for i in range(3)] + [('ENDGAME.LZC', 0)]


def load_lib(S, name, idx):
    d = lzc_entry(name, idx)
    assert len(d) <= (0xA000 - LIBSEG) * 16
    S.put(LIBSEG * 16, d)
    S.lib = (name, idx, struct.unpack_from('<I', d, 4)[0] // 4 - 1)


def table(S, which):
    """(linear address, number of shapes, bytes) of a shape table"""
    if which == 'lib':
        d = lzc_entry(S.lib[0], S.lib[1])
        return LIBSEG * 16, S.lib[2], d
    if which == 'ptr':
        d = lzc_entry('SECURSOR.PTR', 0)
        return PTRSEG * 16, struct.unpack_from('<I', d, 4)[0] // 4 - 1, d
    if which == 'syn2':
        return SYN2SEG * 16, struct.unpack_from('<I', S.syn2, 4)[0] // 4 - 1, S.syn2
    return SYNSEG * 16, struct.unpack_from('<I', S.syn, 4)[0] // 4 - 1, S.syn


def call32(S, sname, x, y, which, n, color):
    """TM_32. Unclipped, its packed runs take literal pixels for counts (the original's
    bug, reproduced): garbage drawing anywhere, even across the end of a segment (which
    unicorn does not wrap), so unclipped shapes come from the table without literal
    sub-runs"""
    s = S.surf[sname]
    lin, ns, d = table(S, which)
    if n < ns:
        er, el, eu, ed = extents(d, n)
        inside = x + er <= s.right and x - el >= s.left and y - eu >= s.top and y + ed <= s.bottom
        if inside and which != 'syn2':
            lin, ns, d = table(S, 'syn2')
            n %= ns
    S.call(0x32, ('surf', sname), x, y, ('far', lin), n, color)


def extents(d, n):
    so = struct.unpack_from('<I', d, 4 + 4 * n)[0]
    return struct.unpack_from('<4h', d, so)


def shape_pos(r, surf, ext, wild):
    er, el, eu, ed = ext
    if r.random() < 0.5 and not wild:
        x = r.randrange(surf.left + el, max(surf.left + el, surf.right - er) + 1)
        y = r.randrange(surf.top + eu, max(surf.top + eu, surf.bottom - ed) + 1)
    else:
        x = r.randrange(surf.left - er - 8, surf.right + el + 9)
        y = r.randrange(surf.top - ed - 8, surf.bottom + eu + 9)
    return x, y


# ---- the tests ----

def run_game_like(S, r):
    """what SAVAGE.EXE does: shapes onto the back buffer, the back buffer onto the screen,
    clears, the dissolve, the mouse, the text window, the palette"""
    load_lib(S, 'INTRO.LZC', 1)
    S.call(0x18, ('surf', 'screen'), 0)
    S.call(0x18, ('surf', 'back'), 0)
    for x in (0, -40, -320, -333, 100):
        for n in range(8):
            S.call(0x0E, ('surf', 'back'), x + 320 * (n % 3), 0, ('far', LIBSEG * 16), n)
        S.call(0x16, ('surf', 'back'), ('surf', 'screen'))
    load_lib(S, 'CREATE.LZC', 0)
    S.call(0x0E, ('surf', 'back'), 0, 0, ('far', LIBSEG * 16), 0)
    for i in range(1, 6):
        S.call(0x0E, ('surf', 'back'), 0x55, 40 + 20 * i, ('far', LIBSEG * 16), i)
    S.call(0x2C, ('surf', 'back'), ('surf', 'screen'), 0)
    load_lib(S, 'CREATE.LZC', 4)
    S.call(0x14, ('surf', 'back'), 0xAF, 0x1E, ('far', LIBSEG * 16), 2, 0)
    S.call(0x0E, ('surf', 'back'), 0xAA, 0x19, ('far', LIBSEG * 16), 2)
    S.call(0x16, ('surf', 'back'), ('surf', 'screen'))
    load_lib(S, 'TITLE.LZC', 1)
    for f in range(13):
        S.call(0x0E, ('surf', 'back'), 160, 100, ('far', LIBSEG * 16), f)
    # the mouse pointer (MOUSESAV, the draw, MOUSERST)
    for i in range(30):
        _, nptr, d = table(S, 'ptr')
        n = r.randrange(nptr)
        x, y = r.randrange(-12, 332), r.randrange(-12, 212)
        S.call(0x10, ('surf', 'screen'), ('far', BUFSEG * 16), x, y, ('far', PTRSEG * 16), n)
        S.call(0x0E, ('surf', 'screen'), x, y, ('far', PTRSEG * 16), n)
        S.call(0x12, ('surf', 'screen'), ('far', BUFSEG * 16), x, y, ('far', PTRSEG * 16), n)
    # the text window: characters, scrolling, clearing a line, the cursor
    font = lzc_entry('SAVAGE.FNT', 0)
    for i in range(60):
        ch = r.randrange(32, 128)
        if S.text.curX + font[4 + ch] > 311:
            S.text.curX = 8
            S.emu.write(DGROUP * 16 + TEXT_AT + 2, struct.pack('<h', 8))
        y = 150 + 8 * (i // 30)
        set_cursor(S, S.text.curX, y)
        call_put(S, ch, y)
        S.call(0x24, ('surf', 'text'), S.text.curX, y, S.text.curX + 8, y + 8, 0x31)
    for y in range(150, 184):
        call_line(S, 0x04, 'screen', y + 8, y, 8, 311)
    for y in range(184, 192):
        call_line(S, 0x06, 'screen', y, 8, 311, 0x31)
    # the palette: save, fade, used colours
    for i in range(0, 256, 7):
        S.call(0x0A, i, ('near', RGB_AT))
        rgb = struct.pack('<3h', r.randrange(64), r.randrange(64), r.randrange(64))
        S.put(DGROUP * 16 + RGB_AT, rgb)
        S.call(0x0C, i, ('near', RGB_AT))
    S.put(DGROUP * 16 + USED_AT, bytes(256))
    S.call(0x08, ('surf', 'screen'), ('near', USED_AT))
    S.call(0x1C, ('surf', 'screen'), 0, 0)
    S.call(0x2C, ('surf', 'screen'), ('surf', 'back'), 3)


def call_put(S, ch, y, width=None):
    """drvPutChar with TXT_putcAL's registers (the C gets them as arguments)"""
    font = lzc_entry('SAVAGE.FNT', 0)
    h = struct.unpack_from('<H', font, 0)[0]
    w = font[4 + ch] if width is None else width
    regs = {UC_X86_REG_AX: ch, UC_X86_REG_BX: TEXT_AT, UC_X86_REG_CX: h, UC_X86_REG_DX: w,
            UC_X86_REG_SI: (2 * y) & 0xFFFF}
    return S.call(0x02, ch, ('text',), h, w, (2 * y) & 0xFFFF, regs=regs)


def call_line(S, entry, sname, a, b, c, d):
    """+04 (from y, to y, left, right) or +06 (y, left, right, colour) on a surface's table"""
    s = S.surf[sname]
    lines = ('near', s.lines_off)
    if entry == 0x04:
        regs = {UC_X86_REG_ES: s.seg, UC_X86_REG_SI: s.lines_off, UC_X86_REG_BX: a, UC_X86_REG_DI: b,
                UC_X86_REG_DX: c, UC_X86_REG_CX: d}
    else:
        regs = {UC_X86_REG_ES: s.seg, UC_X86_REG_SI: s.lines_off, UC_X86_REG_BX: a, UC_X86_REG_DX: b,
                UC_X86_REG_CX: c, UC_X86_REG_AX: d}
    return S.call(entry, s.seg, lines, a, b, c, d, regs=regs)


def set_cursor(S, x, y):
    S.text.curX, S.text.curY = x, y
    S.emu.write(DGROUP * 16 + TEXT_AT + 2, struct.pack('<hh', x, y))


def set_colors(S, fg, bg):
    S.text.fg, S.text.bg = fg, bg
    S.emu.write(DGROUP * 16 + TEXT_AT + 10, bytes([fg, bg]))


def set_text_surface(S, name):
    S.text.surface = S.surf[name].cptr()
    S.emu.write(DGROUP * 16 + TEXT_AT, struct.pack('<H', S.surf[name].at))


SURF_NAMES = ['screen', 'back', 'win', 'text', 'bwin']


def run_random(S, r, nops, wild):
    font = lzc_entry('SAVAGE.FNT', 0)
    for k in range(nops):
        if k % 400 == 0:
            load_lib(S, *r.choice(LIBS))
        op = r.randrange(100)
        sname = r.choice(SURF_NAMES)
        s = S.surf[sname]
        if op < 25:
            which = r.choice(['lib', 'lib', 'syn', 'syn2', 'ptr'])
            lin, ns, d = table(S, which)
            n = r.randrange(ns) if r.random() < 0.97 else r.randrange(ns, ns + 5)
            ext = extents(d, min(n, ns - 1))
            x, y = shape_pos(r, s, ext, wild)
            e = r.choice([0x0E, 0x0E, 0x0E, 0x32, 0x14])
            if e == 0x0E:
                S.call(0x0E, ('surf', sname), x, y, ('far', lin), n)
            elif e == 0x32:
                call32(S, sname, x, y, which, n, r.randrange(256))
            else:
                S.call(e, ('surf', sname), x, y, ('far', lin), n, r.randrange(256))
        elif op < 35:
            which = r.choice(['ptr', 'ptr', 'syn', 'lib'])
            lin, ns, d = table(S, which)
            n = r.randrange(ns)
            er, el, eu, ed = extents(d, n)
            if (er + el + 1) * (eu + ed + 1) > 0x10000 - 16:
                continue
            x, y = shape_pos(r, s, (er, el, eu, ed), wild)
            S.call(0x10, ('surf', sname), ('far', BUFSEG * 16), x, y, ('far', lin), n)
            S.call(0x0E, ('surf', sname), x, y, ('far', lin), n)
            S.call(0x12, ('surf', sname), ('far', BUFSEG * 16), x, y, ('far', lin), n)
        elif op < 39:
            a, b = r.choice(SURF_NAMES), r.choice(SURF_NAMES)
            S.call(0x16, ('surf', a), ('surf', b))
        elif op < 42:
            S.call(0x18, ('surf', sname), r.randrange(256))
        elif op < 50:
            x = r.randrange(s.left - 5, s.right + 6)
            y = r.randrange(s.top - 5, s.bottom + 6)
            if r.random() < 0.5:
                S.call(0x1A, ('surf', sname), x, y, r.randrange(256))
            else:
                S.call(0x1C, ('surf', sname), x, y)
        elif op < 58:
            x1 = r.randrange(s.left - 20, s.right + 20)
            x2 = r.randrange(x1, s.right + 30)
            y1 = r.randrange(s.top - 20, s.bottom + 20)
            y2 = r.randrange(y1 - 3, s.bottom + 30)
            S.call(r.choice([0x24, 0x26]), ('surf', sname), x1, y1, x2, y2, r.randrange(256))
        elif op < 70:
            # characters: the text window's surface or another; colours the font's own or not
            tname = r.choice(['text', 'text', 'screen', 'back', 'win'])
            ts = S.surf[tname]
            set_text_surface(S, tname)
            ch = r.randrange(256)
            w = font[4 + ch]
            h = struct.unpack_from('<H', font, 0)[0]
            set_cursor(S, r.randrange(ts.left, max(ts.left, ts.right - w) + 1), r.randrange(ts.top, ts.bottom - h + 2))
            k2 = r.random()
            if k2 < 0.3:
                set_colors(S, font[2], font[3])
            elif k2 < 0.5:
                set_colors(S, r.choice([0xFF, font[2], r.randrange(256)]), r.choice([0xFF, font[3]]))
            else:
                set_colors(S, r.randrange(256), r.randrange(256))
            call_put(S, ch, S.text.curY, w if r.random() < 0.9 else r.randrange(0, 9))
            set_text_surface(S, 'text')
        elif op < 76:
            sn = r.choice(['screen', 'back', 'win'])
            ss = S.surf[sn]
            left = r.randrange(ss.left, ss.right + 1)
            right = r.randrange(left - 1, ss.right + 1)
            if r.random() < 0.5:
                call_line(S, 0x04, sn, r.randrange(ss.top, ss.bottom + 1), r.randrange(ss.top, ss.bottom + 1), left, right)
            else:
                call_line(S, 0x06, sn, r.randrange(ss.top, ss.bottom + 1), left, right, r.randrange(256))
        elif op < 82:
            if r.random() < 0.3:
                S.put(DGROUP * 16 + USED_AT, bytes(256))
            S.call(0x08, ('surf', sname), ('near', USED_AT))
        elif op < 90:
            i = r.randrange(256) | (r.randrange(256) << 8 if r.random() < 0.1 else 0)
            if r.random() < 0.5:
                S.call(0x0A, i, ('near', RGB_AT) if r.random() < 0.95 else None)
            else:
                S.put(DGROUP * 16 + RGB_AT, struct.pack('<3H', *(r.randrange(65536) if r.random() < 0.2
                                                                 else r.randrange(64) for _ in range(3))))
                S.call(0x0C, i, ('near', RGB_AT))
        elif op < 93:
            # the busy flag set: entries return at once (but for 08..0C, 1C, 24, 26, 2C)
            S.set_busy(r.choice([1, 2, 0x100]))
            e = r.choice([0x02, 0x04, 0x06, 0x0E, 0x10, 0x12, 0x14, 0x16, 0x18, 0x1A, 0x1C, 0x24, 0x26, 0x32]
                         + list(NOT_PORTED))
            if e == 0x02:
                set_cursor(S, 20, 160)
                call_put(S, 0x41, 160)
            elif e in (0x04, 0x06):
                call_line(S, e, 'screen', 10, 20, 30, 40)
            elif e in (0x0E, 0x32, 0x14):
                S.call(e, ('surf', sname), 50, 50, ('far', PTRSEG * 16), 1, *([7] if e != 0x0E else []))
            elif e in (0x10, 0x12):
                S.call(e, ('surf', sname), ('far', BUFSEG * 16), 50, 50, ('far', PTRSEG * 16), 1)
            elif e == 0x16:
                S.call(e, ('surf', 'back'), ('surf', 'screen'))
            elif e == 0x18:
                S.call(e, ('surf', sname), 3)
            elif e == 0x1A:
                S.call(e, ('surf', sname), 120, 90, 3)
            elif e == 0x1C:
                S.call(e, ('surf', sname), 120, 90)
            elif e in (0x24, 0x26):
                S.call(e, ('surf', sname), 100, 60, 140, 90, 5)
            elif e == 0x20:
                S.call(e, ('surf', sname), ('near', RGB_AT), 5)
            elif e == 0x22:
                S.call(e, ('surf', sname), ('near', RGB_AT), 5, 6, 7)
            else:
                S.call(e, ('surf', sname), 100, 60, 140, 90, 5)
            S.set_busy(0)
        elif op < 96:
            # EMS_map failing: the shape entries draw nothing
            S.ems_null(True)
            e = r.choice([0x0E, 0x10, 0x12, 0x14, 0x32])
            if e in (0x10, 0x12):
                S.call(e, ('surf', sname), ('far', BUFSEG * 16), 50, 50, ('far', PTRSEG * 16), 1)
            else:
                S.call(e, ('surf', sname), 50, 50, ('far', PTRSEG * 16), 1, *([7] if e != 0x0E else []))
            S.ems_null(False)
        elif r.random() < 0.25:
            # a small dissolve (to a surface at least as big)
            pairs = [('bwin', 'back'), ('bwin', 'screen'), ('win', 'back'), ('win', 'screen'), ('bwin', 'win'),
                     ('text', 'back')]
            a, b = r.choice(pairs)
            S.call(0x2C, ('surf', a), ('surf', b), r.choice([0, 1, 2, 5, 20, 200, r.randrange(1000)]))


def run_edges(S, r):
    """the clipping edges of every surface for each kind of shape, odd cases"""
    for e in NOT_PORTED + (0x02, 0x0E, 0x10, 0x18, 0x32):
        S.set_busy(1)
        if e == 0x02:
            call_put(S, 0x41, 160)
        elif e in (0x0E, 0x32):
            S.call(e, ('surf', 'back'), 50, 50, ('far', PTRSEG * 16), 1, *([7] if e == 0x32 else []))
        elif e == 0x10:
            S.call(e, ('surf', 'back'), ('far', BUFSEG * 16), 50, 50, ('far', PTRSEG * 16), 1)
        elif e == 0x18:
            S.call(e, ('surf', 'back'), 9)
        elif e == 0x20:
            S.call(e, ('surf', 'back'), ('near', RGB_AT), 5)
        elif e == 0x22:
            S.call(e, ('surf', 'back'), ('near', RGB_AT), 5, 6, 7)
        else:
            S.call(e, ('surf', 'back'), 100, 60, 140, 90, 5)
        S.set_busy(0)
    # shapes past the table
    _, nptr, _ = table(S, 'ptr')
    for e in (0x0E, 0x10, 0x12, 0x14, 0x32):
        if e in (0x10, 0x12):
            S.call(e, ('surf', 'back'), ('far', BUFSEG * 16), 50, 50, ('far', PTRSEG * 16), nptr)
        else:
            S.call(e, ('surf', 'back'), 50, 50, ('far', PTRSEG * 16), nptr + 1, *([7] if e != 0x0E else []))
    for which in ('syn', 'syn2', 'ptr'):
        lin, ns, d = table(S, which)
        for sname in SURF_NAMES:
            s = S.surf[sname]
            for n in range(ns):
                er, el, eu, ed = extents(d, n)
                for x in (s.left + el - 1, s.left + el, s.left - er, s.left - er - 1, s.right - er,
                          s.right - er + 1, s.right + el, s.right + el + 1, (s.left + s.right) // 2):
                    for y in (s.top + eu - 1, s.top + eu, s.top - ed, s.bottom - ed, s.bottom - ed + 1,
                              s.bottom + eu, (s.top + s.bottom) // 2):
                        e = (x + y + n) % 4
                        if e == 0:
                            S.call(0x0E, ('surf', sname), x, y, ('far', lin), n)
                        elif e == 1:
                            call32(S, sname, x, y, which, n, x & 0xFF)
                        elif e == 2:
                            S.call(0x14, ('surf', sname), x, y, ('far', lin), n, y & 0xFF)
                        elif (er + el + 1) * (eu + ed + 1) <= 0xFFF0:
                            S.call(0x10, ('surf', sname), ('far', BUFSEG * 16), x, y, ('far', lin), n)
                            S.call(0x12, ('surf', sname), ('far', BUFSEG * 16), x, y, ('far', lin), n)
    # every game shape table, every shape, somewhere clipped and not
    for name, idx in LIBS:
        load_lib(S, name, idx)
        lin, ns, d = table(S, 'lib')
        for n in range(ns):
            ext = extents(d, n)
            sname = r.choice(SURF_NAMES)
            x, y = shape_pos(r, S.surf[sname], ext, False)
            S.call(0x0E, ('surf', sname), x, y, ('far', lin), n)
            x, y = shape_pos(r, S.surf[sname], ext, True)
            S.call(0x0E, ('surf', sname), x, y, ('far', lin), n)
            call32(S, sname, x + 3, y - 2, 'lib', n, n)
        S.call(0x0E, ('surf', 'back'), 0, 0, ('far', lin), ns)        # past the table
        # (n = FFFFh passes the test, (n + 1) * 4 being 0, and draws the bytes after the
        # table as a shape: not a valid test)
    # rectangles: corners, outside, one pixel, rows reversed
    for sname in SURF_NAMES:
        s = S.surf[sname]
        for (x1, y1, x2, y2) in ((s.left, s.top, s.right, s.bottom), (s.left - 5, s.top - 5, s.right + 5, s.bottom + 5),
                                 (s.right, s.bottom, s.right, s.bottom), (s.right + 1, s.top, s.right + 9, s.top + 3),
                                 (s.left - 9, s.top, s.left - 1, s.top + 3), (s.left, s.bottom + 1, s.left + 4, s.bottom + 9),
                                 (s.left, s.top - 9, s.left + 4, s.top - 1), (s.left + 3, s.top + 9, s.left + 7, s.top + 2),
                                 (s.left + 1, s.top + 1, s.left + 1, s.top + 1)):
            for e in (0x24, 0x26):
                S.call(e, ('surf', sname), x1, y1, x2, y2, (x1 * 7 + e) & 0xFF)
        for x, y in ((s.left, s.top), (s.right, s.bottom), (s.left - 1, s.top), (s.right + 1, s.bottom),
                     (s.left, s.top - 1), (s.right, s.bottom + 1)):
            S.call(0x1A, ('surf', sname), x, y, 0x77)
            S.call(0x1C, ('surf', sname), x, y)
    # surfaces onto each other
    for a in SURF_NAMES:
        for b in SURF_NAMES:
            S.call(0x16, ('surf', a), ('surf', b))
    # the dissolve: the game's (back buffer onto the screen) at a few speeds
    for n in (0, 1, 4):
        S.call(0x2C, ('surf', 'back'), ('surf', 'screen'), n)
    # characters: every one, both paths, a zero width
    set_text_surface(S, 'back')
    font = lzc_entry('SAVAGE.FNT', 0)
    for ch in range(256):
        set_cursor(S, (ch * 37) % 300, 8 + (ch % 20) * 9)
        if ch % 3 == 0:
            set_colors(S, font[2], font[3])
        else:
            set_colors(S, (ch * 5) & 0xFF, 0xFF if ch % 3 == 2 else ch)
        call_put(S, ch, S.text.curY)
    set_cursor(S, 315, 20)
    call_put(S, 0x57, 20)      # past the right: the cursor stops at it
    call_put(S, 0x57, 20, 0)
    set_text_surface(S, 'text')
    # the DAC: every entry
    for i in range(256):
        S.put(DGROUP * 16 + RGB_AT, struct.pack('<3H', i & 63, (i * 3) & 0xFF, 0xFFC0 | (i >> 2)))
        S.call(0x0C, i, ('near', RGB_AT))
        S.call(0x0A, 255 - i, ('near', RGB_AT))
    S.call(0x0A, 3, None)
    for sname in SURF_NAMES:
        S.call(0x08, ('surf', sname), ('near', USED_AT))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--ops', type=int, default=6000)
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--quick', action='store_true')
    a = ap.parse_args()
    if a.quick:
        a.ops = 800
    image = lzc_entry('TM.DRV', 0)
    assert len(image) == DRIVER_SIZE, len(image)
    for e in PROTOS:
        HEADER[e] = struct.unpack_from('<H', image, e)[0]
    total = {}
    covered = bytearray(0x10000)
    ok = True
    with tempfile.TemporaryDirectory() as tmp:
        lib = build_lib(tmp)
        configs = [('the image attached', True, False), ('built-in data', False, False),
                   ('the image attached, wild arguments', True, True)]
        for i, (name, attach, wild) in enumerate(configs):
            libcopy = os.path.join(tmp, 'lib%d.so' % i)   # a fresh copy: fresh static state
            with open(lib, 'rb') as src, open(libcopy, 'wb') as dst:
                dst.write(src.read())
            S = Session(libcopy, image, attach)
            r = random.Random(a.seed * 10 + i)
            try:
                session_init(S, r)
                if i == 0:
                    run_game_like(S, r)
                    run_edges(S, r)
                run_random(S, r, a.ops, wild)
                print('%-45s OK   %6d calls' % (name, S.calls))
            except (Mismatch, RuntimeError) as m:
                ok = False
                print('%-45s FAIL after %d calls: %s' % (name, S.calls, m))
                print('  last calls:', S.history[-4:])
            for k, v in S.count.items():
                total[k] = total.get(k, 0) + v
            for j in range(0x10000):
                covered[j] |= S.emu.covered[j]
    # the code of the entries tested, executed or not
    code_ranges = {0x02: (0x4925, 0x4A3F), 0x04: (0x4A66, 0x4A99), 0x06: (0x4A3F, 0x4A66),
                   0x08: (0x4A99, 0x4AED), 0x0A: (0x4B13, 0x4B44), 0x0C: (0x4AED, 0x4B13),
                   0x0E: (0x0E86, 0x1151), 0x10: (0x14A0, 0x1636), 0x12: (0x1636, 0x17CC),
                   0x14: (0x17CC, 0x192F), 0x16: (0x198F, 0x1A37), 0x18: (0x192F, 0x198F),
                   0x1A: (0x3762, 0x37B4), 0x1C: (0x37B4, 0x37F2), 0x24: (0x37F2, 0x3896),
                   0x26: (0x3896, 0x3A12), 0x2C: (0x4BF6, DRIVER_SIZE), 0x32: (0x1153, 0x14A0)}
    gaps = []
    for e, (lo, hi) in sorted(code_ranges.items()):
        miss = [j for j in range(lo, hi) if not covered[j] and image[j] != 0x90]
        if miss:
            gaps.append('%02Xh:%d' % (e, len(miss)))
    print('code bytes of the ported entries never executed:', ' '.join(gaps) if gaps else 'none')
    print('calls per entry:', ' '.join('%02Xh:%d' % (k, total[k]) for k in sorted(total)))
    print('total calls: %d' % sum(total.values()))
    missing = sorted(set(PROTOS) - set(total))
    if missing:
        print('entries not called:', ' '.join('%02Xh' % k for k in missing))
        ok = False
    print('PASS' if ok else 'FAIL')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
