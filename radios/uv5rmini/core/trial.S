/* SPDX-License-Identifier: MIT
 * The trial build of the update core: the same core, linked further up in app.bin behind a
 * firmware that is known to run on the radio and has its own way to take a cable update. That
 * firmware's first instruction (JieLi's start-up: "call boot_info_init") is replaced by a jump
 * to trial_tramp. With PTT-A and "=" held at power-on the core runs, exactly as it would at
 * the entry: the bootloader's r0, the bootloader's stack, nothing else touched. Otherwise the
 * replaced call is made and the firmware goes on as if nothing had happened, so a core that
 * fails on the radio costs a power cycle, not a rescue. A trial image with an odd stamp is also
 * entered once, with no key held, at the first start after a finished cable update
 * (trial_auto.c), so that a bench run needs nobody at the radio.
 *
 * tools/mini_image.py trial fits the blob into an image and checks every address below
 * against the firmware it patches. The blob starts with:
 *   +0  "BFTR"
 *   +4  the four bytes for the firmware's entry (goto trial_tramp, assembled for 0x01E00100)
 *   +8  trial_tramp
 *   +12 the firmware's boot_info_init (the target of the call that is replaced)
 *   +16 where the firmware goes on (entry + 4)
 *   +20 a stamp, so that two trial images differ (the update library refuses an image whose
 *       file table equals the installed one)
 *   +24 the address the blob is linked at */

	.section .trial_magic,"a"
	.long 0x52544642

	.section .trial_patch,"ax"
	goto trial_tramp

	.section .trial_head,"a"
	.long trial_tramp
	.long base_boot_info_init
	.long base_resume
	.globl trial_stamp
trial_stamp:
	.long 0
	.long trial_base

	.section .text.trial_tramp,"ax"
	.globl trial_tramp
trial_tramp:
	r4 = r0
	call update_keys_held
	if (r0 != 0) goto 2f
	call trial_after_update
	if (r0 == 0) goto 1f
2:	r0 = r4
	goto _start
1:	r0 = r4
	call base_boot_info_init
	goto base_resume
