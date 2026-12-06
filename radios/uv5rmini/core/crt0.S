/* SPDX-License-Identifier: MIT
 * Start-up of the Mini update core: the first code the bootloader runs (app.bin, 0x01E00100).
 *
 * The order follows JieLi's cpu0_start (fw-AC63_BT_SDK cpu.a startup.S, read from its
 * disassembly; no code copied): the very first instruction calls boot_info_init with the
 * bootloader's r0, on the bootloader's stack, before any other register or RAM is touched. Then
 * our stacks, the watchdog, .data (which holds JieLi's flash routines: they run from RAM) and
 * .bss. Interrupts are switched off, by JieLi's own three instructions (both enable bits of
 * icfg cleared), and stay off for the whole core. */

	.section .entry,"ax"
	.globl _start
_start:
	call boot_info_init
	r2 = icfg
	r2 = r2 & 0xFFFFFCFF
	icfg = r2
	ssp = __sstack_top
	sp = __stack_top
	call wdt_clear
	r1 = __data_load
	r2 = __data_start
	r3 = __data_end
2:	if (r2 >= r3) goto 3f
	r0 = [r1+0]
	[r2+0] = r0
	r1 = r1 + 4
	r2 = r2 + 4
	goto 2b
3:	r2 = __bss_start
	r3 = __bss_end
	r0 = 0
4:	if (r2 >= r3) goto 5f
	[r2+0] = r0
	r2 = r2 + 4
	goto 4b
5:	call main
6:	goto 6b

	.text
	.globl plat_irq_save
plat_irq_save:
	cli r0
	rts

	.globl plat_irq_restore
plat_irq_restore:
	sti r0
	rts

/* void core_jump(uint32_t entry, void *boot_info): start the system image, r0 = our boot_info */
	.globl core_jump
core_jump:
	r2 = r0
	r0 = r1
	goto r2
