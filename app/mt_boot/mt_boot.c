/* Copyright Statement:
*
* This software/firmware and related documentation ("MediaTek Software") are
* protected under relevant copyright laws. The information contained herein
* is confidential and proprietary to MediaTek Inc. and/or its licensors.
* Without the prior written permission of MediaTek inc. and/or its licensors,
* any reproduction, modification, use or disclosure of MediaTek Software,
* and information contained herein, in whole or in part, shall be strictly prohibited.
*/
/* MediaTek Inc. (C) 2015. All rights reserved.
*
* BY OPENING THIS FILE, RECEIVER HEREBY UNEQUIVOCALLY ACKNOWLEDGES AND AGREES
* THAT THE SOFTWARE/FIRMWARE AND ITS DOCUMENTATIONS ("MEDIATEK SOFTWARE")
* RECEIVED FROM MEDIATEK AND/OR ITS REPRESENTATIVES ARE PROVIDED TO RECEIVER ON
* AN "AS-IS" BASIS ONLY. MEDIATEK EXPRESSLY DISCLAIMS ANY AND ALL WARRANTIES,
* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE IMPLIED WARRANTIES OF
* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE OR NONINFRINGEMENT.
* NEITHER DOES MEDIATEK PROVIDE ANY WARRANTY WHATSOEVER WITH RESPECT TO THE
* SOFTWARE OF ANY THIRD PARTY WHICH MAY BE USED BY, INCORPORATED IN, OR
* SUPPLIED WITH THE MEDIATEK SOFTWARE, AND RECEIVER AGREES TO LOOK ONLY TO SUCH
* THIRD PARTY FOR ANY WARRANTY CLAIM RELATING THERETO. RECEIVER EXPRESSLY ACKNOWLEDGES
* THAT IT IS RECEIVER'S SOLE RESPONSIBILITY TO OBTAIN FROM ANY THIRD PARTY ALL PROPER LICENSES
* CONTAINED IN MEDIATEK SOFTWARE. MEDIATEK SHALL ALSO NOT BE RESPONSIBLE FOR ANY MEDIATEK
* SOFTWARE RELEASES MADE TO RECEIVER'S SPECIFICATION OR TO CONFORM TO A PARTICULAR
* STANDARD OR OPEN FORUM. RECEIVER'S SOLE AND EXCLUSIVE REMEDY AND MEDIATEK'S ENTIRE AND
* CUMULATIVE LIABILITY WITH RESPECT TO THE MEDIATEK SOFTWARE RELEASED HEREUNDER WILL BE,
* AT MEDIATEK'S OPTION, TO REVISE OR REPLACE THE MEDIATEK SOFTWARE AT ISSUE,
* OR REFUND ANY SOFTWARE LICENSE FEES OR SERVICE CHARGE PAID BY RECEIVER TO
* MEDIATEK FOR SUCH MEDIATEK SOFTWARE AT ISSUE.
*/

#include <led_stage.h>
#include <atags.h>              // for target_atag_masp_data()
#include <app.h>
#include <debug.h>
#include <arch.h>
#include <arch/arm.h>
#include <arch/arm/mmu.h>
#include <dev/udc.h>
#include <reg.h>
#include <string.h>
#include <stdlib.h>
#include <kernel/thread.h>
#include <arch/ops.h>
#include <ctype.h>
#include <target.h>
#include <platform.h>
#include <platform/mt_reg_base.h>
#include <platform/boot_mode.h>
#include <load_vfy_boot.h>
#include <boot_opt.h>
#include <bootimg.h>
#include <boot_info.h>
#ifdef VENDOR_BOOT_SUPPORT
#include <bootimg_v3.h>
#endif
#ifdef MTK_GPT_SCHEME_SUPPORT
#include <platform/partition.h>
#else
#include <mt_partition.h>
#endif
#include <platform/mt_disp_drv.h>
#ifdef MTK_PARTITION_COMMON
#include <env.h>
#else
#include <platform/env.h>
#endif
#include <target/cust_usb.h>
#include <platform/mt_gpt.h>
#if defined(MTK_SECURITY_SW_SUPPORT)
#include "oemkey.h"
#endif
#include <video.h>              // for video_printf()
#include <platform/mtk_wdt.h>   // for mtk_wdt_disable()
#include <mt_boot.h>
#include <libfdt.h>
#include <ufdt_overlay.h>       // for ufdt_install_blob(), ufdt_apply_overlay()
#include <mt_rtc.h>             // for Check_RTC_Recovery_Mode()
#include <part_interface.h>     // for partition_read()
#include <dev/mrdump.h>         // for mrdump_append_cmdline()
#include <iothread.h>
#include <RoT.h>
#include <odm_mdtbo.h>          // for load_overlay_dtbo()

#include <profiling.h>
#include <rnd.h>
#include <verified_boot_common.h>
#include <platform/ram_console.h>

#include <lk_load_md_wrapper.h> // for ccci load modem image relate
#include <pal_assert.h>
#include <pal_typedefs.h>
#include <pal_log.h>
#include <memory_layout.h>
#ifdef MTK_RECOVERY_RAMDISK_SPLIT
#include <load_vfy_ramdisk.h>
#endif
#include <bootargs.h>
#include <platform/mtk_wdt.h>

#ifndef LK_RAMDISK_MAX_SIZE
#define LK_RAMDISK_MAX_SIZE		(16*1024*1024)
#endif /* LK_RAMDISK_MAX_SIZE */

#define TMPBUF_SIZE        200
//#define MTK_DEBUG_SHELL


#ifdef MBLOCK_LIB_SUPPORT
#include <mblock.h>
#endif

#ifdef MTK_AB_OTA_UPDATER
#include "bootctrl.h"
#endif

#include <dev/uart.h>
#include <sec_hrid.h>
#include <sec_devinfo.h>

#include <log_store_lk.h>

extern u32 current_lk_buf_addr_get(void) __attribute__((weak));
extern u32 current_buf_addr_get(void) __attribute__((weak));
extern u32 current_buf_pl_lk_log_size_get(void) __attribute__((weak));
enum {
	RUNTIME_LOG_DEACTIVATED = 0,
	RUNTIME_LOG_ACTIVATED
};
u8 g_lk_final_log = RUNTIME_LOG_ACTIVATED;

// FIXME!!! The following function declaration should not exist, and appropriate
//          header files instead should be included.
void write_protect_flow(void) __attribute__((weak));
int mboot_recovery_load_raw_part(char *part_name, unsigned long *addr,
				 unsigned int size);

extern int kernel_charging_boot(void) __attribute__((weak));
extern int pmic_detect_powerkey(void);
extern void mt65xx_backlight_off(void);

extern void jumparch64_smc(u32 addr, u32 arg1, u32 arg2, u32 arg3);

extern u32 memory_size(void);
extern unsigned *target_atag_devinfo_data(unsigned *ptr);
extern unsigned *target_atag_videolfb(unsigned *ptr, size_t buf_size);
extern unsigned *target_atag_mdinfo(unsigned *ptr);
extern unsigned *target_atag_ptp(unsigned *ptr);
extern void platform_uninit(void);
extern void custom_port_in_kernel(BOOTMODE boot_mode, char *command);
extern const char *mt_disp_get_lcm_id(void);
extern unsigned int DISP_GetVRamSize(void);
extern int mt_disp_is_lcm_connected(void);
extern int fastboot_init(void *base, unsigned size);
extern int sec_boot_check(int try_lock);
extern int seclib_set_oemkey(u8 *key, u32 key_size);
extern BI_DRAM bi_dram[MAX_NR_BANK];
#ifdef DEVICE_TREE_SUPPORT
#include <libfdt.h>
extern unsigned int *device_tree, device_tree_size;
#endif
extern unsigned int g_boot_state;
extern int platform_skip_hibernation(void) __attribute__((weak));
extern int is_meta_log_disable(void)__attribute__((weak));

extern int g_is_64bit_kernel;
u32 g_64bit_dtb_size = 0;

#if defined(MBLOCK_LIB_SUPPORT) && defined(MTK_3LEVEL_PAGETABLE)
#define ALLOCATE_FROM_MBLOCK
#endif

#ifdef ALLOCATE_FROM_MBLOCK
/* Occupy dtb/kernel/randisk from mblock */
u32 dtb_kernel_addr_mb = 0;
u32 kernel_addr_mb = 0;
u32 ramdisk_addr_mb = 0;
u32 kernel_sz_mb = 0;
u32 ramdisk_sz_mb = 0;
u32 lk_addr_mb = 0;
u32 scratch_addr_mb = 0;
#endif

/* do not use this variable any more, it exists only to make
 * all platforms built successfully.
 */
struct bootimg_hdr *g_boot_hdr = NULL;

#if defined(MTK_SECURITY_SW_SUPPORT)
u8 g_oemkey[OEM_PUBK_SZ] = {OEM_PUBK};
#endif

/* battery driver related */
signed int fg_swocv_v;
signed int fg_swocv_i;
int shutdown_time;
int boot_voltage;
int two_sec_reboot;

#ifdef MTK_AB_OTA_UPDATER
char *p_AB_suffix;
static uint8_t AB_retry_count;
#endif /* MTK_AB_OTA_UPDATER */

/* Please define SN_BUF_LEN in cust_usb.h */
#ifndef SN_BUF_LEN
#define SN_BUF_LEN  19  /* fastboot use 13 bytes as default, max is 19 */
#endif

#define FDT_BUFF_SIZE		(2048) //must align with CMDLINE_LEN
#define FDT_CHECKER_SIZE	(8)
#define FDT_SPARE_SIZE		(FDT_BUFF_SIZE + FDT_CHECKER_SIZE)
#define FDT_BUFF_END	 	"BUFFEND"

#define DEFAULT_SERIAL_NUM "0123456789ABCDEF"

#define KERNEL_64BITS 1
#define KERNEL_32BITS 0

#define VIDEOLFB_PRE_HEADER_LENGTH  (5)

/* define meta init.rc path */
#if defined (MTK_RC_TO_VENDOR)
#define META_INIT_RC        "/vendor/etc/init/hw/meta_init.rc"
#define FACTORY_INIT_RC     "/vendor/etc/init/hw/factory_init.rc"
#else
#define META_INIT_RC        "/meta_init.rc"
#define FACTORY_INIT_RC     "/factory_init.rc"
#endif

/*
 * Support read barcode from /dev/pro_info to be serial number.
 * Then pass the serial number from cmdline to kernel.
 */
/* The following option should be defined in project make file. */
/* #define SERIAL_NUM_FROM_BARCODE */

#if defined(CONFIG_MTK_USB_UNIQUE_SERIAL) || (defined(MTK_SECURITY_SW_SUPPORT) && defined(MTK_SEC_FASTBOOT_UNLOCK_SUPPORT))
#define SERIALNO_LEN    38  /* from preloader */
char sn_buf[SN_BUF_LEN + 1] = ""; /* will read from EFUSE_CTR_BASE */
#else
#define SERIALNO_LEN    38
char sn_buf[SN_BUF_LEN + 1] = FASTBOOT_DEVNAME;
#endif

static struct udc_device surf_udc_device = {
	.vendor_id  = USB_VENDORID,
	.product_id = USB_PRODUCTID,
	.version_id = USB_VERSIONID,
	.manufacturer   = USB_MANUFACTURER,
	.product    = USB_PRODUCT_NAME,
};

typedef enum BUILD_TYPE {
	BUILD_TYPE_USER         = 0,
	BUILD_TYPE_USERDEBUG    = 1,
	BUILD_TYPE_ENG          = 2
} BUILD_TYPE_T;

/****************************************************************************
* Note that userdebug build defines both USERDEBUG_BUILD and USER_BUILD for
* backward compatibility for now.  Therefore, it is important to check
* USERDEBUG_BUILD before checking USER_BUILD.
****************************************************************************/
#ifdef USERDEBUG_BUILD
static BUILD_TYPE_T eBuildType = BUILD_TYPE_USERDEBUG;
#elif defined(USER_BUILD)
static BUILD_TYPE_T eBuildType = BUILD_TYPE_USER;
#elif defined(ENG_BUILD)
static BUILD_TYPE_T eBuildType = BUILD_TYPE_ENG;
#else
static BUILD_TYPE_T eBuildType = BUILD_TYPE_USER;
#endif

void msg_header_error(char *img_name)
{
	pal_log_err("[MBOOT] Load '%s' partition Error\n", img_name);
	pal_log_err(
		"\n*******************************************************\n");
	pal_log_err("ERROR.ERROR.ERROR.ERROR.ERROR.ERROR.ERROR.ERROR.ERROR\n");
	pal_log_err("*******************************************************\n");
	pal_log_err("> If you use NAND boot\n");
	pal_log_err("> (1) %s is wrong !!!! \n", img_name);
	pal_log_err(
		"> (2) please make sure the image you've downloaded is correct\n");
	pal_log_err("\n> If you use MSDC boot\n");
	pal_log_err("> (1) %s is not founded in SD card !!!! \n", img_name);
	pal_log_err("> (2) please make sure the image is put in SD card\n");
	pal_log_err("*******************************************************\n");
	pal_log_err("ERROR.ERROR.ERROR.ERROR.ERROR.ERROR.ERROR.ERROR.ERROR\n");
	pal_log_err("*******************************************************\n");
	mtk_wdt_disable();
	mdelay(8000);
	mtk_arch_reset(1);
}

