/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Arqulation (arqOS)
 *
 * arqOS loader: read-only ext2/3/4 and the partition tables. See arqos_fs.h.
 * Every on-disk number is little-endian and read a byte at a time, so nothing here depends on
 * alignment or on the host's byte order.
 */
#include "arqos_fs.h"

#include <stdlib.h>
#include <string.h>

#define SECTOR		512u

/* incompat features */
#define IN_FILETYPE	0x0002u
#define IN_RECOVER	0x0004u
#define IN_JOURNAL_DEV	0x0008u
#define IN_META_BG	0x0010u
#define IN_EXTENTS	0x0040u
#define IN_64BIT	0x0080u
#define IN_MMP		0x0100u
#define IN_FLEX_BG	0x0200u
#define IN_EA_INODE	0x0400u
#define IN_DIRDATA	0x1000u
#define IN_CSUM_SEED	0x2000u
#define IN_LARGEDIR	0x4000u
#define IN_INLINE_DATA	0x8000u
#define IN_ENCRYPT	0x10000u
#define IN_CASEFOLD	0x20000u
#define IN_READABLE	(IN_FILETYPE | IN_RECOVER | IN_EXTENTS | IN_64BIT | IN_MMP | IN_FLEX_BG | \
			 IN_EA_INODE | IN_CSUM_SEED | IN_LARGEDIR | IN_INLINE_DATA | IN_ENCRYPT | \
			 IN_CASEFOLD)

/* inode flags */
#define FL_COMPR	0x00000004u
#define FL_ENCRYPT	0x00000800u
#define FL_EXTENTS	0x00080000u
#define FL_INLINE_DATA	0x10000000u

#define S_IFMT_		0xF000u
#define S_IFDIR_	0x4000u
#define S_IFREG_	0x8000u

#define ROOT_INO	2u
#define EXT_MAGIC	0xF30Au
#define EXT_MAX_DEPTH	5
#define READ_CHUNK	2048u	/* sectors in one call, 1 MiB */

#ifdef ARQOS_FS_LOG
#define LOG(...)	ARQOS_FS_LOG(__VA_ARGS__)
#else
#define LOG(...)	do { } while (0)
#endif

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t le64(const uint8_t *p) { return (uint64_t)le32(p) | ((uint64_t)le32(p + 4) << 32); }

static int rdsec(arqos_bread_fn rd, void *ctx, uint64_t lba, uint32_t n, void *buf)
{
	if (lba + n > 0xFFFFFFFFull)
		return -1;
	return rd(ctx, (uint32_t)lba, n, buf) == n ? 0 : -1;
}

/* ---------------------------------------------------------------- partition tables */

static int add_start(uint32_t *starts, int n, int max, uint64_t lba)
{
	int i;
	if (n >= max || lba > 0xFFFFFFFFull)
		return n;
	for (i = 0; i < n; i++)
		if (starts[i] == (uint32_t)lba)
			return n;
	starts[n] = (uint32_t)lba;
	return n + 1;
}

static int gpt_list(arqos_bread_fn rd, void *ctx, uint8_t *s, uint32_t *starts, int n, int max)
{
	uint64_t ent_lba;
	uint32_t count, esz, i, per, cur = 0xFFFFFFFFu;

	if (rdsec(rd, ctx, 1, 1, s) || memcmp(s, "EFI PART", 8) != 0)
		return n;
	ent_lba = le64(s + 72);
	count = le32(s + 80);
	esz = le32(s + 84);
	if (esz < 128 || esz > SECTOR || (esz & (esz - 1)) || ent_lba < 2)
		return n;
	if (count > 128)
		count = 128;
	per = SECTOR / esz;
	for (i = 0; i < count; i++) {
		const uint8_t *e;
		uint32_t sec = i / per;
		int k, used = 0;
		if (sec != cur) {
			if (rdsec(rd, ctx, ent_lba + sec, 1, s))
				return n;
			cur = sec;
		}
		e = s + (i % per) * esz;
		for (k = 0; k < 16; k++)
			used |= e[k];
		if (used)
			n = add_start(starts, n, max, le64(e + 32));
	}
	return n;
}

