#!/usr/bin/env python3
"""Generate how the port writes GAME.EXE's DGROUP in DOS's layout, for the DATA and BSS sections
of Exhume's replay dumps (port/include/rpport.h):

    python3 port/tools/gen_dgroup.py --nm NM.TXT [--map build/dos/replay/RGAME.MAP] [--report] [--masks]

writes port/game/dgroup_port.c (the table) and port/game/tu_<name>.c (a game source compiled with
a table of its statics). Ultima VI's port/tools/gen_dgroup.py is the model.

The port keeps the game's near data as host globals: BSS.ASM's block in DOS's order
(port/sys/bss.c, the library's BSS included), gamestat.c's variables as a packed block at DOS's
offsets (port/game/gamestat_port.c), and the other initialised data one variable at a time,
wherever the host links it. The replay DOS build dumps DGROUP as one image, DS:0..EFDB. The table
says, for each DOS byte range the port has a counterpart for, where that is and how to write it
in DOS's form:

    BYTES  copy the bytes (no pointers: the game's types have DOS's widths)
    FAR    a host pointer, written as DOS's far pointer (offset, segment): into the DOS arena, its
           segment and offset there (normalised, as FP_SEG and FP_OFF give them); into the port's
           near data, segment 0 (the port's DGROUP) and the DOS offset of the byte it points at;
           NULL, 0:0
    NEAR   a host pointer into the near data, written as that byte's DOS offset
    CODE   a host function pointer, written as DOS's far code pointer: the function's offset in
           RGAME.MAP and its segment counted from DGROUP's paragraph
    HGR    union tHandler D_ED10, the graphics driver: the entry number of the last call (gr.h's
           port branch keeps it in wou_gr_entry) and the driver's segment
    RAND   RAND.ASM's two words, which rand.c keeps as statics (wou_rand_seed)

A pointer the port cannot place (to a string literal, which is host memory; to a static
function) is written as FFFFh words. Everything the table leaves out is written as zeros: Turbo
C's run-time data, the game's string literals, the library's assembly variables the port keeps
another way. --report lists those holes; --masks writes them into exhume.toml, each with its
reason.

Where the names and the kinds come from:
- DATA publics: RGAME.MAP's DGROUP publics (GAME's C is compiled -p: upper case; the library's C
  is not: Turbo C's underscore, which goes), matched to the port's symbols without regard to case
  (NM.TXT, `nm -S --defined-only` of a port build, which gives each one's size). Each one's kind
  is read from its definition in the sources: a pointer (near unless declared far, the medium
  model), a function pointer, or bytes; a struct with pointers has a field list (STRUCTS);
- DATA statics: the DOS offsets the game's sources give in comments (`/*0E9F*/static ...`);
- BSS: port/sys/bss.c's table, each object with its DOS offset and its declaration.
Run it again when a near global of the port changes its type or is added.
"""
import argparse, ast, glob, os, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
GAME = os.path.join(ROOT, 'port', 'game')
DATA_END = 0x3268              # _DATA's length: BSS starts here
DGROUP_END = 0xEFDC            # _BSS's end
GSTA = (0x27E8, 0x286C)        # gamestat.c's packed block (port/game/gamestat_port.c)
RAND = 0x2BE2                  # RAND.ASM's two words (D_2BE2, D_2BE4)
DGROUP_PARA = 0                # RGAME.MAP's, set by parse_map
HOST_PTR = 8
DOS_SIZE = {'NEAR': 2, 'FAR': 4, 'CODE': 4, 'HGR': 4}

# Turbo C's run-time names in DGROUP (the library's C names are _NAME, these are not the game's)
TC_NAMES = {'_ERRNO', '_ENVIRON'}

# the definitions' files, where a DATA public's kind is read
DECL_FILES = (glob.glob(os.path.join(ROOT, 'SRC', '*.c')) + [os.path.join(ROOT, 'SRC_S', 'music.c')] +
              glob.glob(os.path.join(ROOT, 'SRC_S', 'LIB', '*.C')) +
              glob.glob(os.path.join(ROOT, 'port', 'lib', '*.c')) + glob.glob(os.path.join(ROOT, 'port', 'sys', '*.c')))

# typedef'd function pointers (SRC_S/music.c) and other types whose kind the name says
TYPE_KIND = {'tDrv0': 'CODE', 'tDrv1': 'CODE', 'tDrv2': 'CODE', 'tDrv3': 'CODE', 'tDrv3L': 'CODE',
             'tDrvInit': 'CODE', 'union tHandler': 'HGR'}

