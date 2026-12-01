#!/usr/bin/env python3
"""Differential test of port/savage/osilib (SAVAGE.EXE's own assembly library in C) against
the original routines of SAVAGE.EXE.

The original runs from SAVAGE.EXE itself (gamedata/SAVAGE, or $SE_GAMEDIR; loaded with its
relocations at segment 1000h, DS = SS = DGROUP) in unicorn; the C is the library compiled as
SAVAGE.EXE's C is (the runtime's compat.h force-included) with port/tests/sosi_shim.c into a
shared library, driven through ctypes. Both get the same inputs: structures at the same DS
offsets (the C's host structures registered with the shim at those offsets), fonts, strings,
shapes and palettes at the same linear addresses of their DOS memory. Outside the library
both sides have stand-ins that log each call with its arguments, pointers as DOS values:
TM.DRV's entries (D_2020, D_2024, drvPutChar, D_2B3A, D_3530, D_2BC6, D_2B34, D_2B8C), the
callbacks, the routines of other modules (malloc, free, exit, MEM_alloc, MEM_free,
SetTimerRate, HookVector, UnhookAll, TimerDelay, the OSI error handler), the mouse driver
(int 33h), the retrace bit (IN on the CRT status port: every read toggles bit 3, the reads
counted), the vectors (int 21h AH=35h/25h), the clock (2Ch), the file calls (42h, 40h), the
BIOS keyboard (int 16h), int 10h AX=1012h, int 15h, the timer chip (ports 43h/40h). After
every call the logs, the results and the memory each routine may write are compared: the
library's DGROUP variables, the code segments' variables (events, KEYB, the mouse's busy
bytes), the structures, the event queue and buffers, palettes, the screen.

  TEXT    TXT_puts (justifications 0-4), TXT_putc, TXT_putcAL, TXT_gotoxy, TXT_charWidth,
          TXT_bufc, TXT_scrollUp, TXT_scrollUp1, TXT_clearLine, TXT_copyLine, TXT_newLine,
          TXT_cr: SAVAGE.FNT and random fonts, random windows, cursors, strings
  SHAPE   SHP_count, SHP_rect, SHP_size, SHP_maxSize, SHP_height (SHPHIGH.C) on random files
  VIDEO   VID_initPort, VID_waitRetrace, VID_inRetrace, PAL_setAll
  MOUSE   random sequences of MOUSE_init/serve/show/hide/restoreBG/saveBG/clamp/draw
  EVENTS  EvtInstall, then random sequences of every routine of events.asm and EVT_get
  KEYB    KeyboardInstall (Tandy or not), the interrupt on random scan codes in every mode,
          KeyboardClear/ClearAll/Remove/SetCallback
  CALIB   DrvCountLoop with random counts and ticks, DrvCalibrate
  RANDOM  SeedRandom, Random
  WRITE   DOS_write: sizes over 64 KB, the seek, errors, short writes, retries

  python3 port/tests/sosi_diff.py [--quick] [--seed N] [test...]

(the Windows Python has no unicorn here: run it with WSL's, ~/.venvs/u6tests/bin/python)
Exit status 0 when everything matched.
"""
import ctypes
import os
import random
import struct
import subprocess
import sys
import tempfile

from unicorn import Uc, UC_ARCH_X86, UC_MODE_16, UC_HOOK_INTR, UC_HOOK_INSN, UC_HOOK_CODE
from unicorn.x86_const import (UC_X86_REG_AX, UC_X86_REG_BX, UC_X86_REG_CX, UC_X86_REG_DX,
                               UC_X86_REG_SI, UC_X86_REG_DI, UC_X86_REG_BP,
                               UC_X86_REG_SP, UC_X86_REG_CS, UC_X86_REG_DS, UC_X86_REG_ES,
                               UC_X86_REG_SS, UC_X86_REG_EFLAGS, UC_X86_REG_IP,
                               UC_X86_INS_IN, UC_X86_INS_OUT)

HERE = os.path.dirname(os.path.abspath(__file__))
PORT = os.path.dirname(HERE)
ROOT = os.path.dirname(PORT)
RT = os.path.join(ROOT, 'runtime')
GAMEDIR = os.environ.get('SE_GAMEDIR', os.path.join(ROOT, 'gamedata', 'SAVAGE'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'se'))
import lzw  # noqa: E402

QUICK = '--quick' in sys.argv

LOAD = 0x1000            # SAVAGE.EXE's load segment
DGROUP = LOAD + 0x0DAA
STOP = 0x00500           # a HLT: the return address of every call
STUBSEG = 0x0080         # stand-ins: STUBSEG:10h*id for the callbacks, 200h+ for the driver
DRV_STUB = 0x200
HANDLER_STUB = 0x300     # osiErrorHandler

# DS offsets of the test's own data (above SAVAGE.EXE's BSS, 2814-4344, and its stack)
DS_SURF = 0x5000
DS_TEXT = 0x5100
DS_RECT = 0x5200
DS_MOUSE = 0x5300
DS_EVT = 0x5400
DS_XY = 0x5420
DS_LINES = 0x6000
DS_BUF = 0x7000
DS_QUEUE = 0x8000

# linear addresses of the test's far data (both sides' DOS memory)
FONT = 0x40000
STR = 0x41000
SHAPES = 0x50000
SAVEBUF = 0x58000
PAL = 0x60000
BUSY1 = 0x70000          # what D_201A points at
BUSY2 = 0x70010          # D_34F2
WBUF = 0x30000

# the library's DGROUP variables: (DS offset, size, name in the C, kind)
#   kind: 'w' word, 'b' byte, 'l' long, 'n' near pointer (host pointer in the C), 'f' far
OSIDATA = [(0x2014, 2, 'D_2014', 'w'), (0x2016, 4, 'D_2016', 'f'), (0x201A, 4, 'D_201A', 'f'),
           (0x201E, 2, 'pText', 'n'), (0x202C, 2, 'D_202C', 'w'), (0x202E, 2, 'D_202E', 'w'),
           (0x2030, 2, 'D_2030', 'w'), (0x2032, 2, 'D_2032', 'w')]
TXTJUST = [(0x2034, 4, 'D_2034', 'f'), (0x2038, 2, 'D_2038', 'w'), (0x203A, 2, 'D_203A', 'w'),
           (0x203C, 2, 'D_203C', 'w'), (0x203E, 2, 'D_203E', 'w'), (0x2040, 2, 'D_2040', 'w'),
           (0x2042, 1, 'D_2042', 'b'), (0x2043, 1, 'D_2043', 'b'), (0x2044, 1, 'D_2044', 'b'),
           (0x2045, 2, 'D_2045', 'w'), (0x2047, 2, 'D_2047', 'w')]
EVENTS = [(0x205A, 2, 'D_205A', 'w'), (0x205C, 2, 'D_205C', 'w'), (0x205E, 1, 'D_205E', 'b'),
          (0x205F, 1, 'D_205F', 'b'), (0x2060, 1, 'D_2060', 'b'), (0x2061, 2, 'D_2061', 'w'),
          (0x2063, 1, 'D_2063', 'b'), (0x2064, 2, 'D_2064', 'w'), (0x2066, 4, 'D_2066', 'l'),
          (0x206A, 4, 'D_206A', 'l'), (0x206E, 4, 'D_206E', 'l'), (0x2072, 2, 'D_2072', 'w'),
          (0x2074, 2, 'D_2074', 'w'), (0x2076, 4, 'D_2076', 'l'), (0x207A, 2, 'D_207A', 'w'),
          (0x207C, 2, 'D_207C', 'w'), (0x207E, 2, 'D_207E', 'w'), (0x2080, 4, 'D_2080', 'l'),
          (0x2084, 4, 'D_2084', 'l'), (0x2088, 2, 'D_2088', 'w'), (0x208A, 2, 'D_208A', 'w'),
          (0x208C, 2, 'D_208C', 'w'), (0x208E, 2, 'D_208E', 'w'), (0x2090, 2, 'D_2090', 'w'),
          (0x2092, 2, 'D_2092', 'w'), (0x2094, 2, 'D_2094', 'w'), (0x2096, 2, 'D_2096', 'n'),
          (0x2098, 2, 'D_2098', 'n'), (0x209A, 2, 'D_209A', 'n'), (0x209C, 2, 'D_209C', 'n')]
MOUSDATA = [(0x209E, 4, 'D_209E', 'f'), (0x20A2, 2, 'D_20A2', 'n'), (0x20BE, 2, 'D_20BE', 'w'),
            (0x20C0, 2, 'D_20C0', 'w'), (0x20C2, 2, 'D_20C2', 'w'), (0x20C4, 2, 'D_20C4', 'w'),
            (0x20C6, 1, 'D_20C6', 'b')]
CALIB = [(0x2418, 1, 'drvCalCounting', 'b'), (0x2419, 1, 'drvCalNSamples', 'b'),
         (0x2446, 2, 'drvCalCount', 'w'), (0x2448, 2, 'drvCalCountHi', 'w'),
         (0x244E, 2, 'drvCallsPerTick', 'w'), (0x2454, 1, 'drvCalDone', 'b')]
OTHER = [(0x2458, 2, 'timerRate', 'w'), (0x240C, 2, 'osiError', 'w'), (0x204A, 2, 'vidMode', 'w')]

# the routines (frame:offset in SAVAGE.EXE)
R = {
    'SHP_maxSize': (0x073C, 0x000C), 'SHP_size': (0x0742, 0x0006), 'SHP_rect': (0x0746, 0x000A),
    'SHP_count': (0x0750, 0x0006), 'SHP_height': (0x0731, 0x000C),
    'TXT_puts': (0x0756, 0x0002), 'TXT_gotoxy': (0x077E, 0x000C), 'TXT_charWidth': (0x0780, 0x0004),
    'TXT_bufc': (0x0782, 0x0000), 'TXT_putc': (0x0784, 0x0002), 'TXT_putcAL': (0x0784, 0x0016),
    'TXT_cr': (0x0784, 0x006C), 'TXT_newLine': (0x0784, 0x0079), 'TXT_scrollUp': (0x07B8, 0x0000),
    'TXT_scrollUp1': (0x07B8, 0x001A), 'TXT_clearLine': (0x07BD, 0x0008),
    'TXT_copyLine': (0x07C1, 0x0004),
    'VID_initPort': (0x07D6, 0x0004), 'VID_waitRetrace': (0x07D7, 0x0008),
    'VID_inRetrace': (0x07D8, 0x0008), 'PAL_setAll': (0x08E2, 0x000A),
    'EvtNoCallback': (0x07D9, 0x002A), 'EvtInstall': (0x07D9, 0x0067), 'EvtUninstall': (0x07D9, 0x01A7),
    'EvtSetRate': (0x07D9, 0x01CB), 'EvtMouseInit': (0x07D9, 0x0209), 'EvtMouseFree': (0x07D9, 0x0275),
    'EvtQueue': (0x07D9, 0x0294), 'EvtDebugMark': (0x07D9, 0x03CE), 'EvtPollMouse': (0x07D9, 0x03DF),
    'EvtTimerHandler': (0x07D9, 0x0502), 'EvtIret': (0x07D9, 0x0587), 'EvtCheckKeys': (0x07D9, 0x058C),
    'EvtFillScreen': (0x07D9, 0x05DD), 'EvtKeyCallback': (0x07D9, 0x05F5), 'EvtFlush': (0x07D9, 0x06AC),
    'EvtQueueHeldKeys': (0x07D9, 0x06C5), 'EvtFind': (0x07D9, 0x06F5), 'EvtPeek': (0x07D9, 0x0729),
    'EvtTake': (0x07D9, 0x074B), 'EvtDiscard': (0x07D9, 0x0775), 'EvtPending': (0x07D9, 0x0793),
    'EvtCheckAltX': (0x07D9, 0x07A7), 'EvtUpdate': (0x07D9, 0x07CE), 'EvtSetMousePos': (0x07D9, 0x0830),
    'EvtSetTickCallback': (0x07D9, 0x0859), 'EvtSetAltXCallback': (0x07D9, 0x0889),
    'EvtSetPeriodicCallback': (0x07D9, 0x08B7), 'EvtGetMousePos': (0x07D9, 0x08E3),
    'EVT_get': (0x0869, 0x000E), 'MOUSE_init': (0x086E, 0x0006), 'MOUSE_serve': (0x0876, 0x000E),
    'MOUSE_show': (0x0880, 0x0005), 'MOUSE_hide': (0x0884, 0x0003), 'MOUSE_restoreBG': (0x0888, 0x0006),
    'MOUSE_saveBG': (0x088A, 0x000C), 'MOUSE_clamp': (0x088A, 0x003B), 'MOUSE_draw': (0x0892, 0x0008),
    'KeyboardInstall': (0x0CB5, 0x01AB), 'KeyboardClear': (0x0CB5, 0x0232),
    'KeyboardClearAll': (0x0CB5, 0x0264), 'KeyboardRemove': (0x0CB5, 0x0281),
    'KeyboardSetCallback': (0x0CB5, 0x02A7), 'nullCallback': (0x0CB5, 0x02BF), 'keybInt': (0x0CB5, 0x02C0),
    'DrvCountLoop': (0x0C97, 0x0002), 'DrvCalibTimerInt': (0x0C97, 0x006E), 'DrvCalibrate': (0x0C97, 0x00BE),
    'Random': (0x0D23, 0x0027), 'SeedRandom': (0x0D23, 0x004B), 'DOS_write': (0x0C12, 0x0000),
    # outside the library: stand-ins
    'malloc': (0x0000, 0x32BF), 'free': (0x0000, 0x31F0), 'exit': (0x0000, 0x060E),
    'MEM_alloc': (0x0BC5, 0x00AD), 'MEM_free': (0x0BC5, 0x0126), 'HookVector': (0x0CED, 0x000E),
    'SetTimerRate': (0x0CED, 0x00A5), 'TimerDelay': (0x0CED, 0x0106), 'UnhookAll': (0x0CED, 0x0187),
}
# the code pointers both sides know (sosi_shim.c's known[]): index -> routine or stub
KNOWN = [None, 'EvtNoCallback', 'EvtIret', 'EvtTimerHandler', 'EvtKeyCallback', 'keybInt',
         'nullCallback', 'DrvCalibTimerInt', 'cb_onmove', 'cb_tick', 'cb_periodic', 'cb_altx',
         'cb_init', 'cb_key', 'cb_oldtimer', 'old_vector', 'cb_oldint9', 'cb_oldint8']
