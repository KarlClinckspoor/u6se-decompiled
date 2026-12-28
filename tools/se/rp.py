#!/usr/bin/env python3
"""The replay DOS build's commands (docs/REPLAY.md; Ultima VI's tools/rp.py is the model).

    python3 tools/se/rp.py build [--force]            the replay DOS build (tools/se/rpbuild.py); fails if
                                                      DGROUP moved
    python3 tools/se/rp.py chargen [--force]          the character every session starts from: SAVAGE.EXE's
                                                      character creation run by [_chargen]'s keys (cached)
    python3 tools/se/rp.py record OUT [--session NAME | --keys "KEYS"] [--feed N] [--timeout S]
                                                      record a session in headless DOSBox-X from that
                                                      character; F9, the stop key, is sent after the keys
    python3 tools/se/rp.py replay REC OUT [--timeout S]   replay REC (a RECORD.OUT) in DOSBox-X
    python3 tools/se/rp.py check OUT [--session NAME | --keys "KEYS" | --rec REC]
                                                      record (or take REC), replay it twice, compare the
                                                      recording with the first replay, the two replays,
                                                      and their saved games
    python3 tools/se/rp.py port REC OUT               replay REC (a DOS recording) in the port and compare
                                                      it with the recording: dumps and saved game
    python3 tools/se/rp.py port-dgroup                regenerate the port's DGROUP table and masks
                                                      (port/tools/gen_dgroup.py) from a port build
    python3 tools/se/rp.py compare A B                two STATE.OUT files (or run directories), exhume.toml's
                                                      masks (Exhume's replay.py compare --same-build)
    python3 tools/se/rp.py show STATE [PNGDIR]        a dump's checkpoints, each one's screen as a PNG
    python3 tools/se/rp.py log REC                    what a recording holds

Every run copies your game folder ([replay] data: $SE_GAMEDATA or gamedata/SAVAGE) to a scratch
C:, puts the replay build there as GAME.EXE and the character's saved game over it, and runs
DOSBox-X headless on tests/replay/dosbox-x.conf with one batch: [replay] dos_env set in order,
then for a recording KEYFEED.COM loaded high (tools/se/keyfeed.py, mode bios: each key offered
after N of the game's own keyboard polls, and a fixed time of day, so a fixed seed) and GAME.EXE,
for a replay REPLAY.IN beside GAME.EXE and GAME.EXE alone. The program loads at the same segment
in both. The replay build records when there is no REPLAY.IN and replays when there is one
(Exhume's replay.c); it writes STATE.OUT either way.

compare, show and log are Exhume's tools/replay.py with --config exhume.toml.

Environment: SE_DOSBOX_X or EXHUME_DOSBOX_X (a DOSBox-X; else dosbox-x on PATH, tools/Dosbox-X,
or ../u6-decompiled/tools/Dosbox-X), SE_GAMEDATA. Needs Python 3.11+.
"""
import argparse, datetime, hashlib, json, os, re, shutil, struct, subprocess, sys, tempfile, time, tomllib, zlib
sys.dont_write_bytecode = True

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
EXHUME_TOOLS = os.path.join(ROOT, 'exhume', 'tools')
CONFIG = os.path.join(ROOT, 'exhume.toml')
SESSIONS = os.path.join(ROOT, 'tests', 'replay', 'sessions.toml')
WORK = os.path.join(ROOT, 'build', 'dos', 'replay')     # the replay build ([replay] work)
STAGE = os.path.join(ROOT, 'build', 'dos', 'stage')     # the character's saved game
sys.path.insert(0, HERE)
import keyfeed  # noqa: E402


def cfg():
    return tomllib.load(open(CONFIG, 'rb'))['replay']


def dosbox_x():
    for p in (os.environ.get('SE_DOSBOX_X'), os.environ.get('EXHUME_DOSBOX_X'), shutil.which('dosbox-x'),
              os.path.join(ROOT, 'tools', 'Dosbox-X', 'dosbox-x.exe'),
              os.path.join(os.path.dirname(ROOT), 'u6-decompiled', 'tools', 'Dosbox-X', 'dosbox-x.exe'),
              '/snap/bin/dosbox-x'):
        if p and os.path.exists(p):
            return os.path.abspath(p)
    sys.exit('rp: no DOSBox-X (set SE_DOSBOX_X)')


def gamedata():
    d = os.environ.get('SE_GAMEDATA') or os.path.join(ROOT, 'gamedata', 'SAVAGE')
    if not os.path.exists(os.path.join(d, 'GAME.EXE')):
        sys.exit('rp: no GAME.EXE in the game folder %s (set SE_GAMEDATA)' % d)
    return d


def tmp_base():
    """under the home folder off Windows, where a snap DOSBox-X can see it"""
    if os.name == 'nt':
        return None
    d = os.path.expanduser('~/tmp')
    os.makedirs(d, exist_ok=True)
    return d


def exhume(*args):
    """exhume/tools/replay.py --config exhume.toml ARGS, from the repository's root"""
    cmd = [sys.executable, os.path.join(EXHUME_TOOLS, 'replay.py'), '--config', CONFIG] + [str(a) for a in args]
    return subprocess.run(cmd, cwd=ROOT, env=dict(os.environ, PYTHONDONTWRITEBYTECODE='1')).returncode


def session(name, private=False):
    s = tomllib.load(open(SESSIONS, 'rb'))
    if name not in s or (name.startswith('_') and not private):
        sys.exit('rp: no session %s in %s (there are: %s)' % (name, SESSIONS, ' '.join(n for n in s if not n.startswith('_'))))
    return s[name]


def session_keys(s):
    """a session's key script: its `keys`, or its `keys_file` (tests/replay/FILE: a line GAP:AX for
    each key, GAP polls and the BIOS's AX in hex, and # notes)"""
    if 'keys_file' not in s:
        return s['keys']
    with open(os.path.join(os.path.dirname(SESSIONS), s['keys_file'])) as f:
        lines = [x.strip().split(':') for x in f if x.strip() and not x.startswith('#')]
    return ' '.join('x:%s/%s' % (ax, gap) for gap, ax in lines)


def sha1(path):
    return hashlib.sha1(open(path, 'rb').read()).hexdigest()


def build(force=False):
    args = [sys.executable, os.path.join(HERE, 'rpbuild.py'), '--out', WORK] + (['--force'] if force else [])
    return subprocess.run(args, cwd=ROOT).returncode


def run_dosbox(g, bat, timeout):
    """runs BAT (lines) in DOSBox-X, headless, on tests/replay/dosbox-x.conf, with g as C:; the
    seconds taken, or None on a timeout"""
    open(os.path.join(g, 'RUN.BAT'), 'w', newline='').write('\r\n'.join(bat + ['']))
    cf = os.path.join(os.path.dirname(g), 'run.conf')
    shutil.copy(os.path.join(ROOT, cfg()['dosbox_conf']), cf)
    args = [dosbox_x(), '-defaultconf', '-conf', cf, '-silent', '-fastlaunch', '-nogui', '-nomenu']
    args += os.environ.get('RP_DOSBOX_ARGS', '').split()
    for c in ('mount c "%s"' % g, 'c:', 'call RUN.BAT', 'exit'):
        args += ['-c', c]
    t0 = time.time()
    try:
        subprocess.run(args, cwd=g, env=dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy'),
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=timeout)
    except subprocess.TimeoutExpired:
        return None
    return time.time() - t0


def names_in(d):
    return {n.upper(): n for n in os.listdir(d)}


# GAME.EXE while SAVAGE.EXE makes the character (Ultima VI's rp.py STUB_EXE): an MZ header, then
# push cs; pop ds; mov ah,3Ch; xor cx,cx; mov dx,16h; int 21h; mov bx,ax; mov ah,3Eh; int 21h;
# mov ax,4C00h; int 21h; 'STUB.TXT',0
STUB_EXE = bytes.fromhex('4d5a3f000100000002002000ffff020000010000000000001c000000000000000e1fb43c31c9'
                         'ba1600cd2189c3b43ecd21b8004ccd21535455422e54585400')


