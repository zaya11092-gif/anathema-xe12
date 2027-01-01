/* The card had no power for a moment: it answers again, with the right number, but what was written into it is gone. All of it, or only the keys
 * (they have a memory of their own). What the card encrypts then has no key. Included by test_card.c */
static u32 key_now(void) { return R(0x8800 + 32 * 4); }
static void cut_off(bool all)			/* (locked) */
{
	cut_old = 0;
	if (all) { memset(regs, 0, sizeof regs); off_with_you(); rom_burn(cards_known[loss_c].id); }
	else memset(&R(0x8800), 0, 32 * 128);
	for (int q = 0; q < 10; q++) cut_old += txn[q];		/* what is with the card already nobody can take back in time */
	cut = true; naked = given = 0; set_up = 0;
}
/* goes on for at most MS, a frame every millisecond if BUSY; returns the ms until the key was back, or MS */
static u32 until_mended(u32 ms, bool busy)
{
	u32 at = ms;
	for (u32 i = 0; i < ms && at == ms && !died; i++) { if (busy) send_one(i % 3 ? 0 : 5); card_time(1000); rtw_os_lock(); if (key_now() == key_word(ptk)) at = i; rtw_os_unlock(); }
	return at;
}
static void loss_tests(unsigned c)
{
	static const char *const how[] = { "all, idle", "all, busy", "the keys, idle", "the keys, busy", "the keys, right before a frame" };
	loss_c = c;
	if (!begin()) return;
	test_join(true);
	if (!joined) { end(); return; }
	const u32 most = getenv("LOSS_LONG") ? 60000 : 1000;		/* LOSS_LONG: how long a driver without the look takes */
	for (int k = 0; k < 5; k++) {
		const bool busy = k & 1 || k == 4;
		alarm(300);			/* (the PC's time; with other work on it each of these takes minutes) */
		OK(send_many(200, 5)); OK(drained(3000)); fresh();
		card_time(12000000); rtw_sta_poll();			/* earlier losses are forgotten */
		if (k & 1) for (int i = 0; i < 100; i++) send_one(0);
		if (k == 4) card_time(1000);
		host_quiet = 1;
		rtw_os_lock(); cut_off(k < 2); rtw_os_unlock();
		if (k == 4) send_one(0);
		const u32 ms = until_mended(most, busy);
		printf("  lost %s: the key is back after %u ms, %u frames went out without it, our address written %u times\n", how[k], ms, naked, set_up);
		OK(ms < (k > 2 ? 10 : 200)); OK(!naked && !given);	/* the next frame shows it, or the look ten times a second (idle, or every queue full) */
	 OK(set_up == 1); OK(!died && joined);
		rtw_os_lock(); cut = false; rtw_os_unlock(); host_quiet = 0;
		/* and it goes on: in order, under the key */
		OK(drained(3000)); fresh(); OK(send_many(300, 5)); OK(drained(3000));
		OK(!net.wrong && !net.holes && net.frames == 300);
	}
	/* one odd answer is no loss */
	card_time(12000000); set_up = 0;
	for (int i = 0; i < 30; i++) { rtw_os_lock(); blink = 1; rtw_os_unlock(); send_one(0); card_time(20000); }
	OK(!set_up); OK(drained(3000));
	/* in the middle of a scan */
	{
		struct rtw_sta_scan all = { 0 };
		scan_ends = 0; OK(rtw_sta_scan(&all) == 0); card_time(150000);
		host_quiet = 1; rtw_os_lock(); cut_off(true); rtw_os_unlock();
		for (int i = 0; i < 100000 && !scan_ends; i++) card_time(100);
		OK(scan_ends == 1 && !scan_error && !naked && key_now() == key_word(ptk));
		rtw_os_lock(); cut = false; rtw_os_unlock(); host_quiet = 0;
		fresh(); OK(send_many(100, 0)); OK(drained(3000)); OK(!net.wrong && net.frames == 100);
	}
	/* again and again: that is no card to go on with */
	alarm(300);
	card_time(60000000);		/* the losses before are forgotten by then */
	host_quiet = 1;
	{
		u32 n = 0, wrote = 0, last = 0;
		for (; n < 30 && !died; n++) { rtw_os_lock(); cut_off(true); rtw_os_unlock(); send_one(0); card_time(200000); rtw_sta_poll(); wrote += set_up; if (!last && rtw_firmware_silent(S.hw)) last = n + 1; }
		printf("  lost again and again: given up after %u, our address written %u times\n", last, wrote);
		OK(died == 1 && last == 6 && wrote == 5 && !naked);
	}
	rtw_os_lock(); cut = false; rtw_os_unlock();
	end(); rtw_sta_remove(); gone(__LINE__); host_quiet = 0;
	/* A beacon that lies in the ring when the channel changes was heard on the old one */
	if (!found(c) || !begin()) return;
	feed = false; card_time(300000);
	{
		static const u8 three[3] = { 1, 6, 11 };
		struct rtw_sta_scan one = { .channels = three, .nchannels = 3 };
		static u8 b[sizeof beacon];
		memcpy(b, beacon, sizeof b); b[10] = b[16] = 0x55; loss_right = loss_wrong = 0;
		no_irq = true;						/* the ring is read ten times a second then, and when the channel changes */
		scan_ends = 0; OK(rtw_sta_scan(&one) == 0);
		for (int i = 0; i < 100000 && !scan_ends; i++) {
			rtw_os_lock();
			put_unaligned_le32((u32)(((u64)(R(0x16098) >> 2 & 0x3ffffff) * 15 + 0x8000) >> 16), b + 24);	/* the MHz its radio is set to */
			if (rxn[0]) card_rx(b, sizeof b, 0x0b);
			rtw_os_unlock(); card_time(1000);
		}
		printf("  a scan with a beacon every millisecond: %u passed on, %u under another channel\n", loss_right + loss_wrong, loss_wrong);
		no_irq = false;
		OK(scan_ends == 1 && loss_right > 50 && !loss_wrong);
	}
	end(); rtw_sta_remove(); gone(__LINE__);
}