IRET_STUBS = {'cb_oldtimer', 'old_vector', 'cb_oldint9', 'cb_oldint8'}
EVT_CS = LOAD + 0x07D9
KEYB_CS = LOAD + 0x0CB5


def w16(v):
    return v & 0xFFFF


def s16(v):
    v &= 0xFFFF
    return v - 0x10000 if v & 0x8000 else v


def gamefile(name):
    for f in os.listdir(GAMEDIR):
        if f.upper() == name.upper():
            return open(os.path.join(GAMEDIR, f), 'rb').read()
    raise FileNotFoundError(name)


def load_image():
    d = gamefile('SAVAGE.EXE')
    h = struct.unpack_from('<14H', d)
    cblp, cp, crlc, cparhdr, lfarlc = h[1], h[2], h[3], h[4], h[12]
    size = (cp - 1) * 512 + cblp if cblp else cp * 512
    image = bytearray(d[cparhdr * 16:size])
    for i in range(crlc):
        off, seg = struct.unpack_from('<HH', d, lfarlc + 4 * i)
        p = seg * 16 + off
        v = struct.unpack_from('<H', image, p)[0]
        struct.pack_into('<H', image, p, w16(v + LOAD))
    return image


def savage_font():
    d = gamefile('SAVAGE.FNT')
    o = struct.unpack_from('<I', d, 4)[0]
    raw = d[o & 0xFFFFFF:]
    if o >> 24 == 1:
        out = lzw.decompress(raw)
        raw = bytes(out[0] if isinstance(out, tuple) else out)
    return raw


# ---------------------------------------------------------------- the C side

LIB_C = ['shape.c', 'text.c', 'video.c', 'mouse.c', 'events.c', 'keyb.c', 'calibdrv.c',
         'random.c', 'doswrite.c']


def wslpath(p):
    return p


def build_lib(tmp):
    cc = os.environ.get('CC', 'gcc')
    inc = ['-include', os.path.join(RT, 'include', 'compat.h'),
           '-I', os.path.join(ROOT, 'SRC_S'), '-I', os.path.join(PORT, 'include'),
           '-I', os.path.join(RT, 'include'), '-I', os.path.join(RT, 'sys'),
           '-I', os.path.join(RT, 'platform'), '-I', os.path.join(ROOT, 'exhume', 'runtime', 'include')]
    opts = ['-std=gnu89', '-fsigned-char', '-fwrapv', '-fno-strict-aliasing', '-O1', '-g', '-fPIC', '-w']
    objs = []
    srcs = [(os.path.join(PORT, 'savage', 'osilib', f), []) for f in LIB_C]
    srcs.append((os.path.join(ROOT, 'SRC_S', 'OSILIB', 'SHPHIGH.C'), ['-x', 'c']))
    srcs.append((os.path.join(HERE, 'sosi_shim.c'), []))
    for src, extra in srcs:
        o = os.path.join(tmp, os.path.basename(src) + '.o')
        defs = ['-Dmalloc=shim_malloc', '-Dfree=shim_free'] if src.endswith('events.c') else []
        subprocess.check_call([cc] + opts + defs + inc + extra + ['-c', src, '-o', o])
        objs.append(o)
    # the port's own machine (hw.c) is not linked under test, but must compile
    subprocess.check_call([cc] + opts + inc + ['-c', os.path.join(PORT, 'savage', 'osilib', 'hw.c'),
                                              '-o', os.path.join(tmp, 'hw.o')])
    out = os.path.join(tmp, 'libsosi_test.so')
    subprocess.check_call([cc, '-shared', '-o', out] + objs)
    return out


class CSurface(ctypes.Structure):
    _pack_ = 1
    _fields_ = [('seg', ctypes.c_uint16), ('lines', ctypes.c_void_p), ('left', ctypes.c_int16),
                ('top', ctypes.c_int16), ('right', ctypes.c_int16), ('bottom', ctypes.c_int16),
                ('pixels', ctypes.c_void_p)]


class CText(ctypes.Structure):
    _pack_ = 1
    _fields_ = [('surface', ctypes.c_void_p), ('curX', ctypes.c_int16), ('curY', ctypes.c_int16),
                ('font', ctypes.c_void_p), ('fg', ctypes.c_uint8), ('bg', ctypes.c_uint8),
                ('buffer', ctypes.c_void_p), ('bufPtr', ctypes.c_void_p), ('justify', ctypes.c_uint8)]


class CMouse(ctypes.Structure):
    _pack_ = 1
    _fields_ = [('posX', ctypes.c_int16), ('posY', ctypes.c_int16), ('buttonL', ctypes.c_uint8),
                ('buttonR', ctypes.c_uint8), ('buttonM', ctypes.c_uint8), ('status', ctypes.c_int16),
                ('shapes', ctypes.c_void_p), ('shapeIndex', ctypes.c_int16), ('saveBuf', ctypes.c_void_p),
                ('mSurface', ctypes.c_void_p), ('onMove', ctypes.c_void_p), ('installed', ctypes.c_uint8)]


class CEvtCode(ctypes.Structure):
    _pack_ = 1
    _fields_ = [('altX', ctypes.c_void_p), ('oldTimer', ctypes.c_void_p), ('chain', ctypes.c_void_p),
                ('cv_000E', ctypes.c_void_p), ('tick', ctypes.c_void_p), ('periodic', ctypes.c_void_p),
                ('cv_001A', ctypes.c_uint16), ('ticksLeft', ctypes.c_uint16), ('ticksEach', ctypes.c_uint16),
                ('altXPressed', ctypes.c_uint8), ('inHandler', ctypes.c_uint8), ('noQueue', ctypes.c_uint8),
                ('periodLeft', ctypes.c_uint16), ('periodN', ctypes.c_uint16), ('installed', ctypes.c_uint16),
                ('inQueue', ctypes.c_uint8)]


class CKeyb(ctypes.Structure):
    _pack_ = 1
    _fields_ = [('keyCode', ctypes.c_uint16), ('keepBios', ctypes.c_uint16), ('installed', ctypes.c_uint8),
                ('kbMode', ctypes.c_uint8), ('lastScan', ctypes.c_uint8), ('oldInt9', ctypes.c_void_p),
                ('callback', ctypes.c_void_p), ('tandy', ctypes.c_uint16), ('rightAlt', ctypes.c_uint8),
                ('leftAlt', ctypes.c_uint8), ('keyHit', ctypes.c_uint8), ('nInts', ctypes.c_uint16),
                ('xlat', ctypes.c_uint8 * 256)]


CTYPES = {'w': ctypes.c_uint16, 'b': ctypes.c_uint8, 'l': ctypes.c_uint32, 'n': ctypes.c_void_p,
          'f': ctypes.c_void_p}


class CSide:
    def __init__(self, path):
        self.lib = lib = ctypes.CDLL(path)
        lib.shim_arena.restype = ctypes.c_void_p
        self.arena = lib.shim_arena()
        lib.shim_log.restype = ctypes.POINTER(ctypes.c_int32)
        lib.shim_ptr.restype = ctypes.c_void_p
        lib.shim_fn.restype = ctypes.c_void_p
        lib.shim_fn_id.argtypes = [ctypes.c_void_p]
        lib.shim_region.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint16]
        lib.shim_set_malloc.argtypes = [ctypes.c_void_p]
        lib.shim_vectors.restype = ctypes.POINTER(ctypes.c_void_p)
        lib.shim_gargs.restype = ctypes.POINTER(ctypes.c_int32)
        lib.shim_gptr.restype = ctypes.POINTER(ctypes.c_void_p)
        lib.shim_set_dgroup(DGROUP * 16)
        for which, cls in enumerate((CSurface, CText, CMouse, CEvtCode, CKeyb)):
            if lib.shim_sizeof(which) != ctypes.sizeof(cls):
                raise RuntimeError('%s: %d bytes in C, %d here' % (cls.__name__, lib.shim_sizeof(which),
                                                                    ctypes.sizeof(cls)))
        self.ret = (ctypes.c_int32 * 64).in_dll(lib, 'shim_ret')
        self.mouse = (ctypes.c_int32 * 4).in_dll(lib, 'shim_mouse')
        self.regions = []
        lib.shim_drivers()
        lib.shim_reset_callbacks()
        # host memory standing at DS offsets
        self.surf = CSurface()
        self.text = CText()
        self.mouse_s = CMouse()
        self.lines = (ctypes.c_uint16 * 200)()
        self.buf = ctypes.create_string_buffer(0x400)
        self.queue = ctypes.create_string_buffer(0x1000)
        self.evt = ctypes.create_string_buffer(16)
        self.xy = (ctypes.c_int16 * 2)()
        self.rect = (ctypes.c_int16 * 4)()
        self.region(self.surf, DS_SURF)
        self.region(self.text, DS_TEXT)
        self.region(self.mouse_s, DS_MOUSE)
        self.region(self.lines, DS_LINES)
        self.region(self.buf, DS_BUF)
        self.region(self.queue, DS_QUEUE)
        self.region(self.evt, DS_EVT)
        self.region(self.xy, DS_XY)
        self.region(self.rect, DS_RECT)
        self.region_at(ctypes.addressof(ctypes.c_uint8.in_dll(lib, 'D_2B1A')), 26, 0x2B1A)
        self.region_at(ctypes.addressof(CMouse.in_dll(lib, 'D_20A4')), ctypes.sizeof(CMouse), 0x20A4)
        lib.shim_set_malloc(ctypes.addressof(self.queue))
        self.var('D_201A', 'f').value = self.ptr(BUSY1)
        self.var('D_34F2', 'f').value = self.ptr(BUSY2)

    def region(self, obj, off):
        self.region_at(ctypes.addressof(obj), ctypes.sizeof(obj), off)

    def region_at(self, addr, size, off):
        self.regions.append((addr, size, off))
        self.lib.shim_region(addr, size, off)

    def near_of(self, p):
        if not p:
            return 0
        for a, n, off in self.regions:
            if a <= p < a + n:
                return w16(off + p - a)
        return -0x10000

    def far_of(self, p):
        if not p:
            return 0
        if self.arena <= p < self.arena + 0x110000:
            return p - self.arena
        n = self.near_of(p)
        return n if n < 0 else DGROUP * 16 + n

    def ptr(self, lin):
        return self.arena + lin

    def near_ptr(self, off):
        for a, n, o in self.regions:
            if o <= off < o + n:
                return a + off - o
        raise KeyError('DS:%04X has no host memory' % off)

    def write(self, lin, data):
        ctypes.memmove(self.arena + lin, bytes(data), len(data))

    def read(self, lin, n):
        return ctypes.string_at(self.arena + lin, n)

    def var(self, name, kind):
        return CTYPES[kind].in_dll(self.lib, name)

    def fn_id(self, p):
        return self.lib.shim_fn_id(p) if p else 0

    def fn(self, name):
        return self.lib.shim_fn(KNOWN.index(name)) if name else None

    def take_log(self):
        n = self.lib.shim_loglen()
        buf = self.lib.shim_log()
        out, i = [], 0
        while i < n:
            k = buf[i + 1]
            out.append((buf[i],) + tuple(buf[i + 2:i + 2 + k]))
            i += 2 + k
        self.lib.shim_logclear()
        return out

    def vars(self, table):
        out = {}
        for off, size, name, kind in table:
            v = self.var(name, kind).value or 0
            if kind == 'n':
                v = self.near_of(v)
            elif kind == 'f':
                v = self.far_of(v)
            out[name] = v
        return out


