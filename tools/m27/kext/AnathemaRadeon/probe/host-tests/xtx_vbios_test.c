// SPDX-License-Identifier: MIT
// Synthetic host tests for probe/xtx_vbios.h.
// Builds synthetic ATOM VBIOS images and ACPI VFCT tables from public
// atombios.h / atomfirmware.h layouts (no real firmware dump or hardware I/O).
// Compiles cleanly as both C11 and C++17.
#include "../xtx_vbios.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks = 0;
#define CHECK(expr) do { assert(expr); g_checks++; } while (0)

static void w16(uint8_t *buf, size_t off, uint16_t v)
{
	buf[off] = (uint8_t)(v & 0xffu);
	buf[off + 1u] = (uint8_t)((v >> 8) & 0xffu);
}

static void w32(uint8_t *buf, size_t off, uint32_t v)
{
	w16(buf, off, (uint16_t)(v & 0xffffu));
	w16(buf, off + 2u, (uint16_t)((v >> 16) & 0xffffu));
}

struct synth_bios_spec {
	size_t image_size;
	uint16_t rom_off;
	uint16_t rom_hdr_size;
	uint8_t rom_frev;
	uint8_t rom_crev;
	int use_mota;
	uint16_t ssvid;
	uint16_t ssid;
	uint16_t data_off;
	uint16_t data_size;
	uint8_t data_frev;
	uint8_t data_crev;
	uint16_t fwinfo_off;
	uint16_t fwinfo_size;
	uint8_t fwinfo_frev;
	uint8_t fwinfo_crev;
	uint32_t fw_revision;
	uint32_t bootup_sclk_10khz;
	uint32_t bootup_mclk_10khz;
	uint32_t fw_capability;
};

static struct synth_bios_spec default_xtx_spec(void)
{
	struct synth_bios_spec s;
	memset(&s, 0, sizeof(s));
	s.image_size = 2048u;
	s.rom_off = 0x100u;
	s.rom_hdr_size = 0x28u;
	s.rom_frev = 2u;
	s.rom_crev = 2u;
	s.use_mota = 0;
	s.ssvid = 0x1002u;
	s.ssid = 0x0e3au;
	s.data_off = 0x200u;
	s.data_size = 4u + 2u * 40u;
	s.data_frev = 2u;
	s.data_crev = 1u;
	s.fwinfo_off = 0x300u;
	s.fwinfo_size = 0x5cu; // atom_firmware_info_v3_4 full size (92 bytes)
	s.fwinfo_frev = 3u;
	s.fwinfo_crev = 4u;
	s.fw_revision = 0x00220304u;
	s.bootup_sclk_10khz = 50000u;  // 500 MHz
	s.bootup_mclk_10khz = 124900u; // 1249.00 MHz = 1249000 kHz
	s.fw_capability = XTX_VBIOS_CAP_2STAGE_MEM_TRAINING;
	return s;
}

static void build_bios(uint8_t *buf, size_t cap, const struct synth_bios_spec *s)
{
	assert(s->image_size <= cap);
	memset(buf, 0, s->image_size);

	w16(buf, 0u, XTX_VBIOS_ROM_MAGIC);
	buf[2] = (uint8_t)(s->image_size / 512u);
	w16(buf, XTX_VBIOS_ROM_TABLE_PTR, s->rom_off);

	if ((size_t)s->rom_off + XTX_VBIOS_ROM_HDR_MIN_SIZE <= s->image_size) {
		w16(buf, s->rom_off, s->rom_hdr_size);
		buf[s->rom_off + 2u] = s->rom_frev;
		buf[s->rom_off + 3u] = s->rom_crev;
		memcpy(buf + s->rom_off + 4u, s->use_mota ? "MOTA" : "ATOM", 4u);
		w16(buf, (size_t)s->rom_off + XTX_VBIOS_ROM_SSVID_OFF, s->ssvid);
		w16(buf, (size_t)s->rom_off + XTX_VBIOS_ROM_SSID_OFF, s->ssid);
		w16(buf, (size_t)s->rom_off + XTX_VBIOS_ROM_DATA_PTR_OFF, s->data_off);
	}

	if (s->data_off >= XTX_VBIOS_ROM_PTR_END &&
	    (size_t)s->data_off + XTX_VBIOS_MASTER_DATA_MIN_SIZE <= s->image_size) {
		w16(buf, s->data_off, s->data_size);
		buf[s->data_off + 2u] = s->data_frev;
		buf[s->data_off + 3u] = s->data_crev;
		w16(buf, (size_t)s->data_off + XTX_VBIOS_MASTER_DATA_FWI_OFF, s->fwinfo_off);
	}

	if (s->fwinfo_off >= XTX_VBIOS_ROM_PTR_END &&
	    (size_t)s->fwinfo_off + XTX_VBIOS_FWINFO_CORE_SIZE <= s->image_size) {
		w16(buf, s->fwinfo_off, s->fwinfo_size);
		buf[s->fwinfo_off + 2u] = s->fwinfo_frev;
		buf[s->fwinfo_off + 3u] = s->fwinfo_crev;
		w32(buf, (size_t)s->fwinfo_off + XTX_VBIOS_FWINFO_OFF_REVISION, s->fw_revision);
		w32(buf, (size_t)s->fwinfo_off + XTX_VBIOS_FWINFO_OFF_BOOTUP_SCLK, s->bootup_sclk_10khz);
		w32(buf, (size_t)s->fwinfo_off + XTX_VBIOS_FWINFO_OFF_BOOTUP_MCLK, s->bootup_mclk_10khz);
		w32(buf, (size_t)s->fwinfo_off + XTX_VBIOS_FWINFO_OFF_CAPABILITY, s->fw_capability);
	}
}

struct synth_vfct_rec {
	uint32_t bus;
	uint32_t dev;
	uint32_t fn;
	uint16_t vendor;
	uint16_t device;
	uint16_t ssvid;
	uint16_t ssid;
	uint32_t revision;
	const uint8_t *img;
	uint32_t imglen;
};

static size_t build_vfct(uint8_t *out, size_t cap,
                         const struct synth_vfct_rec *recs, size_t count)
{
	size_t off = XTX_VFCT_HDR_SIZE;
	assert(cap >= XTX_VFCT_HDR_SIZE);
	memset(out, 0, XTX_VFCT_HDR_SIZE);
	memcpy(out, "VFCT", 4u);
	out[8] = 1u;
	w32(out, XTX_VFCT_OFF_IMAGE_OFFSET, (uint32_t)XTX_VFCT_HDR_SIZE);

	for (size_t i = 0; i < count; ++i) {
		assert(off + XTX_VFCT_IMG_HDR_SIZE + recs[i].imglen <= cap);
		memset(out + off, 0, XTX_VFCT_IMG_HDR_SIZE);
		w32(out, off + XTX_VFCT_IMG_OFF_BUS, recs[i].bus);
		w32(out, off + XTX_VFCT_IMG_OFF_DEV, recs[i].dev);
		w32(out, off + XTX_VFCT_IMG_OFF_FN, recs[i].fn);
		w16(out, off + XTX_VFCT_IMG_OFF_VENDOR, recs[i].vendor);
		w16(out, off + XTX_VFCT_IMG_OFF_DEVICE, recs[i].device);
		w16(out, off + XTX_VFCT_IMG_OFF_SSVID, recs[i].ssvid);
		w16(out, off + XTX_VFCT_IMG_OFF_SSID, recs[i].ssid);
		w32(out, off + XTX_VFCT_IMG_OFF_REVISION, recs[i].revision);
		w32(out, off + XTX_VFCT_IMG_OFF_LENGTH, recs[i].imglen);
		off += XTX_VFCT_IMG_HDR_SIZE;
		if (recs[i].imglen > 0u) {
			memcpy(out + off, recs[i].img, recs[i].imglen);
			off += recs[i].imglen;
		}
	}
	w32(out, XTX_VFCT_OFF_LENGTH, (uint32_t)off);
	return off;
}

static void poison_info(struct xtx_vbios_info *info)
{
	memset(info, 0x5a, sizeof(*info));
	info->status = XTX_VBIOS_OK;
	info->mem_training = XTX_VBIOS_SET;
	info->bootup_mclk_valid = 1;
	info->bootup_mclk_khz = 123456789ULL;
}

static void assert_safe_error(const struct xtx_vbios_info *info,
                              enum xtx_vbios_status expected)
{
	CHECK(info->status == expected);
	CHECK(info->mem_training == XTX_VBIOS_UNKNOWN);
	CHECK(info->bootup_mclk_valid == 0);
	CHECK(info->bootup_mclk_khz == 0u);
	CHECK(info->bootup_mclk_10khz == 0u);
	CHECK(info->firmware_capability == 0u);
}

