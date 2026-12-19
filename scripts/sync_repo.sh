#!/usr/bin/env bash
set -Eeuo pipefail
ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

branch="$(git symbolic-ref --quiet --short HEAD)"
yes=0
if (($#)); then
    if [[ "$1" == "--yes" ]]; then yes=1; shift; fi
    if (($#)) && [[ "$1" != --* ]]; then branch=$1; shift; fi
    if (($#)) && [[ "$1" == "--yes" ]]; then yes=1; shift; fi
fi
if (($#)); then echo "Usage: $0 [branch] [--yes]" >&2; exit 2; fi
[[ -n "$branch" ]] || { echo "Cannot determine current branch; pass the branch name." >&2; exit 1; }
git check-ref-format --branch "$branch" >/dev/null

if [[ -n "$(git status --porcelain --untracked-files=all)" ]]; then
    echo "Warning: this will discard tracked and untracked changes on '$branch'." >&2
    if (( ! yes )); then
        read -r -p "Type '$branch' to continue: " answer
        [[ "$answer" == "$branch" ]] || { echo "Cancelled." >&2; exit 1; }
    fi
fi

git fetch origin "$branch:refs/remotes/origin/$branch"
git reset --hard "origin/$branch"
git clean -fd
git submodule update --init --recursive
printf 'Synchronized %s to %s\n' "$branch" "$(git rev-parse --short HEAD)"