# ---------------------------------------------------------------- the original

class Machine:
    def __init__(self, image):
        self.uc = uc = Uc(UC_ARCH_X86, UC_MODE_16)
        uc.mem_map(0, 0x120000)
        uc.mem_write(LOAD * 16, bytes(image))
        uc.mem_write(STOP, b'\xf4')
        self.ds = DGROUP
        self.log = []
        self.ret = [0] * 64
        self.mouse = [0, 0, 0, 0]
        self.keys = []
        self.scan = 0
        self.retrace = 0
        self.vs_reads = 0
        self.pit = []
        self.dac = bytes(768)
        self.calib_at = []
        self.calib_calls = 0
        self.write_plan = {}
        self.nwrites = 0
        self.stopped = None
        uc.hook_add(UC_HOOK_INTR, self._intr)
        uc.hook_add(UC_HOOK_INSN, self._in, None, 1, 0, UC_X86_INS_IN)
        uc.hook_add(UC_HOOK_INSN, self._out, None, 1, 0, UC_X86_INS_OUT)
        # the callbacks' stand-ins: STUBSEG:10h*id
        self.stub_at = {}
        for i, name in enumerate(KNOWN):
            if name and name.startswith(('cb_', 'old_')):
                a = STUBSEG * 16 + 0x10 * i
                uc.mem_write(a, b'\xcf' if name in IRET_STUBS else b'\xcb')
                self.stub_at[a] = name
                uc.hook_add(UC_HOOK_CODE, self._stub, None, a, a)
        for k in range(1, 9):
            a = STUBSEG * 16 + DRV_STUB + 0x10 * k
            uc.mem_write(a, b'\xcb')
            self.stub_at[a] = 'drv%d' % k
            uc.hook_add(UC_HOOK_CODE, self._stub, None, a, a)
        a = STUBSEG * 16 + HANDLER_STUB
        uc.mem_write(a, b'\xcb')
        self.stub_at[a] = 'handler'
        uc.hook_add(UC_HOOK_CODE, self._stub, None, a, a)
        for name in ('malloc', 'free', 'exit', 'MEM_alloc', 'MEM_free', 'HookVector', 'SetTimerRate',
                     'TimerDelay', 'UnhookAll'):
            a = self.lin(name)
            uc.mem_write(a, b'\xcb')
            self.stub_at[a] = name
            uc.hook_add(UC_HOOK_CODE, self._stub, None, a, a)
        # the retrace waits' RET: the reads they made
        for name, off in (('VID_waitRetrace', 0x16), ('VID_inRetrace', 0x11)):
            f, _ = R[name]
            a = (LOAD + f) * 16 + off
            if uc.mem_read(a, 1) != b'\xcb':
                raise RuntimeError('%s: no RETF at +%X' % (name, off))
            uc.hook_add(UC_HOOK_CODE, self._vsync_end, 1 if name == 'VID_waitRetrace' else 2, a, a)
        # the driver's entries and the error handler
        for k, off in enumerate((0x2028, 0x2020, 0x2024, 0x2B3A, 0x3530, 0x2BC6, 0x2B34, 0x2B8C)):
            self.dsw(off, DRV_STUB + 0x10 * (k + 1))
            self.dsw(off + 2, STUBSEG)
        self.dsw(0x240E, HANDLER_STUB)
        self.dsw(0x2410, STUBSEG)
        # D_201A, D_34F2: words both sides set
        self.dsw(0x201A, BUSY1 & 15)
        self.dsw(0x201C, BUSY1 >> 4)
        self.dsw(0x34F2, BUSY2 & 15)
        self.dsw(0x34F4, BUSY2 >> 4)
        # the vectors: 8 and 9 the "previous" handlers
        self.set_ivt(8, self.fn_far('cb_oldint8'))
        self.set_ivt(9, self.fn_far('cb_oldint9'))

    # -- addresses
    def lin(self, name):
        f, o = R[name]
        return (LOAD + f) * 16 + o

    def far(self, name):
        f, o = R[name]
        return (LOAD + f, o)

    def fn_far(self, name):
        """a known code pointer as (seg, off)"""
        if name is None:
            return (0, 0)
        i = KNOWN.index(name)
        if name.startswith(('cb_', 'old_')):
            return (STUBSEG, 0x10 * i)
        return self.far(name)

    def fn_id(self, seg, off):
        if seg == 0 and off == 0:
            return 0
        for i, name in enumerate(KNOWN):
            if name and self.fn_far(name) == (seg, off):
                return i
        if seg == DGROUP and off == 0:
            return 0
        return -1

    def set_ivt(self, n, sf):
        self.wr16(4 * n, sf[1])
        self.wr16(4 * n + 2, sf[0])

    # -- registers and memory
    def r(self, reg):
        return self.uc.reg_read(reg)

    def w(self, reg, v):
        self.uc.reg_write(reg, v & 0xFFFF)

    def flag(self, bit, on):
        f = self.uc.reg_read(UC_X86_REG_EFLAGS)
        self.uc.reg_write(UC_X86_REG_EFLAGS, (f | bit) if on else (f & ~bit))

    def rd16(self, lin):
        return struct.unpack('<H', self.uc.mem_read(lin, 2))[0]

    def wr16(self, lin, v):
        self.uc.mem_write(lin, struct.pack('<H', w16(v)))

    def dsw(self, off, v=None):
        if v is None:
            return self.rd16(self.ds * 16 + off)
        self.wr16(self.ds * 16 + off, v)

    def dsb(self, off, v=None):
        if v is None:
            return self.uc.mem_read(self.ds * 16 + off, 1)[0]
        self.uc.mem_write(self.ds * 16 + off, bytes([v & 0xFF]))

    def read(self, lin, n):
        return bytes(self.uc.mem_read(lin, n))

    def write(self, lin, data):
        self.uc.mem_write(lin, bytes(data))

    def stack(self, i):
        sp = self.r(UC_X86_REG_SS) * 16 + self.r(UC_X86_REG_SP)
        return self.rd16(sp + 4 + 2 * i)

    def farlin(self, off, seg):
        return seg * 16 + off

    # -- the stand-ins
    def _stub(self, uc, addr, size, ud):
        name = self.stub_at[addr]
        L = self.log.append
        st = self.stack
        if name == 'cb_onmove':
            L((10,))
        elif name == 'cb_tick':
            L((11,))
        elif name == 'cb_periodic':
            L((12,))
        elif name == 'cb_altx':
            L((13,))
            self.w(UC_X86_REG_AX, self.ret[13])
        elif name == 'cb_init':
            L((14,))
            self.w(UC_X86_REG_AX, self.ret[14])
        elif name == 'cb_key':
            L((15, self.r(UC_X86_REG_AX)))
        elif name == 'cb_oldtimer':
            L((16,))
        elif name == 'old_vector':
            L((17,))
        elif name == 'cb_oldint9':
            L((18,))
        elif name == 'cb_oldint8':
            L((19,))
        elif name == 'drv1':      # drvPutChar: BX text, AX char, CX height, DX width, SI 2y
            bx = self.r(UC_X86_REG_BX)
            dx = self.r(UC_X86_REG_DX)
            L((1, bx, self.r(UC_X86_REG_AX), self.r(UC_X86_REG_CX), dx, self.r(UC_X86_REG_SI)))
            self.dsw(bx + 2, self.dsw(bx + 2) + dx)
        elif name == 'drv2':      # copy: ES, SI, BX from, DI to, DX left, CX right
            L((2, self.r(UC_X86_REG_ES), self.r(UC_X86_REG_SI), self.r(UC_X86_REG_BX), self.r(UC_X86_REG_DI),
               self.r(UC_X86_REG_DX), self.r(UC_X86_REG_CX)))
        elif name == 'drv3':      # fill: ES, SI, BX y, DX left, CX right, AL color
            L((3, self.r(UC_X86_REG_ES), self.r(UC_X86_REG_SI), self.r(UC_X86_REG_BX), self.r(UC_X86_REG_DX),
               self.r(UC_X86_REG_CX), self.r(UC_X86_REG_AX) & 0xFF))
        elif name in ('drv4', 'drv5'):
            L((4 if name == 'drv4' else 5, st(0), self.farlin(st(1), st(2)), st(3), st(4),
               self.farlin(st(5), st(6)), st(7)))
        elif name == 'drv6':
            L((6, st(0), st(1), st(2), self.farlin(st(3), st(4)), st(5)))
        elif name == 'drv7':
            L((7, self.farlin(st(0), st(1)), st(2), st(3)))
            self.w(UC_X86_REG_AX, self.ret[7])
        elif name == 'drv8':
            L((8, self.farlin(st(0), st(1)), st(2), st(3), st(4)))
            self.calib_calls += 1
            if self.calib_calls in self.calib_at:
                # the timer interrupt right after the call returns
                sp = self.r(UC_X86_REG_SP)
                ss = self.r(UC_X86_REG_SS)
                ip, cs = self.rd16(ss * 16 + sp), self.rd16(ss * 16 + sp + 2)
                fl = self.r(UC_X86_REG_EFLAGS) & 0xFFFF
                self.wr16(ss * 16 + sp + 2, fl)
                self.wr16(ss * 16 + sp, cs)
                self.wr16(ss * 16 + sp - 2, ip)
                self.w(UC_X86_REG_SP, sp - 2)
                self.w(UC_X86_REG_CS, self.rd16(8 * 4 + 2))
                self.w(UC_X86_REG_IP, self.rd16(8 * 4))
        elif name == 'handler':
            L((42, self.dsw(0x240C)))
            if self.ret[42] > 0:
                self.ret[42] -= 1
                self.dsw(0x240C, 0)
        elif name == 'malloc':
            L((26, st(0)))
            self.w(UC_X86_REG_AX, DS_QUEUE if self.ret[26] else 0)
        elif name == 'free':
            L((27, st(0)))
        elif name == 'exit':
            L((28, 0))
            self.stopped = 'exit'
            uc.emu_stop()
        elif name == 'MEM_alloc':
            L((24, st(0), st(1), st(2)))
            p = self.ret[24]
            self.w(UC_X86_REG_AX, p & 15 if p else 0)
            self.w(UC_X86_REG_DX, p >> 4)
        elif name == 'MEM_free':
            L((25, self.farlin(st(0), st(1))))
        elif name == 'HookVector':
            hid = self.fn_id(st(2), st(1))
            L((23, st(0), hid, st(3)))
            o = self.fn_far('old_vector')
            if st(4) or st(5):
                p = self.farlin(st(4), st(5))
                self.wr16(p, o[1])
                self.wr16(p + 2, o[0])
            self.w(UC_X86_REG_AX, o[1])
            self.w(UC_X86_REG_DX, o[0])
        elif name == 'SetTimerRate':
            hz = st(0)
            L((20, hz))
            self.dsw(0x2458, 0 if hz <= 0x12 else hz)
        elif name == 'TimerDelay':
            L((22, st(0), st(1)))
        elif name == 'UnhookAll':
            L((21,))
        else:
            raise RuntimeError(name)

    def _vsync_end(self, uc, addr, size, kind):
        self.log.append((31, kind, self.r(UC_X86_REG_DX), self.vs_reads))
        self.vs_reads = 0

    def _in(self, uc, port, size, ud):
        if port == 0x60:
            return self.scan
        if port == 0x61:
            return 0x30
        self.vs_reads += 1
        self.retrace ^= 8
        return self.retrace ^ 8

    def _out(self, uc, port, size, value, ud):
        if port == 0x43:
            self.pit = []
        elif port == 0x40:
            self.pit.append(value & 0xFF)
            if len(self.pit) == 2:
                self.log.append((35, self.pit[0] | self.pit[1] << 8))

    def _intr(self, uc, intno, ud):
        L = self.log.append
        ax = self.r(UC_X86_REG_AX)
        if intno == 0:
            L((98,))
            self.stopped = 'divide'
            uc.emu_stop()
            return
        if intno == 0x33:
            # (CX and DX are inputs of function 4 only)
            L((30, ax, self.r(UC_X86_REG_CX) if ax == 4 else 0, self.r(UC_X86_REG_DX) if ax == 4 else 0))
            if ax == 0:
                self.w(UC_X86_REG_AX, 0xFFFF if self.mouse[0] else 0)
                self.w(UC_X86_REG_BX, 2 if self.mouse[0] else 0)
            elif ax == 3:
                self.w(UC_X86_REG_CX, self.mouse[1])
                self.w(UC_X86_REG_DX, self.mouse[2])
                self.w(UC_X86_REG_BX, self.mouse[3])
            return
        if intno == 0x10:
            if ax == 0x1012:
                es, dx = self.r(UC_X86_REG_ES), self.r(UC_X86_REG_DX)
                L((37, ax, self.r(UC_X86_REG_BX), self.r(UC_X86_REG_CX), es * 16 + dx))
                self.dac = self.read(es * 16 + dx, 768)
                return
            raise RuntimeError('int 10h AX=%04X' % ax)
        if intno == 0x15:
            L((39, 0x15, ax))
            self.flag(1, self.ret[39] != 0)
            return
        if intno == 0x16:
            if ax >> 8 == 1:
                L((34, 1))
                self.flag(0x40, not self.keys)
            else:
                L((34, 0))
                self.w(UC_X86_REG_AX, self.keys.pop(0) if self.keys else 0)
            return
        if intno == 0x21:
            ah, al = ax >> 8, ax & 0xFF
            if ah == 0x2C:
                L((38, ax))
                t = self.ret[38]
                self.w(UC_X86_REG_CX, (t & 0xFF) << 8 | (t >> 8) & 0xFF)
                self.w(UC_X86_REG_DX, ((t >> 16) & 0xFF) << 8 | (t >> 24) & 0xFF)
            elif ah == 0x35:
                L((33, al))
                self.w(UC_X86_REG_BX, self.rd16(4 * al))
                self.w(UC_X86_REG_ES, self.rd16(4 * al + 2))
            elif ah == 0x25:
                ds, dx = self.r(UC_X86_REG_DS), self.r(UC_X86_REG_DX)
                L((32, al, self.fn_id(ds, dx)))
                self.wr16(4 * al, dx)
                self.wr16(4 * al + 2, ds)
            elif ah == 0x42:
                L((40, self.r(UC_X86_REG_BX), al, self.r(UC_X86_REG_DX), self.r(UC_X86_REG_CX)))
                err = self.ret[40]
                self.flag(1, err != 0)
                if err:
                    self.w(UC_X86_REG_AX, err)
                else:
                    self.w(UC_X86_REG_AX, self.r(UC_X86_REG_DX))
                    self.w(UC_X86_REG_DX, self.r(UC_X86_REG_CX))
            elif ah == 0x40:
                cx = self.r(UC_X86_REG_CX)
                L((41, self.r(UC_X86_REG_BX), self.r(UC_X86_REG_DS) * 16 + self.r(UC_X86_REG_DX), cx))
                i = min(self.nwrites, 63)
                self.nwrites += 1
                err, short = self.write_plan.get(i, (0, 0))
                self.flag(1, err != 0)
                self.w(UC_X86_REG_AX, err if err else cx - min(short, cx))
            else:
                raise RuntimeError('int 21h AH=%02X' % ah)
            return
        raise RuntimeError('unexpected int %02Xh AX=%04X at %04X:%04X' % (
            intno, ax, self.r(UC_X86_REG_CS), self.r(UC_X86_REG_IP)))

    def call(self, name, mem=(), regs=None, iret=False, max_insns=200000000):
        """a far call (or an interrupt, iret) of the routine; mem: the words above the return
        address, in memory order; regs: {reg: value}; returns (ax, dx)"""
        cs, ip = self.far(name)
        uc = self.uc
        frame = [STOP & 0xF, STOP >> 4] + ([0x0202] if iret else [])
        words = frame + [w16(x) for x in mem]
        sp = 0xFFF0 - 2 * len(words)
        self.write(self.ds * 16 + sp, struct.pack('<%dH' % len(words), *words))
        uc.reg_write(UC_X86_REG_SS, self.ds)
        uc.reg_write(UC_X86_REG_SP, sp)
        uc.reg_write(UC_X86_REG_DS, self.ds)
        uc.reg_write(UC_X86_REG_ES, self.ds)
        uc.reg_write(UC_X86_REG_EFLAGS, 0x0202)
        for reg in (UC_X86_REG_AX, UC_X86_REG_BX, UC_X86_REG_CX, UC_X86_REG_DX, UC_X86_REG_SI,
                    UC_X86_REG_DI, UC_X86_REG_BP):
            uc.reg_write(reg, 0)
        for reg, v in (regs or {}).items():
            uc.reg_write(reg, v & 0xFFFF)
        uc.reg_write(UC_X86_REG_CS, cs)
        self.stopped = None
        uc.emu_start(cs * 16 + ip, STOP, 0, max_insns)
        if self.stopped is None and uc.reg_read(UC_X86_REG_CS) * 16 + uc.reg_read(UC_X86_REG_IP) != STOP:
            raise RuntimeError('%s did not return (instruction limit; at %04X:%04X)' % (
                name, uc.reg_read(UC_X86_REG_CS), uc.reg_read(UC_X86_REG_IP)))
        return self.r(UC_X86_REG_AX), self.r(UC_X86_REG_DX)

    def take_log(self):
        out = self.log
        self.log = []
        return out

    def vars(self, table):
        out = {}
        for off, size, name, kind in table:
            if kind == 'b':
                v = self.dsb(off)
            elif kind in ('w', 'n'):
                v = self.dsw(off)
            elif kind == 'l':
                v = self.dsw(off) | self.dsw(off + 2) << 16
            else:
                o, s = self.dsw(off), self.dsw(off + 2)
                v = 0 if (o == 0 and s in (0, DGROUP)) else s * 16 + o
            out[name] = v
        return out


