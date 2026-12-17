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
#include <arch/ops.h>
#include <part_interface.h>
#include <platform/boot_mode.h>
#include <platform/mt_reg_base.h>
#include <platform/mt_typedefs.h>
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

/* ---------------------------------------------------------------- after a failed boot
 *
 * How far an arqOS boot got, in the watchdog proof DRAM page Gamma's black box uses
 * (ayaneo_blackbox.c: the last 4 KB of the pstore carve-out, which keeps its content over a
 * watchdog or warm reset). Its records sit at +0x000 and +0x200 and its guard at +0xF00; this
 * one sits at +0x400. A boot that resets the console with the record still there comes back to
 * fastboot rather than Android, so the kernel's log in ramoops survives to be read.
 */
#define ARQOS_RAM		0x4D0EF400u
#define ARQOS_RAM_MAGIC		0x53515241u	/* "ARQS" */
#define KMSG_BASE		0x4D0A0000u	/* ramoops' console zone, as the stock tree and arqOS's place it */
#define KMSG_SIZE		0x40000u
#define RAMOOPS_SIG		0x43474244u	/* "DBGC" */

struct arqos_rec {
	unsigned int magic, step, check, boots;
};

static const char *const s_steps[] = {
	"none", "image accepted", "boot image described", "device tree opened", "initramfs in place",
	"framebuffer handed over", "command line built", "boot_linux called", "jumped to the kernel",
	"?", "kernel decompressed and placed", "dconfig overlay", "load_images", "memory nodes",
	"atag cmdline", "bootargs set", "mblock reserved", "fdt packed", "before platform_uninit",
	"after platform_uninit", "mmu off",
};
static int s_ram_mapped;
static struct arqos_rec s_last;		/* the record the boot before this one left, if any */

static volatile struct arqos_rec *arqos_rec(void)
{
	extern int arch_mmu_map(uint64_t paddr, vaddr_t vaddr, uint flags, uint count);
	if (!s_ram_mapped) {
		/* the black box may have mapped this page already; either way it is mapped after */
		arch_mmu_map((uint64_t)(ARQOS_RAM & ~0xFFFu), (vaddr_t)(ARQOS_RAM & ~0xFFFu),
			     MMU_MEMORY_TYPE_NORMAL_WRITE_BACK | MMU_MEMORY_AP_P_RW_U_NA, 0x1000u);
		s_ram_mapped = 1;
	}
	return (volatile struct arqos_rec *)ARQOS_RAM;
}

/* Marks a step of the boot. With the MMU off (just before the jump) the page is written directly. */
void arqos_step(unsigned int step)
{
	extern void arch_clean_cache_range(addr_t start, size_t len);
	volatile struct arqos_rec *r = arqos_rec();
	r->magic = ARQOS_RAM_MAGIC;
	r->step = step;
	r->check = ~step;
	arch_clean_cache_range((addr_t)ARQOS_RAM, sizeof(*r));
}

/* the same, from boot_linux_fdt after the MMU and caches are off: physical addresses */
void arqos_step_mmu_off(unsigned int step)
{
	volatile struct arqos_rec *r = (volatile struct arqos_rec *)ARQOS_RAM;
	if (r->magic != ARQOS_RAM_MAGIC)
		return;		/* not an arqOS boot */
	r->step = step;
	r->check = ~step;
}

/*
 * Early in every boot: 1 when the boot before was an arqOS boot that ended in a reset rather than
 * a clean power off (the record is still in DRAM). The record is cleared, so the next power on
 * boots as usual.
 */
static void status(const char *what, const char *detail);
int arqos_boot_image(void *img, uint32_t size);
const char *arqos_check_image(const void *img, uint32_t size);
int arqos_image_marked(const void *img, uint32_t size);

