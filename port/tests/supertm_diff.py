#!/usr/bin/env python3
"""Differential test: port/savage/supertm.c against SUPERTM.DRV's VGA entry.

The original (entry 0 of SUPERTM.DRV in the game folder, unpacked) runs in unicorn in an
emulated real-mode megabyte, called the way SAVAGE.EXE calls it (Turbo C++ medium model,
cdecl: the arguments pushed right to left, a far call; DS = SS = the game's data segment);
its EMS_map (the far pointer LoadSuperTM writes at +0Ch) is a stub that records its argument
and returns the pointer, the pointer moved to a copy, or null. The C (built with
port/tests/supertm_shim.c into a shared library) runs on its own DOS arena with the same
contents, the same data segment (lines tables, span lists) and a recording EMS_map.

Every call runs on both; then compared: the whole megabyte but the data segment (the
surfaces, the screen at A000h, the driver's image with its variables and the colour byte it
patches, the BIOS ROM area), STM_06's rectangle and return value, the EMS_map calls, a
divide overflow (int 0 in DOS) and plat_video_dirty when A000h changed.

The calls:
  - the title's own (SRC_S/title.c on TITLE.LZC): DrawMountains for every step of
    MountainsRise and of the sparkles, LettersFlyApart;
  - every frame of TITLE.LZC at random places, scales, flips, clipping windows;
  - synthetic shapes (extents and runs over 255, packed and plain runs, runs outside the
    extents) at random and edge-case arguments, through EMS_map's three answers;
  - STM_04, STM_06 at every angle, STM_08 span lists, STM_0A noise passes.

A divide overflow (int 0, which ends the program in DOS) must happen in both, and so must
an endless loop (the original still running after STEPS instructions; the C reports
stm_stuck); after either the busy word is cleared and the C's memory is made the original's
again. Inputs that make the original draw into itself (frame numbers whose offset index
wraps, packed runs over 320 pixels) are not generated. The C's lines pointers point into a
copy of the whole data segment (stm_lines_mirror), so rows read out of a table's range
match DOS.

  python3 port/tests/supertm_diff.py [--calls N] [--seed S] [--data DIR]
  SUPERTM_COVERAGE=1 ...   built with gcov (gcov -o port/tests/build port/savage/supertm.c)
  SUPERTM_CFLAGS=...       extra compiler flags for the C (e.g. -fsanitize=address)

Runs in WSL/Linux (gcc, ctypes, unicorn). Exit status 0 when everything matched.
"""
import argparse, ctypes, os, random, struct, subprocess, sys

from unicorn import Uc, UC_ARCH_X86, UC_MODE_16, UC_HOOK_CODE, UC_HOOK_INTR
from unicorn.x86_const import (UC_X86_REG_AX, UC_X86_REG_DX, UC_X86_REG_SP, UC_X86_REG_CS,
                               UC_X86_REG_DS, UC_X86_REG_ES, UC_X86_REG_SS, UC_X86_REG_IP,
                               UC_X86_REG_FLAGS)

HERE = os.path.dirname(os.path.abspath(__file__))
PORT = os.path.dirname(HERE)
ROOT = os.path.dirname(PORT)
RT = os.path.join(ROOT, 'runtime')
sys.path.insert(0, os.path.join(ROOT, 'tools', 'se'))
from lzw import decompress  # noqa: E402

IMAGE_SIZE = 30053
ENTRY = {2: 0x15E9, 4: 0x1532, 6: 0x14EC, 8: 0x7454, 10: 0x74C6}
LINES_NEAR = 0x1000                 # supertm.h STM_LINES_NEAR
DG, DRVSEG, STUBSEG = 0x1000, 0x2000, 0xFFFF
EMS_STUB, TRAP = 0x0010, 0x0020
SHAPES = 0x30000                    # TITLE.LZC's 13 shapes, then the synthetic shape
SYN = 0x50000                       # the synthetic shape (up to 64 KB)
EMS_DELTA = 0x30000                 # EMS_map's mode 1: the real copy is that much higher
SURF_SEGS = (0x9000, 0x7000, 0xA000)
SURF1, SURF2, RECT, LIST, LINES2 = 0x9000, 0x9010, 0x9100, 0x9200, 0x5000
MEM = 0x111000
STEPS = 400_000_000                 # instructions: a call still running after this loops forever
NO_CMP = [(DG * 16, DG * 16 + 0x10000), (0x100000, MEM)]