def chargen(force=False):
    """the saved game every session starts from: SAVAGE.EXE's character creation (SAVAGE.EXE X: no
    title, no introduction), run in DOSBox-X from a fresh copy of the game with [_chargen]'s keys,
    typed by KEYFEED.COM in mode dos (Turbo C's kbhit and getch), with a fixed date and time. Its
    SAVEGAME/OBJLIST goes to build/dos/stage, cached by a sha1 over its inputs; fails if the
    script's objlist_sha1 is given and differs."""
    s = session('_chargen', private=True)
    d = [int(x) for x in s['date'].split('-')]
    dow = (datetime.date(*d).weekday() + 1) % 7                      # DOS: 0 is Sunday
    clock = tuple(int(x) for x in s['time'].split(':'))
    com = keyfeed.code(keyfeed.parse_keys(s['keys'], s.get('gap', 30)), (d[0], d[1], d[2], dow), clock)[1]
    data = gamedata()
    objlist = os.path.join(STAGE, 'SAVEGAME', 'OBJLIST')
    if not force and os.path.exists(objlist) and s.get('objlist_sha1') and sha1(objlist) == s['objlist_sha1']:
        return STAGE
    h = hashlib.sha1()
    for part in (com, open(os.path.join(data, 'SAVAGE.EXE'), 'rb').read(),
                 open(os.path.join(data, 'SAVEGAME', 'OBJLIST'), 'rb').read(),
                 open(os.path.join(ROOT, cfg()['dosbox_conf']), 'rb').read(), open(dosbox_x(), 'rb').read(64 << 10)):
        h.update(hashlib.sha1(part).digest())
    key = h.hexdigest()
    stamp = STAGE + '.sha1'
    if not force and os.path.exists(objlist) and os.path.exists(stamp) and open(stamp).read().strip() == key:
        return STAGE
    tmp = tempfile.mkdtemp(prefix='sechr-', dir=tmp_base())
    try:
        g = os.path.join(tmp, 'c')
        shutil.copytree(data, g)
        open(os.path.join(g, 'KEYFEED.COM'), 'wb').write(com)
        open(os.path.join(g, 'GAME.EXE'), 'wb').write(STUB_EXE)
        print('rp: character creation: SAVAGE.EXE, %d keys from [_chargen]' % len(s['keys'].split()))
        secs = run_dosbox(g, ['KEYFEED.COM', 'SAVAGE.EXE X', 'echo done > DONE.TXT'], s.get('timeout', 300))
        n = names_in(g)
        if secs is None or 'STUB.TXT' not in n:
            sys.exit('rp: character creation did not finish (%s): the key script no longer fits SAVAGE.EXE'
                     % ('timeout' if secs is None else 'SAVAGE.EXE never ran GAME.EXE'))
        made = os.path.join(g, 'SAVEGAME', 'OBJLIST')
        got = sha1(made)
        portrait = open(made, 'rb').read()[0x1D72]
        if portrait == 0:
            sys.exit('rp: character creation ran, but OBJLIST has no character (AvatarPortrait 0)')
        shutil.rmtree(STAGE, ignore_errors=True)
        os.makedirs(os.path.dirname(objlist))
        shutil.copy(made, objlist)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    name = open(objlist, 'rb').read()[0xF00:0xF0D].split(b'\0')[0].decode('latin-1')
    print('rp: character creation took %.0f s: %s, OBJLIST sha1 %s' % (secs, name, got))
    if s.get('objlist_sha1') and got != s['objlist_sha1']:
        os.remove(objlist)
        sys.exit('rp: FAIL: OBJLIST sha1 %s, expected %s ([_chargen] objlist_sha1)' % (got, s['objlist_sha1']))
    open(stamp, 'w').write(key + '\n')
    return STAGE


def stage_run(stage):
    """a scratch game folder with the replay build and the stage: (tmp, g)"""
    tmp = tempfile.mkdtemp(prefix='serp-', dir=tmp_base())
    g = os.path.join(tmp, 'c')
    shutil.copytree(gamedata(), g)
    shutil.copy(os.path.join(WORK, 'GAME.EXE'), os.path.join(g, 'GAME.EXE'))
    shutil.copytree(stage, g, dirs_exist_ok=True)
    return tmp, g


def env_lines():
    c = cfg()
    return ['set %s' % e for e in c['dos_env']] + ['set %s=%s' % (k, os.environ[k]) for k in c['env'] if os.environ.get(k)]


def collect(g, out):
    """the run's output files and its saved game into out"""
    c = cfg()
    n = names_in(g)
    for f in c['out_files']:
        if f in n:
            shutil.copy(os.path.join(g, n[f]), os.path.join(out, f))
    for d in c['saves']:
        if d.upper() in n and os.path.isdir(os.path.join(g, n[d.upper()])):
            shutil.rmtree(os.path.join(out, d), ignore_errors=True)
            os.makedirs(os.path.join(out, d))
            for f in os.listdir(os.path.join(g, n[d.upper()])):
                shutil.copy(os.path.join(g, n[d.upper()], f), os.path.join(out, d, f.upper()))


def clean_out(out):
    os.makedirs(out, exist_ok=True)
    for f in cfg()['out_files'] + ['keys.txt']:
        if os.path.exists(os.path.join(out, f)):
            os.remove(os.path.join(out, f))
    shutil.rmtree(os.path.join(out, 'SAVEGAME'), ignore_errors=True)


def game_line(args):
    return 'GAME.EXE' + (' ' + args if args else '')


def rec_args(rec):
    """the GAME.EXE arguments a recording was made with (args.txt beside it), '' if none"""
    p = os.path.join(os.path.dirname(os.path.abspath(rec)), 'args.txt')
    return open(p).read().strip() if os.path.exists(p) else ''


def rec_setup(rec):
    """the saved game's setup a recording was made from (setup.txt beside it), '' if none"""
    p = os.path.join(os.path.dirname(os.path.abspath(rec)), 'setup.txt')
    return open(p).read().strip() if os.path.exists(p) else ''


# a session's `setup`: changes to the character's saved game (rp.py chargen's) before it runs, in
# order: tools/se/sesave.py commands separated by ';' (or a TOML list of them), as in the other
# games' sessions, e.g. "debug; teleport 408 620 0; give avatar 0x5d 3; set Time_H 20". A part made
# only of names of SETUPS ("debug magic") stands for their changes. The stage is
# build/dos/stage-HASH, a hash of the setup, what its names mean, the character and sesave.py, and
# is made once: DOS's runs and the port's start from it, any number at once.
# The names:
#   debug       the Avatar's talk flag 6 (OBJLIST 18F1h + 1, bit 40h): GAME.EXE's debug commands,
#                typed as Alt+keypad codes (altnum+214 go to x,y,z; altnum+242 talk flag bits;
#                altnum+215 an hour later; altnum+224 go to an NPC; altnum+213 time and position)
#   inprogress   the game marked as played (OBJLIST 1912h, bit 0)
#   weight255    the meat (type 6Eh, weight 5) on the map at 1DE,189, OBJBLKDD's record 13, made a
#                stack of 51: 255 tenths of a stone, what the original takes for "immovable"
#                (fix SE-005, weight-255); a record's quantity is its byte 6, after a 2-byte count
#   magic        Triolo's magic pouch's contents (OBJBLKDC's records 160-165: yopo, pinde,
#                chocolatl, the totems of Aphazz, Motazz and Heluzz; status 08h, in the pouch,
#                record 159) carried by Triolo himself (status 10h, holder NPC 9: bytes 1-3 09 00
#                00, as his bow's), so they stay in his inventory's view when the turn changes
#   moonstone    the dark moonstone (type 93h, OBJBLKAI's record 49, at 043,043,1), whose
#                destruction is the end (LoseHP, Cutscene5), a quantity (its hit points) of 1
#   tristia      the state the fault SE-001 leaves (Tristia chosen when Aiela already called the
#                Avatar her mate): Aiela's talk flags 5 (mate) and 6 (spurned) set (TalkFlags[2],
#                OBJLIST 18F1h + 2, bits 20h and 40h) and Tristia's flag 5 (TalkFlags[33h], bit
#                20h)
#   aiela        Aiela chosen: her flag 5 only
#   archer       Triolo's bow (OBJBLKDC's record 153, type 1Fh) readied (status 18h) and his 29
#                arrows (record 152, type 2Dh) made pinde (type 37h): a bow without arrows, his
#                best weapon (fix SE-007, archer-ammo)
#   crowded      rock hammers (type 1Dh) added on the map: 1,560 to OBJBLKCB (480 objects, so
#                2,040, under the 2,048 a block file may hold) at 17F,0FF, its last tile, and 700
#                to OBJBLKDB (91) at 1FF,0FF. The start window loads CB, DB, CC, DC in that
#                order, more than the object table's 2,815: DB is cut, CC and DC get nothing
#                (fix SE-008, full-object-table). Records are kept sorted (y, x): these come last
# each: [(file in SAVEGAME, offset, 'or' or 'set', value)], or (file, None, 'append', (count,
# 8-byte record)): count copies of the record after the file's records, its count raised


def map_record(x, y, z, typ, frame=0, qty=0, qual=0):
    """an object block's 8-byte record of an object on the map (objdump.py's format)"""
    return bytes((0, x & 0xFF, (x >> 8 & 3) | (y & 0x3F) << 2, (y >> 6 & 0xF) | z << 4,
                  typ & 0xFF, (typ >> 8 & 3) | frame << 2, qty, qual))


SETUPS = {'debug': [('OBJLIST', 0x18F2, 'or', 0x40)], 'inprogress': [('OBJLIST', 0x1912, 'or', 0x01)],
          'weight255': [('OBJBLKDD', 2 + 8 * 13 + 6, 'set', 51)],
          'magic': [('OBJBLKDC', 2 + 8 * k + i, 'set', v) for k in range(160, 166)
                    for i, v in enumerate((0x10, 0x09, 0x00, 0x00))],
          'moonstone': [('OBJBLKAI', 2 + 8 * 49 + 6, 'set', 1)],
          'tristia': [('OBJLIST', 0x18F1 + 2, 'or', 0x60), ('OBJLIST', 0x18F1 + 0x33, 'or', 0x20)],
          'aiela': [('OBJLIST', 0x18F1 + 2, 'or', 0x20)],
          'archer': [('OBJBLKDC', 2 + 8 * 153, 'set', 0x18), ('OBJBLKDC', 2 + 8 * 152 + 4, 'set', 0x37)],
          'crowded': [('OBJBLKCB', None, 'append', (1560, map_record(0x17F, 0xFF, 0, 0x1D))),
                      ('OBJBLKDB', None, 'append', (700, map_record(0x1FF, 0xFF, 0, 0x1D)))]}


def setup_text(setup):
    """a setup as one line (setup.txt beside a recording)"""
    return '; '.join(setup) if isinstance(setup, (list, tuple)) else setup


def setup_parts(setup):
    """a setup in order: a SETUPS name, or a list of sesave.py commands that come together"""
    out = []
    for c in (x.strip() for x in setup_text(setup).split(';')):
        if c and all(n in SETUPS for n in c.split()):
            out += c.split()
        elif c and out and isinstance(out[-1], list):
            out[-1].append(c)
        elif c:
            out.append([c])
    return out