# ---------------------------------------------------------------- comparing

class Report:
    def __init__(self):
        self.calls = {}
        self.fails = {}
        self.shown = 0

    def count(self, test, name):
        key = (test, name)
        self.calls[key] = self.calls.get(key, 0) + 1

    def fail(self, test, name, what):
        key = (test, name)
        self.fails[key] = self.fails.get(key, 0) + 1
        if self.shown < 25:
            self.shown += 1
            print('FAIL %s %s: %s' % (test, name, what))


def norm_far(c, m):
    """the C's far values: a C null pointer is DGROUP:0000 in DOS, as is sosi_dgroup0"""
    return c


class Pair:
    """both sides and the comparisons after each call"""

    def __init__(self, m, c, rep, test):
        self.m, self.c, self.rep, self.test = m, c, rep, test
        self.dg0 = c.far_of(ctypes.addressof(ctypes.c_uint8.in_dll(c.lib, 'sosi_dgroup0')))

    def check(self, name, what, a, b):
        if a != b:
            self.rep.fail(self.test, name, '%s: DOS %r, C %r' % (what, a, b))
            return False
        return True

    def cmp_vars(self, name, tables):
        for t in tables:
            dv, cv = self.m.vars(t), self.c.vars(t)
            for k in dv:
                a, b = dv[k], cv[k]
                if b == self.dg0:
                    b = 0
                self.check(name, k, a, b)

    def cmp_logs(self, name):
        a, b = self.m.take_log(), self.c.take_log()
        if a != b:
            i = next((i for i in range(min(len(a), len(b))) if a[i] != b[i]), min(len(a), len(b)))
            self.rep.fail(self.test, name, 'log differs at entry %d of %d/%d: DOS %r, C %r' % (
                i, len(a), len(b), a[i:i + 3], b[i:i + 3]))
            return False
        return True


# ---------------------------------------------------------------- the structures

def m_put_surface(m, off, seg, lines, left, top, right, bottom):
    m.write(m.ds * 16 + off, struct.pack('<HHhhhhI', seg, lines, left, top, right, bottom, 0))


def c_put_surface(c, s, seg, lines_ptr, left, top, right, bottom):
    s.seg, s.lines, s.left, s.top, s.right, s.bottom, s.pixels = seg, lines_ptr, left, top, right, bottom, None


def m_text(m):
    v = struct.unpack('<HhhHHBBHHB', m.read(m.ds * 16 + DS_TEXT, 17))
    return (v[0], v[1], v[2], v[4] * 16 + v[3], v[5], v[6], v[7], v[8], v[9])


def c_text(c):
    t = c.text
    return (c.near_of(t.surface), t.curX, t.curY, c.far_of(t.font), t.fg, t.bg, c.near_of(t.buffer),
            c.near_of(t.bufPtr), t.justify)


def m_mouse(m, off=DS_MOUSE):
    v = struct.unpack('<hhBBBhHHhHHHHHB', m.read(m.ds * 16 + off, 26))
    return (v[0], v[1], v[2], v[3], v[4], v[5], v[7] * 16 + v[6], v[8], v[10] * 16 + v[9], v[11],
            m.fn_id(v[13], v[12]), v[14])


def c_mouse(c, s):
    return (s.posX, s.posY, s.buttonL, s.buttonR, s.buttonM, s.status, c.far_of(s.shapes), s.shapeIndex,
            c.far_of(s.saveBuf), c.near_of(s.mSurface), c.fn_id(s.onMove), s.installed)


def m_put_mouse(m, off, mo):
    posX, posY, bl, br, bm, status, shapes, idx, save, surf, onmove, inst = mo
    sf = m.fn_far(onmove)
    m.write(m.ds * 16 + off, struct.pack('<hhBBBhHHhHHHHHB', posX, posY, bl, br, bm, status, shapes & 15,
                                         shapes >> 4, idx, save & 15, save >> 4, surf, sf[1], sf[0], inst))


def c_put_mouse(c, s, mo):
    posX, posY, bl, br, bm, status, shapes, idx, save, surf, onmove, inst = mo
    s.posX, s.posY, s.buttonL, s.buttonR, s.buttonM, s.status = posX, posY, bl, br, bm, status
    s.shapes = c.ptr(shapes) if shapes else None
    s.shapeIndex = idx
    s.saveBuf = c.ptr(save) if save else None
    s.mSurface = c.near_ptr(surf) if surf else None
    s.onMove = c.fn(onmove)
    s.installed = inst


def both_write(m, c, lin, data):
    m.write(lin, data)
    c.write(lin, data)


# ---------------------------------------------------------------- TEXT

def rand_font(rnd):
    h = rnd.randint(1, 12)
    widths = bytes(rnd.choice([0, 1, 2, 3, 4, 5, 6, 7, 8, 9]) for _ in range(256))
    return struct.pack('<HH', h, 0) + widths


def rand_text(rnd, n):
    words = ['a', 'an', 'the', 'Savage', 'Empire', 'Intanya', 'jungle', 'x', 'warriors',
             'Kurak', 'Nahuatla', 'aaaaaaaaaaaaaaaaaaaaaaaaaaa', 'b']
    out = []
    while sum(len(x) for x in out) < n:
        r = rnd.random()
        if r < 0.08:
            out.append('\n')
        elif r < 0.14:
            out.append('  ')
        elif r < 0.16:
            out.append('\r')
        else:
            out.append(rnd.choice(words))
            out.append(' ' * rnd.choice([1, 1, 1, 2]))
    s = ''.join(out)[:n]
    if rnd.random() < 0.3:
        s = ' ' + s
    return s.encode('latin-1') + b'\0'


