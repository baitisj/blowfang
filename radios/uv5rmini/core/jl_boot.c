/* SPDX-License-Identifier: Apache-2.0
 * The bootloader hand-off and the flash set-up of the Mini update core.
 *
 * This file restates, in C, what three small routines of JieLi's fw-AC63_BT_SDK (Apache-2.0,
 * commit fdc018de81629e21e594d677cf05f87d288be0f0, cpu/br23/liba/system.a) do, read from their
 * LLVM bitcode: boot_info_init and boot_info_get_sfc_base_addr (lib/system/init.c) and the start
 * of sdfile_init (lib/system/fs/sdfile/sdfile_new.c). The core cannot link those objects: they
 * bring JieLi's whole file system and task layer. Changes from the originals: no logging, no
 * mount, a limit on the entry scan, and a missing VM entry is reported to the caller instead
 * of resetting the chip. */
#include "jl.h"

/* Outside .data and .bss on purpose: boot_info_init runs before either is set up. */
struct jl_boot_info boot_info __attribute__((section(".boot_info")));

/* First call of the start-up, on the bootloader's stack, with its r0. Touches nothing but
 * boot_info (JieLi's cpu0_start does the same: `call boot_info_init` is its first instruction). */
void boot_info_init(const struct jl_boot_arg *arg)
{
    const struct jl_flash_head *h = arg->fs_info;
    boot_info.sfc.base = arg->sfc_base;
    boot_info.sfc.cpu = arg->sfc_cpu;
    boot_info.flash_size = h->flash_size;
    boot_info.vm.align = h->align;
    boot_info.chip_id = arg->chip_id;
    boot_info.trim = arg->trim;
    for (int i = 0; i < 8; i++)
        boot_info.bt_mac[i] = arg->bt_mac[i];
}

int boot_info_get_sfc_base_addr(void) { return (int)boot_info.sfc.base; }

/* efuse.c: the chip id is the one the bootloader handed over (it keys the ENC cipher) */
u16 get_chip_id(void) { return boot_info.chip_id; }

static int name_is(const char *have, const char *want)
{
    /* sdfile_strcase_cmp: the names in the flash are upper or lower case */
    for (int i = 0; i < 16; i++) {
        char a = have[i], b = want[i];
        if (a >= 'a' && a <= 'z')
            a = (char)(a - 32);
        if (a != b)
            return 0;
        if (!b)
            return 1;
    }
    return 0;
}

/* sdfile_init, as far as the flash driver needs it: the app area starts with the entry
 * "app_area_head" at the mapped address; the entries after it are scanned for "VM" (JieLi's
 * settings store, where the update library keeps the loader). Its address and length go into
 * boot_info, then the driver is opened, told the layout (which also opens the unencrypted
 * window over the VM area) and asked the capacity (which reads the flash ID and applies the
 * image's own write-protect record, exactly as on every stock start).
 * Returns 0, or a negative step number when the flash does not look as expected. */
int core_flash_init(void)
{
    const struct jl_file_head *h = (const struct jl_file_head *)boot_info.sfc.cpu;
    u32 cap = 0;

    /* JieLi's sdfile_init does not check the first entry's name either; a wrong address ends
     * in the scan limit below */
    if (!boot_info.sfc.cpu)
        return -1;
    /* as sdfile_init: entries with index 0 are compared, a non-zero index ends the list. The
     * count limit is ours (JieLi's loop has none). */
    for (int n = 0;; n++) {
        h++;
        if (h->index != 0 || n >= 64)
            return -2;
        if (name_is(h->name, "VM"))
            break;
    }
    boot_info.vm.vm_saddr = h->addr;
    boot_info.vm.vm_size = h->len;
    norflash_open(0, 0, 0);
    norflash_ioctl(0, IOCTL_SET_VM_INFO, (u32)&boot_info);
    norflash_ioctl(0, IOCTL_GET_CAPACITY, (u32)&cap);
    if (!cap)
        return -3;                           /* the flash did not answer its ID */
    return 0;
}
