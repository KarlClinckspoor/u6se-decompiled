"""Run DOS batch files in a headless DOSBox (or DOSBox-X) on a scratch C: drive.

A snap DOSBox-X (Ubuntu, CI) hangs headless unless started with -defaultconf -fastlaunch, and has a
private /tmp: run adds the options, and this module puts the process's temporary folders under the
home folder (~/tmp), where the snap can see them (Ultima VI's tools/gate.py)."""
import os, shutil, subprocess, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
TOOLS = os.environ.get('SE_DOSTOOLS') or os.path.join(ROOT, 'tools')


def dosbox():
    """SE_DOSBOX, else DOSBox-X or DOSBox on the PATH, else the GOG release's DOSBox (gamedata/DOSBOX)."""
    gog = os.path.join(ROOT, 'gamedata', 'DOSBOX', 'DOSBox.exe')
    return (os.environ.get('SE_DOSBOX') or shutil.which('dosbox-x') or shutil.which('dosbox')
            or (gog if os.path.exists(gog) else 'dosbox'))


def is_snap(db):
    return os.name != 'nt' and (db.startswith('/snap/') or os.path.realpath(db).startswith('/snap/'))


if is_snap(dosbox()):
    tempfile.tempdir = os.path.expanduser('~/tmp')
    os.makedirs(tempfile.tempdir, exist_ok=True)


def crlf(src, dst):
    b = open(src, 'rb').read().replace(b'\r\n', b'\n').replace(b'\n', b'\r\n')
    open(dst, 'wb').write(b)


def run(cdir, lines, timeout=1800):
    """Write lines to cdir/RUN.BAT and run it with cdir mounted as C:."""
    open(os.path.join(cdir, 'RUN.BAT'), 'w', newline='').write('\r\n'.join(['@echo off'] + lines) + '\r\n')
    conf = os.path.join(cdir, '..', 'dosbox.conf')
    open(conf, 'w').write('[sdl]\noutput=surface\n[dosbox]\nmemsize=16\n[cpu]\ncycles=max\n'
                          '[autoexec]\nmount c "%s"\nc:\ncall \\RUN.BAT\nexit\n' % os.path.abspath(cdir))
    env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
    db = dosbox()
    args = [db, '-conf', conf, '-noconsole'] if 'dosbox-x' not in os.path.basename(db).lower() \
        else [db] + (['-defaultconf', '-fastlaunch'] if is_snap(db) else []) + ['-conf', conf, '-nogui', '-exit']
    subprocess.run(args, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=timeout)


def install_tools(cdir, masm=True):
    """Copy Turbo C++ 1.00 (tools/tcpp100) to C:\\TC and MASM 3.0 to C:\\TC\\MASM.EXE."""
    tc = os.path.join(TOOLS, 'tcpp100')
    if not os.path.isdir(tc):
        raise SystemExit('tools/tcpp100 missing: run python3 tools/se/setup.py')
    shutil.copytree(tc, os.path.join(cdir, 'TC'))
    if masm:
        mdir = os.path.join(TOOLS, 'masm300')
        exe = [n for n in os.listdir(mdir) if n.upper() == 'MASM.EXE']
        if exe:
            shutil.copy(os.path.join(mdir, exe[0]), os.path.join(cdir, 'TC', 'MASM.EXE'))
        else:
            img = [n for n in os.listdir(mdir) if n.lower().endswith('.img')][0]
            subprocess.run(['mcopy', '-o', '-i', os.path.join(mdir, img), '::MASM.EXE',
                            os.path.join(cdir, 'TC', 'MASM.EXE')], check=True)
