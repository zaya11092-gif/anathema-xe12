#!/bin/bash
# mutants_iwl_pieces.sh: mistakes in how the Intel driver takes its memory in pieces and finds a buffer in them; test/host/test_alloc
# must notice every one. From run.sh: OBJS (the C objects), INC (the forwarding headers)
cd "$(dirname "$0")/.." || exit 1
. test/judge.sh
d=$(mktemp -d); trap 'rm -rf "$d"' EXIT; t=$d/AnathemaWiFi
mkdir -p "$t/test"; cp -r include src "$t/"; cp -r test/host "$t/test/"; cp -r ../shared "$d/"
B=src/iwl/IwlBackend.cpp G=src/iwl/gen1/IwlGen1.inc N=src/iwl/gen3/IwlGen3.inc; bad=0; n=0
build() { clang++ -std=gnu++17 -O1 -w -fsanitize=address,undefined -fno-access-control -I"$INC" -I"$t/src/crypto" -I"$t/src/iwl" "$t/test/host/test_alloc.cpp" $OBJS -o "$t/m"; }
build && ASAN_OPTIONS=detect_leaks=0 timeout 300 "$t/m" > "$t/out" 2>&1 || { echo "mutants_iwl_pieces: fails without a mutant"; exit 1; }
try() {         # WHAT, the file, the text, what it becomes
	grep -qF -- "$3" $2 || { echo "mutants_iwl_pieces: '$3' is not in $2"; bad=1; return; }
	F=$3 T=$4 perl -pe 'BEGIN { $f = $ENV{F}; $t = $ENV{T} } $i = index($_, $f); substr($_, $i, length $f) = $t if $i >= 0 && !$d++' $2 > "$t/$2"
	n=$((n + 1))
	if ! build; then echo "does not build: $1"; bad=1
	elif ! ASAN_OPTIONS=detect_leaks=0 judge "$1" "$t/out" 300 "$t/m"; then bad=1
	elif [ -n "$V" ]; then echo "$1: $(grep -a -m1 -v '^kit:' "$t/out")"; fi
	cp $2 "$t/$2"
}
try 'the receive buffers in one piece' $B 'kPiece = 32768, kPieces = 32' 'kPiece = 1048576, kPieces = 1'
try 'pieces of 128 KB' $B 'kPiece = 32768, kPieces = 32' 'kPiece = 131072, kPieces = 8'
try 'the last piece is missing' $B 'i < pieces; i++)' 'i + 1 < pieces; i++)'
try 'the driver looks at the first buffer of a piece' $B '.va + i % (kPiece / size) * size' '.va'
try 'the card is told the first buffer of a piece' $B '.pa + i % (kPiece / size) * size' '.pa'
try 'the card is told another piece' $B 'piece[i / (kPiece / size)].pa' 'piece[0].pa'
try 'a refused piece goes unnoticed' $B 'if (!allocDma(p.piece[i], DmaPool::kPiece))' 'if (!allocDma(p.piece[i], DmaPool::kPiece) && false)'
try 'the pieces are never given back' $B 'for (auto &b : p->piece)' 'for (auto &b : p->piece) if (0)'
try 'every start asks for new memory' $B $'\tif (b.va)' $'\tif (b.va && len != DmaPool::kPiece)'
try 'the third generation is told the next buffer' $N 'rxBufs.pa(vid - 1)' 'rxBufs.pa(vid % kRxQueueSize)'
try 'the older cards load firmware through 128 KB' $G 'kFwBounce = DmaPool::kPiece' 'kFwBounce = FH_MEM_TB_MAX_LENGTH'
try 'a refused piece without its size' $B 'LOG("no contiguous memory for %u bytes", (uint32_t)len);' ';'
[ $bad = 0 ] && echo "mutants_iwl_pieces: $n of $n caught"
exit $bad
