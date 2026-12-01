/* mod_rx_host: c/common/mod_rx.c and mod_core.c on this machine, fed the packets modem.uv21mod
   air sends (tests/test_uv21_mod.py). Reads one whitened packet a line (hex) on stdin; prints
   each mr_packet result, and after MR_DONE `done bytes=N check=C serial=S` with mc_check's answer
   for magic U2M, level 1, under -DMC_KEY. SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <string.h>

#include "../../../c/common/mod_core.h"
#include "../../../c/common/mod_rx.h"

/* sp_pn9 and sp_crc16 come from c/k6/sotto_pager.c (-DSP_LR, as the port builds it); the decoder
   it would call is never reached here, so stand-ins keep the link small */
void *sotto_lr_dec_create(void) { return 0; }
void sotto_lr_dec_destroy(void *d) { (void)d; }
void sotto_lr_dec_flush_half(void *d, short *pcm) { (void)d, (void)pcm; }
void sotto_lr_decode_half(void *d, const unsigned char *b, short *pcm) { (void)d, (void)b, (void)pcm; }
int sp_cb_ready(void) { return 0; }

int main(void) {
    static uint8_t store[12288];
    static char line[1024];
    uint8_t pk[128];
    mr_t m;
    unsigned cap = sizeof store - 256u;
    mr_reset(&m);
    while (fgets(line, sizeof line, stdin)) {
        int n = 0, r;
        unsigned v;
        for (char *p = line; n < 128 && sscanf(p, "%2x", &v) == 1; p += 2) pk[n++] = (uint8_t)v;
        r = mr_packet(&m, pk, n, store, cap);
        printf("r=%d have=%u/%u\n", r, m.have, m.count);
        if (r == MR_DONE) {
            int c = mc_check(store, m.bytes, "U2M", 1);
            printf("done bytes=%u check=%d serial=%u\n", (unsigned)m.bytes, c, (unsigned)mc_serial());
            if (c != MC_READY) mr_reset(&m);
        }
    }
    return 0;
}
