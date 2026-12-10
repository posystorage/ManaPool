#!/usr/bin/env bash
# Scan precisely the files represented by this commit, before building anything.
set -euo pipefail
tmp="$PWD/workspace/tmp"
mkdir -p "$tmp"
scan="$(mktemp -d "$tmp/public-tree-XXXXXX")"
trap 'rm -rf -- "$scan"' EXIT
python3 - <<'PY'
from pathlib import PurePosixPath
from subprocess import check_output

paths = check_output(['git', 'ls-tree', '-r', '-z', '--name-only', 'HEAD']).decode().split('\0')
for raw in filter(None, paths):
    path = PurePosixPath(raw.lower())
    if (path.parts[0] in {'workspace', 'talk', 'history', 'account-state'} or
        path.name in {'vault-export.json', 'login data', 'cookies', 'accounts.v2.json'} or
        path.suffix in {'.bundle', '.exe', '.bin', '.lnk', '.pfx', '.key', '.log', '.bak'}):
        raise SystemExit(f'Local-only file in source release: {raw}')
PY
git archive HEAD | tar -x -C "$scan"
archive="$tmp/gitleaks-8.30.1-linux-x64.tar.gz"
curl --fail --silent --show-error --location --retry 3 \
  https://github.com/gitleaks/gitleaks/releases/download/v8.30.1/gitleaks_8.30.1_linux_x64.tar.gz -o "$archive"
printf '%s  %s\n' 551f6fc83ea457d62a0d98237cbad105af8d557003051f41f3e7ca7b3f2470eb "$archive" | sha256sum -c -
tar -xzf "$archive" -C "$tmp" gitleaks
"$tmp/gitleaks" dir "$scan" --config "$scan/.gitleaks.toml" --redact=100 --no-banner