def gamefile(data, name):
    for f in os.listdir(data):
        if f.upper() == name.upper():
            return open(os.path.join(data, f), 'rb').read()
    raise FileNotFoundError(name)


def lib_entries(lib):
    total = struct.unpack_from('<I', lib, 0)[0]
    n = (struct.unpack_from('<I', lib, 4)[0] & 0xffffff) // 4 - 1
    offs = [struct.unpack_from('<I', lib, 4 + 4 * k)[0] for k in range(n)]
    out = []
    for i in range(n):
        o, f = offs[i] & 0xffffff, offs[i] >> 24
        end = (offs[i + 1] & 0xffffff) if i + 1 < n else total
        raw = lib[o:end]
        out.append(bytes(decompress(raw)[0]) if (f & 1) and end > o else raw)
    return out


def build_shim():
    out = os.path.join(HERE, 'build')
    os.makedirs(out, exist_ok=True)
    so = os.path.join(out, 'libsupertm_shim.so')
    # SUPERTM_COVERAGE=1: built with gcov (then: gcov -o port/tests/build port/savage/supertm.c)
    cov = ['--coverage', '-O0'] if os.environ.get('SUPERTM_COVERAGE') else ['-O1']
    cov += os.environ.get('SUPERTM_CFLAGS', '').split()
    subprocess.check_call(['gcc', '-shared', '-fPIC', '-std=c99', '-Wall', '-Wextra', '-Werror'] + cov +
                          ['-I', os.path.join(RT, 'sys'), '-I', os.path.join(RT, 'platform'),
                           '-o', so, os.path.join(HERE, 'supertm_shim.c'),
                           os.path.join(PORT, 'savage', 'supertm.c')], cwd=out)
    lib = ctypes.CDLL(so)
    lib.shim_arena.restype = ctypes.POINTER(ctypes.c_uint8)
    lib.shim_call.argtypes = [ctypes.c_int, ctypes.POINTER(ctypes.c_uint16), ctypes.POINTER(ctypes.c_int16)]
    lib.shim_ems.argtypes = [ctypes.c_int, ctypes.c_long]
    lib.shim_ems_calls.argtypes = [ctypes.POINTER(ctypes.c_long)]
    lib.shim_set_dgroup.argtypes = [ctypes.c_char_p]
    lib.shim_attach.argtypes = [ctypes.c_uint32]
    return lib