void msg_img_error(char *img_name)
{
	pal_log_err("[MBOOT] Load '%s' partition Error\n", img_name);
	pal_log_err(
		"\n*******************************************************\n");
	pal_log_err("ERROR.ERROR.ERROR.ERROR.ERROR.ERROR.ERROR.ERROR.ERROR\n");
	pal_log_err("*******************************************************\n");
	pal_log_err("> Please check kernel and rootfs in %s are both correct.\n",
		img_name);
	pal_log_err("*******************************************************\n");
	pal_log_err("ERROR.ERROR.ERROR.ERROR.ERROR.ERROR.ERROR.ERROR.ERROR\n");
	pal_log_err("*******************************************************\n");
	mtk_wdt_disable();
	mdelay(8000);
	mtk_arch_reset(1);
}

//*********
//* Notice : it's kernel start addr (and not include any debug header)
extern unsigned int g_kmem_off;

//*********
//* Notice : it's rootfs start addr (and not include any debug header)
extern int g_nr_bank;
extern unsigned int boot_time;
extern BOOT_ARGUMENT *g_boot_arg;
extern bool g_boot_reason_change __attribute__((weak));
extern int has_set_p2u;
extern unsigned int g_fb_base;
extern unsigned int g_fb_size;
unsigned int logo_lk_t = 0;
bool boot_ftrace = false;

void __attribute__((weak)) send_root_of_trust_info(void){}

static void mboot_free_lk_scratch_from_mblock()
{
#ifdef ALLOCATE_FROM_MBLOCK
	/* when mrdump is enabled, kernel should*/
	/* not use any memory which may be corrupt */
	/* before lk start dump in case those memory*/
	/* has important data but be corrupted before dump*/
	/* Free before stepping into kernel */
	if (lk_addr_mb != 0) {
		mblock_create(&g_boot_arg->mblock_info,
			&g_boot_arg->orig_dram_info,
			(u64)lk_addr_mb, (u64)MEMSIZE);
	}

	if (scratch_addr_mb != 0) {
		mblock_create(&g_boot_arg->mblock_info,
			&g_boot_arg->orig_dram_info,
			(u64)scratch_addr_mb, (u64)(SCRATCH_SIZE));
	}
#endif
}

void mboot_allocate_lk_scratch_from_mblock()
{
#ifdef ALLOCATE_FROM_MBLOCK
	/* never allocate mb more than once */
	if ((lk_addr_mb == MEMBASE)||(scratch_addr_mb == SCRATCH_ADDR))
		return;

	// Claim the LK MEMBASE from mblock during its life time
	lk_addr_mb = (u32)mblock_reserve_ext(&g_boot_arg->mblock_info,
			MEMSIZE, SECTION_SIZE, (MEMBASE + MEMSIZE),
			0, "lk_addr_mb");

	// Claim the LK SCRATCH from mblock during its life time (including logo)
	scratch_addr_mb = (u32)mblock_reserve_ext(&g_boot_arg->mblock_info,
			SCRATCH_SIZE, PAGE_SIZE, (SCRATCH_ADDR + SCRATCH_SIZE),
			0, "scratch_addr_mb");

	/* Check if the clarmed mb address the same as predefined one */
	if ((!lk_addr_mb) || (lk_addr_mb != MEMBASE)) {
		pal_log_err("Warning! MEMBASE (0x%x) is not taken from mb (0x%x)\n", MEMBASE, lk_addr_mb);
		assert(0);
	}
	if ((!scratch_addr_mb) || (scratch_addr_mb != SCRATCH_ADDR)) {
		pal_log_err("Warning! SCRATCH (0x%x) is not taken from mb (0x%x)\n", SCRATCH_ADDR, scratch_addr_mb);
		assert(0);
	}
#endif
}

static void mboot_free_bootimg_from_mblock()
{
#ifdef ALLOCATE_FROM_MBLOCK
	/* when mrdump is enabled, kernel should*/
	/* not use any memory which may be corrupt */
	/* before lk start dump in case those memory*/
	/* has important data but be corrupted before dump*/
	/* Return the bootimg mb before stepping into kernel */
	if (dtb_kernel_addr_mb != 0) {
		mblock_create(&g_boot_arg->mblock_info,
			&g_boot_arg->orig_dram_info,
			(u64)dtb_kernel_addr_mb, (u64)DTB_MAX_SIZE);
	}

	if (kernel_addr_mb != 0) {
		mblock_create(&g_boot_arg->mblock_info,
			&g_boot_arg->orig_dram_info,
			(u64)kernel_addr_mb, (u64)kernel_sz_mb);
	}

	if (ramdisk_addr_mb != 0) {
		mblock_create(&g_boot_arg->mblock_info,
			&g_boot_arg->orig_dram_info,
			(u64)ramdisk_addr_mb, (u64)ramdisk_sz_mb);
	}
#endif
}


void mboot_allocate_bootimg_from_mblock(struct bootimg_hdr *p_boot_hdr)
{
#ifdef ALLOCATE_FROM_MBLOCK

	int skip_ramdisk_check = 0;

	/* never allocate mb more than once */
	if ((kernel_addr_mb == p_boot_hdr->kernel_addr)||
	(ramdisk_addr_mb == p_boot_hdr->ramdisk_addr)||
	(dtb_kernel_addr_mb == p_boot_hdr->tags_addr))
		return;

	#ifdef KERNEL_DECOMPRESS_SIZE
		kernel_sz_mb = KERNEL_DECOMPRESS_SIZE;
	#else
		kernel_sz_mb = 0x03200000;
	#endif
	ramdisk_sz_mb = ROUNDUP(LK_RAMDISK_MAX_SIZE, PAGE_SIZE);
	if (ramdisk_sz_mb == 0)
		skip_ramdisk_check = 1;

	/* To avoid dtb being corrupted, use mblock to claim it now */
	dtb_kernel_addr_mb = (u32)mblock_reserve_ext(&g_boot_arg->mblock_info,
		DTB_MAX_SIZE, DTB_MAX_SIZE, (p_boot_hdr->tags_addr+DTB_MAX_SIZE),
		1, "dtb_kernel_addr_mb");

	kernel_addr_mb = (u32)mblock_reserve_ext(&g_boot_arg->mblock_info,
		kernel_sz_mb, PAGE_SIZE,(p_boot_hdr->kernel_addr+kernel_sz_mb),
		0, "kernel_addr_mb");

	if (!skip_ramdisk_check) {
		ramdisk_addr_mb = (u32)mblock_reserve_ext(&g_boot_arg->mblock_info,
			ramdisk_sz_mb, PAGE_SIZE,(p_boot_hdr->ramdisk_addr+ramdisk_sz_mb),
			0, "ramdisk_addr_mb");
	}

	/* Check if the clarmed mb address the same as predefined one */
	if ((!dtb_kernel_addr_mb) || (dtb_kernel_addr_mb!=p_boot_hdr->tags_addr)) {
		pal_log_err("Warning! dtb_kernel_addr (0x%x) is not taken from mb (0x%x)\n", p_boot_hdr->tags_addr, dtb_kernel_addr_mb);
		assert(0);
	}

	if ((!kernel_addr_mb) || (kernel_addr_mb!=p_boot_hdr->kernel_addr)) {
		pal_log_err("Warning! kernel_addr (0x%x) is not taken from mb (0x%x)\n", p_boot_hdr->kernel_addr, kernel_addr_mb);
		assert(0);
	}

	if (!skip_ramdisk_check) {
		if ((!ramdisk_addr_mb) || (ramdisk_addr_mb!=p_boot_hdr->ramdisk_addr)) {
			pal_log_err("Warning! ramdisk_addr (0x%x) is not taken from mb (0x%x)\n", p_boot_hdr->ramdisk_addr, ramdisk_addr_mb);
			assert(0);
		}
	}

#ifndef DUMMY_MEMORY_LAYOUT
	/* Use memory_layout.h to check if overlap */
	if ((dtb_kernel_addr_mb!=LK_DT_BASE)) {
		pal_log_err("Warning! compare memory_layout.h with bootimg about DT\n");
		assert(0);
	}

	if (!skip_ramdisk_check) {
		if ((ramdisk_addr_mb!=LK_RAMDISK_BASE)||(ramdisk_sz_mb > LK_RAMDISK_MAX_SIZE)) {
			pal_log_err("Warning! compare memory_layout.h with bootimg about ramdisk\n");
			assert(0);
		}
	}
#endif

#endif
}


static void check_hibernation()
{
	int hibboot = 0;
	char tmpbuf[TMPBUF_SIZE];

	hibboot = get_env("hibboot") == NULL ? 0 : atoi(get_env("hibboot"));

	switch (g_boot_mode) {
	case RECOVERY_BOOT:
	case FACTORY_BOOT:
	case ALARM_BOOT:
#if defined(MTK_KERNEL_POWER_OFF_CHARGING) || defined(MTK_CHARGER_NEW_ARCH)
	case KERNEL_POWER_OFF_CHARGING_BOOT:
	case LOW_POWER_OFF_CHARGING_BOOT:
#endif
		goto SKIP_HIB_BOOT;

	default:
		break;
	}

	if (platform_skip_hibernation && platform_skip_hibernation())
		goto SKIP_HIB_BOOT;

	if (get_env("resume") != NULL) {
		if (1 == hibboot) {
			snprintf(tmpbuf, TMPBUF_SIZE, "%s%s", " resume=", get_env("resume"));
			cmdline_append(tmpbuf);
#if defined(MTK_MLC_NAND_SUPPORT)
			snprintf(tmpbuf, TMPBUF_SIZE, "%s%s", " ubi.mtd=", get_env("ubi_data_mtd"));
			cmdline_append(tmpbuf);
#endif
			//cmdline_append(" no_console_suspend");
		} else if (0 != hibboot)
			pal_log_err("resume = %s but hibboot = %s\n", get_env("resume"),
				get_env("hibboot"));
	} else
		pal_log_err("resume = NULL \n");

	return;

SKIP_HIB_BOOT:
	if (hibboot != 0)
		if (set_env("hibboot", "0") != 0)
			pal_log_err("lk_env hibboot set failed!!!\n");
	if (get_env("resume") != NULL)
		if (set_env("resume", '\0') != 0)
			pal_log_err("lk_evn resume set resume failed!!!\n");
}

#if WITH_GZ_RELOAD_MBLOCK_INFO
#define MTK_SIP_LK_MEM_INFO_SET_AARCH32 0x82000129
#define MTK_SIP_LK_MEM_INFO_SET_AARCH64 0xC2000129
static void update_mblock_info_to_gz(void)
{
	pal_log_info("SMC mblock info addr=%p, size=0x%x\n",
		(void*)&g_boot_arg->mblock_info, sizeof(mblock_info_t));

#ifdef MTK_SMC_ID_MGMT
	mt_secure_call(MTK_SIP_LK_MEM_INFO_SET_AARCH32, &g_boot_arg->mblock_info,
		sizeof(mblock_info_t), 0, 0);
#else
	mt_secure_call(MTK_SIP_LK_MEM_INFO_SET_AARCH32, &g_boot_arg->mblock_info,
		sizeof(mblock_info_t), 0);
#endif
}
#endif



#ifdef DEVICE_TREE_SUPPORT

#if defined(ARQOS_LOADER)
extern void arqos_mark(unsigned int step);
#define ARQOS_MARK(n) arqos_mark(n)
#else
#define ARQOS_MARK(n) do { } while (0)
#endif

void lk_jump64(u32 addr, u32 arg1, u32 arg2, u32 arg3)
{
	pal_log_err("\n[LK]jump to K64 0x%x\n", addr);
	pal_log_info("smc jump\n");
	jumparch64_smc(addr, arg1, arg2, arg3);
	panic("%s Fail to enter EL1\n", __func__);
}

void memcpy_u8(unsigned char *dest, unsigned char *src, unsigned int size)
{
	unsigned int i;

	for (i = 0; i < size; i++)
		*(dest + i) = *(src + i);
}

extern bool decompress_kernel(unsigned char *in, void *out, int inlen,
			      int outlen);

#if defined(MTK_GOOGLE_TRUSTY_SUPPORT)
int trusty_dts_append(void *fdt)
{
	int offset, ret = 0;
	int nodeoffset = 0;
	unsigned int trusty_reserved_mem[4] = {0};

	offset = fdt_path_offset(fdt, "/reserved-memory");
	nodeoffset = fdt_add_subnode(fdt, offset, "trusty-reserved-memory");
	if (nodeoffset < 0) {
		dprintf(CRITICAL,
			"Warning: can't add trusty-reserved-memory node in device tree\n");
		return 1;
	}
	ret = fdt_setprop_string(fdt, nodeoffset, "compatible",
				 "mediatek,trusty-reserved-memory");
	if (ret) {
		dprintf(CRITICAL,
			"Warning: can't add trusty compatible property in device tree\n");
		return 1;
	}
	ret = fdt_setprop(fdt, nodeoffset, "no-map", NULL, 0);
	if (ret) {
		dprintf(CRITICAL, "Warning: can't add trusty no-map property in device tree\n");
		return 1;
	}
	trusty_reserved_mem[0] = 0;
	trusty_reserved_mem[1] = (u32)cpu_to_fdt32(g_boot_arg->tee_reserved_mem.start);
	trusty_reserved_mem[2] = 0;
	trusty_reserved_mem[3] = (u32)cpu_to_fdt32(g_boot_arg->tee_reserved_mem.size);
	ret = fdt_setprop(fdt, nodeoffset, "reg", trusty_reserved_mem,
			  sizeof(unsigned int) * 4);
	if (ret) {
		dprintf(CRITICAL, "Warning: can't add trusty reg property in device tree\n");
		return 1;
	}
	dprintf(CRITICAL, "trusty-reserved-memory is appended (0x%llx, 0x%llx)\n",
		g_boot_arg->tee_reserved_mem.start, g_boot_arg->tee_reserved_mem.size);

	return ret;
}
#endif

