/* The card doesn't answer for a while: every read is ones, every write goes nowhere. Then it is back with all it had, with nothing, or with nothing
 * but ones in its registers. Whatever the driver was doing: no frame goes out without its key, and Wi-Fi goes on; a card that stays away is given
 * up. SILENT=n: one part, 0: all, S: the short selection of the normal run. Included by test_card.c */
enum { BACK_KEPT, BACK_NOTHING, BACK_ONES, BACKS };
static const char *const back_name[] = { "all it had", "nothing", "only ones" };
enum { DO_TRAFFIC, DO_IDLE, DO_SCAN, DO_REKEY, DO_JOIN, DOINGS };
static const char *const doing_name[] = { "traffic both ways", "idle", "a scan", "a new key", "a join" };
static void comes_back(int as)			/* (locked) */
{
	dead = false; dead_reads = 0; dead_till = 0;
	if (as == BACK_KEPT) return;
	const u32 n = naked, g = given;
	cut_off(true); naked = n; given = g;
	if (as == BACK_ONES) memset(regs, 0xff, sizeof regs);
}
static void both_ways(void)
{
	static u8 f[1700]; static u32 i;
	send_one(i % 3 ? 0 : 5);
	rtw_os_lock();
	if (!dead && !dead_reads && host_master && rxn[0]) { card_rx_as(f, data_in(f, i, in_sn, in_pn + 1, false), 0x80, key_word(ptk), 0, false); in_pn++; in_sn = (in_sn + 1) & 0xfff; }
	rtw_os_unlock(); i++;
}
/* silent from now on, for so long by the card's own time: were it for the test's thread to end it, 400 ms would become more than the driver's half a
 * second whenever other work keeps that thread waiting (locked) */
