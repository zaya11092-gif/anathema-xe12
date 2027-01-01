#!/bin/bash
# mutants_qwx_pieces.sh: mistakes in how the Qualcomm driver takes its memory when no large piece is left; test/host/test_pieces_qwx.c
# must notice every one. From run.sh: NOINC (the folder with the empty libkern.h)
cd "$(dirname "$0")/.." || exit 1
. test/judge.sh
NOTICED='^FAIL'        # its own words only
d=$(mktemp -d); trap 'rm -rf "$d"' EXIT; t=$d/AnathemaWiFi
mkdir -p "$t/test"; cp -r include src "$t/"; cp -r test/host "$t/test/"; cp -r ../shared "$d/"
P=src/qwx/if_qwx_pci.c Q=src/qwx/qwx.c H=src/qwx/qwxvar.h; bad=0; n=0
build() {
	clang -std=gnu11 -D$1 -O1 -w -g -fsanitize=address,undefined -fno-sanitize=alignment -ffunction-sections -fdata-sections -I"$NOINC" -I"$t/src/qwx" \
		"$t/test/host/test_pieces_qwx.c" -no-pie -Wl,--gc-sections -Wl,--unresolved-symbols=ignore-all -o "$t/m"
}
for x in RINGS IMAGE; do
	build $x && ASAN_OPTIONS=detect_leaks=0 timeout 300 "$t/m" > "$t/out" 2>&1 || { echo "mutants_qwx_pieces: $x fails without a mutant"; exit 1; }
done
try() {         # WHAT, RINGS or IMAGE, the file, the text (once in it), what it becomes
	[ "$(F=$4 perl -0ne '$f = quotemeta $ENV{F}; print scalar(() = /$f/g)' $3)" = 1 ] || { echo "mutants_qwx_pieces: '$4' is not once in $3"; bad=1; return; }
	F=$4 T=$5 perl -0pe '$f = quotemeta $ENV{F}; s/$f/$ENV{T}/' $3 > "$t/$3"
	n=$((n + 1))
	if ! build $2; then echo "does not build: $1"; bad=1
	elif ! ASAN_OPTIONS=detect_leaks=0:symbolize=0 judge "$1" "$t/out" 300 "$t/m"; then bad=1
	elif [ -n "$V" ]; then echo "$1: $SEEN"; fi
	cp $3 "$t/$3"
}
try 'the image in one piece' IMAGE $P 'size_t most = MHI_DMA_VEC_CHUNK_SIZE;' 'size_t most = len;'
try 'no smaller pieces of the image' IMAGE $P 'most > QWX_AMSS_SEG_MIN' '0'
try 'fewer places than small pieces' IMAGE $P '*amss_data[128];' '*amss_data[32];'
try 'every entry of the table as long as a full piece' IMAGE $P 'vec[i].size = size;' 'vec[i].size = MHI_DMA_VEC_CHUNK_SIZE;'
try 'every piece begins with the image' IMAGE $P 'data + (len - remain), size' 'data, size'
try 'the table names the first piece only' IMAGE $P 'vec[i].paddr = QWX_DMA_DVA(psc->amss_data[i]);' 'vec[i].paddr = QWX_DMA_DVA(psc->amss_data[0]);'
try 'the table as long as with full pieces' IMAGE $P 'nseg = psc->amss_nseg;' 'nseg = howmany(len, MHI_DMA_VEC_CHUNK_SIZE);'
try 'the image asked for again at every start' IMAGE $P 'if (psc->amss_len != len) {' 'if (1) {'
try 'a longer image in the memory of a shorter one' IMAGE $P 'if (psc->amss_len != len) {' 'if (psc->amss_len == 0) {'
try 'the image is never given back' IMAGE $P $'\tqwx_pci_amss_free(psc);\n\tqwx_dmamem_free(sc->sc_dmat, psc->amss_vec);' $'\tqwx_dmamem_free(sc->sc_dmat, psc->amss_vec);'
try 'the boot loader asked for again at every start' IMAGE $P 'if (psc->sbl_data == NULL || QWX_DMA_LEN(psc->sbl_data) < len) {' 'if (1) {'
try 'the boot loader is never given back' IMAGE $P $'\tqwx_dmamem_free(sc->sc_dmat, psc->sbl_data);\n\tqwx_pci_amss_free' $'\tqwx_pci_amss_free'
try 'the crash dump takes the last memory' IMAGE $P 'if (!qwx_os_dma_room(len)) {' 'if (0) {'
try 'never a crash dump' IMAGE $P 'if (!qwx_os_dma_room(len)) {' 'if (1) {'
try 'no smaller banks' RINGS $Q 'if (most <= DP_LINK_DESC_BANK_MIN)' 'if (1)'
try 'eight banks at the most' RINGS $H 'DP_LINK_DESC_BANKS_MAX 80' 'DP_LINK_DESC_BANKS_MAX 8'
try 'every bank said to be a large one' RINGS $Q 'desc_bank[i].size = desc_sz;' 'desc_bank[i].size = DP_LINK_DESC_ALLOC_SIZE_THRESH;'
try 'every bank named as the first' RINGS $Q '(struct hal_wbm_link_desc *) desc, i, paddr)' '(struct hal_wbm_link_desc *) desc, 0, paddr)'
try 'banks left behind when one is refused' RINGS $Q $'err:\n\tqwx_dp_link_desc_bank_free(sc, desc_bank);' $'err:'
try 'the ring of reports only whole' RINGS $Q 'n / 2 >= 4 * sc->hw_params.tx_ring_size' '0'
try 'small pieces although there are large ones' RINGS $Q 'most = DP_LINK_DESC_ALLOC_SIZE_THRESH;' 'most = DP_LINK_DESC_BANK_MIN;'
[ $bad = 0 ] && echo "mutants_qwx_pieces: $n of $n caught"
exit $bad
