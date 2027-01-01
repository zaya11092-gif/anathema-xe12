# mutants_clear4.sh, sourced by the lists of the Intel, MediaTek and Qualcomm driver, which bring try() and $B: the rule for key messages in clear
# (src/wpa/rx_rules.h, struct anx_clear4) and its places in the driver, each taken out once. Seen by clearKeys() and lostAnswers()
R=src/wpa/rx_rules.h
try $R 'clear: message 1 and a group key are taken' '
	    p[1] != 3 || (p[5] & 0x01) != 0x01 || (p[6] & 0xc8) != 0xc8)' ' p[1] != 3)'
try $R 'clear: a key message without install is taken' '(p[6] & 0xc8) != 0xc8' '(p[6] & 0x80) != 0x80'
try $R 'clear: anybody on the network is taken for the access point' ' || memcmp(eth + 6, ap, 6)' ''
try $R 'clear: message 3 is taken after the access point used the key' 'if (c->keyed || len < 14 + 99' 'if (len < 14 + 99'
try $R 'clear: every key message of ours leaves in clear' '|| (p[5] & 0x03) != 0x03 || (p[6] & 0xc8) != 0x08 || p[97] || p[98]' ''
try $R 'clear: message 2 leaves in clear' ' || p[97] || p[98]' ''
try $R 'clear: the answer to a group key leaves in clear' '(p[6] & 0xc8) != 0x08' '(p[6] & 0xc0) != 0'
try $R 'clear: an answer without a check value leaves in clear' '(p[5] & 0x03) != 0x03' '(p[5] & 0x02) != 0x02'
try $R 'clear: message 4 to another message 3 leaves in clear' 'if (c->counter[i] != p[9 + i])' 'if (0)'
try $R 'clear: the next link never answers in clear' '	c->asked = 0;
	c->keyed = 0;' '	c->asked = 0;'
try $B 'clear: the use of the key is not noted' 'anx_clear4_keyed(&clear4);' ';'
try $B 'clear: nothing says that a link is new' 'anx_clear4_reset(&clear4);' ';'
try $B 'clear: an access point without a key gets a sealed answer' '!anx_clear4_tx(&clear4, out, outLen)' 'true'
try $B 'clear: the answer to a group key goes in clear' '!anx_clear4_tx(&clear4, out, outLen)' 'false'
try $B 'clear: macOS cannot answer in clear' 'eapol && anx_clear4_tx(&clear4, eth + 14, len - 14)' 'false'
try $B 'clear: macOS answers everything in clear' 'eapol && anx_clear4_tx(&clear4, eth + 14, len - 14)' 'eapol'
try $B 'clear: every frame in clear is taken' "$CLEAR_RX" 'false'