static void silent_till(u32 us, int as) { back_as = as; dead_till = card_turns() + us / TURN_US + 1; dead = true; }
static void answers_again(void) { for (bool is = true; is; ) { rtw_os_lock(); is = dead; rtw_os_unlock(); if (is) card_time(100); } }
static void silence_for(u32 us, int as, bool busy)
{
	rtw_os_lock();
	cut = false; naked = given = 0;
	if (us < TURN_US) { dead_reads = us; back_as = as; }		/* shorter than a turn: a read takes the driver about a microsecond */
	else silent_till(us, as);
	rtw_os_unlock();
	for (u32 t = 0; us >= TURN_US && t < us; t += 1000) { if (busy) both_ways(); card_time(us - t < 1000 ? us - t - 1 : 999); }
	if (us >= TURN_US) answers_again();
}
/* until frames get through under the right key: ms, or MOST */
static u32 goes_on(u32 most)
{
	rtw_os_lock(); const u32 was = net.by_key[0]; rtw_os_unlock();
	u32 ms = 0;
	for (bool ok = false; ms < most && !ok && !died; ms++) { both_ways(); card_time(1000); rtw_os_lock(); ok = net.by_key[0] > was + 3; rtw_os_unlock(); }
	return ms;
}
static u32 join_in_silence(u32 us, int as)
{
	struct rtw_sta_bss b = { .channel = 1, .beacon_int = 100, .capability = 1 };
	static const u8 rsc[6] = { 0 }; static u32 at;
	int r = 0; const u32 where = at++ % 5;
	b.ies = beacon_ht + 36; b.ies_len = sizeof beacon_ht - 36; memcpy(b.bssid, ap, 6);
	rtw_os_lock(); ht = true; memset(&net, 0, sizeof net); net.keys[0] = key_word(ptk); if (us < TURN_US) dead_reads = us, back_as = as; else if (where == 0) silent_till(us, as); rtw_os_unlock();
	for (u32 k = 0; k < 5 && !r; k++) {
		if (k && k == where) { rtw_os_lock(); if (us >= TURN_US) silent_till(us, as); rtw_os_unlock(); }
		r = k == 0 ? rtw_sta_join(&b) : k == 1 ? rtw_sta_authenticated() : k == 2 ? rtw_sta_associated(1, b.ies, b.ies_len) : k == 3 ? rtw_sta_set_key(1, 0, ptk, NULL) : rtw_sta_set_key(0, 1, gtk, rsc);
		if (k == where && us >= TURN_US) answers_again();
	}
	if (r) printf("  join, silent at step %u: %d, last word: %s\n", where, r, host_last);
	rtw_os_lock(); net.secure = true; rtw_os_unlock();
	r |= rtw_sta_authorize();
	return (u32)r;
}
static bool silences(unsigned c, int doing, u32 us, int as, u32 times)
{
	u32 lives = 0, bare = 0, slowest = 0, scans = 0; bool ok = true;
	for (u32 k = 0; k < times; k++) {
		alarm(300);
		if (!begin()) return false;
		host_quiet = 1; feed = true;
		if (doing != DO_JOIN) { test_join(true); if (!joined) { end(); return false; } OK(send_many(60, 5)); OK(drained(3000)); }
		for (u32 i = 0; doing != DO_JOIN && i < 23 + k * 17; i++) { if (doing != DO_IDLE) both_ways(); card_time(1000); }
		if (doing == DO_SCAN) { struct rtw_sta_scan all = { 0 }; scan_ends = 0; OK(rtw_sta_scan(&all) == 0); card_time(1000 + k * 13700); }
		if (doing == DO_REKEY) {
			for (int i = 0; i < 30; i++) send_one(0);
			silence_for(us < TURN_US ? us : us / 2, BACK_KEPT, false);
			rtw_os_lock(); if (us >= TURN_US) silent_till(us / 2, as);
			ptk[0]++; ptk[5]++; net.keys[1] = net.keys[0]; net.keys[0] = key_word(ptk); net.by_key[0] = net.by_key[1] = 0; rtw_os_unlock();
			if (us < TURN_US) { rtw_os_lock(); dead_reads = us; back_as = as; rtw_os_unlock(); }
			OK(rtw_sta_set_key(1, 0, ptk, NULL) == 0);
			if (us >= TURN_US) answers_again();
		} else if (doing == DO_JOIN) OK(!join_in_silence(us, as) || us >= 600000);
		else silence_for(us, as, doing == DO_TRAFFIC || doing == DO_SCAN);
		for (int i = 0; us >= 600000 && i < 20; i++) { card_time(100000); rtw_sta_poll(); }
		if (doing == DO_IDLE) card_time(400000);			/* nobody sends: it has to notice by itself */
		if (doing == DO_SCAN) { for (int i = 0; i < 12000 && !scan_ends; i++) card_time(1000); scans += scan_ends == 1 && !scan_error; }
		const u32 ms = goes_on(1500);
		rtw_sta_poll();
		if (us < 600000 && (ms >= 1500 || died)) printf("  time %u: %s, last word: %s\n", k, died ? "given up" : "stands still", host_last);
		lives += ms < 1500 && !died; slowest = ms > slowest ? ms : slowest;
		rtw_os_lock(); bare += naked + given + net.clear; cut = false; rtw_os_unlock();
		end(); rtw_sta_remove(); gone(__LINE__); host_quiet = 0;
		if (!found(c)) return false;
	}
	if (us >= 600000) lives = times - lives;		/* longer than half a second: given up, the front end starts it anew */
	ok = lives == times && !bare && (doing != DO_SCAN || us >= 600000 || scans == times);
	if (!ok || getenv("SILENT")) {
		printf("  silent for %7u us during %s, back with %s: %s %u of %u times, after %u ms at most, %u frames without a key", us, doing_name[doing], back_name[as], us >= 600000 ? "given up" : "goes on", lives, times, slowest, bare);
		if (doing == DO_SCAN) printf(", %u scans came to their end", scans);
		printf("\n");
	}
	OK(ok);
	return true;
}
/* a few reads long, and in the middle of the reset itself: what was written meanwhile is lost, and at its end the card looks well */
static bool silent_in_reset(unsigned c, u32 rounds)
{
	u32 bare = 0, dead_ends = 0, slowest = 0;
	alarm(300);
	if (!begin()) return false;
	host_quiet = !getenv("LOUD"); test_join(true); if (!joined) { end(); return false; }
	for (u32 k = 0; k < rounds && !died; k++) {
		static const u32 reads[] = { 1, 2, 5, 20, 100, 400 };
		for (int i = 0; i < 20; i++) both_ways();
		rtw_os_lock();
		cut = false; naked = given = 0; back_as = (int)(k % BACKS); dead_skip = 1 + rnd(1500); dead_reads = reads[rnd(6)]; faulty_chip = 1; raise(0x80000000);
		rtw_os_unlock();
		for (int i = 0; i < 30; i++) { both_ways(); card_time(1000); }
		const u32 ms = goes_on(1500);
		slowest = ms > slowest ? ms : slowest; dead_ends += ms >= 1500;
		rtw_os_lock(); bare += naked + given + net.clear; cut = false; dead_skip = dead_reads = 0; rtw_os_unlock();
		rtw_os_lock(); rtw_os_delay_us(41000000); rtw_os_unlock(); card_time(20000); rtw_sta_poll();	/* earlier resets are forgotten */
	}
	if (died) printf("  last word: %s\n", host_last);
	printf("  silent for some reads in %u resets: goes on after %u ms at most, %u times not, %u frames without a key, %s\n", rounds, slowest, dead_ends, bare, died ? "given up" : "kept");
	OK(!bare && !dead_ends && !died);
	end(); rtw_sta_remove(); gone(__LINE__); host_quiet = 0;
	return found(c);
}
/* it stays away: how long until the front end hears of it, what is held meanwhile; and stopping or unloading in the middle of a silence */
static u32 real_ms(void) { struct timespec { long s, n; } t; extern int clock_gettime(int, struct timespec *); clock_gettime(1, &t); return (u32)(t.s * 1000 + t.n / 1000000); }
static bool silent_for_good(unsigned c)
{
	u32 ms = 0, most = 0, soonest = ~0u, latest = 0;
	for (u32 k = 0; k < 6; k++) {
		alarm(300);
		if (!begin()) return false;
		host_quiet = !getenv("LOUD"); test_join(true); if (!joined) { end(); return false; }
		OK(send_many(100, 5)); card_time(k * 17000);
		rtw_os_lock(); dead = true; rtw_os_unlock();
		for (ms = 0; ms < 5000 && !died; ms++) { if (k & 1) for (int i = 0; i < 20; i++) send_one(0); const u32 w = waiting(); most = w > most ? w : most; card_time(1000); if (ms % 100 == 99) rtw_sta_poll(); }
		OK(died == 1);
		soonest = ms < soonest ? ms : soonest; latest = ms > latest ? ms : latest;
		end(); rtw_sta_remove(); gone(__LINE__); host_quiet = 0;
		if (!found(c)) return false;
	}
	printf("  silent for good: the front end hears of it after %u to %u ms, %u frames held at most\n", soonest, latest, most);
	OK(soonest >= 500 && latest <= 1800); OK(most <= QUEUE_MAX + 272 + 1);
	u32 slowest = 0; u64 card_slowest = 0;
	for (u32 k = 0; k < 8; k++) {
		if (!begin()) return false;
		host_quiet = !getenv("LOUD"); test_join(true); if (!joined) { end(); return false; }
		for (int i = 0; i < 300; i++) send_one(0);
		if (k & 1) { struct rtw_sta_scan all = { 0 }; rtw_sta_scan(&all); }
		rtw_os_lock(); dead = true; rtw_os_unlock();
		card_time(k / 2 * 60000);
		const u32 t = real_ms(); const u64 v = rtw_os_now_ns();
		rtw_sta_stop(); if (getenv("SILENT")) printf("  stop %u: %u ms\n", k, (u32)((rtw_os_now_ns() - v) / 1000000)); if (k & 2) rtw_sta_remove();
		const u32 took = real_ms() - t; const u64 vt = (rtw_os_now_ns() - v) / 1000000;
		slowest = took > slowest ? took : slowest; card_slowest = vt > card_slowest ? vt : card_slowest;
		end(); rtw_sta_remove(); gone(__LINE__); host_quiet = 0;
		if (!found(c)) return false;
	}
	printf("  stopped and unloaded in a silence: done within %u ms by the card's clock (%u by the PC's)\n", (u32)card_slowest, slowest);
	OK(card_slowest <= 1000);
	return true;
}
/* the key's entry reads back with the bits that are the chip's own (the antenna it used last, the other side's power save) and an address nobody
 * promised to be readable: that is a healthy card, never set up anew */
