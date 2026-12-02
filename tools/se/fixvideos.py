#!/usr/bin/env python3
"""Side-by-side videos of the port's fixes (docs/port/FIXES.md), with sound: the fix off (as in
DOS) on the left, on to the right; in the sound, the fix-off run in the left channel, the fix-on
run in the right.

    python tools/se/fixvideos.py [OUT] [--only NAME ...]      (default OUT: build/videos)

Each fix's two runs are made with the port's --video (runtime/wou/video.c: the music rendered in step
with the frames), from these sources:
  - a replay session (tests/replay/sessions.toml): its DOS recording, build/ck_SESSION/rec (made
    with `rp.py check` when missing), replayed in the port with the fix off, then on;
  - SAVAGE.EXE's ending (the last cut scene's exec): run live with the command line the
    ending-tristia replays logged, a space every 15 of its key polls (a few seconds a page);
  - GAME.EXE started without a character (fix SE-002): live, a key for "You must first create a
    character", then [_chargen]'s keys in SAVAGE.EXE, then the GAME.EXE after it;
  - SAVAGE.EXE's main menu (fix SE-010): live, MENU_ARGS, a wait there, then [_chargen]'s keys.
Under --video, a key SAVAGE.EXE reads with getch alone waits out its gap (port/savage/srun.c).
The sessions that begin with the opening conversation are cut where it ends (OPENING_END), the
same in all of them. The runs go to OUT/src, the videos to OUT/SE-NNN-name.mp4 (build/ is not
committed). Needs ffmpeg where this script runs and where the port runs (WSL on Windows).
"""
import argparse, os, shutil, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import rp  # noqa: E402

OPENING_END = 154.0     # the opening (the conversation with Intanya, the same keys) ends at 155.6 s
ENDING_GAP = 15         # SAVAGE.EXE's key polls between the ending's spaces
ENDING_ARGS = 'vMa D00 B00 Y00 %s'      # the ending-tristia runs' exec (port.log's "ending:" line)
MENU_ARGS = 'vMa X'     # SAVAGE.EXE's configuration as GAME.EXE gives it, X: straight to the menu
MENU_WAIT = 320         # key polls at the main menu before [_chargen]'s first key (25 ms each: 8 s)

# (name, title, off sources, on sources); a source: ('replay', session, start), ('ending', LA|LT),
# ('ems',). The fix's own name (FIXES.md) is the name's part after SE-NNN-.
VIDEOS = [
    ('SE-001-tristia-ending', 'Tristia chosen over Aiela: the last battle, then the ending',
     [('replay', 'ending-tristia', OPENING_END), ('ending', 'LA')],
     [('replay', 'ending-tristia', OPENING_END), ('ending', 'LT')]),
    ('SE-002-ems-release', 'music after creating a character from the game',
     [('ems',)], [('ems',)]),
    ('SE-003-explosive-fuse', 'a thrown grenade\'s fuse', [('replay', 'explosive-fuse', OPENING_END)], None),
    ('SE-005-weight-255', 'a stack weighing exactly 255', [('replay', 'inventory', OPENING_END)], None),
    ('SE-006-dismiss-active', 'a companion dismissed in combat', [('replay', 'dismiss-active', OPENING_END)], None),
    ('SE-007-archer-ammo', 'Triolo with a bow and no arrows', [('replay', 'archer-ammo', OPENING_END)], None),
    ('SE-008-full-object-table', 'the object table full as areas load',
     [('replay', 'full-object-table-seen', OPENING_END)], None),
    ('SE-009-orchid-xp', 'hitting a carnivorous orchid (watch Exper)', [('replay', 'orchid-xp', OPENING_END)], None),
    ('SE-010-menu-music', 'SAVAGE.EXE\'s main menu and character creation, then the ending (listen)',
     [('menu',), ('ending', 'LA')], None),
]

FONTS = ['C:/Windows/Fonts/arialbd.ttf', '/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf']


def port_path(p):
    """a path as the port's side names it"""
    return rp.wsl_path(p) if rp.on_wsl_side() else p