static void test_clock_helpers(void)
{
	CHECK(xtx_vbios_clk_khz(0u) == 0ULL);
	CHECK(xtx_vbios_clk_mhz_floor(0u) == 0u);
	CHECK(xtx_vbios_clk_mhz_rem_10khz(0u) == 0u);

	CHECK(xtx_vbios_clk_khz(96000u) == 960000ULL);
	CHECK(xtx_vbios_clk_mhz_floor(96000u) == 960u);
	CHECK(xtx_vbios_clk_mhz_rem_10khz(96000u) == 0u);

	CHECK(xtx_vbios_clk_khz(124900u) == 1249000ULL);
	CHECK(xtx_vbios_clk_mhz_floor(124900u) == 1249u);
	CHECK(xtx_vbios_clk_mhz_rem_10khz(124900u) == 0u);

	CHECK(xtx_vbios_clk_khz(125050u) == 1250500ULL);
	CHECK(xtx_vbios_clk_mhz_floor(125050u) == 1250u);
	CHECK(xtx_vbios_clk_mhz_rem_10khz(125050u) == 50u);

	// Must not overflow 32-bit multiplication.
	CHECK(xtx_vbios_clk_khz(0xffffffffu) == 42949672950ULL);
	CHECK(xtx_vbios_clk_mhz_floor(0xffffffffu) == 42949672u);
	CHECK(xtx_vbios_clk_mhz_rem_10khz(0xffffffffu) == 95u);
}

static void test_training_flags_and_clocks(void)
{
	uint8_t img[2048];
	struct xtx_vbios_info info;

	// Capability flag variations.
	const struct {
		uint32_t cap;
		enum xtx_vbios_tri expected;
	} cap_cases[] = {
		{ 0x00000000u, XTX_VBIOS_CLEAR },
		{ 0x00000200u, XTX_VBIOS_CLEAR }, // SRAM ECC bit set, training bit clear
		{ 0x00000400u, XTX_VBIOS_SET },
		{ 0x00000600u, XTX_VBIOS_SET },
		{ 0xfffffbffu, XTX_VBIOS_CLEAR }, // all bits except 0x400 set
		{ 0xffffffffu, XTX_VBIOS_SET }
	};

	for (size_t i = 0; i < sizeof(cap_cases) / sizeof(cap_cases[0]); ++i) {
		struct synth_bios_spec s = default_xtx_spec();
		s.fw_capability = cap_cases[i].cap;
		build_bios(img, sizeof(img), &s);
		poison_info(&info);
		CHECK(xtx_vbios_parse_image(img, s.image_size, &info) == XTX_VBIOS_OK);
		CHECK(info.status == XTX_VBIOS_OK);
		CHECK(info.mem_training == cap_cases[i].expected);
		CHECK(info.firmware_capability == cap_cases[i].cap);
		CHECK(info.bootup_mclk_valid == 1);
	}

	// bootup_mclk unit cases, including 0 (unspecified -> bootup_mclk_valid == 0)
	// and > UINT32_MAX/10 (64-bit overflow check).
	const struct {
		uint32_t raw_10khz;
		int expected_valid;
		uint64_t expected_khz;
		uint32_t mhz;
		uint32_t rem;
	} clk_cases[] = {
		{ 0u,          0, 0ULL,           0u,        0u },
		{ 96000u,      1, 960000ULL,      960u,      0u },
		{ 124900u,     1, 1249000ULL,     1249u,     0u },
		{ 125050u,     1, 1250500ULL,     1250u,     50u },
		{ 0x80000001u, 1, 21474836490ULL, 21474836u, 49u },
		{ 0xffffffffu, 1, 42949672950ULL, 42949672u, 95u }
	};

	for (size_t i = 0; i < sizeof(clk_cases) / sizeof(clk_cases[0]); ++i) {
		struct synth_bios_spec s = default_xtx_spec();
		s.bootup_mclk_10khz = clk_cases[i].raw_10khz;
		s.fw_capability = (i == 0u) ? 0u : XTX_VBIOS_CAP_2STAGE_MEM_TRAINING;
		build_bios(img, sizeof(img), &s);
		poison_info(&info);
		CHECK(xtx_vbios_parse_image(img, s.image_size, &info) == XTX_VBIOS_OK);
		CHECK(info.bootup_mclk_valid == clk_cases[i].expected_valid);
		CHECK(info.bootup_mclk_10khz == clk_cases[i].raw_10khz);
		CHECK(info.bootup_mclk_khz == clk_cases[i].expected_khz);
		CHECK(info.mem_training == (i == 0u ? XTX_VBIOS_CLEAR : XTX_VBIOS_SET));
		CHECK(xtx_vbios_clk_mhz_floor(info.bootup_mclk_10khz) == clk_cases[i].mhz);
		CHECK(xtx_vbios_clk_mhz_rem_10khz(info.bootup_mclk_10khz) == clk_cases[i].rem);
	}
}

static void test_supported_and_unsupported_versions(void)
{
	uint8_t img[4096];
	struct xtx_vbios_info info;

	// Supported v3.1..v3.4 with exact 72-byte (0x48) minimum and 88/92/108-byte v3.4 sizes.
	const struct {
		uint8_t crev;
		uint16_t size;
	} ok_versions[] = {
		{ 1u, 0x48u },
		{ 2u, 0x48u },
		{ 3u, 0x48u },
		{ 4u, 0x48u },
		{ 4u, 0x58u },
		{ 4u, 0x5cu },
		{ 4u, 0x6cu }
	};

	for (size_t i = 0; i < sizeof(ok_versions) / sizeof(ok_versions[0]); ++i) {
		struct synth_bios_spec s = default_xtx_spec();
		s.fwinfo_frev = 3u;
		s.fwinfo_crev = ok_versions[i].crev;
		s.fwinfo_size = ok_versions[i].size;
		s.bootup_mclk_10khz = 96000u + (uint32_t)i * 100u;
		s.fw_capability = (i & 1u) ? XTX_VBIOS_CAP_2STAGE_MEM_TRAINING : 0u;
		build_bios(img, sizeof(img), &s);
		poison_info(&info);
		CHECK(xtx_vbios_parse_image(img, s.image_size, &info) == XTX_VBIOS_OK);
		CHECK(info.fwinfo_frev == 3u);
		CHECK(info.fwinfo_crev == ok_versions[i].crev);
		CHECK(info.fwinfo_size == ok_versions[i].size);
		CHECK(info.bootup_mclk_valid == 1);
		CHECK(info.bootup_mclk_10khz == s.bootup_mclk_10khz);
		CHECK(info.mem_training == ((i & 1u) ? XTX_VBIOS_SET : XTX_VBIOS_CLEAR));
	}

	// Unsupported ROM header revisions (must be atom_rom_header_v2_2 or v2_3: 2.2 / 2.3).
	// Explicitly test with fw_capability == 0 AND 0x400 to ensure no false CLEAR.
	const struct {
		uint8_t frev;
		uint8_t crev;
	} bad_rom_versions[] = {
		{ 0u, 0u },
		{ 1u, 1u },
		{ 2u, 1u },
		{ 2u, 4u },
		{ 3u, 0u },
		{ 255u, 255u }
	};

	for (size_t i = 0; i < sizeof(bad_rom_versions) / sizeof(bad_rom_versions[0]); ++i) {
		for (int c = 0; c < 2; ++c) {
			struct synth_bios_spec s = default_xtx_spec();
			s.rom_frev = bad_rom_versions[i].frev;
			s.rom_crev = bad_rom_versions[i].crev;
			s.fw_capability = c ? XTX_VBIOS_CAP_2STAGE_MEM_TRAINING : 0u;
			build_bios(img, sizeof(img), &s);
			poison_info(&info);
			CHECK(xtx_vbios_parse_image(img, s.image_size, &info) ==
			      XTX_VBIOS_ERR_UNSUPPORTED_VERSION);
			assert_safe_error(&info, XTX_VBIOS_ERR_UNSUPPORTED_VERSION);
			CHECK(info.rom_frev == bad_rom_versions[i].frev);
			CHECK(info.rom_crev == bad_rom_versions[i].crev);
		}
	}

	// Unsupported firmwareinfo versions MUST return ERR_UNSUPPORTED_VERSION
	// and keep mem_training == UNKNOWN and bootup_mclk_valid == 0.
	// Crucially includes v3.5 where +0x08..+0x0f became bootup_clk_reserved[2].
	const struct {
		uint8_t frev;
		uint8_t crev;
	} bad_fwi_versions[] = {
		{ 2u, 1u },
		{ 2u, 2u },
		{ 3u, 0u },
		{ 3u, 5u },
		{ 3u, 6u },
		{ 4u, 0u }
	};

	for (size_t i = 0; i < sizeof(bad_fwi_versions) / sizeof(bad_fwi_versions[0]); ++i) {
		struct synth_bios_spec s = default_xtx_spec();
		s.fwinfo_frev = bad_fwi_versions[i].frev;
		s.fwinfo_crev = bad_fwi_versions[i].crev;
		s.fw_capability = XTX_VBIOS_CAP_2STAGE_MEM_TRAINING; // must NOT be read
		s.bootup_mclk_10khz = 124900u;                       // must NOT be read
		build_bios(img, sizeof(img), &s);
		poison_info(&info);
		CHECK(xtx_vbios_parse_image(img, s.image_size, &info) ==
		      XTX_VBIOS_ERR_UNSUPPORTED_VERSION);
		assert_safe_error(&info, XTX_VBIOS_ERR_UNSUPPORTED_VERSION);
		CHECK(info.fwinfo_frev == bad_fwi_versions[i].frev);
		CHECK(info.fwinfo_crev == bad_fwi_versions[i].crev);
		CHECK(info.fwinfo_size == s.fwinfo_size);
	}

	// Unsupported master data table versions (must be v2.1).
	const struct {
		uint8_t frev;
		uint8_t crev;
	} bad_data_versions[] = {
		{ 1u, 1u },
		{ 2u, 0u },
		{ 2u, 2u },
		{ 3u, 0u }
	};

	for (size_t i = 0; i < sizeof(bad_data_versions) / sizeof(bad_data_versions[0]); ++i) {
		struct synth_bios_spec s = default_xtx_spec();
		s.data_frev = bad_data_versions[i].frev;
		s.data_crev = bad_data_versions[i].crev;
		build_bios(img, sizeof(img), &s);
		poison_info(&info);
		CHECK(xtx_vbios_parse_image(img, s.image_size, &info) ==
		      XTX_VBIOS_ERR_UNSUPPORTED_VERSION);
		assert_safe_error(&info, XTX_VBIOS_ERR_UNSUPPORTED_VERSION);
		CHECK(info.master_data_frev == bad_data_versions[i].frev);
		CHECK(info.master_data_crev == bad_data_versions[i].crev);
	}
	// Exact minimum structuresize boundaries: rom_hdr_size == 0x22, data_size == 0x0e, fwinfo_size == 0x48.
	{
		struct synth_bios_spec s = default_xtx_spec();
		s.rom_hdr_size = XTX_VBIOS_ROM_HDR_MIN_SIZE;
		s.data_size = XTX_VBIOS_MASTER_DATA_MIN_SIZE;
		s.fwinfo_size = XTX_VBIOS_FWINFO_MIN_SIZE;
		build_bios(img, sizeof(img), &s);
		poison_info(&info);
		CHECK(xtx_vbios_parse_image(img, s.image_size, &info) == XTX_VBIOS_OK);
		CHECK(info.mem_training == XTX_VBIOS_SET);
		CHECK(info.bootup_mclk_valid == 1);
	}

	// VFCT inside a larger buffer (buf_len > acpi_len) ignores bytes past acpi_len.
	{
		uint8_t padded[4096];
		memset(padded, 0xff, sizeof(padded));
		struct synth_bios_spec s = default_xtx_spec();
		build_bios(img, sizeof(img), &s);
		struct synth_vfct_rec rec = {
			0x03u, 0u, 0u, 0x1002u, 0x744cu, 0x1002u, 0x0e3au, 0xc8u,
			img, (uint32_t)s.image_size
		};
		size_t vlen = build_vfct(padded, sizeof(padded), &rec, 1u);
		struct xtx_vfct_query q;
		memset(&q, 0, sizeof(q));
		q.bus = 0x03u; q.vendor = 0x1002u; q.device = 0x744cu;
		poison_info(&info);
		CHECK(vlen < sizeof(padded));
		CHECK(xtx_vbios_parse_vfct(padded, sizeof(padded), &q, &info, NULL) == XTX_VBIOS_OK);
		CHECK(info.mem_training == XTX_VBIOS_SET);
	}

	// Unsupported v3.5 wrapped in VFCT still returns ERR_UNSUPPORTED_VERSION and UNKNOWN.
	{
		uint8_t vfct[4096];
		struct synth_bios_spec s = default_xtx_spec();
		s.fwinfo_frev = 3u;
		s.fwinfo_crev = 5u;
		s.fw_capability = XTX_VBIOS_CAP_2STAGE_MEM_TRAINING;
		build_bios(img, sizeof(img), &s);
		struct synth_vfct_rec rec = {
			0x03u, 0u, 0u, 0x1002u, 0x744cu, 0x1002u, 0x0e3au, 0xc8u,
			img, (uint32_t)s.image_size
		};
		size_t vlen = build_vfct(vfct, sizeof(vfct), &rec, 1u);
		struct xtx_vfct_query q;
		memset(&q, 0, sizeof(q));
		q.bus = 0x03u; q.vendor = 0x1002u; q.device = 0x744cu;
		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q, &info, NULL) ==
		      XTX_VBIOS_ERR_UNSUPPORTED_VERSION);
		assert_safe_error(&info, XTX_VBIOS_ERR_UNSUPPORTED_VERSION);
		CHECK(info.fwinfo_frev == 3u && info.fwinfo_crev == 5u);
	}
}

