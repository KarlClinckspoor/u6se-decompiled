#!/usr/bin/env python3
"""Differential test: runtime/wou/strax.c against STRAX.DRV's AdLib entry.

The original driver (entry 1 of STRAX.DRV in the game folder, unpacked) runs in unicorn: its OPL
writes (OUT 388h index, OUT 389h data) are recorded; its delay loop reads a PIT that counts down;
its timer routine is called as int 8 would, chaining (through the vector at cs:0016h, which the
library's HookVector fills) to an IRET. The C driver (strax.c, built with port/tests/strax_shim.c
into a shared library) records the writes it makes.

The calls come from the library itself: SRC_S/music.c, compiled into the shim with recording
driver entries, plays every song of music.lzc the game loads (18), a few thousand timer ticks
each, with the game's sound effects (SRC/music.c's MUS_Sfx) on top, volume changes, fades,
notes off and on, a song queued at the end of another, and the shutdown. Both drivers then run
that call log, and every call's writes must be the same, in order; the driver's variables
(cs:0028h..0230h) are compared every few hundred calls and at the end.

  python3 port/tests/strax_diff.py [--ticks N] [--data DIR]
  python3 port/tests/strax_diff.py --trace FILE     (a port run's SE_STRAX_TRACE: its calls
                                                     replayed on the original, its writes compared)

Exit status 0 when everything matched.
"""
import argparse, ctypes, os, struct, subprocess, sys, tempfile

from unicorn import Uc, UC_ARCH_X86, UC_MODE_16, UC_HOOK_INSN, UC_HOOK_INTR
from unicorn.x86_const import (UC_X86_REG_AX, UC_X86_REG_SP, UC_X86_REG_CS, UC_X86_REG_DS,
                               UC_X86_REG_ES, UC_X86_REG_SS, UC_X86_REG_IP, UC_X86_REG_FLAGS,
                               UC_X86_INS_IN, UC_X86_INS_OUT)

HERE = os.path.dirname(os.path.abspath(__file__))
PORT = os.path.dirname(HERE)
ROOT = os.path.dirname(PORT)
RT = os.path.join(ROOT, 'runtime')
sys.path.insert(0, os.path.join(ROOT, 'tools', 'se'))
from lzw import decompress  # noqa: E402

DRVSEG, BANKSEG, STUB, STACKSEG = 0x1000, 0x2000, 0xF000, 0x9000
RET, IRET = 0x0100, 0x0200
OP_INIT, OP_BANK, OP_SHUTDOWN, OP_TIMER, OP_NOTE, OP_CTL, OP_BEND, OP_PROG = range(8)
OPNAMES = ['init', 'bank', 'shutdown', 'timer', 'note', 'ctl', 'bend', 'prog']
# the entries' offsets (the driver's header words 1..8)
ENTRY = {OP_INIT: 0x027E, OP_BANK: 0x0284, OP_SHUTDOWN: 0x02E1, OP_TIMER: 0x0D49,
         OP_NOTE: 0x06B5, OP_CTL: 0x0AC6, OP_BEND: 0x09DD, OP_PROG: 0x0C16}
STATE = (0x28, 0x231)       # the driver's variables and tables

# SRC/music.c's MUS_Sfx: (flags, program + 1, note, velocity, duration, target)
MUS_SFX = [(0, 4, 0x3C, 0x40, 0x3C, 0), (0, 5, 0x30, 0x40, 0x3C, 0), (0, 6, 0x3C, 0x40, 0x0A, 0),
           (0, 7, 0x3C, 0x40, 0x0A, 0), (0, 8, 0x3C, 0x40, 0x0A, 0), (0, 9, 0x3C, 0x40, 0x0A, 0),
           (0, 10, 0x3C, 0x40, 0x3C, 0), (0, 11, 0x3C, 0x40, 0x0A, 0), (0, 12, 0x3C, 0x40, 0x0A, 0),
           (0, 13, 0x3C, 0x40, 0x1E, 0), (0, 14, 0x3C, 0x40, 0x3C, 0), (0, 15, 0x45, 0x40, 0x3C, 0),
           (0, 16, 0x3C, 0x40, 0x3C, 0), (0, 17, 0x3C, 0x40, 0x3C, 0), (0, 18, 0x3C, 0x40, 0x3C, 0),
           (0, 19, 0x3C, 0x40, 0x3C, 0), (0, 20, 0x3C, 0x40, 0x3C, 0), (0, 21, 0x3C, 0x40, 0x3C, 0),
           (0, 22, 0x24, 0x40, 0x3C, 0), (0, 23, 0x3C, 0x40, 0x3C, 0), (0, 24, 0x3C, 0x40, 0x3C, 0),
           (0, 0x29, 0x3C, 0x40, 0x3C, 0), (0, 0x2A, 0x3C, 0x40, 0x3C, 0), (0, 0x2B, 0x3C, 0x40, 0x3C, 0),
           (0, 0x2C, 0x3C, 0x40, 0x3C, 0), (0, 0x2D, 0x3C, 0x40, 0x3C, 0), (2, 0x2E, 0x30, 0x40, 0x5A, 0),
           (0, 0x2F, 0x3C, 0x40, 0x3C, 0), (0, 0x30, 0x3C, 0x40, 0x3C, 0), (0, 0x3C, 0x4D, 0x40, 0x5A, 0),
           (0, 0x3D, 0x3C, 0x40, 0x3C, 0), (0, 0x3E, 0x35, 0x40, 0x3C, 0), (0, 0x3F, 0x3C, 0x40, 0x3C, 0),
           (0, 0x40, 0x3C, 0x40, 0x3C, 0)]


