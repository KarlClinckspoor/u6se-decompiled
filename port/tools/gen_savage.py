#!/usr/bin/env python3
"""Generate the port's files for SAVAGE.EXE's C (SRC_S), which the port links into the same
executable as GAME.EXE's (Ultima VI's port/tools/gen_u.py, for U.EXE, is the model):

    python3 port/tools/gen_savage.py

  port/savage/srename.h  every public name SAVAGE.EXE defines that GAME.EXE's port does not share,
                         renamed S_<name> (its C, its assembly's names, its BSS), so that the two
                         programs' names do not collide (sport.h includes it; the build force-
                         includes sport.h on SAVAGE's sources, the port's C of its library too);
  port/savage/sbss.c     SAVAGE.EXE's own uninitialised globals (SRC_S/BSS.ASM), in DOS's order,
                         in one block, as port/tools/gen_bss.py does GAME.EXE's.

Shared, not renamed: the library both programs link (SRC/modules.txt's ../SRC_S/ lines: music.c,
LIB/HEAP.C, ...), every name it defines and every name it refers to. Those are GAME's port's
(port/sys/bss.c and the library's C), and SAVAGE.EXE uses them in the port as it does in DOS,
one program after the other.

The sizes in sbss.c: as gen_bss.py's, a probe compiled for the host and with 32-bit pointers (in
WSL on Windows: gcc -m64 and -m32). Run it again after changing SAVAGE's definitions or BSS.ASM.
"""
import os, re, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
PORT = os.path.dirname(HERE)
ROOT = os.path.dirname(PORT)
SRC_S = os.path.join(ROOT, 'SRC_S')
OUT = os.path.join(PORT, 'savage')
sys.path.insert(0, os.path.join(ROOT, 'tools', 'se'))
import ctok  # noqa: E402

DS_BSS = 0x2814          # SAVAGE.EXE's _BSS starts at DS:2814 (BSS.ASM's first line)


def read(p):
    return open(p, encoding='latin-1').read()


def modules():
    """(own, shared): SAVAGE.EXE's sources from SRC_S/modules.txt; shared: those GAME.EXE links
    too (SRC/modules.txt's ../SRC_S/ lines)"""
    shared = set()
    for line in read(os.path.join(ROOT, 'SRC', 'modules.txt')).split('\n'):
        m = re.search(r'\.\./SRC_S/(\S+)', line.split('#')[0])
        if m:
            shared.add(m.group(1))
    own, sh = [], []
    for line in read(os.path.join(SRC_S, 'modules.txt')).split('\n'):
        if line.startswith('#') or not line.strip():
            continue
        f = line.split()[3]
        (sh if f in shared else own).append(os.path.join(SRC_S, f.replace('/', os.sep)))
    return own, sh


def c_publics(path):
    """names of the non-static functions and variables a C file defines (gen_u.py's)"""
    toks = [t for t in ctok.tokenize(read(path)) if t[0] not in ('ws', 'nl', 'comment', 'pp')]
    names, depth, stmt = [], 0, []
    kw = {'int16', 'uint16', 'int32', 'uint32', 'char', 'unsigned', 'signed', 'int', 'long', 'short',
          'void', 'far', 'near', 'huge', 'struct', 'union', 'const', 'register', 'interrupt', 'pascal',
          'cdecl'}
    for k, t, *_ in toks:
        if t == '{':
            if depth == 0 and stmt and stmt[-1] == ')':
                i = stmt.index('(')
                # a function returning a function pointer has '(' '*' first: skip to the name
                if stmt[i + 1:i + 2] == ['*'] or stmt[i + 1:i + 3] == ['far', '*']:
                    j = stmt.index('*', i) + 1
                    name = stmt[j]
                else:
                    name = stmt[i - 1]
                if 'static' not in stmt[:i]:
                    names.append(name)
                stmt = []
            depth += 1
            continue
        if t == '}':
            depth -= 1
            continue
        if depth:
            continue
        if t == ';':
            if stmt and stmt[0] not in ('extern', 'typedef', 'static') and not (
                    stmt[0] in ('struct', 'union', 'enum') and len(stmt) <= 2):
                body = re.sub(r'=.*', '', ' '.join(stmt))
                if '(' not in body or re.search(r'\(\s*(far\s+)?\*', body):
                    for n, decl in enumerate(body.split(',')):
                        m = [x for x in re.findall(r'[A-Za-z_]\w*', decl) if x not in kw]
                        if stmt[0] in ('struct', 'union') and n == 0:
                            m = m[1:]
                        if m:
                            names.append(m[0])
            stmt = []
            continue
        stmt.append(t)
    return names