static void test_vfct_mixed_and_identity(void)
{
	uint8_t img_xtx[2048];
	uint8_t img_610m[2048];
	uint8_t img_twin[2048];
	uint8_t vfct[8192];
	struct xtx_vbios_info info;
	struct xtx_vfct_match meta;

	// XTX: 03:00.0 1002:744c, training SET, mclk 124900 (1249 MHz), rev 0xc8.
	struct synth_bios_spec s_xtx = default_xtx_spec();
	s_xtx.ssvid = 0x1002u;
	s_xtx.ssid = 0x0e3au;
	s_xtx.fw_revision = 0x00220304u;
	s_xtx.bootup_mclk_10khz = 124900u;
	s_xtx.fw_capability = XTX_VBIOS_CAP_2STAGE_MEM_TRAINING;
	build_bios(img_xtx, sizeof(img_xtx), &s_xtx);

	// 610M: 75:00.0 1002:13c0, training CLEAR, mclk 160000 (1600 MHz), rev 0xc1.
	struct synth_bios_spec s_610m = default_xtx_spec();
	s_610m.fwinfo_crev = 3u;
	s_610m.fwinfo_size = 0x48u;
	s_610m.ssvid = 0x1458u;
	s_610m.ssid = 0xd000u;
	s_610m.fw_revision = 0x00150100u;
	s_610m.bootup_mclk_10khz = 160000u;
	s_610m.fw_capability = 0u;
	build_bios(img_610m, sizeof(img_610m), &s_610m);

	// Twin XTX on bus 0x04: 04:00.0 1002:744c, training CLEAR, mclk 96000.
	struct synth_bios_spec s_twin = default_xtx_spec();
	s_twin.ssvid = 0x1002u;
	s_twin.ssid = 0x0e3bu;
	s_twin.fw_revision = 0x00220305u;
	s_twin.bootup_mclk_10khz = 96000u;
	s_twin.fw_capability = 0u;
	build_bios(img_twin, sizeof(img_twin), &s_twin);

	struct synth_vfct_rec rec_610m = {
		0x75u, 0u, 0u, 0x1002u, 0x13c0u, 0x1458u, 0xd000u, 0xc1u,
		img_610m, (uint32_t)s_610m.image_size
	};
	struct synth_vfct_rec rec_xtx = {
		0x03u, 0u, 0u, 0x1002u, 0x744cu, 0x1002u, 0x0e3au, 0xc8u,
		img_xtx, (uint32_t)s_xtx.image_size
	};
	struct synth_vfct_rec rec_twin = {
		0x04u, 0u, 0u, 0x1002u, 0x744cu, 0x1002u, 0x0e3bu, 0xc8u,
		img_twin, (uint32_t)s_twin.image_size
	};

	struct xtx_vfct_query q_xtx;
	memset(&q_xtx, 0, sizeof(q_xtx));
	q_xtx.bus = 0x03u; q_xtx.dev = 0u; q_xtx.fn = 0u;
	q_xtx.vendor = 0x1002u; q_xtx.device = 0x744cu;

	struct xtx_vfct_query q_610m;
	memset(&q_610m, 0, sizeof(q_610m));
	q_610m.bus = 0x75u; q_610m.dev = 0u; q_610m.fn = 0u;
	q_610m.vendor = 0x1002u; q_610m.device = 0x13c0u;

	// Order 1: [610M, XTX] and Order 2: [XTX, 610M].
	for (int order = 0; order < 2; ++order) {
		struct synth_vfct_rec recs[2];
		recs[0] = (order == 0) ? rec_610m : rec_xtx;
		recs[1] = (order == 0) ? rec_xtx : rec_610m;
		size_t vlen = build_vfct(vfct, sizeof(vfct), recs, 2u);

		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_xtx, &info, &meta) == XTX_VBIOS_OK);
		CHECK(info.mem_training == XTX_VBIOS_SET);
		CHECK(info.bootup_mclk_10khz == 124900u);
		CHECK(info.bootup_mclk_khz == 1249000ULL);
		CHECK(info.firmware_revision == 0x00220304u);
		CHECK(info.rom_subsystem_vendor_id == 0x1002u);
		CHECK(info.rom_subsystem_id == 0x0e3au);
		CHECK(meta.record_index == (order == 0 ? 1u : 0u));
		CHECK(meta.total_records == 2u);
		CHECK(meta.revision == 0xc8u);

		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_610m, &info, &meta) == XTX_VBIOS_OK);
		CHECK(info.mem_training == XTX_VBIOS_CLEAR);
		CHECK(info.bootup_mclk_10khz == 160000u);
		CHECK(info.bootup_mclk_khz == 1600000ULL);
		CHECK(info.firmware_revision == 0x00150100u);
		CHECK(meta.record_index == (order == 0 ? 0u : 1u));
		CHECK(meta.total_records == 2u);
		CHECK(meta.revision == 0xc1u);
	}

	// Non-matching zero-length record does not break valid XTX lookup.
	{
		struct synth_vfct_rec empty_other = rec_610m;
		empty_other.imglen = 0u;
		struct synth_vfct_rec recs[2] = { empty_other, rec_xtx };
		size_t vlen = build_vfct(vfct, sizeof(vfct), recs, 2u);
		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_xtx, &info, NULL) == XTX_VBIOS_OK);
		CHECK(info.mem_training == XTX_VBIOS_SET);
	}

	// Zero-length MATCHING record returns ERR_TRUNCATED.
	{
		struct synth_vfct_rec empty_xtx = rec_xtx;
		empty_xtx.imglen = 0u;
		struct synth_vfct_rec recs[2] = { rec_610m, empty_xtx };
		size_t vlen = build_vfct(vfct, sizeof(vfct), recs, 2u);
		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_xtx, &info, &meta) ==
		      XTX_VBIOS_ERR_TRUNCATED);
		assert_safe_error(&info, XTX_VBIOS_ERR_TRUNCATED);
		CHECK(meta.image_length == 0u);
		CHECK(meta.record_index == 1u);
	}

	// Duplicate XTX records -> ERR_AMBIGUOUS.
	{
		struct synth_vfct_rec dup_xtx = rec_xtx;
		dup_xtx.img = img_twin;
		dup_xtx.imglen = (uint32_t)s_twin.image_size;
		struct synth_vfct_rec recs[3] = { rec_xtx, rec_610m, dup_xtx };
		size_t vlen = build_vfct(vfct, sizeof(vfct), recs, 3u);
		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_xtx, &info, &meta) ==
		      XTX_VBIOS_ERR_AMBIGUOUS);
		assert_safe_error(&info, XTX_VBIOS_ERR_AMBIGUOUS);
		// Non-duplicated 610M in the same table still succeeds.
		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_610m, &info, &meta) == XTX_VBIOS_OK);
		CHECK(info.mem_training == XTX_VBIOS_CLEAR);
	}

	// Conflicting vendor/device IDs at the SAME BDF (03:00.0) in BOTH orders -> ERR_AMBIGUOUS.
	{
		struct synth_vfct_rec conflict_dev = rec_610m;
		conflict_dev.bus = 0x03u;
		struct synth_vfct_rec conflict_ven = rec_xtx;
		conflict_ven.vendor = 0x8086u;

		for (int order = 0; order < 2; ++order) {
			struct synth_vfct_rec recs[2];
			recs[0] = (order == 0) ? rec_xtx : conflict_dev;
			recs[1] = (order == 0) ? conflict_dev : rec_xtx;
			size_t vlen = build_vfct(vfct, sizeof(vfct), recs, 2u);
			poison_info(&info);
			CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_xtx, &info, &meta) ==
			      XTX_VBIOS_ERR_AMBIGUOUS);
			assert_safe_error(&info, XTX_VBIOS_ERR_AMBIGUOUS);

			recs[0] = (order == 0) ? rec_xtx : conflict_ven;
			recs[1] = (order == 0) ? conflict_ven : rec_xtx;
			vlen = build_vfct(vfct, sizeof(vfct), recs, 2u);
			poison_info(&info);
			CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_xtx, &info, &meta) ==
			      XTX_VBIOS_ERR_AMBIGUOUS);
			assert_safe_error(&info, XTX_VBIOS_ERR_AMBIGUOUS);
		}
	}

	// Physical board identity fixture: XFX RX 7900 XTX (1002:744c rev c8, 1eae:7901 at 03:00.0)
	// alongside ASUS Radeon 610M (1002:13c0 rev c2, 1043:8877 at 75:00.0).
	{
		uint8_t img_xfx[2048];
		uint8_t img_asus[2048];
		struct synth_bios_spec s_xfx = default_xtx_spec();
		s_xfx.ssvid = 0x1eaeu; s_xfx.ssid = 0x7901u;
		s_xfx.fw_capability = 0u;
		s_xfx.bootup_mclk_10khz = 124900u;
		build_bios(img_xfx, sizeof(img_xfx), &s_xfx);

		struct synth_bios_spec s_asus = default_xtx_spec();
		s_asus.ssvid = 0x1043u; s_asus.ssid = 0x8877u;
		s_asus.fw_capability = XTX_VBIOS_CAP_2STAGE_MEM_TRAINING;
		s_asus.bootup_mclk_10khz = 160000u;
		build_bios(img_asus, sizeof(img_asus), &s_asus);

		struct synth_vfct_rec r_asus = {
			0x75u, 0u, 0u, 0x1002u, 0x13c0u, 0x1043u, 0x8877u, 0xc2u,
			img_asus, (uint32_t)s_asus.image_size
		};
		struct synth_vfct_rec r_xfx = {
			0x03u, 0u, 0u, 0x1002u, 0x744cu, 0x1eaeu, 0x7901u, 0xc8u,
			img_xfx, (uint32_t)s_xfx.image_size
		};
		struct synth_vfct_rec recs[2] = { r_asus, r_xfx };
		size_t vlen = build_vfct(vfct, sizeof(vfct), recs, 2u);

		struct xtx_vfct_query q_xfx = q_xtx;
		q_xfx.check_subsys = 1; q_xfx.ssvid = 0x1eaeu; q_xfx.ssid = 0x7901u;
		q_xfx.check_revision = 1; q_xfx.revision = 0xc8u;
		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_xfx, &info, &meta) == XTX_VBIOS_OK);
		CHECK(info.mem_training == XTX_VBIOS_CLEAR);
		CHECK(info.bootup_mclk_valid == 1 && info.bootup_mclk_10khz == 124900u);
		CHECK(info.rom_subsystem_vendor_id == 0x1eaeu && info.rom_subsystem_id == 0x7901u);
	}

	// Twin XTX on different bus (04:00.0 vs 03:00.0) disambiguates cleanly.
	{
		struct synth_vfct_rec recs[2] = { rec_xtx, rec_twin };
		size_t vlen = build_vfct(vfct, sizeof(vfct), recs, 2u);
		struct xtx_vfct_query q_twin = q_xtx;
		q_twin.bus = 0x04u;

		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_xtx, &info, &meta) == XTX_VBIOS_OK);
		CHECK(info.mem_training == XTX_VBIOS_SET);
		CHECK(info.bootup_mclk_10khz == 124900u);

		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_twin, &info, &meta) == XTX_VBIOS_OK);
		CHECK(info.mem_training == XTX_VBIOS_CLEAR);
		CHECK(info.bootup_mclk_10khz == 96000u);

		// Wrong bus, wrong device on same bus, wrong function, wrong vendor -> NOT_FOUND.
		struct xtx_vfct_query q_bad = q_xtx;
		q_bad.bus = 0x05u;
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_bad, &info, NULL) == XTX_VBIOS_ERR_NOT_FOUND);
		assert_safe_error(&info, XTX_VBIOS_ERR_NOT_FOUND);

		q_bad = q_xtx; q_bad.device = 0x13c0u;
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_bad, &info, NULL) == XTX_VBIOS_ERR_NOT_FOUND);
		assert_safe_error(&info, XTX_VBIOS_ERR_NOT_FOUND);

		q_bad = q_xtx; q_bad.fn = 1u;
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_bad, &info, NULL) == XTX_VBIOS_ERR_NOT_FOUND);
		assert_safe_error(&info, XTX_VBIOS_ERR_NOT_FOUND);

		q_bad = q_xtx; q_bad.vendor = 0x8086u;
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_bad, &info, NULL) == XTX_VBIOS_ERR_NOT_FOUND);
		assert_safe_error(&info, XTX_VBIOS_ERR_NOT_FOUND);
	}

	// Wrong device sitting on 03:00.0 (1002:13c0) must NOT match XTX query.
	{
		struct synth_vfct_rec imposter = rec_610m;
		imposter.bus = 0x03u;
		size_t vlen = build_vfct(vfct, sizeof(vfct), &imposter, 1u);
		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_xtx, &info, NULL) ==
		      XTX_VBIOS_ERR_NOT_FOUND);
		assert_safe_error(&info, XTX_VBIOS_ERR_NOT_FOUND);
	}

	// Strict subsystem & revision checks (both VFCT header and ROM header).
	{
		size_t vlen = build_vfct(vfct, sizeof(vfct), &rec_xtx, 1u);
		struct xtx_vfct_query q_strict = q_xtx;
		q_strict.check_subsys = 1;
		q_strict.ssvid = 0x1002u;
		q_strict.ssid = 0x0e3au;
		q_strict.check_revision = 1;
		q_strict.revision = 0xc8u;

		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_strict, &info, &meta) == XTX_VBIOS_OK);
		CHECK(info.mem_training == XTX_VBIOS_SET);

		// VFCT SSID mismatch.
		q_strict.ssid = 0x9999u;
		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_strict, &info, &meta) ==
		      XTX_VBIOS_ERR_IDENTITY_MISMATCH);
		assert_safe_error(&info, XTX_VBIOS_ERR_IDENTITY_MISMATCH);
		CHECK(meta.ssid == 0x0e3au);

		// VFCT revision mismatch.
		q_strict.ssid = 0x0e3au;
		q_strict.revision = 0xc9u;
		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_strict, &info, &meta) ==
		      XTX_VBIOS_ERR_IDENTITY_MISMATCH);
		assert_safe_error(&info, XTX_VBIOS_ERR_IDENTITY_MISMATCH);
		CHECK(meta.revision == 0xc8u);

		// VFCT header matches, but ROM header SSVID/SSID disagrees!
		struct synth_vfct_rec mismatch_rom = rec_xtx;
		mismatch_rom.img = img_twin; // ROM SSID is 0x0e3b, VFCT header claims 0x0e3a
		mismatch_rom.imglen = (uint32_t)s_twin.image_size;
		vlen = build_vfct(vfct, sizeof(vfct), &mismatch_rom, 1u);
		q_strict.revision = 0xc8u;
		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_strict, &info, &meta) ==
		      XTX_VBIOS_ERR_IDENTITY_MISMATCH);
		assert_safe_error(&info, XTX_VBIOS_ERR_IDENTITY_MISMATCH);
		CHECK(info.rom_subsystem_id == 0x0e3bu);
	}
}

