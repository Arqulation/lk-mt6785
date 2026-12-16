/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Arqulation (arqOS)
 *
 * The arqOS loader's display handover, included at the end of mt_disp_drv.c for its frame buffer
 * state. The panel runs in DSI video mode, so it keeps scanning whatever memory the overlay engine
 * points at after the LK has gone: this leaves the frame buffer, cleared to black, as the only
 * layer, scanned from its start, so the kernel's simpledrm draws where the panel looks. Modelled
 * on TheGammaSqueeze's ayaneo_display_prepare_fill (pico_disp.inc).
 */
#ifndef ARQOS_OVL_LAYERS
#define ARQOS_OVL_LAYERS	6	/* TOTAL_OVL_LAYER_NUM (ddp_ovl.h) */
#endif

int arqos_disp_handover(uint64_t *pa, uint32_t *size, uint32_t *w, uint32_t *h, uint32_t *pitch)
{
	disp_input_config in;
	unsigned int width = CFG_DISPLAY_WIDTH, height = CFG_DISPLAY_HEIGHT;
	unsigned int stride = ALIGN_TO(width, MTK_FB_ALIGNMENT) * 4;
	int layer;

	if (!fb_addr || !fb_addr_pa_k || !width || !height)
		return -1;

	/* every layer off but the frame buffer's */
	for (layer = 0; layer < ARQOS_OVL_LAYERS; layer++) {
		if (layer == FB_LAYER)
			continue;
		memset(&in, 0, sizeof(in));
		in.layer = layer;
		in.layer_en = 0;
		primary_display_config_input(&in);
	}

	/* black, then the frame buffer layer from its first byte, as mt_disp_init set it up */
	memset(fb_addr, 0, stride * height);
	arch_clean_cache_range((unsigned int)fb_addr, stride * height);

	memset(&in, 0, sizeof(in));
	in.layer     = FB_LAYER;
	in.layer_en  = 1;
	in.fmt       = redoffset_32bit ? eBGRA8888 : eRGBA8888;
	in.addr      = (unsigned int)fb_addr_pa;
	in.src_w     = width;
	in.src_h     = height;
	in.src_pitch = stride;
	in.dst_w     = width;
	in.dst_h     = height;
	in.aen       = 1;
	in.alpha     = 0xff;
	primary_display_config_input(&in);
	primary_display_trigger(TRUE);

	mt65xx_backlight_on();

	*pa = fb_addr_pa_k;
	*size = stride * height;
	*w = width;
	*h = height;
	*pitch = stride;
	return 0;
}
