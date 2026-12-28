"""Golden references for Savage Empire's sessions: Exhume's golden.json (exhume/tools/golden.py),
with this project's additions. tools/se/rp.py's `golden` and `verify` run it; it is a process of
its own because Exhume's tools read exhume.toml when they are imported. Ultima VI's
tools/u6golden.py is the model.

    python3 tools/se/segolden.py write NAME DOSRUN STAGE [port]
        write tests/replay/golden/NAME/golden.json from DOSRUN (a DOS replay's directory, which
        rp.py has compared with a second one: identical), the session starting from STAGE; with
        port, a session of the port's enhancements (NAME enhanced/...), from the port's replay
    python3 tools/se/segolden.py verify NAME RUN STAGE [KIND]
        compare RUN (a port replay's directory, or a DOS one with KIND dos) with the golden;
        exit 1 with the differences, 2 when the golden is missing or stale
    python3 tools/se/segolden.py slots PAIR ...
        add to tests/replay/golden/segslots.json the words where far segments are kept, from
        each PAIR, DOSRUN+PORTRUN (the same session in DOS and in the port)

The additions to Exhume's golden:
- **The stage.** Each session starts from its own saved game (rp.py's stage_for: the character
  with the session's `setup` applied). The golden keeps the SHA-256 of every file of that stage,
  and a golden whose stage has changed is stale, as one whose recording has.
- **The far segments' slots** (golden/segslots.json): the words of the dump sections where a far
  pointer's segment is kept. Exhume's replay.py compare finds them between two dumps; a golden
  has only one, so canon replaces each listed word with the far block it names. They come from
  DOS and port runs of the sessions (`slots`). The lists' SHA-256 (in one JSON form, so a
  checkout's line ends do not change it) is kept, and a golden made with other lists is stale.
- **Checkpoints without SEGS** are given the run's first SEGS, as replay.py's compare pairs them.

The saved games compare whole: a DOS run's SAVEGAME is the game folder's with the stage over it
and what the session wrote, and so is the port's (rp.py's port_replay stages its home the same
way). Everything else is golden.py's: a BLAKE2b-64 digest of each dump section at each
checkpoint, the masks of exhume.toml applied, the recording's SHA-256 and the replay DOS build's.
No game data and no dump is kept.
"""
import hashlib, json, os, sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.argv[1:1] = ['--config', os.path.join(ROOT, 'exhume.toml')]   # read by golden.py's import
sys.path.insert(0, os.path.join(ROOT, 'exhume', 'tools'))
import golden as G                                                   # noqa: E402

R = G.R
del sys.argv[1:3]

SLOTS = os.path.join(G.GOLDEN, 'segslots.json')


def slots_digest(slots):
    """the lists' digest, not the file's: a checkout's line ends (CRLF on Windows) leave it alone"""
    return hashlib.sha256(json.dumps(slots, sort_keys=True, separators=(',', ':')).encode()).hexdigest()


SLOTS_DIGEST = None
if os.path.exists(SLOTS):
    _slots = json.load(open(SLOTS))['slots']
    G.SEG_SLOTS = {R._sec(k): tuple(v) for k, v in _slots.items()}
    SLOTS_DIGEST = slots_digest(_slots)

def canon(ck):
    """golden.py's canon, but a slot word naming far block 0 is taken as 0. In the port that
    block's segment is 0 (SEGS' first word), so a slot's every zero would name it there and not
    in DOS, where it is DGROUP's paragraph; replay.py's compare, which pairs two dumps, never
    meets this, since it skips equal words. So a pointer to block 0 and a zero digest alike
    (Ultima VI's u6golden.py)."""
    out = {}
    segs = ck['secs'].get('SEGS')
    for tag, x in ck['secs'].items():
        if tag in ('NULL', 'SEGS'):
            continue
        b = bytearray(x)
        for t, lo, hi, _ in R.ALWAYS + R.CROSS:
            if t == tag:
                b[lo:hi] = bytes(len(b[lo:hi]))
        for lo, hi in R.string_junk(tag, x):
            b[lo:hi] = bytes(len(b[lo:hi]))
        ids = []
        for off in G.SEG_SLOTS.get(tag, ()):
            if segs and off + 2 <= len(b):
                i = G.seg_identity(b[off] | b[off + 1] << 8, segs)
                if i == 'S0':
                    b[off:off + 2] = b'\0\0'
                elif i:
                    ids.append('%X=%s' % (off, i))
                    b[off:off + 2] = b'\0\0'
        h = hashlib.blake2b(bytes(b), digest_size=8)
        if ids:
            h.update(';'.join(ids).encode())
        out[tag.strip()] = h.hexdigest()
    return out