static void test_truncation_every_layer(void)
{
	uint8_t img[2048];
	uint8_t vfct[8192];
	struct xtx_vbios_info info;
	const uint8_t *found_img = NULL;
	uint32_t found_len = 0;

	struct synth_bios_spec s = default_xtx_spec();
	build_bios(img, sizeof(img), &s);

	struct synth_vfct_rec rec_xtx = {
		0x03u, 0u, 0u, 0x1002u, 0x744cu, 0x1002u, 0x0e3au, 0xc8u,
		img, (uint32_t)s.image_size
	};
	struct xtx_vfct_query q_xtx;
	memset(&q_xtx, 0, sizeof(q_xtx));
	q_xtx.bus = 0x03u; q_xtx.vendor = 0x1002u; q_xtx.device = 0x744cu;

	size_t vlen = build_vfct(vfct, sizeof(vfct), &rec_xtx, 1u);

	// 1. VFCT header shorter than 0x4c.
	CHECK(xtx_vbios_find_vfct(vfct, 0u, &q_xtx, &found_img, &found_len, NULL) ==
	      XTX_VBIOS_ERR_TRUNCATED);
	CHECK(xtx_vbios_find_vfct(vfct, 4u, &q_xtx, &found_img, &found_len, NULL) ==
	      XTX_VBIOS_ERR_TRUNCATED);
	CHECK(xtx_vbios_find_vfct(vfct, XTX_VFCT_HDR_SIZE - 1u, &q_xtx, &found_img, &found_len, NULL) ==
	      XTX_VBIOS_ERR_TRUNCATED);

	// 2. acpi_len > buf_len (truncated ACPI table) and acpi_len < 0x4c.
	CHECK(xtx_vbios_find_vfct(vfct, vlen - 1u, &q_xtx, &found_img, &found_len, NULL) ==
	      XTX_VBIOS_ERR_TRUNCATED);
	{
		uint8_t bad[8192];
		memcpy(bad, vfct, vlen);
		w32(bad, XTX_VFCT_OFF_LENGTH, 0xffffffffu);
		CHECK(xtx_vbios_find_vfct(bad, vlen, &q_xtx, &found_img, &found_len, NULL) ==
		      XTX_VBIOS_ERR_TRUNCATED);
		w32(bad, XTX_VFCT_OFF_LENGTH, XTX_VFCT_HDR_SIZE - 1u);
		CHECK(xtx_vbios_find_vfct(bad, vlen, &q_xtx, &found_img, &found_len, NULL) ==
		      XTX_VBIOS_ERR_TRUNCATED);
	}

	// 3. VFCT image header truncated (0x1b bytes left) and payload truncated.
	{
		uint8_t bad[8192];
		memcpy(bad, vfct, vlen);
		w32(bad, XTX_VFCT_OFF_LENGTH, (uint32_t)(XTX_VFCT_HDR_SIZE + XTX_VFCT_IMG_HDR_SIZE - 1u));
		CHECK(xtx_vbios_find_vfct(bad, vlen, &q_xtx, &found_img, &found_len, NULL) ==
		      XTX_VBIOS_ERR_TRUNCATED);

		memcpy(bad, vfct, vlen);
		w32(bad, XTX_VFCT_HDR_SIZE + XTX_VFCT_IMG_OFF_LENGTH, (uint32_t)s.image_size + 1u);
		CHECK(xtx_vbios_find_vfct(bad, vlen, &q_xtx, &found_img, &found_len, NULL) ==
		      XTX_VBIOS_ERR_TRUNCATED);

		memcpy(bad, vfct, vlen);
		w32(bad, XTX_VFCT_HDR_SIZE + XTX_VFCT_IMG_OFF_LENGTH, 0xffffffffu);
		CHECK(xtx_vbios_find_vfct(bad, vlen, &q_xtx, &found_img, &found_len, NULL) ==
		      XTX_VBIOS_ERR_TRUNCATED);
	}

	// 4. Trailing record truncated AFTER a valid match (both header & payload).
	{
		struct xtx_vfct_match meta;
		memset(&meta, 0xa5, sizeof(meta));
		struct synth_vfct_rec recs[2] = { rec_xtx, rec_xtx };
		recs[1].bus = 0x75u; recs[1].device = 0x13c0u;
		size_t v2len = build_vfct(vfct, sizeof(vfct), recs, 2u);

		// Truncate second record payload via acpi_len.
		uint8_t bad[8192];
		memcpy(bad, vfct, v2len);
		w32(bad, XTX_VFCT_OFF_LENGTH, (uint32_t)(v2len - 1u));
		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(bad, v2len, &q_xtx, &info, &meta) ==
		      XTX_VBIOS_ERR_TRUNCATED);
		assert_safe_error(&info, XTX_VBIOS_ERR_TRUNCATED);
		CHECK(meta.trailing_bytes == 0u);

		// Truncate second record header (only 12 bytes past first record).
		memcpy(bad, vfct, v2len);
		w32(bad, XTX_VFCT_OFF_LENGTH, (uint32_t)(vlen + 12u));
		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(bad, v2len, &q_xtx, &info, &meta) ==
		      XTX_VBIOS_ERR_TRUNCATED);
		assert_safe_error(&info, XTX_VBIOS_ERR_TRUNCATED);
		CHECK(meta.trailing_bytes == 12u);
		CHECK(meta.image_offset == 0u && meta.image_length == 0u);
	}

	// 5. VBIOS image truncation at option ROM, ROM header, master data, firmwareinfo.
	CHECK(xtx_vbios_parse_image(img, 0u, &info) == XTX_VBIOS_ERR_TRUNCATED);
	assert_safe_error(&info, XTX_VBIOS_ERR_TRUNCATED);
	CHECK(xtx_vbios_parse_image(img, 2u, &info) == XTX_VBIOS_ERR_TRUNCATED);
	assert_safe_error(&info, XTX_VBIOS_ERR_TRUNCATED);
	CHECK(xtx_vbios_parse_image(img, XTX_VBIOS_ROM_PTR_END - 1u, &info) ==
	      XTX_VBIOS_ERR_TRUNCATED);
	assert_safe_error(&info, XTX_VBIOS_ERR_TRUNCATED);

	// ROM header cut before 8 bytes, cut before rom_hdr_size, or structuresize < 0x22.
	CHECK(xtx_vbios_parse_image(img, (size_t)s.rom_off + 7u, &info) == XTX_VBIOS_ERR_TRUNCATED);
	CHECK(xtx_vbios_parse_image(img, (size_t)s.rom_off + s.rom_hdr_size - 1u, &info) ==
	      XTX_VBIOS_ERR_TRUNCATED);
	{
		uint8_t bad[2048];
		memcpy(bad, img, s.image_size);
		w16(bad, s.rom_off, XTX_VBIOS_ROM_HDR_MIN_SIZE - 1u);
		CHECK(xtx_vbios_parse_image(bad, s.image_size, &info) == XTX_VBIOS_ERR_TRUNCATED);
		assert_safe_error(&info, XTX_VBIOS_ERR_TRUNCATED);
	}

	// Master data table cut before 4 bytes, cut before data_size, or structuresize < 0x0e.
	CHECK(xtx_vbios_parse_image(img, (size_t)s.data_off + 3u, &info) == XTX_VBIOS_ERR_TRUNCATED);
	CHECK(xtx_vbios_parse_image(img, (size_t)s.data_off + s.data_size - 1u, &info) ==
	      XTX_VBIOS_ERR_TRUNCATED);
	{
		uint8_t bad[2048];
		memcpy(bad, img, s.image_size);
		w16(bad, s.data_off, 3u);
		CHECK(xtx_vbios_parse_image(bad, s.image_size, &info) == XTX_VBIOS_ERR_TRUNCATED);
		w16(bad, s.data_off, XTX_VBIOS_MASTER_DATA_MIN_SIZE - 1u);
		CHECK(xtx_vbios_parse_image(bad, s.image_size, &info) == XTX_VBIOS_ERR_TRUNCATED);
		assert_safe_error(&info, XTX_VBIOS_ERR_TRUNCATED);
	}

	// firmwareinfo cut before 4 bytes, cut before fwinfo_size, or structuresize < 0x48
	// (rejects 48-byte, 64-byte, and 71-byte truncated prefixes).
	CHECK(xtx_vbios_parse_image(img, (size_t)s.fwinfo_off + 3u, &info) ==
	      XTX_VBIOS_ERR_TRUNCATED);
	CHECK(xtx_vbios_parse_image(img, (size_t)s.fwinfo_off + s.fwinfo_size - 1u, &info) ==
	      XTX_VBIOS_ERR_TRUNCATED);
	{
		uint8_t bad[2048];
		memcpy(bad, img, s.image_size);
		const uint16_t short_sizes[] = { 3u, XTX_VBIOS_FWINFO_CORE_SIZE, 0x30u, 0x40u, XTX_VBIOS_FWINFO_MIN_SIZE - 1u };
		for (size_t i = 0; i < sizeof(short_sizes) / sizeof(short_sizes[0]); ++i) {
			w16(bad, s.fwinfo_off, short_sizes[i]);
			poison_info(&info);
			CHECK(xtx_vbios_parse_image(bad, s.image_size, &info) == XTX_VBIOS_ERR_TRUNCATED);
			assert_safe_error(&info, XTX_VBIOS_ERR_TRUNCATED);
		}
	}
}