# structs with pointers: host size, DOS size, fields (host offset, DOS offset, kind[, bytes])
TSURFACE = (18, 14, [(0, 0, 'BYTES', 2), (2, 2, 'FAR'), (10, 6, 'BYTES', 8)])
STRUCTS = {
    'struct tSurface': TSURFACE,
    # Ultima VI's tMouse: 25 bytes; BSS.ASM gives it 26 (its last byte nothing of the struct's)
    'struct tMouse': (43, 26, [(0, 0, 'BYTES', 8), (8, 8, 'FAR'), (16, 12, 'BYTES', 2), (18, 14, 'NEAR'),
                               (26, 16, 'FAR'), (34, 20, 'CODE'), (42, 24, 'BYTES', 1)]),
    'struct tVoice': (18, 14, [(0, 0, 'BYTES', 10), (10, 10, 'FAR')]),
}

# static functions DGROUP points at, which RGAME.MAP does not list: game source -> [(name, the
# module's code segment in RGAME.MAP, the offset from the segment's start). The replay build names
# each module's segment by its place in SRC/modules.txt (R022_TEXT: disk.c)
STATIC_FUNCS = {
    'disk': [('DISK_NullCallback', 'R022_TEXT', 0x0000)],   # DriveErrorCallback (disk.c, DISK_init)
}

# objects whose kind their type does not say: OSI_ErrorHandler is a union tHandler that holds a
# function (disk.c), not a driver's entry
NAME_KIND = {'OSI_ErrorHandler': 'CODE'}

# DOS publics the port keeps in DOS's own form under another name: runtime/wou/lzw.c steps lzwIn
# and lzwOut as LZW.ASM does, offset and segment words (its host pointers are only the start)
DOS_ALIAS = {'LZWIN': 'lzwInDos', 'LZWOUT': 'lzwOutDos'}


def parse_bss():
    """[(name, host offset, host size, DOS offset, DOS size, declaration)] from port/sys/bss.c"""
    objs = []
    for l in open(os.path.join(ROOT, 'port', 'sys', 'bss.c')):
        m = re.match(r'AT\((\w+), (\d+)\) /\* DS:([0-9A-F]{4}), (\d+) bytes \(DOS (\d+)\): (.*?) \*/', l)
        if m:
            decl = m.group(6)
            d = re.search(r'\b\w+\.[cC]: (.*)$', decl)
            objs.append((m.group(1), int(m.group(2)), int(m.group(4)), int(m.group(3), 16), int(m.group(5)),
                         d.group(1) if d else decl))
    return objs


def parse_map(path):
    """the DGROUP publics (offset, name) and the code publics {NAME: (segment, offset)} of
    RGAME.MAP; DGROUP's paragraph is its _DATA segment's start"""
    global DGROUP_PARA
    t = open(path, encoding='latin-1').read()
    m = re.search(r'^\s*([0-9A-F]{5})H\s+[0-9A-F]{5}H\s+[0-9A-F]{5}H\s+_DATA\s+DATA', t, re.M)
    if not m:
        sys.exit('gen_dgroup: no _DATA segment in %s' % path)
    DGROUP_PARA = int(m.group(1), 16) >> 4
    for tu, lst in STATIC_FUNCS.items():
        for k, (n, segname, off) in enumerate(lst):
            sm = re.search(r'^\s*([0-9A-F]{5})H\s+[0-9A-F]{5}H\s+[0-9A-F]{5}H\s+%s\s+CODE' % segname, t, re.M)
            if not sm:
                sys.exit('gen_dgroup: no segment %s in %s' % (segname, path))
            start = int(sm.group(1), 16)
            lst[k] = (n, start >> 4, (start & 15) + off)
    data = sorted({(int(o, 16), n) for o, n in re.findall(r'\b%04X:([0-9A-F]{4})\s+(\S+)' % DGROUP_PARA, t)})
    code = {}
    for s, o, n in re.findall(r'\b([0-9A-F]{4}):([0-9A-F]{4})\s+(\S+)', t):
        s, o = int(s, 16), int(o, 16)
        if s < DGROUP_PARA:
            code.setdefault(n.upper(), (s, o))
    return data, code