void get_reboot_reason(unsigned int boot_reason)
{
	unsigned int rc_wdt_status;
	unsigned int rc_exp_type;


	switch (boot_reason) {
		case BR_WDT_BY_PASS_PWK: /*by pass mode have more detail reboot reason*/
			if (ram_console_get_wdt_status(&rc_wdt_status) && ram_console_get_exp_type(&rc_exp_type)) {
				pal_log_err("rc_wdt_status = %d, rc_exp_type = %d\n", rc_wdt_status, rc_exp_type);
				switch (rc_exp_type) { /* first check exception type*/
					case AEE_EXP_TYPE_HWT:
						cmdline_append("androidboot.bootreason=Watchdog");
						return;

					case AEE_EXP_TYPE_KE:
					case AEE_EXP_TYPE_NESTED_PANIC:
						cmdline_append("androidboot.bootreason=kernel_panic");
						return;

					case AEE_EXP_TYPE_HANG_DETECT:
						cmdline_append("androidboot.bootreason=hang_detect");
						return;

					case AEE_EXP_TYPE_SMART_RESET:
						cmdline_append("androidboot.bootreason=mrdump");
						return;

					case AEE_EXP_TYPE_LK_CRASH:
						cmdline_append("androidboot.bootreason=lk_crash");
						return;

					default: /* check wdt status */
						if ((rc_wdt_status & 0x01) == 0x01) {
							cmdline_append("androidboot.bootreason=HW_reboot");
							return;
						} else if ((rc_wdt_status & 0x08) == 0x08) {
							cmdline_append("androidboot.bootreason=SPM_Thermal_reboot");
							return;
						} else if ((rc_wdt_status & 0x10) == 0x10) {
							cmdline_append("androidboot.bootreason=SPM_reboot");
							return;
						} else if ((rc_wdt_status & 0x20) == 0x20) {
							cmdline_append("androidboot.bootreason=Thermal_reboot");
							return;
						} else if ((rc_wdt_status & 0x80) == 0x80) {
							cmdline_append("androidboot.bootreason=security_reboot");
							return;
						} else if ((rc_wdt_status & 0x400) == 0x400) {
							cmdline_append("androidboot.bootreason=SSPM_reboot");
							return;
						} else if ((rc_wdt_status & 0x800) == 0x800) {
							cmdline_append("androidboot.bootreason=PMIC_cold_reboot");
							return;
						}
				}
			} /* else to default reboot reason */
			break;
		case BR_2SEC_REBOOT:
			cmdline_append("androidboot.bootreason=2sec_reboot");
			return;
		case BR_USB:
			cmdline_append("androidboot.bootreason=usb");
			return;
		case BR_POWER_EXC:
			cmdline_append("androidboot.bootreason=ocp");
			return;
		case BR_LONG_POWKEY:
			cmdline_append("androidboot.bootreason=reboot_longkey");
			return;
		case BR_RTC:
			cmdline_append("androidboot.bootreason=rtc");
			return;
		case BR_POWER_LOSS:
			cmdline_append("androidboot.bootreason=power_loss");
			return;
		case BR_WDT:
			cmdline_append("androidboot.bootreason=wdt");
			return;
		case BR_TOOL_BY_PASS_PWK:
			cmdline_append("androidboot.bootreason=tool_by_pass_pwk");
			return;
		case BR_WDT_SW:
			cmdline_append("androidboot.bootreason=wdt_sw");
			return;
		case BR_WDT_HW:
			cmdline_append("androidboot.bootreason=wdt_hw");
			return;
		case BR_UNKNOWN:
			cmdline_append("androidboot.bootreason=unknow_reboot");
			return;
		case BR_POWER_KEY:
			cmdline_append("androidboot.bootreason=PowerKey");
			return;
	}
	/* default is soft reboot*/
	cmdline_append("androidboot.bootreason=reboot");
}