def film_replay(session, fix, out):
    """the session's DOS recording replayed in the port, with fix on (or None), filmed to out"""
    rec = os.path.join(ROOT, 'build', 'ck_' + session, 'rec', 'RECORD.OUT')
    if not os.path.exists(rec):
        print('fixvideos: no recording of %s: rp.py check' % session)
        if subprocess.run([sys.executable, os.path.join(HERE, 'rp.py'), 'check',
                           os.path.join(ROOT, 'build', 'ck_' + session), '--session', session]).returncode:
            sys.exit('fixvideos: rp.py check %s failed' % session)
    rp.PORT_FIXES, rp.PORT_VIDEO = fix, out
    rp.port_replay(rec, out + '.run')
    rp.PORT_FIXES = rp.PORT_VIDEO = None


def live_home(work):
    """a live run's folder: work/home with the game folder's saved game; (the port, the home)"""
    exe = rp.port_build()
    shutil.rmtree(work, ignore_errors=True)
    home = os.path.join(work, 'home')
    os.makedirs(home)
    sg = [x for x in os.listdir(rp.gamedata()) if x.upper() == 'SAVEGAME']
    shutil.copytree(os.path.join(rp.gamedata(), sg[0]), os.path.join(home, 'SAVEGAME'))
    return exe, home


def film_ending(ending, fix, out):
    """SAVAGE.EXE's ending with ENDING_ARGS % ending, from the character's saved game"""
    work = out + '.run'
    exe, home = live_home(work)
    shutil.copytree(rp.chargen(), home, dirs_exist_ok=True)
    s = rp.session('_ending', private=True)
    a = ['--data', rp.gamedata(), '--home', home, '--hidden', '--game-args', ENDING_ARGS % ending,
         '--date', '%s %s' % (s['date'], s['time']), '--exit-on-exec',
         '--feed-dos', ' '.join('%d:20' % ENDING_GAP for _ in range(17)),
         '--video', port_path(os.path.join(work, 'v.mp4'))]
    if fix:
        a += ['--fixes', fix]
    r = rp.run_port(exe, a, 600)
    open(os.path.join(work, 'port.log'), 'w').write(r.stdout + r.stderr)
    shutil.move(os.path.join(work, 'v.mp4'), out)


def film_menu(fix, out):
    """SAVAGE.EXE started for a new game (MENU_ARGS: no title or introduction): the main menu,
    MENU_WAIT key polls there, then [_chargen]'s keys, up to its exec of GAME.EXE"""
    work = out + '.run'
    exe, home = live_home(work)
    s = rp.session('_chargen', private=True)
    keys = list(rp.keyfeed.parse_keys(s['keys'], s.get('gap', 30)))
    keys[0] = (MENU_WAIT, keys[0][1])
    a = ['--data', rp.gamedata(), '--home', home, '--hidden', '--game-args', MENU_ARGS,
         '--date', '%s %s' % (s['date'], s['time']), '--exit-on-exec',
         '--feed-dos', ' '.join('%d:%x' % k for k in keys),
         '--video', port_path(os.path.join(work, 'v.mp4'))]
    if fix:
        a += ['--fixes', fix]
    r = rp.run_port(exe, a, 600)
    open(os.path.join(work, 'port.log'), 'w').write(r.stdout + r.stderr)
    shutil.move(os.path.join(work, 'v.mp4'), out)


def film_ems(fix, out):
    """GAME.EXE without a character, SAVAGE.EXE's character creation, the GAME.EXE after it"""
    work = out + '.run'
    exe, home = live_home(work)
    s = rp.session('_chargen', private=True)
    feed = ' '.join('%d:%x' % (g, v) for g, v in rp.keyfeed.parse_keys(s['keys'], s.get('gap', 30)))
    a = ['--data', rp.gamedata(), '--home', home, '--hidden', '--game',
         '--date', '%s %s' % (s['date'], s['time']), '--run-ms', '150000', '--keys', '3000:space',
         '--feed-dos', feed, '--video', port_path(os.path.join(work, 'v.mp4'))]
    if fix:
        a += ['--fixes', fix]
    r = rp.run_port(exe, a, 600)
    open(os.path.join(work, 'port.log'), 'w').write(r.stdout + r.stderr)
    shutil.move(os.path.join(work, 'v.mp4'), out)


