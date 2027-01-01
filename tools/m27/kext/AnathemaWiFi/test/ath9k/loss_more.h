/* More about the look at what the card has kept (MORE=n: one part, 0: all). Included by test_card.c */
static u32 went_out(u32 *clear) { u32 a, b; rtw_os_lock(); a = net.frames; b = net.clear; rtw_os_unlock(); *clear = b; return a; }
static void more_tests(unsigned c, int only)
{
	u32 clear;
	loss_c = c;
	/* 1: for some ms every read is all ones and every write goes nowhere, then the card is back: with all it had, or with nothing (that is how a
	 * card that had no power for a moment looks from outside). Alive: frames get through again within half a second */
	if (!only || only == 1) for (int wiped = 0; wiped < 2; wiped++) for (int us = 200; us <= 50000; us *= 4) {
		int lives = 0; const int n = 6; u32 bare = 0, told = 0;
		for (int k = 0; k < n; k++) {
			alarm(300);
			if (!begin()) return;
			test_join(true); if (!joined) { end(); return; }
			OK(send_many(200, 5)); OK(drained(3000)); fresh();
			for (int i = 0; i < 37 + k * 7; i++) { send_one(0); card_time(1000); }	/* the ten looks a second fall elsewhere each time */
			host_quiet = 1;
			rtw_os_lock(); dead = true; rtw_os_unlock();
			for (int i = 0; i < us; i += 200) { send_one(0); card_time(200); }
			rtw_os_lock(); dead = false; if (wiped) cut_off(true); rtw_os_unlock();
			for (int i = 0; i < 400; i++) { send_one(0); card_time(1000); }
			rtw_os_lock(); const u32 was = net.frames; bare += naked + given; naked = given = 0; rtw_os_unlock();
			for (int i = 0; i < 100; i++) { send_one(0); card_time(1000); }
			lives += net.frames > was;
			u32 t = 0; if (net.frames <= was) for (; t < 200 && !died; t++) { card_time(100000); rtw_sta_poll(); }
			told = t > told ? t : told;
			rtw_os_lock(); cut = false; rtw_os_unlock();
			end(); rtw_sta_remove(); gone(__LINE__); host_quiet = 0;
			if (!found(c)) return;
		}
		printf("  no answer for %5d us, back %s: %d of %d times it goes on, %u frames without a key", us, wiped ? "with nothing" : "with all   ", lives, n, bare);
		if (told) printf(", else the front end hears of it after %u.%u s", told / 10, told % 10);
		printf("\n");
		OK(!wiped || !bare); OK(lives == n);
	}
	/* 2: a card that takes the key but does not show it */
	if (!only || only == 2) {
		if (!begin()) return;
		key_hidden = true; host_quiet = 1; test_join(true); set_up = 0;
		u32 ok = 0; for (int i = 0; i < 5000 && !died; i++) { ok += !send_one(0); card_time(1000); if (i % 100 == 0) rtw_sta_poll(); }
		printf("  the key's entry reads as nought: %s, set up anew %u times, %u frames out\n", died ? "given up" : "kept", set_up, went_out(&clear));
		OK(ok > 0); OK(died == 1); OK(set_up > 0); OK(!went_out(&clear) && !clear);
		key_hidden = false; end(); rtw_sta_remove(); gone(__LINE__); host_quiet = 0;
		if (!found(c)) return;
	}
	/* 3: lost right before, right after and between new keys, frames going out */
	if (!only || only == 3) {
		if (!begin()) return;
		test_join(true); if (!joined) { end(); return; }
		u32 bad_out = 0, late = 0;
		for (int k = 0; k < 24 && !died; k++) {
			alarm(300);			/* 12 s of the card's time each: with other work on the PC that takes long */
			OK(send_many(60, 5)); OK(drained(3000)); fresh(); card_time(12000000); rtw_sta_poll();
			for (int i = 0; i < 40; i++) send_one(0);
			host_quiet = 1;
			if (k % 3 == 0) { rtw_os_lock(); cut_off(k & 1); rtw_os_unlock(); }
			ptk[0] = (u8)(120 + k); ptk[5]++;
			rtw_os_lock(); net.keys[1] = net.keys[0]; net.keys[0] = key_word(ptk); net.by_key[0] = 0; rtw_os_unlock();
			if (k % 3 == 2) { rtw_os_lock(); cut_off(k & 1); rtw_os_unlock(); send_one(0); }
			OK(rtw_sta_set_key(1, 0, ptk, NULL) == 0);
			if (k % 3 == 1) { rtw_os_lock(); cut_off(k & 1); rtw_os_unlock(); }
			const u32 ms = until_mended(1000, true); late = ms > late ? ms : late; bad_out += naked + given;
			rtw_os_lock(); cut = false; rtw_os_unlock(); host_quiet = 0;
			OK(drained(3000)); fresh(); OK(send_many(50, 0)); OK(drained(3000)); OK(!net.wrong && net.frames == 50);
		}
		printf("  lost around 24 new keys: %u frames without a key, the key back after %u ms at most, %s\n", bad_out, late, died ? "given up" : "kept");
		OK(!died && !bad_out && !net.clear);
		end(); rtw_sta_remove(); gone(__LINE__);
		if (!found(c)) return;
	}
	/* 4: no key at all: a network without encryption, and the time before the handshake: looks do no harm, a loss is mended */
	if (!only || only == 4) {
		struct rtw_sta_bss b = { .channel = 1, .beacon_int = 100, .capability = 1 };
		const u32 was_faults = (u32)faults;
		if (!begin()) return;
		b.ies = beacon + 36; b.ies_len = sizeof beacon - 36; memcpy(b.bssid, ap, 6);
		rtw_os_lock(); ht = false; memset(&net, 0, sizeof net); rtw_os_unlock();
		OK(rtw_sta_join(&b) == 0); OK(rtw_sta_authenticated() == 0); OK(rtw_sta_associated(1, b.ies, b.ies_len) == 0);
		joined = true; set_up = 0;
		for (int i = 0; i < 50; i++) { eapol(); card_time(20000); }	/* the handshake takes its time */
		u32 before = set_up;
		OK(rtw_sta_authorize() == 0);
		int r = 0; for (int i = 0; i < 300; i++) { r |= send_one(0); card_time(3000); }
		const u32 healthy = set_up;
		host_quiet = 1; rtw_os_lock(); cut_off(true); rtw_os_unlock(); u32 out = nsent;
		for (int i = 0; i < 400; i++) { send_one(0); card_time(1000); }
		rtw_sta_poll();
		printf("  no key: %u and %u times set up anew while all is well (%d), then lost: %u times, %u frames after it, %s\n", before, healthy, r, set_up, nsent - out, died ? "given up" : "kept");
		faults = was_faults;		/* (the made-up access point misses the packet numbers in clear frames) */
		OK(!before && !healthy && !r); OK(!died);
		rtw_os_lock(); cut = false; rtw_os_unlock();
		end(); rtw_sta_remove(); gone(__LINE__); host_quiet = 0;
		if (!found(c)) return;
	}
	if (only && only != 5) { rtw_sta_remove(); gone(__LINE__); return; }
	/* 5: what the looks cost, and that a stopped card is left alone */
	if (!only || only == 5) {
		if (!begin()) return;
		test_join(true); if (!joined) { end(); return; }
		OK(send_many(200, 5)); OK(drained(3000)); fresh();
		u32 a = looks_all, k = looks_key, s = nsent, f = net.frames;
		OK(send_many(4000, 5)); OK(drained(5000));
		printf("  %u frames in %u bursts: %u reads, %u of them for the look\n", net.frames - f, nsent - s, looks_all - a, looks_key - k);
		a = looks_all; k = looks_key; card_time(10000000);
		printf("  ten seconds idle: %u reads, %u for the look\n", looks_all - a, looks_key - k);
		end(); a = looks_all; card_time(3000000);
		printf("  three seconds stopped: %u reads\n", looks_all - a);
		OK(looks_all == a);
		begin(); end(); rtw_sta_remove(); gone(__LINE__);
	}
}
