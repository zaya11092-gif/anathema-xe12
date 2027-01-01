// SPDX-License-Identifier: MIT
// One writer per process. No device or firmware input.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int xkpi_init(int);
void test_frames(int);

void frame_failed(int line, const char *check)
{
	fprintf(stderr, "CPU frame test failed at line %d: %s\n", line, check);
	exit(1);
}

int main(int argc, char **argv)
{
	if (argc != 2 || (strcmp(argv[1], "5.2") && strcmp(argv[1], "6.0"))) return 2;
	if (xkpi_init(0)) return 1;
	test_frames(!strcmp(argv[1], "5.2"));
	printf("CPU frame test passed (12 frames, SDMA %s writer, simulated submission and completion)\n", argv[1]);
	return 0;
}
