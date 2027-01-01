// SPDX-License-Identifier: MIT
// Optional offline host check. No firmware loading or GPU access.
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../probe/xtx_c8_set.h"
#include "../../shared/fw_file.h"

// shared/fw_check.c needs a table. Only its SHA-256 function is used.
const char anx_fw_dir[] = "";
const struct anx_fw_pin anx_fw_pins[] = {{0, 0, {0}}};

static uint8_t bytes[1u << 20];

static int valid_manifest(void)
{
	if (XTX_C8_COUNT != 11) return 0;
	for (size_t i = 0; i < XTX_C8_COUNT; i++) {
		const struct xtx_fw_pin *pin = &xtx_c8_pins[i];
		if (!pin->name || !xtx_fw_name_ok(pin->name, strlen(pin->name)) ||
		    !pin->size || pin->size >= sizeof bytes) return 0;
		for (size_t j = 0; j < i; j++)
			if (!strcmp(pin->name, xtx_c8_pins[j].name)) return 0;
	}
	return 1;
}

static const char *check_file(int fd, const struct xtx_fw_pin *pin)
{
	struct stat st;
	if (fstat(fd, &st)) return strerror(errno);
	if (!S_ISREG(st.st_mode)) return "expected a regular file";
	if (st.st_size != (off_t)pin->size) return "size mismatch";

	// Read one byte past the expected end to catch growth after fstat.
	size_t n = 0;
	while (n <= pin->size) {
		ssize_t got = read(fd, bytes + n, pin->size + 1 - n);
		if (got < 0 && errno == EINTR) continue;
		if (got < 0) return strerror(errno);
		if (!got) break;
		n += (size_t)got;
	}
	if (n != pin->size) return "size mismatch";
	uint8_t digest[32];
	anx_fw_sha256(bytes, n, digest);
	return memcmp(digest, pin->sha256, sizeof digest) ? "SHA-256 mismatch" : NULL;
}

int main(int argc, char **argv)
{
	if (argc != 2) {
		fprintf(stderr, "usage: %s LINUX_FIRMWARE_ROOT\n", argv[0]);
		return 2;
	}
	if (!valid_manifest()) {
		fputs("expected 11 distinct valid C8 pins\n", stderr);
		return 2;
	}
	int root = open(argv[1], O_RDONLY | O_DIRECTORY);
	if (root < 0) {
		perror(argv[1]);
		return 2;
	}
	int dir = openat(root, "amdgpu", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
	if (dir < 0) perror("amdgpu");
	close(root);
	if (dir < 0) return 2;

	int matched = 0;
	for (size_t i = 0; i < XTX_C8_COUNT; i++) {
		const struct xtx_fw_pin *pin = &xtx_c8_pins[i];
		int fd = openat(dir, pin->name + strlen("amdgpu/"), O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
		const char *error = fd < 0 ? strerror(errno) : check_file(fd, pin);
		if (error) fprintf(stderr, "%s: %s\n", pin->name, error);
		else matched++;
		if (fd >= 0) close(fd);
	}
	close(dir);
	printf("%d/%d C8 sizes and SHA-256 hashes matched\n", matched, XTX_C8_COUNT);
	return matched == XTX_C8_COUNT ? 0 : 1;
}
