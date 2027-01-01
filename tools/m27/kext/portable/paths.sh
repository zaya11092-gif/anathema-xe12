#!/bin/bash
# usage: paths.sh BUILT...   fails when a file we would ship names a folder of the computer that built it: the home
# folder, the kext sources, the Radeon work folder, or anybody's /home/NAME/ or /Users/NAME/ (but GitHub's runners)
set -u
[ $# -gt 0 ] || { echo "usage: paths.sh FILE_OR_FOLDER..." >&2; exit 2; }
for p; do [ -e "$p" ] || { echo "paths.sh: $p does not exist" >&2; exit 2; }; done
here=$(cd "$(dirname "$0")" && pwd)
own=(-e "${here%/*}/")
for d in "${HOME:-}" "${RADEON_WORK:-}"; do case $d in ''|/|/root) ;; *) own+=(-e "${d%/}/") ;; esac; done
bad=0
while IFS= read -r line; do echo "paths.sh: $line" >&2; bad=1; done < <(
	LC_ALL=C grep -rFoa "${own[@]}" -- "$@" | LC_ALL=C sort | uniq -c
	LC_ALL=C grep -rEoa '/(home|Users)/[A-Za-z0-9_][A-Za-z0-9._-]*/' -- "$@" |
		grep -vE '/(home|Users)/(runner|runneradmin|Shared)/$' | LC_ALL=C sort | uniq -c)
[ $bad = 0 ] || { echo "paths.sh: build with -ffile-prefix-map (portable/clang adds it) so that no such name is compiled in" >&2; exit 1; }