static void test_invalid_offsets_and_wraparound(void)
{
	uint8_t img[2048];
	uint8_t vfct[4096];
	struct xtx_vbios_info info;
	const uint8_t *found_img = NULL;
	uint32_t found_len = 0;

	struct synth_bios_spec s = default_xtx_spec();
	build_bios(img, sizeof(img), &s);

	struct xtx_vfct_query q;
	memset(&q, 0, sizeof(q));
	q.bus = 0x03u; q.vendor = 0x1002u; q.device = 0x744cu;

	// VFCT invalid VBIOSImageOffset (< 0x4c, > acpi_len, == acpi_len).
	{
		struct synth_vfct_rec rec = {
			0x03u, 0u, 0u, 0x1002u, 0x744cu, 0u, 0u, 0u,
			img, (uint32_t)s.image_size
		};
		size_t vlen = build_vfct(vfct, sizeof(vfct), &rec, 1u);

		const uint32_t bad_offs[] = { 0u, 0x34u, XTX_VFCT_HDR_SIZE - 1u, (uint32_t)vlen + 1u, 0xffffffffu };
		for (size_t i = 0; i < sizeof(bad_offs) / sizeof(bad_offs[0]); ++i) {
			uint8_t bad[4096];
			memcpy(bad, vfct, vlen);
			w32(bad, XTX_VFCT_OFF_IMAGE_OFFSET, bad_offs[i]);
			CHECK(xtx_vbios_find_vfct(bad, vlen, &q, &found_img, &found_len, NULL) ==
			      XTX_VBIOS_ERR_OFFSET);
		}

		// Empty VFCT (VBIOSImageOffset == acpi_len) -> NOT_FOUND.
		size_t empty_len = build_vfct(vfct, sizeof(vfct), NULL, 0u);
		CHECK(empty_len == XTX_VFCT_HDR_SIZE);
		CHECK(xtx_vbios_find_vfct(vfct, empty_len, &q, &found_img, &found_len, NULL) ==
		      XTX_VBIOS_ERR_NOT_FOUND);
	}

	// VBIOS invalid rom_off, master_data_off, fwinfo_off.
	const uint16_t bad_rom_offs[] = { 0u, 1u, XTX_VBIOS_ROM_PTR_END - 1u, (uint16_t)s.image_size, 0xffffu };
	for (size_t i = 0; i < sizeof(bad_rom_offs) / sizeof(bad_rom_offs[0]); ++i) {
		uint8_t bad[2048];
		memcpy(bad, img, s.image_size);
		w16(bad, XTX_VBIOS_ROM_TABLE_PTR, bad_rom_offs[i]);
		poison_info(&info);
		CHECK(xtx_vbios_parse_image(bad, s.image_size, &info) == XTX_VBIOS_ERR_OFFSET);
		assert_safe_error(&info, XTX_VBIOS_ERR_OFFSET);
	}

	const uint16_t bad_data_offs[] = { 0u, 1u, XTX_VBIOS_ROM_PTR_END - 1u, (uint16_t)s.image_size, 0xffffu };
	for (size_t i = 0; i < sizeof(bad_data_offs) / sizeof(bad_data_offs[0]); ++i) {
		uint8_t bad[2048];
		memcpy(bad, img, s.image_size);
		w16(bad, (size_t)s.rom_off + XTX_VBIOS_ROM_DATA_PTR_OFF, bad_data_offs[i]);
		poison_info(&info);
		CHECK(xtx_vbios_parse_image(bad, s.image_size, &info) == XTX_VBIOS_ERR_OFFSET);
		assert_safe_error(&info, XTX_VBIOS_ERR_OFFSET);
	}

	// fwinfo_off == 0 -> ERR_NO_TABLE; < 0x4a or >= len -> ERR_OFFSET.
	{
		uint8_t bad[2048];
		memcpy(bad, img, s.image_size);
		w16(bad, (size_t)s.data_off + XTX_VBIOS_MASTER_DATA_FWI_OFF, 0u);
		poison_info(&info);
		CHECK(xtx_vbios_parse_image(bad, s.image_size, &info) == XTX_VBIOS_ERR_NO_TABLE);
		assert_safe_error(&info, XTX_VBIOS_ERR_NO_TABLE);
	}
	const uint16_t bad_fwi_offs[] = { 1u, XTX_VBIOS_ROM_PTR_END - 1u, (uint16_t)s.image_size, 0xffffu };
	for (size_t i = 0; i < sizeof(bad_fwi_offs) / sizeof(bad_fwi_offs[0]); ++i) {
		uint8_t bad[2048];
		memcpy(bad, img, s.image_size);
		w16(bad, (size_t)s.data_off + XTX_VBIOS_MASTER_DATA_FWI_OFF, bad_fwi_offs[i]);
		poison_info(&info);
		CHECK(xtx_vbios_parse_image(bad, s.image_size, &info) == XTX_VBIOS_ERR_OFFSET);
		assert_safe_error(&info, XTX_VBIOS_ERR_OFFSET);
	}

	// Overlapping tables (ROM <-> master data, ROM <-> fwinfo, master data <-> fwinfo)
	// must be rejected with ERR_OFFSET and UNKNOWN even when fw_capability == 0.
	{
		struct synth_bios_spec ov = default_xtx_spec();
		ov.fw_capability = 0u;
		ov.fwinfo_off = (uint16_t)(ov.data_off + 16u); // overlaps master data table
		build_bios(img, sizeof(img), &ov);
		poison_info(&info);
		CHECK(xtx_vbios_parse_image(img, ov.image_size, &info) == XTX_VBIOS_ERR_OFFSET);
		assert_safe_error(&info, XTX_VBIOS_ERR_OFFSET);

		ov = default_xtx_spec();
		ov.fw_capability = 0u;
		ov.fwinfo_off = (uint16_t)(ov.rom_off + 0x24u); // overlaps ROM header [0x100, 0x128)
		build_bios(img, sizeof(img), &ov);
		poison_info(&info);
		CHECK(xtx_vbios_parse_image(img, ov.image_size, &info) == XTX_VBIOS_ERR_OFFSET);
		assert_safe_error(&info, XTX_VBIOS_ERR_OFFSET);

		ov = default_xtx_spec();
		ov.fw_capability = 0u;
		ov.data_off = (uint16_t)(ov.rom_off + 0x24u); // overlaps ROM header [0x100, 0x128)
		build_bios(img, sizeof(img), &ov);
		poison_info(&info);
		CHECK(xtx_vbios_parse_image(img, ov.image_size, &info) == XTX_VBIOS_ERR_OFFSET);
		assert_safe_error(&info, XTX_VBIOS_ERR_OFFSET);

		// Restore clean default image for wraparound checks below.
		s = default_xtx_spec();
		build_bios(img, sizeof(img), &s);
	}

	// 0xffff wraparound tests on 64 KiB buffer and 0xffff structuresize fields.
	{
		uint8_t *big = (uint8_t *)calloc(1u, 0x10000u);
		assert(big != NULL);
		memcpy(big, img, s.image_size);

		// rom_off = 0xffff with len = 0x10000 -> 1 byte left -> ERR_TRUNCATED.
		w16(big, XTX_VBIOS_ROM_TABLE_PTR, 0xffffu);
		CHECK(xtx_vbios_parse_image(big, 0x10000u, &info) == XTX_VBIOS_ERR_TRUNCATED);
		assert_safe_error(&info, XTX_VBIOS_ERR_TRUNCATED);

		// rom_hdr_size = 0xffff -> ERR_TRUNCATED.
		memcpy(big, img, s.image_size);
		w16(big, s.rom_off, 0xffffu);
		CHECK(xtx_vbios_parse_image(big, 0x10000u, &info) == XTX_VBIOS_ERR_TRUNCATED);

		// master_data_size = 0xffff -> ERR_TRUNCATED.
		memcpy(big, img, s.image_size);
		w16(big, s.data_off, 0xffffu);
		CHECK(xtx_vbios_parse_image(big, 0x10000u, &info) == XTX_VBIOS_ERR_TRUNCATED);

		// fwinfo_size = 0xffff -> ERR_TRUNCATED.
		memcpy(big, img, s.image_size);
		w16(big, s.fwinfo_off, 0xffffu);
		CHECK(xtx_vbios_parse_image(big, 0x10000u, &info) == XTX_VBIOS_ERR_TRUNCATED);

		free(big);
	}
}

