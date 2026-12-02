#!/bin/sh
# CI: unpack the private assets (tools/se/makebundle.sh's bundle) at the repository's root:
# gamedata/SAVAGE, tools/tcpp100, tools/tcpp101, tools/masm300, and the character in
# build/dos/stage/. The age secret key comes in SE_ASSETS_AGE_KEY and reaches age on its standard
# input, never a file. Every file is checked against SHA256SUMS; only the count is printed.
#
#     SE_ASSETS_AGE_KEY=... sh tools/se/ci-assets.sh BUNDLE
set -e
BUNDLE=$1
[ -f "$BUNDLE" ] || { echo "ci-assets: no bundle $BUNDLE"; exit 2; }
[ -n "$SE_ASSETS_AGE_KEY" ] || { echo "ci-assets: SE_ASSETS_AGE_KEY is not set"; exit 2; }
AGE=$(command -v age || true)
[ -n "$AGE" ] || [ ! -x "$LOCALAPPDATA/Microsoft/WinGet/Links/age.exe" ] || AGE="$LOCALAPPDATA/Microsoft/WinGet/Links/age.exe"
[ -n "$AGE" ] || { echo "ci-assets: age not found"; exit 2; }
top=$(git rev-parse --show-toplevel)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
printf '%s\n' "$SE_ASSETS_AGE_KEY" | "$AGE" -d -i - "$BUNDLE" | tar -xzf - -C "$tmp"
if command -v sha256sum >/dev/null; then SUM="sha256sum"; else SUM="shasum -a 256"; fi   # macOS: shasum
(cd "$tmp" && $SUM --quiet -c SHA256SUMS) || { echo "ci-assets: a file does not match SHA256SUMS"; exit 1; }
echo "ci-assets: $(wc -l < "$tmp/SHA256SUMS") files checked"
mkdir -p "$top/gamedata" "$top/tools"
rm -rf "$top/gamedata/SAVAGE" "$top/tools/tcpp100" "$top/tools/tcpp101" "$top/tools/masm300"
mv "$tmp/gamedata/SAVAGE" "$top/gamedata/SAVAGE"
mv "$tmp/tools/tcpp100" "$tmp/tools/tcpp101" "$tmp/tools/masm300" "$top/tools/"
# the character (rp.py chargen accepts it by its sha1, so no DOSBox-X is needed for the stages)
mkdir -p "$top/build/dos/stage/SAVEGAME"
mv "$tmp/character/OBJLIST" "$top/build/dos/stage/SAVEGAME/OBJLIST"
