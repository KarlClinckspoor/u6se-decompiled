# Rules for agents working in this repository

## Run the repository check before every commit and every push

This repository is public and must never hold the game's files or anyone's toolchain: no DOS
executables, objects or libraries, none of the game's data files (by extension or by name),
nothing exported from the game's data, and no file from the compilers or SDKs used to build
it (Turbo C++ 1.0, MASM 3.0, TASM, TLINK). `tools/repocheck.py` checks all of that; its lists are in `exhume.toml`.

- Before every `git commit`, run `python3 tools/repocheck.py` and commit only when it ends
  with "all checks pass".
- Before every `git push`, run `python3 tools/repocheck.py --history`, which also checks every
  earlier commit, and push only when it passes.
- Turn on the hooks once per clone, so git runs both for you: `sh tools/install-hooks.sh`.
- If the check flags a file you were about to commit, unstage it (`git restore --staged
  PATH`) and keep it outside the repository or in a folder `.gitignore` already ignores.
- If it flags something already committed, stop and tell the owner what it found. Do not
  delete or move committed files, rewrite history or force-push to make it pass.
- Never get around it: no `git commit --no-verify` or `git push --no-verify`, and no edits to
  `exhume.toml` (ban, forbid, notices, hashes, allow, skip) or to `tools/repocheck.py` that
  would let a flagged file through. Changing those lists is the owner's decision.
- The check needs Python 3.11 or newer (it reads `exhume.toml` with tomllib).
