#!/usr/bin/env python3
"""Generate port/sys/bss.c: GAME.EXE's uninitialised globals (SRC/BSS.ASM) for the host.
Ultima VI's port/tools/gen_bss.py is the model.

    python3 port/tools/gen_bss.py          (compilers: see compilers())

In DOS, BSS.ASM lays the globals out one after the other (each an ORG and a label; tools/se/
mkbss.py wrote it), and the game reads and writes past one into the next. The port keeps that
order and that contiguity: one block of host memory, each global an assembler symbol set at its
place in it. Objects that hold pointers are bigger on the host (8-byte pointers against DOS's
4-byte far pointers), so their offsets differ from DOS's, but every run of non-pointer objects
stays exactly as contiguous as in DOS.

The sizes: each global's DOS size is the gap to the next ORG. Its host size comes from a probe:
every module that declares it is compiled with an array of sizeof(global) bytes added at its end,
on the host (-m64) and with 32-bit pointers (-m32, a DOS far pointer's size), and the probe
arrays' sizes are read back (nm -S). A global declared as an array of unknown size is measured by
its element. A global no C module declares keeps its DOS size.
"""
import os, re, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
PORT = os.path.dirname(HERE)
ROOT = os.path.dirname(PORT)
SRC = os.path.join(ROOT, 'SRC')
LIB_C = [os.path.join(ROOT, 'SRC_S', 'LIB', n + '.C') for n in
         ('HEAP', 'HEAPFREE', 'MEMORY', 'LIBSIZE', 'LIBOPEN', 'LIBREAD', 'LIBSEEK', 'LZC')] + \
        [os.path.join(ROOT, 'SRC_S', 'music.c')]
CFLAGS = ['-std=gnu89', '-fsigned-char', '-fwrapv', '-fno-strict-aliasing', '-w', '-c',
          '-include', os.path.join(ROOT, 'runtime', 'include', 'compat.h'),
          '-I', SRC, '-I', os.path.join(PORT, 'include'), '-I', os.path.join(ROOT, 'runtime', 'include'),
          '-I', os.path.join(ROOT, 'exhume', 'runtime', 'include')]


def parse_bss():
    """[(name, DOS offset in _BSS, DOS size)] in order"""
    txt = open(os.path.join(SRC, 'BSS.ASM'), encoding='latin-1').read()
    items = re.findall(r'ORG\s+([0-9A-Fa-f]+)h\s*\n\s*PUBLIC\s+(\w+)', txt)
    ends = re.findall(r'ORG\s+([0-9A-Fa-f]+)h', txt)
    end = int(ends[-1], 16)
    out = []
    for k, (org, name) in enumerate(items):
        off = int(org, 16)
        nxt = int(items[k + 1][0], 16) if k + 1 < len(items) else end
        out.append((name.lstrip('_'), off, nxt - off))
    return out, end


def module_decls(path, names):
    """{name: (incomplete array?, the declaration line)} for the globals the module declares at
    file scope"""
    s = open(path, encoding='latin-1').read()
    s = re.sub(r'/\*.*?\*/', lambda m: ' ' * len(m.group(0)), s, flags=re.S)
    found = {}
    for line in s.split('\n'):
        if not re.match(r'\s*extern\b', line):
            continue
        for n in re.findall(r'\b(D_[0-9A-F]{4})\b', line):
            if n in names and n not in found:
                found[n] = (bool(re.search(r'\b%s\s*\[\s*\]' % n, line)), line.strip())
    return found


def compilers():
    """the 64-bit (host) and 32-bit (a DOS far pointer's size) C compilers: GEN_CC64 and GEN_CC32,
    else on Windows MSYS2's MINGW64 and MINGW32 gcc (U6_MSYS2 or C:\\msys64; their long is 32 bits
    in both, and the game's C uses explicit widths, so the sizes are Linux's too), else gcc -m64
    and gcc -m32 (which needs gcc-multilib)"""
    if os.environ.get('GEN_CC64') and os.environ.get('GEN_CC32'):
        return os.environ['GEN_CC64'].split(), os.environ['GEN_CC32'].split()
    if os.name == 'nt':
        m = os.environ.get('U6_MSYS2', r'C:\msys64')
        return [os.path.join(m, 'mingw64', 'bin', 'gcc.exe')], [os.path.join(m, 'mingw32', 'bin', 'gcc.exe')]
    return ['gcc', '-m64'], ['gcc', '-m32']