int arqos_part_list(arqos_bread_fn rd, void *ctx, uint32_t *starts, int max)
{
	uint8_t *s = malloc(SECTOR);
	int n = 0, i, gpt = 0;

	if (!s)
		return 0;
	if (rdsec(rd, ctx, 0, 1, s) == 0 && s[510] == 0x55 && s[511] == 0xAA) {
		uint32_t mbr_starts[4];
		int m = 0;
		for (i = 0; i < 4; i++) {
			const uint8_t *e = s + 446 + 16 * i;
			uint8_t type = e[4];
			uint32_t start = le32(e + 8);
			if (type == 0xEE)
				gpt = 1;
			else if (type != 0 && type != 0x05 && type != 0x0F && type != 0x85 && start)
				mbr_starts[m++] = start;	/* extended partitions are not walked */
		}
		if (gpt)
			n = gpt_list(rd, ctx, s, starts, n, max);
		else
			for (i = 0; i < m; i++)
				n = add_start(starts, n, max, mbr_starts[i]);
	} else {
		n = gpt_list(rd, ctx, s, starts, n, max);
	}
	n = add_start(starts, n, max, 0);	/* a file system on the whole card */
	free(s);
	return n;
}

/* ---------------------------------------------------------------- the volume */

int ext4_mount(ext4_vol *v, arqos_bread_fn rd, void *ctx, uint32_t part_lba)
{
	uint8_t *sb = malloc(1024);
	uint32_t logbs, bpg, rev;
	uint64_t blocks;
	int ret = -1;

	memset(v, 0, sizeof(*v));
	if (!sb)
		return -1;
	if (rdsec(rd, ctx, (uint64_t)part_lba + 2, 2, sb))
		goto out;
	if (le16(sb + 0x38) != 0xEF53)
		goto out;
	logbs = le32(sb + 0x18);
	if (logbs > 6) {
		LOG("ext4: block size 2^%u KiB not supported\n", logbs);
		goto out;
	}
	v->rd = rd;
	v->ctx = ctx;
	v->part_lba = part_lba;
	v->block_size = 1024u << logbs;
	v->spb = v->block_size / SECTOR;
	v->first_data_block = le32(sb + 0x14);
	bpg = le32(sb + 0x20);
	v->inodes_per_group = le32(sb + 0x28);
	rev = le32(sb + 0x4C);
	v->inode_size = rev >= 1 ? le16(sb + 0x58) : 128;
	v->incompat = rev >= 1 ? le32(sb + 0x60) : 0;
	v->desc_size = (v->incompat & IN_64BIT) ? le16(sb + 0xFE) : 32;
	blocks = le32(sb + 0x04);
	if (v->incompat & IN_64BIT)
		blocks |= (uint64_t)le32(sb + 0x150) << 32;

	if (v->incompat & ~IN_READABLE) {
		LOG("ext4: features 0x%x not supported\n", v->incompat & ~IN_READABLE);
		goto out;
	}
	if (v->incompat & IN_RECOVER)
		LOG("ext4: the journal needs replaying; reading the volume as it is\n");
	if (!bpg || !v->inodes_per_group || blocks <= v->first_data_block ||
	    v->inode_size < 128 || v->inode_size > v->block_size ||
	    (v->inode_size & (v->inode_size - 1)) ||
	    v->desc_size < 32 || v->desc_size > 1024 || (v->desc_size & (v->desc_size - 1))) {
		LOG("ext4: superblock out of range\n");
		goto out;
	}
	v->groups = (uint32_t)((blocks - v->first_data_block + bpg - 1) / bpg);
	v->blk = malloc(v->block_size);
	if (!v->blk)
		goto out;
	ret = 0;
out:
	free(sb);
	return ret;
}

void ext4_umount(ext4_vol *v)
{
	free(v->blk);
	v->blk = NULL;
}

static int read_block(ext4_vol *v, uint64_t blk, void *buf)
{
	return rdsec(v->rd, v->ctx, v->part_lba + blk * v->spb, v->spb, buf);
}

static int read_inode(ext4_vol *v, uint32_t ino, ext4_file *f)
{
	uint8_t s[SECTOR];
	uint32_t g, idx, off;
	uint64_t desc, itable, pos;
	const uint8_t *in;

	if (ino == 0)
		return -1;
	g = (ino - 1) / v->inodes_per_group;
	idx = (ino - 1) % v->inodes_per_group;
	if (g >= v->groups)
		return -1;

	desc = (uint64_t)(v->first_data_block + 1) * v->block_size + (uint64_t)g * v->desc_size;
	if (rdsec(v->rd, v->ctx, v->part_lba + desc / SECTOR, 1, s))
		return -1;
	off = (uint32_t)(desc % SECTOR);
	itable = le32(s + off + 8);
	if ((v->incompat & IN_64BIT) && v->desc_size >= 64)
		itable |= (uint64_t)le32(s + off + 0x28) << 32;

	pos = itable * v->block_size + (uint64_t)idx * v->inode_size;
	if (rdsec(v->rd, v->ctx, v->part_lba + pos / SECTOR, 1, s))
		return -1;
	in = s + pos % SECTOR;		/* inode sizes are powers of two: the first 128 bytes fit */

	memset(f, 0, sizeof(*f));
	f->v = v;
	f->mode = le16(in + 0x00);
	f->size = le32(in + 0x04) | ((uint64_t)le32(in + 0x6C) << 32);
	f->flags = le32(in + 0x20);
	memcpy(f->iblock, in + 0x28, 60);
	return 0;
}

