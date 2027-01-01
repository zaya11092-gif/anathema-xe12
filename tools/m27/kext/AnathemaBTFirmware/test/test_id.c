/* SPDX-License-Identifier: MIT */
/* btid.h: which number a controller is shown under */
#include <stdio.h>
#include "../btid.h"

int main(void)
{
	static const uint32_t t[][2] = {                /* own, shown */
		{ 0x23570604, BTID_SHOWN }, { 0x0bda8771, BTID_SHOWN }, { 0x80870026, BTID_SHOWN }, { 0x0cf3e004, BTID_SHOWN },
		{ 0x0a120001, 0x0a120001 }, { 0x0a12ffff, 0x0a12ffff }, { 0x0a5c21e8, 0x0a5c21e8 },
		{ 0x0b05190e, 0x0b05190e }, { 0x0b05190f, BTID_SHOWN }, { 0x0489e0d8, BTID_SHOWN }, { 0x0489e0e0, BTID_SHOWN },
		{ 0x0489e0f1, BTID_SHOWN }, { 0x0489e0f2, BTID_SHOWN }, { 0x0489e0f6, BTID_SHOWN }, { 0x0489e0c8, BTID_SHOWN },
		{ 0x0e8d7922, BTID_SHOWN }, { 0x0e8d7961, BTID_SHOWN }, { 0x13d33568, BTID_SHOWN }, { 0x13d33567, BTID_SHOWN },
	};
	unsigned bad = 0, n = sizeof t / sizeof *t;
	for (unsigned i = 0; i < n; i++)
		if (btid_shown(t[i][0]) != t[i][1])
			bad++, printf("BAD %08x is shown as %08x\n", t[i][0], btid_shown(t[i][0]));
	if (!btid_plain(BTID_SHOWN))
		bad++, printf("BAD the number we show is not on the list\n");
	/* no row of ours: which may be asked */
	static const struct { uint32_t ids; bool ask; } a[] = {
		{ 0x03f0231d, true }, { 0x413c8187, true }, { 0x80860189, true }, { 0x808707da, true }, { 0x13d33530, true },
		{ 0x80870032, false }, { 0x80870038, false }, { 0x0a120001, false }, { 0x0a5c21e8, false }, { 0x05ac8289, false },
		{ 0x0cf33002, false }, { 0x0bda8771, false }, { 0x0e8d7961, false },
	};
	static const struct { const char *s; bool is; } w[] = {
		{ "MediaTek Inc.", true }, { "MEDIATEK", true }, { "mediatek", true }, { "Mediate", false }, { "", false }, { 0, false },
		{ "Realtek", false }, { "Not MediaTek", false },
	};
	for (unsigned i = 0; i < sizeof a / sizeof *a; i++, n++)
		if (btid_ask(a[i].ids) != a[i].ask)
			bad++, printf("BAD %08x: asked %d\n", a[i].ids, !a[i].ask);
	for (unsigned i = 0; i < sizeof w / sizeof *w; i++, n++)
		if (btid_mediatek(w[i].s) != w[i].is)
			bad++, printf("BAD \"%s\": MediaTek %d\n", w[i].s ? w[i].s : "(none)", !w[i].is);
	printf("numbers: %u checks, %u failed\n", n + 1, bad);
	return bad != 0;
}