def gamefile(data, name):
    for f in os.listdir(data):
        if f.upper() == name.upper():
            return open(os.path.join(data, f), 'rb').read()
    raise FileNotFoundError(name)


def lib_entry(lib, i):
    """entry i of a .lzc library (a 4-byte size, then 4-byte offsets, top byte 1: LZW-packed)"""
    total = struct.unpack_from('<I', lib, 0)[0]
    n = (struct.unpack_from('<I', lib, 4)[0] & 0xffffff) // 4 - 1
    offs = [struct.unpack_from('<I', lib, 4 + 4 * k)[0] for k in range(n)]
    o, f = offs[i] & 0xffffff, offs[i] >> 24
    end = (offs[i + 1] & 0xffffff) if i + 1 < n else total
    raw = lib[o:end]
    return decompress(raw)[0] if f & 1 else raw


def build_shim():
    out = os.path.join(HERE, 'build')
    os.makedirs(out, exist_ok=True)
    so = os.path.join(out, 'libstrax_shim.so')
    srcs = [os.path.join(HERE, 'strax_shim.c'), os.path.join(RT, 'wou', 'strax.c'), os.path.join(RT, 'wou', 'wou.c'),
            os.path.join(RT, 'third_party', 'nuked-opl3', 'opl3.c')]
    music = os.path.join(ROOT, 'SRC_S', 'music.c')
    objs = []
    # music.c as the port compiles the game's C (port/CMakeLists.txt's GAME_C_OPTS)
    mo = os.path.join(out, 'music.o')
    subprocess.check_call(['gcc', '-c', '-fPIC', '-O1', '-std=gnu89', '-fsigned-char', '-fwrapv',
                           '-fno-strict-aliasing', '-w', '-include', os.path.join(RT, 'include', 'compat.h'),
                           '-I', os.path.join(ROOT, 'SRC_S'), '-I', os.path.join(PORT, 'include'),
                           '-I', os.path.join(RT, 'include'), '-I', os.path.join(RT, 'wou'),
                           '-I', os.path.join(RT, 'sys'), '-I', os.path.join(ROOT, 'exhume', 'runtime', 'include'),
                           '-DPORT_TU_music', music, '-o', mo])
    objs.append(mo)
    subprocess.check_call(['gcc', '-shared', '-fPIC', '-O1', '-fsigned-char', '-fwrapv', '-Wall',
                           '-I', os.path.join(RT, 'wou'), '-I', os.path.join(RT, 'include'), '-I', os.path.join(RT, 'platform'),
                           '-I', os.path.join(RT, 'third_party'), '-o', so] + srcs + objs)
    lib = ctypes.CDLL(so)
    lib.gen_log.restype = ctypes.POINTER(ctypes.c_int32)
    lib.c_state.restype = ctypes.POINTER(ctypes.c_uint8)
    return lib