/* ---------------------------------------------------------------- block mapping */

/*
 * Logical block lblk of the file: 0 with *pblk and *run (the contiguous blocks from lblk on),
 * 1 for a hole or unwritten extent of *run blocks (zeros), negative on an error.
 */
static int ext_map(ext4_vol *v, const uint8_t *node, uint32_t node_len, int depth_left,
		   uint32_t lblk, uint64_t *pblk, uint32_t *run)
{
	uint16_t entries, depth;
	uint32_t i;

	if (node_len < 12 || le16(node) != EXT_MAGIC)
		return -1;
	entries = le16(node + 2);
	depth = le16(node + 6);
	if (12u + 12u * entries > node_len || depth > EXT_MAX_DEPTH || (int)depth > depth_left)
		return -1;

	if (depth == 0) {
		uint32_t next = 0xFFFFFFFFu;
		for (i = 0; i < entries; i++) {
			const uint8_t *e = node + 12 + 12 * i;
			uint32_t start = le32(e), len = le16(e + 4);
			int unwritten = len > 32768;
			if (unwritten)
				len -= 32768;
			if (lblk >= start && lblk - start < len) {
				*run = len - (lblk - start);
				if (unwritten)
					return 1;
				*pblk = (((uint64_t)le16(e + 6) << 32) | le32(e + 8)) + (lblk - start);
				return 0;
			}
			if (start > lblk && start < next)
				next = start;
		}
		*run = next - lblk;
		return 1;
	} else {
		const uint8_t *e = NULL;
		uint32_t next = 0xFFFFFFFFu;
		uint8_t *child;
		uint64_t leaf;
		int r;
		for (i = 0; i < entries; i++) {
			const uint8_t *x = node + 12 + 12 * i;
			if (le32(x) <= lblk)
				e = x;
			else {
				next = le32(x);
				break;
			}
		}
		if (!e) {			/* before the first index: a hole */
			*run = next - lblk;
			return 1;
		}
		leaf = ((uint64_t)le16(e + 8) << 32) | le32(e + 4);
		child = malloc(v->block_size);
		if (!child)
			return -1;
		r = read_block(v, leaf, child);
		if (r == 0) {
			if (le16(child + 6) != depth - 1)
				r = -1;
			else
				r = ext_map(v, child, v->block_size, depth - 1, lblk, pblk, run);
		}
		free(child);
		if (r >= 0 && next != 0xFFFFFFFFu && *run > next - lblk)
			*run = next - lblk;
		return r;
	}
}

/* the old ext2/ext3 map: twelve direct blocks, then single, double and triple indirect */
static int blockmap(ext4_file *f, uint32_t lblk, uint64_t *pblk, uint32_t *run)
{
	ext4_vol *v = f->v;
	uint32_t per = v->block_size / 4, b, level, idx[3];
	uint64_t span;
	int l;

	*run = 1;
	if (lblk < 12) {
		b = le32(f->iblock + 4 * lblk);
		goto found;
	}
	lblk -= 12;
	span = per;
	for (level = 1; level <= 3; level++) {
		if (lblk < span)
			break;
		lblk -= (uint32_t)span;
		span *= per;
	}
	if (level > 3)
		return -1;
	for (l = (int)level - 1; l >= 0; l--) {
		idx[l] = lblk % per;
		lblk /= per;
	}
	b = le32(f->iblock + 4 * (11 + level));
	for (l = 0; l < (int)level && b; l++) {
		if (read_block(v, b, v->blk))
			return -1;
		b = le32(v->blk + 4 * idx[l]);
	}
found:
	if (!b)
		return 1;
	*pblk = b;
	return 0;
}