int boot_linux_fdt(void *kernel, unsigned *tags,
		   unsigned machtype,
		   void *ramdisk, unsigned ramdisk_sz)
{
	void *fdt = tags;
	int ret;
	int offset;
	char tmpbuf[TMPBUF_SIZE];
	dt_dram_info mem_reg_property[128];

#ifdef BOOT_TRACE
	{
		extern void boot_trace_save_now(const char *milestone);
		boot_trace_save_now("images loaded");
	}
	LED_STAGE(9);	/* 9 blinks: boot and vendor_boot loaded, building the device tree */
#endif

#ifdef AYANEO_RAINBOW_BOOT
	/*
	 * Stop the boot-logo rainbow animation thread before we start building the
	 * kernel device tree / videolfb handoff, so the framebuffer it leaves is
	 * stable when the kernel takes over the display.
	 */
	extern void video_rainbow_boot_stop(void);
	video_rainbow_boot_stop();
#endif

#if defined(AYANEO_GBA_SD)
	/*
	 * GBA-from-SD flow: the emulator gate now runs at the TOP of
	 * boot_linux_from_storage(), BEFORE the Android boot image is loaded/verified,
	 * so the GBA BIOS intro paints right after backlight instead of waiting on the
	 * ~1s kernel load. Reaching here means that early gate fell through (no SD card /
	 * boot-to-OS sticky), so just continue the normal kernel boot below. This branch
	 * stays (as a no-op) only so the AYANEO_GBA #elif below does not fire for the SD
	 * build, which also defines AYANEO_GBA.
	 */
#elif defined(AYANEO_GBC) || defined(AYANEO_GBA)
	/*
	 * Experiment: instead of booting the kernel, hand the panel to the GBC/GBA
	 * emulator and run it forever. The boot animation has already played and
	 * been stopped above.
	 */
	{
		/* Run the emulator instead of the kernel. (Charger-insert offline
		 * charging is handled at platform init in kernel_charging_boot.) */
		extern void ayaneo_gbc_start(void);
		ayaneo_gbc_start();
		for (;;)
			thread_sleep(1000);
	}
#endif

	int i;
	void (*entry)(unsigned, unsigned, unsigned *) = kernel;
	void *kernel_target_addr = kernel;
	unsigned int lk_t = 0;
	unsigned int pl_t = 0;
	unsigned int boot_reason = 0;
	char *ptr;
	char spare[FDT_SPARE_SIZE],	/* SPARE_SIZE = BUFF_SIZE + CHCKER_SIZE */
	     *buf 	= spare,
		*checker 	= (spare + FDT_BUFF_SIZE);
#ifdef KERNEL_DECOMPRESS_SIZE
	int decompress_outbuf_size = KERNEL_DECOMPRESS_SIZE;
#else
#error KERNEL_DECOMPRESS_SIZE must be defined!
#endif
	unsigned int zimage_size = 0;
	u32 seed[2];
	const void *seedp;
	int seed_len;
	uint32_t kernel_load_addr;

	kernel_load_addr = get_kernel_addr();
	if (g_is_64bit_kernel) {
		zimage_size = get_kernel_real_sz();

		pal_log_info("64 bits kernel\n");
		pal_log_err("kernel real kernel_sz=0x%08x\n", zimage_size);

		if ((uint32_t)kernel_target_addr & 0x7FFFF) {
			panic("64 bit kernel can't boot at 0x%08x\n",
					(uint32_t)kernel_target_addr);
		}
		pal_log_info("zimage_size=0x%08x, zimage_size=0x%08x\n",
				zimage_size, zimage_size);
		pal_log_info("decompress kernel image...\n");

		/* for 64bit decompreesed size.
		 * LK start: 0x41E00000, Kernel Start: 0x40080000
		 * Max is 0x41E00000 - 0x40080000 = 0x1D80000.
		 * using 0x1C00000=28MB for decompressed kernel image size */
		if (decompress_kernel((unsigned char *)(kernel_load_addr),
				      (void *)kernel_target_addr, (int)zimage_size,
				      (int)decompress_outbuf_size)) {
			panic("decompress kernel image fail!!!\n");
		}
#if defined(ARQOS_LOADER)
		{	/* arqos.c: an arqOS kernel runs from a 2 MB aligned base */
			extern void *arqos_kernel_entry(void *kernel);
			entry = arqos_kernel_entry(kernel_target_addr);
		}
		ARQOS_MARK(10);
#endif
	} else {
		pal_log_info("32 bits kernel\n");
		zimage_size = get_kernel_real_sz();
		memcpy(kernel_target_addr, (void *)kernel_load_addr, zimage_size);
		wake_up_iothread();
		wait_for_iothread();
	}
	strncpy(checker, FDT_BUFF_END, FDT_CHECKER_SIZE - 1);
	checker[FDT_CHECKER_SIZE - 1] = '\0';

	if (dtb_dconfig_overlay(fdt) == FALSE) {
		panic("dconfig DT overlay failed, system not bootable\n");
	}
	ARQOS_MARK(11);

	extern int target_fdt_jtag(void *fdt)__attribute__((weak));
	if (target_fdt_jtag)
		target_fdt_jtag(fdt);

	extern int target_fdt_model(void *fdt)__attribute__((weak));
	if (target_fdt_model)
		target_fdt_model(fdt);

	extern int target_fdt_cpus(void *fdt)__attribute__((weak));
	if (target_fdt_cpus)
		target_fdt_cpus(fdt);

	load_images(g_boot_mode);
	ARQOS_MARK(12);

#ifdef MTK_SECURITY_ANTI_ROLLBACK
#ifdef MTK_OTP_FRAMEWORK_V2
		if (g_boot_mode == NORMAL_BOOT || g_boot_mode == RECOVERY_BOOT) {
			ret = sec_otp_ver_update(g_boot_mode);
		}
#else
		if (g_boot_mode == NORMAL_BOOT) {
			ret = sec_otp_ver_update(g_boot_mode);
			imgver_not_sync_warning(g_boot_arg->pl_imgver_status, ret);
		}
#endif
#endif

	extern int setup_mem_property_use_mblock_info(dt_dram_info *,
			size_t) __attribute__((weak));
	if (setup_mem_property_use_mblock_info) {
		ret = setup_mem_property_use_mblock_info(
			      &mem_reg_property[0],
			      sizeof(mem_reg_property) / sizeof(dt_dram_info));
		if (ret) {
			PAL_ASSERT(0);
			return FALSE;
		}
	} else {
		for (i = 0; i < g_nr_bank; ++i) {
			unsigned int fb_size = (i == g_nr_bank - 1) ? g_fb_size : 0;

#ifndef MTK_LM_MODE
			mem_reg_property[i].start_hi = cpu_to_fdt32(0);
			mem_reg_property[i].start_lo = cpu_to_fdt32(bi_dram[i].start);
			mem_reg_property[i].size_hi = cpu_to_fdt32(0);
			mem_reg_property[i].size_lo = cpu_to_fdt32(bi_dram[i].size - fb_size);

#else
			mem_reg_property[i].start_hi = cpu_to_fdt32(bi_dram[i].start >> 32);
			mem_reg_property[i].start_lo = cpu_to_fdt32(bi_dram[i].start);
			mem_reg_property[i].size_hi = cpu_to_fdt32((bi_dram[i].size - fb_size) >> 32);
			mem_reg_property[i].size_lo = cpu_to_fdt32(bi_dram[i].size - fb_size);

#endif
			pal_log_info(" mem_reg_property[%d].start_hi = 0x%08X\n", i,
				mem_reg_property[i].start_hi);
			pal_log_info(" mem_reg_property[%d].start_lo = 0x%08X\n", i,
				mem_reg_property[i].start_lo);
			pal_log_info(" mem_reg_property[%d].size_hi = 0x%08X\n", i,
				mem_reg_property[i].size_hi);
			pal_log_info(" mem_reg_property[%d].size_lo = 0x%08X\n", i,
				mem_reg_property[i].size_lo);
		}
	}

	extern int set_fdt_emi_info(void *fdt)__attribute((weak));
	if (set_fdt_emi_info) {
		ret = set_fdt_emi_info(fdt);
		if (ret)
			pal_log_err("ERROR: EMI info incorrect\n");
	}

	extern int target_fdt_dram_dummy_read(void *fdt,
					      unsigned int rank_num)__attribute__((weak));
	if (target_fdt_dram_dummy_read) {
		ret = target_fdt_dram_dummy_read(fdt, g_nr_bank);
		if (ret)
			pal_log_err("ERROR: DRAM dummy read address incorrect\n");
	}

	extern int set_fdt_dbg_info(void *fdt)__attribute__((weak));
	if (set_fdt_dbg_info) {
		ret = set_fdt_dbg_info(fdt);
		if (ret)
			pal_log_err("ERROR: debug info base and size incorrect\n");
	}
	/*
	 * if there is no memory node exist
	 * we will create a new one
	 */
#if defined(MBLOCK_LIB_SUPPORT) || defined(NEW_MEMORY_RESERVED_MODEL)
	{
		int nodeoffset;
		offset = fdt_path_offset(fdt, "/memory");
		if (offset < 0) {
			offset = fdt_path_offset(fdt, "/");
			if (offset < 0) {
				panic("ERROR: root node search failed , while(1)\n");
			}
			nodeoffset = fdt_add_subnode(fdt, offset, "memory");
			if (nodeoffset < 0) {
				panic("ERROR: add subnode memory failed, while(1)\n");
			} else {
				ret = fdt_setprop_string(fdt, nodeoffset, "device_type", "memory");
				pal_log_err("DTS:/memory node is not found create new memory node\n");
			}
		}
	}

	offset = fdt_path_offset(fdt, "/memory");
	if (offset < 0) {
		panic("ERROR: /memory node not exist, while(1)\n");
	}
#endif

	extern int get_mblock_num(void) __attribute__((weak));

#if defined(MBLOCK_LIB_SUPPORT)
#if	defined(MBLOCK_LIB_SUPPORT) && (MBLOCK_EXPAND(MBLOCK_LIB_SUPPORT) == MBLOCK_EXPAND(2))
	pal_log_err("PASS memory DTS node\n");
	ret = fdt_setprop(fdt, offset, "reg", mem_reg_property, sizeof(dt_dram_info));
#else
	pal_log_err("PASS memory DTS node\n");
	ret = fdt_setprop(fdt, offset, "reg", mem_reg_property,
			  ((int)get_mblock_num ? get_mblock_num() : g_nr_bank) * sizeof(dt_dram_info));
#endif
#else
#if defined(NEW_MEMORY_RESERVED_MODEL)
	pal_log_err("PASS memory DTS node\n");
	ret = fdt_setprop(fdt, offset, "reg", mem_reg_property,
			  ((int)get_mblock_num ? get_mblock_num() : g_nr_bank) * sizeof(dt_dram_info));
#endif
#endif
	if (ret) {
		assert(0);
		return FALSE;
	}

	if (platform_atag_append) {
		ret = platform_atag_append(fdt);
		if (ret) {
			assert(0);
			return FALSE;
		}
	}
#ifdef MBLOCK_LIB_SUPPORT
	ret = fdt_memory_append(fdt);
	ARQOS_MARK(13);
	if (ret) {
		assert(0);
		return FALSE;
	}
#endif

#if defined(MTK_GOOGLE_TRUSTY_SUPPORT)
	ret = trusty_dts_append(fdt);
	if (ret) {
		assert(0);
		return FALSE;
	}
#endif

	offset = fdt_path_offset(fdt, "/chosen");
	ret = fdt_setprop_cell(fdt, offset, "linux,initrd-start",
			       (unsigned int) ramdisk);
	if (ret) {
		assert(0);
		return FALSE;
	}
	ret = fdt_setprop_cell(fdt, offset, "linux,initrd-end",
			       (unsigned int)ramdisk + ramdisk_sz);
	if (ret) {
		assert(0);
		return FALSE;
	}

	ptr = (char *)target_atag_boot((unsigned *)buf);
	ret = fdt_setprop(fdt, offset, "atag,boot", buf, ptr - buf);
	if (ret) {
		assert(0);
		return FALSE;
	}

	seedp = fdt_getprop(fdt, offset, "kaslr-seed", &seed_len);
	/* get random kaslr-seed if it is defined in the dtb */
	if (seedp) {
		if (seed_len != sizeof(u64)) {
			pal_log_err("incorrect kaslr-seed length=%d\n",
				seed_len);
			assert(0);
			return FALSE;
		}
#ifdef MTK_SECURITY_SW_SUPPORT
		get_rnd(&seed[0]);
		get_rnd(&seed[1]);
#else
		seed[0] = seed[1] = 0;
#endif
		ret = fdt_setprop(fdt, offset, "kaslr-seed", seed, seed_len);
		if (ret) {
			assert(0);
			return FALSE;
		}
	}

#if defined(MTK_DLPT_SUPPORT)
	ptr = (char *)target_atag_imix_r((unsigned *)buf);
	ret = fdt_setprop(fdt, offset, "atag,imix_r", buf, ptr - buf);
	if (ret) {
		assert(0);
		return FALSE;
	}
#endif
	snprintf(buf, FDT_BUFF_SIZE, "%d", fg_swocv_v);
	ptr = buf + strlen(buf);
	ret = fdt_setprop(fdt, offset, "atag,fg_swocv_v", buf, ptr - buf);
	pal_log_err("fg_swocv_v buf [%s], [0x%x:0x%x:%d]\n", buf, (unsigned)buf,
		(unsigned)ptr, ptr - buf);

	snprintf(buf, FDT_BUFF_SIZE, "%d", fg_swocv_i);
	ptr = buf + strlen(buf);
	ret = fdt_setprop(fdt, offset, "atag,fg_swocv_i", buf, ptr - buf);
	pal_log_err("fg_swocv_i buf [%s], [0x%x:0x%x:%d]\n", buf, (unsigned)buf,
		(unsigned)ptr, ptr - buf);

	snprintf(buf, FDT_BUFF_SIZE, "%d", shutdown_time);
	ptr = buf + strlen(buf);
	ret = fdt_setprop(fdt, offset, "atag,shutdown_time", buf, ptr - buf);
	pal_log_err("shutdown_time buf [%s], [0x%x:0x%x:%d]\n", buf,
		(unsigned)buf, (unsigned)ptr, ptr - buf);

	ram_console_dts_written(fdt);

	snprintf(buf, FDT_BUFF_SIZE, "%d", boot_voltage);
	ptr = buf + strlen(buf);
	ret = fdt_setprop(fdt, offset, "atag,boot_voltage", buf, ptr - buf);
	pal_log_err("boot_voltage buf [%s], [0x%x:0x%x:%d]\n", buf, (unsigned)buf,
		(unsigned)ptr, ptr - buf);

	snprintf(buf, FDT_BUFF_SIZE, "%d", two_sec_reboot);
	ptr = buf + strlen(buf);
	ret = fdt_setprop(fdt, offset, "atag,two_sec_reboot", buf, ptr - buf);
	pal_log_err("boot_voltage buf [%s], [0x%x:0x%x:%d]\n", buf, (unsigned)buf,
		(unsigned)ptr, ptr - buf);

	ptr = (char *)target_atag_mem((unsigned *)buf);
	ret = fdt_setprop(fdt, offset, "atag,mem", buf, ptr - buf);
	if (ret) {
		assert(0);
		return FALSE;
	}

	if (target_atag_partition_data) {
		ptr = (char *)target_atag_partition_data((unsigned *)buf);
		if (ptr != buf) {
			ret = fdt_setprop(fdt, offset, "atag,mem", buf, ptr - buf);
			if (ret) {
				assert(0);
				return FALSE;
			}
		}
	}
#if !(defined(MTK_UFS_SUPPORT) || defined(MTK_EMMC_SUPPORT))
	if (target_atag_nand_data) {
		ptr = (char *)target_atag_nand_data((unsigned *)buf);
		if (ptr != buf) {
			ret = fdt_setprop(fdt, offset, "atag,mem", buf, ptr - buf);
			if (ret) {
				assert(0);
				return FALSE;
			}
		}
	}
#endif
	extern unsigned int *target_atag_vcore_dvfs(unsigned * ptr)__attribute__((
				weak));
	if (target_atag_vcore_dvfs) {
		ptr = (char *)target_atag_vcore_dvfs((unsigned *)buf);
		ret = fdt_setprop(fdt, offset, "atag,vcore_dvfs", buf, ptr - buf);
		if (ret) {
			assert(0);
			return FALSE;
		}
	} else
		pal_log_err("Not Support VCORE DVFS\n");

	//some platform might not have this function, use weak reference for
	extern unsigned *target_atag_dfo(unsigned * ptr)__attribute__((weak));
	if (target_atag_dfo) {
		ptr = (char *)target_atag_dfo((unsigned *)buf);
		ret = fdt_setprop(fdt, offset, "atag,dfo", buf, ptr - buf);
		if (ret) {
			assert(0);
			return FALSE;
		}
	}

	if (g_boot_mode == META_BOOT || g_boot_mode == ADVMETA_BOOT ||
	    g_boot_mode == ATE_FACTORY_BOOT || g_boot_mode == FACTORY_BOOT) {
		ptr = (char *)target_atag_meta((unsigned *)buf);
		ret = fdt_setprop(fdt, offset, "atag,meta", buf, ptr - buf);
		if (ret) {
			assert(0);
			return FALSE;
		}
		unsigned int meta_com_id = g_boot_arg->meta_com_id;
		if (g_boot_mode == META_BOOT) {
			int adb = !(meta_com_id & 0x0001);
			int elt = !!(meta_com_id & 0x0004);

			if (!adb && !elt) {
				/*only META*/
				cmdline_append("androidboot.usbconfig=1");
			} else if (adb && !elt) {
				/*META + ADB*/
				cmdline_append("androidboot.usbconfig=0");
			} else if (!adb && elt) {
				/*META + ELT*/
				cmdline_append("androidboot.usbconfig=2");
			} else {
				/*META + ELT + ADB*/
				cmdline_append("androidboot.usbconfig=3");
			}
		} else {
			int adb = !(meta_com_id & 0x0001);
			if (!adb) {
				cmdline_append("androidboot.usbconfig=1");
			} else {
				cmdline_append("androidboot.usbconfig=0");
			}
		}
		if (g_boot_mode == META_BOOT || g_boot_mode == ADVMETA_BOOT) {
			snprintf(tmpbuf, TMPBUF_SIZE, "androidboot.init_rc=%s", META_INIT_RC);
			cmdline_append(tmpbuf);

			if ((meta_com_id & 0x0002) != 0)
				cmdline_append("androidboot.mblogenable=0");

			else
				cmdline_append("androidboot.mblogenable=1");
		} else {
			snprintf(tmpbuf, TMPBUF_SIZE, "androidboot.init_rc=%s", FACTORY_INIT_RC);
			cmdline_append(tmpbuf);
		}
	}

	ptr = (char *)target_atag_devinfo_data((unsigned *)buf);
	ret = fdt_setprop(fdt, offset, "atag,devinfo", buf, ptr - buf);
	if (ret) {
		assert(0);
		return FALSE;
	}

#ifndef MACH_FPGA_NO_DISPLAY
	ptr = (char *)target_atag_videolfb((unsigned *)buf, FDT_BUFF_SIZE);
	ret = fdt_setprop(fdt, offset, "atag,videolfb", buf, ptr - buf);
	if (ret) {
		assert(0);
		return FALSE;
	}

#if (MTK_DUAL_DISPLAY_SUPPORT == 2)
	ptr = (char *)target_atag_ext_videolfb((unsigned *)buf);
	ret = fdt_setprop(fdt, offset, "atag,ext_videolfb", buf, ptr - buf);
	if (ret) {
		assert(0);
		return FALSE;
	}
#endif
#else

	extern int mt_disp_config_frame_buffer(void *fdt)__attribute__((weak));
	if (mt_disp_config_frame_buffer)
		ret = mt_disp_config_frame_buffer(fdt);

#endif

	extern int lastpc_decode(void *fdt)__attribute__((weak));
	if (lastpc_decode) {
		ret = lastpc_decode(fdt);
		if (ret) {
			assert(0);
			return FALSE;
		}
	}

	if (target_atag_mdinfo) {
		ptr = (char *)target_atag_mdinfo((unsigned *)buf);
		ret = fdt_setprop(fdt, offset, "atag,mdinfo", buf, ptr - buf);
		if (ret) {
			assert(0);
			return FALSE;
		}
	} else
		pal_log_err("DFO_MODEN_INFO Only support in MT6582/MT6592\n");

	ccci_update_lk_arg_info_to_dt(buf, fdt, offset);

	extern unsigned int *target_atag_ptp(unsigned * ptr)__attribute__((weak));
	if (target_atag_ptp) {
		ptr = (char *)target_atag_ptp((unsigned *)buf);
		ret = fdt_setprop(fdt, offset, "atag,ptp", buf, ptr - buf);
		if (ret) {
			assert(0);
			return FALSE;
		} else
			pal_log_err("Create PTP DT OK\n");
	} else
		pal_log_err("PTP_INFO Only support in MT6795\n");

#ifdef KONKR_BLOCK
	{	/* atag,masp from ROM_INFO version 2, as the Block's stock LK builds it */
		extern unsigned *block_atag_masp(unsigned *ptr);
		ptr = (char *)block_atag_masp((unsigned *)buf);
		ret = fdt_setprop(fdt, offset, "atag,masp", buf, ptr - buf);
		if (ret) {
			assert(0);
			return FALSE;
		}
	}
	if (0) {
#else
	if (target_atag_masp_data) {
#endif
		ptr = (char *)target_atag_masp_data((unsigned *)buf);
		ret = fdt_setprop(fdt, offset, "atag,masp", buf, ptr - buf);
		if (ret) {
			assert(0);
			return FALSE;
		} else
			pal_log_err("create masp atag OK\n");
	}
#ifndef KONKR_BLOCK
	else
		pal_log_err("masp atag not support in this platform\n");
#endif

	/*
	 * AYANEO Pocket Air Mini: set /chosen/tee_reserved_mem from the boot args.
	 * The fork's mt6785 has no target_atag_tee, so this was left "not supported"
	 * - and without it the kernel's GenieZone/trusty driver can't set up its SMC
	 * shared memory ("GZ SMC version(0) ... Failed to init smc number table"),
	 * so the TEE keymaster is unavailable and vold reboots to format /data.
	 * The stock LK sets this property as {start_lo, start_hi, size_lo, size_hi}
	 * from g_boot_arg->tee_reserved_mem; replicate it exactly.
	 */
	{
		unsigned int tee_mem[4];

		/*
		 * Write raw native (little-endian) values, NOT cpu_to_fdt32. The
		 * kernel reads tee_reserved_mem natively, and the stock LK writes it
		 * raw too - dtc then displays it byte-swapped, e.g. our 0xbfe00000
		 * shows as <0xe0bf ...> which is exactly what the stock DTB shows.
		 */
		tee_mem[0] = (unsigned int)(g_boot_arg->tee_reserved_mem.start);
		tee_mem[1] = (unsigned int)(g_boot_arg->tee_reserved_mem.start >> 32);
		tee_mem[2] = (unsigned int)(g_boot_arg->tee_reserved_mem.size);
		tee_mem[3] = (unsigned int)(g_boot_arg->tee_reserved_mem.size >> 32);
		ret = fdt_setprop(fdt, offset, "tee_reserved_mem", tee_mem, sizeof(tee_mem));
		if (ret) {
			assert(0);
			return FALSE;
		}
		pal_log_err("tee_reserved_mem set (0x%llx, 0x%llx)\n",
			    (unsigned long long)g_boot_arg->tee_reserved_mem.start,
			    (unsigned long long)g_boot_arg->tee_reserved_mem.size);
	}

	extern unsigned int *target_atag_isram(unsigned * ptr)__attribute__((weak));
	if (target_atag_isram) {
		ptr = (char *)target_atag_isram((unsigned *)buf);
		ret = fdt_setprop(fdt, offset, "non_secure_sram", buf, ptr - buf);
		if (ret) {
			assert(0);
			return FALSE;
		}
	} else
		pal_log_err("non_secure_sram not supported\n");

	/*
	 * AYANEO Pocket Air Mini: this device boots from eMMC. vold/init pick the
	 * runtime fstab by androidboot.fstab_suffix. The stock/binary-patched LK sets
	 * it to "emmc" so /data is mounted via fstab.emmc, whose fileencryption is
	 * plain "aes-256-xts:aes-256-cts:v2" (fscrypt policy flags 0x2). Without the
	 * suffix, init falls back to fstab.${ro.hardware} = fstab.mt6785, whose
	 * fileencryption is "...v2+inlinecrypt_optimized" and adds the fscrypt
	 * IV_INO_LBLK_64 flag (0x8 -> policy flags 0xa). The existing /data was
	 * encrypted with flags 0x2, so init rejects the 0xa policy ("directory
	 * already has a different encryption policy") and vold reboots to format.
	 * The FBE key itself (d0a46c5f...) is identical either way - only the policy
	 * flags differ - so setting the suffix here restores parity and preserves the
	 * encrypted userdata. Confirmed on-device: ro.boot.fstab_suffix=emmc,
	 * ro.hardware=mt6785.
	 */
#if !defined(KONKR_BLOCK)
	cmdline_append("androidboot.fstab_suffix=emmc");
#endif
	/* The Konkr Block has only fstab.mt6768 / fstab.mt8786 and its stock LK sets no suffix:
	 * init picks fstab.${ro.hardware} as it always has there. */

	/*
	 * AYANEO Pocket Air Mini: match the stock/binary-patched LK's ramoops
	 * (pstore) cmdline so last_kmsg / pmsg / console-ramoops land in the same
	 * reserved region the kernel's ramoops node expects. These are the fixed
	 * pstore carve-out values for this board (the LK reserves 0x4d010000/0xe0000
	 * as pstore, see the mblock-reserved-memory append), identical to what stock
	 * puts on the kernel command line.
	 */
	cmdline_append("ramoops.mem_address=0x4d010000 ramoops.mem_size=0xe0000 ramoops.pmsg_size=0x10000 ramoops.console_size=0x40000");

	if (!has_set_p2u) {
		switch (eBuildType) {
		case BUILD_TYPE_USER:
			/*
			 * AYANEO: kernel UART logging. Release/GammaOS ships silent (stock
			 * behaviour, and the UART console noticeably slows the device). The
			 * AYANEO_DEBUG_LOGGING build turns the UART on and adds
			 * ignore_loglevel, because the base bootargs carry loglevel=0 so only
			 * panics would otherwise reach the console.
			 */
#ifdef AYANEO_DEBUG_LOGGING
			cmdline_append("printk.disable_uart=0 mtk_printk_ctrl.disable_uart=0 ignore_loglevel");
#elif defined(KONKR_BLOCK)
			cmdline_append("mtk_printk_ctrl.disable_uart=1");	/* the stock LK's token only */
#else
			cmdline_append("printk.disable_uart=1 mtk_printk_ctrl.disable_uart=1");
#endif
			break;

		case BUILD_TYPE_USERDEBUG:
			if ((g_boot_mode == META_BOOT) && is_meta_log_disable &&
#ifdef LOG_STORE_SUPPORT
			    (is_meta_log_disable() == 1) && (g_boot_arg->log_dynamic_switch == 0))
#else
			    (is_meta_log_disable() == 1))
#endif
				cmdline_append("printk.disable_uart=1 slub_debug=O");
#ifdef LOG_STORE_SUPPORT
			else if (boot_ftrace && g_boot_arg->log_dynamic_switch == 0)
#else
			else if (boot_ftrace)
#endif
				cmdline_append("printk.disable_uart=1 slub_debug=-");
			else
				cmdline_append("printk.disable_uart=0");
			break;

		case BUILD_TYPE_ENG:
			if ((g_boot_mode == META_BOOT) && is_meta_log_disable &&
			    (is_meta_log_disable() == 1))
				cmdline_append("printk.disable_uart=1 slub_debug=O");
			else
				cmdline_append("printk.disable_uart=0 ddebug_query=\"file *mediatek* +p ; file *gpu* =_\"");
			break;

		default:
			assert(0);
			break;
		}

		/*Append pre-loader boot time to kernel command line*/
		pl_t = g_boot_arg->boot_time;
#ifdef KONKR_BLOCK	/* the Block gives these in /bootprof (block_fdt_parity) */
		lk_t = ((unsigned int)get_timer(boot_time));
#else
		snprintf(tmpbuf, TMPBUF_SIZE, "%s%d", "bootprof.pl_t=", pl_t);
		cmdline_append(tmpbuf);
		/*Append lk boot time to kernel command line*/
		lk_t = ((unsigned int)get_timer(boot_time));
		snprintf(tmpbuf, TMPBUF_SIZE, "%s%d", "bootprof.lk_t=", lk_t);
		cmdline_append(tmpbuf);

		if (logo_lk_t != 0) {
			snprintf(tmpbuf, TMPBUF_SIZE, "%s%d", "bootprof.logo_t=", logo_lk_t);
			cmdline_append(tmpbuf);
		}
#endif

		PROFILING_PRINTF("1st logo takes %d ms", logo_lk_t);
		PROFILING_PRINTF("boot_time takes %d ms", lk_t);
	}
	/*Append pre-loader boot reason to kernel command line*/
#ifdef MTK_KERNEL_POWER_OFF_CHARGING
	if (g_boot_reason_change)
		boot_reason = BR_WDT_BY_PASS_PWK;

	else
#endif
	{
		boot_reason = g_boot_arg->boot_reason;
	}

	/* Append androidboot.serialno=xxxxyyyyzzzz in cmdline */
	snprintf(tmpbuf, TMPBUF_SIZE, "%s%s", "androidboot.serialno=", sn_buf);
	cmdline_append(tmpbuf);

	get_reboot_reason(boot_reason);

	extern unsigned int *target_commandline_force_gpt(char *cmd)__attribute__((
				weak));
	if (target_commandline_force_gpt)
		target_commandline_force_gpt((char *)cmdline_get());

	extern void ccci_append_tel_fo_setting(char *cmdline)__attribute__((weak));
	if (ccci_append_tel_fo_setting)
		ccci_append_tel_fo_setting((char *)cmdline_get());

	if (eBuildType == BUILD_TYPE_ENG)
		cmdline_append("initcall_debug=1");

	extern int dfd_set_base_addr(void *fdt)__attribute__((weak));
	if (dfd_set_base_addr) {
		ret = dfd_set_base_addr(fdt);
		if (ret)
			pal_log_err("[DFD] failed to get base address (%d)\n", ret);
	}

	extern unsigned int get_usb2jtag(void) __attribute__((weak));
	extern unsigned int set_usb2jtag(unsigned int en)  __attribute__((weak));
	if (get_usb2jtag) {
		if (get_usb2jtag() == 1)
			cmdline_append("usb2jtag_mode=1");
		else
			cmdline_append("usb2jtag_mode=0");
	}

	check_hibernation();

	/*DTS memory will be modified during lk boot process
	 * so we need to put the cmdline in the last mile*/
	mrdump_append_cmdline(fdt);

#if 0
	ptr = (char *)target_atag_commandline((u8 *)buf, FDT_BUFF_SIZE,
					      (const char *)cmdline_get());
	ret = fdt_setprop(fdt, offset, "atag,cmdline", buf, ptr - buf);
	ARQOS_MARK(14);
	if (ret) {
		assert(0);
		return FALSE;
	}
#else

	dprintf(INFO, "target_atag_commandline skip for not used\n"); //skip copy atag for kernel not used

#endif
	/* send kernel the dtbo_idx upon overlay success */
	snprintf(tmpbuf, TMPBUF_SIZE, "androidboot.dtb_idx=0 androidboot.dtbo_idx=%d", get_dtbo_index());
	cmdline_append(tmpbuf);
#ifdef BOOT_TRACE
	{	/* the arguments an oem tryboot:... attempt asked for */
		extern const char *boot_trace_extra_args(void);
		const char *extra = boot_trace_extra_args();
		if (extra[0]) {
			pal_log_err("[TRACE] extra kernel arguments: %s\n", extra);
			cmdline_append(extra);
		}
	}
#endif

#ifdef VENDOR_BOOT_SUPPORT
	if (get_header_version() >= 3) {
		/* androidboot.* settings go to the kernel as the bootconfig block at the end of the
		 * initrd; the command line keeps the rest and gains "bootconfig" */
		static char bc_cmdline[CMDLINE_LEN];
		int bc_len, chosen;

		strncpy(bc_cmdline, cmdline_get(), CMDLINE_LEN - 1);
		bc_cmdline[CMDLINE_LEN - 1] = '\0';
		bc_len = bootconfig_attach(bc_cmdline, CMDLINE_LEN, (uint8_t *)ramdisk + ramdisk_sz,
					   BOOTCONFIG_ROOM);
		if (bc_len < 0)
			panic("bootconfig does not fit\n");
		cmdline_replace(bc_cmdline);
		ramdisk_sz += bc_len;
		chosen = fdt_path_offset(fdt, "/chosen");
		ret = fdt_setprop_cell(fdt, chosen, "linux,initrd-end",
				       (unsigned int)ramdisk + ramdisk_sz);
		if (ret) {
			assert(0);
			return FALSE;
		}
		offset = chosen;
		pal_log_err("bootconfig: %d bytes after the ramdisks\n", bc_len);
#ifdef BOOT_TRACE
		{	/* the block as the kernel gets it (text, then a 12-byte trailer) */
			const char *bc = (const char *)ramdisk + ramdisk_sz - bc_len;
			char line[160];
			int i, n = 0;

			for (i = 0; i < bc_len - 12; i++) {
				if (bc[i] == '\n' || bc[i] == '\0' || n == (int)sizeof(line) - 1) {
					line[n] = '\0';
					if (n)
						pal_log_err("[TRACE] bootconfig: %s\n", line);
					n = 0;
					if (bc[i] == '\n' || bc[i] == '\0')
						continue;
				}
				line[n++] = bc[i];
			}
		}
#endif
	}
#endif

	ret = fdt_setprop_string(fdt, offset, "bootargs", (char *)cmdline_get());
	ARQOS_MARK(15);
	if (ret) {
		assert(0);
		return FALSE;
	}

	extern int *target_fdt_firmware(void *fdt, char *serialno)__attribute__((weak));
	if (target_fdt_firmware)
		target_fdt_firmware(fdt, sn_buf);

	/* This depends on target_fdt_firmware, must after target_fdt_firmware */
	ccci_update_md_opt_to_fdt_firmware(fdt);

	/* Return the mb before stepping into kernel */
	mboot_free_bootimg_from_mblock();
	mboot_free_lk_scratch_from_mblock();
	mt_free_logo_from_mblock();
	mrdump_reserve_memory();

#if defined(MBLOCK_LIB_SUPPORT)
#if	defined(MBLOCK_LIB_SUPPORT) && (MBLOCK_EXPAND(MBLOCK_LIB_SUPPORT) == MBLOCK_EXPAND(2))
	/* this should be proper place for mblock memory santiy check*/
	ret = mblock_sanity_check(fdt, &g_boot_arg->mblock_info,
				  &g_boot_arg->orig_dram_info);
	if (ret) {
		assert(0);
		return FALSE;
	}

	ret = mblock_reserved_append(fdt);
	ARQOS_MARK(16);
	if (ret) {
		assert(0);
		return FALSE;
	}
#ifdef VENDOR_BOOT_SUPPORT
	{	/* Android 12 kernels: /debug-kinfo on the preloader's reserved block */
		extern int fdt_debug_kinfo_append(void *fdt);
		ret = fdt_debug_kinfo_append(fdt);
		if (ret)
			pal_log_err("debug-kinfo node: %d\n", ret);
	}
#endif
#endif
#endif

	ccci_create_MD_attr_dt_node(fdt);

#ifdef KONKR_BLOCK
	{
		extern int block_fdt_parity(void *fdt, unsigned int pl_t, unsigned int lk_t,
					    unsigned int logo_t);
		ret = block_fdt_parity(fdt, g_boot_arg->boot_time, (unsigned int)get_timer(boot_time),
				       logo_lk_t);
		if (ret)
			pal_log_err("[parity] /chosen not found (%d)\n", ret);
	}
#endif
#ifdef BOOT_TRACE
	{	/* oem tryboot:lk.dtoff=<node path>[,<node path>...]: those nodes are handed to the
		 * kernel disabled, to take one device out of a boot attempt */
		extern const char *boot_trace_extra_args(void);
		const char *a = strstr(boot_trace_extra_args(), "lk.dtoff=");

		if (a) {
			char path[96];
			unsigned int n;

			a += 9;
			while (*a && *a != ' ') {
				for (n = 0; *a && *a != ' ' && *a != ',' && n < sizeof(path) - 1; a++)
					path[n++] = *a;
				path[n] = '\0';
				if (*a == ',')
					a++;
				offset = fdt_path_offset(fdt, path);
				if (offset >= 0 && fdt_setprop_string(fdt, offset, "status", "disabled") == 0)
					pal_log_err("[TRACE] %s disabled for this boot\n", path);
				else
					pal_log_err("[TRACE] %s: no such node\n", path);
			}
		}
	}
#endif
	ret = fdt_pack(fdt);
	ARQOS_MARK(17);
	if (ret) {
		assert(0);
		return FALSE;
	}

	pal_log_err("booting linux @ %p, ramdisk @ %p (%d)\n",
		kernel, ramdisk, ramdisk_sz);

	if (strncmp(checker, FDT_BUFF_END, FDT_CHECKER_SIZE) != 0) {
		pal_log_err("ERROR: fdt buff overflow\n");
		assert(0);
		return FALSE;
	}
	/*Prevent the system jumps to Kernel if we unplugged Charger/USB before*/
	if (kernel_charging_boot) {
		if (kernel_charging_boot() == -1) {
			pal_log_err(
				"[%s] Unplugged Usb/Charger in Kernel Charging Mode Before Jumping to Kernel, Power Off\n",
				__func__);
#ifndef NO_POWER_OFF
#ifdef MTK_PMIC_POWER_OFF
			mt_power_off();
#else
			mt6575_power_off();
#endif
#endif
		}
		if (kernel_charging_boot() == 1) {
			if (pmic_detect_powerkey()) {
				pal_log_err(
					"[%s] PowerKey Pressed in Kernel Charging Mode Before Jumping to Kernel, Reboot Os\n",
					__func__);
				//mt65xx_backlight_off();
				//mt_disp_power(0);
				mtk_arch_reset(1);
			}
		}
	}

#ifdef BOOT_TRACE
	{	/* oem tryboot:lk.nodisp - the display engine stopped before the kernel takes over */
		extern const char *boot_trace_extra_args(void);
		extern void mt_disp_power(BOOL on);
		if (strstr(boot_trace_extra_args(), "lk.nodisp")) {
			pal_log_err("[TRACE] display powered off before the kernel\n");
			mt_disp_power(FALSE);
		}
	}
	{	/* a hang from here to the kernel's own watchdog driver ends in a warm reset, which keeps
		 * this log in DRAM for oem trace */
		extern void mtk_wdt_arm(unsigned int seconds);
		extern void boot_trace_save_now(const char *milestone);
		{	/* the interrupt polarity inversion the kernel inherits (MCUCFG 0xA650, one bit per
			 * SPI) and the I2C0 controller's interrupt state: I2C0 (SPI 105, register 3 bit 9)
			 * storms CPU 0 as soon as the kernel enables it */
			unsigned int r;
			for (r = 0; r < 7; r++)
				dprintf(CRITICAL, "[TRACE] INT_POL_CTL%u = 0x%08x\n", r,
					*(volatile unsigned int *)(0x0C53A650u + r * 4));
			{	/* every I2C controller (one shared clock), and the infracfg clock gates */
				static const unsigned int base[9] = { 0x11007000, 0x11008000, 0x11009100,
					0x1100F100, 0x11011100, 0x11016000, 0x1100D000, 0x11004000, 0x11005000 };
				static const unsigned int cg[4] = { 0x10001090, 0x10001094, 0x100010AC, 0x100010C8 };
				unsigned int k;
				for (k = 0; k < 9; k++)
					dprintf(CRITICAL, "[TRACE] I2C%u INTR_MASK 0x%x INTR_STAT 0x%x CONTROL 0x%x\n", k,
						*(volatile unsigned int *)(base[k] + 0x08),
						*(volatile unsigned int *)(base[k] + 0x0C),
						*(volatile unsigned int *)(base[k] + 0x10));
				static const unsigned int dma[9] = { 0x11000080, 0x11000100, 0x11000180,
					0x11000300, 0x11000400, 0x11000580, 0x11000600, 0x11000680, 0x11000800 };
				for (k = 0; k < 4; k++)
					dprintf(CRITICAL, "[TRACE] infracfg CG status 0x%08x = 0x%08x\n", cg[k],
						*(volatile unsigned int *)cg[k]);
				for (k = 0; k < 9; k++)
					dprintf(CRITICAL, "[TRACE] I2C%u DMA INT_FLAG 0x%x INT_EN 0x%x EN 0x%x CON 0x%x\n", k,
						*(volatile unsigned int *)(dma[k] + 0x00),
						*(volatile unsigned int *)(dma[k] + 0x04),
						*(volatile unsigned int *)(dma[k] + 0x08),
						*(volatile unsigned int *)(dma[k] + 0x18));
			}
		}
		{
			extern void mt_i2c_release_all(void);
			mt_i2c_release_all();	/* here too, so its log is in the copy below */
		}
		boot_trace_save_now("hand-off");
		{
			extern void boot_trace_save_fdt(const void *fdt, unsigned int size);
			boot_trace_save_fdt(fdt, fdt_totalsize(fdt));
		}
		{	/* the boot state records the kernel now: from here on there is no eMMC access */
			extern void boot_trace_mark(unsigned int flag);
			boot_trace_mark(0x8u);
		}
		LED_STAGE(10);	/* 10 blinks: handing over to the kernel */
		mtk_wdt_arm(30);
		pal_log_err("[TRACE] watchdog armed for the hand-off to the kernel\n");
	}
#endif
	ARQOS_MARK(18);
	enter_critical_section();
	/* do any platform specific cleanup before kernel entry */
	platform_uninit();
	ARQOS_MARK(19);
#ifdef HAVE_CACHE_PL310
	l2_disable();
#endif

	arch_disable_cache(UCACHE);
	arch_disable_mmu();
#if defined(ARQOS_LOADER)
	{ extern void arqos_step_mmu_off(unsigned int step); arqos_step_mmu_off(20); }
#endif

#ifndef MACH_FPGA
	extern void platform_sec_post_init(void)__attribute__((weak));
	if (platform_sec_post_init)
		platform_sec_post_init();
#endif
	pal_log_err("DRAM Rank :%d\n", g_nr_bank);
	for (i = 0; i < g_nr_bank; i++) {
#ifndef MTK_LM_MODE
		pal_log_err("DRAM Rank[%d] Start = 0x%x, Size = 0x%x\n", i,
			(unsigned int)bi_dram[i].start, (unsigned int)bi_dram[i].size);
#else
		pal_log_err("DRAM Rank[%d] Start = 0x%llx, Size = 0x%llx\n", i,
			bi_dram[i].start, bi_dram[i].size);
#endif
	}

#ifdef MBLOCK_LIB_SUPPORT
	mblock_show_info();
#endif

	cmdline_print();
	pal_log_err("lk boot time = %d ms\n", lk_t);
	pal_log_err("lk boot mode = %d\n", g_boot_mode);
	pal_log_err("lk boot reason = %d\n", boot_reason);
	pal_log_err("lk finished --> jump to linux kernel %s\n\n",
		g_is_64bit_kernel ? "64Bit" : "32Bit");

	/*
	 * Kick watchdog before leaving lk to avoid watchdog reset if
	 * kernel initialization has longer execution time.
	 *
	 * Of course watchdog will still be triggered if kernel hangs
	 * because watchdog is still alive.
	 */
	mtk_wdt_restart();

#ifdef USER_LOAD
	//For not intruding user load, print LK log in a whole here, when triggered.
	if (g_lk_final_log == RUNTIME_LOG_DEACTIVATED) {
		g_lk_final_log = RUNTIME_LOG_ACTIVATED;
		if (current_lk_buf_addr_get && current_buf_addr_get && current_buf_pl_lk_log_size_get) {
			*(u8 *)(current_buf_addr_get() + current_buf_pl_lk_log_size_get() - 1) = '\0';
			uart_puts((char *)current_lk_buf_addr_get());
		}
	}
#endif

#if WITH_GZ_RELOAD_MBLOCK_INFO
	update_mblock_info_to_gz();
#endif

	if (Debug_log_EMI_MPU)
		Debug_log_EMI_MPU();

#ifdef BOOT_TRACE
	{
		extern void boot_trace_mark(unsigned int flag);
		extern void boot_trace_guard_stop(void);
		boot_trace_guard_stop();
		boot_trace_mark(0x8u);
	}
#endif
#if defined(ARQOS_LOADER)
	{	/* arqos.c: an arqOS boot got as far as the kernel (the MMU is off: written directly) */
		extern void arqos_step_mmu_off(unsigned int step);
		arqos_step_mmu_off(8);
	}
#endif
	if (g_is_64bit_kernel) {
		lk_jump64((u32)entry, (u32)tags, 0, KERNEL_64BITS);
	} else {
#ifdef MTK_SMC_K32_SUPPORT
		lk_jump64((u32)entry, (u32)machtype, (u32)tags, KERNEL_32BITS);
#else
		entry(0, machtype, tags);
#endif
	}
	panic("%s Fail to enter EL1\n", __func__);
	return 0;
}



