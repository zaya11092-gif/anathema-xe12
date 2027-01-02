#!/bin/bash
# Every test of this folder that runs on a Linux x86_64 host; CI runs this (.github/workflows/radeon.yml).
#   AnathemaRadeon/tests/run.sh SRC OUT     SRC: filled by fetch_sources.sh
# Needs clang and llvm-nm, llvm-objdump, llvm-objcopy, llvm-symbolizer on PATH. env CC, CXX, JOBS.
# Not run here: cez_mac.c (the pretend chip's programs inside macOS, against the built kext) and the QEMU device
# that uses cez.c and cez_cp.c (tests/cez/README.md).
set -euo pipefail
src=$(cd "${1:?usage: run.sh SRC OUT}" && pwd)
mkdir -p "${2:?usage: run.sh SRC OUT}"
out=$(cd "$2" && pwd)
T=$(cd "$(dirname "$0")" && pwd)
R=$(dirname "$T")
CC=${CC:-clang} CXX=${CXX:-clang++}
export JOBS=${JOBS:-$(nproc)} DRMKMOD=$src/drm-kmod FBSD_SYS=$src/freebsd-src/sys
export UBSAN_OPTIONS=print_stacktrace=1
SAN="-fsanitize=address,undefined -fno-sanitize-recover=all -g"

# The earlier scanout suite runs before the pinned AMD headers are fetched.
echo "== desktop display register layouts"
(
  export CC CXX ASIC_REG="$DRMKMOD/drivers/gpu/drm/amd/include/asic_reg"
  bash "$T/run_desktop_regs.sh"
  bash "$T/run_xtx_guard.sh"
  bash "$T/run_mes_gate.sh"
)

echo "== SDMA copies against the AMD writers"
python3 -IB "$T/xtx/compare_sdma.py"

echo "== rules of single files"
cd "$T"
for t in screens_test gate_rules smu_rules; do
  $CC -Wall -Werror $SAN -pthread -I"$R" -o "$out/$t" $t.c
  "$out/$t"
done
for t in test_edp_aux test_radeon_bl; do
  $CXX -std=gnu++17 -Wall -Werror $SAN -o "$out/$t" $t.cpp
  "$out/$t"
done
sed -n '/^AnathemaRadeon::probe/,/^}/p' "$R/AnathemaRadeon.cpp" >"$out/probe.inc"
$CXX -std=gnu++17 -Wall -Werror $SAN -I"$out" -o "$out/probe_test" probe_test.cpp
"$out/probe_test"
$CC -Wall -Werror $SAN -I"$R/user" -pthread -o "$out/andrm_test" andrm_test.c "$R/user/andrm.c"
"$out/andrm_test"

echo "== the layer's self-tests"
python3 -I "$R/build.py" --host-test "$out/layer"

echo "== CPU frame copies with the SDMA 5.2 and 6.0 writers"
python3 -I "$R/build.py" --present-test "$out/chip"

echo "== amdgpu on the pretend Cezanne"
python3 -I "$R/build.py" --chip-test "$out/chip"

echo "== P0 and amdgpu on the same discovery records"
for profile in apu dgpu; do
  "$out/chip/discovery" "$profile"
done

# one run of the program: log name, then settings and arguments
cez() {
  local n=$1
  shift
  if env XB_FIRMWARE_DIR="$src/linux-firmware" radeontrace=0 radeonapps=1 "$@" >"$out/$n.log" 2>&1; then
    echo "ok      $n"
  else
    echo "FAILED  $n"
    touch "$out/$n.failed"
  fi
}
ulimit -c 0
rm -f "$out"/*.failed
P=$out/chip/cez
runs=()
start() {
  while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do wait -n || true; done
  cez "$@" &
  runs+=("$1")
}
for s in discovery selftest; do start $s "$P" $s; done
start nofirmware env -u XB_FIRMWARE_DIR "$P" gmc
for t in prog spaces compute register stray again reggfx regcomp straygfx straycomp alias closed length endless stubborn stuck double queue lost exit hog scatter changes brim; do
  start $t "$P" sdma $t
done
start brimbeside CEZ_DESK=1 "$P" sdma brim; start brimkept CEZ_DESK=200 "$P" sdma brim; start brimswap CEZ_DESK=1 CEZ_SWAP=1 "$P" sdma brim	# a desktop makes buffers meanwhile; the second and third must fail: below
start noreport radeonprivint=0 "$P" sdma reggfx
start barcelo CEZ_DEVICE=15e7 "$P" sdma prog; start biosother CEZ_DEVICE=15e7 CEZ_VFCT=1638 "$P" sdma prog	# the sister chip; its BIOS tables for another chip: must fail
for t in fuzz work; do start $t CEZ_SEED=1 CEZ_CALLS=2000 "$P" sdma $t; done
wait
# the log tells work a closed program left behind (stopped on purpose) from a job that hung; amdgpu's own line calls both "timeout"
says() { # LOG with|without TEXT
  if grep -q "$3" "$out/$1.log"; then [ "$2" = with ]; else [ "$2" = without ]; fi || { echo "$1.log: expected $2 '$3'" >>"$out/$1.log"; touch "$out/$1.failed"; }
}
says discovery with "firmware: host directory configured"
says nofirmware with "firmware: 0 files embedded - stages that require firmware cannot complete"
says nofirmware without "could not load firmware image"
says exit with "work left behind by process"
says exit without "a job that hung"
says endless with "a job that hung, of process"
for n in "brimkept FAILED.*i < 100" "brimswap FAILED.*round for ever" "biosother Unable to locate a BIOS ROM"; do
  t=${n#* } n=${n%% *}
  if [ -e "$out/$n.failed" ] && grep -q "$t" "$out/$n.log"; then rm "$out/$n.failed"; echo "ok      $n fails, as it must"
  else echo "$n.log: this run must fail at '$t'" >>"$out/$n.log"; touch "$out/$n.failed"; fi
done
# amdgpu does with Barcelo what it does with Cezanne: the same firmware, guard, power messages and register counts, line by line
same() { sed -E 's/15e7|1638/ID/gI; s/Barcelo|Cezanne/CHIP/g; s/0x[0-9a-f]{9,}/ADDR/g' "$out/$1.log"; }
if ! grep -q 1002:15e7 "$out/barcelo.log" || ! diff <(same prog) <(same barcelo) >"$out/barcelo.diff"; then
  { echo "barcelo.log differs from prog.log by more than the chip's id and name:"; head -20 "$out/barcelo.diff"; } >>"$out/barcelo.log"; touch "$out/barcelo.failed"
fi
bad=0
for n in "${runs[@]}"; do
  [ -e "$out/$n.failed" ] || continue
  bad=1
  echo "---- $n"
  tail -30 "$out/$n.log"
done
[ $bad = 0 ] || exit 1
echo "all AnathemaRadeon host tests passed (${#runs[@]} runs on the pretend chip)"
