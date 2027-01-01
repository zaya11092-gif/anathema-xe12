#!/bin/bash
# paths.sh notices a planted folder name, and passes a clean bundle
set -eu
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d); trap 'rm -rf "${t:?}"' EXIT
mkdir -p "$t/A.kext/Contents/MacOS"
printf 'code\0drm-kmod/drivers/dma-buf.c\0/home/runner/work\0' > "$t/A.kext/Contents/MacOS/A"
bash "$here/paths.sh" "$t/A.kext" || { echo "FAIL: a clean bundle was refused" >&2; exit 1; }
for p in "$HOME/m27/radeon/x.c" "${here%/*}/shared/x.h" /home/somebody/x.c /Users/somebody/x.c; do
	printf 'code\0%s\0' "$p" > "$t/A.kext/Contents/MacOS/A"
	! bash "$here/paths.sh" "$t/A.kext" 2>/dev/null || { echo "FAIL: not noticed: a planted path" >&2; exit 1; }
done
echo "paths.sh: ok"