#endif // DEVICE_TREE_SUPPORT

void boot_linux(void *kernel, unsigned *tags,
		unsigned machtype,
		void *ramdisk, unsigned ramdisk_sz)
{
#ifdef DEVICE_TREE_SUPPORT
	boot_linux_fdt((void *)kernel, (unsigned *)tags,
		       machtype,
		       (void *)ramdisk, ramdisk_sz);
	panic("%s Fail to enter EL1\n", __func__);
#endif
}

#ifdef MTK_AB_OTA_UPDATER
void get_AB_OTA_param(void)
{
	p_AB_suffix = get_suffix();
	AB_retry_count = get_retry_count(p_AB_suffix);
	pal_log_err("[%s:%d] p_AB_suffix: %s, AB_retry_count: %d\n", __func__,
		__LINE__, p_AB_suffix, AB_retry_count);
}

void get_AB_OTA_name(char *part_name, int size)
{
	if (!p_AB_suffix)
		get_AB_OTA_param();
	snprintf(part_name, size, "%s%s", part_name, p_AB_suffix);
}
#endif /* MTK_AB_OTA_UPDATER */

int boot_linux_from_storage(void)
{
	{ extern void ayaneo_boot_stamp(int i); ayaneo_boot_stamp(11); }   /* oem boottime: boot from storage */
	int ret = 0;
	uint32_t kernel_target_addr = 0;
	uint32_t ramdisk_target_addr = 0;
	uint32_t tags_target_addr = 0;
	uint32_t ramdisk_addr = 0;
	uint32_t ramdisk_real_sz = 0;
#if defined(CFG_NAND_BOOT)
#define CMDLINE_TMP_CONCAT_SIZE 110
	char cmdline_tmpbuf[CMDLINE_TMP_CONCAT_SIZE];
#endif

#if defined(AYANEO_GBA_SD)
	/*
	 * EARLY GBA-from-SD gate. Run BEFORE load_vfy_boot() reads and verifies the
	 * Android boot image from eMMC (~1s the emulator never needs), so the GBA BIOS
	 * intro appears as soon as the panel/backlight are up. If a FAT microSD with
	 * /gba_bios.bin + /roms/gba is present it spawns the emulator and never returns;
	 * otherwise (no card / not FAT / assets missing / boot-to-OS sticky) it returns
	 * < 0 and we fall through to the normal kernel boot below - the always-safe
	 * default. The display/backlight and eMMC partitions are already up at platform
	 * init, so nothing here depends on the kernel having been loaded first.
	 */
	{
		extern int ayaneo_gba_sd_boot(void);
#if defined(KONKR_KPA)
		/* The Konkr has no volume keys, so the stock "Volume Up at power-on" bootloader menu
		 * is unreachable. Buttons held while LK starts (active low, pulled up by the stock DT
		 * defaults): SELECT + START (GPIO91 + GPIO90) boots ANDROID normally (stock logo from
		 * the logo partition, no emulator, no need to pull the card); SELECT + START + R
		 * (GPIO81) drops into fastboot so the device is always recoverable over USB without the
		 * SP Flash Tool. */
		int kpa_skip_emu = 0;
#if defined(ARQOS_LOADER)
		int kpa_arqos = 0;	/* SELECT + START + L (GPIO92): arqOS from the card */
#endif
		{
			extern S32 mt_get_gpio_in(u32 pin);
			extern S32 mt_set_gpio_mode(u32 pin, u32 mode);
			extern S32 mt_set_gpio_dir(u32 pin, u32 dir);
			extern S32 mt_set_gpio_pull_enable(u32 pin, u32 en);
			extern S32 mt_set_gpio_pull_select(u32 pin, u32 sel);
			const u32 pins[4] = { 91u | 0x80000000u, 90u | 0x80000000u, 81u | 0x80000000u,
					      92u | 0x80000000u };
			int i;
			for (i = 0; i < 4; i++) {
				mt_set_gpio_mode(pins[i], 0); mt_set_gpio_dir(pins[i], 0);
				mt_set_gpio_pull_enable(pins[i], 1); mt_set_gpio_pull_select(pins[i], 1);
			}
			if (mt_get_gpio_in(pins[0]) == 0 && mt_get_gpio_in(pins[1]) == 0) {
				if (mt_get_gpio_in(pins[2]) == 0) {
					dprintf(CRITICAL, "[KPA] SELECT+START+R held at boot: fastboot\n");
					g_boot_mode = FASTBOOT;
#if defined(ARQOS_LOADER)
				} else if (mt_get_gpio_in(pins[3]) == 0) {
					dprintf(CRITICAL, "[KPA] SELECT+START+L held at boot: arqOS\n");
					kpa_arqos = 1;
#endif
				} else {
					dprintf(CRITICAL, "[KPA] SELECT+START held at boot: Android\n");
					kpa_skip_emu = 1;
				}
			}
		}
#if defined(ARQOS_LOADER)
		{	/* an arqOS boot that reset the console: fastboot, so its log can be read */
			extern int arqos_previous_boot_failed(void);
			if (arqos_previous_boot_failed()) {
				dprintf(CRITICAL, "[KPA] the last arqOS boot reset the console: fastboot\n");
				g_boot_mode = FASTBOOT;
				kpa_arqos = 0;
			}
		}
		if (kpa_arqos) {
			/* arqos.c; it returns only when the card has no image it can start, and the boot
			 * goes on to the menu as if the buttons had not been held */
			extern int arqos_boot_from_sd(void);
			arqos_boot_from_sd();
		}
		if (g_boot_mode != FASTBOOT && !kpa_skip_emu && !kpa_arqos) {
			/* no buttons: arqOS from the eMMC when boot_a holds it (arqos.c). SELECT + START
			 * + L with no arqOS image on the card skips it: GammaOS Pico's menu runs from the
			 * card instead (its Wi-Fi and Bluetooth among the bootloader commands) */
			extern int arqos_boot_from_emmc(void);
			arqos_boot_from_emmc();
		}
#endif
		if (g_boot_mode == FASTBOOT) {	/* SELECT + START + R, or a failed arqOS boot */
			extern void kpa_fastboot_now(void);
			kpa_fastboot_now();	/* does not return */
		}
		if (!kpa_skip_emu && ayaneo_gba_sd_boot() >= 0)
#elif defined(KONKR_BLOCK)
		/* The Konkr Pocket Block, the same combos with its own pins (active low, pulled up as the
		 * stock DT leaves them): SELECT + START (GPIO24 + GPIO7) held while the LK starts boots
		 * Android, no menu, with the card left in; SELECT + START + R1 (GPIO10) goes to fastboot,
		 * so the console stays recoverable over USB. */
		int block_skip_emu = 0;
		{	/* the buttons are pulled down by the boot pin table: up first, settled
			 * (block_pico.c), and a combo has to read held twice, 2 ms apart */
			extern S32 mt_get_gpio_in(u32 pin);
			extern void block_buttons_init(void);
			const u32 sel = 24u | 0x80000000u, start = 7u | 0x80000000u, r1 = 10u | 0x80000000u;
			int held = 0, fb = 0, k;
			block_buttons_init();
			for (k = 0; k < 2; k++) {
				int both = mt_get_gpio_in(sel) == 0 && mt_get_gpio_in(start) == 0;
				held += both;
				fb += both && mt_get_gpio_in(r1) == 0;
				mdelay(2);
			}
			if (fb == 2) {
				/* fastboot follows this function's return in mt_boot_init; carrying on here
				 * would load the boot image for a fastboot mode and stop at its assert */
				extern void ayaneo_show_deferred_logo(void);
				dprintf(CRITICAL, "[BLOCK] SELECT+START+R1 held at boot: fastboot\n");
				ayaneo_show_deferred_logo();	/* held back for the menu (mt_logo.c) */
				g_boot_mode = FASTBOOT;
				return 0;
			}
			if (held == 2) {
				dprintf(CRITICAL, "[BLOCK] SELECT+START held at boot: Android\n");
				block_skip_emu = 1;
			}
		}
		if (!block_skip_emu && ayaneo_gba_sd_boot() >= 0)
#else
		if (ayaneo_gba_sd_boot() >= 0)
#endif
		{
			extern void ayaneo_emu_boot_started(void);
			ayaneo_emu_boot_started();   /* deferred battery steps on a thread (platform.c) */
			for (;;)
				thread_sleep(1000);
		}
		{	/* not the emulator after all: the deferred battery steps before the kernel */
			extern void ayaneo_emu_boot_abandoned(void);
			ayaneo_emu_boot_abandoned();
		}
	}
#endif

	switch (g_boot_mode) {
	case NORMAL_BOOT:
	case META_BOOT:
	case ADVMETA_BOOT:
	case SW_REBOOT:
	case ALARM_BOOT:
#ifdef MTK_KERNEL_POWER_OFF_CHARGING
	case KERNEL_POWER_OFF_CHARGING_BOOT:
	case LOW_POWER_OFF_CHARGING_BOOT:
#endif
		PROFILING_START("load boot image");
#if defined(CFG_NAND_BOOT)
		snprintf(cmdline_tmpbuf, CMDLINE_TMP_CONCAT_SIZE, "%s%x%s%x",
			 NAND_MANF_CMDLINE, nand_flash_man_code, NAND_DEV_CMDLINE, nand_flash_dev_id);
		cmdline_append(cmdline_tmpbuf);
#endif
		ret = load_vfy_boot(BOOTIMG_TYPE_BOOT, CFG_BOOTIMG_LOAD_ADDR);
		PAL_ASSERT(ret >= 0);

		PROFILING_END();
		break;

	case RECOVERY_BOOT:
		/* it's boot.img when system as root is enabled, and is *
		 * recovery.img when system as root is disabled. *
		 */
		PROFILING_START("load recovery image");

		ret = load_vfy_boot(BOOTIMG_TYPE_RECOVERY, CFG_BOOTIMG_LOAD_ADDR);
		PAL_ASSERT(ret >= 0);

		PROFILING_END();
		break;

	case FACTORY_BOOT:
	case ATE_FACTORY_BOOT:
		/* it's boot.img, we don't have standalone factory image now */
		PROFILING_START("load factory image");
#if defined(CFG_NAND_BOOT)
		snprintf(cmdline_tmpbuf, CMDLINE_TMP_CONCAT_SIZE, "%s%x%s%x",
			 NAND_MANF_CMDLINE, nand_flash_man_code, NAND_DEV_CMDLINE, nand_flash_dev_id);
		cmdline_append(cmdline_tmpbuf);
#endif
		ret = load_vfy_boot(BOOTIMG_TYPE_BOOT, CFG_BOOTIMG_LOAD_ADDR);
		PAL_ASSERT(ret >= 0);

		PROFILING_END();
		break;

	case FASTBOOT:
	case DOWNLOAD_BOOT:
	case UNKNOWN_BOOT:
		break;

	}
	kernel_target_addr = get_kernel_target_addr();
	ramdisk_target_addr = get_ramdisk_target_addr();
	ramdisk_addr = get_ramdisk_addr();
	ramdisk_real_sz = get_ramdisk_real_sz();
	tags_target_addr = get_tags_addr();

	PAL_ASSERT(kernel_target_addr != 0);
	PAL_ASSERT(ramdisk_target_addr != 0);
	PAL_ASSERT(ramdisk_addr != 0);
#if (!defined(SYSTEM_AS_ROOT) && !defined(MTK_RECOVERY_RAMDISK_SPLIT))
	PAL_ASSERT(ramdisk_real_sz != 0);
#endif

#ifdef MTK_3LEVEL_PAGETABLE
	/* rootfs addr */
	arch_mmu_map((uint64_t)ramdisk_target_addr,
		(uint32_t)ramdisk_target_addr,
		MMU_MEMORY_TYPE_NORMAL_WRITE_BACK | MMU_MEMORY_AP_P_RW_U_NA,
		ROUNDUP(LK_RAMDISK_MAX_SIZE, PAGE_SIZE));
#endif
#ifdef MTK_RECOVERY_RAMDISK_SPLIT
	if (g_boot_mode == RECOVERY_BOOT) {
		uint32_t ramdisk_compressed_sz;
		load_vfy_ramdisk(&ramdisk_compressed_sz);
		ramdisk_real_sz = ramdisk_compressed_sz;
	}
	else
#endif /* MTK_RECOVERY_RAMDISK_SPLIT */
#ifdef VENDOR_BOOT_SUPPORT
	if (get_header_version() >= 3) {
		/* the vendor ramdisk first, then the generic one from boot, as one initrd */
		uint32_t vendor_sz = 0;
		const void *vendor_rd = vendor_boot_ramdisk(&vendor_sz);

		if (vendor_rd == NULL || vendor_sz == 0)
			panic("vendor_boot has no ramdisk\n");
		if ((uint64_t)vendor_sz + ramdisk_real_sz + BOOTCONFIG_ROOM > LK_RAMDISK_MAX_SIZE)
			panic("ramdisks too large: 0x%x + 0x%x\n", vendor_sz, ramdisk_real_sz);
		memcpy((void *)ramdisk_target_addr, vendor_rd, vendor_sz);
		memcpy((void *)(ramdisk_target_addr + vendor_sz), (void *)ramdisk_addr,
			(size_t)ramdisk_real_sz);
		ramdisk_real_sz += vendor_sz;
	} else
#endif
	/* relocate rootfs */
	memcpy((void *)ramdisk_target_addr,
		(void *)ramdisk_addr,
		(size_t)ramdisk_real_sz);
	/*
	 * merge dtb's bootargs with customized cmdline
	 * as early as possible
	 */
	bootargs_init((void *)tags_target_addr);

	custom_port_in_kernel(g_boot_mode, cmdline_get());

	/* append cmdline from bootimg hdr */
	cmdline_append(get_cmdline());

#ifdef SELINUX_STATUS
#if SELINUX_STATUS == 1
	cmdline_append("androidboot.selinux=disabled");
#elif SELINUX_STATUS == 2
	cmdline_append("androidboot.selinux=permissive");
#endif
#endif

	/* This is patch for Android Test Mode(ATM). */
	/* 1. Sets kernel cmdline for ATM only in normal mode
	* 2. Bypass write protect in boot mode "normal" when ATM is enabled.
	* Background:
	* "proinfo" partition is write protected in boot mode "normal". When ATM is enabled,
	* we bypass write protection since we needs to write to proinfo. Whether device is in ATM
	* should also be passed to kernel through cmdline, only seen in normal mode
	*/
	if (g_boot_mode == NORMAL_BOOT) {
		if (true == get_atm_enable_status()) {
			cmdline_append("androidboot.atm=enable");
		} else if (false == get_atm_enable_status()) {
			write_protect_flow();
			cmdline_append("androidboot.atm=disabled");
		}
	}

	// MTK read printk ratelimit config
	read_ratelimit_config();
#if !defined(SYSTEM_AS_ROOT) && defined(RECOVERY_AS_BOOT)
	 /*
	  * In Q, if RECOVERY_AS_BOOT is enabled, normal boot and recovery
	  * ramdisk is in the same boot partition.
	  * Recovery ramdisk is in root folder and normal boot ramdisk in another subfolder.
	  * If MTK_RECOVERY_RAMDISK_SPLIT is enabled, we do not indicate init process to
	  * switch root to /first_stage_mount since RECOVERY_AS_BOOT only
	  * enabled in A/B system.
	  */
#if !defined(MTK_RECOVERY_RAMDISK_SPLIT)
	if (g_boot_mode != RECOVERY_BOOT)
		cmdline_append("androidboot.force_normal_boot=1");
#endif
#endif

	/* pass the meta_log_disable to user space logger, default is enable */
	if (is_meta_log_disable && (is_meta_log_disable() == 1)) {
		cmdline_append("androidboot.meta_log_disable=1");
	} else {
		cmdline_append("androidboot.meta_log_disable=0");
	}

	/* pass related root of trust info via SMC call */
	send_root_of_trust_info();

	boot_linux((void *)kernel_target_addr,
			(unsigned *)tags_target_addr,
		   	board_machtype(),
			(void *)ramdisk_target_addr,
			ramdisk_real_sz);

	return 0;
}

