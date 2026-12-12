#!/bin/sh
# Turns on tools/hooks/ for this clone: pre-commit runs tools/repocheck.py on the tree,
# pre-push runs it with --history. Run once per clone: sh tools/install-hooks.sh
set -e
cd "$(git rev-parse --show-toplevel)"
chmod +x tools/hooks/pre-commit tools/hooks/pre-push
git config core.hooksPath tools/hooks
echo "hooks on: tools/hooks (pre-commit, pre-push)"