def patch(sg, changes):
    """a SETUPS name's byte changes to the files of the SAVEGAME folder sg"""
    for f, off, op, v in changes:
        p = os.path.join(sg, f)
        if not os.path.exists(p):         # the stage has OBJLIST only: the game folder's file
            gsg = os.path.join(gamedata(), names_in(gamedata())['SAVEGAME'])
            shutil.copy(os.path.join(gsg, names_in(gsg)[f]), p)
        b = bytearray(open(p, 'rb').read())
        if op == 'append':
            n, rec = v
            struct.pack_into('<H', b, 0, struct.unpack_from('<H', b, 0)[0] + n)
            b += rec * n
        else:
            b[off] = (b[off] | v) if op == 'or' else v
        open(p, 'wb').write(b)


def stage_for(setup):
    """the stage directory for a setup ('', 'debug magic', 'debug; teleport 408 620 0' ...): rp.py
    chargen's, changed; made once"""
    import sesave
    base = chargen()
    parts = setup_parts(setup)
    if not parts:
        return base
    h = hashlib.sha1(repr([(p, SETUPS[p]) if isinstance(p, str) else p for p in parts]).encode())
    for f in (os.path.join(base, 'SAVEGAME', 'OBJLIST'), os.path.join(HERE, 'sesave.py')):
        h.update(open(f, 'rb').read())
    d = base + '-' + h.hexdigest()[:12]
    if os.path.isdir(d):
        return d
    # made beside it and renamed: a process never sees half a stage, and two may make it at once
    tmp = tempfile.mkdtemp(prefix='stage-tmp-', dir=os.path.dirname(base))
    try:
        shutil.copytree(base, tmp, dirs_exist_ok=True)
        for p in parts:
            if isinstance(p, str):
                patch(os.path.join(tmp, 'SAVEGAME'), SETUPS[p])
            else:
                sesave.edit(tmp, p, base=gamedata())
        try:
            os.rename(tmp, d)
        except OSError:
            if not os.path.isdir(d):
                raise
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print('rp: setup "%s": %s' % (setup_text(setup), d))
    return d


def record(out, keys, feed=40, timeout=600, stage=None, args='', setup=''):
    """records KEYS, then the stop key, into OUT (RECORD.OUT, STATE.OUT, the saved game), typed by
    KEYFEED.COM in mode bios at the game's own key polls, `feed` polls apart unless a key says
    KEY/GAP. args: GAME.EXE's command line (a session's `args`: "N", no music card), kept in
    OUT/args.txt for the replays"""
    if build():
        return 1
    stop = cfg().get('stop_key', 'F9').lower()
    keys = keys.split()
    if stop in [k.lower() for k in keys]:
        sys.exit('rp: the keys contain the stop key %s; it is sent after them' % stop)
    keys.append(stop)
    stage = stage or stage_for(setup)
    out = os.path.abspath(out)
    clean_out(out)
    tmp, g = stage_run(stage)
    try:
        com = keyfeed.code(keyfeed.parse_keys(' '.join(keys), feed, 'bios'), mode='bios')[1]
        open(os.path.join(g, 'KEYFEED.COM'), 'wb').write(com)
        print('rp: recording %d keys typed by KEYFEED.COM, %d polls apart: %s' % (
            len(keys), feed, ' '.join(keys if len(keys) <= 400 else keys[:20] + ['...'])))
        # LH: in an upper memory block, so that conventional memory is as in a replay
        secs = run_dosbox(g, env_lines() + ['lh KEYFEED.COM', game_line(args), 'echo done > DONE.TXT'], timeout)
        print('rp: DOSBox-X ran %s; the game %s' % ('until the timeout' if secs is None else '%.0f s' % secs,
                                                    'exited' if 'DONE.TXT' in names_in(g) else 'did NOT exit'))
        collect(g, out)
        open(os.path.join(out, 'keys.txt'), 'w').write('feed %d\n%s\n' % (feed, ' '.join(keys)))
        open(os.path.join(out, 'args.txt'), 'w').write(args + '\n')
        open(os.path.join(out, 'setup.txt'), 'w').write(setup_text(setup) + '\n')
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    if not os.path.exists(os.path.join(out, 'RECORD.OUT')) or not os.path.getsize(os.path.join(out, 'RECORD.OUT')):
        print('rp: no RECORD.OUT: the recording did not reach the stop key')
        return 1
    exhume('log', os.path.join(out, 'RECORD.OUT'))
    return 0


def replay(rec, out, timeout=600, stage=None, args=None):
    """replays REC (a RECORD.OUT) into OUT (STATE.OUT, the saved game). args: GAME.EXE's command
    line (default: args.txt beside REC, which a committed recording does not have)"""
    if build():
        return 1
    stage = stage or stage_for(rec_setup(rec))
    args = rec_args(rec) if args is None else args
    out = os.path.abspath(out)
    clean_out(out)
    tmp, g = stage_run(stage)
    try:
        shutil.copy(rec, os.path.join(g, 'REPLAY.IN'))
        secs = run_dosbox(g, env_lines() + [game_line(args), 'echo done > DONE.TXT'], timeout)
        print('rp: replay of %s: DOSBox-X ran %s; the game %s' % (
            rec, 'until the timeout' if secs is None else '%.0f s' % secs,
            'exited' if 'DONE.TXT' in names_in(g) else 'did NOT exit'))
        collect(g, out)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    if not os.path.exists(os.path.join(out, 'STATE.OUT')):
        print('rp: the replay wrote no STATE.OUT')
        return 1
    return 0


def check(out, keys=None, feed=40, rec=None, timeout=600, args='', setup=''):
    out = os.path.abspath(out)
    if rec is None:
        if record(os.path.join(out, 'rec'), keys, feed, timeout, args=args, setup=setup):
            return 1
        rec = os.path.join(out, 'rec', 'RECORD.OUT')
    bad = 0
    for k in ('rep1', 'rep2'):
        bad += replay(rec, os.path.join(out, k), timeout) != 0
    if bad:
        return 1
    pairs = ([('rec', 'rep1')] if os.path.exists(os.path.join(out, 'rec', 'STATE.OUT')) else []) + [('rep1', 'rep2')]
    for a, b in pairs:
        print('== compare %s %s' % (a, b))
        bad += exhume('compare', os.path.join(out, a), os.path.join(out, b), '--same-build') != 0
        print('== saves %s %s' % (a, b))
        bad += exhume('saves', os.path.join(out, a), os.path.join(out, b)) != 0
    print('rp: check %s' % ('FAILED' if bad else 'passed: identical'))
    return 1 if bad else 0


# ---- the port against DOS ----
# The port (port/, CMake, Release) in one of PORT_VARIANTS (Ultima VI's tools/rp.py):
#   linux-gcc, linux-clang  on Linux; from Windows, in WSL, on WSL's own file system
#                           (~/seport-replay..., far faster than /mnt/c)
#   linux-asan              gcc with AddressSanitizer (-O1 -g), in WSL from Windows
#   linux-ubsan             gcc with UBSan's null pointer and table bounds checks (-O1 -g), on
#                           Linux only: the first fault ends the run, which fails (its place: the
#                           run's port.log)
#   linux-cov               gcc with coverage counters (-O1), on Linux only, for tools/se/coverage.py
#   win-gcc, win-clang      on Windows with MSYS2 (SE_MSYS2, default C:\msys64): MINGW64's gcc or
#                           CLANG64's clang, MINGW64's SDL2
#   mac-clang               on macOS (Apple's clang, Homebrew's SDL2)
# --variant picks one (default linux-gcc; mac-clang on macOS). SE_PORT names an executable to
# run instead, natively; SE_PORT_WSL one on WSL's side.
PORT_VARIANTS = ('linux-gcc', 'linux-clang', 'linux-asan', 'linux-ubsan', 'linux-cov', 'win-gcc', 'win-clang', 'mac-clang')
PORT_WSL_BUILD = {'linux-gcc': '~/seport-replay', 'linux-clang': '~/seport-replay-clang',
                  'linux-asan': '~/seport-replay-asan'}
PORT_VARIANT = 'mac-clang' if sys.platform == 'darwin' else 'linux-gcc'
# the gcc builds with instruments: the compiler's flags, the linker's
INSTRUMENTED = {
    'linux-asan': ('-fsanitize=address -fno-omit-frame-pointer -O1 -g', '-fsanitize=address'),
    'linux-ubsan': ('-fsanitize=null,bounds -fno-omit-frame-pointer -O1 -g', '-fsanitize=null,bounds'),
    # (with --coverage gcc turns a call of its builtin execl into libgcov's, and the game's
    # execl is the port's own, which switches programs: not a builtin, then)
    'linux-cov': ('--coverage -fprofile-update=atomic -fno-builtin-execl', '--coverage'),
}


def msys2(*p):
    return os.path.join(os.environ.get('SE_MSYS2', r'C:\msys64'), *p)


def wsl_path(p):
    """a Windows path as WSL sees it (C:/x/y is /mnt/c/x/y)"""
    p = os.path.abspath(p).replace('\\', '/')
    return '/mnt/' + p[0].lower() + p[2:] if len(p) > 1 and p[1] == ':' else p


def on_wsl_side(variant=None):
    """whether the port runs through WSL: a Linux build on Windows, unless SE_PORT names one"""
    return os.name == 'nt' and (variant or PORT_VARIANT).startswith('linux') and not os.environ.get('SE_PORT')


