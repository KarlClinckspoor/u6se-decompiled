"""Checks that need neither the toolchain nor the game, for hosted CI and the git hooks.

    python3 tools/repocheck.py [--root DIR] [--allow REGEX]... [--ban EXT]... [--history]

Exhume's tools/repocheck.py (github.com/abedegno/Exhume, MIT licence, notice below), as
Underworld Exhumed runs it on every push, with the additions first made for Ultima 8. The
settings are the [repocheck] table of exhume.toml at the root, which Exhume's own copy also
reads (it uses ban and allow and ignores the rest).

The repository checked is DIR (default: the git work tree of the current directory). Tracked
means committed or not ignored, so a new file is checked before it is added.

- Every tracked .py compiles, every .mjs and .js passes `node --check` (when node is on
  PATH) and every .sh passes `sh -n` (`bash -n` when its first line names bash).
- Every relative link in a tracked Markdown file names a file or directory in the repository,
  and its #anchor, when it has one into a Markdown file, names a heading there as GitHub makes
  them (#L12 line anchors are left alone; links inside code spans and code blocks are ignored;
  web links are not fetched).
- Nothing tracked is a binary of the kind a decompilation must never publish: no DOS
  executable, object, library, overlay or disk image by name (BANNED below, plus --ban and
  exhume.toml's ban, where the game's data formats are listed), and no file starting with an
  MZ header or an OMF record, whatever its name. --allow (and allow) exempts paths matching a
  regular expression from the binary checks.
- Additions: no file whose path matches one of exhume.toml's forbid (regular expressions,
  case-insensitive: the game's data files that have no extension, and anything exported from
  the game's data); no file whose SHA-256 is one of [repocheck.hashes] (a shipped executable,
  whatever it is called); and no file carrying one of the copyright notices in notices (the
  compilers' and SDKs' headers, libraries and banners). Paths matching skip (third-party code
  with its own rules) are not checked at all.
- --history runs the binary, forbid, hash and notice checks over every file in every commit
  reachable from any ref, so it also finds what the tree no longer has: a file deleted from
  the tree is still published until the history is rewritten. Paths the tree check reported
  are not repeated.
Exit status 0 when all pass. tools/hooks/ has a pre-commit hook (tree) and a pre-push hook
(tree and history) that run it; tools/install-hooks.sh turns them on.

Exhume's licence:
  MIT License. Copyright (c) 2026 abedegno. Permission is hereby granted, free of charge, to any
  person obtaining a copy of this software and associated documentation files (the
  "Software"), to deal in the Software without restriction, including without limitation the
  rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the
  Software, and to permit persons to whom the Software is furnished to do so, subject to the
  following conditions: The above copyright notice and this permission notice shall be included
  in all copies or substantial portions of the Software. THE SOFTWARE IS PROVIDED "AS IS",
  WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES
  OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
  ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE
  OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
"""
import hashlib, os, re, subprocess, sys, shutil

BANNED = ['EXE', 'COM', 'OBJ', 'LIB', 'OVL', 'OVR', 'IMG', 'IMA', 'ISO', 'ZIP', 'DSK', 'BIN', 'EXP', 'SYS', 'DLL']


def tracked(root):
    r = subprocess.run(['git', 'ls-files', '-z', '--cached', '--others', '--exclude-standard'],
                       cwd=root, capture_output=True, text=True, check=True)
    return [p for p in r.stdout.split('\0') if p and os.path.isfile(os.path.join(root, p))]


def check_code(root, files, problems):
    node = shutil.which('node')
    for p in files:
        full = os.path.join(root, p)
        if p.endswith('.py'):
            try: compile(open(full, 'rb').read(), p, 'exec')
            except SyntaxError as e: problems.append(f'{p}: line {e.lineno}: {e.msg}')
        elif p.endswith(('.mjs', '.js')) and node:
            r = subprocess.run([node, '--check', full], capture_output=True, text=True)
            if r.returncode: problems.append(f'{p}: node --check: {r.stderr.strip().splitlines()[-1:]}')
        elif p.endswith('.sh'):
            first = open(full, 'rb').readline()
            shell = 'bash' if re.match(rb'#!.*\bbash\b', first) else 'sh'
            r = subprocess.run([shell, '-n', full], capture_output=True, text=True)
            if r.returncode: problems.append(f'{p}: {shell} -n: {r.stderr.strip()}')


def md_anchors(full, cache={}):
    """The anchors GitHub gives a Markdown file's headings (lower case, punctuation dropped,
    spaces to hyphens, -1, -2 ... for repeats), and any <a name> or <a id>."""
    if full not in cache:
        found, seen, code = set(), {}, False
        for line in open(full, encoding='utf-8', errors='replace'):
            if line.lstrip().startswith('```'): code = not code
            if code: continue
            m = re.match(r'#{1,6}\s+(.*?)\s*#*\s*$', line)
            if m:
                h = re.sub(r'\]\([^)]*\)', '', re.sub(r'<[^>]+>', '', m.group(1))).lower()
                a = re.sub(r'[^\w\- ]', '', h).replace(' ', '-')
                n = seen.get(a, 0); seen[a] = n + 1
                found.add(a if n == 0 else f'{a}-{n}')
            found.update(re.findall(r'<a\s+(?:name|id)="([^"]+)"', line))
        cache[full] = found
    return cache[full]


