/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Arqulation (arqOS)
 *
 * The arqOS loader: starts an arqOS boot image (an Android boot image, header version 2, whose
 * command line begins with "arqos.boot") with a mainline kernel, from USB (fastboot boot) or from
 * the microSD card (/arqos/boot.img on a FAT, exFAT or ext2/3/4 partition, with SELECT + START + L
 * held at power on).
 *
 * Built on TheGammaSqueeze's GammaOS Pico LK (lk-mt6785), used with his permission: his microSD
 * driver and FAT/exFAT readers (emu/gba, MIT) load the image from FAT cards, and his Konkr Pocket
 * Advance button map and power-on combos decide when this runs.
 *
 * MediaTek's own paths cannot start a mainline kernel on this console. fastboot boot never copies
 * a header v2 image's device tree to where the kernel finds it, and the eMMC path merges the stock
 * dtbo partition into the tree, stopping dead on any target the tree lacks. So the loader makes the
 * image its own header, kernel, initramfs and device tree, uses the tree as it is (no dtbo, no
 * dconfig beyond what boot_linux_fdt does anyway), points the tree's simple-framebuffer at the
 * LK's frame buffer, and hands over to the LK's boot_linux(). That still fills in /memory, the
 * firmware's /reserved-memory regions and /chosen, and enters the kernel through ATF.
 */
#include <debug.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <libfdt.h>
#include <bootimg.h>
#include <boot_info.h>
#include <platform.h>
#include <target.h>
#include <arch/arm/mmu.h>
#include <platform/boot_mode.h>
#include <platform/mtk_wdt.h>
#include <platform/memory_layout.h>

#include "mt_boot.h"
#include "bootargs.h"
#include "fdt_op.h"
#include "fastboot.h"
#include "arqos_fs.h"
#include "../../emu/gba/sd_fat.h"

#define ARQOS_MARK		"arqos.boot"
#define ARQOS_SD_PATH		"/arqos/boot.img"

extern void boot_linux(void *kernel, unsigned *tags, unsigned machtype, void *ramdisk,
		       unsigned ramdisk_sz);
/* the panel's frame buffer, cleared, as the only layer on screen (platform/mt6785/arqos_disp.inc) */
extern int arqos_disp_handover(uint64_t *pa, uint32_t *size, uint32_t *w, uint32_t *h,
			       uint32_t *pitch);

#define ALIGN_UP(x, a)		(((x) + (a) - 1) & ~((a) - 1))

/*
 * What the loader did last, for `fastboot oem arqos`: this LK is built without its log, and when a
 * card boot gives up, the console carries on to the GammaOS Pico menu, whose fastboot channel
 * answers with this.
 */
static char s_status[128] = "arqos: nothing tried since power on";

static void status(const char *what, const char *detail)
{
	snprintf(s_status, sizeof(s_status), "arqos: %s%s%s", what, detail ? ": " : "",
		 detail ? detail : "");
	dprintf(CRITICAL, "[%s]\n", s_status);
}

static const struct bootimg_hdr *hdr_of(const void *img, uint32_t size)
{
	if (!img || size < sizeof(struct bootimg_hdr))
		return NULL;
	return (const struct bootimg_hdr *)img;
}

/* Whether the image says it is arqOS's: its command line starts with "arqos.boot". */
int arqos_image_marked(const void *img, uint32_t size)
{
	const struct bootimg_hdr *h = hdr_of(img, size);
	size_t n = strlen(ARQOS_MARK);

	if (!h || memcmp(h->magic, BOOTIMG_MAGIC, BOOTIMG_MAGIC_SZ) != 0)
		return 0;
	return strncmp((const char *)h->cmdline, ARQOS_MARK, n) == 0 &&
	       (h->cmdline[n] == ' ' || h->cmdline[n] == '\0');
}

