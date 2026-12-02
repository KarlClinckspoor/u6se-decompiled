#!/usr/bin/env python3
"""Functions that can end without returning a value while a caller uses the value, in the code the
native port compiles.

    python tools/se/missing_returns.py [--all] [--build DIR]

Turbo C returns whatever AX holds when a function falls off its end, and the original's code
leans on it here and there: COMBAT_Missile (SRC/combat.c) had no return, Missiles' result stayed
in AX, and the AI read it. Compiled for the host, such a function returns garbage, and the port
goes another way than DOS (docs/REPLAY.md). gcc cannot list them: GAME.EXE's functions are
implicit int, most return nothing, and gcc gives no -Wreturn-type for implicit int.

  1. clang -Wreturn-type, with the port's own compile commands (a CMake configuration made with
     clang in --build, default ~/se-lint on the Linux side), lists the functions that can reach
     their end without a value, through the preprocessor as the port sees the code: lines under
     #ifndef __TURBOC__ count, #ifdef __TURBOC__ ones do not.
  2. Each one's calls are found in SRC/, SRC_S/ and port/ (#ifdef __TURBOC__ blocks skipped). A
     call whose value is used (assigned, tested, passed, returned, in an expression) is a
     finding. A call as a statement of its own, value dropped, is not. Where the function's name
     is taken without a call (a function pointer), it is reported too: its calls cannot be seen.
     port/game/dgroup_port.c's table, which only lists addresses for the dumps, is left out.

Prints the findings (exit 1 if any), then with --all the functions whose value nobody uses.
Each finding needs reading: a path clang counts may never run (a switch that covers every case,
a loop that never ends). A function that relies on AX is fixed with a port-only return under
#ifndef __TURBOC__, as COMBAT_Missile's. On Windows the script runs itself in WSL, where the port
is built (rp.py does the same), and needs clang, cmake and SDL2's headers there.
"""
import argparse, json, os, re, shlex, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import ctok  # noqa: E402

DIAG = re.compile(r'^(.*?):(\d+):(\d+): warning: non-void function does not return a value'
                  r'( in all control paths)? \[-Wreturn-type\]')
KEYWORDS = set('''auto break case char const continue default do double else enum extern float for
goto if int long register return short signed sizeof static struct switch typedef union unsigned
void volatile while far near huge pascal cdecl interrupt int16 uint16 int32 uint32 int8 uint8'''.split())
SKIP_USES = {'port/game/dgroup_port.c'}

# Findings read and found harmless: name -> why. They are listed with --all, not counted.
REVIEWED = {
    'AskQuestion': 'its switch covers every virtue a question gives (0-2)',
    'RaiseVirtue': 'its switch covers every virtue a question gives (0-2)',
    'CON_UpdateMousePointer': 'Mouse.onMove: the port calls it as a statement (runtime/wou/mouse.c)',
    'DISK_confirm': 'the driver\'s pfnDiskConfirm: port/gfx/mcga.c drops its value',
    'LoadFileGr': 'the driver\'s pfnLoadFile: port/gfx/mcga.c drops its value',
    'CritErrHandler': 'harderr\'s handler: the port never calls it (port/savage/srun.c)',
    'Quit': 'ctrlbrk\'s handler: the port never calls it (port/savage/srun.c)',
}


def wsl_path(p):
    p = os.path.abspath(p).replace('\\', '/')
    return '/mnt/' + p[0].lower() + p[2:] if len(p) > 1 and p[1] == ':' else p


def rel(p):
    r = os.path.relpath(os.path.realpath(p), ROOT).replace('\\', '/')
    return r


# ---- 1. clang's list ----

def compile_commands(build):
    build = os.path.expanduser(build)
    r = subprocess.run(['cmake', '-S', os.path.join(ROOT, 'port'), '-B', build, '-DCMAKE_C_COMPILER=clang',
                        '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON'],
                       capture_output=True, text=True)
    if r.returncode:
        sys.exit('missing_returns: cmake failed in %s:\n%s' % (build, (r.stdout + r.stderr)[-2000:]))
    return json.load(open(os.path.join(build, 'compile_commands.json')))


def syntax_command(entry):
    """the entry's command as a syntax check with -Wreturn-type the only warning"""
    args = entry.get('arguments') or shlex.split(entry['command'])
    out, skip = [], False
    for a in args:
        if skip:
            skip = False
            continue
        if a in ('-o', '-MF', '-MT', '-MQ'):
            skip = True
            continue
        if a in ('-c', '-w', '-MD', '-MMD') or a.startswith('-W'):
            continue
        out.append(a)
    return out + ['-fsyntax-only', '-Wno-everything', '-Wreturn-type']