static void test_signatures_magic_and_args(void)
{
	uint8_t img[2048];
	uint8_t vfct[4096];
	struct xtx_vbios_info info;
	struct xtx_vfct_match meta;
	const uint8_t *found_img = NULL;
	uint32_t found_len = 0;

	// "ATOM" accepted; byte-swapped "MOTA" rejected as unsupported.
	struct synth_bios_spec s = default_xtx_spec();
	s.use_mota = 0;
	build_bios(img, sizeof(img), &s);
	CHECK(xtx_vbios_parse_image(img, s.image_size, &info) == XTX_VBIOS_OK);
	CHECK(info.rom_header_mota == 0);

	s.use_mota = 1;
	s.fw_capability = 0u;
	build_bios(img, sizeof(img), &s);
	poison_info(&info);
	CHECK(xtx_vbios_parse_image(img, s.image_size, &info) == XTX_VBIOS_ERR_UNSUPPORTED_VERSION);
	assert_safe_error(&info, XTX_VBIOS_ERR_UNSUPPORTED_VERSION);
	CHECK(info.rom_header_mota == 1);
	s.use_mota = 0;

	// Bad ATOM signature.
	memcpy(img + s.rom_off + 4u, "ATON", 4u);
	poison_info(&info);
	CHECK(xtx_vbios_parse_image(img, s.image_size, &info) == XTX_VBIOS_ERR_MAGIC);
	assert_safe_error(&info, XTX_VBIOS_ERR_MAGIC);

	// Bad PCI option ROM magic (not 0x55 0xaa).
	build_bios(img, sizeof(img), &s);
	img[1] = 0xabu;
	poison_info(&info);
	CHECK(xtx_vbios_parse_image(img, s.image_size, &info) == XTX_VBIOS_ERR_MAGIC);
	assert_safe_error(&info, XTX_VBIOS_ERR_MAGIC);

	// Bad VFCT signature.
	struct synth_vfct_rec rec = {
		0x03u, 0u, 0u, 0x1002u, 0x744cu, 0u, 0u, 0u,
		img, (uint32_t)s.image_size
	};
	size_t vlen = build_vfct(vfct, sizeof(vfct), &rec, 1u);
	vfct[3] = 'S';
	struct xtx_vfct_query q;
	memset(&q, 0, sizeof(q));
	q.bus = 0x03u; q.vendor = 0x1002u; q.device = 0x744cu;
	CHECK(xtx_vbios_find_vfct(vfct, vlen, &q, &found_img, &found_len, &meta) ==
	      XTX_VBIOS_ERR_MAGIC);
	CHECK(found_img == NULL && found_len == 0u);

	// NULL argument handling.
	poison_info(&info);
	CHECK(xtx_vbios_parse_image(NULL, s.image_size, &info) == XTX_VBIOS_ERR_ARG);
	assert_safe_error(&info, XTX_VBIOS_ERR_ARG);
	CHECK(xtx_vbios_parse_image(img, s.image_size, NULL) == XTX_VBIOS_ERR_ARG);

	CHECK(xtx_vbios_find_vfct(NULL, vlen, &q, &found_img, &found_len, NULL) == XTX_VBIOS_ERR_ARG);
	CHECK(xtx_vbios_find_vfct(vfct, vlen, NULL, &found_img, &found_len, NULL) == XTX_VBIOS_ERR_ARG);
	CHECK(xtx_vbios_find_vfct(vfct, vlen, &q, NULL, &found_len, NULL) == XTX_VBIOS_ERR_ARG);
	CHECK(xtx_vbios_find_vfct(vfct, vlen, &q, &found_img, NULL, NULL) == XTX_VBIOS_ERR_ARG);

	poison_info(&info);
	CHECK(xtx_vbios_parse_vfct(NULL, vlen, &q, &info, NULL) == XTX_VBIOS_ERR_ARG);
	assert_safe_error(&info, XTX_VBIOS_ERR_ARG);
	CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q, NULL, &meta) == XTX_VBIOS_ERR_ARG);

	// Status & tri-state string helpers (all defined enumerators).
	CHECK(strcmp(xtx_vbios_status_str(XTX_VBIOS_OK), "ok") == 0);
	CHECK(strcmp(xtx_vbios_status_str(XTX_VBIOS_ERR_ARG), "invalid-arg") == 0);
	CHECK(strcmp(xtx_vbios_status_str(XTX_VBIOS_ERR_TRUNCATED), "truncated") == 0);
	CHECK(strcmp(xtx_vbios_status_str(XTX_VBIOS_ERR_MAGIC), "bad-magic") == 0);
	CHECK(strcmp(xtx_vbios_status_str(XTX_VBIOS_ERR_OFFSET), "invalid-offset") == 0);
	CHECK(strcmp(xtx_vbios_status_str(XTX_VBIOS_ERR_UNSUPPORTED_VERSION), "unsupported-version") == 0);
	CHECK(strcmp(xtx_vbios_status_str(XTX_VBIOS_ERR_NO_TABLE), "missing-table") == 0);
	CHECK(strcmp(xtx_vbios_status_str(XTX_VBIOS_ERR_NOT_FOUND), "not-found") == 0);
	CHECK(strcmp(xtx_vbios_status_str(XTX_VBIOS_ERR_AMBIGUOUS), "ambiguous") == 0);
	CHECK(strcmp(xtx_vbios_status_str(XTX_VBIOS_ERR_IDENTITY_MISMATCH), "identity-mismatch") == 0);
	CHECK(strcmp(xtx_vbios_tri_str(XTX_VBIOS_UNKNOWN), "unknown") == 0);
	CHECK(strcmp(xtx_vbios_tri_str(XTX_VBIOS_CLEAR), "clear") == 0);
	CHECK(strcmp(xtx_vbios_tri_str(XTX_VBIOS_SET), "set") == 0);
}