def parse_nm(path):
    syms = {}
    for l in open(path):
        p = l.split()
        if len(p) == 4 and re.fullmatch(r'[0-9a-f]+', p[1]):
            addr, size, typ, name = p
        elif len(p) == 3 and re.fullmatch(r'[0-9a-f]+', p[0]):
            addr, typ, name = p
            size = '0'
        else:
            continue
        syms.setdefault(name.upper(), []).append((name, int(size, 16), typ))
    return syms


def strip_comments(s):
    return re.sub(r'/\*.*?\*/', ' ', s, flags=re.S)


def decl_kind(decl, name):
    """(kind, struct) of a declaration of name: CODE for a function pointer, NEAR or FAR for a
    data pointer (near unless declared far), HGR, a struct with a field list, else BYTES"""
    if name in NAME_KIND:
        return NAME_KIND[name], None
    decl = strip_comments(decl)
    head = decl.split('=')[0]
    fp = re.search(FNPTR, head)
    if fp and fp.group(1) == name:
        return 'CODE', None
    for t, k in TYPE_KIND.items():
        if re.search(r'(?:^|\s)%s\s+%s\b' % (re.escape(t), re.escape(name)), ' ' + head):
            return k, None
    pre = head[:re.search(r'\b%s\b' % re.escape(name), head).start()] if re.search(r'\b%s\b' % re.escape(name), head) else head
    if '*' in pre:
        return ('FAR' if re.search(r'\b(?:far|huge)\b', pre) else 'NEAR'), None
    for t in STRUCTS:
        if re.search(r'%s\b' % re.escape(t), pre):
            return 'STRUCT', t
    return 'BYTES', None


_decls = None
FNPTR = r'\(\s*(?:far\s+|huge\s+)?(?:pascal\s+|cdecl\s+|interrupt\s+)?(?:far\s+)?\*\s*(\w+)\s*\)\s*\('


def find_decl(name):
    """a file-scope declaration of the variable name: the game's own (SRC, SRC_S; a definition or
    an extern, which say DOS's type), else the port's definition (port/lib, port/sys: their
    pointers stand for DOS's, so their kind is the game's); None if there is none"""
    global _decls
    if _decls is None:
        _decls = {}
        for f in DECL_FILES:
            game = os.sep + 'port' + os.sep not in f
            src = strip_comments(open(f, encoding='latin-1').read())
            src = re.sub(r'^\s*#.*$', '', src, flags=re.M)
            depth, cur, stmts = 0, [], []
            for ch in src:                 # file-scope statements only: outside braces
                if ch == '{':
                    depth += 1
                elif ch == '}':
                    depth -= 1
                if ch == ';' and depth == 0:
                    stmts.append(''.join(cur))
                    cur = []
                else:
                    cur.append(ch)
            for st in stmts:
                st = ' '.join(st.split())
                if not st or st.startswith('typedef'):
                    continue
                head = re.sub(r'\{.*\}', '', st.split('=')[0]).strip()
                fp = re.search(FNPTR, head)
                if fp:
                    names = [fp.group(1)]
                elif re.search(r'\)\s*$', head):
                    continue                    # a function's prototype
                else:
                    names = re.findall(r'(\w+)\s*(?:\[[^\]]*\]\s*)*(?:,|$)', head)
                for n in names:
                    old = _decls.get(n)
                    if old is None or (game and not old[0]):
                        _decls[n] = (game, head)
    d = _decls.get(name)
    return d[1] if d else None


def game_statics():
    """{tu: [(name, dos_off, kind, struct)]}: the game's statics with a DOS offset comment"""
    out = {}
    for f in sorted(glob.glob(os.path.join(ROOT, 'SRC', '*.c'))):
        tu = os.path.splitext(os.path.basename(f))[0]
        for l in open(f, encoding='latin-1'):
            m = re.match(r'^/\*([0-9A-F]{4})\*/\s*static\s+(.*?)(;|=|$)', l)
            if not m:
                continue
            off = int(m.group(1), 16)
            if off >= DATA_END:
                continue
            nm_ = re.search(r'(\w+)\s*(?:\[[^\]]*\]\s*)*$', m.group(2).strip())
            if nm_:
                k, s = decl_kind(m.group(2), nm_.group(1))
                out.setdefault(tu, []).append((nm_.group(1), off, k, s))
    return out


