# The arqOS loader (branch `arqos`)

This branch of TheGammaSqueeze's GammaOS Pico LK adds a loader for [arqOS](https://github.com/Arqulation/arqOS),
a minimal mainline Linux for MediaTek handhelds, on the Konkr Pocket Advance. GammaOS Pico and Android
keep working exactly as before; the loader runs only for an arqOS image. Gamma gave permission for
his LK and hardware work to be used this way, and everything of his here keeps his notices and
licences.

## What it starts

An Android boot image, header version 2, whose command line begins with `arqos.boot`: arqOS's
`arqos-boot.img` (`make pocket-advance` in arqOS). It must hold a gzip kernel (`Image.gz`), an
initramfs and one device tree, at the stock boot image's addresses (kernel `0x40080000`, initramfs
`0x47c80000`, tree `0x4bc80000`), with `bootopt=64...` on the command line.

The loader starts the kernel with the image's own device tree. It never merges the stock `dtbo`
partition into it. It points the tree's `simple-framebuffer` node at the LK's frame buffer
(cleared, as the only display layer). Then it hands over to the LK's `boot_linux()`, which fills in
`/memory`, the firmware's `/reserved-memory` regions and `/chosen`, and enters the kernel through ATF.

## Starting it

- **From USB:** hold SELECT + START + R while powering on (the plain bootloader), then
  `fastboot -s <serial> boot arqos-boot.img`. A refused image is reported as the fastboot
  failure. The GammaOS Pico menu's fastboot channel refuses arqOS images.
- **From the microSD card:** put the image on the card as `/arqos/boot.img`, on a FAT16, FAT32,
  exFAT or ext2/3/4 partition (MBR or GPT; FAT is looked at first), and hold SELECT + START + L
  while powering on. With no image on the card, or one the loader refuses, the console carries on
  to the GammaOS Pico menu (or Android), and `fastboot oem arqos` in the menu says why.

Nothing on the eMMC changes except `lk_a`, flashed as for GammaOS Pico
([konkr-pocket-advance.md](konkr-pocket-advance.md#flashing)).

## Code

| File | What it is |
|---|---|
| `app/mt_boot/arqos.c` | The loader: checks, the card search, the device tree, the handover; `oem arqos` |
| `app/mt_boot/arqos_fs.c`, `.h` | Read-only ext2/3/4 (extents, block maps, 64-bit, flex_bg, htree, metadata_csum) and the MBR/GPT walker |
| `app/mt_boot/arqos_fs_test.c`, `.sh` | Host tests of `arqos_fs.c` against volumes made by `mke2fs` (run `app/mt_boot/arqos_fs_test.sh`) |
| `platform/mt6785/arqos_disp.inc` | The frame buffer handover, included at the end of `mt_disp_drv.c` |

Hooks in other files, all under `ARQOS_LOADER` (set in `project/k85v1_64_kpa.mk`):
`app/mt_boot/mt_boot.c` (SELECT + START + L), `app/mt_boot/sys_commands.c` (`fastboot boot`),
`emu/gba/menu_fastboot.c` (`oem arqos`), `platform/mt6785/mt_disp_drv.c` and `app/mt_boot/rules.mk`.

Build and sign as for GammaOS Pico: `./build_konkr_kpa.sh`.

## Not done yet

- It has not run on a console yet.
- The ext4 reader trusts the volume as it is: it does not replay a journal or check checksums.
  Unmount the card cleanly after copying the image.