def clang_findings(build):
    seen = {}
    for e in compile_commands(build):
        r = subprocess.run(syntax_command(e), cwd=e['directory'], capture_output=True, text=True,
                           errors='replace')
        for line in (r.stdout + r.stderr).splitlines():
            m = DIAG.match(line)
            if m:
                path = os.path.normpath(os.path.join(e['directory'], m.group(1)))
                key = (rel(path), int(m.group(2)))
                seen[key] = (path, int(m.group(2)), int(m.group(3)), bool(m.group(4)))
    return list(seen.values())


# ---- the sources, as the port's preprocessor would keep them ----

def eval_if(expr, defined):
    """an #if/#elif expression with defined(X) and the known macros; unknown names are 0"""
    expr = re.sub(r'/\*.*?\*/', ' ', expr)
    expr = re.sub(r'defined\s*\(\s*(\w+)\s*\)|defined\s+(\w+)',
                  lambda m: '1' if (m.group(1) or m.group(2)) in defined else '0', expr)
    expr = expr.replace('&&', ' and ').replace('||', ' or ')
    expr = re.sub(r'!(?!=)', ' not ', expr)
    expr = re.sub(r'\b0[xX]([0-9a-fA-F]+)[uUlL]*', lambda m: str(int(m.group(1), 16)), expr)
    expr = re.sub(r'\b(\d+)[uUlL]+\b', r'\1', expr)
    expr = re.sub(r'\b[A-Za-z_]\w*\b', lambda m: m.group() if m.group() in ('and', 'or', 'not') else '0', expr)
    try:
        return bool(eval(expr, {'__builtins__': {}}))
    except Exception:
        return True


def active_tokens(path):
    """the file's significant tokens with whether the port compiles them (#if blocks followed:
    __TURBOC__ undefined, the file's own #defines known, anything else undefined)"""
    src = open(path, encoding='latin-1').read()
    toks = ctok.tokenize(src)
    defined = set()
    stack = []               # (this branch active, some branch taken, parent active)
    active = True
    out = []
    for t in toks:
        if t[0] == 'pp':
            d = re.match(r'#\s*(\w+)\s*(.*)', t[1].replace('\\\n', ' '), re.S)
            if not d:
                continue
            word, rest = d.group(1), d.group(2).strip()
            name = (re.match(r'\w+', rest) or re.match('', '')).group()
            if word in ('if', 'ifdef', 'ifndef'):
                c = (name in defined if word == 'ifdef' else name not in defined if word == 'ifndef'
                     else eval_if(rest, defined))
                stack.append((active and c, c, active))
                active = active and c
            elif word == 'elif' and stack:
                _, taken, parent = stack[-1]
                c = not taken and eval_if(rest, defined)
                stack[-1] = (parent and c, taken or c, parent)
                active = parent and c
            elif word == 'else' and stack:
                _, taken, parent = stack[-1]
                stack[-1] = (parent and not taken, True, parent)
                active = parent and not taken
            elif word == 'endif' and stack:
                active = stack.pop()[2]
            elif active and word == 'define' and name:
                defined.add(name)
            elif active and word == 'undef':
                defined.discard(name)
            continue
        if t[0] in ('ws', 'nl', 'comment'):
            continue
        out.append((t[0], t[1], t[2], active))
    return src, out


def line_of(src, pos):
    return src.count('\n', 0, pos) + 1


def function_at(path, line, col):
    """the name of the function whose closing brace is at line:col"""
    src, toks = active_tokens(path)
    lines = src.split('\n')
    pos = sum(len(l) + 1 for l in lines[:line - 1]) + col - 1
    depth, start, boundary = 0, 0, 0
    for i, t in enumerate(toks):
        if t[1] == '{':
            if depth == 0:
                start = i
            depth += 1
        elif t[1] == '}':
            depth -= 1
            if depth == 0:
                if t[2] == pos:
                    for j in range(boundary, start):
                        if toks[j][0] == 'id' and toks[j][1] not in KEYWORDS and toks[j + 1][1] == '(':
                            return toks[j][1]
                    return None
                boundary = i + 1
        elif t[1] == ';' and depth == 0:
            boundary = i + 1
    return None


# ---- 2. the calls ----

def sources():
    for top in ('SRC', 'SRC_S', 'port'):
        for d, dirs, files in os.walk(os.path.join(ROOT, top)):
            dirs[:] = [x for x in dirs if x not in ('tests', 'keep')]
            for f in files:
                if f.lower().endswith('.c'):
                    yield os.path.join(d, f)


STATEMENT_BEFORE = {';', '{', '}', ')', 'else', ':', 'do'}


