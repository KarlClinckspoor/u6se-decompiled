#!/usr/bin/env python3
"""Make every file-scope declaration of a GAME.EXE function agree with its definition.

    python3 tools/se/declsync.py            print what would change (a diff), write nothing
    python3 tools/se/declsync.py --write    rewrite the files

Each module of SRC/ declares the functions it calls itself (`extern int16 CON_getch();`), and
many of those declarations disagree with the definition in another module: an int16 return where
the definition has none (an implicit int), a parameter list left empty where the definition has
int16 parameters, char * where it takes unsigned char *. Turbo C, where int16 is int and a char
pointer is a char pointer, compiles them all to the same bytes; a host compiler refuses a
declaration that conflicts with the prototype tools/se/mkprotos.py writes from the definition.
So each file-scope declaration of a function defined in SRC/ gets the definition's return type
and parameter list (with its names), and keeps its own storage class and calling-convention
keywords (extern, cdecl, pascal, far). Under Turbo C the types are the same ones, which the gate
(tools/se/sebuild.py) proves.

Not rewritten, and listed instead: a declaration of several names in one statement, one whose
return type has a far or near pointer, and block-scope declarations.
"""
import difflib, os, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import ctok  # noqa: E402
import mkprotos  # noqa: E402

SRC = os.path.join(ROOT, 'SRC')
KEYWORDS = {'extern', 'static', 'cdecl', 'pascal', 'far', 'near', 'huge', 'interrupt', '_cdecl', '_pascal'}
TYPE_SKIP = KEYWORDS | {'register'}


def code_tokens(src):
    return [t for t in ctok.tokenize(src) if t[0] not in ('ws', 'nl', 'comment', 'pp')]


def split_head(head):
    """the tokens of `RET NAME ( PARAMS )` -> (keyword tokens, return-type tokens, name, params
    tokens without the parentheses), or None"""
    depth = 0
    for i, t in enumerate(head):
        if t[1] == '(' and depth == 0 and i > 0 and t[0] == 'punct' and head[i - 1][0] == 'id':
            name = head[i - 1][1]
            j, d = i, 0
            for j in range(i, len(head)):
                if head[j][1] == '(':
                    d += 1
                elif head[j][1] == ')':
                    d -= 1
                    if d == 0:
                        break
            pre = head[:i - 1]
            kws = [t for t in pre if t[1] in KEYWORDS]
            ret = [t for t in pre if t[1] not in TYPE_SKIP]
            return kws, ret, name, head[i + 1:j], (i - 1, j)
        if t[1] == '(':
            depth += 1
        elif t[1] == ')':
            depth -= 1
    return None


def norm_params(toks):
    """the parameter types, names dropped: a list of strings ([] for none, () and (void) alike)"""
    if not toks:
        return []
    out, cur = [], []
    for t in toks + [('punct', ',', 0, 0)]:
        if t[1] == ',':
            words = [x[1] for x in cur if x[1] not in ('far', 'near', 'huge', 'register', 'const')]
            if len(words) > 1 and re.match(r'[A-Za-z_]\w*$', words[-1]) and words[-1] not in (
                    'int', 'char', 'short', 'long', 'unsigned', 'signed', 'void', 'int16', 'uint16', 'int32', 'uint32'):
                if not (len(words) == 2 and words[0] in ('struct', 'union', 'enum')):
                    words = words[:-1]            # a parameter's name
            out.append(' '.join(words))
            cur = []
        else:
            cur.append(t)
    if out == ['void']:
        out = []
    return out


def definitions():
    """{name: (return text, params text, return words, param types)} of every function SRC/ defines"""
    defs = {}
    for fn in sorted(os.listdir(SRC)):
        if not fn.endswith('.c') or fn in mkprotos.SKIP:
            continue
        s = open(os.path.join(SRC, fn), encoding='latin-1').read()
        for head in mkprotos.definitions(s):
            if head and head[0][1] == 'static':
                continue
            sp = split_head(head)
            if not sp:
                continue
            kws, ret, name, params, _ = sp
            defs[name] = (' '.join(t[1] for t in ret), mkprotos.render(params),
                          [t[1] for t in ret], norm_params(params), fn)
    return defs


def file_scope_decls(src):
    """yield (tokens of a file-scope declaration statement ending in ';') for statements that
    hold a '(' (function declarations), outside any braces"""
    toks = code_tokens(src)
    depth = 0
    start = 0
    paren = 0
    for i, t in enumerate(toks):
        v = t[1]
        if v == '{':
            depth += 1
        elif v == '}':
            depth -= 1
            if depth == 0:
                start = i + 1
        elif v == '(':
            paren += 1
        elif v == ')':
            paren -= 1
        elif v == ';' and depth == 0 and paren == 0:
            stmt = toks[start:i + 1]
            start = i + 1
            if any(x[1] == '(' for x in stmt) and not any(x[1] == '=' for x in stmt):
                yield stmt


def main():
    write = '--write' in sys.argv[1:]
    defs = definitions()
    listed, changed_files, nchanges = [], 0, 0
    for fn in sorted(os.listdir(SRC)):
        if not fn.endswith(('.c', '.h')):
            continue
        p = os.path.join(SRC, fn)
        s = open(p, encoding='latin-1', newline='').read()
        edits = []                                    # (start, end, text)
        for stmt in file_scope_decls(s):
            sp = split_head(stmt[:-1])
            if not sp:
                continue
            kws, ret, name, params, (ni, pj) = sp
            if name not in defs or (stmt[0][1] == 'typedef'):
                continue
            if any(x[1] == ',' for x in stmt[pj + 1:-1]):
                listed.append('%s: several names in one declaration (%s): by hand' % (fn, name))
                continue
            dret, dparams, dretw, dtypes, dfile = defs[name]
            retw = [t[1] for t in ret]
            ptypes = norm_params(params)
            ret_bad = [w for w in retw if w != 'int'] != [w for w in dretw if w != 'int'] or \
                (('*' in retw) != ('*' in dretw))
            par_bad = ptypes != dtypes
            if not ret_bad and not par_bad:
                continue
            if any(t[1] in ('far', 'near', 'huge') for t in stmt[:ni]) and ret_bad and '*' in retw + dretw:
                listed.append('%s: %s returns a far/near pointer: by hand' % (fn, name))
                continue
            if ret_bad:
                # the tokens before the name: keep the keywords in their order, put the definition's
                # return type after them
                a = stmt[0][2]
                b = stmt[ni][2]
                kw = ' '.join(t[1] for t in stmt[:ni] if t[1] in KEYWORDS)
                text = (kw + ' ' if kw else '') + (dret + ' ' if dret else '')
                edits.append((a, b, text))
            if par_bad:
                a = stmt[ni + 1][3]                   # after '('
                b = stmt[pj][2]                       # before ')'
                edits.append((a, b, dparams if dparams else 'void' if dtypes == [] and ptypes else dparams))
        if not edits:
            continue
        new = s
        for a, b, text in sorted(edits, reverse=True):
            new = new[:a] + text + new[b:]
        if new != s:
            changed_files += 1
            nchanges += len(edits)
            if write:
                open(p, 'w', encoding='latin-1', newline='').write(new)
            else:
                sys.stdout.writelines(difflib.unified_diff(s.splitlines(True), new.splitlines(True),
                                                           'SRC/' + fn, 'SRC/' + fn, n=0))
    for l in listed:
        print('listed: ' + l)
    print('%s %d edits in %d files' % ('wrote' if write else 'would make', nchanges, changed_files))


if __name__ == '__main__':
    main()