class Orig:
    """the original driver in unicorn"""

    def __init__(self, image, bank):
        self.mu = mu = Uc(UC_ARCH_X86, UC_MODE_16)
        mu.mem_map(0, 0x110000)
        mu.mem_write(DRVSEG * 16, image)
        mu.mem_write(BANKSEG * 16, bank)
        mu.mem_write(STUB * 16 + RET, b'\xf4')         # hlt: the caller
        mu.mem_write(STUB * 16 + IRET, b'\xcf')        # the chained int 8 handler
        # what HookVector stores at the driver's tDrvInfo + 2 (pOld)
        mu.mem_write(DRVSEG * 16 + 0x16, struct.pack('<HH', IRET, STUB))
        self.writes, self.index, self.pit, self.high = [], 0, 0xffff, 0
        mu.hook_add(UC_HOOK_INSN, self.on_out, None, 1, 0, UC_X86_INS_OUT)
        mu.hook_add(UC_HOOK_INSN, self.on_in, None, 1, 0, UC_X86_INS_IN)
        mu.hook_add(UC_HOOK_INTR, self.on_int)

    def on_out(self, mu, port, size, value, ud):
        if port == 0x388:
            self.index = value & 0xff
        elif port == 0x389:
            self.writes.append(self.index << 8 | (value & 0xff))
        elif port != 0x43:
            raise RuntimeError('out %x' % port)

    def on_in(self, mu, port, size, ud):
        if port == 0x40:            # the PIT's counter (latched: low, then high): counts down
            self.high ^= 1
            if self.high:
                self.pit = (self.pit - 37) & 0xffff
                return self.pit & 0xff
            return self.pit >> 8
        raise RuntimeError('in %x' % port)

    def on_int(self, mu, intno, ud):
        raise RuntimeError('int %02x' % intno)

    def call(self, op, args):
        mu = self.mu
        sp = 0xFFF0
        words = []
        if op == OP_TIMER:          # an interrupt: flags, cs, ip
            words = [0x0202, STUB, RET]
        else:                       # far pascal: the arguments left to right, then cs:ip
            if op == OP_BANK:
                words = [BANKSEG, 0]        # (a far pointer: segment pushed first)
            else:
                words = list(args)
            words += [STUB, RET]
        for w in words:
            sp -= 2
            mu.mem_write(STACKSEG * 16 + sp, struct.pack('<H', w & 0xffff))
        mu.reg_write(UC_X86_REG_SS, STACKSEG)
        mu.reg_write(UC_X86_REG_SP, sp)
        mu.reg_write(UC_X86_REG_DS, 0x0050)
        mu.reg_write(UC_X86_REG_ES, 0x0050)
        mu.reg_write(UC_X86_REG_CS, DRVSEG)
        mu.reg_write(UC_X86_REG_IP, ENTRY[op])
        mu.reg_write(UC_X86_REG_FLAGS, 0x0202)
        self.writes = []
        mu.emu_start(DRVSEG * 16 + ENTRY[op], STUB * 16 + RET, count=50_000_000)
        if mu.reg_read(UC_X86_REG_CS) != STUB or mu.reg_read(UC_X86_REG_IP) != RET:
            raise RuntimeError('%s did not return (%04x:%04x)' % (OPNAMES[op],
                               mu.reg_read(UC_X86_REG_CS), mu.reg_read(UC_X86_REG_IP)))
        if mu.reg_read(UC_X86_REG_SP) != 0xFFF0:
            raise RuntimeError('%s: the stack is off by %d' % (OPNAMES[op], mu.reg_read(UC_X86_REG_SP) - 0xFFF0))
        return self.writes

    def state(self):
        return bytes(self.mu.mem_read(DRVSEG * 16 + STATE[0], STATE[1] - STATE[0]))


def nargs(op):
    return {OP_NOTE: 3, OP_CTL: 3, OP_BEND: 3, OP_PROG: 2}.get(op, 0)


def fmt(ws):
    return ' '.join('%02X=%02X' % (w >> 8, w & 0xff) for w in ws)


def compare(lib, image, bank, calls, label):
    orig = Orig(image, bank)
    bank_buf = ctypes.create_string_buffer(bank, len(bank))
    img_buf = ctypes.create_string_buffer(image, len(image))
    if not lib.c_attach(img_buf):
        print('strax.c refused the driver image')
        return 1
    wp = ctypes.POINTER(ctypes.c_int32)()
    nwrites = 0
    for i, (op, a, b, c, expect) in enumerate(calls):
        ow = orig.call(op, (a, b, c)[:nargs(op)])
        n = lib.c_call(op, a, b, c, bank_buf, ctypes.byref(wp))
        cw = [wp[k] for k in range(n)]
        if expect is not None and expect != ow:
            print('%s: call %d (%s %d %d %d): the trace\'s writes are not the original\'s'
                  % (label, i, OPNAMES[op], a, b, c))
            print('  original: %s\n  trace:    %s' % (fmt(ow), fmt(expect)))
            return 1
        if ow != cw:
            print('%s: call %d (%s %d %d %d): the writes differ' % (label, i, OPNAMES[op], a, b, c))
            print('  original: %s\n  C:        %s' % (fmt(ow), fmt(cw)))
            return 1
        nwrites += len(ow)
        if i % 500 == 0 or i == len(calls) - 1:
            cs = bytes(lib.c_state()[STATE[0]:STATE[1]])
            os_ = orig.state()
            if cs != os_:
                k = next(j for j in range(len(cs)) if cs[j] != os_[j])
                print('%s: after call %d (%s): the driver\'s variables differ at cs:%04X: original %02X, C %02X'
                      % (label, i, OPNAMES[op], STATE[0] + k, os_[k], cs[k]))
                return 1
    counts = {}
    for op, *_ in calls:
        counts[OPNAMES[op]] = counts.get(OPNAMES[op], 0) + 1
    print('%s: %d calls (%s), %d OPL register writes: identical'
          % (label, len(calls), ', '.join('%s %d' % kv for kv in sorted(counts.items())), nwrites))
    return 0


