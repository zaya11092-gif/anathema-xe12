// SPDX-License-Identifier: MIT
// Read-only, bounds-checked diagnostic parser for ACPI VFCT tables and AMD ATOM
// VBIOS firmwareinfo tables (v3.1..v3.4). Standalone C11 + C++17 header with no
// hardware access and no external dependencies.
//
// Layout references:
//   - UEFI_ACPI_VFCT, VFCT_IMAGE_HEADER (atombios.h)
//   - atom_rom_header_v2_2 / atom_rom_header_v2_3 (identical prefix through
//     subsystem_vendor_id, subsystem_id, and masterdatatable_offset),
//     atom_master_data_table_v2_1, atom_firmware_info_v3_1..v3_4 (including
//     extended v3.4 sizes such as 72/88/92/108 bytes),
//     ATOM_FIRMWARE_CAP_ENABLE_2STAGE_BIST_TRAINING (atomfirmware.h)
//
// Safety properties:
//   - Every offset and structuresize is bounds-checked without integer overflow.
//   - Unknown/unsupported tables (including firmwareinfo v3.5, where +0x08..+0x0f
//     became bootup_clk_reserved[2]) NEVER report XTX_VBIOS_CLEAR; they return
//     XTX_VBIOS_ERR_UNSUPPORTED_VERSION with mem_training = XTX_VBIOS_UNKNOWN
//     and bootup_mclk_valid = 0.
//   - VFCT parsing walks the entire table so trailing truncation and duplicate
//     records for the same PCI identity are always detected.
//   - If VFCT omits SSVID/SSID, a diagnostic lookup may use
//     check_subsys = 0 in that case and verify subsystem IDs from live PCI
//     properties and/or the parsed ATOM ROM header.
#ifndef XTX_VBIOS_H
#define XTX_VBIOS_H

#include <stddef.h>
#include <stdint.h>

// PCI Option ROM and ATOM ROM header constants (atombios.h / atomfirmware.h).
#define XTX_VBIOS_ROM_MAGIC             0xaa55u
#define XTX_VBIOS_ROM_TABLE_PTR         0x48u
#define XTX_VBIOS_ROM_PTR_END           0x4au
#define XTX_VBIOS_ROM_HDR_MIN_SIZE      0x22u
#define XTX_VBIOS_ROM_SSVID_OFF         0x18u
#define XTX_VBIOS_ROM_SSID_OFF          0x1au
#define XTX_VBIOS_ROM_DATA_PTR_OFF      0x20u

// Master data table v2.1 (atom_master_data_table_v2_1).
#define XTX_VBIOS_MASTER_DATA_FWI_INDEX 4u
#define XTX_VBIOS_MASTER_DATA_FWI_OFF   (4u + 2u * XTX_VBIOS_MASTER_DATA_FWI_INDEX)
#define XTX_VBIOS_MASTER_DATA_MIN_SIZE  (XTX_VBIOS_MASTER_DATA_FWI_OFF + 2u)

// atom_firmware_info_v3_1 .. v3_4 field offsets.
#define XTX_VBIOS_FWINFO_OFF_REVISION    0x04u
#define XTX_VBIOS_FWINFO_OFF_BOOTUP_SCLK 0x08u
#define XTX_VBIOS_FWINFO_OFF_BOOTUP_MCLK 0x0cu
#define XTX_VBIOS_FWINFO_OFF_CAPABILITY  0x10u
// Minimum bytes covering header + revision + clocks + firmware_capability.
#define XTX_VBIOS_FWINFO_CORE_SIZE       0x14u
// Minimum structuresize enforced for v3.1..v3.4 (72 bytes, matching upstream
// sizeof(struct atom_firmware_info_v3_1/v3_2/v3_3) and base v3_4 in
// atomfirmware.h; larger extended v3.4 tables such as 88/92/108 bytes are
// accepted as long as fwinfo_off + structuresize <= len). Truncated prefixes
// (< 72 B) are rejected with XTX_VBIOS_ERR_TRUNCATED.
#define XTX_VBIOS_FWINFO_MIN_SIZE        0x48u