def port_env(variant=None):
    """the environment of a native run: SDL's dummy drivers; MSYS2's DLLs on PATH for a Windows
    build; ASan's options for the sanitizer build (no leak report: the game frees at exit)"""
    variant = variant or PORT_VARIANT
    e = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
    if variant.startswith('win'):
        dirs = [msys2('mingw64', 'bin')] + ([msys2('clang64', 'bin')] if variant == 'win-clang' else [])
        e['PATH'] = os.pathsep.join(dirs + [e.get('PATH', '')])
    if variant == 'linux-asan':
        e['ASAN_OPTIONS'] = 'detect_leaks=0:abort_on_error=1'
    if variant == 'linux-ubsan':
        # (UBSAN_OPTIONS=halt_on_error=0 in the caller's environment: every fault reported, none fatal)
        e.setdefault('UBSAN_OPTIONS', 'print_stacktrace=1:halt_on_error=1')
    return e


def port_build(variant=None):
    """builds the port as VARIANT (PORT_VARIANTS; default PORT_VARIANT); returns the executable's
    path as the side that runs it sees it"""
    variant = variant or PORT_VARIANT
    if os.environ.get('SE_PORT'):
        return os.environ['SE_PORT']
    if os.environ.get('SE_PORT_WSL') and on_wsl_side(variant):
        return os.environ['SE_PORT_WSL']
    if variant not in PORT_VARIANTS:
        sys.exit('rp: no port variant %s (there are: %s)' % (variant, ' '.join(PORT_VARIANTS)))
    cc = 'gcc' if variant in INSTRUMENTED else variant.split('-')[1]
    flags = ' -DCMAKE_C_FLAGS="%s" -DCMAKE_EXE_LINKER_FLAGS="%s"' % INSTRUMENTED[variant] if variant in INSTRUMENTED else ''
    src = os.path.join(ROOT, 'port')
    if on_wsl_side(variant):
        if variant not in PORT_WSL_BUILD:
            sys.exit('rp: %s is built on Linux only' % variant)
        b = PORT_WSL_BUILD[variant]
        # a failed build stops here (an old se left in the build folder is not run)
        cmd = ('cmake -S %s -B %s -DCMAKE_C_COMPILER=%s -DCMAKE_BUILD_TYPE=Release%s >/dev/null && '
               '{ cmake --build %s -j8 > %s/build.log 2>&1 || { grep -E "error|undefined" %s/build.log | head -40; exit 1; }; } && '
               'test -x %s/se' % (wsl_path(src), b, cc, flags, b, b, b, b))
        if subprocess.run(['wsl', '-e', 'bash', '-lc', cmd]).returncode:
            sys.exit('rp: the port did not build (in WSL, %s)' % b)
        return b + '/se'
    b = os.path.join(ROOT, 'build', 'port-' + variant)
    e = None
    if variant.startswith('win'):
        if os.name != 'nt':
            sys.exit('rp: %s is built on Windows, with MSYS2' % variant)
        env_dir = 'clang64' if cc == 'clang' else 'ucrt64'      # where cmake and ninja are
        cmake = msys2(env_dir, 'bin', 'cmake.exe')
        cfg_ = [cmake, '-S', src, '-B', b, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
                '-DCMAKE_MAKE_PROGRAM=' + msys2(env_dir, 'bin', 'ninja.exe'),
                '-DCMAKE_C_COMPILER=' + (msys2('clang64', 'bin', 'clang.exe') if cc == 'clang' else msys2('mingw64', 'bin', 'gcc.exe')),
                '-DSDL2_DIR=' + msys2('mingw64', 'lib', 'cmake', 'SDL2').replace('\\', '/')]
        bld = [cmake, '--build', b, '-j8']
        # the compiler's own DLLs: MINGW64's for gcc, CLANG64's for clang
        e = dict(os.environ, PATH=os.pathsep.join([msys2('clang64' if cc == 'clang' else 'mingw64', 'bin'),
                                                   os.environ.get('PATH', '')]))
    else:
        if os.name == 'nt':
            sys.exit('rp: %s is built in WSL (unset SE_PORT)' % variant)
        cfg_ = ['cmake', '-S', src, '-B', b, '-DCMAKE_C_COMPILER=' + cc, '-DCMAKE_BUILD_TYPE=Release']
        if variant in INSTRUMENTED:
            cflags, ldflags = INSTRUMENTED[variant]
            cfg_ += ['-DCMAKE_C_FLAGS=' + cflags, '-DCMAKE_EXE_LINKER_FLAGS=' + ldflags]
            if variant == 'linux-cov':      # Release's -O3 would merge and drop lines
                cfg_.append('-DCMAKE_C_FLAGS_RELEASE=-O1 -fno-inline')
        bld = ['cmake', '--build', b, '-j8']
    for cmd in (cfg_, bld):
        r = subprocess.run(cmd, env=e, capture_output=True, text=True, errors='replace')
        if r.returncode:
            sys.exit('rp: the port did not build (%s):\n%s' % (b, (r.stdout + r.stderr)[-3000:]))
    return os.path.join(b, 'se.exe' if variant.startswith('win') else 'se')


def port_dgroup():
    """regenerates the port's DGROUP table (port/tools/gen_dgroup.py --masks: port/game/dgroup_port.c,
    tu_*.c and exhume.toml's generated masks) from a port build's symbols, then builds the port
    again with it"""
    exe = port_build()
    nmf = os.path.join(ROOT, 'build', 'port.nm')
    os.makedirs(os.path.dirname(nmf), exist_ok=True)
    if on_wsl_side():
        r = subprocess.run(['wsl', '-e', 'bash', '-lc', 'nm -S --defined-only %s' % exe], capture_output=True, text=True)
    else:
        r = subprocess.run(['nm', '-S', '--defined-only', exe], capture_output=True, text=True)
    if r.returncode:
        sys.exit('rp: nm failed: %s' % r.stderr[-300:])
    open(nmf, 'w').write(r.stdout)
    if subprocess.run([sys.executable, os.path.join(ROOT, 'port', 'tools', 'gen_dgroup.py'), '--nm', nmf, '--masks']).returncode:
        return 1
    port_build()
    return 0


def run_port(exe, a, timeout):
    """the port headless (SDL's dummy drivers) with arguments a (paths that exist are given in
    WSL's form when the port runs there); the CompletedProcess"""
    if on_wsl_side():
        asan = 'ASAN_OPTIONS=detect_leaks=0:abort_on_error=1 ' if PORT_VARIANT == 'linux-asan' else ''
        line = '%sSDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy timeout %d %s %s' % (
            asan, timeout, exe, ' '.join("'%s'" % (wsl_path(x) if os.path.exists(x) else x) for x in a))
        return subprocess.run(['wsl', '-e', 'bash', '-lc', line], capture_output=True, text=True, errors='replace')
    try:
        return subprocess.run([exe] + a, capture_output=True, text=True, errors='replace', timeout=timeout,
                              env=port_env())
    except subprocess.TimeoutExpired:
        sys.exit('rp: the port did not finish within %d s' % timeout)


def port_chargen(out, timeout=300):
    """SAVAGE.EXE's character creation in the port, as chargen() runs it in DOS: SAVAGE.EXE X from
    the game folder's saved game, [_chargen]'s date, time and keys (--date; --feed-dos: KEYFEED's
    mode dos at SAVAGE.EXE's own kbhit polls), ended where it runs GAME.EXE (--exit-on-exec). Its
    OBJLIST must be the DOS run's (build/dos/stage), byte for byte."""
    s = session('_chargen', private=True)
    exe = port_build()
    dos = os.path.join(chargen(), 'SAVEGAME', 'OBJLIST')
    out = os.path.abspath(out)
    home = os.path.join(out, 'home')
    shutil.rmtree(home, ignore_errors=True)
    os.makedirs(home)
    sg = [n for n in os.listdir(gamedata()) if n.upper() == 'SAVEGAME']
    if sg:
        shutil.copytree(os.path.join(gamedata(), sg[0]), os.path.join(home, 'SAVEGAME'))
    feed = ' '.join('%d:%x' % (g, v) for g, v in keyfeed.parse_keys(s['keys'], s.get('gap', 30)))
    a = ['--data', gamedata(), '--home', home, '--hidden', '--game-args', 'X', '--date',
         '%s %s' % (s['date'], s['time']), '--feed-dos', feed, '--exit-on-exec']
    print('rp: character creation in the port: SAVAGE.EXE X, %d keys from [_chargen] (%s)'
          % (len(s['keys'].split()), exe))
    t0 = time.time()
    r = run_port(exe, a, timeout)
    open(os.path.join(out, 'port.log'), 'w').write(r.stdout + r.stderr)
    log = r.stdout + r.stderr
    plog = os.path.join(home, 'seport.log')
    if os.path.exists(plog):
        log += open(plog, errors='replace').read()
    if 'execl("GAME.EXE"' not in log:
        print(log[-2000:])
        print('rp: FAIL: SAVAGE.EXE never ran GAME.EXE in the port (exit %d after %.0f s)' % (r.returncode, time.time() - t0))
        return 1
    made = os.path.join(home, 'SAVEGAME', 'OBJLIST')
    a_, b_ = open(made, 'rb').read(), open(dos, 'rb').read()
    print('rp: the port made OBJLIST sha1 %s in %.0f s' % (sha1(made), time.time() - t0))
    if a_ != b_:
        diff = [i for i in range(min(len(a_), len(b_))) if a_[i] != b_[i]]
        print('rp: FAIL: OBJLIST differs from DOS\'s (%d bytes, sizes %d/%d; first at %s)'
              % (len(diff), len(a_), len(b_), ', '.join('%04Xh' % i for i in diff[:8])))
        return 1
    print('rp: port chargen matches DOS: identical')
    return 0