def writable_strs():
    """[(DOS offset, C string literal)]: the literals the game writes into, WRITABLE_STR(/*XXXX*/"...")"""
    out = []
    for f in sorted(glob.glob(os.path.join(ROOT, 'SRC', '*.c'))):
        for m in re.finditer(r'WRITABLE_STR\(\s*/\*([0-9A-F]{4})\*/\s*("(?:[^"\\]|\\.)*")\s*\)', open(f, encoding='latin-1').read()):
            out.append((int(m.group(1), 16), m.group(2)))
    return out


def dgs_name(key):
    return 'se_dgs_' + re.sub(r'\W', '_', key.replace('.c', ''))


def expand(o, kind, struct, host_expr, host_size, dos_size, note, ents):
    """the entries of one object at DOS offset o: its kind's elements, or its struct's fields
    element by element; DOS bytes left over after the elements are copied from the host bytes
    after them. Returns an error string or None."""
    if kind == 'BYTES':
        if host_size != dos_size:
            return 'bytes: port %d, DOS %d' % (host_size, dos_size)
        ents.append((o, 'BYTES', dos_size, host_expr, None, note))
        return None
    if kind == 'STRUCT':
        hs, ds, fields = STRUCTS[struct]
        n = dos_size // ds
        if n * hs > host_size:
            return '%s: port %d bytes for %d of DOS %d' % (struct, host_size, n, ds)
        for i in range(n):
            for fl in fields:
                ln = fl[3] if fl[2] == 'BYTES' else DOS_SIZE[fl[2]]
                if fl[1] + ln > ds:
                    ln = ds - fl[1]             # the declared struct's last byte past DOS's object
                ents.append((o + i * ds + fl[1], fl[2], ln, '(char *)%s + %d' % (host_expr, i * hs + fl[0]), None, note))
        rest = dos_size - n * ds
        if rest:
            ents.append((o + n * ds, 'BYTES', rest, '(char *)%s + %d' % (host_expr, n * hs), None, note))
        return None
    e = DOS_SIZE[kind]
    n = host_size // HOST_PTR
    if host_size == (dos_size // e) * HOST_PTR and dos_size % e == 0:
        n, rest = dos_size // e, 0
    elif host_size - HOST_PTR * 1 == dos_size - e:
        n, rest = 1, dos_size - e            # a pointer, and DOS bytes past it (declared smaller)
    else:
        return '%s: port %d bytes, DOS %d' % (kind, host_size, dos_size)
    for i in range(n):
        ents.append((o + i * e, kind, e, '(char *)%s + %d' % (host_expr, i * HOST_PTR), None, note))
    if rest:
        ents.append((o + n * e, 'BYTES', rest, '(char *)%s + %d' % (host_expr, n * HOST_PTR), None, note))
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--nm', required=True, help='nm -S --defined-only of a port build')
    ap.add_argument('--map', default=os.path.join(ROOT, 'build', 'dos', 'replay', 'RGAME.MAP'))
    ap.add_argument('--report', action='store_true', help='print the ranges the table leaves out')
    ap.add_argument('--masks', action='store_true',
                    help="write the cross masks of what the table leaves out into exhume.toml's marked block")
    a = ap.parse_args()
    bss = parse_bss()
    data, code = parse_map(a.map)
    nm = parse_nm(a.nm)
    gst = game_statics()
    for tu in STATIC_FUNCS:
        gst.setdefault(tu, [])
    ents = []          # (dos_off, kind, dos_len, host expr or None, ref expr or None, note)
    externs = set()
    errors = []

    known = sorted({o for o, _ in data if o < DATA_END} |
                   {o for v in gst.values() for _, o, _, _ in v} | {GSTA[0], GSTA[1], DATA_END})

    def gap(o):
        nxt = [k for k in known if k > o]
        return (nxt[0] if nxt else DATA_END) - o

    def data_sym(n):
        for name, size, typ in nm.get(n.upper(), []):
            if typ in 'BDRGS':
                return name, size
        return None

    for o, n in data:
        if o >= DATA_END or n.startswith('__') or n in TC_NAMES or n.endswith('@'):
            continue                                  # Turbo C's run-time data
        key = n[1:] if n.startswith('_') else n       # the library's C: Turbo C's underscore
        key = DOS_ALIAS.get(key, key)
        if o == RAND:
            ents.append((o, 'RAND', 4, '0', None, 'D_2BE2, D_2BE4'))
            continue
        if GSTA[0] <= o < GSTA[1]:
            continue                                  # gamestat.c's packed block, below
        s = data_sym(key)
        if not s:
            continue
        name, size = s
        externs.add(name)
        decl = find_decl(name)
        kind, struct = decl_kind(decl, name) if decl else ('BYTES', None)
        g = gap(o)
        if kind == 'BYTES' and size > g:
            errors.append('DATA %04X %s: the port\'s %d bytes are more than DOS\'s %d (%s)' % (o, name, size, g, decl))
            size = g
        if kind == 'BYTES':
            dsize = size
        elif kind == 'STRUCT':
            dsize = (size // STRUCTS[struct][0]) * STRUCTS[struct][1]
        else:
            dsize = (size // HOST_PTR) * DOS_SIZE[kind]
        if dsize > g:
            errors.append('DATA %04X %s: %d DOS bytes, room for %d (%s)' % (o, name, dsize, g, decl))
            continue
        err = expand(o, kind, struct, name, size, dsize, n, ents)
        if err:
            errors.append('DATA %04X %s: %s (%s)' % (o, name, err, decl))
    ents.append((GSTA[0], 'BYTES', GSTA[1] - GSTA[0], 'se_gamestat', None, 'gamestat.c'))
    externs.add('se_gamestat')

    # statics, through their translation unit's table
    tables = {}
    for key, lst in gst.items():
        tables[key] = lst
        for k, (name, o, kind, struct) in enumerate(lst):
            if kind not in ('BYTES', 'NEAR', 'FAR'):
                errors.append('static %s %s: kind %s not handled' % (key, name, kind))
                continue
            ents.append((o, 'S' + kind, gap(o), None, '&%s[%d]' % (dgs_name(key), k), name))

    for name, poff, psize, doff, dsize, decl in bss:
        if psize == dsize:
            ents.append((doff, 'BYTES', dsize, 'se_bss + %d' % poff, None, name))
            continue
        kind, struct = decl_kind(decl, name)
        if kind == 'BYTES':
            errors.append('BSS %04X %s: port %d bytes, DOS %d, and no pointer in %s' % (doff, name, psize, dsize, decl))
            continue
        err = expand(doff, kind, struct, '(se_bss + %d)' % poff, psize, dsize, name, ents)
        if err:
            errors.append('BSS %04X %s: %s (%s)' % (doff, name, err, decl))

    ents.sort(key=lambda e: e[0])
    funcs = []
    for n, (s, o) in sorted(code.items()):
        key = n[1:] if n.startswith('_') and n[1:] not in code else n
        for name, size, typ in nm.get(key, []):
            if typ in 'Tt' and typ == 'T':
                funcs.append((name, (s - DGROUP_PARA) & 0xFFFF, o))

    for e in errors:
        print('gen_dgroup: ' + e, file=sys.stderr)
    if errors:
        sys.exit('gen_dgroup: %d objects without a form (add a field list or a kind)' % len(errors))

    w = ['/* Generated by port/tools/gen_dgroup.py from RGAME.MAP, port/sys/bss.c, the sources\' DOS offset',
         ' * comments and a port build\'s symbols: do not edit. GAME.EXE\'s DGROUP (DS:0..EFDB) in DOS\'s',
         ' * layout, written from the port\'s own globals for the DATA and BSS sections of Exhume\'s replay',
         ' * dumps (port/include/rpport.h; gen_dgroup.py says how). */',
         '#include <stdint.h>', '#include "dgs.h"', '',
         'extern uint8_t se_bss[];']
    for x in sorted(externs):
        w.append('extern char %s[];' % x)
    for key in sorted(tables):
        w.append('extern const struct se_dgs %s[];' % dgs_name(key))
    for tu in sorted(STATIC_FUNCS):
        w.append('extern const struct dg_fn se_dgf_%s[];' % tu)
    for name, s, o in funcs:
        if name not in externs:
            w.append('extern void %s();' % name)
    w += ['', 'const struct dg_ent se_dg_ents[] = {']
    for o, kind, ln, expr, ref, note in ents:
        w.append('\t{0x%04X, %d, K_%s, %s, %s},\t/* %s */' % (o, ln, kind, expr or '0', ref or '0', note))
    w += ['};', 'const unsigned se_dg_nents = sizeof se_dg_ents / sizeof se_dg_ents[0];', '',
          '/* the functions a far code pointer may name: RGAME.MAP\'s offset, the segment from DGROUP\'s paragraph */',
          'const struct dg_fn se_dg_fns[] = {']
    for name, s, o in funcs:
        w.append('\t{(const void *)%s, 0x%04X, 0x%04X},' % (name, s, o))
    w += ['\t{0, 0, 0}', '};', 'const unsigned se_dg_nfns = sizeof se_dg_fns / sizeof se_dg_fns[0] - 1;', '',
          '/* the string literals the game writes into (WRITABLE_STR): their text and DOS offset */',
          'const struct dg_wstr se_dg_wstrs[] = {']
    w += ['\t{%s, 0x%04X},' % (lit, o) for o, lit in writable_strs()]
    w += ['\t{0, 0}', '};', '',
          '/* the static functions, each game source\'s table (port/game/tu_NAME.c), ended by a 0 */',
          'const struct dg_fn *const se_dg_sfns[] = {%s0};' % ''.join('se_dgf_%s, ' % tu for tu in sorted(STATIC_FUNCS)),
          'const unsigned se_dg_nsfns[] = {%s0};' % ''.join('%d, ' % len(STATIC_FUNCS[tu]) for tu in sorted(STATIC_FUNCS))]
    open(os.path.join(GAME, 'dgroup_port.c'), 'w', newline='\n').write('\n'.join(w) + '\n')

    for f in glob.glob(os.path.join(GAME, 'tu_*.c')):
        os.remove(f)
    for tu, lst in sorted(gst.items()):
        t = ['/* Generated by port/tools/gen_dgroup.py: do not edit. SRC/%s.c, compiled with a table of' % tu,
             ' * its statics (their DOS offsets are in its comments) for port/game/dgroup_port.c. */',
             '#include "%s.c"' % tu, '#include "dgs.h"', '',
             'const struct se_dgs %s[] = {' % dgs_name(tu)]
        t += ['\t{&%s, sizeof %s, 0},\t/* %04X */' % (n, n, o) for n, o, _, _ in lst]
        if not lst:
            t += ['\t{0, 0, 0}']
        t += ['};']
        if tu in STATIC_FUNCS:
            t += ['', 'const struct dg_fn se_dgf_%s[] = {' % tu]
            t += ['\t{(const void *)%s, 0x%04X, 0x%04X},' % (n, (s - DGROUP_PARA) & 0xFFFF, o) for n, s, o in STATIC_FUNCS[tu]]
            t += ['};']
        open(os.path.join(GAME, 'tu_%s.c' % tu), 'w', newline='\n').write('\n'.join(t) + '\n')

    print('gen_dgroup: %d entries, %d game sources with statics, %d functions; DGROUP paragraph %04Xh' % (
        len(ents), len(gst), len(funcs), DGROUP_PARA))
    holes = find_holes(ents, nm)
    if a.report:
        names = {o: n for o, n in data}
        for lo, hi in holes:
            inside = [names[o] for o in sorted(names) if lo <= o < hi]
            print('  hole %04X..%04X (%d): %s' % (lo, hi - 1, hi - lo, ' '.join(inside[:6]) + (' ...' if len(inside) > 6 else '')))
    if a.masks:
        write_masks(holes, ents, nm)


def static_size(nm, name, gap):
    for n, size, typ in nm.get(name.upper(), []):
        if n == name and typ in 'bdrBDR' and 0 < size:
            return min(size, gap)
    return gap


def find_holes(ents, nm):
    spans = []
    for o, kind, ln, expr, ref, note in ents:
        if kind == 'SBYTES':
            ln = static_size(nm, note, ln)
        elif kind == 'SNEAR':
            ln = min(ln, static_size(nm, note, ln) // HOST_PTR * 2)
        elif kind == 'SFAR':
            ln = min(ln, static_size(nm, note, ln) // HOST_PTR * 4)
        spans.append((o, o + ln))
    for o, lit in writable_strs():
        spans.append((o, o + len(ast.literal_eval(lit).encode('latin-1')) + 1))
    spans.sort()
    holes, pos = [], 0x31                     # DS:0..30h is written (C0's copyright)
    for lo, hi in spans:
        if lo > pos:
            holes.append((pos, lo))
        pos = max(pos, hi)
    if pos < DGROUP_END:
        holes.append((pos, DGROUP_END))
    return holes


# why the port has no counterpart for a hole, by where it lies
HOLE_WHY = [
    (0x0000, 0x00A8, "Turbo C++ 1.00's run-time data: C0's variables (the interrupt vectors it saves, the "
                     "arguments, the environment, the PSP, the DOS version, the start time, the heap's and the "
                     "break's levels)"),
    (0x2B4A, 0x2BE2, "OSILIB's assembly data the port keeps another way or not at all (LOW.ASM's video and "
                     "drive state, DELAY's counters, the LZW masks, the 'Out of Memory' text)"),
    (0x2EE5, 0x2F28, "the EMS and LZW assembly's own variables the port keeps as statics or locals (EMSMAP's "
                     "saved mapping, LZW.ASM's code widths, masks and work pointers, left from the last "
                     "decompression; runtime/wou/lzw.c follows LZW.ASM instruction by instruction)"),
    (0x2F28, 0x2F64, "the library's assembly variables the port keeps another way or not at all (OSI's error "
                     "handler, the LZW work area, PIT.ASM's timer rate, hook list and calibration)"),
    (0x2F64, DATA_END, "Turbo C++ 1.00's library data: the atexit count, the ctype table, the exit "
                       "functions, the stream table, the DOS error tables, the near heap's pointers"),
    (0xEEB2, DGROUP_END, "Turbo C++ 1.00's library BSS: the atexit table"),
]
HOLE_DEFAULT = ("the module's string literals (Turbo C puts them in _DATA after its variables) and unnamed "
                "data; constant, and the port's literals are host memory")


# DATA's near pointers that point into the near data, which the port writes as DOS's offsets:
# checked. The others point at string literals: masked (cross)
NEAR_CHECKED = {'CURCLIP'}
NEAR_WHY = {'OSI_ERRORFILE': "the name of the last file the OSI file functions opened, a string literal "
                             "(constant); the port's literals are host memory"}


def write_masks(holes, ents, nm):
    """the cross masks: every DGROUP byte range the table leaves out, and the near pointers to
    string literals, written into exhume.toml between the markers"""
    cuts = sorted({b for lo, hi, _ in HOLE_WHY for b in (lo, hi)} | {DATA_END})
    parts = []
    for lo, hi in holes:
        edges = [lo] + [c for c in cuts if lo < c < hi] + [hi]
        parts += list(zip(edges, edges[1:]))
    out = ['# ---- generated by port/tools/gen_dgroup.py --masks: do not edit by hand ----',
           '# The DOS bytes of DGROUP the port has no counterpart for (port/game/dgroup_port.c leaves',
           '# them 0). Cross only: two DOS runs compare them.']
    for lo, hi in parts:
        why = next((w for a, b, w in HOLE_WHY if a <= lo < b), HOLE_DEFAULT)
        sec, base = ('DATA', 0) if lo < DATA_END else ('BSS', DATA_END)
        out += ['[[replay.mask]]', 'section = "%s"' % sec, 'lo = 0x%04X' % (lo - base),
                'hi = 0x%04X' % (hi - base), 'scope = "cross"', 'why = "%s"' % why.replace('"', '\\"'), '']
    lit = {}
    for o, kind, ln, expr, ref, note in ents:
        if kind == 'SNEAR':
            ln = min(ln, static_size(nm, note, ln) // HOST_PTR * 2)
        if kind in ('NEAR', 'SNEAR') and o < DATA_END and note.upper() not in NEAR_CHECKED:
            lo, hi = lit.get(note, (o, o))
            lit[note] = (min(lo, o), max(hi, o + ln))
    for note, (lo, hi) in sorted(lit.items(), key=lambda x: x[1]):
        why = NEAR_WHY.get(note.upper(), "near pointers to string literals (constant); the port's literals are host memory")
        out += ['[[replay.mask]]', 'section = "DATA"', 'lo = 0x%04X' % lo, 'hi = 0x%04X' % hi, 'scope = "cross"',
                'why = "%s: %s"' % (note, why), '']
    out.append('# ---- end of the generated masks ----')
    toml = os.path.join(ROOT, 'exhume.toml')
    t = open(toml, newline='').read()
    b, e = '# ---- generated by port/tools/gen_dgroup.py --masks', '# ---- end of the generated masks ----'
    if b in t:
        i, j = t.index(b), t.index(e) + len(e)
        t = t[:i] + '\n'.join(out) + t[j:]
    else:
        t = t.rstrip('\n') + '\n\n' + '\n'.join(out) + '\n'
    open(toml, 'w', newline='').write(t)
    print('gen_dgroup: %d hole masks -> exhume.toml' % len(parts))


if __name__ == '__main__':
    main()
