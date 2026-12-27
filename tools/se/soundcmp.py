#!/usr/bin/env python3
"""The game's sound in DOS and in the port, compared (Ultima VI's tools/soundcmp.py is the model; the
same file serves Savage Empire, tools/se, and Martian Dreams, tools/md).

    python3 soundcmp.py run     OUT NAME [--cycles N] [--timeout S]   DOS, then the port
    python3 soundcmp.py dos     OUT NAME ...                          DOS only
    python3 soundcmp.py port    OUT NAME ...                          the port only, after dos
    python3 soundcmp.py effects OUT [--again OUT2]                    each effect of the session sfx
    python3 soundcmp.py play    OUT NAME...                           sessions of play, against sfx's effects

NAME: a session of tests/replay/sessions.toml with a recording there, or one of EXTRA below (sfx: every
effect, one after another, without music). OUT: a folder for the captures, under build/ (git-ignored;
a session takes 20 to 200 MB). OUT/NAME/dos gets dos.wav, the sound, and dos.dro, the AdLib's registers
(DOSBox-X's DX-CAPTURE /A /O); OUT/NAME/port gets port.pcm (the port's --video, without the pictures)
and port.trace (STRAX_TRACE). rp.py does the staging and compares the game's state: the sounds are
worth comparing only if both played the same game. DOS runs in real time: rp.py's own runs are silent
and faster, which would mute the capture and stretch the sound.

What the figures say:
  registers  each note's timbre and pitch as the chip had them at its key on, and the pitches after it
  wave       for each 30 ms of DOS's sound the correlation with the port's at the best place within
             22 ms of the note's start; the median. 1 is the same waveform
  wrong      the same against another sound: what the measure gives to what is not alike
  --again    an OUT2 where sfx was recorded in DOS a second time ("soundcmp.py dos OUT2 sfx"): how like
             itself DOS is. Several effects are noise (strong feedback in the chip) and repeat at about
             0.1; an effect also sounds with what is left of the one before, and the port's replay
             leaves longer gaps
  level      the port's loudness over DOSBox-X's: a constant 1.65

`run`, `dos` and `port` need DOSBox-X and the game; `effects` and `play` numpy and scipy."""
import argparse, difflib, os, re, shutil, struct, subprocess, sys, time, wave
sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
GAME = os.path.basename(HERE)                   # se or md
sys.path.insert(0, HERE)
import rp  # noqa: E402

RATE = 44100
TICK = 19886 / 1193182.0                        # the music's timer, 60 Hz
OPENING = 'space space space space t:weatherproof enter space space space space t:bye enter space '