// ATOM_FIRMWARE_CAP_ENABLE_2STAGE_BIST_TRAINING (atomfirmware.h).
#define XTX_VBIOS_CAP_2STAGE_MEM_TRAINING 0x00000400u

// ATOM bootup clock fields are encoded in 10 kHz units (100 units = 1 MHz).
#define XTX_VBIOS_CLK_UNIT_KHZ          10u
#define XTX_VBIOS_CLK_UNITS_PER_MHZ     100u

// ACPI VFCT constants (UEFI_ACPI_VFCT and VFCT_IMAGE_HEADER, atombios.h).
#define XTX_VFCT_SIGNATURE              0x54434656u /* "VFCT" LE */
#define XTX_VFCT_HDR_SIZE               0x4cu
#define XTX_VFCT_OFF_LENGTH             0x04u
#define XTX_VFCT_OFF_IMAGE_OFFSET       0x34u
#define XTX_VFCT_IMG_HDR_SIZE           0x1cu
#define XTX_VFCT_IMG_OFF_BUS            0x00u
#define XTX_VFCT_IMG_OFF_DEV            0x04u
#define XTX_VFCT_IMG_OFF_FN             0x08u
#define XTX_VFCT_IMG_OFF_VENDOR         0x0cu
#define XTX_VFCT_IMG_OFF_DEVICE         0x0eu
#define XTX_VFCT_IMG_OFF_SSVID          0x10u
#define XTX_VFCT_IMG_OFF_SSID           0x12u
#define XTX_VFCT_IMG_OFF_REVISION       0x14u
#define XTX_VFCT_IMG_OFF_LENGTH         0x18u

enum xtx_vbios_status {
	XTX_VBIOS_OK = 0,
	XTX_VBIOS_ERR_ARG,
	XTX_VBIOS_ERR_TRUNCATED,
	XTX_VBIOS_ERR_MAGIC,
	XTX_VBIOS_ERR_OFFSET,
	XTX_VBIOS_ERR_UNSUPPORTED_VERSION,
	XTX_VBIOS_ERR_NO_TABLE,
	XTX_VBIOS_ERR_NOT_FOUND,
	XTX_VBIOS_ERR_AMBIGUOUS,
	XTX_VBIOS_ERR_IDENTITY_MISMATCH
};

// Tri-state capability result so an unknown/unsupported/unparsed table can
// never be conflated with a proven clear capability bit.
enum xtx_vbios_tri {
	XTX_VBIOS_UNKNOWN = -1,
	XTX_VBIOS_CLEAR = 0,
	XTX_VBIOS_SET = 1
};

struct xtx_vbios_info {
	enum xtx_vbios_status status;
	enum xtx_vbios_tri mem_training;
	int bootup_mclk_valid;
	uint32_t firmware_revision;
	uint32_t firmware_capability;
	uint32_t bootup_sclk_10khz;
	uint32_t bootup_mclk_10khz;
	uint64_t bootup_mclk_khz;
	uint16_t rom_subsystem_vendor_id;
	uint16_t rom_subsystem_id;
	uint8_t rom_frev;
	uint8_t rom_crev;
	uint8_t master_data_frev;
	uint8_t master_data_crev;
	uint8_t fwinfo_frev;
	uint8_t fwinfo_crev;
	uint16_t fwinfo_size;
	int rom_header_mota;
};

struct xtx_vfct_query {
	uint32_t bus;
	uint32_t dev;
	uint32_t fn;
	uint16_t vendor;
	uint16_t device;
	int check_subsys;
	uint16_t ssvid;
	uint16_t ssid;
	int check_revision;
	uint32_t revision;
};

struct xtx_vfct_match {
	uint32_t bus;
	uint32_t dev;
	uint32_t fn;
	uint16_t vendor;
	uint16_t device;
	uint16_t ssvid;
	uint16_t ssid;
	uint32_t revision;
	uint32_t image_offset;
	uint32_t image_length;
	uint32_t record_index;
	uint32_t total_records;
	uint32_t trailing_bytes; // partial header after at least one complete record
};