def port_switch(out, timeout=300):
    """two program switches in one run of the port: GAME.EXE from the game folder's saved game (no
    character) runs SAVAGE.EXE X (its key typed by --feed), whose character creation ([_chargen]'s
    date, time and keys, --feed-dos) runs GAME.EXE again; the run ends at that second exec
    (--exec-limit 2), which must reach the port's handler. The character must be DOS's
    (rp.py chargen's OBJLIST)"""
    s = session('_chargen', private=True)
    exe = port_build()
    dos = os.path.join(chargen(), 'SAVEGAME', 'OBJLIST')
    out = os.path.abspath(out)
    home = os.path.join(out, 'home')
    shutil.rmtree(home, ignore_errors=True)
    os.makedirs(home)
    sg = [n for n in os.listdir(gamedata()) if n.upper() == 'SAVEGAME']
    if sg:
        shutil.copytree(os.path.join(gamedata(), sg[0]), os.path.join(home, 'SAVEGAME'))
    feed = ' '.join('%d:%x' % (g, v) for g, v in keyfeed.parse_keys(s['keys'], s.get('gap', 30)))
    a = ['--data', gamedata(), '--home', home, '--hidden', '--game', '--date', '%s %s' % (s['date'], s['time']),
         '--feed', '60:1c0d', '--feed-dos', feed, '--exec-limit', '2']
    print('rp: GAME.EXE -> SAVAGE.EXE -> GAME.EXE in one run of the port (%s)' % exe)
    t0 = time.time()
    r = run_port(exe, a, timeout)
    log = r.stdout + r.stderr
    plog = os.path.join(home, 'seport.log')
    if os.path.exists(plog):
        log += open(plog, errors='replace').read()
    open(os.path.join(out, 'port.log'), 'w').write(log)
    ok = 'running SAVAGE.EXE' in log and 'exec 2: GAME.EXE' in log
    made = os.path.join(home, 'SAVEGAME', 'OBJLIST')
    same = os.path.exists(made) and open(made, 'rb').read() == open(dos, 'rb').read()
    print('rp: %.0f s; the second exec %s; the character %s' % (
        time.time() - t0, 'reached the port' if ok else 'was LOST', 'is DOS\'s' if same else 'DIFFERS from DOS\'s'))
    return 0 if ok and same else 1


FRAME = 64000 + 768     # a SCREENS.BIN frame: A000:0000, then the DAC (6 bits each)


def frame_png(frame, path):
    """a SCREENS.BIN frame as a 320x200 PNG"""
    pal = frame[64000:]
    rows = b''.join(b'\0' + bytes(c for i in frame[y * 320:(y + 1) * 320]
                                  for c in (pal[i * 3] * 255 // 63, pal[i * 3 + 1] * 255 // 63,
                                            pal[i * 3 + 2] * 255 // 63)) for y in range(200))

    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 320, 200, 8, 2, 0, 0, 0))
                           + chunk(b'IDAT', zlib.compress(rows, 6)) + chunk(b'IEND', b''))


def savage_screens(out, name='_chargen', timeout=600):
    """a SAVAGE.EXE session in DOS and in the port, the screen and DAC at each key it reads (KEYFEED
    .COM's dump, the port's --dump-screens), compared frame by frame. The session's keys, gap, date,
    time and args (SAVAGE.EXE's command line; [_chargen]'s: X) from tests/replay/sessions.toml; it
    starts from the game folder's saved game (with saved = "stage": the character's) and ends where
    SAVAGE.EXE runs GAME.EXE (a stub in DOS) or exits. Frames that differ go to OUT as PNGs."""
    out = os.path.abspath(out)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    savage_dos(name, out, timeout)
    savage_port(name, out, timeout)
    A, B = open(os.path.join(out, 'dos.bin'), 'rb').read(), open(os.path.join(out, 'port.bin'), 'rb').read()
    na, nb = len(A) // FRAME, len(B) // FRAME
    bad = []
    for i in range(min(na, nb)):
        fa, fb = A[i * FRAME:(i + 1) * FRAME], B[i * FRAME:(i + 1) * FRAME]
        if fa != fb:
            px = sum(1 for k in range(64000) if fa[k] != fb[k])
            pal = sum(1 for k in range(64000, FRAME) if fa[k] != fb[k])
            bad.append(i)
            print('rp: frame %d differs: %d pixels, %d DAC bytes' % (i, px, pal))
            if len(bad) <= 4:
                frame_png(fa, os.path.join(out, 'frame%03d_dos.png' % i))
                frame_png(fb, os.path.join(out, 'frame%03d_port.png' % i))
    if na != nb:
        print('rp: DOS has %d frames, the port %d' % (na, nb))
    ok = not bad and na == nb and na > 0
    print('rp: %s: %d frames, %s' % (name, na, 'identical to DOS' if ok else 'DIFFERENT from DOS'))
    return 0 if ok else 1


def savage_spec(name):
    """a SAVAGE.EXE session's settings: (s, args, keys, (date, dow), clock, stage or None)"""
    s = session(name, private=True)
    d = [int(x) for x in s['date'].split('-')]
    dow = (datetime.date(*d).weekday() + 1) % 7
    clock = tuple(int(x) for x in s['time'].split(':'))
    keys = keyfeed.parse_keys(s['keys'], s.get('gap', 30))
    stage = chargen() if s.get('saved') == 'stage' else None
    return s, s.get('args', 'X'), keys, (d[0], d[1], d[2], dow), clock, stage


def mark_in_progress(s, root):
    """inprogress = true: the saved game marked as played (OBJLIST byte 1912h, bit 0, which
    GAME.EXE sets; SAVAGE.EXE's GameInProgress reads it)"""
    if not s.get('inprogress'):
        return
    n = names_in(root)
    sgd = os.path.join(root, n['SAVEGAME'])
    ol = os.path.join(sgd, names_in(sgd)['OBJLIST'])
    b = bytearray(open(ol, 'rb').read())
    b[0x1912] |= 1
    open(ol, 'wb').write(b)


def savage_dos(name, out, timeout=600):
    """the SAVAGE.EXE session NAME in DOSBox-X: its frames (KEYFEED.COM's dump) to OUT/dos.bin"""
    s, args, keys, date, clock, stage = savage_spec(name)
    com = keyfeed.code(keys, date, clock, dump=True)[1]
    tmp = tempfile.mkdtemp(prefix='sescr-', dir=tmp_base())
    try:
        g = os.path.join(tmp, 'c')
        shutil.copytree(gamedata(), g)
        if stage:
            shutil.copytree(stage, g, dirs_exist_ok=True)
        mark_in_progress(s, g)
        open(os.path.join(g, 'KEYFEED.COM'), 'wb').write(com)
        open(os.path.join(g, 'GAME.EXE'), 'wb').write(STUB_EXE)
        print('rp: %s in DOS: SAVAGE.EXE %s, %d keys, the screen at each' % (name, args, len(keys)))
        secs = run_dosbox(g, ['KEYFEED.COM', 'SAVAGE.EXE ' + args, 'echo done > DONE.TXT'], timeout)
        n = names_in(g)
        if secs is None or 'SCREENS.BIN' not in n:
            sys.exit('rp: the DOS run did not finish (%s)' % ('timeout' if secs is None else 'no SCREENS.BIN'))
        shutil.copy(os.path.join(g, n['SCREENS.BIN']), os.path.join(out, 'dos.bin'))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def savage_port(name, out, timeout=600):
    """the SAVAGE.EXE session NAME in the port: its frames (--dump-screens) to OUT/port.bin"""
    s, args, keys, date, clock, stage = savage_spec(name)
    exe = port_build()
    home = os.path.join(out, 'home')
    shutil.rmtree(home, ignore_errors=True)
    os.makedirs(home)
    sg = [x for x in os.listdir(gamedata()) if x.upper() == 'SAVEGAME']
    if sg:
        shutil.copytree(os.path.join(gamedata(), sg[0]), os.path.join(home, 'SAVEGAME'))
    if stage:
        shutil.copytree(stage, home, dirs_exist_ok=True)
    mark_in_progress(s, home)
    pbin = os.path.join(out, 'port.bin')
    open(pbin, 'wb').close()
    a = ['--data', gamedata(), '--home', home, '--hidden', '--game-args', args,
         '--date', '%s %s' % (s['date'], s['time']), '--exit-on-exec', '--dump-screens', pbin,
         '--feed-dos', ' '.join('%d:%x' % (gg, v) for gg, v in keys)]
    print('rp: %s in the port (%s)' % (name, exe))
    r = run_port(exe, a, timeout)
    open(os.path.join(out, 'port.log'), 'w').write(r.stdout + r.stderr)


PORT_FIXES = None      # rp.py port --fixes LIST: the port's fixes on in the replay (tests)
PORT_ENHANCE = None    # the port's enhancements on in the replay of a DOS recording (verify)
PORT_VIDEO = None      # rp.py port --video FILE: the replay as an .mp4 too (the port's --video)