/* NULL when the image can be started here, otherwise why not. */
const char *arqos_check_image(const void *img, uint32_t size)
{
	const struct bootimg_hdr *h = hdr_of(img, size);
	uint64_t total;
	uint32_t page;
	const uint8_t *kernel, *dtb;

	if (!arqos_image_marked(img, size))
		return "not an arqOS image (no arqos.boot)";
	if (h->header_version != 2)
		return "boot image header is not version 2";
	page = h->page_sz;
	if (page < 2048 || page > 16384 || (page & (page - 1)))
		return "bad page size";
	if (!h->kernel_sz || !h->ramdisk_sz || !h->dtb_size)
		return "kernel, ramdisk or dtb missing";
	if (h->second_sz || h->recovery_dtbo_size)
		return "second stage or recovery dtbo present";
	total = (uint64_t)page + ALIGN_UP((uint64_t)h->kernel_sz, page) +
		ALIGN_UP((uint64_t)h->ramdisk_sz, page) + ALIGN_UP((uint64_t)h->dtb_size, page);
	if (total > size)
		return "image shorter than its header says";
	/* the LK reserves these exact regions for the kernel (mboot_allocate_bootimg_from_mblock) */
	if (h->kernel_addr != LK_KERNEL_64_BASE || h->ramdisk_addr != LK_RAMDISK_BASE ||
	    h->tags_addr != LK_DT_BASE)
		return "load addresses differ from the stock boot image's";
	if (h->ramdisk_sz > LK_RAMDISK_MAX_SIZE)
		return "initramfs too large";
	if (h->dtb_size > DTB_MAX_SIZE)
		return "device tree too large";
	kernel = (const uint8_t *)img + page;
	if (kernel[0] != 0x1f || kernel[1] != 0x8b)
		return "kernel is not gzip compressed (Image.gz)";
	dtb = kernel + ALIGN_UP(h->kernel_sz, page) + ALIGN_UP(h->ramdisk_sz, page);
	if (fdt_magic(dtb) != FDT_MAGIC)
		return "dtb is not a flattened device tree";
	if (!strstr((const char *)h->cmdline, "bootopt=64"))
		return "command line lacks bootopt=64... (a 64-bit kernel)";
	return NULL;
}

/* The tree's simple-framebuffer node gets the LK's frame buffer; without one, nothing changes. */
static void arqos_fill_framebuffer(void *fdt)
{
	uint64_t pa = 0;
	uint32_t size = 0, w = 0, h = 0, pitch = 0;
	uint32_t reg[4];
	int node = fdt_node_offset_by_compatible(fdt, -1, "simple-framebuffer");

	if (node < 0) {
		dprintf(CRITICAL, "[arqOS] no simple-framebuffer node: the screen stays as it is\n");
		return;
	}
	if (arqos_disp_handover(&pa, &size, &w, &h, &pitch) != 0) {
		dprintf(CRITICAL, "[arqOS] no frame buffer to hand over\n");
		return;
	}
	reg[0] = cpu_to_fdt32((uint32_t)(pa >> 32));
	reg[1] = cpu_to_fdt32((uint32_t)pa);
	reg[2] = 0;
	reg[3] = cpu_to_fdt32(pitch * h);
	if (fdt_setprop(fdt, node, "reg", reg, sizeof(reg)) ||
	    fdt_setprop_cell(fdt, node, "width", w) ||
	    fdt_setprop_cell(fdt, node, "height", h) ||
	    fdt_setprop_cell(fdt, node, "stride", pitch) ||
	    fdt_setprop_string(fdt, node, "format", "a8r8g8b8") ||
	    fdt_setprop_string(fdt, node, "status", "okay")) {
		dprintf(CRITICAL, "[arqOS] could not fill in the framebuffer node\n");
		return;
	}
	dprintf(CRITICAL, "[arqOS] framebuffer 0x%llx, %ux%u, stride %u\n", pa, w, h, pitch);
}

/*
 * Starts an arqOS image held in memory at img. Returns only when the image is refused, before
 * anything has changed; once it has been accepted, a failure further on stops in a panic.
 */
int arqos_boot_image(void *img, uint32_t size)
{
	const char *why = arqos_check_image(img, size);
	const struct bootimg_hdr *h = img;
	void *fdt;
	uint32_t kernel, ramdisk, ramdisk_sz, tags;
	int ret;

	if (why) {
		status("image refused", why);
		return -1;
	}
	dprintf(CRITICAL, "[arqOS] starting %s\n", (const char *)h->cmdline);
	g_boot_mode = NORMAL_BOOT;

	/* header, kernel and device tree places, the 64-bit bootopt, the kernel's mblock regions */
	if (load_bootinfo_bootimg(img) != 0 || get_tags_addr() != h->tags_addr ||
	    get_kernel_real_sz() != h->kernel_sz)
		panic("[arqOS] another boot image was described first\n");
	set_bootimg_loaded((uint32_t)img);

	kernel = get_kernel_target_addr();
	ramdisk = get_ramdisk_target_addr();
	ramdisk_sz = get_ramdisk_real_sz();
	tags = get_tags_addr();

	/* the image's own device tree, as it is, with room for what the LK adds */
	fdt = get_kernel_fdt();
	memmove(fdt, (void *)get_main_dtb_load_addr(), get_main_dtb_size());
	ret = fdt_open_into(fdt, fdt, DTB_MAX_SIZE);
	if (ret)
		panic("[arqOS] device tree: %s\n", fdt_strerror(ret));

#ifdef MTK_3LEVEL_PAGETABLE
	arch_mmu_map((uint64_t)ramdisk, (uint32_t)ramdisk,
		     MMU_MEMORY_TYPE_NORMAL_WRITE_BACK | MMU_MEMORY_AP_P_RW_U_NA,
		     ROUNDUP(LK_RAMDISK_MAX_SIZE, PAGE_SIZE));
#endif
	memcpy((void *)ramdisk, (void *)get_ramdisk_addr(), ramdisk_sz);

	arqos_fill_framebuffer(fdt);

	/* the command line: the image's, after whatever the LK has gathered so far */
	bootargs_init(fdt);
	cmdline_append(get_cmdline());

	mtk_wdt_restart();
	boot_linux((void *)kernel, (unsigned *)tags, board_machtype(), (void *)ramdisk, ramdisk_sz);
	panic("[arqOS] boot_linux returned\n");
	return -1;
}