def library_calls(lib, songs, ticks):
    """the library's calls (music.c with the recording driver) for every song"""
    bufs = [ctypes.create_string_buffer(s, len(s)) for s in songs]
    sfx = [ctypes.create_string_buffer(struct.pack('<BBBBhBB', *s, 0), 8) for s in MUS_SFX]
    lib.gen_start()
    k = 0
    for i, song in enumerate(bufs):
        lib.gen_play(song)
        for t in range(ticks):
            if t % 37 == 11:        # a sound effect (mono, or stereo at a pan) now and then
                lib.gen_sfx(sfx[k % len(sfx)], 1 if k % 5 == 4 else 0, 0x7f - (k % 3) * 0x20, (k * 29) % 128)
                k += 1
            if t == ticks // 4:
                lib.gen_volume(0x80 + (i % 3) * 0x40)
            if t == ticks // 3 and i % 3 == 1:
                lib.gen_music_on(0)
            if t == ticks // 3 + 60 and i % 3 == 1:
                lib.gen_music_on(1)
            if t == ticks // 2 and i % 4 == 2:
                lib.gen_stop_sfx()
            if t == ticks // 2 and i % 4 == 3:          # queued: at the song's next loop point
                lib.gen_next(bufs[(i + 5) % len(bufs)])
            if t == ticks - 120:
                if i % 2:
                    lib.gen_fade(60)
                else:
                    lib.gen_fade_to(bufs[(i + 1) % len(bufs)], 30)
            lib.gen_tick()
    lib.gen_shutdown()
    n = ctypes.c_int()
    p = lib.gen_log(ctypes.byref(n))
    return [(p[4 * j], p[4 * j + 1], p[4 * j + 2], p[4 * j + 3], None) for j in range(n.value)]


def trace_calls(path):
    """a port run's SE_STRAX_TRACE: C <entry> a b c, then its writes W reg val"""
    ops = {n: i for i, n in enumerate(OPNAMES)}
    calls = []
    for line in open(path):
        f = line.split()
        if not f:
            continue
        if f[0] == 'C':
            calls.append([ops[f[1]], int(f[2]), int(f[3]), int(f[4]), []])
        elif f[0] == 'W' and calls:
            calls[-1][4].append(int(f[1], 16) << 8 | int(f[2], 16))
    return [tuple(c) for c in calls]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--ticks', type=int, default=2400, help='timer ticks per song (60 a second)')
    ap.add_argument('--data', default=os.environ.get('SE_GAMEDATA', os.path.join(ROOT, 'gamedata', 'SAVAGE')))
    ap.add_argument('--trace', help="a port run's SE_STRAX_TRACE file to replay")
    args = ap.parse_args()

    image = lib_entry(gamefile(args.data, 'STRAX.DRV'), 1)
    bank = lib_entry(gamefile(args.data, 'SAVAGE.TIM'), 1)
    lib = build_shim()
    if args.trace:
        return compare(lib, image, bank, trace_calls(args.trace), 'trace')
    music = gamefile(args.data, 'MUSIC.LZC')
    songs = [lib_entry(music, i) for i in range(18)]
    calls = library_calls(lib, songs, args.ticks)
    if compare(lib, image, bank, calls, '18 songs'):
        return 1
    # SAVAGE.TIM has no percussion timbre (byte 0Bh), so the game never puts the chip in rhythm
    # mode: the same calls again with the drum programs InitSound gives channels 10..26, and two
    # programs the songs change to (18h, 30h: the chip goes into rhythm mode during the songs),
    # made percussion timbres (bass drum .. hi-hat in turn), for the driver's rhythm mode
    rhythm = bytearray(bank)
    k = 0
    for i in range(bank[0]):
        prog = rhythm[1 + 48 * i + 0x2F]
        if 0x80 <= prog <= 0x93 or prog in (0x18, 0x30):
            rhythm[1 + 48 * i + 0x0B] = 6 + k % 5
            k += 1
    return compare(lib, image, bytes(rhythm), calls, '18 songs, rhythm mode')


if __name__ == '__main__':
    sys.exit(main())
