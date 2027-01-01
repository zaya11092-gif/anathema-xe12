// What Windows leaves in a codec over a warm restart: every amplifier muted, every selector on its last input, EAPD off, everything
// in D3, foreign stream numbers, the function group itself in D3 and its GPIOs driven low. macOS has to be heard all the same, also
// after its own mute and unmute. Three ways: all at once, all gains at 0 besides, and forty times a chance mixture of it.
static void leftBehind(int how)
{
	chip.n[1].power = 0;	// the function group: verb() keeps its state here, and takes it out of the widgets again
	for (auto &[nid, w] : chip.n) {
		auto odd = [&] { return how < 2 || rand() & 1; };
		if (odd()) memset(w.in, how ? 0x80 : 0xff, sizeof w.in);
		if (odd()) memset(w.out, how ? 0x80 : 0xff, sizeof w.out);
		if (odd() && w.c.size()) w.sel = w.c.size() - 1;
		w.eapd = odd() ? 0 : 2; w.ctl = 0; w.power = odd() ? 3 : 0; w.stream = odd() ? 0x52 : 0; w.fmt = 0x11;
	}
	group = Group{ 3, 0, 0xff, 0xff };
	coefsAtPowerOn();
	if (chip.vid == 0x10ec0899 || chip.vid == 0x10ec0900 || chip.vid == 0x10ec1168 || chip.vid == 0x10ec1220 || chip.vid == 0x10ec0b00) coefs[7] |= 2;
}
static int dirtyGpio, dirtyRuns;
static void dirty(const Codec &as, uint32_t sub)
{
	for (int how = 0; how < 42; how++) {
		chip = as; srand(how * 7919 + sub); leftBehind(how); chip.n.erase(1);
		static UInt8 regs[0x4000]; memset(regs, 0, sizeof regs); corbDone = 0; unanswered = 0; said.clear();
		IOPCIDevice *pci = new IOPCIDevice; pci->bar = regs; pci->configWrite16(0, 0x8086); pci->configWrite16(2, 0xa0c8);
		pci->configWrite16(0x2c, sub >> 16); pci->configWrite16(0x2e, sub);
		*(UInt16 *)(regs + HDA_GCAP) = 0x4401; *(UInt16 *)(regs + HDA_STATESTS) = 1; regs[HDA_CORBSIZE] = regs[HDA_RIRBSIZE] = 0x42;
		dev = new AnathemaHDADevice; dirtyRuns++;
		if (!ok(dev->initHardware(pci), "left behind %d: the driver does not start", how)) continue;
		AnathemaHDAEngine *out = dev->engines[kAnaHDAOutput]; out->performAudioEngineStart();
		IOAudioControl *m = control(out, 2);
		std::vector<int> fixed, jacks;
		for (auto &[nid, w] : chip.n) if ((w.w >> 20 & 15) == 4 && w.cfg >> 30 != 1) { int d = w.cfg >> 20 & 15; if (d == 1 && w.cfg >> 30 == 2 && (w.pin & 0x10)) fixed.push_back(nid); if (d == 2 && w.cfg >> 30 != 2) jacks.push_back(nid); }
		auto all = [&](std::vector<int> &pins, bool want, const char *when) { for (int p : pins) if (!ok((group.power == 0 && heardAt(p) != kSilent) == want, "left behind %d, %s: pin %02x is %s", how, when, p, want ? "silent" : "heard")) return; };
		all(fixed, true, "started");
		turn(m, 1); all(fixed, false, "muted"); turn(m, 0); all(fixed, true, "unmuted");
		turn(m, 1); turn(m, 1); turn(m, 0); turn(m, 0); all(fixed, true, "unmuted twice");
		for (int j : jacks) { if (!(chip.n[j].pin & 4)) continue; std::vector<int> one{ j }; plug(j, true); all(one, true, "headphones in"); turn(m, 1); all(one, false, "headphones muted"); turn(m, 0); all(one, true, "headphones unmuted"); plug(j, false); all(fixed, true, "headphones out"); }
		dirtyGpio += group.data != 0;
		if (!how && !quiet) for (auto &[nid, w] : chip.n) for (int s = 0; s < 1; s++) if ((w.w & 4) && (w.ao >> 31) && (w.out[0] & 0x80)) printf("  left muted: output amplifier of %02x (type %d, %08x)\n", nid, w.w >> 20 & 15, w.cfg);
	}
}
static void allDirty() { std::vector<Codec> all = everyChip; for (size_t i = 0; i < all.size(); i++) { who = "left behind: " + std::to_string(i) + " " + everyName[i]; dirty(all[i], strtoul(everyName[i].c_str(), nullptr, 16)); }
	printf("left behind: %d starts, GPIO data rewritten in %d\n", dirtyRuns, dirtyGpio); }