def film(src, fix, out):
    if os.path.exists(out):
        return
    if src[0] == 'replay':
        film_replay(src[1], fix, out)
    elif src[0] == 'ending':
        film_ending(src[1], fix, out)
    elif src[0] == 'menu':
        film_menu(fix, out)
    else:
        film_ems(fix, out)


def duration(f):
    return float(subprocess.run(['ffprobe', '-v', 'error', '-show_entries', 'format=duration', '-of',
                                 'csv=p=0', f], capture_output=True, text=True).stdout)


def esc(t):
    return t.replace('\\', '\\\\').replace(':', '\\:').replace("'", '\u2019')


def compose(name, title, sides, out):
    """sides: [(label, [(file, start)])]: side by side, the sound of the first left, the second right"""
    font = next((f for f in FONTS if os.path.exists(f)), None)
    ff = "fontfile='%s':" % font.replace(':', '\\:') if font else ''
    args, filt, idx, lens = ['ffmpeg', '-v', 'error', '-y'], [], 0, []
    for label, parts in sides:
        n = len(parts)
        for f, start in parts:
            args += ['-ss', str(start), '-i', f]
        tags = ''.join('[%d:v][%d:a]' % (idx + k, idx + k) for k in range(n))
        filt.append('%sconcat=n=%d:v=1:a=1[cv%d][ca%d]' % (tags, n, len(lens), len(lens)))
        lens.append(sum(duration(f) - start for f, start in parts))
        idx += n
    longest = max(lens) + 2
    for k, (label, _) in enumerate(sides):
        filt.append("[cv%d]fps=1193182/65536,tpad=stop_mode=clone:stop_duration=%.2f,drawtext=%stext='%s':"
                    "x=12:y=12:fontsize=24:fontcolor=white:box=1:boxcolor=black@0.65:boxborderw=6[v%d]"
                    % (k, longest - lens[k], ff, esc(label), k))
        filt.append('[ca%d]aresample=44100,pan=mono|c0=c0,apad[a%d]' % (k, k))
    filt.append("[v0][v1]hstack,pad=iw:ih+44:0:44:black,drawtext=%stext='%s':x=12:y=10:fontsize=24:"
                "fontcolor=white[o]" % (ff, esc(title)))
    filt.append('[a0][a1]join=inputs=2:channel_layout=stereo[ao]')
    args += ['-filter_complex', ';'.join(filt), '-map', '[o]', '-map', '[ao]', '-t', '%.2f' % longest,
             '-c:v', 'libx264', '-pix_fmt', 'yuv420p', '-crf', '22', '-c:a', 'aac', '-b:a', '160k', out]
    r = subprocess.run(args, capture_output=True, text=True)
    if r.returncode:
        sys.exit('fixvideos: ffmpeg failed for %s:\n%s' % (name, r.stderr[-1500:]))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('out', nargs='?', default=os.path.join(ROOT, 'build', 'videos'))
    ap.add_argument('--only', nargs='+', help='these videos only (SE-NNN or the whole name)')
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    src = os.path.join(out, 'src')
    os.makedirs(src, exist_ok=True)
    for name, title, off, on in VIDEOS:
        if a.only and not any(name == o or name.startswith(o + '-') for o in a.only):
            continue
        fix = name.split('-', 2)[2]
        on = on or off
        sides = []
        for label, srcs, f in (('Fix off (as in DOS)', off, None), ('Fix on', on, fix)):
            parts = []
            for s in srcs:
                tag = '-'.join(str(x) for x in s[:2]) + '-' + (f or 'off')
                path = os.path.join(src, tag + '.mp4')
                film(s, f, path)
                parts.append((path, s[2] if s[0] == 'replay' else 0))
            sides.append((label, parts))
        dest = os.path.join(out, name + '.mp4')
        compose(name, '%s  %s: %s' % (name[:6], fix, title), sides, dest)
        print('fixvideos: %s (%.0f s)' % (dest, duration(dest)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