def matching_paren(toks, i):
    depth = 0
    for j in range(i, len(toks)):
        if toks[j][1] == '(':
            depth += 1
        elif toks[j][1] == ')':
            depth -= 1
            if depth == 0:
                return j
    return len(toks) - 1


def uses(names):
    """{name: {'used': [...], 'dropped': n, 'address': [...]}} over the port's sources"""
    res = {n: {'used': [], 'dropped': 0, 'address': []} for n in names}
    for path in sources():
        r = rel(path)
        src, toks = active_tokens(path)
        # the functions this file declares or defines (a name followed by "(" outside any body):
        # elsewhere a bare name is something else of the same name (a parameter, a variable)
        declared, depth = set(), 0
        for i, t in enumerate(toks):
            if t[1] == '{':
                depth += 1
            elif t[1] == '}':
                depth -= 1
            elif depth == 0 and t[0] == 'id' and t[1] in res and i + 1 < len(toks) and toks[i + 1][1] == '(':
                declared.add(t[1])
        depth = 0
        for i, t in enumerate(toks):
            if t[1] == '{':
                depth += 1
            elif t[1] == '}':
                depth -= 1
            if t[0] != 'id' or t[1] not in res or not t[3]:
                continue
            nxt = toks[i + 1][1] if i + 1 < len(toks) else ''
            prev = toks[i - 1][1] if i else ''
            where = '%s:%d' % (r, line_of(src, t[2]))
            if prev in ('.', '->') or (prev in KEYWORDS and prev not in ('return', 'else', 'do')):
                continue                                  # a member, or a declaration
            if nxt != '(':
                if t[1] in declared and r not in SKIP_USES and prev != '*' and (
                        depth > 0 or prev in ('(', ',', '=', '{', '&')):
                    res[t[1]]['address'].append(where)
                continue
            if depth == 0:
                continue                                  # a definition or a prototype
            if prev == '*' and toks[i - 2][1] in KEYWORDS:
                continue                                  # a declaration returning a pointer
            end = matching_paren(toks, i + 1)
            after = toks[end + 1][1] if end + 1 < len(toks) else ''
            # after a statement's end, or after a macro that is a statement without its ";"
            # (HideMouse, CUTSCENE_END: in C a name before a call is a macro or a type)
            statement = prev in STATEMENT_BEFORE or (toks[i - 1][0] == 'id' and prev not in KEYWORDS)
            if statement and after == ';':
                res[t[1]]['dropped'] += 1
            else:
                res[t[1]]['used'].append(where)
    return res


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--all', action='store_true', help='also list the functions whose value nobody uses')
    ap.add_argument('--build', default='~/se-lint', help='the clang configuration\'s folder (Linux side)')
    a = ap.parse_args()
    if os.name == 'nt':                                   # the port's toolchain is WSL's
        line = 'cd %s && python3 tools/se/missing_returns.py --build %s%s' % (
            shlex.quote(wsl_path(ROOT)), a.build, ' --all' if a.all else '')
        return subprocess.run(['wsl', '-e', 'bash', '-lc', line]).returncode
    found = clang_findings(a.build)
    funcs = {}
    for path, line, col, partial in found:
        name = function_at(path, line, col)
        funcs[name or '?%s:%d' % (rel(path), line)] = (rel(path), line, partial)
    calls = uses([n for n in funcs if not n.startswith('?')])
    bad, reviewed, quiet = [], [], []
    for n, (path, line, partial) in sorted(funcs.items()):
        c = calls.get(n, {'used': [], 'dropped': 0, 'address': []})
        if not (c['used'] or c['address']):
            quiet.append((n, path, line, partial, c))
        else:
            (reviewed if n in REVIEWED else bad).append((n, path, line, partial, c))
    print('missing_returns: %d functions can end without a value; %d have callers that use it, or '
          'are called through a pointer (and %d more, reviewed: --all)' % (len(funcs), len(bad), len(reviewed)))
    for n, path, line, partial, c in bad:
        print('\n%s (%s:%d): %s' % (n, path, line, 'not on every path' if partial else 'no return value at all'))
        for w in c['used']:
            print('    value used at %s' % w)
        for w in c['address']:
            print('    name taken at %s (calls through a pointer not followed)' % w)
        if c['dropped']:
            print('    and %d calls that drop the value' % c['dropped'])
    if a.all:
        print('\nReviewed (REVIEWED):')
        for n, path, line, partial, c in reviewed:
            print('    %s (%s:%d): %s' % (n, path, line, REVIEWED[n]))
        print('\nWith no caller using the value:')
        for n, path, line, partial, c in quiet:
            print('    %s (%s:%d)%s, %d calls' % (n, path, line, ', on some paths' if partial else '', c['dropped']))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
