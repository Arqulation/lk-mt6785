#!/bin/sh
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Arqulation (arqOS)
#
# Tests arqos_fs.c on the host against real file systems made by mke2fs: ext4, ext3 and ext2,
# 1, 4 and 64 KiB blocks, 32- and 64-bit, metadata_csum, a fragmented file (a deep extent tree
# or double indirect blocks), a sparse file, and the volume inside an MBR or a GPT disk behind a
# FAT partition. Needs gcc, mke2fs, debugfs, sfdisk and mkfs.vfat (e2fsprogs, util-linux and
# dosfstools; they live in /usr/sbin on Debian).
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
PATH="$PATH:/usr/sbin:/sbin"
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT

gcc -O2 -Wall -Wextra -Werror -o "$T/test" "$HERE/arqos_fs_test.c" -I"$HERE"

mkdir -p "$T/root/arqos"
head -c 37748739 /dev/urandom > "$T/root/arqos/boot.img"	# 36 MiB and 3 bytes
head -c 1000 /dev/urandom > "$T/small"
# sparse: data, a 5 MiB hole, data
cp "$T/small" "$T/sparse"; truncate -s 5243880 "$T/sparse"; cat "$T/small" >> "$T/sparse"

check() {	# name, image, path, expected
	echo "$1"
	"$T/test" "$2" "$3" "$4"
}

# make_fs <name> <mke2fs options...>: a bare volume with /arqos/boot.img written in one go
make_fs() {
	name=$1; shift
	rm -f "$T/$name.img"
	mke2fs -q -F -d "$T/root" "$@" "$T/$name.img" 96M >/dev/null 2>&1
	check "$name" "$T/$name.img" /arqos/boot.img "$T/root/arqos/boot.img"
}

make_fs ext4-4k        -t ext4 -b 4096
make_fs ext4-1k        -t ext4 -b 1024
make_fs ext4-32bit     -t ext4 -b 4096 -O ^64bit,^metadata_csum
make_fs ext4-64bit     -t ext4 -b 4096 -O 64bit,metadata_csum
make_fs ext4-128       -t ext4 -b 4096 -I 128
make_fs ext4-nojournal -t ext4 -b 4096 -O ^has_journal
make_fs ext3           -t ext3 -b 4096
make_fs ext2-1k        -t ext2 -b 1024
make_fs ext4-64k       -t ext4 -b 65536

# fragmented: fill a volume with 2 KiB files, delete every other one, then write a 12 MiB file
# into the holes: about 6000 extents, an extent tree of depth 2, or a double indirect map
head -c 12582917 /dev/urandom > "$T/mid"
head -c 2048 /dev/urandom > "$T/chunk"
cmds="$T/cmds"; : > "$cmds"
i=0; while [ $i -lt 18000 ]; do echo "write $T/chunk f$i" >> "$cmds"; i=$((i + 1)); done
i=0; while [ $i -lt 18000 ]; do echo "rm f$i" >> "$cmds"; i=$((i + 2)); done
echo "mkdir arqos" >> "$cmds"
echo "write $T/mid arqos/boot.img" >> "$cmds"
echo "write $T/sparse sparse" >> "$cmds"
fragment() {	# name, mke2fs options...
	name=$1; shift
	rm -f "$T/$name.img"
	mke2fs -q -F -N 20000 "$@" "$T/$name.img" 40M >/dev/null 2>&1
	debugfs -w -f "$cmds" "$T/$name.img" >/dev/null 2>&1
	debugfs -R "ex arqos/boot.img" "$T/$name.img" 2>/dev/null | \
		awk 'NR == 2 { print "  extent tree depth " $2 }'
	check "$name" "$T/$name.img" /arqos/boot.img "$T/mid"
	check "$name sparse" "$T/$name.img" /sparse "$T/sparse"
}
fragment ext4-fragmented -t ext4 -b 1024
fragment ext2-fragmented -t ext2 -b 1024

# partitioned cards: FAT first, the ext4 volume second
disk() {	# name, label type
	rm -f "$T/$2.disk"
	truncate -s 200M "$T/$2.disk"
	if [ "$2" = gpt ]; then
		printf 'label: gpt\nstart=2048, size=64M, type=EBD0A0A2-B9E5-4433-87C0-68B6B72699C7\nsize=100M, type=0FC63DAF-8483-4772-8E79-3D69D8477DE4\n' | sfdisk -q "$T/$2.disk"
	else
		printf 'label: dos\nstart=2048, size=64M, type=c\nsize=100M, type=83\n' | sfdisk -q "$T/$2.disk"
	fi
	mkfs.vfat -F 32 --offset 2048 "$T/$2.disk" 131072 >/dev/null
	start=$(sfdisk -d "$T/$2.disk" | sed -n 's/.*start= *\([0-9]*\).*size= *204800.*/\1/p')
	dd if="$T/ext4-4k.img" of="$T/$2.disk" bs=512 seek="$start" conv=notrunc status=none
	check "$1" "$T/$2.disk" /arqos/boot.img "$T/root/arqos/boot.img"
}
disk "MBR, FAT + ext4" dos
disk "GPT, FAT + ext4" gpt

echo "all passed"