#if defined(CONFIG_MTK_USB_UNIQUE_SERIAL) || (defined(MTK_SECURITY_SW_SUPPORT) && defined(MTK_SEC_FASTBOOT_UNLOCK_SUPPORT))
static char udc_chr[32] = {"ABCDEFGHIJKLMNOPQRSTUVWXYZ456789"};

int get_serial(u64 hwkey, u32 chipid, char ser[SERIALNO_LEN])
{
	u16 hashkey[4];
	u32 idx, ser_idx;
	u32 digit, id;
	u64 tmp = hwkey;

	memset(ser, 0x00, SERIALNO_LEN);

	/* split to 4 key with 16-bit width each */
	tmp = hwkey;
	for (idx = 0; idx < ARRAY_SIZE(hashkey); idx++) {
		hashkey[idx] = (u16)(tmp & 0xffff);
		tmp >>= 16;
	}

	/* hash the key with chip id */
	id = chipid;
	for (idx = 0; idx < ARRAY_SIZE(hashkey); idx++) {
		digit = (id % 10);
		hashkey[idx] = (hashkey[idx] >> digit) | (hashkey[idx] << (16 - digit));
		id = (id / 10);
	}

	/* generate serail using hashkey */
	ser_idx = 0;
	for (idx = 0; idx < ARRAY_SIZE(hashkey); idx++) {
		ser[ser_idx++] = (hashkey[idx] & 0x001f);
		ser[ser_idx++] = (hashkey[idx] & 0x00f8) >> 3;
		ser[ser_idx++] = (hashkey[idx] & 0x1f00) >> 8;
		ser[ser_idx++] = (hashkey[idx] & 0xf800) >> 11;
	}
	for (idx = 0; idx < ser_idx; idx++)
		ser[idx] = udc_chr[(int)ser[idx]];
	ser[ser_idx] = 0x00;
	return 0;
}
#endif /* CONFIG_MTK_USB_UNIQUE_SERIAL */

