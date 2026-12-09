/* The K6's slim sotto 1200 encoder settings (fmsotto.c, micsotto.c, micspi.c), included before
   sotto's c/fixed/sotto_fx_slim.c.
   - SLIM_JOINT 0: sotto's joint weighted A pick (sotto #204) costs about 6 % of real time the K6
     doesn't have (fmsotto, bench run fmso2c, 2026-11-28: 5-6 of every 100 blocks skipped), and in
     a blind round Jeff heard no clear difference: the first coder.
   - SLIM_SUBH 1, SLIM_RFFT 1 (sotto #209, #210; Jeff 2026-12-08: "enable this encoder variant on
     the K6"): the spectral check that keeps a low voice through a headset band from being coded
     at three to five times its pitch, and the envelope's real-input FFT that pays for it. Timed on
     the K6 with fmsotto -DFMS_LAG=1 (bench jobs k6tim-base-b, k6tim-subh-c, 2026-12-08), 105 s of
     FM voice from the Pluto, clean then 300-3400 Hz: the encoder busy 90 % / 92 % of each second
     (worst 95 % / 97 %; the first coder alone 91 % / 92 %), the most samples waiting 154 / 184 of
     the 280 that skip a block, none skipped. Together +760 B of code: level 16's arena.
   -D any of them on the command line to build otherwise.
   SPDX-License-Identifier: MIT */
#ifndef SLIM_K6_H
#define SLIM_K6_H
#ifndef SLIM_JOINT
#define SLIM_JOINT 0
#endif
#ifndef SLIM_SUBH
#define SLIM_SUBH 1
#endif
#ifndef SLIM_RFFT
#define SLIM_RFFT 1
#endif
#endif