int arqos_previous_boot_failed(void)
{
	volatile struct arqos_rec *r = arqos_rec();
	unsigned int rgu = DRV_Reg32(MTK_WDT_STATUS);
	unsigned int step;

	if (r->magic != ARQOS_RAM_MAGIC || r->check != ~r->step)
		return 0;
	step = r->step;
	r->magic = 0;
	{
		extern void arch_clean_cache_range(addr_t start, size_t len);
		arch_clean_cache_range((addr_t)ARQOS_RAM, sizeof(*r));
	}
	/* The kernel was entered and the reset was the kernel's own (a reboot, or a panic with
	 * panic=5): a normal boot. Only the watchdog running out, or a reset before the kernel was
	 * entered, means the boot failed. */
	if (step == 8 && !(rgu & MTK_WDT_STATUS_HWWDT_RST)) {
		dprintf(CRITICAL, "[arqOS] the kernel rebooted (rgu status 0x%x)\n", rgu);
		return 0;
	}
	s_last.magic = ARQOS_RAM_MAGIC;
	s_last.step = step;
	return 1;
}

/*
 * No buttons held: arqOS from the eMMC, when the active slot's boot partition holds an arqOS image.
 * Returns when it does not (the boot goes on as before: Android, or the card's GBA menu), or when
 * the image is refused.
 */
int arqos_boot_from_emmc(void)
{
	extern const char *get_suffix(void);
	extern int bootctrl_keep_active_slot(void);
	extern void ayaneo_emu_boot_abandoned(void);
	uint8_t *dst = target_get_scratch_address();
	const struct bootimg_hdr *h;
	char part[16];
	const char *why;
	uint64_t total;
	uint32_t page;

	snprintf(part, sizeof(part), "boot%s", get_suffix());
	if (partition_read(part, 0, dst, 16384) != 16384)
		return -1;
	if (!arqos_image_marked(dst, 16384))
		return -1;		/* Android's, or empty: not ours */
	h = (const struct bootimg_hdr *)dst;
	page = h->page_sz;
	if (page < 2048 || page > 16384 || (page & (page - 1))) {
		status(part, "bad page size");
		return -1;
	}
	total = (uint64_t)page + ALIGN_UP((uint64_t)h->kernel_sz, page) +
		ALIGN_UP((uint64_t)h->ramdisk_sz, page) + ALIGN_UP((uint64_t)h->dtb_size, page);
	if (total > SCRATCH_SIZE) {
		status(part, "image too large");
		return -1;
	}
	if (partition_read(part, 0, dst, (size_t)total) != (ssize_t)total) {
		status(part, "could not be read");
		return -1;
	}
	why = arqos_check_image(dst, (uint32_t)total);
	if (why) {
		status("image refused", why);
		return -1;
	}
	dprintf(CRITICAL, "[arqOS] booting from %s\n", part);
	if (bootctrl_keep_active_slot() != 0)
		dprintf(CRITICAL, "[arqOS] could not keep the slot\n");
	ayaneo_emu_boot_abandoned();
	return arqos_boot_image(dst, (uint32_t)total);
}

/*
 * Where the kernel runs. MediaTek's LK decompresses the kernel to LK_KERNEL_64_BASE (0x40080000)
 * and enters it there, which suits a kernel with the old text_offset of 0x80000. Linux since 5.8
 * has text_offset 0 and asks (header flags bit 3) for a 2 MB aligned base: at 0x40080000 it
 * stops in its first page table set up, before any console. For an arqOS boot the decompressed
 * Image is moved up to text_offset past the next 2 MB boundary (0x40200000), well below the LK
 * itself (0x41E00000), and entered there. Called by boot_linux_fdt after the decompression.
 */
static int s_booting;

void arqos_mark(unsigned int step)
{
	if (s_booting)
		arqos_step(step);
}