def setup_text(p, rnd, font):
    m, c = p.m, p.c
    both_write(m, c, FONT, font)
    left = rnd.randint(0, 200)
    right = rnd.randint(left + rnd.choice([0, 8, 30, 80]), 319) if left < 319 else 319
    right = min(right, 319)
    top = rnd.randint(0, 150)
    bottom = rnd.randint(top, 199)
    seg = rnd.choice([0xA000, 0x3000])
    lines = [w16(rnd.randint(0, 0xFFFF)) for _ in range(200)]
    m.write(m.ds * 16 + DS_LINES, struct.pack('<200H', *lines))
    for i, v in enumerate(lines):
        c.lines[i] = v
    m_put_surface(m, DS_SURF, seg, DS_LINES, left, top, right, bottom)
    c_put_surface(c, c.surf, seg, ctypes.addressof(c.lines), left, top, right, bottom)
    x = rnd.randint(left, right + 1) if rnd.random() < 0.9 else rnd.randint(-5, 330)
    y = rnd.randint(top, bottom) if rnd.random() < 0.9 else rnd.randint(-5, 210)
    fg, bg, just = rnd.randint(0, 255), rnd.randint(0, 255), rnd.choice([0, 1, 2, 3, 3, 4])
    bufpos = rnd.randint(0, 0x100)
    m.write(m.ds * 16 + DS_TEXT, struct.pack('<HhhHHBBHHB', DS_SURF, x, y, FONT & 15, FONT >> 4, fg, bg,
                                              DS_BUF, DS_BUF + bufpos, just))
    t = c.text
    t.surface, t.curX, t.curY, t.font = ctypes.addressof(c.surf), x, y, c.ptr(FONT)
    t.fg, t.bg, t.buffer, t.bufPtr, t.justify = fg, bg, ctypes.addressof(c.buf), ctypes.addressof(c.buf) + bufpos, just
    m.dsw(0x201E, DS_TEXT)
    c.var('pText', 'n').value = ctypes.addressof(t)
    m.write(m.ds * 16 + DS_BUF, bytes(0x400))
    ctypes.memset(c.buf, 0, 0x400)


def test_text(m, c, rep, rnd):
    p = Pair(m, c, rep, 'TEXT')
    fonts = [savage_font()]
    n_setups = 40 if QUICK else 250
    lib = c.lib
    for k in range(n_setups):
        font = fonts[0] if k % 3 == 0 else rand_font(rnd)
        setup_text(p, rnd, font)
        m.take_log()
        c.take_log()
        for _ in range(rnd.randint(1, 12)):
            op = rnd.choice(['puts', 'puts', 'puts', 'putc', 'putcAL', 'gotoxy', 'charWidth', 'bufc',
                             'scrollUp', 'scrollUp1', 'clearLine', 'copyLine', 'newLine', 'cr'])
            ret_m = ret_c = None
            if op == 'puts':
                s = rand_text(rnd, rnd.randint(0, 200))
                both_write(m, c, STR, s)
                try:
                    m.call('TXT_puts', [STR & 15, STR >> 4], max_insns=40000000)
                except RuntimeError:
                    # DOS hangs (a line that never fits): the C gives up, logged; the two
                    # sides part there
                    lib.shim_gptr()[0] = c.ptr(STR)
                    lib.shim_call(5)
                    rep.count('TEXT', 'puts (DOS hangs)')
                    m.take_log()
                    c.take_log()
                    break
                lib.shim_gptr()[0] = c.ptr(STR)
                lib.shim_call(5)
            elif op in ('putc', 'putcAL'):
                ch = rnd.choice([10, 13, 32, 0] + list(range(33, 127)) + [rnd.randint(0, 0x7FFF)])
                if op == 'putc':
                    m.call('TXT_putc', [ch])
                    lib.shim_gargs()[0] = ch
                    lib.shim_call(6)
                else:
                    m.call('TXT_putcAL', regs={UC_X86_REG_AX: ch})
                    lib.TXT_putcAL(ch)
            elif op == 'gotoxy':
                x, y = rnd.randint(-10, 330), rnd.randint(-10, 210)
                m.call('TXT_gotoxy', [y, x])
                lib.TXT_gotoxy(x, y)
            elif op == 'charWidth':
                ch = rnd.randint(0, 0xFFFF)
                ret_m = m.call('TXT_charWidth', [ch])[0]
                ret_c = lib.TXT_charWidth(ch) & 0xFFFF
            elif op == 'bufc':
                ch = rnd.randint(0, 0xFFFF)
                m.call('TXT_bufc', [ch])
                lib.TXT_bufc(ch)
            elif op == 'scrollUp':
                n = rnd.randint(1, 3)
                m.call('TXT_scrollUp', [n])
                lib.TXT_scrollUp(n)
            elif op == 'scrollUp1':
                m.call('TXT_scrollUp1')
                lib.TXT_scrollUp1()
            elif op == 'clearLine':
                x, y = rnd.randint(-5, 330), rnd.randint(-5, 210)
                m.call('TXT_clearLine', regs={UC_X86_REG_DX: x, UC_X86_REG_AX: y})
                lib.TXT_clearLine(x, y)
            elif op == 'copyLine':
                a, b = rnd.randint(0, 199), rnd.randint(0, 199)
                m.call('TXT_copyLine', regs={UC_X86_REG_AX: a, UC_X86_REG_BX: b})
                lib.TXT_copyLine(a, b)
            elif op == 'newLine':
                m.call('TXT_newLine')
                lib.TXT_newLine()
            elif op == 'cr':
                m.call('TXT_cr')
                lib.TXT_cr()
            rep.count('TEXT', op)
            p.check(op, 'result', ret_m, ret_c)
            p.cmp_logs(op)
            p.check(op, 'tText', m_text(m), c_text(c))
            p.cmp_vars(op, [OSIDATA, TXTJUST])
            p.check(op, 'buffer', m.read(m.ds * 16 + DS_BUF, 0x400), c.buf.raw)
            if m.stopped:
                break


# ---------------------------------------------------------------- SHAPE

def rand_shapes(rnd):
    """a shape file: its size, then the shapes' offsets (the first also the table's size, but
    for a padding now and then), then the shapes' extents"""
    n = rnd.randint(0, 12)
    pos = 4 + 4 * n + rnd.choice([0, 0, 0, 3, 4, 8])
    offs, hdrs = [], []
    for i in range(n):
        offs.append(pos)
        hdrs.append(struct.pack('<4H', *[rnd.choice([0, 1, 5, 11, 12, 30, rnd.randint(0, 0xFFFF)])
                                        for _ in range(4)]))
        pos += 8 + rnd.randint(0, 20)
    data = bytearray(max(pos, 8))
    struct.pack_into('<I', data, 0, pos)
    for i, o in enumerate(offs):
        struct.pack_into('<I', data, 4 + 4 * i, o)
    if n == 0:
        # (not a table of 8000h bytes or more: SHP_rect leaves the callers' local rectangles
        # as they were, uninitialised in SHP_size and SHPHIGH.C; tested apart in test_shape)
        struct.pack_into('<H', data, 4, rnd.choice([0, 4, 8]))
    for o, h in zip(offs, hdrs):
        data[o:o + 8] = h
    return bytes(data), n


def test_shape(m, c, rep, rnd):
    p = Pair(m, c, rep, 'SHAPE')
    lib = c.lib
    lib.SHP_size.restype = ctypes.c_int32
    lib.SHP_maxSize.restype = ctypes.c_int32
    for k in range(60 if QUICK else 400):
        data, n = rand_shapes(rnd)
        lin = SHAPES + rnd.randint(0, 15)
        both_write(m, c, lin, data + bytes(64))
        off, seg = lin & 15, lin >> 4
        cp = c.ptr(lin)
        r = m.call('SHP_count', [off, seg])[0]
        p.check('SHP_count', 'result', r, lib.SHP_count(ctypes.c_void_p(cp)) & 0xFFFF)
        rep.count('SHAPE', 'SHP_count')
        if n > 0:      # (with no shape SHPHIGH.C returns an uninitialised register variable)
            r = m.call('SHP_height', [off, seg])[0]
            p.check('SHP_height', 'result', r, lib.SHP_height(ctypes.c_void_p(cp)) & 0xFFFF)
            rep.count('SHAPE', 'SHP_height')
        ax, dx = m.call('SHP_maxSize', [off, seg])
        p.check('SHP_maxSize', 'result', ax | dx << 16, lib.SHP_maxSize(ctypes.c_void_p(cp)) & 0xFFFFFFFF)
        rep.count('SHAPE', 'SHP_maxSize')
        for _ in range(6):
            idx = rnd.randint(-2, n + 2)
            x, y = rnd.randint(-400, 400), rnd.randint(-400, 400)
            init = [rnd.randint(-100, 100) for _ in range(4)]
            # a table entry past the shapes (index n reads the first shape's bytes as its
            # offset) may point anywhere in the megabyte: both memories the same there
            bx = w16(idx << 2)
            if 0xFFFF in ((off + bx + 4) & 0xFFFF, (off + bx + 6) & 0xFFFF):
                continue      # a word at offset FFFFh: a 286 faults, unicorn reads past the segment
            if s16(bx) < s16(struct.unpack('<H', m.read(lin + 4, 2))[0]):
                rd = lambda a: struct.unpack('<H', m.read(SHAPES + ((lin & 15) + a) % 0x10000, 2))[0]
                o = rd(w16(bx + 4)) | rd(w16(bx + 6)) << 16
                h = (lin + o) & 0xFFFFF
                both_write(m, c, h, m.read(h, 8))
            m.write(m.ds * 16 + DS_RECT, struct.pack('<4h', *init))
            for i in range(4):
                c.rect[i] = init[i]
            r = m.call('SHP_rect', [w16(idx), off, seg, y, x, DS_RECT, m.ds])[0]
            rc = lib.SHP_rect(c.rect, x, y, ctypes.c_void_p(cp), idx) & 0xFFFF
            p.check('SHP_rect', 'result', r, rc)
            p.check('SHP_rect', 'rect', struct.unpack('<4h', m.read(m.ds * 16 + DS_RECT, 8)), tuple(c.rect))
            rep.count('SHAPE', 'SHP_rect')
            if 0 <= idx < n:
                ax, dx = m.call('SHP_size', [idx, off, seg])
                p.check('SHP_size', 'result', ax | dx << 16,
                        lib.SHP_size(ctypes.c_void_p(cp), idx) & 0xFFFFFFFF)
                rep.count('SHAPE', 'SHP_size')
        p.cmp_logs('shapes')
    # tables of 8000h bytes or more (negative to SHP_rect's signed compare)
    for word in (0x8000, 0x8004, 0xFFFC, 0x7FFC):
        lin = SHAPES + 3
        both_write(m, c, lin, struct.pack('<IH', 0, word) + bytes(32))
        cp = c.ptr(lin)
        r = m.call('SHP_count', [lin & 15, lin >> 4])[0]
        p.check('SHP_count', 'result', r, lib.SHP_count(ctypes.c_void_p(cp)) & 0xFFFF)
        rep.count('SHAPE', 'SHP_count')
        for idx in (0, 1, 0x1FFF, 0x2000, -1, -0x2000):
            m.write(m.ds * 16 + DS_RECT, bytes(8))
            for i in range(4):
                c.rect[i] = 0
            bx = w16(idx << 2)
            if s16(bx) < s16(word):
                continue      # a real entry: reads the megabyte at random (covered above)
            r = m.call('SHP_rect', [w16(idx), lin & 15, lin >> 4, 0, 0, DS_RECT, m.ds])[0]
            rc = lib.SHP_rect(c.rect, 0, 0, ctypes.c_void_p(cp), idx) & 0xFFFF
            p.check('SHP_rect', 'result', r, rc)
            p.check('SHP_rect', 'rect', struct.unpack('<4h', m.read(m.ds * 16 + DS_RECT, 8)), tuple(c.rect))
            rep.count('SHAPE', 'SHP_rect')


# ---------------------------------------------------------------- VIDEO

