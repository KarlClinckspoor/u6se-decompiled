#!/usr/bin/env python3
"""What the sessions run of the port, and what they never reach: docs/COVERAGE.md. A session proves
the port equal to DOS only in the code it runs, so the functions listed here are unproved, and the
list is where to record new sessions from. Martian Dreams' tools/md/coverage.py is the model; it
reads gcov's counters, since the project's sessions run through rp.py.

    python3 tools/se/coverage.py [--out FILE] [--no-run]
        builds the port with counters (rp.py's linux-cov), clears them, replays every session with
        rp.py verify (four groups at once) and writes the page. A failed check stops it: counters
        of a run that is not DOS's say nothing.
    --no-run
        only the page, from the counters already there (build/port-linux-cov): those of the last
        run, and of whatever else was run with that build since, such as a recording of play:
        build/port-linux-cov/se --data ... --home ... --hidden --dos-replay RECORD.OUT

Linux only: gcc and gcov of the same version.
"""
import argparse, collections, glob, gzip, json, os, subprocess, sys, tempfile, tomllib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BUILD = os.path.join(ROOT, 'build', 'port-linux-cov')
RP = os.path.join(ROOT, 'tools', 'se', 'rp.py')
# the page's parts, by the folder a source is in; what is in none of them (the emulated sound
# chip, Exhume's record and replay code) is left out
PARTS = (('SRC/', "GAME.EXE's sources"), ('SRC_S/', "SAVAGE.EXE's sources"),
         ('port/', "the port's own C"), ('runtime/', 'the shared runtime'))
SKIP = ('runtime/third_party/', 'runtime/vendor/')


def groups():
    """the sessions in groups to run at once. rp.py makes a setup's stage again for each session
    that starts from it, so the sessions of one setup stay in one group"""
    sessions = tomllib.load(open(os.path.join(ROOT, 'tests', 'replay', 'sessions.toml'), 'rb'))
    by = collections.defaultdict(list)
    for name, s in sessions.items():
        by[s.get('setup', '')].append(name)
    out = [[] for _ in range(4)]
    for g in sorted(by.values(), key=len, reverse=True):
        min(out, key=len).extend(g)
    return [g for g in out if g]


def replay():
    """every check of rp.py verify in the build with counters"""
    exe = subprocess.run([sys.executable, RP, 'port-build', '--variant', 'linux-cov'],
                         capture_output=True, text=True)
    if exe.returncode:
        sys.exit(exe.stdout + exe.stderr)
    for f in glob.glob(os.path.join(BUILD, '**', '*.gcda'), recursive=True):
        os.remove(f)
    env = dict(os.environ, SE_PORT=os.path.join(BUILD, 'se'))
    out = os.path.join(ROOT, 'build', 'coverage')
    runs = [[RP, 'verify', os.path.join(out, str(i)), '--variant', 'linux-cov', '--only', *g]
            for i, g in enumerate(groups())]
    runs += [[RP, c, os.path.join(out, c), '--variant', 'linux-cov'] for c in ('port-chargen', 'port-switch')]
    os.makedirs(out, exist_ok=True)
    ps = []
    for i, r in enumerate(runs):
        log = open(os.path.join(out, 'run%d.log' % i), 'w')
        ps.append((subprocess.Popen([sys.executable] + r, env=env, stdout=log, stderr=log), log.name))
    failed = [name for p, name in ps if p.wait()]
    if failed:
        sys.exit('coverage: a check failed, no page written: ' + ' '.join(failed))


def counters():
    """{source: ({line: count}, {(function, first line): count})}, from gcov's JSON"""
    lines = collections.defaultdict(lambda: collections.defaultdict(int))
    funcs = collections.defaultdict(lambda: collections.defaultdict(int))
    notes = sorted(glob.glob(os.path.join(BUILD, '**', '*.gcno'), recursive=True))
    if not notes:
        sys.exit('coverage: no build with counters in %s' % BUILD)
    with tempfile.TemporaryDirectory() as tmp:
        for i in range(0, len(notes), 40):
            r = subprocess.run(['gcov', '--json-format', '--hash-filenames', *notes[i:i + 40]],
                               cwd=tmp, capture_output=True, text=True)
            if r.returncode:
                sys.exit('coverage: gcov failed:\n' + r.stderr[-2000:])
        for f in glob.glob(os.path.join(tmp, '*.gcov.json.gz')):
            d = json.load(gzip.open(f))
            for s in d['files']:
                p = os.path.join(d['current_working_directory'], s['file'])
                p = os.path.relpath(os.path.realpath(p), ROOT).replace(os.sep, '/')
                if p.startswith(SKIP) or not p.startswith(tuple(k for k, _ in PARTS)):
                    continue
                for n in s['lines']:
                    lines[p][n['line_number']] += n['count']
                for n in s['functions']:
                    funcs[p][n['name'], n['start_line']] += n['execution_count']
    return lines, funcs


def pct(a, b):
    return '%d of %d (%d%%)' % (a, b, 100 * a // b) if b else '-'


def page(lines, funcs):
    o = ['# What the sessions reach', '',
         'Written by `python3 tools/se/coverage.py`: the port replaying every session of',
         '`tests/replay/sessions.toml`, with the fixes off, with its own and with all. The sessions prove',
         'the port equal to DOS only in the code they run. A function listed under "Never run" is unproved.', '',
         '| Part | Functions run | Lines run |', '|---|---|---|']
    ran = lambda d: sum(1 for c in d.values() if c)
    for key, title in PARTS:
        fs = [f for f in lines if f.startswith(key)]
        o.append('| %s (`%s`) | %s | %s |' % (
            title, key, pct(sum(ran(funcs[f]) for f in fs), sum(len(funcs[f]) for f in fs)),
            pct(sum(ran(lines[f]) for f in fs), sum(len(lines[f]) for f in fs))))
    for key, title in PARTS:
        fs = sorted((f for f in lines if f.startswith(key)), key=str.lower)
        o += ['', '## ' + title[0].upper() + title[1:], '', '| File | Functions run | Lines run |', '|---|---|---|']
        o += ['| `%s` | %s | %s |' % (f, pct(ran(funcs[f]), len(funcs[f])), pct(ran(lines[f]), len(lines[f])))
              for f in fs]
        o += ['', '### Never run', '']
        for f in fs:
            never = [n for (n, _), c in sorted(funcs[f].items(), key=lambda x: x[0][1]) if not c]
            if never:
                o.append('- `%s`: %s' % (f, ', '.join('`%s`' % n for n in never)))
    return '\n'.join(o) + '\n'


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--out', default=os.path.join(ROOT, 'docs', 'COVERAGE.md'))
    ap.add_argument('--no-run', action='store_true')
    a = ap.parse_args()
    if not a.no_run:
        replay()
    text = page(*counters())
    with open(a.out, 'w', newline='\n') as f:
        f.write(text)
    print('coverage: ' + a.out)
    print('\n'.join(text.split('\n')[6:12]))


if __name__ == '__main__':
    main()