#ifdef SERIAL_NUM_FROM_BARCODE
static inline int read_product_info(char *buf)
{
	int tmp = 0;

	if (!buf) return 0;

	mboot_recovery_load_raw_part("proinfo", buf, SN_BUF_LEN);

	for (; tmp < SN_BUF_LEN; tmp++) {
		if ((buf[tmp] == 0 || buf[tmp] == 0x20) && tmp > 0)
			break;

		else if (!isalpha(buf[tmp]) && !isdigit(buf[tmp]))
			break;
	}
	return tmp;
}
#endif

#ifdef CONFIG_MTK_USB_UNIQUE_SERIAL
static inline int read_product_usbid(char *serialno)
{
	u64 key;
	u32 hrid_size, ser_len;
	u32 i, chip_code, errcode = 0;
	char *cur_serialp = serialno;
	char serial_num[SERIALNO_LEN];

	/* read machine type */
	chip_code = board_machtype();

	/* read hrid */
	hrid_size = get_hrid_size();

	/* check ser_buf len. if need 128bit id, should defined into cust_usb.h */
	if (SN_BUF_LEN  < hrid_size * 8) {
		hrid_size = 2;
		errcode = 1;
	}

	for (i = 0; i < hrid_size / 2; i++) {
		key = get_devinfo_with_index(13 + i * 2); /* 13, 15 */
		key = (key << 32) | (unsigned int)get_devinfo_with_index(
			      12 + i * 2); /* 12, 14 */

		if (key != 0) {
			get_serial(key, chip_code, serial_num);
			ser_len = strlen(serial_num);
		} else {
			ser_len = strlen(DEFAULT_SERIAL_NUM);
			memcpy(serial_num, DEFAULT_SERIAL_NUM, ser_len);
			errcode = 2;
		}
		/* copy serial from serial_num to sn_buf */
		memcpy(cur_serialp, serial_num, ser_len);
		cur_serialp += ser_len;
	}
	cur_serialp = '\0';

	return errcode;
}
#endif