def probe(path, decls, cc, tu):
    """{name: size} of sizeof(name) (or of its element for an incomplete array): the probe is
    compiled to assembly, where each `int rpbss_NAME = sizeof(...)` is a label and its .long"""
    with tempfile.TemporaryDirectory() as tmp:
        c = os.path.join(tmp, 'probe.c')
        lines = ['#include "%s"' % path.replace('\\', '/')]
        for n, (inc, _) in sorted(decls.items()):
            lines.append('int rpbss_%s = sizeof(%s);' % (n, '(%s)[0]' % n if inc else n))
        open(c, 'w').write('\n'.join(lines) + '\n')
        s = os.path.join(tmp, 'probe.s')
        env = dict(os.environ)
        if os.name == 'nt':                    # the compiler's own DLLs
            env['PATH'] = os.path.dirname(cc[0]) + os.pathsep + env.get('PATH', '')
        r = subprocess.run(cc + ['-DPORT_TU_%s' % tu, '-x', 'c'] + [f for f in CFLAGS if f != '-c'] +
                           ['-S', '-I', os.path.dirname(path), c, '-o', s], capture_output=True, text=True, env=env)
        if r.returncode:
            sys.exit('gen_bss: the probe of %s failed:\n%s' % (path, r.stderr[-2000:]))
        asm = open(s).read()
        return {m.group(1): int(m.group(2)) for m in
                re.finditer(r'^_?rpbss_(\w+):\s*\n(?:\s*\.\w+[^\n]*\n)*?\s*\.long\s+(\d+)', asm, re.M)}


def main():
    objs, end = parse_bss()
    names = {n for n, _, _ in objs}
    info = {}                                  # name: (incomplete, s64, s32, decl, module)
    cc64, cc32 = compilers()
    for path in sorted(os.path.join(SRC, f) for f in os.listdir(SRC) if f.endswith('.c')) + LIB_C:
        d = {n: v for n, v in module_decls(path, names).items() if n not in info}
        if not d:
            continue
        tu = re.sub(r'\W', '_', os.path.splitext(os.path.basename(path))[0])
        s64, s32 = probe(path, d, cc64, tu), probe(path, d, cc32, tu)
        for n, (inc, line) in d.items():
            if n not in s64 or n not in s32:
                sys.exit('gen_bss: no size for %s in the probe of %s' % (n, path))
            info[n] = (inc, s64[n], s32[n], line, os.path.basename(path))
    out = ['/* Generated by port/tools/gen_bss.py from SRC/BSS.ASM: do not edit.',
           ' * replaces BSS.ASM: GAME.EXE\'s uninitialised globals, in DOS\'s order, in one block, so that',
           ' * the game\'s reads and writes past one global into the next land as in DOS. */',
           '#include <stdint.h>', '']
    body, host, warn = [], 0, []
    for n, off, gap in objs:
        if n in info:
            inc, s64, s32, line, mod = info[n]
            if inc:
                cnt, rem = divmod(gap, s32)
                size = cnt * s64 + rem
                what = '%d x %d bytes (DOS %d x %d), %s: %s' % (cnt, s64, cnt, s32, mod, line)
            elif s64 == s32:
                size = gap                     # no pointers: DOS's bytes, all of the gap
                what = '%s: %s' % (mod, line)
            elif s32 <= gap:
                size = s64 + gap - s32         # the pointers grow; the rest of the gap as in DOS
                what = 'DOS %d of %d, %s: %s' % (s32, gap, mod, line)
            else:
                size = s64
                warn.append('%s: declared %d bytes in DOS, %d before the next global' % (n, s32, gap))
                what = 'DOS %d, declared %d!, %s: %s' % (gap, s32, mod, line)
        else:
            size = gap
            what = 'declared by no C module'
        body.append('AT(%s, %d) /* DS:%04X, %d bytes (DOS %d): %s */' % (n, host, 0x3268 + off, size, gap,
                                                                   what.replace('*/', '* /')))
        host += size
    out += ['#define BSS_SIZE %d' % host,
            '#if defined(__APPLE__)',
            '/* Apple\'s linker leaves undefined a .set alias into a zero-fill block: the block is data */',
            '#define BSS_SECTION __attribute__((section("__DATA,__data")))',
            '#define SYM(n) "_" #n',
            '#else',
            '#define BSS_SECTION',
            '#define SYM(n) #n',
            '#endif',
            '__attribute__((aligned(16))) BSS_SECTION uint8_t se_bss[BSS_SIZE];',
            'const unsigned se_bss_size = BSS_SIZE;   /* the replay dumps\' BSS section (rpport.h) */', '',
            '#define AT(n, off) __asm__(".globl " SYM(n) "\\n.set " SYM(n) ", " SYM(se_bss) " + " #off);', '']
    out += body + ['']
    p = os.path.join(PORT, 'sys', 'bss.c')
    os.makedirs(os.path.dirname(p), exist_ok=True)
    open(p, 'w', newline='\n').write('\n'.join(out))
    print('%d globals, DOS %d bytes, host %d bytes; %d declared in C -> %s' % (len(objs), end, host, len(info), p))
    for w in warn:
        print('warning: ' + w)


if __name__ == '__main__':
    main()