def sfx_keys(n, enter):
    """the debug key Alt+233 ("SFX number: ") for effects 0..n-1, the polls between them enough for
    each to end in DOS"""
    return ' '.join('altnum+233/300 %d/6 %d/6%s' % (i // 10, i % 10, ' enter/6' if enter else '') for i in range(n))


EXTRA = {
    # nomusic: a MUSIC.LZC of zeros, which Savage Empire takes for "no music possible", the effects on
    'se': {'sfx': dict(setup='debug', nomusic=True, keys=OPENING + sfx_keys(34, False) + ' space/120')},
    # ctrl+a: the music off. organ: the pipe organ (0xa5) and its seat (0x199), Bach timed by TimerDelay
    'md': {'sfx': dict(setup='npc 1 talkflags |0x40',
                       keys='space space space space ctrl+a ' + sfx_keys(56, True) + ' space/120'),
           'organ': dict(setup='place 0x199 417 627 0; place 0xa5 418 627 0',
                         keys='space space space space u up enter/100 space space/200 space/200')},
}[GAME]


# ---- the runs ----

def conf_set(conf, sec, kv):
    """conf with kv in [sec]"""
    out, on = [], False
    for line in conf.splitlines():
        m = re.match(r'\s*\[(.+?)\]', line)
        if m:
            on = m.group(1).lower() == sec
        elif on and line.split('=')[0].strip().lower() in kv:
            continue
        out.append(line)
        if m and on:
            out += ['%s=%s' % x for x in kv.items()]
    if not re.search(r'(?mi)^\s*\[%s\]' % re.escape(sec), conf):
        out += ['[%s]' % sec] + ['%s=%s' % x for x in kv.items()]
    return '\n'.join(out) + '\n'


def no_music(work):
    """the game folder with a MUSIC.LZC of zeros"""
    d = os.path.join(work, 'data-nomusic')
    if not os.path.exists(d):
        shutil.copytree(rp.gamedata(), d)
        p = os.path.join(d, next(n for n in os.listdir(d) if n.upper() == 'MUSIC.LZC'))
        size = os.path.getsize(p)
        os.chmod(p, 0o644)
        with open(p, 'wb') as f:
            f.write(bytes(size))
    return d


def capture(work, cycles, got):
    """a run_dosbox for rp.py: in real time, an AdLib emulated by Nuked, as the port's, under
    DX-CAPTURE; the captures' paths go to got, by extension"""
    def run_dosbox(g, bat, timeout):
        tmp = os.path.dirname(g)
        cap = os.path.join(tmp, 'cap')
        os.makedirs(cap)
        # DX-CAPTURE is the shell's own command: the environment stays as rp.py sets it (its size decides
        # the near heap's: another PATH makes Martian Dreams crash)
        bat = ['DX-CAPTURE /A /O ' + b if b.startswith('GAME.EXE') else b for b in bat]
        with open(os.path.join(g, 'RUN.BAT'), 'w', newline='') as f:
            f.write('\r\n'.join(bat + ['']))
        with open(os.path.join(rp.ROOT, rp.cfg()['dosbox_conf']), encoding='latin-1') as f:
            conf = f.read()
        for sec, kv in (('dosbox', {'captures': cap}), ('cpu', {'cycles': 'fixed %d' % cycles, 'turbo': 'false'}),
                        ('mixer', {'nosound': 'false', 'rate': str(RATE)}),
                        ('sblaster', {'oplmode': 'opl2', 'oplemu': 'nuked', 'oplrate': str(RATE)})):
            conf = conf_set(conf, sec, kv)
        cf = os.path.join(tmp, 'run.conf')
        with open(cf, 'w') as f:
            f.write(conf)
        args = [rp.dosbox_x(), '-defaultconf', '-conf', cf, '-fastlaunch', '-nogui', '-nomenu']
        for c in ('mount c "%s"' % g, 'c:', 'call RUN.BAT', 'exit'):
            args += ['-c', c]
        t0 = time.time()
        try:                                    # its log is dropped: a crash fills gigabytes with it
            subprocess.run(args, cwd=g, env=dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy'),
                           stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                           timeout=timeout)
            secs = time.time() - t0
        except subprocess.TimeoutExpired:
            secs = None
        for f in os.listdir(cap):
            ext = f.rsplit('.', 1)[-1].lower()
            got[ext] = os.path.join(work, 'capture-%d.%s' % (os.getpid(), ext))
            shutil.move(os.path.join(cap, f), got[ext])
        return secs
    return run_dosbox


def run(cmd, work, name, cycles, timeout):
    d, p = os.path.join(work, name, 'dos'), os.path.join(work, name, 'port')
    extra = EXTRA.get(name)
    s = extra or rp.session(name)
    if s.get('nomusic'):
        data = no_music(work)
        rp.gamedata = lambda: data
    stage, args = rp.stage_for(s.get('setup', '')), s.get('args', '')
    rec = os.path.join(d, 'RECORD.OUT')
    if cmd != 'port':
        got, tmp = {}, os.path.join(work, 'tmp')
        os.makedirs(tmp, exist_ok=True)
        rp.tmp_base = lambda: tmp
        rp.run_dosbox = capture(work, cycles, got)
        if extra:
            r = rp.record(d, s['keys'], s.get('feed', 40), timeout, stage, args)
        else:
            r = rp.replay(rp.session_rec(name), d, timeout, stage, args)
            shutil.copy(rp.session_rec(name), rec)
        for ext, f in got.items():
            shutil.move(f, os.path.join(d, 'dos.' + ext))
        if r or not {'wav', 'dro'} <= set(got):
            print('%s: DOS FAILED (captures: %s)' % (name, ' '.join(got) or 'none'))
            return 1
    if cmd == 'dos':
        return 0
    os.makedirs(p, exist_ok=True)
    # an "ffmpeg" that takes the pictures and refuses to join them with the sound, which then stays
    ff = os.path.join(work, 'no-ffmpeg.sh')
    with open(ff, 'w') as f:
        f.write('#!/bin/sh\ncase "$*" in *rawvideo*) exec cat >/dev/null;; esac\nexit 1\n')
    os.chmod(ff, 0o755)
    os.environ[GAME.upper() + '_FFMPEG'] = ff
    os.environ[GAME.upper() + '_STRAX_TRACE'] = os.path.join(p, 'port.trace')
    rp.PORT_VIDEO = os.path.join(p, 'replay.mp4')
    r = rp.port_replay(rec, p, timeout, stage, args)
    pcm = rp.PORT_VIDEO + '.audio.pcm'
    if r or not os.path.exists(pcm):
        print('%s: the port FAILED (%d)' % (name, r))
        return 1
    os.replace(pcm, os.path.join(p, 'port.pcm'))
    r = rp.exhume('compare', d, p)
    for f in ('home', 'SAVEGAME'):
        shutil.rmtree(os.path.join(p, f), ignore_errors=True)
    print('%s: the game state %s' % (name, 'DIFFERS' if r else 'identical'))
    return 1 if r else 0


# ---- the captures ----

def dro(path):
    """[(seconds, register, value)] of DOSBox-X's capture, which begins at the first note"""
    with open(path, 'rb') as f:
        b = f.read()
    if b[:8] != b'DBRAWOPL':
        sys.exit('soundcmp: %s is not a DRO file' % path)
    pairs = struct.unpack_from('<I', b, 12)[0]
    short, long_, n = b[23], b[24], b[25]
    regs, t, out = b[26:26 + n], 0, []
    for i in range(pairs):
        c, v = b[26 + n + 2 * i], b[27 + n + 2 * i]
        if c == short:
            t += v + 1
        elif c == long_:
            t += (v + 1) << 8
        elif c < 128:
            out.append((t / 1000, regs[c], v))
    return out


def trace(path):
    """the same of a STRAX_TRACE: a write's time is the timer routine's calls before it, and its place
    after the last"""
    n, out = 0, []
    with open(path) as fh:
        for line in fh:
            f = line.split()
            if f[0] == 'W':
                out.append(((n + int(f[3], 16) / 65536) * TICK, int(f[1], 16), int(f[2], 16)))
            elif f[1] == 'timer':
                n += 1
    return out


OPS = (0, 1, 2, 8, 9, 10, 16, 17, 18)


class Note:
    """a key on: when, its registers and pitch then, and the pitches it goes through"""
    def __init__(self, t, regs, pitch):
        self.t, self.key, self.pitches, self.on = t, (regs, pitch), [], True


def notes(events):
    r, out, cur = [0] * 256, [], {}
    for t, a, v in events:
        old, r[a] = r[a], v
        if old == v:                            # DOSBox-X's capture leaves these out
            continue
        c = a & 15
        if 0xA0 <= a <= 0xB8 and c < 9:
            pitch = r[0xA0 + c] | (r[0xB0 + c] & 31) << 8
            if a >= 0xB0 and v & 0x20 and not old & 0x20:
                o = OPS[c]
                regs = tuple(r[x + o + k] for x in (0x20, 0x40, 0x60, 0x80, 0xE0) for k in (0, 3)) + (r[0xC0 + c],)
                cur[c] = Note(t, regs, pitch)
                out.append(cur[c])
            elif c in cur:
                if a >= 0xB0 and not v & 0x20:
                    cur[c].on = False
                if cur[c].on:
                    cur[c].pitches.append(pitch)
        elif a == 0xBD and v & 31 & ~old:
            out.append(Note(t, ('drum', v & 31 & ~old), 0))
    return out


def wav(path):
    import numpy as np
    with wave.open(path) as w:
        a = np.frombuffer(w.readframes(w.getnframes()), '<i2').astype(float).reshape(-1, w.getnchannels()).mean(1)
    return a


def load_dos(d):
    """the notes, the sound, and when in it the registers' capture begins: its first sound"""
    import numpy as np
    n, x = notes(dro(os.path.join(d, 'dos', 'dos.dro'))), wav(os.path.join(d, 'dos', 'dos.wav'))
    return n, x, float(np.argmax(np.abs(x - np.median(x)) > 30)) / RATE - n[0].t


def load_port(d):
    """the same of the port: its sound begins with the timer's first call, which trace counts as 1"""
    import numpy as np
    y = np.fromfile(os.path.join(d, 'port', 'port.pcm'), '<i2').astype(float)
    return notes(trace(os.path.join(d, 'port', 'port.trace'))), y, -TICK


# ---- the comparisons ----

def like(x, y, tx, ty, secs, back=22):
    """the correlations of x's sound from tx on with y's from ty on, 30 ms at a time"""
    import numpy as np
    n, s, out = 30 * RATE // 1000, back * RATE // 1000, []
    i0, i1 = max(0, int(tx * RATE)), min(int((tx + secs) * RATE), len(x))
    floor = max(20, .02 * np.abs(x[i0:i1]).max(initial=0))
    for i in range(i0, i1 - n, n):
        a = x[i:i + n] - x[i:i + n].mean()
        j = i + int((ty - tx) * RATE)
        b = y[max(0, j - s):j + n + s]
        if a.std() < floor or len(b) < n:
            continue
        v = np.lib.stride_tricks.sliding_window_view(b, n)
        c = v @ a / np.sqrt(np.maximum((v * v).sum(1) - n * v.mean(1) ** 2, 1.0) * (a @ a))
        out.append(float(c.max()))
    return out


def median(v):
    import numpy as np
    return float(np.median(v)) if len(v) else float('nan')


def groups(ns):
    """the notes of each effect: those less than 0.35 s after the one before"""
    out = []
    for n in ns:
        if not out or n.t - out[-1][-1].t > .35:
            out.append([])
        out[-1].append(n)
    return out


def matches(a, b):
    """(i, j) of what is the same in a and b, in order"""
    return [(m.a + k, m.b + k) for m in difflib.SequenceMatcher(None, a, b, autojunk=False).get_matching_blocks()
            for k in range(m.size)]


def effect_groups(ns):
    """sfx's effects: in Martian Dreams the music plays until ctrl+a"""
    g = groups(ns)
    return g[-56:] if GAME == 'md' else g


def effects(work, again):
    import numpy as np
    d = os.path.join(work, 'sfx')
    a, x, ox = load_dos(d)
    sides = [('port', *load_port(d))]
    if again:
        sides.append(('DOS again', *load_dos(os.path.join(again, 'sfx'))))
    ga, key = effect_groups(a), lambda g: str([n.key for n in g])
    rows = {i: [] for i in range(len(ga))}
    bad = 0
    for side, b, y, oy in sides:
        gb = effect_groups(b)
        pairs = matches([key(g) for g in ga], [key(g) for g in gb])
        for i, j in pairs:
            p, q = ga[i], gb[j]
            t, u = p[0].t + ox, q[0].t + oy
            secs = min(ga[i + 1][0].t - p[0].t if i + 1 < len(ga) else 2, 2.5) - .05
            same = all(m.pitches[:k] == n.pitches[:k] for m, n in zip(p, q) for k in [min(len(m.pitches), len(n.pitches))])
            rms = lambda z, t: float(np.sqrt((z[int(t * RATE):int((t + secs) * RATE)] ** 2).mean()))
            rows[i].append('%s: pitches %s, wave %.3f (wrong %.2f), level x%.2f' % (
                side, 'same' if same else 'DIFFER', median(like(x, y, t, u, secs)),
                median(like(x, y, t, gb[(j + 7) % len(gb)][0].t + oy, secs)), rms(y, u) / max(rms(x, t), 1e-9)))
            bad += side == 'port' and not same
        # an effect that slides for as long as it lasts (Savage Empire's 26) has more steps in the longer run
        for i in set(rows) - {i for i, _ in pairs}:
            rows[i].append('%s: NOT the same notes (%d in DOS)' % (side, len(ga[i])))
            bad += side == 'port'
    for i, r in rows.items():
        print('effect group %2d, %2d notes | %s' % (i, len(ga[i]), ' | '.join(r)))
    print('%d of %d send the chip the same' % (len(ga) - bad, len(ga)))
    return 0


def play(work, names):
    known = {}
    for i, g in enumerate(effect_groups(load_dos(os.path.join(work, 'sfx'))[0])):
        for n in g:
            known.setdefault(n.key, i)
    bad = 0
    for name in names:
        d = os.path.join(work, name)
        (a, x, ox), (b, y, oy) = load_dos(d), load_port(d)
        ea, eb = ([known[n.key] for n in ns if n.key in known] for ns in (a, b))
        pairs = matches([n.key for n in a], [n.key for n in b])
        got, wrong, off = [], [], []
        for (i, j), (i2, j2) in list(zip(pairs, pairs[1:]))[::max(1, len(pairs) // 250)]:
            gap = a[i2].t - a[i].t
            if (i2, j2) != (i + 1, j + 1):
                continue
            off.append(abs(gap - (b[j2].t - b[j].t)) * 1000)
            if gap >= .05 and off[-1] < 4:
                got += like(x, y, a[i].t + ox, b[j].t + oy, min(gap, .4))
                wrong += like(x, y, a[i].t + ox, b[(j + 40) % len(b)].t + oy, min(gap, .4))
        print('%-16s notes DOS %d, port %d, the same %d; effect notes DOS %d, port %d, %s; between notes %.1f ms off; '
              'wave %.3f (%d%% over 0.9, wrong %.2f)' % (
                  name, len(a), len(b), len(pairs), len(ea), len(eb), 'the same in order' if ea == eb else 'DIFFERENT',
                  median(off), median(got), 100 * sum(v > .9 for v in got) / max(len(got), 1), median(wrong)))
        bad += ea != eb
    return 1 if bad else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('cmd', choices=['run', 'dos', 'port', 'effects', 'play'])
    ap.add_argument('out')
    ap.add_argument('names', nargs='*', metavar='NAME')
    ap.add_argument('--again', metavar='OUT2')
    ap.add_argument('--cycles', type=int, default=30000)
    ap.add_argument('--timeout', type=int, default=600)
    a = ap.parse_args()
    sys.stdout.reconfigure(line_buffering=True)
    work = os.path.abspath(a.out)
    if a.cmd == 'effects':
        return effects(work, a.again)
    if a.cmd == 'play':
        return play(work, a.names)
    if len(a.names) != 1:
        ap.error('%s takes one session (run several at once in their own processes)' % a.cmd)
    os.makedirs(os.path.join(work, a.names[0]), exist_ok=True)
    return run(a.cmd, work, a.names[0], a.cycles, a.timeout)


if __name__ == '__main__':
    sys.exit(main())