def port_replay(rec, out, timeout=1800, stage=None, args=None):
    """replays REC (a RECORD.OUT of the replay DOS build) in the port (--dos-replay), from the
    character [_chargen] makes (or STAGE): a fresh home folder with its saved game, the game folder
    as --data; STATE.OUT and the home's SAVEGAME go to OUT, the port's output to OUT/port.log.
    ARGS: GAME.EXE's command line (default: args.txt beside REC)"""
    if not os.path.isfile(rec):
        sys.exit('rp: no recording %s' % rec)
    exe = port_build()
    stage = stage or stage_for(rec_setup(rec))
    args = rec_args(rec) if args is None else args
    out = os.path.abspath(out)
    home = os.path.join(out, 'home')
    shutil.rmtree(home, ignore_errors=True)
    os.makedirs(home)
    # the game folder's SAVEGAME, then the character's over it, as a DOS run stages them (the
    # saved games compare whole)
    sg = [n for n in os.listdir(gamedata()) if n.upper() == 'SAVEGAME']
    if sg:
        shutil.copytree(os.path.join(gamedata(), sg[0]), os.path.join(home, 'SAVEGAME'))
    shutil.copytree(stage, home, dirs_exist_ok=True)
    clean_out(out)
    a = ['--data', gamedata(), '--home', home, '--hidden', '--dos-replay', os.path.abspath(rec)]
    if PORT_FIXES:
        a += ['--fixes', PORT_FIXES]              # where no fix is reached the run stays DOS's
    if PORT_ENHANCE:
        a += ['--enhance', PORT_ENHANCE]
    if args:
        a += ['--game-args', args]                # GAME.EXE's command line, the recording's
    video = os.path.join(out, 'replay.mp4')
    if PORT_VIDEO:                                # written in OUT (a path the port's side can name)
        a += ['--video', wsl_path(out) + '/replay.mp4' if on_wsl_side() else video]
    print('rp: replaying %s in the port (%s)' % (rec, exe))
    t0 = time.time()
    r = run_port(exe, a, timeout)
    open(os.path.join(out, 'port.log'), 'w').write(r.stdout + r.stderr)
    if PORT_VIDEO:
        if os.path.exists(video):
            if os.path.abspath(PORT_VIDEO) != video:
                os.makedirs(os.path.dirname(os.path.abspath(PORT_VIDEO)), exist_ok=True)
                shutil.move(video, PORT_VIDEO)
            print('rp: video %s' % PORT_VIDEO)
        else:
            print('rp: no video written (%s)' % os.path.join(out, 'port.log'))
    names = {n.upper(): n for n in os.listdir(home)}
    if 'STATE.OUT' in names:
        shutil.move(os.path.join(home, names['STATE.OUT']), os.path.join(out, 'STATE.OUT'))
    if 'SAVEGAME' in names:
        shutil.copytree(os.path.join(home, names['SAVEGAME']), os.path.join(out, 'SAVEGAME'))
    print('rp: the port exited with %d after %.0f s' % (r.returncode, time.time() - t0))
    if not os.path.exists(os.path.join(out, 'STATE.OUT')):
        print('rp: the port wrote no STATE.OUT (%s)' % os.path.join(out, 'port.log'))
        return r.returncode or 1
    return r.returncode


def dgroup_para():
    """DGROUP's paragraph in the replay build's map (its _DATA segment's start)"""
    import re
    t = open(os.path.join(WORK, 'RGAME.MAP'), encoding='latin-1').read()
    m = re.search(r'^\s*([0-9A-F]{5})H\s+[0-9A-F]{5}H\s+[0-9A-F]{5}H\s+_DATA\s+DATA', t, re.M)
    return int(m.group(1), 16) >> 4 if m else None


def port_check(rec, out, timeout=1800, ending=None):
    """replays REC in the port and compares its dumps and saved game with the DOS recording's
    (exhume.toml's masks, the cross ones included). With ENDING (LA, LT, or none): the session
    reaches the last cut scene, and SAVAGE.EXE's last argument there, which the port logs
    (objcmd.c's Cutscene5: "ending: savage.exe ..."; the dumps cannot show it, the session ends
    at the exec), must be that one"""
    bad = port_check_dumps(rec, out, timeout)
    if ending is None:
        return bad
    return bad or check_ending(out, ending)


def check_ending(out, ending):
    """1 unless the port's run in OUT reached the last cut scene with ENDING (LA, LT, none)"""
    log = open(os.path.join(out, 'port.log'), errors='replace').read()
    m = re.search(r'^ending: savage\.exe (.*)$', log, re.M)
    got = m.group(1).split()[4:] if m else None
    if got is None:
        print('rp: the session did not reach the ending (no "ending:" in %s)' % os.path.join(out, 'port.log'))
        return 1
    got = got[0] if got else 'none'
    print('rp: ending %s (%s): %s' % (got, m.group(1), 'as expected' if got == ending else 'expected %s' % ending))
    return 1 if got != ending else 0


def port_check_dumps(rec, out, timeout=1800):
    seg = tomllib.load(open(CONFIG, 'rb'))['replay'].get('segments', {}).get('first_block_para')
    if dgroup_para() != seg:
        sys.exit('rp: RGAME.MAP\'s DGROUP is at %04Xh, exhume.toml\'s [replay.segments] first_block_para %s: '
                 'update it (and rp.py port-dgroup)' % (dgroup_para() or 0, '%04Xh' % seg if seg else 'unset'))
    if port_replay(rec, out, timeout):
        return 1
    d = os.path.dirname(os.path.abspath(rec))
    print('== compare DOS %s, port %s' % (d, out))
    bad = exhume('compare', d, out) != 0
    print('== saves')
    bad += exhume('saves', d, out) != 0
    print('rp: port %s' % ('DIFFERS from DOS' if bad else 'matches DOS: identical'))
    return 1 if bad else 0


def suite(out, only=None, dos=False, timeout=1800):
    """every session of sessions.toml (not the _private ones) checked in the port against its DOS
    recording (build/ck_NAME/rec; made with check when missing, or always with dos):
      - fixes off: identical to DOS;
      - the session's own fix (its `fix`), then --fixes all: the run differs from DOS, which is
        how the session shows the fault; a session with no `fix`: identical with --fixes all too;
      - a session ending at the last cut scene (its `ending`, and `ending_fixed` with the fixes):
        identical dumps, and that ending (port_check's ENDING).
    Prints a table; returns 1 if anything is not as expected"""
    global PORT_FIXES
    out = os.path.abspath(out)
    sessions = {n: s for n, s in tomllib.load(open(SESSIONS, 'rb')).items() if not n.startswith('_')}
    results = []
    for name, s in sessions.items():
        if only and name not in only:
            continue
        ck = os.path.join(ROOT, 'build', 'ck_' + name)
        rec = os.path.join(ck, 'rec', 'RECORD.OUT')
        if dos or not os.path.exists(rec):
            ok = check(ck, session_keys(s), s.get('feed') or 40, None, s.get('timeout', 600), args=s.get('args', ''),
                       setup=s.get('setup', '')) == 0
            results.append((name, 'DOS: recording and two replays identical', ok))
            if not ok:
                continue
        fix, ending = s.get('fix'), s.get('ending')
        fixed_ending = s.get('ending_fixed', ending)
        runs = [('fixes off', None, False, ending)]
        if fix:
            runs.append(('--fixes ' + fix, fix, ending is None, fixed_ending))
        runs.append(('--fixes all', 'all', bool(fix) and ending is None, fixed_ending))
        for label, fixes, expect_differ, end in runs:
            PORT_FIXES = fixes
            o = os.path.join(out, name, (fixes or 'off'))
            bad = port_check(rec, o, timeout, end)
            ran = os.path.exists(os.path.join(o, 'STATE.OUT'))
            ok = ran and (bad != 0 if expect_differ else bad == 0)
            want = 'differs from DOS' if expect_differ else 'identical to DOS'
            results.append((name, '%s: %s%s' % (label, want, ', ending %s' % end if end else ''), ok))
    PORT_FIXES = None
    print('\n== suite')
    for name, what, ok in results:
        print('%-24s %-58s %s' % (name, what, 'ok' if ok else 'FAILED'))
    failed = sum(1 for r in results if not r[2])
    print('rp: %d checks, %d failed' % (len(results), failed))
    return 1 if failed else 0


# ---- the goldens: the checks without DOS ----
# Each session's DOS recording is committed (tests/replay/NAME.rec: only the game's inputs), and
# so is what DOS made of it, as digests (tests/replay/golden/NAME/golden.json, tools/se/
# segolden.py; SAVAGE.EXE's screen sessions: golden/screens/NAME.json). `golden` makes them in
# DOSBox-X; `verify` checks the port against them with no DOS, as CI does.
GOLDEN = os.path.join(ROOT, 'tests', 'replay', 'golden')
SAVAGE_SESSIONS = ('_chargen', '_menu', '_ending', '_inprogress')


def session_rec(name):
    return os.path.join(ROOT, 'tests', 'replay', name + '.rec')


def public_sessions(only=None):
    s = tomllib.load(open(SESSIONS, 'rb'))
    return {n: v for n, v in s.items() if not n.startswith('_') and (not only or n in only)}


def segolden(*args):
    """tools/se/segolden.py ARGS (a process of its own: Exhume's golden.py reads exhume.toml on import)"""
    return subprocess.run([sys.executable, os.path.join(HERE, 'segolden.py')] + [str(a) for a in args],
                          cwd=ROOT, env=dict(os.environ, PYTHONDONTWRITEBYTECODE='1')).returncode


def frame_digests(path):
    b = open(path, 'rb').read()
    return [hashlib.blake2b(b[i:i + FRAME], digest_size=8).hexdigest() for i in range(0, len(b) - FRAME + 1, FRAME)]


def screens_meta(name):
    """what a screen session's golden depends on: its settings in sessions.toml, SAVAGE.EXE, and
    the character it starts from when it has one"""
    s, args, keys, date, clock, stage = savage_spec(name)
    exe = os.path.join(gamedata(), names_in(gamedata())['SAVAGE.EXE'])
    return {'session': name,
            'settings_sha256': hashlib.sha256(json.dumps(s, sort_keys=True).encode()).hexdigest(),
            'savage_exe_sha256': hashlib.sha256(open(exe, 'rb').read()).hexdigest(),
            'stage_objlist_sha256': hashlib.sha256(open(os.path.join(stage, 'SAVEGAME', 'OBJLIST'), 'rb').read()).hexdigest()
            if stage else None}


