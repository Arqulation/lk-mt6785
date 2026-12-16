/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Arqulation (arqOS)
 *
 * Host test for arqos_fs.c: finds a file on every ext2/3/4 partition of a disk image and checks
 * it byte for byte against a copy, read whole and in pieces at odd offsets.
 *
 *   arqos_fs_test <disk image> <path in the volume> <expected file>
 *
 * Built and run by arqos_fs_test.sh.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ARQOS_FS_LOG(...) fprintf(stderr, __VA_ARGS__)
#include "arqos_fs.c"

static unsigned file_read(void *ctx, uint32_t lba, uint32_t count, void *buf)
{
	FILE *fp = ctx;
	if (fseeko(fp, (off_t)lba * 512, SEEK_SET))
		return 0;
	return (unsigned)(fread(buf, 512, count, fp));
}

static unsigned char *slurp(const char *path, size_t *len)
{
	FILE *fp = fopen(path, "rb");
	unsigned char *b;
	if (!fp)
		return NULL;
	fseek(fp, 0, SEEK_END);
	*len = (size_t)ftell(fp);
	fseek(fp, 0, SEEK_SET);
	b = malloc(*len ? *len : 1);
	if (b && fread(b, 1, *len, fp) != *len) {
		free(b);
		b = NULL;
	}
	fclose(fp);
	return b;
}

int main(int argc, char **argv)
{
	uint32_t starts[16];
	unsigned char *want, *got;
	size_t want_len;
	int n, i, found = 0;
	FILE *img;

	if (argc != 4) {
		fprintf(stderr, "usage: %s <disk image> <path> <expected file>\n", argv[0]);
		return 2;
	}
	img = fopen(argv[1], "rb");
	want = slurp(argv[3], &want_len);
	if (!img || !want) {
		perror("open");
		return 2;
	}
	got = malloc(want_len + 4096);

	n = arqos_part_list(file_read, img, starts, 16);
	for (i = 0; i < n; i++) {
		ext4_vol v;
		ext4_file f;
		uint64_t off;
		uint32_t step;
		int32_t r;

		if (ext4_mount(&v, file_read, img, starts[i]))
			continue;
		printf("  volume at sector %u: %u-byte blocks, %u groups, incompat 0x%x\n",
		       starts[i], v.block_size, v.groups, v.incompat);
		if (ext4_open(&v, argv[2], &f)) {
			printf("  %s: not found\n", argv[2]);
			ext4_umount(&v);
			continue;
		}
		if (f.size != want_len) {
			printf("FAIL size %llu, want %zu\n", (unsigned long long)f.size, want_len);
			return 1;
		}
		memset(got, 0xA5, want_len + 4096);
		r = ext4_read(&f, 0, got, (uint32_t)want_len + 4096);
		if (r != (int32_t)want_len || memcmp(got, want, want_len)) {
			printf("FAIL whole read (%d)\n", r);
			return 1;
		}
		/* pieces: odd sizes straddling blocks and extents */
		for (step = 1; step <= 3; step++) {
			uint32_t piece = step == 1 ? 777 : step == 2 ? 65536 + 13 : 3 * 1048576 + 511;
			memset(got, 0x5A, want_len);
			for (off = 0; off < want_len; off += piece) {
				r = ext4_read(&f, off, got + off, piece);
				if (r < 0) {
					printf("FAIL piece read at %llu\n", (unsigned long long)off);
					return 1;
				}
			}
			if (memcmp(got, want, want_len)) {
				printf("FAIL piece read, %u-byte pieces\n", piece);
				return 1;
			}
		}
		if (ext4_read(&f, want_len, got, 16) != 0) {
			printf("FAIL read past the end\n");
			return 1;
		}
		if (ext4_open(&v, "/arqos/missing.img", &f) == 0 || ext4_open(&v, "/arqos", &f) == 0) {
			printf("FAIL opened what is not a file\n");
			return 1;
		}
		printf("  %s: %zu bytes, all match\n", argv[2], want_len);
		found++;
		ext4_umount(&v);
	}
	fclose(img);
	if (!found) {
		printf("FAIL %s not found on any partition (%d looked at)\n", argv[2], n);
		return 1;
	}
	return 0;
}
