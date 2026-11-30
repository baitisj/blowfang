"""[S12] tonelvl_clip.h from decoded speech: 8 kHz int16 PCM (the K6 host decoder's output) -> a
1.7 s IMA ADPCM clip at the gain the port plays it with. SPDX-License-Identifier: MIT
  python3 radios/uv21/mod/tonelvl_clip.py DECODED.raw GAIN_Q8 START_S OUT.h"""
import sys
import numpy as np
STEP = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
        107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
        876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
        5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
        27086, 29794, 32767]
IDX = [-1, -1, -1, -1, 2, 4, 6, 8]
pcm = np.fromfile(sys.argv[1], '<i2').astype(float) * int(sys.argv[2]) / 256
a = int(float(sys.argv[3]) * 8000)
x = np.clip(pcm[a:a + 13600], -32767, 32767).astype(int)
p = i = 0
out = []
dec = []
for s in x:
    st, d = STEP[i], s - p
    n = 8 if d < 0 else 0
    d, v = abs(d), st >> 3
    for bit, sh in ((4, 0), (2, 1), (1, 2)):
        if d >= st >> sh:
            n |= bit
            d -= st >> sh
            v += st >> sh
    p = max(-32768, min(32767, p - v if n & 8 else p + v))
    i = max(0, min(88, i + IDX[n & 7]))
    out.append(n)
    dec.append(p)
if len(out) & 1:
    out.append(0)
b = [out[k] | out[k + 1] << 4 for k in range(0, len(out), 2)]
with open(sys.argv[4], 'w') as f:
    f.write('/* tonelvl_clip.py: 4-bit IMA ADPCM, 8 kHz. SPDX-License-Identifier: MIT */\n')
    f.write('static const int16_t ima_step[89] = {%s};\nstatic const uint8_t clip[%d] = {%s};\n#define CLIP_N %d\n'
            % (','.join(map(str, STEP)), len(b), ','.join(map(str, b)), len(x)))
err = np.array(dec) - x
print('peak %.1f dBFS rms %.1f dBFS, codec SNR %.1f dB, %d bytes' % (20 * np.log10(abs(x).max() / 32768), 20 * np.log10(np.sqrt((x ** 2).mean()) / 32768), 10 * np.log10((x ** 2).mean() / (err ** 2).mean()), len(b)))