def golden(only=None, timeout=1800):
    """the goldens, from DOSBox-X. For each session of sessions.toml: its recording
    (tests/replay/NAME.rec; when missing, build/ck_NAME's, or a new one from rp.py check) replayed
    twice in DOS from its stage, the two runs required identical, and once in the port. Then the
    far segments' slots from every DOS and port pair (golden/segslots.json, made afresh with every
    session), and each golden.json from the first DOS run. Then SAVAGE.EXE's screen sessions in
    DOS, each frame's digest. Only: these sessions (the slots are then added to, not remade)"""
    global PORT_FIXES
    PORT_FIXES = None
    work = os.path.join(ROOT, 'build', 'golden-work')
    res, runs = {}, {}
    for name, s in public_sessions(only).items():
        print('\n== %s' % name)
        rec, stage = session_rec(name), stage_for(s.get('setup', ''))
        if not os.path.exists(rec):
            ckrec = os.path.join(ROOT, 'build', 'ck_' + name, 'rec', 'RECORD.OUT')
            if not os.path.exists(ckrec) and check(os.path.dirname(os.path.dirname(ckrec)), session_keys(s), s.get('feed') or 40,
                                                   None, s.get('timeout', 600), args=s.get('args', ''),
                                                   setup=s.get('setup', '')):
                res[name] = 'recording failed'
                continue
            shutil.copy(ckrec, rec)
        d1, d2, pt = (os.path.join(work, name, k) for k in ('dos1', 'dos2', 'port'))
        args = s.get('args', '')
        if replay(rec, d1, timeout, stage, args) or replay(rec, d2, timeout, stage, args):
            res[name] = 'a DOS run failed'
            continue
        if exhume('compare', d1, d2, '--same-build') or exhume('saves', d1, d2):
            res[name] = 'the two DOS runs differ'
            continue
        shutil.rmtree(d2, ignore_errors=True)
        if port_replay(rec, pt, timeout, stage, args):
            res[name] = 'the port run failed'
            continue
        sizes = [os.path.getsize(os.path.join(d, 'STATE.OUT')) for d in (d1, pt)]
        if sizes[0] != sizes[1]:      # as when both DOS runs stop at once: identical, and no session
            res[name] = 'DOS wrote %d bytes of dumps, the port %d' % tuple(sizes)
            continue
        runs[name] = (d1, pt, stage)
    if runs:
        slots = os.path.join(GOLDEN, 'segslots.json')
        if not only and os.path.exists(slots):
            os.remove(slots)
        segolden('slots', *['%s+%s' % (d1, pt) for d1, pt, _ in runs.values()])
        # every golden, since its digests depend on the slots
        for name in public_sessions():
            d1 = os.path.join(work, name, 'dos1')
            if name in runs or os.path.exists(os.path.join(d1, 'STATE.OUT')):
                stage = stage_for(public_sessions()[name].get('setup', ''))
                r = segolden('write', name, d1, stage)
                if name in runs:
                    res[name] = 'ok' if r == 0 else 'not written'
    os.makedirs(os.path.join(GOLDEN, 'screens'), exist_ok=True)
    for name in SAVAGE_SESSIONS:
        if only and name not in only:
            continue
        o = os.path.join(work, 'screens', name)
        shutil.rmtree(o, ignore_errors=True)
        os.makedirs(o)
        savage_dos(name, o, timeout)
        meta = dict(screens_meta(name), frames=frame_digests(os.path.join(o, 'dos.bin')))
        open(os.path.join(GOLDEN, 'screens', name + '.json'), 'w').write(json.dumps(meta, indent=1) + '\n')
        res[name] = 'ok (%d frames)' % len(meta['frames'])
    print('\n== golden')
    for n, v in res.items():
        print('  %-24s %s' % (n, v))
    return 0 if all(v.startswith('ok') for v in res.values()) else 1


# ---- the enhancements' sessions ----
# A session with `enhance = "names"` is recorded twice: in DOS like every other (the enhancements
# off: the port must do what DOS does), and in the port with them on, from the same stage and the
# same keys. DOS has no such run, so that recording (format 5: it names the enhancements, and a
# replay turns them on from it) and its golden are the port's own: they keep what an enhancement
# does as it was looked at when it was made.
def enhanced_name(name):
    return 'enhanced/' + name


def enhanced_rec(name):
    return os.path.join(ROOT, 'tests', 'replay', 'enhanced', name, 'session.rec')


def checkpoints_of(name):
    return json.load(open(os.path.join(GOLDEN, name, 'golden.json')))['checkpoints']


def port_record(name, s, out, timeout=600):
    """session NAME played in the port with its `enhance` on: its keys typed as KEYFEED.COM types
    them in DOS (--feed), at DOS's clock (the seed), from its stage; OUT/rec gets RECORD.OUT and
    the dumps, OUT/SAVEGAME the saved game left"""
    shutil.rmtree(out, ignore_errors=True)
    home = os.path.join(out, 'home')
    os.makedirs(home)
    sg = [n for n in os.listdir(gamedata()) if n.upper() == 'SAVEGAME']
    if sg:
        shutil.copytree(os.path.join(gamedata(), sg[0]), os.path.join(home, 'SAVEGAME'))
    shutil.copytree(stage_for(s.get('setup', '')), home, dirs_exist_ok=True)
    os.makedirs(os.path.join(out, 'rec'))
    script = keyfeed.parse_keys(session_keys(s) + ' f9', s.get('feed') or 40, 'bios')
    a = ['--data', gamedata(), '--home', home, '--hidden', '--no-audio', '--game', '--record', os.path.join(out, 'rec'),
         '--date', '1990-01-01', '--enhance', s['enhance'], '--feed', ' '.join('%d:%X' % (g, ax) for g, ax in script)]
    if s.get('args'):
        a += ['--game-args', s['args']]
    r = run_port(port_build(), a, timeout)
    open(os.path.join(out, 'port.log'), 'w').write(r.stdout + r.stderr)
    rec = os.path.join(out, 'rec', 'RECORD.OUT')
    if r.returncode or not os.path.exists(rec):
        print('rp: the port exited with %d, no recording (%s)' % (r.returncode, os.path.join(out, 'port.log')))
        return 1
    shutil.copytree(os.path.join(home, 'SAVEGAME'), os.path.join(out, 'rec', 'SAVEGAME'))
    return 0


def enhanced(only=None, timeout=600):
    """the recordings and goldens of the sessions with `enhance`, from the port: recorded with the
    enhancements on, replayed (they come from the recording), the replay identical to the run
    recorded, and different from DOS's golden of the same keys. Look at the screens after
    (rp.py show build/enhanced-work/NAME/rec/STATE.OUT PNGDIR): the golden keeps what is there"""
    global PORT_FIXES
    PORT_FIXES = None
    res = {}
    for name, s in public_sessions(only).items():
        if 'enhance' not in s:
            continue
        print('\n== %s: --enhance %s' % (name, s['enhance']))
        o = os.path.join(ROOT, 'build', 'enhanced-work', name)
        if port_record(name, s, o, timeout):
            res[name] = 'recording failed'
            continue
        made, stage = os.path.join(o, 'rec', 'RECORD.OUT'), stage_for(s.get('setup', ''))
        rp = os.path.join(o, 'replay')
        if port_replay(made, rp, timeout, stage, s.get('args', '')):
            res[name] = 'the replay failed'
            continue
        if exhume('compare', os.path.join(o, 'rec'), rp, '--same-build') or exhume('saves', os.path.join(o, 'rec'), rp):
            res[name] = 'the replay differs from the run recorded'
            continue
        os.makedirs(os.path.dirname(enhanced_rec(name)), exist_ok=True)
        shutil.copy(made, enhanced_rec(name))
        r = segolden('write', enhanced_name(name), rp, stage, 'port')
        res[name] = 'ok' if r == 0 else 'not written'
        if r == 0 and os.path.exists(os.path.join(GOLDEN, name, 'golden.json')) and \
                checkpoints_of(name) == checkpoints_of(enhanced_name(name)):
            res[name] = 'NOTHING CHANGED: the same as DOS without it'
    print('\n== enhanced')
    for n, v in res.items():
        print('  %-24s %s' % (n, v))
    return 0 if res and all(v == 'ok' for v in res.values()) else 1


def verify_enhanced(name, s, out, timeout):
    """[(what, ok)] for a session with `enhance`: its port recording replayed, identical to its
    golden; and that golden is not DOS's"""
    rec, stage = enhanced_rec(name), stage_for(s.get('setup', ''))
    label = '--enhance ' + s['enhance']
    if not os.path.exists(rec):
        return [(label + ': no recording (rp.py enhanced)', False)]
    o = os.path.join(out, name, 'enhanced')
    ok = port_replay(rec, o, timeout, stage, s.get('args', '')) == 0 and \
        segolden('verify', enhanced_name(name), o, stage) == 0
    if ok:
        os.remove(os.path.join(o, 'STATE.OUT'))
        if checkpoints_of(name) == checkpoints_of(enhanced_name(name)):
            return [(label + ': its golden is DOS\'s: it shows nothing', False)]
    return [(label + ': identical to its golden, not DOS\'s', ok)]