static inline uint16_t xtx_vbios_rd16(const uint8_t *p)
{
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t xtx_vbios_rd32(const uint8_t *p)
{
	return ((uint32_t)p[0]) |
	       ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}

// Convert a raw 10 kHz ATOM clock field to kHz using 64-bit arithmetic.
static inline uint64_t xtx_vbios_clk_khz(uint32_t raw_10khz)
{
	return (uint64_t)raw_10khz * (uint64_t)XTX_VBIOS_CLK_UNIT_KHZ;
}

// Whole MHz part of a raw 10 kHz ATOM clock field (floor).
static inline uint32_t xtx_vbios_clk_mhz_floor(uint32_t raw_10khz)
{
	return raw_10khz / XTX_VBIOS_CLK_UNITS_PER_MHZ;
}

// Fractional MHz remainder in 10 kHz units (0..99, i.e., hundredths of a MHz).
static inline uint32_t xtx_vbios_clk_mhz_rem_10khz(uint32_t raw_10khz)
{
	return raw_10khz % XTX_VBIOS_CLK_UNITS_PER_MHZ;
}

static inline const char *xtx_vbios_status_str(enum xtx_vbios_status status)
{
	switch (status) {
	case XTX_VBIOS_OK:                    return "ok";
	case XTX_VBIOS_ERR_ARG:               return "invalid-arg";
	case XTX_VBIOS_ERR_TRUNCATED:         return "truncated";
	case XTX_VBIOS_ERR_MAGIC:             return "bad-magic";
	case XTX_VBIOS_ERR_OFFSET:            return "invalid-offset";
	case XTX_VBIOS_ERR_UNSUPPORTED_VERSION: return "unsupported-version";
	case XTX_VBIOS_ERR_NO_TABLE:          return "missing-table";
	case XTX_VBIOS_ERR_NOT_FOUND:         return "not-found";
	case XTX_VBIOS_ERR_AMBIGUOUS:         return "ambiguous";
	case XTX_VBIOS_ERR_IDENTITY_MISMATCH: return "identity-mismatch";
	default:                              return "unknown";
	}
}

static inline const char *xtx_vbios_tri_str(enum xtx_vbios_tri v)
{
	switch (v) {
	case XTX_VBIOS_UNKNOWN: return "unknown";
	case XTX_VBIOS_CLEAR:   return "clear";
	case XTX_VBIOS_SET:     return "set";
	default:                return "invalid";
	}
}

static inline void xtx_vbios_info_reset(struct xtx_vbios_info *out,
                                        enum xtx_vbios_status status)
{
	if (!out) return;
	out->status = status;
	out->mem_training = XTX_VBIOS_UNKNOWN;
	out->bootup_mclk_valid = 0;
	out->firmware_revision = 0;
	out->firmware_capability = 0;
	out->bootup_sclk_10khz = 0;
	out->bootup_mclk_10khz = 0;
	out->bootup_mclk_khz = 0;
	out->rom_subsystem_vendor_id = 0;
	out->rom_subsystem_id = 0;
	out->rom_frev = 0;
	out->rom_crev = 0;
	out->master_data_frev = 0;
	out->master_data_crev = 0;
	out->fwinfo_frev = 0;
	out->fwinfo_crev = 0;
	out->fwinfo_size = 0;
	out->rom_header_mota = 0;
}

static inline void xtx_vfct_match_reset(struct xtx_vfct_match *meta)
{
	if (!meta) return;
	meta->bus = 0;
	meta->dev = 0;
	meta->fn = 0;
	meta->vendor = 0;
	meta->device = 0;
	meta->ssvid = 0;
	meta->ssid = 0;
	meta->revision = 0;
	meta->image_offset = 0;
	meta->image_length = 0;
	meta->record_index = 0;
	meta->total_records = 0;
	meta->trailing_bytes = 0;
}

static inline int xtx_vbios_ranges_overlap(size_t a_off, size_t a_len,
                                           size_t b_off, size_t b_len)
{
	return a_off < b_off + b_len && b_off < a_off + a_len;
}

// Parse a single ATOM VBIOS image buffer.
// Always initializes *out to a safe unknown state before inspection.
// Requires little-endian "ATOM", atom_rom_header_v2_2 or v2_3 (frev=2,
// crev=2..3), atom_master_data_table_v2_1 (frev=2, crev=1), non-overlapping
// tables, and atom_firmware_info_v3_1..v3_4 (structuresize >= 72 bytes,
// including extended v3.4 sizes such as 88/92/108 bytes).
// bootup_mclk_valid is 1 only when bootup_mclk_10khz > 0 (zero means
// unspecified/unpopulated while mem_training remains valid from v3.1..v3.4).
static inline enum xtx_vbios_status xtx_vbios_parse_image(
	const uint8_t *bios, size_t len, struct xtx_vbios_info *out)
{
	uint16_t rom_off;
	uint16_t rom_hdr_size;
	uint16_t master_data_off;
	uint16_t master_data_size;
	uint16_t fwinfo_off;
	uint16_t fwinfo_size;
	const uint8_t *sig;
	const uint8_t *fwi;

	if (!out) return XTX_VBIOS_ERR_ARG;
	xtx_vbios_info_reset(out, XTX_VBIOS_ERR_ARG);
	if (!bios) return XTX_VBIOS_ERR_ARG;

	if (len < XTX_VBIOS_ROM_PTR_END) {
		out->status = XTX_VBIOS_ERR_TRUNCATED;
		return out->status;
	}
	if (xtx_vbios_rd16(bios) != XTX_VBIOS_ROM_MAGIC) {
		out->status = XTX_VBIOS_ERR_MAGIC;
		return out->status;
	}

	rom_off = xtx_vbios_rd16(bios + XTX_VBIOS_ROM_TABLE_PTR);
	if (rom_off < XTX_VBIOS_ROM_PTR_END || (size_t)rom_off >= len) {
		out->status = XTX_VBIOS_ERR_OFFSET;
		return out->status;
	}
	if (len - (size_t)rom_off < 8u) {
		out->status = XTX_VBIOS_ERR_TRUNCATED;
		return out->status;
	}

	sig = bios + rom_off + 4u;
	if (sig[0] == 'A' && sig[1] == 'T' && sig[2] == 'O' && sig[3] == 'M') {
		out->rom_header_mota = 0;
	} else if (sig[0] == 'M' && sig[1] == 'O' && sig[2] == 'T' && sig[3] == 'A') {
		// Byte-swapped AtomBIOS is unsupported by this little-endian parser.
		out->rom_header_mota = 1;
		out->status = XTX_VBIOS_ERR_UNSUPPORTED_VERSION;
		return out->status;
	} else {
		out->status = XTX_VBIOS_ERR_MAGIC;
		return out->status;
	}

	rom_hdr_size = xtx_vbios_rd16(bios + rom_off);
	out->rom_frev = bios[rom_off + 2u];
	out->rom_crev = bios[rom_off + 3u];
	if (rom_hdr_size < XTX_VBIOS_ROM_HDR_MIN_SIZE ||
	    (size_t)rom_hdr_size > len - (size_t)rom_off) {
		out->status = XTX_VBIOS_ERR_TRUNCATED;
		return out->status;
	}
	if (out->rom_frev != 2u || (out->rom_crev != 2u && out->rom_crev != 3u)) {
		out->status = XTX_VBIOS_ERR_UNSUPPORTED_VERSION;
		return out->status;
	}

	out->rom_subsystem_vendor_id =
		xtx_vbios_rd16(bios + rom_off + XTX_VBIOS_ROM_SSVID_OFF);
	out->rom_subsystem_id =
		xtx_vbios_rd16(bios + rom_off + XTX_VBIOS_ROM_SSID_OFF);

	master_data_off = xtx_vbios_rd16(bios + rom_off + XTX_VBIOS_ROM_DATA_PTR_OFF);
	if (master_data_off < XTX_VBIOS_ROM_PTR_END || (size_t)master_data_off >= len) {
		out->status = XTX_VBIOS_ERR_OFFSET;
		return out->status;
	}
	if (len - (size_t)master_data_off < 4u) {
		out->status = XTX_VBIOS_ERR_TRUNCATED;
		return out->status;
	}

	master_data_size = xtx_vbios_rd16(bios + master_data_off);
	out->master_data_frev = bios[master_data_off + 2u];
	out->master_data_crev = bios[master_data_off + 3u];
	if (master_data_size < 4u ||
	    (size_t)master_data_size > len - (size_t)master_data_off) {
		out->status = XTX_VBIOS_ERR_TRUNCATED;
		return out->status;
	}
	if (xtx_vbios_ranges_overlap((size_t)rom_off, (size_t)rom_hdr_size,
	                             (size_t)master_data_off, (size_t)master_data_size)) {
		out->status = XTX_VBIOS_ERR_OFFSET;
		return out->status;
	}
	if (out->master_data_frev != 2u || out->master_data_crev != 1u) {
		out->status = XTX_VBIOS_ERR_UNSUPPORTED_VERSION;
		return out->status;
	}
	if (master_data_size < XTX_VBIOS_MASTER_DATA_MIN_SIZE) {
		out->status = XTX_VBIOS_ERR_TRUNCATED;
		return out->status;
	}

	fwinfo_off = xtx_vbios_rd16(bios + master_data_off + XTX_VBIOS_MASTER_DATA_FWI_OFF);
	if (fwinfo_off == 0u) {
		out->status = XTX_VBIOS_ERR_NO_TABLE;
		return out->status;
	}
	if (fwinfo_off < XTX_VBIOS_ROM_PTR_END || (size_t)fwinfo_off >= len) {
		out->status = XTX_VBIOS_ERR_OFFSET;
		return out->status;
	}
	if (len - (size_t)fwinfo_off < 4u) {
		out->status = XTX_VBIOS_ERR_TRUNCATED;
		return out->status;
	}

	fwinfo_size = xtx_vbios_rd16(bios + fwinfo_off);
	out->fwinfo_size = fwinfo_size;
	out->fwinfo_frev = bios[fwinfo_off + 2u];
	out->fwinfo_crev = bios[fwinfo_off + 3u];
	if (fwinfo_size < 4u || (size_t)fwinfo_size > len - (size_t)fwinfo_off) {
		out->status = XTX_VBIOS_ERR_TRUNCATED;
		return out->status;
	}
	if (xtx_vbios_ranges_overlap((size_t)rom_off, (size_t)rom_hdr_size,
	                             (size_t)fwinfo_off, (size_t)fwinfo_size) ||
	    xtx_vbios_ranges_overlap((size_t)master_data_off, (size_t)master_data_size,
	                             (size_t)fwinfo_off, (size_t)fwinfo_size)) {
		out->status = XTX_VBIOS_ERR_OFFSET;
		return out->status;
	}
	if (out->fwinfo_frev != 3u || out->fwinfo_crev < 1u || out->fwinfo_crev > 4u) {
		out->status = XTX_VBIOS_ERR_UNSUPPORTED_VERSION;
		return out->status;
	}
	if (fwinfo_size < XTX_VBIOS_FWINFO_MIN_SIZE) {
		out->status = XTX_VBIOS_ERR_TRUNCATED;
		return out->status;
	}

	fwi = bios + fwinfo_off;
	out->firmware_revision = xtx_vbios_rd32(fwi + XTX_VBIOS_FWINFO_OFF_REVISION);
	out->bootup_sclk_10khz = xtx_vbios_rd32(fwi + XTX_VBIOS_FWINFO_OFF_BOOTUP_SCLK);
	out->bootup_mclk_10khz = xtx_vbios_rd32(fwi + XTX_VBIOS_FWINFO_OFF_BOOTUP_MCLK);
	if (out->bootup_mclk_10khz > 0u) {
		out->bootup_mclk_khz = xtx_vbios_clk_khz(out->bootup_mclk_10khz);
		out->bootup_mclk_valid = 1;
	} else {
		out->bootup_mclk_khz = 0u;
		out->bootup_mclk_valid = 0;
	}
	out->firmware_capability = xtx_vbios_rd32(fwi + XTX_VBIOS_FWINFO_OFF_CAPABILITY);
	out->mem_training =
		(out->firmware_capability & XTX_VBIOS_CAP_2STAGE_MEM_TRAINING)
			? XTX_VBIOS_SET
			: XTX_VBIOS_CLEAR;
	out->status = XTX_VBIOS_OK;
	return XTX_VBIOS_OK;
}

// Locate a single VBIOS image inside an ACPI VFCT table.
// Walks EVERY record in the table so truncated trailing records and duplicate
// entries for the same (bus, dev, fn, vendor, device) are always detected.
// A single matching record with ImageLength == 0 returns XTX_VBIOS_ERR_TRUNCATED
// (missing image payload); non-matching zero-length records are skipped safely.
static inline enum xtx_vbios_status xtx_vbios_find_vfct(
	const uint8_t *tbl, size_t len,
	const struct xtx_vfct_query *q,
	const uint8_t **img, uint32_t *imglen,
	struct xtx_vfct_match *meta)
{
	uint32_t acpi_len;
	uint32_t img_off;
	size_t off;
	uint32_t rec_idx = 0;
	uint32_t base_matches = 0;
	int bdf_conflict = 0;
	const uint8_t *found_img = NULL;
	uint32_t found_len = 0;
	int found_strict_ok = 0;
	struct xtx_vfct_match found_meta;

	if (img) *img = NULL;
	if (imglen) *imglen = 0;
	xtx_vfct_match_reset(meta);
	xtx_vfct_match_reset(&found_meta);

	if (!tbl || !q || !img || !imglen) return XTX_VBIOS_ERR_ARG;

	if (len < XTX_VFCT_HDR_SIZE) return XTX_VBIOS_ERR_TRUNCATED;
	if (xtx_vbios_rd32(tbl) != XTX_VFCT_SIGNATURE) return XTX_VBIOS_ERR_MAGIC;

	acpi_len = xtx_vbios_rd32(tbl + XTX_VFCT_OFF_LENGTH);
	if (acpi_len < XTX_VFCT_HDR_SIZE || (size_t)acpi_len > len) {
		return XTX_VBIOS_ERR_TRUNCATED;
	}

	img_off = xtx_vbios_rd32(tbl + XTX_VFCT_OFF_IMAGE_OFFSET);
	if (img_off < XTX_VFCT_HDR_SIZE || img_off > acpi_len) {
		return XTX_VBIOS_ERR_OFFSET;
	}

	off = (size_t)img_off;
	while (off < (size_t)acpi_len) {
		const uint8_t *hdr;
		uint32_t bus;
		uint32_t dev;
		uint32_t fn;
		uint16_t vendor;
		uint16_t device;
		uint16_t ssvid;
		uint16_t ssid;
		uint32_t revision;
		uint32_t rec_len;
		size_t payload_off;

		if ((size_t)acpi_len - off < XTX_VFCT_IMG_HDR_SIZE) {
			if (meta && rec_idx) meta->trailing_bytes = acpi_len - (uint32_t)off;
			return XTX_VBIOS_ERR_TRUNCATED;
		}
		hdr = tbl + off;
		bus = xtx_vbios_rd32(hdr + XTX_VFCT_IMG_OFF_BUS);
		dev = xtx_vbios_rd32(hdr + XTX_VFCT_IMG_OFF_DEV);
		fn = xtx_vbios_rd32(hdr + XTX_VFCT_IMG_OFF_FN);
		vendor = xtx_vbios_rd16(hdr + XTX_VFCT_IMG_OFF_VENDOR);
		device = xtx_vbios_rd16(hdr + XTX_VFCT_IMG_OFF_DEVICE);
		ssvid = xtx_vbios_rd16(hdr + XTX_VFCT_IMG_OFF_SSVID);
		ssid = xtx_vbios_rd16(hdr + XTX_VFCT_IMG_OFF_SSID);
		revision = xtx_vbios_rd32(hdr + XTX_VFCT_IMG_OFF_REVISION);
		rec_len = xtx_vbios_rd32(hdr + XTX_VFCT_IMG_OFF_LENGTH);

		payload_off = off + XTX_VFCT_IMG_HDR_SIZE;
		if ((size_t)rec_len > (size_t)acpi_len - payload_off) {
			return XTX_VBIOS_ERR_TRUNCATED;
		}
		off = payload_off + (size_t)rec_len;

		if (bus == q->bus && dev == q->dev && fn == q->fn) {
			if (vendor == q->vendor && device == q->device) {
				int subsys_ok = !q->check_subsys ||
				                (ssvid == q->ssvid && ssid == q->ssid);
				int rev_ok = !q->check_revision || (revision == q->revision);

				base_matches++;
				if (base_matches == 1u) {
					found_meta.bus = bus;
					found_meta.dev = dev;
					found_meta.fn = fn;
					found_meta.vendor = vendor;
					found_meta.device = device;
					found_meta.ssvid = ssvid;
					found_meta.ssid = ssid;
					found_meta.revision = revision;
					found_meta.image_offset = (uint32_t)payload_off;
					found_meta.image_length = rec_len;
					found_meta.record_index = rec_idx;
					found_img = tbl + payload_off;
					found_len = rec_len;
					found_strict_ok = (subsys_ok && rev_ok);
				}
			} else {
				bdf_conflict = 1;
			}
		}
		rec_idx++;
	}

	if (base_matches == 0u) return XTX_VBIOS_ERR_NOT_FOUND;
	if (base_matches > 1u || bdf_conflict) return XTX_VBIOS_ERR_AMBIGUOUS;

	found_meta.total_records = rec_idx;
	if (!found_strict_ok) {
		if (meta) *meta = found_meta;
		return XTX_VBIOS_ERR_IDENTITY_MISMATCH;
	}
	if (found_len == 0u) {
		if (meta) *meta = found_meta;
		return XTX_VBIOS_ERR_TRUNCATED;
	}

	*img = found_img;
	*imglen = found_len;
	if (meta) *meta = found_meta;
	return XTX_VBIOS_OK;
}

// Find and parse a single device's VBIOS image from an ACPI VFCT table.
// When q->check_subsys is nonzero, both the VFCT record header and the ATOM
// ROM header subsystem vendor/device IDs must match q->ssvid / q->ssid.
// If VFCT omits SSVID/SSID, a diagnostic lookup may
// set q->check_subsys = 0 and verify subsystem IDs from live PCI properties
// and/or out->rom_subsystem_vendor_id / out->rom_subsystem_id.
static inline enum xtx_vbios_status xtx_vbios_parse_vfct(
	const uint8_t *tbl, size_t len,
	const struct xtx_vfct_query *q,
	struct xtx_vbios_info *out,
	struct xtx_vfct_match *meta)
{
	const uint8_t *img = NULL;
	uint32_t imglen = 0;
	enum xtx_vbios_status st;

	if (!out) {
		xtx_vfct_match_reset(meta);
		return XTX_VBIOS_ERR_ARG;
	}
	xtx_vbios_info_reset(out, XTX_VBIOS_ERR_ARG);

	st = xtx_vbios_find_vfct(tbl, len, q, &img, &imglen, meta);
	if (st != XTX_VBIOS_OK) {
		out->status = st;
		return st;
	}

	st = xtx_vbios_parse_image(img, (size_t)imglen, out);
	if (st != XTX_VBIOS_OK) {
		return st;
	}

	if (q->check_subsys &&
	    (out->rom_subsystem_vendor_id != q->ssvid ||
	     out->rom_subsystem_id != q->ssid)) {
		out->mem_training = XTX_VBIOS_UNKNOWN;
		out->bootup_mclk_valid = 0;
		out->firmware_revision = 0;
		out->firmware_capability = 0;
		out->bootup_sclk_10khz = 0;
		out->bootup_mclk_10khz = 0;
		out->bootup_mclk_khz = 0;
		out->status = XTX_VBIOS_ERR_IDENTITY_MISMATCH;
		return out->status;
	}

	return XTX_VBIOS_OK;
}

#endif