static bool own_bits(unsigned c)
{
	if (!begin()) return false;
	own_type = 0x208; host_quiet = 1; test_join(true); rtw_os_lock(); set_up = 0; rtw_os_unlock();
	u32 ok = 0; for (int i = 0; i < 3000 && !died; i++) { ok += !send_one(0); card_time(1000); if (i % 100 == 0) rtw_sta_poll(); }
	printf("  a key entry with bits of the chip's own: %s, set up anew %u times, %u frames taken\n", died ? "given up" : "kept", set_up, ok);
	OK(!died && !set_up && ok > 2500);
	own_type = 0; end(); rtw_sta_remove(); gone(__LINE__); host_quiet = 0;
	return found(c);
}
/* Frames are with the card when it falls silent, the station takes them back and has new ones; then the card is there again, with all it had, and
 * sends what it was given before anybody resets it: that must still be there */
static bool taken_back(unsigned c)
{
	if (!begin()) return false;
	host_quiet = 1; test_join(true); u32 held = 0, others = 0;
	for (int k = 0; k < 20 && !died; k++) {
		rtw_os_lock(); stuck = true; rtw_os_unlock();
		for (int i = 0; i < 40; i++) send_one(i % 3 ? 0 : 5);
		card_time(3000);
		rtw_os_lock(); for (int q = 0; q < 10; q++) held += txn[q]; dead = true; rtw_os_unlock();
		card_time(1000 + rnd(150) * 1000);
		rtw_os_lock(); card_drop(); rtw_os_unlock();
		for (int i = 0; i < 700; i++) send_one(i % 3 ? 5 : 0);
		static const u8 word[90] = { 127, 9, 9 };			/* (only what doesn't wait in the station's queues is filled in now) */
		for (int i = 0; i < 60; i++) others += !rtw_sta_tx_mgmt(0x00d0, word, sizeof word);
		card_time(500);
		rtw_os_lock(); stuck = false; comes_back(BACK_KEPT); rtw_os_unlock();
		OK(goes_on(1500) < 1500);
		rtw_os_lock(); rtw_os_delay_us(41000000); rtw_os_unlock(); card_time(20000); rtw_sta_poll();
	}
	printf("  taken back in a silence: %u chains were with the card, %u others filled in meanwhile, %s\n", held, others, died ? "given up" : "kept");
	OK(held && others && !died);
	end(); rtw_sta_remove(); gone(__LINE__); host_quiet = 0;
	return found(c);
}
static void silence_tests(unsigned c, char part)
{
	static const u32 us[] = { 50, 200, 800, 3200, 12800, 50000, 200000, 400000, 1000000 };
	loss_c = c;
	if (part == 'S') {
		for (int d = 0; d < DOINGS; d++) if (!silences(c, d, us[(c + (u32)d) % 7], (int)((c + (u32)d) % BACKS), 2)) return;
		if (silent_in_reset(c, 40) && silent_for_good(c) && own_bits(c)) taken_back(c);
	} else {
		if (part == '0' || part == '1') for (int d = 0; d < DOINGS; d++) for (int as = 0; as < BACKS; as++) for (u32 i = 0; i < ARRAY_SIZE(us); i++) if (!silences(c, d, us[i], as, d == DO_JOIN ? 5 : 3)) return;
		if ((part == '0' || part == '2') && !silent_in_reset(c, 600)) return;
		if ((part == '0' || part == '3') && !silent_for_good(c)) return;
		if ((part == '0' || part == '4') && !own_bits(c)) return;
		if ((part == '0' || part == '5') && !taken_back(c)) return;
	}
	rtw_sta_remove(); gone(__LINE__);
}