def verify(out, only=None, timeout=1800):
    """the port against the goldens, no DOS needed (the checks of `suite`, with each session's
    golden in place of its DOS recording's dumps):
      - each session with fixes off: identical to its golden (and its `ending`);
      - with its own fix, then --fixes all: different from it (the fault shown), or identical
        for a session without a fix (and with `ending_fixed` at the last cut scene);
      - a session with `enhance`: also its recording made with the enhancements, identical to
        that one's golden (the port's own), which must not be DOS's; one with `enhance_same`:
        its DOS recording with those enhancements on, still identical to DOS's golden;
      - SAVAGE.EXE's screen sessions: every frame's digest the golden's;
      - port-chargen and port-switch: the character DOS makes ([_chargen] objlist_sha1).
    Prints a table; returns 1 if anything is not as expected"""
    global PORT_FIXES, PORT_ENHANCE
    out = os.path.abspath(out)
    results = []
    for name, s in public_sessions(only).items():
        rec, stage = session_rec(name), stage_for(s.get('setup', ''))
        if not os.path.exists(rec):
            results.append((name, 'no recording (rp.py golden)', False))
            continue
        fix, ending = s.get('fix'), s.get('ending')
        fixed_ending = s.get('ending_fixed', ending)
        runs = [('fixes off', None, False, ending)]
        if fix:
            runs.append(('--fixes ' + fix, fix, ending is None, fixed_ending))
        runs.append(('--fixes all', 'all', bool(fix) and ending is None, fixed_ending))
        for label, fixes, expect_differ, end in runs:
            PORT_FIXES = fixes
            o = os.path.join(out, name, fixes or 'off')
            ran = port_replay(rec, o, timeout, stage, s.get('args', '')) == 0
            r = segolden('verify', name, o, stage) if ran else 3
            ok = ran and (r == 1 if expect_differ else r == 0)
            if ok and end:
                ok = check_ending(o, end) == 0
            want = 'differs from the golden' if expect_differ else 'identical to the golden'
            results.append((name, '%s: %s%s' % (label, want, ', ending %s' % end if end else ''), ok))
            if ok:      # the dumps are large; a failed run's stay
                for f in (os.path.join(o, 'STATE.OUT'),):
                    if os.path.exists(f):
                        os.remove(f)
        PORT_FIXES = None
        if 'enhance_same' in s:
            PORT_ENHANCE = s['enhance_same']
            o = os.path.join(out, name, 'enhance')
            ok = port_replay(rec, o, timeout, stage, s.get('args', '')) == 0 and segolden('verify', name, o, stage) == 0
            PORT_ENHANCE = None
            results.append((name, '--enhance %s: identical to the golden' % s['enhance_same'], ok))
            if ok:
                os.remove(os.path.join(o, 'STATE.OUT'))
        if 'enhance' in s:
            results += [(name, what, ok) for what, ok in verify_enhanced(name, s, out, timeout)]
    PORT_FIXES = None
    for name in SAVAGE_SESSIONS:
        if only and name not in only:
            continue
        gp = os.path.join(GOLDEN, 'screens', name + '.json')
        if not os.path.exists(gp):
            results.append((name, 'no golden (rp.py golden)', False))
            continue
        g = json.load(open(gp))
        stale = [k for k, v in screens_meta(name).items() if g.get(k) != v]
        o = os.path.join(out, 'screens', name)
        os.makedirs(o, exist_ok=True)
        savage_port(name, o, timeout)
        got = frame_digests(os.path.join(o, 'port.bin'))
        bad = [i for i, (a, b) in enumerate(zip(g['frames'], got)) if a != b]
        b = open(os.path.join(o, 'port.bin'), 'rb').read()
        for i in bad[:4]:
            frame_png(b[i * FRAME:(i + 1) * FRAME], os.path.join(o, 'frame%03d_port.png' % i))
        ok = not stale and not bad and len(got) == len(g['frames'])
        what = 'stale golden (%s changed)' % ', '.join(stale) if stale else \
            '%d frames identical to the golden' % len(g['frames']) if ok else \
            'frames %s differ, %d against %d' % (bad[:8], len(got), len(g['frames']))
        results.append((name, 'screens: ' + what, ok))
    if not only:
        results.append(('port-chargen', 'the character DOS makes', port_chargen(os.path.join(out, 'chargen')) == 0))
        results.append(('port-switch', 'two program switches, the character DOS makes',
                        port_switch(os.path.join(out, 'switch')) == 0))
    print('\n== verify (%s)' % PORT_VARIANT)
    for name, what, ok in results:
        print('%-24s %-62s %s' % (name, what, 'ok' if ok else 'FAILED'))
    failed = sum(1 for r in results if not r[2])
    print('rp: %d checks, %d failed' % (len(results), failed))
    return 1 if failed else 0


def main():
    global PORT_VARIANT
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    p = sub.add_parser('build'); p.add_argument('--force', action='store_true')
    p = sub.add_parser('chargen'); p.add_argument('--force', action='store_true')
    for name in ('record', 'check'):
        p = sub.add_parser(name)
        p.add_argument('out')
        p.add_argument('--session')
        p.add_argument('--keys')
        p.add_argument('--feed', type=int)
        p.add_argument('--args', help="GAME.EXE's command line (e.g. N: no music card)")
        p.add_argument('--setup', help='changes to the saved game first: SETUPS names, or sesave.py '
                                         'commands separated by ;')
        p.add_argument('--timeout', type=int, default=600)
        if name == 'check':
            p.add_argument('--rec')
    p = sub.add_parser('replay'); p.add_argument('rec'); p.add_argument('out'); p.add_argument('--timeout', type=int, default=600)
    p = sub.add_parser('port'); p.add_argument('rec'); p.add_argument('out'); p.add_argument('--timeout', type=int, default=1800)
    p.add_argument('--fixes', help="the port's fixes on (all, or names): where none is reached, still DOS's run")
    p.add_argument('--ending', help='the session ends at the last cut scene: its ending argument (LA, LT, none)')
    p.add_argument('--video', help='write the replay as this .mp4 too (ffmpeg in the port\'s side; not committed)')
    p = sub.add_parser('suite'); p.add_argument('out', nargs='?', default=os.path.join(ROOT, 'build', 'suite'))
    p.add_argument('--only', nargs='+', help='these sessions only')
    p.add_argument('--dos', action='store_true', help='record each session in DOS again first (rp.py check)')
    p.add_argument('--timeout', type=int, default=1800)
    sub.add_parser('port-dgroup')
    p = sub.add_parser('port-chargen'); p.add_argument('out'); p.add_argument('--timeout', type=int, default=300)
    p = sub.add_parser('port-switch'); p.add_argument('out'); p.add_argument('--timeout', type=int, default=300)
    p = sub.add_parser('savage-screens'); p.add_argument('out'); p.add_argument('--session', default='_chargen')
    p.add_argument('--timeout', type=int, default=600)
    p = sub.add_parser('golden'); p.add_argument('--only', nargs='+', help='these sessions only')
    p.add_argument('--timeout', type=int, default=1800)
    p = sub.add_parser('enhanced'); p.add_argument('--only', nargs='+', help='these sessions only')
    p.add_argument('--timeout', type=int, default=600)
    p = sub.add_parser('verify'); p.add_argument('out', nargs='?', default=os.path.join(ROOT, 'build', 'verify'))
    p.add_argument('--only', nargs='+', help='these sessions only (no port-chargen and port-switch then)')
    p.add_argument('--timeout', type=int, default=1800)
    p = sub.add_parser('port-build')
    p = sub.add_parser('compare'); p.add_argument('a'); p.add_argument('b')
    p = sub.add_parser('show'); p.add_argument('state'); p.add_argument('pngdir', nargs='?')
    p = sub.add_parser('log'); p.add_argument('rec')
    for name in ('port', 'suite', 'verify', 'port-build', 'port-chargen', 'port-switch', 'savage-screens', 'golden', 'enhanced'):
        sub.choices[name].add_argument('--variant', choices=PORT_VARIANTS,
                                       help='the port build (default %s)' % PORT_VARIANT)
    a = ap.parse_args()
    if getattr(a, 'variant', None):
        PORT_VARIANT = a.variant
    if a.cmd == 'golden':
        return golden(a.only, a.timeout)
    if a.cmd == 'enhanced':
        return enhanced(a.only, a.timeout)
    if a.cmd == 'verify':
        return verify(os.path.join(a.out, PORT_VARIANT), a.only, a.timeout)
    if a.cmd == 'port-build':
        print(port_build())
        return 0
    if a.cmd == 'build':
        return build(a.force)
    if a.cmd == 'chargen':
        print(chargen(a.force))
        return 0
    if a.cmd in ('record', 'check'):
        rec = getattr(a, 'rec', None)
        keys, feed, args, setup = a.keys, a.feed, a.args, a.setup
        if not rec and not keys:
            s = session(a.session or 'smoke')
            keys, feed = session_keys(s), feed or s.get('feed', 40)
            args = args if args is not None else s.get('args', '')
            setup = setup if setup is not None else s.get('setup', '')
        feed = feed or 40
        args = args or ''
        setup = setup or ''
        if a.cmd == 'record':
            return record(a.out, keys, feed, a.timeout, args=args, setup=setup)
        return check(a.out, keys, feed, rec, a.timeout, args=args, setup=setup)
    if a.cmd == 'replay':
        return replay(a.rec, a.out, a.timeout)
    if a.cmd == 'port':
        global PORT_FIXES, PORT_VIDEO
        PORT_FIXES = a.fixes
        PORT_VIDEO = a.video
        return port_check(a.rec, a.out, a.timeout, a.ending)
    if a.cmd == 'suite':
        return suite(a.out, a.only, a.dos, a.timeout)
    if a.cmd == 'port-dgroup':
        return port_dgroup()
    if a.cmd == 'port-chargen':
        return port_chargen(a.out, a.timeout)
    if a.cmd == 'port-switch':
        return port_switch(a.out, a.timeout)
    if a.cmd == 'savage-screens':
        return savage_screens(a.out, a.session, a.timeout)
    if a.cmd == 'compare':
        return exhume('compare', a.a, a.b, '--same-build')
    if a.cmd == 'show':
        return exhume('show', a.state, *([a.pngdir] if a.pngdir else []))
    if a.cmd == 'log':
        return exhume('log', a.rec)


if __name__ == '__main__':
    sys.exit(main())