def test_video(m, c, rep, rnd):
    p = Pair(m, c, rep, 'VIDEO')
    lib = c.lib
    for k in range(50 if QUICK else 300):
        port = rnd.choice([0x3D4, 0x3B4, 0x3D4, rnd.randint(0x100, 0xFFFF)])
        both_write(m, c, 0x463, struct.pack('<H', port))
        m.call('VID_initPort')
        lib.VID_initPort()
        rep.count('VIDEO', 'VID_initPort')
        p.cmp_vars('VID_initPort', [OSIDATA])
        if p.m.dsw(0x2032) in (0x60, 0x61, 0x40, 0x43):
            continue
        for _ in range(3):
            st = rnd.choice([0, 8])
            m.retrace = st
            lib.shim_retrace_set(st)
            name = rnd.choice(['VID_waitRetrace', 'VID_inRetrace'])
            m.call(name)
            getattr(lib, name)()
            rep.count('VIDEO', name)
            p.cmp_logs(name)
        pal = bytes(rnd.randint(0, 255) for _ in range(768))
        lin = PAL + rnd.randint(0, 15)
        both_write(m, c, lin, pal)
        m.call('PAL_setAll', [lin & 15, lin >> 4])
        lib.PAL_setAll(ctypes.c_void_p(c.ptr(lin)))
        rep.count('VIDEO', 'PAL_setAll')
        p.cmp_logs('PAL_setAll')
        p.check('PAL_setAll', 'palette', m.read(lin, 768), c.read(lin, 768))
        p.check('PAL_setAll', 'DAC', m.dac, bytes((ctypes.c_uint8 * 768).in_dll(lib, 'shim_dac')))


# ---------------------------------------------------------------- MOUSE

def put_busy(p, rnd, prob=0.15):
    v1 = rnd.choice([1, 0x100]) if rnd.random() < prob else 0
    v2 = rnd.choice([1, 0x8000]) if rnd.random() < prob else 0
    both_write(p.m, p.c, BUSY1, struct.pack('<H', v1))
    both_write(p.m, p.c, BUSY2, struct.pack('<H', v2))


def setup_mouse_world(p, rnd):
    m, c = p.m, p.c
    left, top = rnd.randint(-20, 200), rnd.randint(-20, 150)
    right, bottom = rnd.randint(left, 330), rnd.randint(top, 210)
    m_put_surface(m, DS_SURF, 0xA000, DS_LINES, left, top, right, bottom)
    c_put_surface(c, c.surf, 0xA000, ctypes.addressof(c.lines), left, top, right, bottom)
    m.dsw(0x20A2, DS_MOUSE)
    c.var('D_20A2', 'n').value = ctypes.addressof(c.mouse_s)
    c.lib.shim_set_dgroup(DGROUP * 16)
    c.var('D_201A', 'f').value = c.ptr(BUSY1)
    c.var('D_34F2', 'f').value = c.ptr(BUSY2)


def rand_mouse(rnd):
    return (rnd.randint(-50, 350), rnd.randint(-50, 250), rnd.randint(0, 1), rnd.choice([0, 2]),
            rnd.choice([0, 4]), rnd.randint(-2, 2), SHAPES, rnd.randint(0, 5), SAVEBUF, DS_SURF,
            'cb_onmove', rnd.choice([0, 0, 2, 3, 4, 0xFF]))


def set_mouse_dev(p, rnd):
    dev = [rnd.choice([0, 1, 1]), w16(rnd.choice([0, 7, 200, 639, 640, rnd.randint(0, 0xFFFF)])),
           w16(rnd.choice([0, 100, 199, rnd.randint(0, 0xFFFF)])), rnd.randint(0, 7)]
    p.m.mouse = dev
    for i in range(4):
        p.c.mouse[i] = dev[i]


def sync_word(p, off, name, v, kind='w'):
    if kind == 'b':
        p.m.dsb(off, v)
    else:
        p.m.dsw(off, v)
    p.c.var(name, kind).value = v & (0xFF if kind == 'b' else 0xFFFF)


def test_mouse(m, c, rep, rnd):
    p = Pair(m, c, rep, 'MOUSE')
    lib = c.lib
    busy_m = [(LOAD + 0x0880) * 16 + 4, (LOAD + 0x0884) * 16 + 2]
    for k in range(40 if QUICK else 300):
        setup_mouse_world(p, rnd)
        mo = rand_mouse(rnd)
        m_put_mouse(m, DS_MOUSE, mo)
        c_put_mouse(c, c.mouse_s, mo)
        sync_word(p, 0x2061, 'D_2061', rnd.choice([-2, -1, -1, 0, 0, 1]))
        for off, name in ((0x205A, 'D_205A'), (0x205C, 'D_205C')):
            sync_word(p, off, name, rnd.choice([0, 100, rnd.randint(0, 0xFFFF)]))
        for off, name in ((0x205E, 'D_205E'), (0x205F, 'D_205F'), (0x2060, 'D_2060')):
            sync_word(p, off, name, rnd.randint(0, 7), 'b')
        sync_word(p, 0x2458, 'timerRate', rnd.choice([0, 0, 60, 120]))
        both_write(m, c, 0x463, struct.pack('<H', 0x3D4))
        m.retrace = 0
        lib.shim_retrace_set(0)
        m.take_log()
        c.take_log()
        for _ in range(rnd.randint(1, 10)):
            put_busy(p, rnd)
            set_mouse_dev(p, rnd)
            op = rnd.choice(['init', 'serve', 'serve', 'serve', 'show', 'hide', 'restoreBG', 'saveBG',
                             'clamp', 'draw'])
            rm = rc = None
            if op == 'init':
                serve = rnd.choice([0, 1, 1, 2])
                rm = m.call('MOUSE_init', [serve, DS_MOUSE])[0]
                rc = lib.MOUSE_init(ctypes.byref(c.mouse_s), serve) & 0xFFFF
                # MOUSE_init sets onMove EvtNoCallback: a stub again for the serves after
                m_mo = m_mouse(m)
                if m_mo[10] == 1 and rnd.random() < 0.5:
                    sf = m.fn_far('cb_onmove')
                    m.dsw(DS_MOUSE + 0x15, sf[1])
                    m.dsw(DS_MOUSE + 0x17, sf[0])
                    c.mouse_s.onMove = c.fn('cb_onmove')
            elif op == 'serve':
                rm = m.call('MOUSE_serve')[0]
                rc = lib.MOUSE_serve() & 0xFFFF
            else:
                name = {'show': 'MOUSE_show', 'hide': 'MOUSE_hide', 'restoreBG': 'MOUSE_restoreBG',
                        'saveBG': 'MOUSE_saveBG', 'clamp': 'MOUSE_clamp', 'draw': 'MOUSE_draw'}[op]
                m.call(name)
                getattr(lib, name)()
            rep.count('MOUSE', op)
            p.check(op, 'result', rm, rc)
            p.cmp_logs(op)
            p.check(op, 'mouse', m_mouse(m), c_mouse(c, c.mouse_s))
            p.cmp_vars(op, [OSIDATA, EVENTS[:6], MOUSDATA, OTHER[:1]])
            p.check(op, 'busy', (m.read(busy_m[0], 1)[0], m.read(busy_m[1], 1)[0]),
                    (ctypes.c_uint8.in_dll(lib, 'MOUSE_showBusy').value,
                     ctypes.c_uint8.in_dll(lib, 'MOUSE_hideBusy').value))


# ---------------------------------------------------------------- EVENTS

EVT_FIELDS = [('altX', 0x02, 'f'), ('oldTimer', 0x06, 'f'), ('chain', 0x0A, 'f'), ('tick', 0x12, 'f'),
              ('periodic', 0x16, 'f'), ('ticksLeft', 0x1C, 'w'), ('ticksEach', 0x1E, 'w'),
              ('altXPressed', 0x20, 'b'), ('inHandler', 0x22, 'b'), ('noQueue', 0x23, 'b'),
              ('periodLeft', 0x24, 'w'), ('periodN', 0x26, 'w'), ('installed', 0x28, 'w'),
              ('inQueue', 0x293, 'b')]


def m_evtcode(m):
    out = {}
    base = EVT_CS * 16
    for name, off, kind in EVT_FIELDS:
        if kind == 'f':
            o, s = m.rd16(base + off), m.rd16(base + off + 2)
            out[name] = m.fn_id(s, o)
        elif kind == 'w':
            out[name] = m.rd16(base + off)
        else:
            out[name] = m.read(base + off, 1)[0]
    out['C_07D9_0021'] = m.read(base + 0x21, 1)[0]
    return out


def c_evtcode(c):
    e = CEvtCode.in_dll(c.lib, 'evtCode')
    out = {}
    for name, off, kind in EVT_FIELDS:
        v = getattr(e, name)
        out[name] = c.fn_id(v) if kind == 'f' else v
    out['C_07D9_0021'] = ctypes.c_uint8.in_dll(c.lib, 'C_07D9_0021').value
    return out


def m_set_evtcode(m, name, v):
    base = EVT_CS * 16
    for n, off, kind in EVT_FIELDS:
        if n == name:
            if kind == 'f':
                sf = m.fn_far(v)
                m.wr16(base + off, sf[1])
                m.wr16(base + off + 2, sf[0])
            elif kind == 'w':
                m.wr16(base + off, v)
            else:
                m.write(base + off, bytes([v & 0xFF]))


def set_evtcode(p, name, v):
    m_set_evtcode(p.m, name, v)
    e = CEvtCode.in_dll(p.c.lib, 'evtCode')
    kind = [k for n, o, k in EVT_FIELDS if n == name][0]
    setattr(e, name, p.c.fn(v) if kind == 'f' else v)


def set_keydown(p, keys):
    p.m.write(KEYB_CS * 16 + 0x11C, bytes(keys))
    kd = (ctypes.c_uint8 * 128).in_dll(p.c.lib, 'keyDown')
    for i in range(128):
        kd[i] = keys[i]


def set_ret(p, i, v):
    p.m.ret[i] = v
    p.c.ret[i] = v


def cmp_events(p, name, nq):
    m, c = p.m, p.c
    p.cmp_logs(name)
    p.cmp_vars(name, [EVENTS, MOUSDATA, OTHER[:1]])
    p.check(name, 'code vars', m_evtcode(m), c_evtcode(c))
    p.check(name, 'queue', m.read(m.ds * 16 + DS_QUEUE, nq * 16), c.queue.raw[:nq * 16])
    p.check(name, 'event', m.read(m.ds * 16 + DS_EVT, 16), c.evt.raw)
    p.check(name, 'D_20A4', m_mouse(m, 0x20A4), c_mouse(c, CMouse.in_dll(c.lib, 'D_20A4')))
    p.check(name, 'xy', struct.unpack('<2h', m.read(m.ds * 16 + DS_XY, 4)), tuple(c.xy))
    p.check(name, 'screen', m.read(0xA0000, 0x500), c.read(0xA0000, 0x500))


