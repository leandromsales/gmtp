/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Standalone driver for LLVMFuzzerTestOneInput, for compilers without
 * libFuzzer. Runs every corpus file given on the command line, then a
 * deterministic mutation loop seeded from those files.
 *
 *   fuzz_wire_standalone [-runs=N] [-seed=S] FILE...
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define MAX_INPUT 4096
#define MAX_SEEDS 256

static uint8_t seeds[MAX_SEEDS][MAX_INPUT];
static size_t seed_len[MAX_SEEDS];
static uint32_t state = 1;

static uint32_t rnd(void)
{
	state ^= state << 13; state ^= state >> 17; state ^= state << 5;
	return state;
}

static int hexval(int c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	return -1;
}

/* Corpus files are raw bytes, or golden-vector .hex files (gmtp: line). */
static size_t load(const char *path, uint8_t *out)
{
	static char line[16384];
	size_t n = 0, len = strlen(path);
	FILE *f = fopen(path, "rb");

	if (!f)
		return 0;
	if (len > 4 && strcmp(path + len - 4, ".hex") == 0) {
		while (fgets(line, sizeof(line), f)) {
			const char *s = line + 6;
			if (strncmp(line, "gmtp: ", 6) != 0)
				continue;
			while (hexval(s[0]) >= 0 && hexval(s[1]) >= 0 && n < MAX_INPUT) {
				out[n++] = (uint8_t)(hexval(s[0]) << 4 | hexval(s[1]));
				s += 2;
			}
		}
	} else {
		n = fread(out, 1, MAX_INPUT, f);
	}
	fclose(f);
	return n;
}

int main(int argc, char **argv)
{
	static uint8_t buf[MAX_INPUT];
	unsigned long runs = 200000, i;
	int nseeds = 0, a;

	for (a = 1; a < argc; a++) {
		if (strncmp(argv[a], "-runs=", 6) == 0) {
			runs = strtoul(argv[a] + 6, NULL, 10);
		} else if (strncmp(argv[a], "-seed=", 6) == 0) {
			state = (uint32_t)strtoul(argv[a] + 6, NULL, 10) | 1u;
		} else if (nseeds < MAX_SEEDS) {
			seed_len[nseeds] = load(argv[a], seeds[nseeds]);
			LLVMFuzzerTestOneInput(seeds[nseeds], seed_len[nseeds]);
			nseeds++;
		}
	}
	if (nseeds == 0) {
		seed_len[0] = 36;
		memset(seeds[0], 0, 36);
		nseeds = 1;
	}
	for (i = 0; i < runs; i++) {
		int s = (int)(rnd() % (uint32_t)nseeds);
		size_t n = seed_len[s], k, edits = 1 + rnd() % 8;

		memcpy(buf, seeds[s], n);
		for (k = 0; k < edits; k++) {
			switch (rnd() % 5) {
			case 0: if (n) buf[rnd() % n] ^= (uint8_t)(1u << (rnd() % 8)); break;
			case 1: if (n) buf[rnd() % n] = (uint8_t)rnd(); break;
			case 2: n = n ? rnd() % (n + 1) : 0; break;		/* truncate */
			case 3: while (n < MAX_INPUT && rnd() % 4) buf[n++] = (uint8_t)rnd(); break;
			case 4: if (n > 3) { buf[2] = (uint8_t)rnd(); buf[3] = (uint8_t)(rnd() & 7); } break;
			}
		}
		LLVMFuzzerTestOneInput(buf, n);
	}
	printf("fuzz_wire_standalone: %d seeds, %lu mutated runs, no crash\n", nseeds, runs);
	return 0;
}