/* ---------------------------------------------------------------- the microSD card */

static unsigned sd_bread(void *ctx, uint32_t lba, uint32_t count, void *buf)
{
	(void)ctx;
	mtk_wdt_restart();	/* a long image read must not let the watchdog reset the console */
	return gba_sd_bread(lba, count, buf);
}

static int load_from_fat(void *dst, uint32_t max, uint32_t *size)
{
	static fat_vol v;
	fat_file f;

	if (gba_sd_mount(&v) != 0 || fat_open(&v, ARQOS_SD_PATH, &f) != 0)
		return -1;
	if (f.size > max) {
		dprintf(CRITICAL, "[arqOS] %s is %u bytes, more than the %u there is room for\n",
			ARQOS_SD_PATH, f.size, max);
		return -2;
	}
	if (fat_read(&f, 0, dst, f.size) != f.size)
		return -2;
	*size = f.size;
	return 0;
}

static int load_from_ext4(void *dst, uint32_t max, uint32_t *size)
{
	uint32_t starts[16];
	int n, i;

	if (gba_sd_hw_init() != 0)
		return -1;
	n = arqos_part_list(sd_bread, NULL, starts, 16);
	for (i = 0; i < n; i++) {
		ext4_vol v;
		ext4_file f;
		int32_t got;

		if (ext4_mount(&v, sd_bread, NULL, starts[i]) != 0)
			continue;
		if (ext4_open(&v, ARQOS_SD_PATH, &f) != 0) {
			ext4_umount(&v);
			continue;
		}
		if (f.size > max) {
			dprintf(CRITICAL, "[arqOS] %s is too large\n", ARQOS_SD_PATH);
			ext4_umount(&v);
			return -2;
		}
		got = ext4_read(&f, 0, dst, (uint32_t)f.size);
		ext4_umount(&v);
		if (got != (int32_t)f.size)
			return -2;
		dprintf(CRITICAL, "[arqOS] %s from the ext4 volume at sector %u\n", ARQOS_SD_PATH,
			starts[i]);
		*size = (uint32_t)f.size;
		return 0;
	}
	return -1;
}

/*
 * SELECT + START + L at power on: /arqos/boot.img from the card. Returns when there is none or it
 * is refused, and the boot goes on as if the buttons had not been held.
 */
int arqos_boot_from_sd(void)
{
	extern void ayaneo_emu_boot_abandoned(void);	/* platform/mt6785/platform.c */
	void *dst = target_get_scratch_address();
	const char *why;
	uint32_t size = 0;
	int r;

	dprintf(CRITICAL, "[arqOS] looking for %s on the microSD card\n", ARQOS_SD_PATH);
	r = load_from_fat(dst, SCRATCH_SIZE, &size);
	if (r == -1)
		r = load_from_ext4(dst, SCRATCH_SIZE, &size);
	if (r != 0) {
		status(ARQOS_SD_PATH, r == -1 ? "not on the card" : "too large, or could not be read");
		return -1;
	}
	why = arqos_check_image(dst, size);
	if (why) {
		status("image refused", why);
		return -1;
	}
	/* not the GammaOS Pico menu after all: the battery steps it defers (the charger start, the
	 * open circuit voltage the kernel's tree is given) run now, as before an Android boot */
	ayaneo_emu_boot_abandoned();
	return arqos_boot_image(dst, size);
}

/* ---------------------------------------------------------------- fastboot oem arqos */

static void cmd_arqos(const char *arg, void *data, unsigned sz)
{
	(void)arg; (void)data; (void)sz;
	fastboot_info(s_status);
	fastboot_okay("");
}

void arqos_register_cmds(void)
{
	fastboot_register("oem arqos", cmd_arqos, 1, 0);
}
