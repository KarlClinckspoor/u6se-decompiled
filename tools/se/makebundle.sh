#!/bin/sh
# The CI's private assets as one encrypted file (exhume/docs/ci-bundle.md; Ultima VI's
# tools/makebundle.sh): your copy of the game (gamedata/SAVAGE), the original toolchain
# (tools/tcpp100, tools/tcpp101, tools/masm300) at their paths in this repository, and the
# character every session starts from, with MANIFEST.txt and SHA256SUMS, tar.gz'ed and encrypted
# with age to the CI's public key. Nothing in it is readable without the age secret key (the
# repository secret SE_ASSETS_AGE_KEY). Commit the one file it writes to the private storage
# repository (KarlClinckspoor/u6port_testing, beside Ultima VI's); tools/se/ci-assets.sh
# unpacks it in CI.
#
#     sh tools/se/makebundle.sh [OUT]        # default ~/se-ci-assets.tar.gz.age
#
# SE_AGE_RECIPIENT overrides the public key below (Savage Empire's CI key, its secret half in
# ~/.config/age/se-ci-key.txt and SE_ASSETS_AGE_KEY; age-keygen -y KEYFILE prints a key's).
set -e
RECIPIENT=${SE_AGE_RECIPIENT:-age1lv47luhtfd7jj2jxm8jgn2gy2utj7j3fcm2tck9ryjfu5fc8fp4qan8e8y}
OUT=${1:-$HOME/se-ci-assets.tar.gz.age}
AGE=$(command -v age || true)
[ -n "$AGE" ] || [ ! -x "$LOCALAPPDATA/Microsoft/WinGet/Links/age.exe" ] || AGE="$LOCALAPPDATA/Microsoft/WinGet/Links/age.exe"
[ -n "$AGE" ] || { echo "makebundle: age not found (winget install FiloSottile.age, or your package manager)"; exit 2; }
top=$(git rev-parse --show-toplevel)
cd "$top"
for d in gamedata/SAVAGE tools/tcpp100 tools/tcpp101 tools/masm300; do
	[ -d "$d" ] || { echo "makebundle: $d is missing"; exit 2; }
done
[ -f build/dos/stage/SAVEGAME/OBJLIST ] || { echo "makebundle: no character (python tools/se/rp.py chargen)"; exit 2; }
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/gamedata" "$tmp/tools" "$tmp/character"
cp -r gamedata/SAVAGE "$tmp/gamedata/"
cp -r tools/tcpp100 tools/tcpp101 tools/masm300 "$tmp/tools/"
cp build/dos/stage/SAVEGAME/OBJLIST "$tmp/character/OBJLIST"
{
	printf 'The Savage Empire decompilation: the CI'"'"'s private assets (tools/se/makebundle.sh, %s).\n' "$(date -u +%Y-%m-%d)"
	printf 'gamedata/SAVAGE/  the owner'"'"'s copy of the game (GAME.EXE, SAVAGE.EXE and the data files)\n'
	printf 'tools/tcpp100/    Turbo C++ 1.00, tools/tcpp101/ Turbo C++ 1.01, tools/masm300/ MASM 3.00,\n'
	printf '                  as tools/se/sebuild.py expects them\n'
	printf 'character/OBJLIST the character every session starts from (rp.py chargen'"'"'s, [_chargen] objlist_sha1),\n'
	printf '                  so that CI makes the stages without running SAVAGE.EXE in DOSBox-X\n'
	printf 'Unpacked at the repository'"'"'s root by tools/se/ci-assets.sh, which checks SHA256SUMS.\n'
} > "$tmp/MANIFEST.txt"
(cd "$tmp" && find gamedata tools character MANIFEST.txt -type f | LC_ALL=C sort | xargs -d '\n' sha256sum > SHA256SUMS)
(cd "$tmp" && tar -czf - gamedata tools character MANIFEST.txt SHA256SUMS) | "$AGE" -r "$RECIPIENT" -o "$OUT"
echo "makebundle: $OUT ($(wc -c < "$OUT") bytes, $(wc -l < "$tmp/SHA256SUMS") files)"