class Orig:
    """the original driver in unicorn"""

    def __init__(self):
        self.mu = mu = Uc(UC_ARCH_X86, UC_MODE_16)
        mu.mem_map(0, MEM)
        mu.mem_write(STUBSEG * 16 + EMS_STUB, b'\xcb')     # retf (cdecl: the driver pops)
        mu.mem_write(STUBSEG * 16 + TRAP, b'\xf4')
        mu.hook_add(UC_HOOK_CODE, self.on_ems, None, STUBSEG * 16 + EMS_STUB, STUBSEG * 16 + EMS_STUB)
        mu.hook_add(UC_HOOK_INTR, self.on_int)
        self.ems_mode, self.ems_calls, self.fault = 0, [], None

    def on_ems(self, mu, addr, size, ud):
        sp = mu.reg_read(UC_X86_REG_SP)
        base = mu.reg_read(UC_X86_REG_SS) * 16
        off, seg = struct.unpack('<HH', mu.mem_read(base + sp + 4, 4))
        lin = seg * 16 + off
        self.ems_calls.append(lin)
        if self.ems_mode == 2:
            r = 0
        elif self.ems_mode == 1:
            r = lin + EMS_DELTA
        else:
            r = lin
        mu.reg_write(UC_X86_REG_AX, r & 15)
        mu.reg_write(UC_X86_REG_DX, r >> 4)

    def on_int(self, mu, intno, ud):
        self.fault = intno
        mu.emu_stop()

    def call(self, e, words):
        mu = self.mu
        sp = 0xFFF0
        for w in list(reversed(words)) + [STUBSEG, TRAP]:
            sp -= 2
            mu.mem_write(DG * 16 + sp, struct.pack('<H', w & 0xffff))
        mu.reg_write(UC_X86_REG_SS, DG)
        mu.reg_write(UC_X86_REG_SP, sp)
        mu.reg_write(UC_X86_REG_DS, DG)
        mu.reg_write(UC_X86_REG_ES, 0x1234)
        mu.reg_write(UC_X86_REG_CS, DRVSEG)
        mu.reg_write(UC_X86_REG_IP, ENTRY[e])
        mu.reg_write(UC_X86_REG_FLAGS, 0x0202)
        self.fault, self.ems_calls, self.stuck = None, [], False
        try:
            mu.emu_start(DRVSEG * 16 + ENTRY[e], STUBSEG * 16 + TRAP, count=STEPS)
        except Exception as ex:
            raise RuntimeError('entry %X (%s): the original crashed at %04X:%04X: %s'
                               % (e, ' '.join('%04X' % (w & 0xffff) for w in words), mu.reg_read(UC_X86_REG_CS),
                                  mu.reg_read(UC_X86_REG_IP), ex))
        if self.fault is not None:
            return None
        if mu.reg_read(UC_X86_REG_CS) == DRVSEG:
            # unicorn may stop on a faulting DIV without reporting int 0
            op = bytes(mu.mem_read(DRVSEG * 16 + mu.reg_read(UC_X86_REG_IP), 2))
            if op[0] in (0xF6, 0xF7) and (op[1] >> 3) & 7 == 6:
                self.fault = 0
                return None
            self.stuck = True       # still looping after STEPS instructions
            self.stuck_ip = mu.reg_read(UC_X86_REG_IP)
            return None
        if mu.reg_read(UC_X86_REG_CS) != STUBSEG or mu.reg_read(UC_X86_REG_IP) != TRAP:
            raise RuntimeError('entry %X did not return (%04x:%04x)' % (e, mu.reg_read(UC_X86_REG_CS),
                                                                       mu.reg_read(UC_X86_REG_IP)))
        if mu.reg_read(UC_X86_REG_SP) != sp + 4:
            raise RuntimeError('entry %X: the stack is off by %d (%s)' % (e, mu.reg_read(UC_X86_REG_SP) - sp - 4,
                                                                         ' '.join('%04X' % x for x in words)))
        return mu.reg_read(UC_X86_REG_AX)


# ---- shapes ----

def frame_bytes(rnd, big=False):
    """a synthetic frame: extents, then runs sorted by y"""
    lim = 300 if big else 90
    r, l, t, b = (rnd.randint(0, lim) for _ in range(4))
    out = bytearray(struct.pack('<4h', r, l, t, b))
    y = -t - rnd.randint(0, 3)
    while y <= b + rnd.randint(0, 3):
        for _ in range(rnd.choice((0, 1, 1, 2, 3))):
            maxn = 400 if big else 120
            n = rnd.randint(1, maxn)
            x = rnd.randint(-l - 5, r + 5) if rnd.random() < 0.9 else rnd.randint(-l, max(-l, r - n + 1))
            if rnd.random() < 0.5:
                out += struct.pack('<Hhh', n * 2, x, y)
                out += bytes(rnd.randrange(256) for _ in range(n))
            else:
                n = min(n, 320)          # a packed run over 320 bytes overwrites 06C2h when unpacked
                out += struct.pack('<Hhh', n * 2 + 1, x, y)
                left = n
                while left:
                    k = rnd.randint(1, min(127, left))
                    if rnd.random() < 0.5:
                        out += bytes([k * 2 + 1, rnd.randrange(256)])
                    else:
                        out += bytes([k * 2]) + bytes(rnd.randrange(256) for _ in range(k))
                    left -= k
        y += rnd.choice((1, 1, 1, 2, 5))
        if len(out) > 20000:
            break
    out += b'\0\0'
    return bytes(out)