def test_events(m, c, rep, rnd):
    p = Pair(m, c, rep, 'EVENTS')
    lib = c.lib
    n_runs = 25 if QUICK else 150
    for k in range(n_runs):
        setup_mouse_world(p, rnd)
        put_busy(p, rnd, 0.1)
        set_keydown(p, [0] * 128)
        sync_word(p, 0x204A, 'vidMode', rnd.choice([0x13, 0x13, 0x0D]))
        sync_word(p, 0x2458, 'timerRate', rnd.choice([0, 0, 60, 119, 1000]))
        # D_20A4 with shapes for EvtMouseInit
        data, n = rand_shapes(rnd)
        while n == 0:      # (SHP_height, in EGA: see test_shape)
            data, n = rand_shapes(rnd)
        both_write(m, c, SHAPES, data + bytes(64))
        mo = (0, 0, 0, 0, 0, 0, SHAPES, 0, 0, DS_SURF, None, 0)
        m_put_mouse(m, 0x20A4, mo)
        c_put_mouse(c, CMouse.in_dll(lib, 'D_20A4'), mo)
        mo = rand_mouse(rnd)[:11] + (0,)
        m_put_mouse(m, DS_MOUSE, mo)
        c_put_mouse(c, c.mouse_s, mo)
        set_mouse_dev(p, rnd)
        nev = rnd.randint(1, 8)
        set_ret(p, 14, rnd.choice([0, 0, 1, 2, 3]))
        set_ret(p, 26, rnd.choice([1, 1, 1, 1, 0]))
        set_ret(p, 24, rnd.choice([SAVEBUF, SAVEBUF, 0]))
        set_ret(p, 38, rnd.randint(0, 0x7FFFFFFF) & 0x3B3B3B17)
        init = rnd.choice(['cb_init', 'cb_init', None])
        set_evtcode(p, 'installed', rnd.choice([0, 0, 1]))
        m.write(m.ds * 16 + DS_QUEUE, bytes(0x1000))
        ctypes.memset(c.queue, 0, 0x1000)
        m.take_log()
        c.take_log()
        fi = m.fn_far(init)
        rm = m.call('EvtInstall', [1, fi[1], fi[0], nev])[0]
        rc = lib.EvtInstall(nev, ctypes.c_void_p(c.fn(init)), 1) & 0xFFFF
        rep.count('EVENTS', 'EvtInstall')
        p.check('EvtInstall', 'result', rm, rc)
        cmp_events(p, 'EvtInstall', nev)
        if rm != 1:
            continue
        if rnd.random() < 0.7:
            # the mouse EvtInstall made, or another
            m.dsw(0x20A2, 0x20A4)
            c.var('D_20A2', 'n').value = ctypes.addressof(CMouse.in_dll(lib, 'D_20A4'))
        for _ in range(rnd.randint(5, 60)):
            put_busy(p, rnd, 0.1)
            if rnd.random() < 0.3:
                set_mouse_dev(p, rnd)
            if rnd.random() < 0.1:
                sync_word(p, 0x2072, 'D_2072', rnd.randint(0, 5))
                sync_word(p, 0x2074, 'D_2074', rnd.randint(0, 3))
            if rnd.random() < 0.1:
                v = rnd.randint(0, 20)
                m.dsw(0x2076, v)
                m.dsw(0x2078, 0)
                c.var('D_2076', 'l').value = v
            if rnd.random() < 0.15:
                set_evtcode(p, 'noQueue', rnd.choice([0, 0, 1]))
            if rnd.random() < 0.05:
                d20a4 = 0x20A4
                inst = rnd.choice([0, 2, 3, 4, 0x80])
                m.dsb(d20a4 + 0x19, inst)
                CMouse.in_dll(lib, 'D_20A4').installed = inst
            ops = ['queue', 'queue', 'poll', 'timer', 'timer', 'key', 'key', 'key', 'checkkeys', 'flush',
                   'held', 'peek', 'take', 'discard', 'pending', 'get', 'get', 'update', 'setpos', 'getpos',
                   'setcb', 'setrate', 'fill', 'mark', 'altx', 'mousefree', 'uninstall']
            op = rnd.choice(ops)
            rm = rc = None
            name = op
            if op == 'queue':
                t = rnd.choice([0, 1, 2, 2, 3, 4, 5, 8, 9, 0x0D, 0x0E, 0xFFFF, 0x8001])
                cx, dx = rnd.choice([1, 2, 3, 0x8001, rnd.randint(0, 0xFFFF)]), rnd.choice([0, 3, rnd.randint(0, 0xFFFF)])
                if rnd.random() < 0.2:
                    set_evtcode(p, 'inQueue', 1)
                m.call('EvtQueue', regs={UC_X86_REG_AX: t, UC_X86_REG_CX: cx, UC_X86_REG_DX: dx})
                lib.EvtQueue(t, cx, dx)
                set_evtcode(p, 'inQueue', 0)
            elif op == 'poll':
                # (no mouse: AX as the caller left it, 0 here and in the C)
                rm = m.call('EvtPollMouse')[0]
                rc = lib.EvtPollMouse() & 0xFFFF
            elif op == 'timer':
                for f in ('tick', 'periodic'):
                    if rnd.random() < 0.2:
                        set_evtcode(p, f, rnd.choice(['cb_tick', 'cb_periodic', 'EvtNoCallback']))
                if rnd.random() < 0.2:
                    set_evtcode(p, 'oldTimer', rnd.choice(['cb_oldtimer', 'EvtIret']))
                if rnd.random() < 0.1:
                    set_evtcode(p, 'inHandler', 1)
                if rnd.random() < 0.2:
                    set_evtcode(p, 'periodN', rnd.choice([0, 1, 5]))
                m.call('EvtTimerHandler', iret=True)
                lib.EvtTimerHandler()
                set_evtcode(p, 'inHandler', 0)
            elif op == 'key':
                sc = rnd.choice([1, 0x2D, 0x38, 0x1E, 0x9E, 0x81, 0xB8, m.dsw(0x2088) & 0xFF, rnd.randint(0, 255)])
                if rnd.random() < 0.3:
                    keys = [0] * 128
                    for kk in rnd.sample([1, 0x1D, 0x2D, 0x38, 0x53, 0x1E], rnd.randint(0, 3)):
                        keys[kk] = rnd.choice([1, 1, 2])
                    set_keydown(p, keys)
                keys = list(m.read(KEYB_CS * 16 + 0x11C, 128))
                if keys[0x38] == 1 and keys[0x53] == 1 and keys[0x1D] == 1 and keys[0x2D] != 1:
                    keys[0x53] = 0     # Ctrl-Alt-Del: tested apart below
                    set_keydown(p, keys)
                if rnd.random() < 0.5:
                    v = rnd.randint(0, 3)
                    m.dsw(0x206A, m.dsw(0x206A) + v)
                    c.var('D_206A', 'l').value = (c.var('D_206A', 'l').value + v) & 0xFFFFFFFF
                set_evtcode(p, 'altXPressed', 0)
                m.call('EvtKeyCallback', regs={UC_X86_REG_AX: sc})
                lib.shim_gargs()[0] = sc
                lib.shim_call(3)
            elif op == 'checkkeys':
                keys = [0] * 128
                for kk in rnd.sample([1, 0x1D, 0x2D, 0x38, 0x53], rnd.randint(0, 4)):
                    keys[kk] = rnd.choice([1, 1, 3])
                if keys[0x38] == 1 and keys[0x53] == 1 and keys[0x1D] == 1 and keys[0x2D] != 1:
                    keys[0x53] = 0     # Ctrl-Alt-Del: DOS reboots (tested apart below)
                set_keydown(p, keys)
                set_evtcode(p, 'altXPressed', 0)
                m.call('EvtCheckKeys')
                lib.EvtCheckKeys()
            elif op == 'flush':
                m.call('EvtFlush')
                lib.EvtFlush()
            elif op == 'held':
                keys = [rnd.choice([0, 0, 0, 0, 1, 2]) for _ in range(128)]
                set_keydown(p, keys)
                m.call('EvtQueueHeldKeys')
                lib.EvtQueueHeldKeys()
            elif op in ('peek', 'take', 'discard', 'pending'):
                t = rnd.choice([0, 1, 2, 3, 4, 5, 0x0D, 0x0103, 0xFF, rnd.randint(0, 0xFFFF)])
                ctypes.memmove(c.evt, m.read(m.ds * 16 + DS_EVT, 16), 16)
                if op == 'peek':
                    m.call('EvtPeek', [t, DS_EVT])
                    lib.EvtPeek(c.evt, t)
                elif op == 'take':
                    m.call('EvtTake', [t, DS_EVT])
                    lib.EvtTake(c.evt, t)
                elif op == 'discard':
                    try:
                        m.call('EvtDiscard', [t], max_insns=5000000)
                    except RuntimeError:
                        # DOS hangs (a type FFh with one queued): the C stops, logged, with the
                        # same queue
                        lib.EvtDiscard(t)
                        rep.count('EVENTS', 'discard (DOS hangs)')
                        p.check('discard', 'C log', c.take_log()[-1:], [(99,)])
                        m.take_log()
                        p.check('discard', 'queue', m.read(m.ds * 16 + DS_QUEUE, nev * 16), c.queue.raw[:nev * 16])
                        break
                    lib.EvtDiscard(t)
                else:
                    rm = m.call('EvtPending', [t])[0]
                    rc = lib.EvtPending(t) & 0xFFFF
            elif op in ('get', 'update'):
                if rnd.random() < 0.1:
                    set_evtcode(p, 'altXPressed', 1)
                    set_evtcode(p, 'altX', 'cb_altx')
                    set_ret(p, 13, 1)
                if op == 'get':
                    m.call('EVT_get', [DS_EVT])
                    lib.shim_gptr()[0] = ctypes.addressof(c.evt)
                    lib.shim_call(0)
                else:
                    what = rnd.randint(0, 15)
                    if what & 1:
                        set_keydown(p, [rnd.choice([0, 0, 0, 1]) for _ in range(128)])
                    m.call('EvtUpdate', [what, DS_EVT])
                    lib.shim_gptr()[0] = ctypes.addressof(c.evt)
                    lib.shim_gargs()[0] = what
                    lib.shim_call(1)
            elif op == 'setpos':
                x, y = rnd.randint(-10, 700), rnd.randint(-10, 300)
                m.call('EvtSetMousePos', [y, x])
                lib.EvtSetMousePos(x, y)
            elif op == 'getpos':
                m.call('EvtGetMousePos', [DS_XY])
                lib.EvtGetMousePos(c.xy)
            elif op == 'setcb':
                which = rnd.choice(['EvtSetTickCallback', 'EvtSetAltXCallback', 'EvtSetPeriodicCallback'])
                f = rnd.choice([None, 'cb_tick', 'cb_periodic', 'cb_altx'])
                sf = m.fn_far(f)
                m.call(which, [sf[1], sf[0]])
                getattr(lib, which)(ctypes.c_void_p(c.fn(f)))
                name = which
            elif op == 'setrate':
                sync_word(p, 0x2458, 'timerRate', rnd.choice([0, 0, 59, 60, 600]))
                r = rnd.randint(0, 5)
                m.call('EvtSetRate', [r])
                lib.EvtSetRate(r)
            elif op == 'fill':
                v = rnd.randint(0, 0xFFFF)
                m.call('EvtFillScreen', regs={UC_X86_REG_AX: v})
                lib.EvtFillScreen(v)
            elif op == 'mark':
                m.call('EvtDebugMark')
                lib.EvtDebugMark()
            elif op == 'altx':
                set_evtcode(p, 'altXPressed', rnd.choice([0, 1]))
                set_evtcode(p, 'altX', 'cb_altx')
                set_ret(p, 13, rnd.choice([0, 1, 0x100]))
                m.call('EvtCheckAltX')
                lib.shim_call(2)
            elif op == 'mousefree':
                if m.dsw(0x20A2) != 0x20A4:
                    continue
                m.call('EvtMouseFree')
                lib.EvtMouseFree()
            elif op == 'uninstall':
                m.call('EvtUninstall')
                lib.EvtUninstall()
            rep.count('EVENTS', name)
            p.check(name, 'result', rm, rc)
            cmp_events(p, name, nev)
            if m.stopped == 'exit':
                break
            if m_evtcode(m)['installed'] == 0:
                break
        # Ctrl-Alt-Del
        keys = [0] * 128
        keys[0x38] = keys[0x53] = keys[0x1D] = 1
        set_keydown(p, keys)
        set_evtcode(p, 'noQueue', 1)
        ivt = m.read(0xFFFF0, 1)
        m.write(0xFFFF0, b'\xf4')   # the reset vector: a HLT
        try:
            m.call('EvtKeyCallback', regs={UC_X86_REG_AX: 0x53})
        except Exception:
            pass
        m.write(0xFFFF0, ivt)
        reboot_m = m.r(UC_X86_REG_CS) * 16 + m.r(UC_X86_REG_IP) in (0xFFFF0, 0xFFFF1)
        lib.shim_gargs()[0] = 0x53
        lib.shim_call(3)
        clog = c.take_log()
        m.take_log()
        rep.count('EVENTS', 'Ctrl-Alt-Del')
        p.check('Ctrl-Alt-Del', 'reboot', reboot_m, (36,) in clog)
        set_evtcode(p, 'noQueue', 0)


# ---------------------------------------------------------------- KEYB

KEYB_FIELDS = [('keyCode', 0x06, 'w'), ('keepBios', 0x08, 'w'), ('installed', 0x0A, 'b'), ('kbMode', 0x0B, 'b'),
               ('lastScan', 0x0C, 'b'), ('oldInt9', 0x0D, 'f'), ('callback', 0x11, 'f'), ('tandy', 0x15, 'w'),
               ('rightAlt', 0x17, 'b'), ('leftAlt', 0x18, 'b'), ('keyHit', 0x19, 'b'), ('nInts', 0x1A, 'w')]


def m_keyb(m):
    base = KEYB_CS * 16
    out = {}
    for name, off, kind in KEYB_FIELDS:
        if kind == 'f':
            out[name] = m.fn_id(m.rd16(base + off + 2), m.rd16(base + off))
        elif kind == 'w':
            out[name] = m.rd16(base + off)
        else:
            out[name] = m.read(base + off, 1)[0]
    out['xlat'] = m.read(base + 0x1C, 256)
    out['keyDown'] = m.read(base + 0x11C, 128)
    return out


