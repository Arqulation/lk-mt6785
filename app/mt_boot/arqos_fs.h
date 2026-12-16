/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Arqulation (arqOS)
 *
 * arqOS loader: a read-only ext2/ext3/ext4 reader and a partition table walker, so the LK can
 * find /arqos/boot.img on an ext4 partition of the microSD card as well as on its FAT or exFAT
 * one (emu/gba/fat_ro.c, TheGammaSqueeze's).
 *
 * Like fat_ro.c it is driven by a sector-read callback (512-byte sectors), so the same code runs
 * on the device (mmc_wrap_bread) and on the host against real images (arqos_fs_test.c).
 *
 * What it reads: 1 to 64 KiB blocks, extents and the old block map, 32- and 64-bit group
 * descriptors, flex_bg, htree directories (read linearly), metadata_csum volumes (checksums not
 * checked), a volume whose journal needs replaying (read as it is on the card, with a warning).
 * What it refuses: meta_bg, a journal on another device, dirdata, and files that are inline,
 * encrypted or compressed. Symbolic links are not followed. Nothing is ever written.
 */
#ifndef ARQOS_FS_H
#define ARQOS_FS_H

#include <stdint.h>

/* Reads count 512-byte sectors from lba into buf; returns count on success. */
typedef unsigned (*arqos_bread_fn)(void *ctx, uint32_t lba, uint32_t count, void *buf);

/* The first sector of each partition on the disk: MBR primaries or GPT entries, then sector 0
 * itself for a file system on the whole disk. Returns how many were written to starts[max]. */
int arqos_part_list(arqos_bread_fn rd, void *ctx, uint32_t *starts, int max);

typedef struct {
	arqos_bread_fn rd;
	void *ctx;
	uint32_t part_lba;		/* the volume's first sector */
	uint32_t block_size;		/* bytes */
	uint32_t spb;			/* sectors a block */
	uint32_t first_data_block;
	uint32_t inodes_per_group;
	uint32_t inode_size;
	uint32_t desc_size;
	uint32_t groups;
	uint32_t incompat;
	uint8_t *blk;			/* one block of scratch */
} ext4_vol;

typedef struct {
	ext4_vol *v;
	uint64_t size;
	uint32_t flags;
	uint16_t mode;
	uint8_t iblock[60];		/* the extent tree root or the block map */
} ext4_file;

/* 0 when an ext2/3/4 volume this reader can read starts at part_lba, negative otherwise. */
int ext4_mount(ext4_vol *v, arqos_bread_fn rd, void *ctx, uint32_t part_lba);
void ext4_umount(ext4_vol *v);
/* An absolute path such as "/arqos/boot.img", names matched exactly. 0, or negative. */
int ext4_open(ext4_vol *v, const char *path, ext4_file *f);
/* Bytes read (fewer only at the end of the file), or negative on an error. */
int32_t ext4_read(ext4_file *f, uint64_t off, void *buf, uint32_t len);

#endif