def shape_bytes(frames):
    n = len(frames)
    offs, pos = [], 4 + 4 * n
    for f in frames:
        offs.append(pos)
        pos += len(f)
    return struct.pack('<I', pos) + b''.join(struct.pack('<I', o) for o in offs) + b''.join(frames)


def nframes(shape):
    return struct.unpack_from('<I', shape, 4)[0] // 4 - 1


# ---- the comparison ----

class Test:
    def __init__(self, lib, image, title, seed):
        self.lib, self.rnd = lib, random.Random(seed)
        self.o = Orig()
        self.arena = lib.shim_arena()
        self.size = MEM
        self.counts, self.failed, self.faults, self.unimpl, self.stuck = {}, 0, 0, {}, 0
        mem = bytearray(MEM)
        r = random.Random(seed + 1)
        for a in (0x60000, 0x70000, 0x90000, 0xA0000, 0xF0000):
            mem[a:a + 0x10000] = bytes(r.randrange(256) for _ in range(0x10000))
        img = bytearray(image)
        img[0x0C:0x10] = struct.pack('<HH', EMS_STUB, STUBSEG)
        mem[DRVSEG * 16:DRVSEG * 16 + len(img)] = img
        self.title_at = []
        a = SHAPES
        for s in title:
            self.title_at.append(a)
            mem[a:a + len(s)] = s
            a = (a + len(s) + 15) & ~15
        assert a <= SYN, hex(a)
        self.syn_at = SYN
        mem[0x100000:] = bytes(MEM - 0x100000)
        mem[STUBSEG * 16 + EMS_STUB] = 0xCB
        mem[STUBSEG * 16 + TRAP] = 0xF4
        self.o.mu.mem_write(0, bytes(mem))
        ctypes.memmove(self.arena, bytes(mem), MEM)
        lib.shim_attach(DRVSEG * 16)
        self.title = title
        self.dg = bytearray(0x10000)

    def put(self, lin, data):
        self.o.mu.mem_write(lin, bytes(data))
        ctypes.memmove(ctypes.addressof(self.arena.contents) + lin, bytes(data), len(data))

    def surface(self, at, seg, left, top, right, bottom, pitch=320, lines_at=LINES_NEAR, base=0):
        struct.pack_into('<6H', self.dg, at, seg, lines_at, left & 0xffff, top & 0xffff, right & 0xffff,
                         bottom & 0xffff)
        for y in range(0, max(bottom, 0) + 2):
            if lines_at + 2 * y + 2 <= 0xF000:
                struct.pack_into('<H', self.dg, lines_at + 2 * y, (base + y * pitch - left) & 0xffff)

    def call(self, e, words, label, ems=0):
        o, lib = self.o, self.lib
        self.counts[e] = self.counts.get(e, 0) + 1
        self.e = e
        struct.pack_into('<4h', self.dg, RECT, -21555, -21555, -21555, -21555)
        o.mu.mem_write(DG * 16, bytes(self.dg))
        lib.shim_set_dgroup(bytes(self.dg))
        o.ems_mode = ems
        lib.shim_ems(ems, EMS_DELTA)
        before_a = bytes(o.mu.mem_read(0xA0000, 0x10000))
        ret = o.call(e, words)
        w = (ctypes.c_uint16 * 16)(*words)
        rect = (ctypes.c_int16 * 4)(-21555, -21555, -21555, -21555)
        cret = lib.shim_call(e, w, rect)
        unimpl = lib.shim_unimplemented()
        cdiv = lib.shim_divide_error() if e in (2, 4, 6) else 0
        cstuck = lib.shim_stuck()
        dirty = lib.shim_dirty()
        if unimpl:
            self.unimpl[e] = self.unimpl.get(e, 0) + 1
            self.resync()
            return True
        if o.stuck or cstuck:
            if o.stuck != bool(cstuck):
                return self.fail(label, words, 'endless loop: original %s%s, C %s'
                                 % (o.stuck, ' (at %04X)' % o.stuck_ip if o.stuck else '', bool(cstuck)))
            self.stuck += 1
            self.resync()          # where the original was stopped is not comparable
            return True
        if (ret is None) != bool(cdiv):
            return self.fail(label, words, 'divide overflow: original %s, C %s' % (o.fault is not None, bool(cdiv)))
        if ret is None:
            self.faults += 1
        om = bytes(o.mu.mem_read(0, MEM))
        cm = ctypes.string_at(self.arena, MEM)
        pos = 0
        for lo, hi in NO_CMP + [(MEM, MEM)]:
            if om[pos:lo] != cm[pos:lo]:
                k = next(i for i in range(pos, lo) if om[i] != cm[i])
                n = sum(1 for i in range(pos, lo) if om[i] != cm[i])
                where = ('driver %04X' % (k - DRVSEG * 16)) if DRVSEG * 16 <= k < DRVSEG * 16 + 0x10000 else \
                    ('%04X:%04X' % (k >> 4 & 0xF000, k & 0xFFFF))
                return self.fail(label, words, 'memory differs at %s (%05X): original %02X, C %02X; %d bytes'
                                 % (where, k, om[k], cm[k], n))
            pos = hi
        if ret is not None and e == 6:
            dr = struct.unpack_from('<4h', bytes(o.mu.mem_read(DG * 16 + RECT, 8)))
            if (ret & 0xffff) != (cret & 0xffff) or tuple(rect) != dr:
                return self.fail(label, words, 'rectangle: original %d %s, C %d %s' % (ret, dr, cret, tuple(rect)))
        cl = (ctypes.c_long * 64)()
        n = lib.shim_ems_calls(cl)
        if list(cl[:n]) != o.ems_calls:
            return self.fail(label, words, 'EMS_map calls: original %s, C %s' % (o.ems_calls, list(cl[:n])))
        if om[0xA0000:0xB0000] != before_a and not dirty:
            return self.fail(label, words, 'A000h written without plat_video_dirty')
        if ret is None:
            self.resync()
        return True

    def resync(self):
        """after a divide overflow (DOS would have ended) or an unwritten path: the busy word
        cleared and the C's memory made the original's again"""
        self.o.mu.mem_write(DRVSEG * 16, b'\0\0')
        om = bytes(self.o.mu.mem_read(0, MEM))
        ctypes.memmove(self.arena, om, MEM)

    def fail(self, label, words, msg):
        self.failed += 1
        if self.failed <= 10:
            print('FAIL %s: entry %02X (%s): %s' % (label, self.e, ' '.join('%04X' % (w & 0xffff) for w in words), msg))
        self.resync()
        return False

    # ---- the callers ----

    def far(self, lin):
        return [lin & 15, lin >> 4]

    def args(self, e, x, y, shape_lin, frame, angle, scale, flip, last=None):
        w = [SURF1, x & 0xffff, y & 0xffff] + self.far(shape_lin) + [frame & 0xffff, angle & 0xffff,
                                                                     scale & 0xffff, flip & 0xffff]
        if e == 4:
            w.append(last & 0xffff)
        if e == 6:
            w.append(RECT)
        return w

    def title_calls(self):
        """the calls SRC_S/title.c makes, in its order"""
        def s16(v):
            v &= 0xffff
            return v - 0x10000 if v & 0x8000 else v

        self.surface(SURF1, 0x6000, 0, 0, 319, 199)
        mountains = self.title_at[0]

        def draw_mountains(x, y):
            self.call(6, self.args(6, 0xa2, x, mountains, 2, 0, y, 0), 'title 06')
            r = struct.unpack_from('<4h', bytes(self.o.mu.mem_read(DG * 16 + RECT, 8)))
            self.call(2, self.args(2, r[0], x, mountains, 1, 0, y, 0), 'title 02')
            self.call(2, self.args(2, 0xa2, x, mountains, 2, 0, y, 0), 'title 02')
            self.call(2, self.args(2, r[2], x, mountains, 3, 0, y, 0), 'title 02')

        # LettersFlyApart
        letters = [(0x3a, 0x5e, -1, 1), (0xba, 0x5e, 0, 1), (0x116, 0x5e, 1, 1), (0x3a, 0x66, -3, 2),
                   (0xba, 0x66, 0, 2), (0x116, 0x66, 3, 2), (0x3a, 0x6e, -5, 3), (0xba, 0x6e, 0, 3),
                   (0x116, 0x6e, 5, 3), (0x9e, 0x4a, 0, 4)]
        last = ["abcdefghijkaakkkkaaaalllllllmmll", "aaaaaaaabcddeeddccffgghhgghhiiih",
                "aaaaaaaaaabbccbbaaccccccccccaccc", "aaaabbbcccddeeddccffggaaggffcaaa",
                "aabbbaacccddddddccddeeeeeeddccca", "aaaaaabbbaaabbaaaabbbbaabbbbaccc",
                "aabbcdbbbeaaaaaaeeaaaaaaaaaabaaa", "abbbaacccdeeaaeeddaaaaaaaaaadacc",
                "aaaaaaaaabbbccbbbbccddddddccaaaa"]
        d = 1
        while d < 0x78:
            for i in range(9):
                lx, ly, dx, dy = letters[i]
                self.call(2, self.args(2, s16(lx + dx * d), s16(ly + dy * d), self.title_at[i + 1],
                                       ord(last[i][31]) - 97, 0, s16(d * 4 * dy + 0x100), 0), 'title letters')
            lx, ly, dx, dy = letters[9]
            self.call(2, self.args(2, s16(lx + d * dx), s16(ly + d * dy), self.title_at[10],
                                   ord('s') - 97, 0, s16(d * 4 * dy + 0x100), 0), 'title sun')
            d = d + d // 4 + 1
        # MountainsRise
        x, n, c1, c2, sun_y, y = 0x3b, 5000, 0, 0, 0, 0
        while n >= 1000:
            moved = 0
            if c1 == 0:
                moved, sun_y, c1 = 1, 120000 // n, 200
            if c2 == 0:
                moved = 1
                y = s16(256000 // n)
                x = x - 2 if n > 3000 else x + 2
                c2 = 100
            if moved:
                self.call(6, self.args(6, 0xa2, x, mountains, 2, 0, y, 0), 'title rise 06')
                draw_mountains(x, y)
            n, c1, c2 = n - 1, c1 - 1, c2 - 1
        draw_mountains(x, y)
        # TitleSparkles
        for _ in range(3):
            draw_mountains(x, 0x100)

    def random_window(self):
        """a surface (its window); returns left, top, right, bottom"""
        rnd = self.rnd
        seg = rnd.choice(SURF_SEGS)
        if rnd.random() < 0.3:
            self.surface(SURF1, seg, 0, 0, 319, 199)
            return 0, 0, 319, 199
        else:
            left = rnd.randint(0, 200)
            top = rnd.randint(0, 150)
            right = rnd.randint(left, 319)
            bottom = rnd.randint(top + 1, 199)
            pitch = right - left + 1 if rnd.random() < 0.5 else 320
            self.surface(SURF1, seg, left, top, right, bottom, pitch, base=rnd.randint(0, 64) if pitch != 320 else 0)
            return left, top, right, bottom

    def scale(self):
        rnd = self.rnd
        k = rnd.random()
        if k < 0.1:
            return rnd.choice((1, 2, 0x7f, 0x80, 0xff, 0x100, 0x101, 0x180, 0x200, 0x1ff, 0x400, 0x880))
        if k < 0.5:
            return rnd.randint(1, 0xff)
        if k < 0.6:
            return 0x100
        if k < 0.9:
            return rnd.randint(0x100, 0x400)
        return rnd.randint(0x400, 0x1000)

    def random_calls(self, n, angles, scales=None):
        """n calls of STM_02/04/06 at angles (a list, or None: any), scales (a list, or None:
        self.scale()), mostly placed over the window, now and then anywhere"""
        rnd = self.rnd
        for i in range(n):
            left, top, right, bottom = self.random_window()
            if rnd.random() < 0.5:
                k = rnd.randrange(len(self.title))
                lin, shape, ems = self.title_at[k], self.title[k], 0
            else:
                shape = shape_bytes([frame_bytes(rnd, rnd.random() < 0.3) for _ in range(rnd.randint(1, 3))])
                ems = rnd.choice((0, 0, 1, 2))
                lin = self.syn_at
                if ems == 1:
                    self.put(lin, bytes(rnd.randrange(256) for _ in range(len(shape))))
                    self.put(lin + EMS_DELTA, shape)
                else:
                    self.put(lin, shape)
            nf = nframes(shape)
            frame = rnd.randrange(nf) if rnd.random() < 0.95 else rnd.choice((nf, nf + 3, 0x7f))
            if rnd.random() < 0.2:
                x = rnd.randint(-120, 440)
                y = rnd.randint(-120, 320)
            else:
                x = rnd.randint(left - 40, right + 40)
                y = rnd.randint(top - 40, bottom + 40)
            angle = rnd.choice(angles) if angles else rnd.randint(-360, 359)
            flip = rnd.choice((0, 0x10, 0x20, 0x30))
            sc = rnd.choice(scales) if scales else self.scale()
            e = rnd.choice((2, 2, 2, 2, 4, 6, 6))
            self.call(e, self.args(e, x, y, lin, frame, angle, sc, flip, rnd.randrange(0x10000)),
                      'random', ems)

    def span_calls(self, n):
        rnd = self.rnd
        for i in range(n):
            self.surface(SURF1, rnd.choice((0x6000, 0x7000)), 0, 0, 319, 199)
            self.surface(SURF2, rnd.choice((0x9000, 0xA000)), 0, 0, 319, 199, lines_at=LINES2,
                         base=rnd.randint(0, 100))
            dx, dy = rnd.randint(-20, 20), rnd.randint(-20, 20)
            words = [0, 0, dx & 0xffff, dy & 0xffff]
            for _ in range(rnd.randint(0, 12)):
                y = rnd.randint(max(0, dy), min(199, 199 + dy))
                # x - dx >= 0: a word copied across offset FFFFh is undefined (a fault on a
                # 286 and later, a wrap on an 8086, the next paragraph in unicorn)
                x = rnd.randint(max(0, dx), 319)
                words += [x, y, rnd.randint(0, 320 - x)]
            words.append(0xffff)
            struct.pack_into('<%dH' % len(words), self.dg, LIST, *[w & 0xffff for w in words])
            self.call(8, [SURF1, SURF2, LIST], 'spans')

    def noise_calls(self, n):
        rnd = self.rnd
        for i in range(n):
            self.random_window()
            self.call(10, [SURF1, rnd.randint(0, 3), rnd.randrange(0x10000)], 'noise')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--calls', type=int, default=3000, help='random calls of each kind')
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--data', default=os.environ.get('SE_GAMEDATA', os.path.join(ROOT, 'gamedata', 'SAVAGE')))
    args = ap.parse_args()

    image = lib_entries(gamefile(args.data, 'SUPERTM.DRV'))[0]
    assert len(image) == IMAGE_SIZE, len(image)
    title = lib_entries(gamefile(args.data, 'TITLE.LZC'))
    lib = build_shim()
    t = Test(lib, image, title, args.seed)
    t.title_calls()
    print('title: %s' % ', '.join('%02X %d' % kv for kv in sorted(t.counts.items())))
    t.random_calls(args.calls // 4, (0,), (0x100,))                 # the plain copying path
    t.random_calls(args.calls, (0, 180, -180))
    t.random_calls(args.calls, (90, 270, -90, -270))
    t.random_calls(args.calls, None)
    t.span_calls(args.calls // 10)
    t.noise_calls(args.calls // 30)
    print('calls: %s; divide overflows (both): %d; endless loops (both): %d'
          % (', '.join('%02X %d' % kv for kv in sorted(t.counts.items())), t.faults, t.stuck))
    if t.unimpl:
        print('paths not written in C (skipped): %s' % ', '.join('%02X %d' % kv for kv in sorted(t.unimpl.items())))
    if t.failed:
        print('%d calls differ' % t.failed)
        return 1
    print('every call identical' + (' (but some paths skipped)' if t.unimpl else ''))
    return 1 if t.unimpl else 0


if __name__ == '__main__':
    sys.exit(main())