G.canon = canon

_read_dump = R.read_dump


def read_dump(d):
    """replay.py's read_dump, with a checkpoint that has no SEGS given the run's first SEGS"""
    cks = _read_dump(d)
    first = next((c['secs']['SEGS'] for c in cks if c['secs'].get('SEGS')), None)
    if first:
        for c in cks:
            if not c['secs'].get('SEGS'):
                c['secs']['SEGS'] = first
    return cks


R.read_dump = read_dump


def files_sha(d):
    """{relative path (upper case, /): SHA-256} of every file under d"""
    out = {}
    for top, _, names in os.walk(d):
        for n in names:
            p = os.path.join(top, n)
            out[os.path.relpath(p, d).replace(os.sep, '/').upper()] = G.sha256(p)
    return dict(sorted(out.items()))


def write(name, run, stage, backend='dosbox-x'):
    meta = G.golden_meta(name, run, backend, None)
    if backend == 'port':     # a session with enhancements: DOS has no such run
        meta['dos'] = None
        meta['made_by'] = 'the port (rp.py enhanced): its recording names the enhancements it was played with'
    meta['se_stage'] = {'files': files_sha(stage)}
    meta['segslots_sha256'] = SLOTS_DIGEST
    n = G.write_golden(name, run, meta)
    print('segolden: %s: %d checkpoints, %d saved-game files' % (name, n, len(meta['saves'])))
    return 0


def verify(name, run, stage, kind='port'):
    g = G.load_golden(name)
    if not g:
        print('segolden: %s: no golden (rp.py golden --only %s)' % (name, name))
        return 2
    bad = [why for fatal, why in G.stale(name, g) if fatal]
    if (g.get('se_stage') or {}).get('files') != files_sha(stage):
        bad.append('the session\'s stage (its setup, or the character) has changed since the golden was made')
    if g.get('segslots_sha256') != SLOTS_DIGEST:
        bad.append('golden/segslots.json has changed since the golden was made (rp.py golden)')
    if bad:
        for why in bad:
            print('segolden: %s: stale: %s' % (name, why))
        return 2
    flag = G.build_flag(g)
    if flag:
        print('segolden: %s: note: %s' % (name, flag))
    ok, lines = G.compare_golden(name, g, run, kind)
    for line in lines:
        print('segolden: %s: %s' % (name, line))
    print('segolden: %s: %s' % (name, 'identical to the golden (%d checkpoints, saves)' % len(g['checkpoints'])
                                if ok else 'DIFFERENT from the golden'))
    return 0 if ok else 1


def slots(pairs):
    """the words where DOS has one far block's segment and the port the same block's (replay.py's
    segment_words), by section, over every checkpoint of every pair, added to segslots.json"""
    found = {}
    if os.path.exists(SLOTS):
        found = {k: set(v) for k, v in json.load(open(SLOTS)).get('slots', {}).items()}
    for p in pairs:
        dosdir, portdir = p.split('+', 1)
        a, b = read_dump(dosdir), read_dump(portdir)
        for ca, cb in zip(a, b):
            if ca['kind'] != cb['kind'] or ca['n'] != cb['n']:
                break
            sa, sb = ca['secs'].get('SEGS'), cb['secs'].get('SEGS')
            if not sa or not sb:
                continue
            for tag, x in ca['secs'].items():
                if tag in ('NULL', 'SEGS') or tag not in cb['secs']:
                    continue
                for lo, _ in R.segment_words(x, cb['secs'][tag], sa, sb):
                    found.setdefault(tag.strip(), set()).add(lo)
    out = {k: sorted(v) for k, v in sorted(found.items())}
    os.makedirs(G.GOLDEN, exist_ok=True)
    open(SLOTS, 'w').write(json.dumps({
        'about': 'the dump words where far segments are kept (tools/se/segolden.py slots); canon '
                 'replaces each with the far block it names', 'slots': out}, indent=1) + '\n')
    print('segolden: %s: %s' % (os.path.relpath(SLOTS, ROOT), ', '.join('%s %d' % (k, len(v)) for k, v in out.items())))
    return 0


def main(a):
    if len(a) >= 4 and a[0] == 'write':
        return write(a[1], os.path.abspath(a[2]), os.path.abspath(a[3]), *a[4:5])
    if len(a) >= 4 and a[0] == 'verify':
        return verify(a[1], os.path.abspath(a[2]), os.path.abspath(a[3]), a[4] if len(a) > 4 else 'port')
    if len(a) >= 2 and a[0] == 'slots':
        return slots(a[1:])
    sys.exit(__doc__)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