static void test_rom_v2_3_and_extended_fwinfo(void)
{
	uint8_t img[2048];
	struct xtx_vbios_info info;

	// Synthetic example with an extended firmware information table.
	// ATOM ROM header 2.3, master data 2.1, FirmwareInfo 3.4 size 108 (0x6c),
	// fw_capability = 0x00104001 (bit 0x400 clear -> CLEAR),
	// bootup_mclk_in10khz = 112500 (1125 MHz = 1125000 kHz).
	{
		struct synth_bios_spec s = default_xtx_spec();
		s.rom_frev = 2u;
		s.rom_crev = 3u;
		s.ssvid = 0x1eaeu;
		s.ssid = 0x7901u;
		s.data_frev = 2u;
		s.data_crev = 1u;
		s.fwinfo_frev = 3u;
		s.fwinfo_crev = 4u;
		s.fwinfo_size = 0x6cu; // 108 bytes
		s.bootup_mclk_10khz = 112500u;
		s.fw_capability = 0x00104001u;
		build_bios(img, sizeof(img), &s);

		poison_info(&info);
		CHECK(xtx_vbios_parse_image(img, s.image_size, &info) == XTX_VBIOS_OK);
		CHECK(info.status == XTX_VBIOS_OK);
		CHECK(info.rom_frev == 2u);
		CHECK(info.rom_crev == 3u);
		CHECK(info.master_data_frev == 2u);
		CHECK(info.master_data_crev == 1u);
		CHECK(info.fwinfo_frev == 3u);
		CHECK(info.fwinfo_crev == 4u);
		CHECK(info.fwinfo_size == 108u);
		CHECK(info.firmware_capability == 0x00104001u);
		CHECK(info.mem_training == XTX_VBIOS_CLEAR);
		CHECK(info.bootup_mclk_valid == 1);
		CHECK(info.bootup_mclk_10khz == 112500u);
		CHECK(info.bootup_mclk_khz == 1125000ULL);
		CHECK(xtx_vbios_clk_mhz_floor(info.bootup_mclk_10khz) == 1125u);
		CHECK(xtx_vbios_clk_mhz_rem_10khz(info.bootup_mclk_10khz) == 0u);
		CHECK(info.rom_subsystem_vendor_id == 0x1eaeu);
		CHECK(info.rom_subsystem_id == 0x7901u);

		// Same ROM 2.3 + FirmwareInfo 3.4 size 108 with bit 0x400 set -> SET.
		s.fw_capability = 0x00104401u;
		build_bios(img, sizeof(img), &s);
		poison_info(&info);
		CHECK(xtx_vbios_parse_image(img, s.image_size, &info) == XTX_VBIOS_OK);
		CHECK(info.rom_frev == 2u);
		CHECK(info.rom_crev == 3u);
		CHECK(info.fwinfo_size == 108u);
		CHECK(info.firmware_capability == 0x00104401u);
		CHECK(info.mem_training == XTX_VBIOS_SET);
		CHECK(info.bootup_mclk_valid == 1);
		CHECK(info.bootup_mclk_khz == 1125000ULL);
	}

	// Synthetic 2-record VFCT (57,856 B XTX + 44,544 B 610M)
	// with zero VFCT SSVID/SSID on XTX 03:00.0 1002:744c (heap-allocated buffers).
	{
		const size_t xtx_len = 57856u;
		const size_t igpu_len = 44544u;
		const size_t vfct_cap = 102560u;
		uint8_t *img_xtx = (uint8_t *)calloc(1u, xtx_len);
		uint8_t *img_610m = (uint8_t *)calloc(1u, igpu_len);
		uint8_t *vfct = (uint8_t *)calloc(1u, vfct_cap);
		assert(img_xtx != NULL && img_610m != NULL && vfct != NULL);

		struct synth_bios_spec s_xtx = default_xtx_spec();
		s_xtx.image_size = xtx_len;
		s_xtx.rom_frev = 2u;
		s_xtx.rom_crev = 3u;
		s_xtx.ssvid = 0x1eaeu;
		s_xtx.ssid = 0x7901u;
		s_xtx.fwinfo_frev = 3u;
		s_xtx.fwinfo_crev = 4u;
		s_xtx.fwinfo_size = 0x6cu; // 108 bytes
		s_xtx.bootup_mclk_10khz = 112500u;
		s_xtx.fw_capability = 0x00104001u;
		build_bios(img_xtx, xtx_len, &s_xtx);

		struct synth_bios_spec s_610m = default_xtx_spec();
		s_610m.image_size = igpu_len;
		s_610m.rom_frev = 2u;
		s_610m.rom_crev = 2u;
		s_610m.ssvid = 0x1043u;
		s_610m.ssid = 0x8877u;
		s_610m.fwinfo_frev = 3u;
		s_610m.fwinfo_crev = 3u;
		s_610m.fwinfo_size = 0x48u;
		s_610m.bootup_mclk_10khz = 160000u;
		s_610m.fw_capability = XTX_VBIOS_CAP_2STAGE_MEM_TRAINING;
		build_bios(img_610m, igpu_len, &s_610m);

		struct synth_vfct_rec recs[2] = {
			{
				0x03u, 0u, 0u, 0x1002u, 0x744cu, 0u, 0u, 0xc8u,
				img_xtx, (uint32_t)xtx_len
			},
			{
				0x75u, 0u, 0u, 0x1002u, 0x13c0u, 0u, 0u, 0xc2u,
				img_610m, (uint32_t)igpu_len
			}
		};

		size_t vlen = build_vfct(vfct, vfct_cap, recs, 2u);
		CHECK(vlen == XTX_VFCT_HDR_SIZE + XTX_VFCT_IMG_HDR_SIZE + xtx_len +
		              XTX_VFCT_IMG_HDR_SIZE + igpu_len);

		struct xtx_vfct_query q_xtx;
		memset(&q_xtx, 0, sizeof(q_xtx));
		q_xtx.bus = 0x03u; q_xtx.dev = 0u; q_xtx.fn = 0u;
		q_xtx.vendor = 0x1002u; q_xtx.device = 0x744cu;
		q_xtx.check_subsys = 0;

		struct xtx_vfct_query q_610m;
		memset(&q_610m, 0, sizeof(q_610m));
		q_610m.bus = 0x75u; q_610m.dev = 0u; q_610m.fn = 0u;
		q_610m.vendor = 0x1002u; q_610m.device = 0x13c0u;
		q_610m.check_subsys = 0;

		struct xtx_vfct_match meta;
		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_xtx, &info, &meta) == XTX_VBIOS_OK);
		CHECK(info.mem_training == XTX_VBIOS_CLEAR);
		CHECK(info.bootup_mclk_valid == 1);
		CHECK(info.bootup_mclk_10khz == 112500u);
		CHECK(info.bootup_mclk_khz == 1125000ULL);
		CHECK(xtx_vbios_clk_mhz_floor(info.bootup_mclk_10khz) == 1125u);
		CHECK(xtx_vbios_clk_mhz_rem_10khz(info.bootup_mclk_10khz) == 0u);
		CHECK(info.rom_frev == 2u && info.rom_crev == 3u);
		CHECK(info.fwinfo_frev == 3u && info.fwinfo_crev == 4u && info.fwinfo_size == 108u);
		CHECK(info.rom_subsystem_vendor_id == 0x1eaeu && info.rom_subsystem_id == 0x7901u);
		CHECK(meta.ssvid == 0u && meta.ssid == 0u);
		CHECK(meta.image_length == (uint32_t)xtx_len);
		CHECK(meta.record_index == 0u && meta.total_records == 2u);

		// Strict check_subsys = 1 rejects zero VFCT SSVID/SSID safely.
		struct xtx_vfct_query q_xtx_strict = q_xtx;
		q_xtx_strict.check_subsys = 1;
		q_xtx_strict.ssvid = 0x1eaeu;
		q_xtx_strict.ssid = 0x7901u;
		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_xtx_strict, &info, &meta) ==
		      XTX_VBIOS_ERR_IDENTITY_MISMATCH);
		assert_safe_error(&info, XTX_VBIOS_ERR_IDENTITY_MISMATCH);
		CHECK(meta.ssvid == 0u && meta.ssid == 0u);

		// 610M in the same VFCT parses cleanly with zero confusion.
		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(vfct, vlen, &q_610m, &info, &meta) == XTX_VBIOS_OK);
		CHECK(info.mem_training == XTX_VBIOS_SET);
		CHECK(info.bootup_mclk_valid == 1);
		CHECK(info.bootup_mclk_10khz == 160000u);
		CHECK(info.bootup_mclk_khz == 1600000ULL);
		CHECK(info.rom_frev == 2u && info.rom_crev == 2u);
		CHECK(info.fwinfo_frev == 3u && info.fwinfo_crev == 3u && info.fwinfo_size == 72u);
		CHECK(meta.ssvid == 0u && meta.ssid == 0u);
		CHECK(meta.image_length == (uint32_t)igpu_len);
		CHECK(meta.record_index == 1u && meta.total_records == 2u);

		// Exact 102,560-byte VFCT layout (VBIOSImageOffset = 0x68, 28 bytes after 0x4c header).
		const size_t pad = vfct_cap - vlen;
		CHECK(pad == 28u);
		memmove(vfct + XTX_VFCT_HDR_SIZE + pad, vfct + XTX_VFCT_HDR_SIZE, vlen - XTX_VFCT_HDR_SIZE);
		memset(vfct + XTX_VFCT_HDR_SIZE, 0, pad);
		w32(vfct, XTX_VFCT_OFF_IMAGE_OFFSET, (uint32_t)(XTX_VFCT_HDR_SIZE + pad));
		w32(vfct, XTX_VFCT_OFF_LENGTH, (uint32_t)vfct_cap);

		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(vfct, vfct_cap, &q_xtx, &info, &meta) == XTX_VBIOS_OK);
		CHECK(info.mem_training == XTX_VBIOS_CLEAR);
		CHECK(info.bootup_mclk_khz == 1125000ULL);
		CHECK(meta.image_offset == (uint32_t)(XTX_VFCT_HDR_SIZE + pad + XTX_VFCT_IMG_HDR_SIZE));
		CHECK(meta.image_length == (uint32_t)xtx_len);
		CHECK(meta.total_records == 2u);

		poison_info(&info);
		CHECK(xtx_vbios_parse_vfct(vfct, vfct_cap, &q_610m, &info, &meta) == XTX_VBIOS_OK);
		CHECK(info.mem_training == XTX_VBIOS_SET);
		CHECK(info.bootup_mclk_khz == 1600000ULL);
		CHECK(meta.image_length == (uint32_t)igpu_len);
		CHECK(meta.total_records == 2u);

		free(vfct);
		free(img_610m);
		free(img_xtx);
	}
}

int main(void)
{
	test_clock_helpers();
	test_training_flags_and_clocks();
	test_supported_and_unsupported_versions();
	test_rom_v2_3_and_extended_fwinfo();
	test_vfct_mixed_and_identity();
	test_truncation_every_layer();
	test_invalid_offsets_and_wraparound();
	test_signatures_magic_and_args();

#ifdef __cplusplus
	printf("xtx_vbios_test (C++17): PASS (%d checks)\n", g_checks);
#else
	printf("xtx_vbios_test (C11): PASS (%d checks)\n", g_checks);
#endif
	return 0;
}