void *arqos_kernel_entry(void *kernel)
{
	const uint8_t *h = kernel;
	uint64_t text_offset, image_size;
	uint32_t at = (uint32_t)kernel, to;

	if (!s_booting)
		return kernel;
	if (h[0x38] != 'A' || h[0x39] != 'R' || h[0x3a] != 'M' || h[0x3b] != 0x64)
		return kernel;		/* not an arm64 Image header */
	memcpy(&text_offset, h + 8, 8);
	memcpy(&image_size, h + 16, 8);
	to = ((at + 0x1FFFFFu) & ~0x1FFFFFu) + (uint32_t)text_offset;
	if (to == at || at % 0x200000u == (uint32_t)text_offset)
		return kernel;		/* already where it wants to be */
	if (!image_size || image_size > KERNEL_DECOMPRESS_SIZE ||
	    to + image_size > LK_KERNEL_64_BASE + LK_KERNEL_64_MAX_SIZE)
		panic("[arqOS] kernel image_size 0x%llx: no room to align it\n", image_size);
	memmove((void *)to, kernel, (size_t)image_size);
	arch_clean_invalidate_cache_range((addr_t)to, (size_t)image_size);
	dprintf(CRITICAL, "[arqOS] kernel moved 0x%x -> 0x%x (text_offset 0x%llx)\n", at, to,
		text_offset);
	return (void *)to;
}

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
	arqos_step(1);
	g_boot_mode = NORMAL_BOOT;

	/* header, kernel and device tree places, the 64-bit bootopt, the kernel's mblock regions */
	if (load_bootinfo_bootimg(img) != 0 || get_tags_addr() != h->tags_addr ||
	    get_kernel_real_sz() != h->kernel_sz)
		panic("[arqOS] another boot image was described first\n");
	set_bootimg_loaded((uint32_t)img);
	arqos_step(2);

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
	arqos_step(3);

#ifdef MTK_3LEVEL_PAGETABLE
	arch_mmu_map((uint64_t)ramdisk, (uint32_t)ramdisk,
		     MMU_MEMORY_TYPE_NORMAL_WRITE_BACK | MMU_MEMORY_AP_P_RW_U_NA,
		     ROUNDUP(LK_RAMDISK_MAX_SIZE, PAGE_SIZE));
#endif
	memcpy((void *)ramdisk, (void *)get_ramdisk_addr(), ramdisk_sz);
	arqos_step(4);

	arqos_fill_framebuffer(fdt);
	arqos_step(5);

	/* the command line: the image's, after whatever the LK has gathered so far. bootargs_init
	 * asserts /chosen has a bootargs property, as the stock tree does: one is added if not. */
	{
		int chosen = fdt_path_offset(fdt, "/chosen");
		if (chosen < 0)
			chosen = fdt_add_subnode(fdt, 0, "chosen");
		if (chosen < 0 || (!fdt_getprop(fdt, chosen, "bootargs", NULL) &&
				   fdt_setprop_string(fdt, chosen, "bootargs", "")))
			panic("[arqOS] device tree: no /chosen bootargs\n");
	}
	bootargs_init(fdt);
	cmdline_append(get_cmdline());
	arqos_step(6);

	{	/* armed whatever fastboot left it as: a stuck kernel comes back to the LK */
		extern void mtk_wdt_arm_reset(unsigned int sec);
		mtk_wdt_arm_reset(30);
	}
	s_booting = 1;
	arqos_step(7);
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
	if (s_last.magic) {
		char line[64];
		snprintf(line, sizeof(line), "last arqOS boot reset the console after step %u:",
			 s_last.step);
		fastboot_info(line);
		snprintf(line, sizeof(line), "  %s",
			 s_last.step < sizeof(s_steps) / sizeof(s_steps[0]) ? s_steps[s_last.step] : "?");
		fastboot_info(line);
		fastboot_info("its kernel log, if it reached ramoops: oem arqos-log");
	}
	{
		char line[64];
		volatile struct arqos_rec *r = arqos_rec();
		snprintf(line, sizeof(line), "dram record now: %08x %08x %08x", r->magic, r->step,
			 r->check);
		fastboot_info(line);
	}
	fastboot_okay("");
}

/* oem arqos-slot: the A/B record in misc, before and after keeping the active slot */
static void dump_misc(const char *what)
{
	uint8_t b[32];
	char line[96];
	int i, n;
	if (partition_read("misc", 2048, b, sizeof(b)) != (ssize_t)sizeof(b)) {
		fastboot_info("misc read failed");
		return;
	}
	for (n = 0; n < 32; n += 16) {	/* fastboot INFO lines are short: 16 bytes each */
		int m = snprintf(line, sizeof(line), "%s+%d:", what, n);
		for (i = n; i < n + 16; i++)
			m += snprintf(line + m, sizeof(line) - m, "%02x", b[i]);
		fastboot_info(line);
	}
}