def check_links(root, files, problems):
    for p in files:
        if not p.lower().endswith('.md'): continue
        text = open(os.path.join(root, p), encoding='utf-8', errors='replace').read()
        text = re.sub(r'(?ms)^\s*```.*?^\s*```', '', text)   # code blocks
        text = re.sub(r'`[^`\n]*`', '', text)                 # code spans
        for target in re.findall(r'\]\(([^)\s]+)(?:\s+"[^"]*")?\)', text):
            if re.match(r'[a-z][a-z0-9+.-]*:', target, re.I): continue
            path, _, anchor = target.partition('#')
            full = os.path.normpath(os.path.join(root, os.path.dirname(p), path)) if path else os.path.join(root, p)
            if not os.path.exists(full):
                problems.append(f'{p}: link to {target}, which does not exist')
            elif anchor and full.lower().endswith('.md') and not re.fullmatch(r'L\d+(-L\d+)?', anchor) \
                    and anchor.lower() not in md_anchors(full):
                problems.append(f'{p}: link to {target}, which has no such heading')


class Payload:
    """What no file may be: a banned type, an executable or object, a known file, or text with
    a toolchain's copyright notice."""

    def __init__(self, banned, allow, hashes, notices, forbid=()):
        self.rx = re.compile(r'\.(' + '|'.join(re.escape(e) for e in banned) + r')$', re.I)
        self.allow = allow
        self.forbid = [re.compile(f, re.I) for f in forbid]
        self.hashes = {h.lower(): name for name, h in hashes.items()}
        self.notices = [re.compile(n.encode()) for n in notices]

    def problem(self, p, data):
        if any(re.search(a, p) for a in self.allow): return None
        if self.rx.search(p):
            return 'a binary file type this repository must not hold'
        for f in self.forbid:
            if f.search(p):
                return 'a game file or export this repository must not hold (exhume.toml forbid)'
        if data[:2] == b'MZ' or data[:1] in (b'\x80', b'\x82'):    # MZ header, or an OMF THEADR/LHEADR
            return 'looks like a DOS executable or object file'
        name = self.hashes.get(hashlib.sha256(data).hexdigest())
        if name:
            return f'is {name}'
        for n in self.notices:
            m = n.search(data)
            if m:
                return f'carries the notice "{m.group(0).decode("latin-1")}"'
        return None


def check_payload(root, files, payload, problems):
    for p in files:
        why = payload.problem(p, open(os.path.join(root, p), 'rb').read())
        if why: problems.append(f'{p}: {why}')


def check_history(root, payload, skip, current, problems):
    """Every blob reachable from any ref, under the first path it was seen at. A path the tree
    check has already reported is not reported again."""
    reported = {x.split(': ', 1)[0] for x in problems}
    objs = subprocess.run(['git', 'rev-list', '--objects', '--all'], cwd=root, capture_output=True,
                          text=True, check=True).stdout.splitlines()
    paths = {}
    for line in objs:
        sha, _, p = line.partition(' ')
        if p and not any(re.search(s, p) for s in skip):
            paths.setdefault(sha, p)
    proc = subprocess.Popen(['git', 'cat-file', '--batch'], cwd=root, stdin=subprocess.PIPE,
                            stdout=subprocess.PIPE)
    seen = set()
    for sha, p in paths.items():
        proc.stdin.write(sha.encode() + b'\n'); proc.stdin.flush()
        _, kind, size = proc.stdout.readline().split()
        data = proc.stdout.read(int(size)); proc.stdout.read(1)
        if kind != b'blob': continue
        why = payload.problem(p, data)
        if why and p not in reported and (p, why) not in seen:
            seen.add((p, why))
            where = 'in the tree' if p in current else 'in history only'
            problems.append(f'{p} ({where}, blob {sha[:10]}): {why}')
    proc.stdin.close(); proc.wait()


def project_settings(root):
    """[repocheck] from an exhume.toml at the root, if there is one."""
    p = os.path.join(root, 'exhume.toml')
    if not os.path.exists(p): return {}
    import tomllib
    return tomllib.load(open(p, 'rb')).get('repocheck', {})


def main(argv):
    a = list(argv)
    def take(flag):
        out = []
        while flag in a:
            i = a.index(flag); out.append(a[i + 1]); del a[i:i + 2]
        return out
    roots = take('--root'); allow = take('--allow'); ban = take('--ban')
    history = '--history' in a
    if history: a.remove('--history')
    if a: print(__doc__); return 2
    root = roots[0] if roots else subprocess.run(['git', 'rev-parse', '--show-toplevel'], capture_output=True,
                                                 text=True, check=True).stdout.strip()
    s = project_settings(root)
    skip = s.get('skip', [])
    payload = Payload(BANNED + ban + s.get('ban', []), allow + s.get('allow', []),
                      s.get('hashes', {}), s.get('notices', []), s.get('forbid', []))
    problems = []
    files = [p for p in tracked(root) if not any(re.search(x, p) for x in skip)]
    check_code(root, files, problems)
    check_links(root, files, problems)
    check_payload(root, files, payload, problems)
    if history:
        check_history(root, payload, skip, set(files), problems)
    for x in problems: print('PROBLEM', x)
    what = 'tracked files and their history' if history else 'tracked files'
    print(f'{len(files)} {what}: ' + ('all checks pass' if not problems else f'{len(problems)} problems'))
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