static int map_block(ext4_file *f, uint32_t lblk, uint64_t *pblk, uint32_t *run)
{
	int r;
	if (f->flags & FL_EXTENTS)
		r = ext_map(f->v, f->iblock, 60, EXT_MAX_DEPTH, lblk, pblk, run);
	else
		r = blockmap(f, lblk, pblk, run);
	if (r >= 0 && *run == 0)
		*run = 1;
	return r;
}

/* ---------------------------------------------------------------- reading */

int32_t ext4_read(ext4_file *f, uint64_t off, void *buf, uint32_t len)
{
	ext4_vol *v = f->v;
	uint8_t *out = buf;
	uint32_t done = 0, bs = v->block_size;

	if (f->flags & (FL_INLINE_DATA | FL_ENCRYPT | FL_COMPR)) {
		LOG("ext4: inline, encrypted or compressed file\n");
		return -1;
	}
	if (off >= f->size)
		return 0;
	if (len > f->size - off)
		len = (uint32_t)(f->size - off);
	if (len > 0x7FFFFFFFu)
		len = 0x7FFFFFFFu;

	while (done < len) {
		uint64_t pos = off + done, pblk = 0;
		uint32_t lblk, inoff, run, n;
		uint64_t avail;
		int r;

		if ((pos / bs) > 0xFFFFFFFFull)
			return -1;
		lblk = (uint32_t)(pos / bs);
		inoff = (uint32_t)(pos % bs);
		r = map_block(f, lblk, &pblk, &run);
		if (r < 0)
			return -1;
		avail = (uint64_t)run * bs - inoff;
		n = len - done;
		if (n > avail)
			n = (uint32_t)avail;

		if (r == 1) {
			memset(out + done, 0, n);
		} else if (inoff == 0 && n >= bs) {
			/* whole blocks straight into the caller's buffer, a chunk at a time */
			uint64_t lba = v->part_lba + pblk * v->spb;
			uint32_t secs = (n / bs) * v->spb, k;
			n = secs * SECTOR;
			for (k = 0; k < secs; ) {
				uint32_t c = secs - k > READ_CHUNK ? READ_CHUNK : secs - k;
				if (rdsec(v->rd, v->ctx, lba + k, c, out + done + (uint64_t)k * SECTOR))
					return -1;
				k += c;
			}
		} else {
			if (n > bs - inoff)
				n = bs - inoff;
			if (read_block(v, pblk, v->blk))
				return -1;
			memcpy(out + done, v->blk + inoff, n);
		}
		done += n;
	}
	return (int32_t)done;
}

/* ---------------------------------------------------------------- paths */

static int dir_lookup(ext4_file *dir, const char *name, uint32_t name_len, uint32_t *ino)
{
	ext4_vol *v = dir->v;
	uint32_t bs = v->block_size;
	uint8_t *b;
	uint64_t off;
	int ret = -1;

	if (dir->flags & (FL_INLINE_DATA | FL_ENCRYPT))
		return -1;
	b = malloc(bs);
	if (!b)
		return -1;
	for (off = 0; off < dir->size; off += bs) {
		int32_t got = ext4_read(dir, off, b, bs);
		uint32_t p = 0;
		if (got <= 0)
			break;
		while (p + 8 <= (uint32_t)got) {
			uint32_t e_ino = le32(b + p);
			uint32_t rec = le16(b + p + 4);
			uint32_t nl = (v->incompat & IN_FILETYPE) ? b[p + 6] : le16(b + p + 6);
			if (bs == 65536 && (rec == 0 || rec == 65535))
				rec = 65536;
			if (rec < 8 || (rec & 3) || p + rec > (uint32_t)got || 8 + nl > rec)
				break;		/* a damaged block: on to the next */
			if (e_ino && nl == name_len && memcmp(b + p + 8, name, nl) == 0) {
				*ino = e_ino;
				ret = 0;
				goto out;
			}
			p += rec;
		}
	}
out:
	free(b);
	return ret;
}

int ext4_open(ext4_vol *v, const char *path, ext4_file *f)
{
	uint32_t ino = ROOT_INO;

	if (read_inode(v, ino, f))
		return -1;
	while (*path) {
		const char *end;
		while (*path == '/')
			path++;
		if (!*path)
			break;
		for (end = path; *end && *end != '/'; end++)
			;
		if ((f->mode & S_IFMT_) != S_IFDIR_)
			return -1;
		if (dir_lookup(f, path, (uint32_t)(end - path), &ino))
			return -1;
		if (read_inode(v, ino, f))
			return -1;
		path = end;
	}
	return (f->mode & S_IFMT_) == S_IFREG_ ? 0 : -1;
}
