/* SPDX-License-Identifier: MIT
 * Mini start-up. Based on the MIT-0 example start-up in jvitkauskas/pi32v2-isa
 * (examples/fm1-blink/crt0.S, (c) 2026 Julius Vitkauskas), changed for the AC695N:
 * entry at 0x01E00100 like the stock app.bin, separate interrupt stack (ssp) and main
 * stack (sp), and the watchdog cleared before .data/.bss are touched. */

	.section .entry,"ax"
	.globl _start
_start:
	goto 1f
	rts
1:	cli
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