/******************************************************************************
******************************************************************************/
static void set_serial_num(void)
{
	unsigned int len;
	char *id_tmp = get_env("MTK_DEVICE_ID");
	if (!id_tmp) {
		pal_log_info("Set serial # to default value.\n");
		len = strlen(DEFAULT_SERIAL_NUM);
		len = (len < SN_BUF_LEN) ? len : SN_BUF_LEN;
		strncpy(sn_buf, DEFAULT_SERIAL_NUM, len);
		sn_buf[len] = '\0';
	} else {
		pal_log_info("Set serial # from para.\n");
		len = strlen(id_tmp);
		len = (len < SN_BUF_LEN) ? len : SN_BUF_LEN;
		strncpy(sn_buf, id_tmp, len);
		sn_buf[len] = '\0';
	}

	if (strncmp(sn_buf, DEFAULT_SERIAL_NUM, SN_BUF_LEN) != 0) {
		goto set_serialno;
	}

#ifdef CONFIG_MTK_USB_UNIQUE_SERIAL
	int errcode = read_product_usbid(sn_buf);
	if (errcode)
		pal_log_err("Set serial # from efuse. error: %d\n", errcode);
	len = strlen(sn_buf);
	len = (len < SN_BUF_LEN) ? len : SN_BUF_LEN;
	sn_buf[len] = '\0';
#endif  // CONFIG_MTK_USB_UNIQUE_SERIAL

	if (strncmp(sn_buf, DEFAULT_SERIAL_NUM, SN_BUF_LEN) != 0) {
		goto set_serialno;
	}

#ifdef SERIAL_NUM_FROM_BARCODE
	len = (unsigned int)read_product_info(sn_buf);  // sn_buf[] may be changed.
	if (len == 0) {
		len = strlen(DEFAULT_SERIAL_NUM);
		len = (len < SN_BUF_LEN) ? len : SN_BUF_LEN;
		strncpy(sn_buf, DEFAULT_SERIAL_NUM, len);
	} else
		len = (len < SN_BUF_LEN) ? len : SN_BUF_LEN;
	sn_buf[len] = '\0';
#endif  // SERIAL_NUM_FROM_BARCODE

set_serialno:
	//pal_log_err("Serial #: \"%s\"\n", sn_buf);
	surf_udc_device.serialno = sn_buf;
}

#ifdef BOOT_TRACE
/* The preloader takes a try off the active slot on every boot Android has not marked successful,
 * and a trace build mostly stops in fastboot, so without this the bring-up cycles alone use up
 * slot a and the preloader moves to slot b, which the factory never writes (no lk_b): the board
 * then reboots in the preloader for good. Every boot that stays in the LK gives the try back. */
static void boot_trace_keep_try(void)
{
#ifdef MTK_AB_OTA_UPDATER
	if (increase_tries_remaining() != 0)
		dprintf(CRITICAL, "[TRACE] giving the slot its try back failed\n");
#endif
}

/* The boot before stopped before fastboot or the kernel (boot_trace.c): bring fastboot up here,
 * early in platform_init, and wait, so `fastboot oem trace` can read why. Never returns;
 * `fastboot reboot` starts a normal boot again. */
void boot_trace_rescue_fastboot(void)
{
	extern void boot_trace_mark(unsigned int flag);

	extern void boot_trace_guard_stop(void);

	extern int boot_trace_save_last(void);

	boot_trace_guard_stop();
	mtk_wdt_disable();
	{
		extern BOOT_ARGUMENT *g_boot_arg;
		dprintf(CRITICAL, "[TRACE] the boot before stopped short: rescue fastboot (boot reason %u, "
			"reset status 0x%x)\n", g_boot_arg ? g_boot_arg->boot_reason : 0xffffffffu,
			*(volatile unsigned int *)0x1000700Cu);
	}
	/* rescue fastboot comes up from early in platform_init: the environment the fastboot
	 * variables read (off-mode-charge) is not loaded yet */
	env_init();
	boot_trace_keep_try();
	boot_trace_save_last();
	LED_STAGE(2);	/* 2 blinks: the last log is on the eMMC (end of misc) */
	set_serial_num();
	LED_STAGE(3);	/* 3 blinks: serial number read */
	{	/* the charger's watchdog off, as the normal fastboot has it (mtk_charger_start): left on,
		 * the charger's resets cut the USB link in a long download */
		extern int rt9467_wdt_off_early(void) __attribute__((weak));
		if (rt9467_wdt_off_early)
			rt9467_wdt_off_early();
	}
	target_fastboot_init();
	LED_STAGE(4);	/* 4 blinks: fastboot target set up */
	udc_init(&surf_udc_device);
	LED_STAGE(5);	/* 5 blinks: USB controller up */
	fastboot_init(target_get_scratch_address(), target_get_max_flash_size());
	boot_trace_mark(0x4u);
	dprintf(CRITICAL, "[TRACE] rescue fastboot starting USB\n");
	LED_STAGE(7);	/* 7 blinks, then white: rescue fastboot is coming up on USB */
	udc_start();	/* serves USB from here on (on MUSB it does not return) */
	for (;;)
		thread_sleep(1000);
}
#endif

#if defined(KONKR_KPA)
/*
 * Fastboot from inside boot_linux_from_storage(), where the power on buttons are read: setting
 * g_boot_mode there is too late for mt_boot_init()'s own fastboot test, and the boot went on to
 * Android. Brings fastboot up the way the fastboot: path does and waits; `fastboot reboot`
 * starts a normal boot again. Like a trace build's rescue fastboot it gives the A/B slot its try
 * back, since a boot that stays here is never marked successful by Android.
 */
void kpa_fastboot_now(void)
{
	g_boot_mode = FASTBOOT;
	mtk_wdt_disable();
#ifdef MTK_AB_OTA_UPDATER
	if (increase_tries_remaining() != 0)
		dprintf(CRITICAL, "[KPA] giving the slot its try back failed\n");
#endif
	{	/* the charger's watchdog off, as the normal fastboot has it */
		extern int rt9467_wdt_off_early(void) __attribute__((weak));
		if (rt9467_wdt_off_early)
			rt9467_wdt_off_early();
	}
	target_fastboot_init();
	udc_init(&surf_udc_device);
	fastboot_init(target_get_scratch_address(), target_get_max_flash_size());
	udc_start();	/* serves USB from here on */
	for (;;)
		thread_sleep(1000);
}
#endif

void mt_boot_init(const struct app_descriptor *app)
{
	unsigned usb_init = 0;
	unsigned sz = 0;
#ifdef MTK_AB_OTA_UPDATER
	int ret;
#endif

	{ extern void ayaneo_boot_stamp(int i); ayaneo_boot_stamp(10); }   /* oem boottime: mt_boot app */
	set_serial_num();

#ifdef MTK_DEBUG_SHELL
    if (app != NULL)
	goto lk_debug;
#endif

#ifdef BOOT_TRACE
	{	/* A trace build boots as the stock LK does: the power key starts Android, a charger
		 * plugged into a powered off board starts the charging mode, and fastboot comes up
		 * only when it was asked for (reboot bootloader, the key). An oem tryboot attempt is
		 * the same boot with its extra kernel arguments and the milestone log copies. */
		extern int boot_trace_is_try(void);
		if (boot_trace_is_try()) {
			dprintf(CRITICAL, "[TRACE] boot attempt\n");
			LED_STAGE(8);	/* 8 blinks: mt_boot, a boot attempt */
		} else {
			dprintf(CRITICAL, "[TRACE] boot mode %d\n", g_boot_mode);
		}
		if (g_boot_mode == FASTBOOT)
			boot_trace_keep_try();
	}
#endif
	if (g_boot_mode == FASTBOOT)
		goto fastboot;

#ifdef MTK_SECURITY_SW_SUPPORT
#if MTK_FORCE_VERIFIED_BOOT_SIG_VFY
	/* verify oem image with android verified boot signature instead of mediatek proprietary signature */
	/* verification is postponed to boot image loading stage */
	/* note in this case, boot/recovery image will be verified even when secure boot is disabled */
	g_boot_state = BOOT_STATE_RED;
#else
	if (0 != sec_boot_check(0))
		g_boot_state = BOOT_STATE_RED;
#endif
#endif

#ifdef BOOT_TRACE
	{
		extern void boot_trace_save_now(const char *milestone);
		boot_trace_save_now("mt_boot");
	}
#endif
	/* Will not return */
	boot_linux_from_storage();

fastboot:
	target_fastboot_init();
	if (!usb_init)
		udc_init(&surf_udc_device);

	mt_part_dump();
	sz = target_get_max_flash_size();
	fastboot_init(target_get_scratch_address(), sz);
#ifdef BOOT_TRACE
	{	/* fastboot is coming up: no more watchdog or guard, they would reset an idle fastboot.
		 * Before udc_start, which on MUSB serves USB from then on and does not return. */
		extern void boot_trace_mark(unsigned int flag);
		extern void boot_trace_guard_stop(void);
		boot_trace_guard_stop();
		boot_trace_mark(0x4u);
		mtk_wdt_disable();
		dprintf(CRITICAL, "[TRACE] fastboot starting, watchdog off\n");
		LED_STAGE(7);	/* 7 blinks, then white: fastboot is coming up on USB */
	}
#endif
	udc_start();

#ifdef MTK_DEBUG_SHELL
lk_debug:
	   mtk_wdt_disable();
	   dprintf(INFO, "mt_boot_init not go to kernel and disable wdt !!\n");
#endif

}

#if defined(AYANEO_GBA_SD)
/* Bring up the USB fastboot stack WHILE the emulator/menu runs, so the on-device
 * debug channel (oem screenshot / oem diag / ...) is reachable over USB without
 * rebooting into fastboot mode. Mirrors the fastboot: path in mt_boot_init but
 * returns after udc_start() - fastboot_init() spawns its own handler thread and
 * the udc is IRQ-driven, so the caller goes right back to running the game. Called
 * once from ayaneo_gba_sd_boot() just after the emu thread is spawned. */
void ayaneo_fastboot_usb_start(void)
{
	static int started;
	unsigned int sz;
	if (started)
		return;
	started = 1;
	target_fastboot_init();
	udc_init(&surf_udc_device);   /* emulator path never ran the fastboot: label, so udc is down */
	sz = target_get_max_flash_size();
	fastboot_init(target_get_scratch_address(), sz);
#if defined(KONKR_BLOCK)
	{	/* mt6768's udc_start would never return (its idle loop): the gate has to come back */
		extern int g_musb_start_returns;
		g_musb_start_returns = 1;
	}
#endif
	udc_start();
}
#endif

APP_START(mt_boot)
.init = mt_boot_init,
 APP_END