def asm_publics(path):
    names = []
    for line in read(path).split('\n'):
        m = re.match(r'\s*PUBLIC\s+(.*)', line.split(';')[0], re.I)
        if m:
            names += [x.strip() for x in m.group(1).split(',') if x.strip()]
    return [n[1:] if n.startswith('_') else n for n in names]


def idents(path):
    return set(re.findall(r'[A-Za-z_]\w*', re.sub(r'/\*.*?\*/', ' ', read(path), flags=re.S)))


def parse_bss():
    """[(name, DOS offset in _BSS, DOS size)] in order, and _BSS's size"""
    txt = read(os.path.join(SRC_S, 'BSS.ASM'))
    items = re.findall(r'ORG\s+([0-9A-Fa-f]+)h\s*\n\s*PUBLIC\s+(\w+)', txt)
    end = int(re.findall(r'ORG\s+([0-9A-Fa-f]+)h', txt)[-1], 16)
    out = []
    for k, (org, name) in enumerate(items):
        off = int(org, 16)
        nxt = int(items[k + 1][0], 16) if k + 1 < len(items) else end
        out.append((name.lstrip('_'), off, nxt - off))
    return out, end


def public_names():
    own, shared = modules()
    keep = {'main'}                   # renamed by sport.h (compat.h makes GAME's game_main)
    for p in shared:
        keep |= idents(p)
    names = set()
    for p in own:
        if p.lower().endswith('.c'):
            names.update(c_publics(p))
        else:
            names.update(asm_publics(p))
    bss, _ = parse_bss()
    names.update(n for n, _, _ in bss)
    return {n: 'S_' + n for n in sorted(names - keep)}, own, keep


def gen_rename(names):
    out = ['/* Generated by port/tools/gen_savage.py: SAVAGE.EXE\'s public names, renamed so that they',
           ' * do not collide with GAME.EXE\'s in the port\'s executable (the library both link keeps its',
           ' * names). Do not edit. */',
           '#ifndef S_SRENAME_H', '#define S_SRENAME_H']
    out += ['#define %s %s' % (n, names[n]) for n in sorted(names)]
    out += ['#endif', '']
    open(os.path.join(OUT, 'srename.h'), 'w', newline='\n').write('\n'.join(out))


def module_decls(path, want):
    """{name: (incomplete array?, declaration)} of the file-scope externs of path"""
    s = re.sub(r'/\*.*?\*/', lambda m: ' ' * len(m.group(0)), read(path), flags=re.S)
    found = {}
    for line in s.split('\n'):
        if not re.match(r'\s*extern\b', line):
            continue
        for n in re.findall(r'[A-Za-z_]\w*', line):
            if n in want and n not in found:
                found[n] = (bool(re.search(r'\b%s\s*\[\s*\]' % n, line)), re.sub(r'\s+', ' ', line.strip()))
    return found


def compiler(bits):
    """gen_bss.py's compilers(): GEN_CC64/GEN_CC32, else on Windows MSYS2's MINGW64 and MINGW32 gcc
    (U6_MSYS2 or C:\\msys64), else gcc -m64 and -m32 (which needs gcc-multilib)"""
    env = os.environ.get('GEN_CC' + bits)
    if env:
        return env.split()
    if os.name == 'nt':
        m = os.environ.get('U6_MSYS2', r'C:\msys64')
        return [os.path.join(m, 'mingw%s' % bits, 'bin', 'gcc.exe')]
    return ['gcc', '-m' + bits]


def probe(path, decls, bits):
    with tempfile.TemporaryDirectory() as tmp:
        c = os.path.join(tmp, 'probe.c')
        lines = ['#include "%s"' % path.replace('\\', '/')]
        for n, (inc, _) in sorted(decls.items()):
            lines.append('int rpbss_%s = sizeof(%s);' % (n, '(%s)[0]' % n if inc else n))
        open(c, 'w', newline='\n').write('\n'.join(lines) + '\n')
        s = os.path.join(tmp, 'probe.s')
        inc = [os.path.join(ROOT, d) for d in ('port/savage', 'SRC_S', 'port/include', 'runtime/include',
                                               'exhume/runtime/include', 'runtime/sys')]
        cc = compiler(bits)
        cmd = cc + ['-x', 'c', '-std=gnu89', '-fsigned-char', '-w', '-S',
                    '-include', os.path.join(OUT, 'sport.h')]
        for d in inc:
            cmd += ['-I', d]
        cmd += [c, '-o', s]
        env = dict(os.environ)
        if os.name == 'nt':                    # the compiler's own DLLs
            env['PATH'] = os.path.dirname(cc[0]) + os.pathsep + env.get('PATH', '')
        r = subprocess.run(cmd, capture_output=True, text=True, env=env)
        if r.returncode:
            sys.exit('gen_savage: the probe of %s failed:\n%s' % (path, r.stderr[-2000:]))
        asm = read(s)
    return {m.group(1): int(m.group(2)) for m in
            re.finditer(r'^_?rpbss_(\w+):\s*\n(?:\s*\.\w+[^\n]*\n)*?\s*\.long\s+(\d+)', asm, re.M)}