static void cmd_arqos_slot(const char *arg, void *data, unsigned sz)
{
	extern int bootctrl_keep_active_slot(void);
	char line[48];
	int r;
	(void)arg; (void)data; (void)sz;
	dump_misc("before");
	r = bootctrl_keep_active_slot();
	snprintf(line, sizeof(line), "keep returned %d", r);
	fastboot_info(line);
	dump_misc("after");
	fastboot_okay("");
}

/* oem arqos-mark:N: writes step N as a boot would, to test that the record survives a reset */
static void cmd_arqos_mark(const char *arg, void *data, unsigned sz)
{
	(void)data; (void)sz;
	arqos_step(arg && *arg == ':' ? (unsigned int)atoi(arg + 1) : 1u);
	fastboot_info("marked: now reboot (or reboot-bootloader) and run oem arqos");
	fastboot_okay("");
}

/* text in lines short enough for a fastboot INFO reply */
static void emit_text(const char *p, unsigned int n, unsigned int width)
{
	char line[64];
	unsigned int i, k = 0;
	for (i = 0; i < n; i++) {
		char c = p[i];
		if (c == '\r')
			continue;
		if (c == '\n' || k == width) {
			line[k] = '\0';
			fastboot_info(line);
			k = 0;
			if (c == '\n')
				continue;
		}
		line[k++] = (c >= 32 && c < 127) ? c : '.';
	}
	if (k) {
		line[k] = '\0';
		fastboot_info(line);
	}
}

/*
 * oem arqos-log[:KB]: the kernel console ramoops kept from the boot before (persistent_ram_buffer:
 * signature, start, size, then the text), its last KB kilobytes (16 when not given), after Gamma's
 * boot_trace_dump_kmsg.
 */
static void cmd_arqos_log(const char *arg, void *data, unsigned sz)
{
	extern int arch_mmu_map(uint64_t paddr, vaddr_t vaddr, uint flags, uint count);
	static int mapped;
	const volatile unsigned int *h = (const volatile unsigned int *)KMSG_BASE;
	const char *text = (const char *)(KMSG_BASE + 12);
	unsigned int start, size, cap = KMSG_SIZE - 12, want = 16 * 1024;
	(void)data; (void)sz;

	if (arg && *arg == ':') {
		want = (unsigned int)atoi(arg + 1) * 1024u;
		if (!want || want > cap)
			want = cap;
	}
	if (!mapped) {
		if (arch_mmu_map((uint64_t)KMSG_BASE, (vaddr_t)KMSG_BASE,
				 MMU_MEMORY_TYPE_NORMAL | MMU_MEMORY_AP_P_RW_U_NA, KMSG_SIZE) != 0) {
			fastboot_fail("cannot map the ramoops console");
			return;
		}
		mapped = 1;
	}
	if (h[0] != RAMOOPS_SIG) {
		fastboot_info("no kernel console in ramoops: the kernel never got that far");
		fastboot_okay("");
		return;
	}
	start = h[1];
	size = h[2];
	if (start > cap || size > cap) {
		fastboot_fail("ramoops console header out of range");
		return;
	}
	if (size == cap) {	/* full: the oldest text starts at start */
		if (want <= start) {
			emit_text(text + start - want, want, 58);
		} else {
			unsigned int tail = want - start;
			emit_text(text + cap - tail, tail, 58);
			emit_text(text, start, 58);
		}
	} else {
		unsigned int from = size > want ? size - want : 0;
		emit_text(text + from, size - from, 58);
	}
	fastboot_okay("");
}

void arqos_register_cmds(void)
{
	/* commands are matched by prefix, the last registered first: the longer names after */
	fastboot_register("oem arqos", cmd_arqos, 1, 0);
	fastboot_register("oem arqos-log", cmd_arqos_log, 1, 0);
	fastboot_register("oem arqos-mark", cmd_arqos_mark, 1, 0);
	fastboot_register("oem arqos-slot", cmd_arqos_slot, 1, 0);
}