def c_keyb(c):
    k = CKeyb.in_dll(c.lib, 'keybCode')
    out = {}
    for name, off, kind in KEYB_FIELDS:
        v = getattr(k, name)
        out[name] = c.fn_id(v) if kind == 'f' else v
    out['xlat'] = bytes(k.xlat)
    out['keyDown'] = bytes((ctypes.c_uint8 * 128).in_dll(c.lib, 'keyDown'))
    return out


def set_keyb(p, name, v):
    base = KEYB_CS * 16
    kind = [kk for n, o, kk in KEYB_FIELDS if n == name][0]
    off = [o for n, o, kk in KEYB_FIELDS if n == name][0]
    k = CKeyb.in_dll(p.c.lib, 'keybCode')
    if kind == 'f':
        sf = p.m.fn_far(v)
        p.m.wr16(base + off, sf[1])
        p.m.wr16(base + off + 2, sf[0])
        setattr(k, name, p.c.fn(v))
    elif kind == 'w':
        p.m.wr16(base + off, v)
        setattr(k, name, v)
    else:
        p.m.write(base + off, bytes([v]))
        setattr(k, name, v)


def set_keys(p, keys):
    p.m.keys = list(keys)
    arr = (ctypes.c_uint16 * 64)(*keys)
    p.c.lib.shim_keys(len(keys), arr)


def test_keyb(m, c, rep, rnd):
    p = Pair(m, c, rep, 'KEYB')
    lib = c.lib
    for k in range(30 if QUICK else 200):
        tandy = rnd.random() < 0.3
        both_write(m, c, 0xFFFFE, b'\xff' if tandy or rnd.random() < 0.2 else b'\xfc')
        both_write(m, c, 0xFC000, b'\x21' if tandy else b'\x00')
        set_ret(p, 39, rnd.choice([0, 1]))
        # a translation table as a Tandy's would leave it (identity on others after install)
        xl = bytes(rnd.randint(0, 255) for _ in range(256))
        m.write(KEYB_CS * 16 + 0x1C, xl)
        ctypes.memmove(ctypes.addressof(CKeyb.in_dll(lib, 'keybCode').xlat), xl, 256)
        set_keydown(p, [0] * 128)
        m.set_ivt(9, m.fn_far('cb_oldint9'))
        lib.shim_reset_callbacks()
        m.take_log()
        c.take_log()
        m.call('KeyboardInstall')
        lib.KeyboardInstall()
        rep.count('KEYB', 'KeyboardInstall')
        p.cmp_logs('KeyboardInstall')
        p.check('KeyboardInstall', 'vars', m_keyb(m), c_keyb(c))
        if rnd.random() < 0.7:
            m.call('KeyboardSetCallback', [0x10 * KNOWN.index('cb_key'), STUBSEG])
            lib.KeyboardSetCallback(ctypes.c_void_p(c.fn('cb_key')))
            rep.count('KEYB', 'KeyboardSetCallback')
        for _ in range(rnd.randint(5, 40)):
            op = rnd.choice(['int'] * 8 + ['clear', 'clearall', 'mode', 'remove'])
            if op == 'int':
                sc = rnd.choice([0xE0, 0x2A, 0xAA, 0x38, 0xB8, 0x1D, 0x9D, 1, 0x81, rnd.randint(0, 255)])
                m.scan = sc
                if rnd.random() < 0.2:
                    set_keys(p, [rnd.randint(0, 0xFFFF) for _ in range(rnd.randint(0, 3))])
                m.call('keybInt', iret=True)
                lib.KEYB_interrupt(sc)
            elif op == 'clear':
                m.call('KeyboardClear')
                lib.KeyboardClear()
            elif op == 'clearall':
                m.call('KeyboardClearAll')
                lib.KeyboardClearAll()
            elif op == 'mode':
                set_keyb(p, 'kbMode', rnd.choice([0, 1, 2, 3]))
                set_keyb(p, 'keepBios', rnd.choice([0, 1, 2]))
                continue
            elif op == 'remove':
                set_keys(p, [rnd.randint(0, 0xFFFF) for _ in range(rnd.randint(0, 3))])
                m.call('KeyboardRemove')
                lib.KeyboardRemove()
            rep.count('KEYB', op)
            p.cmp_logs(op)
            p.check(op, 'vars', m_keyb(m), c_keyb(c))
            if op == 'remove':
                break


# ---------------------------------------------------------------- CALIB

def test_calib(m, c, rep, rnd):
    p = Pair(m, c, rep, 'CALIB')
    lib = c.lib
    for k in range(20 if QUICK else 120):
        set_ret(p, 7, rnd.randint(0, 0xFFFF))
        full = rnd.random() < 0.3
        if full:
            n = 0xFFFFFFFF
        else:
            n = rnd.choice([0, 1, 2, 0x10000, 0x10001, rnd.randint(0, 300), rnd.randint(0, 0x2FFFF)])
        per = rnd.randint(1, 40)
        ticks = [per * (i + 1) + rnd.randint(0, 3) for i in range(rnd.randint(11, 14) if full else rnd.randint(0, 14))]
        ticks = sorted(set(ticks))
        if len(ticks) < 11 and n > 3000:
            n = rnd.randint(0, 3000)     # (without the eleventh tick the loop runs n times)
        m.calib_at, m.calib_calls = ticks, 0
        lib.shim_calib_plan(len(ticks), (ctypes.c_int * 64)(*ticks))
        m.set_ivt(8, m.fn_far('DrvCalibTimerInt'))
        lib.shim_reset_callbacks()
        lib.shim_vectors()[8] = c.fn('DrvCalibTimerInt')
        sm = 'cb_oldint8'      # (0 would be a call to 0000:0000 in DOS)
        sf = m.fn_far(sm)
        m.dsw(0x244A, sf[1])
        m.dsw(0x244C, sf[0])
        ctypes.c_void_p.in_dll(lib, 'drvCalOldInt8').value = c.fn(sm)
        for off, name, kind in ((0x2418, 'drvCalCounting', 'b'), (0x2419, 'drvCalNSamples', 'b'),
                                (0x2454, 'drvCalDone', 'b')):
            sync_word(p, off, name, 0, kind)
        samples = [rnd.randint(0, 0xFFFFFFFF) for _ in range(11)]
        m.write(m.ds * 16 + 0x241A, struct.pack('<11I', *samples))
        arr = (ctypes.c_uint32 * 11).in_dll(lib, 'drvCalSamples')
        for i in range(11):
            arr[i] = samples[i]
        m.take_log()
        c.take_log()
        if n <= 0x2FFFF or full:
            if full and rnd.random() < 0.5:
                m.set_ivt(8, m.fn_far('cb_oldint8'))
                lib.shim_vectors()[8] = c.fn('cb_oldint8')
                sync_word(p, 0x2456, 'timerDivisor', rnd.randint(0, 0xFFFF))
                if rnd.random() < 0.2:
                    sync_word(p, 0x2454, 'drvCalDone', 1, 'b')
                rm = m.call('DrvCalibrate')[0]
                rc = lib.DrvCalibrate() & 0xFFFF
                name = 'DrvCalibrate'
            else:
                m.call('DrvCountLoop', [n & 0xFFFF, n >> 16])
                lib.DrvCountLoop(ctypes.c_uint32(n))
                rm = rc = None
                name = 'DrvCountLoop'
            rep.count('CALIB', name)
            p.check(name, 'result', rm, rc)
            p.cmp_logs(name)
            p.cmp_vars(name, [CALIB])
            p.check(name, 'samples', struct.unpack('<11I', m.read(m.ds * 16 + 0x241A, 44)), tuple(arr))


# ---------------------------------------------------------------- RANDOM

def test_random(m, c, rep, rnd):
    p = Pair(m, c, rep, 'RANDOM')
    lib = c.lib
    seed_c = ctypes.c_uint32.in_dll(lib, 'randomSeed')
    p.check('init', 'seed', m.dsw(0x2486) | m.dsw(0x2488) << 16, seed_c.value)
    for k in range(200 if QUICK else 2000):
        if rnd.random() < 0.05:
            s = rnd.randint(0, 0xFFFF)
            m.call('SeedRandom', [s])
            lib.SeedRandom(s)
            rep.count('RANDOM', 'SeedRandom')
        a = rnd.choice([0, 1, 2, 0xFFFF, rnd.randint(0, 0xFFFF)])
        b = rnd.choice([0, 2, 0xFFFF, rnd.randint(0, 0xFFFF)])
        rm = m.call('Random', [b, a])[0]
        rc = lib.Random(a, b) & 0xFFFF
        rep.count('RANDOM', 'Random')
        p.check('Random', 'result', rm, rc)
        p.check('Random', 'seed', m.dsw(0x2486) | m.dsw(0x2488) << 16, seed_c.value)


# ---------------------------------------------------------------- WRITE

def test_write(m, c, rep, rnd):
    p = Pair(m, c, rep, 'WRITE')
    lib = c.lib
    lib.DOS_write.restype = ctypes.c_int32
    lib.DOS_write.argtypes = [ctypes.c_int, ctypes.c_int32, ctypes.c_int32, ctypes.c_void_p]
    for k in range(60 if QUICK else 500):
        h = rnd.randint(0, 20)
        pos = rnd.choice([0, 0xFFFF0000, 0xFFFF1234, rnd.randint(0, 0xFFFFFFFF)])
        size = rnd.choice([0, 1, 0xFFF0, 0xFFF1, 0x10000, 0x1FFE0, 0x2FFFF, rnd.randint(0, 0x40000)])
        lin = WBUF + rnd.randint(0, 0x8000)
        plan = {}
        lib.shim_write_reset()
        for i in range(rnd.randint(0, 2)):
            j = rnd.randint(0, 4)
            plan[j] = rnd.choice([(5, 0), (6, 0), (0, rnd.randint(1, 0x100))])
            lib.shim_write_plan(j, plan[j][0], plan[j][1])
        m.write_plan, m.nwrites = plan, 0
        set_ret(p, 40, rnd.choice([0, 0, 0, 0, 2]))
        set_ret(p, 42, rnd.choice([0, 0, 1]))
        sync_word(p, 0x240C, 'osiError', 0)
        mem = [lin & 15, lin >> 4, size & 0xFFFF, size >> 16, pos & 0xFFFF, pos >> 16, h]
        ax, dx = m.call('DOS_write', mem)
        rc = lib.DOS_write(h, ctypes.c_int32(pos - (1 << 32) if pos & 0x80000000 else pos).value,
                           size, ctypes.c_void_p(c.ptr(lin)))
        rep.count('WRITE', 'DOS_write')
        p.check('DOS_write', 'result', ax, rc & 0xFFFF)
        p.cmp_logs('DOS_write')
        p.cmp_vars('DOS_write', [OTHER[1:2]])


# ---------------------------------------------------------------- main

TESTS = [('TEXT', test_text), ('SHAPE', test_shape), ('VIDEO', test_video), ('MOUSE', test_mouse),
         ('EVENTS', test_events), ('KEYB', test_keyb), ('CALIB', test_calib), ('RANDOM', test_random),
         ('WRITE', test_write)]


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    seed = 1
    for a in sys.argv[1:]:
        if a.startswith('--seed='):
            seed = int(a.split('=')[1])
    if '--seed' in sys.argv:
        seed = int(sys.argv[sys.argv.index('--seed') + 1])
        args = [a for a in args if a != str(seed)]
    image = load_image()
    rep = Report()
    with tempfile.TemporaryDirectory() as tmp:
        lib = build_lib(tmp)
        for name, fn in TESTS:
            if args and name not in args:
                continue
            copy = os.path.join(tmp, 'lib_%s.so' % name)   # a fresh copy: fresh static state
            with open(lib, 'rb') as a, open(copy, 'wb') as b:
                b.write(a.read())
            m = Machine(image)
            c = CSide(copy)
            fn(m, c, rep, random.Random(seed * 1000 + len(name)))
    tests = sorted(set(t for t, _ in rep.calls))
    total_fail = 0
    for t in tests:
        names = sorted(n for tt, n in rep.calls if tt == t)
        parts = []
        for n in names:
            f = rep.fails.get((t, n), 0)
            total_fail += f
            parts.append('%s %d%s' % (n, rep.calls[(t, n)], (' (%d FAILED)' % f) if f else ''))
        print('%-7s %s' % (t, ', '.join(parts)))
    extra = sum(v for (t, n), v in rep.fails.items() if (t, n) not in rep.calls)
    total_fail += extra
    print('all passed' if total_fail == 0 else '%d failures' % total_fail)
    return 0 if total_fail == 0 else 1


if __name__ == '__main__':
    sys.exit(main())