def gen_bss(renamed, own):
    objs, end = parse_bss()
    mine = [o for o in objs if o[0] in renamed]
    want = {n for n, _, _ in mine}
    info = {}
    for path in [p for p in own if p.lower().endswith('.c')]:
        d = {n: v for n, v in module_decls(path, want).items() if n not in info}
        if not d:
            continue
        s64, s32 = probe(path, d, '64'), probe(path, d, '32')
        for n, (inc, line) in d.items():
            n2 = renamed[n]
            if n2 not in s64 and n in s64:
                n2 = n
            if n2 not in s64 or n2 not in s32:
                sys.exit('gen_savage: no size for %s in the probe of %s' % (n, path))
            info[n] = (inc, s64[n2], s32[n2], line, os.path.basename(path))
    body, host, warn = [], 0, []
    for n, off, gap in objs:
        if n not in want:
            body.append('/* DS:%04X %s, %d bytes: the shared library\'s (GAME\'s port defines it) */' % (
                DS_BSS + off, n, gap))
            continue
        if n in info:
            inc, s64, s32, line, mod = info[n]
            if inc:
                cnt, rem = divmod(gap, s32)
                size = cnt * s64 + rem
                what = '%d x %d bytes (DOS %d x %d), %s: %s' % (cnt, s64, cnt, s32, mod, line)
            elif s64 == s32:
                size = gap
                what = '%s: %s' % (mod, line)
            elif s32 <= gap:
                size = s64 + gap - s32
                what = 'DOS %d of %d, %s: %s' % (s32, gap, mod, line)
            else:
                size = s64
                warn.append('%s: declared %d bytes in DOS, %d before the next global' % (n, s32, gap))
                what = 'DOS %d, declared %d!, %s: %s' % (gap, s32, mod, line)
        else:
            size = gap
            what = 'declared by no C module'
        body.append('AT(%s, %d) /* DS:%04X, %d bytes (DOS %d): %s */' % (
            renamed[n], host, DS_BSS + off, size, gap, what.replace('*/', '* /')))
        host = (host + size + 7) & ~7 if size != gap else host + size
    out = ['/* Generated by port/tools/gen_savage.py from SRC_S/BSS.ASM: do not edit.',
           ' * replaces BSS.ASM: SAVAGE.EXE\'s own uninitialised globals, in DOS\'s order, in one block, so',
           ' * that its reads and writes past one global into the next land as in DOS. */',
           '#include <stdint.h>', '',
           '#define SBSS_SIZE %d' % ((host + 15) & ~15),
           '#if defined(__APPLE__)',
           '#define BSS_SECTION __attribute__((section("__DATA,__data")))',
           '#define SYM(n) "_" #n', '#else', '#define BSS_SECTION', '#define SYM(n) #n', '#endif',
           '__attribute__((aligned(16))) BSS_SECTION uint8_t s_bss[SBSS_SIZE];',
           'const unsigned s_bss_size = SBSS_SIZE;', '',
           '#define AT(n, off) __asm__(".globl " SYM(n) "\\n.set " SYM(n) ", " SYM(s_bss) " + " #off);', '']
    out += body + ['']
    open(os.path.join(OUT, 'sbss.c'), 'w', newline='\n').write('\n'.join(out))
    return len(mine), len(objs), host, warn


def main():
    os.makedirs(OUT, exist_ok=True)
    renamed, own, keep = public_names()
    gen_rename(renamed)
    n, total, size, warn = gen_bss(renamed, own)
    print('srename.h: %d names; sbss.c: %d of BSS.ASM\'s %d globals (the rest shared), %d bytes' % (
        len(renamed), n, total, size))
    for w in warn:
        print('warning: ' + w)


if __name__ == '__main__':
    main()
