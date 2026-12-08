# CHAT: the UV-5R Mini as a Ragtime chat terminal

`radios/uv5rmini/mod/chat.c` is a RAM module for the Mini's arena (image 7, module level 4).
A line typed on the radio's keypad, or on a BLE keyboard once the shared Bluetooth layer gives
one (`-D CHAT_BT`, `mod/bt/bt_kbd.h`), goes out on Enter as a Ragtime broadcast Text. An
unchanged Ragtime behind a KISS modem that hears the Mini's link (today `pluto_bench.py tnc`)
shows it like any other station's line. Texts heard from other stations show in CHAT's
scrollback. Nothing is flashed.

Status (2026-12-08): built and run in the simulator (`emu_system.py --chat`); not yet on the
radio. Gears are fixed at 2400 baud until `mod/link.h` takes a rate at run time.

## What goes on the air

Each line is one Ragtime frame (`mod/ragtime.h`, written from Ragtime's protocol notes):

| Bytes | What |
| --- | --- |
| 1 | `0xA0`: Ragtime, protocol version 0 |
| 18 | a Hello record, in front of the module's first line only: type 0x01, length, call, seq, time, version 0, flags 0, takes 0x01 (Text) |
| 15 + text | a Text record: type 0x10, length (LEB128, 1 or 2 bytes), call (packed radix 40), seq (3 bytes), time (4 bytes, Unix UTC), flags (0x00 = Huffman table 0, 0x0F = raw UTF-8; unaddressed), the coded text |

The frame is cut into plain-KISS pieces as Ragtime cuts them: a 2-byte header (frame number;
index << 4 | count) and up to 38 bytes, so one piece fills one 40-byte link packet
(`c/k6/mod/minilink.h`). The link sends each packet twice, up to five packets an over at
2400 baud, and ends every over with AG7EW in Morse (`mod/link.h`). A 120-character line is at
most a 138-byte frame (raw): four pieces, one over.

- **Coding.** Like Ragtime, the Mini sends whichever coding is shorter: Ragtime's text table 0
  (`mod/hamtext.h`, a canonical Huffman code over the 95 printable characters and 42 common
  phrases such as "CQ" and "73", MIT, from Ragtime) or raw. "CQ CQ de AG7EW" is 8 bytes
  instead of 14, "Thanks for the report, 73" 7 instead of 25.

- **Call sign.** `AG7EW-5` by default (`-D CHAT_CALL`). Ragtime drops records that carry its
  own call, so the Mini must not use the same call as the Ragtime that should show its lines.
- **Time.** The Mini has no clock. `-D CHAT_TIME0=$(date +%s)` at the build, plus the seconds
  since the module started, gives a time right to within the upload's few minutes. Ragtime
  shows the arrival time and uses the record's time for a line's identity and order.
- **Sequence numbers.** The first is taken from `CHAT_TIME0` (divided by 8), so numbers rise
  from one run to the next and a listener never takes a new run's lines for repeats.
- **Receive.** Texts in raw and in table 0 show as sent (characters outside the screen's font
  as `?`). Texts in any later table show as `[coded N B]`.

## Keys and screen

| Keyboard | Radio | Does |
| --- | --- | --- |
| letters, digits, punctuation | digits, multi-tap as on a phone; `*` capitals; `#` space | types |
| Enter | MENU, or the upper PTT | sends the line |
| Backspace / Esc | EXIT / EXIT held | deletes a character / clears the line |
| Up / Down | UP / DOWN | gear up / gear down |
| Page Up / Page Down | side key / MINUS | scrolls the chat back / forward |
| Left, Right, Home, End, Delete | | edits |
| Ctrl+Q | | ends the module |

The 128 x 128 glass, in the 6 x 10 font: a status line (gear, keyboard, battery volts, `TX`
while keyed), eight lines of scrollback (others' lines white, own green, notes grey), a rule
with the characters left of 120, and the line being typed on two lines with a block cursor.
A gear change shows only in the status line, never as a scrollback note, and Up at the top
gear or Down at the bottom flashes "top gear" / "bottom gear" there for 1.5 s: on the radio
(2026-12-08, the K250 run) nine presses pushed a whole conversation off the screen as notes.
One text row is drawn each pass of the loop. While an over comes in, the module draws nothing
and holds what it heard (cable lines, scrollback) until the channel has been quiet 300 ms
(`-D CHAT_QUIET_MS`): at 4800 baud the next packet's sync comes 113 ms after a packet ends and
the chip holds only 27 ms of it, and output between packets lost every second packet in the
link's rate trials.

With `-D CHAT_BT` the shared Bluetooth layer owns the loop (its controller is a task that never
returns): it calls the module's `bt_app_start`, `bt_app_poll` each pass and `bt_app_end`
(`mod/bt/bt.h`), which are the same three steps `mm_main` runs without it.

**Gears.** Up and Down step through `mod/link.h`'s `LINK_GEAR` (built with `LINK_GEARS`, on
by default here; `-D LINK_GEARS=0` keeps the build's one rate):

| Gear | Baud | REG_72 | Data gain (REG_70) | Packets an over | Proven (Pluto, 12-08) |
| --- | --- | --- | --- | --- | --- |
| 1 | 1200 | 0x3065 | 0x00C0 | 3 | on trial |
| 2 (start) | 2400 | 0x60CB | 0x00C0 (3 kHz) | 5 | both ways |
| 3 | 4800 | 0xC195 | 0x00C0 | 5 | both ways |
| 4 | 6347 | 0xFFFF | 0x00D0 | 5 | both ways |

A new gear is put in between overs, once the channel has been quiet (`link_gear` then
`link_arm`), so neither an over of ours nor one coming in changes rate halfway; lines typed
meanwhile wait for it. The Mini starts in gear 2 at gain 0x40 (3 kHz deviation), narrower than
the link's old 0x60 (5.7 kHz). A far end has to follow: `pluto_bench.py tnc --baud auto` tries
every rate on each burst and answers at the one it heard. A real radio far end needs an
announce (not yet). 9600 two-level does not fit the chip's rate register.

## Building and running

```
python3 radios/uv5rmini/tools/mini_mod.py build radios/uv5rmini/mod/chat.c --level 4 \
  -D CHAT_TIME0=$(date +%s) -D CHAT_PA=0 -o chat.m5u
```

With the Bluetooth keyboard, build `mod/chatkbd.c` instead (chat.c on the shared layer's
keyboard host; 60,760 B of code, under the image's 64 KB limit for a module, CI warns 2 KB
before it; past that the controller moves into the base image, step B of
`docs/uv5rmini-bluetooth.md`):

```
python3 radios/uv5rmini/tools/mini_mod.py build radios/uv5rmini/mod/chatkbd.c --level 4 \
  -D CHAT_TIME0=$(date +%s) --jl-lib btctrler.a --jl-lib cpu.a:p33.c.o -o chatkbd.m5u
```

On image 8 (level 5), build `mod/chatimg.c`: the same chat on the image's own controller
(`mod/kbdimg.c`), with LE Secure Connections, which the Logitech K250 needs and which did not
fit in chatkbd.c's 64 KB beside a controller of its own:

```
python3 radios/uv5rmini/tools/mini_mod.py build radios/uv5rmini/mod/chatimg.c --level 5 \
  -D CHAT_TIME0=$(date +%s) -o chatimg.m5u
```

- `-D CHAT_PA=n`: the image's power step for an over (0, the default: the chip's leak only;
  never above `tx_pa_max()`, the radio's own stock low power).
- `-D CHAT_SECONDS=n`: end by itself after n seconds (0: run until the cable's stop).
- `-D 'CHAT_SELF="line one\nline two\n"'`: lines that type themselves (a character every
  `CHAT_SELF_MS`, from `CHAT_SELF_AT` ms; `\x01` gear up, `\x02` gear down), for the simulator
  and bench jobs.

Cable lines: `chat start call= gear= pa= time0= seq0= bat=`, `chat tx n= len= frame= pcs= seq=`,
`chat over r= pkts= pa= bat=idle/keyed`, `chat rx CALL seq= len=`, `chat gear n baud`,
`chat bat n10 mv` every 10 minutes, `chat end tx= rx= overs= pkts= bad= frames= drop=`. The
module returns lines sent << 16 | lines heard.

Tests: `mod/host/chat_host.c` (the editor, keyboard reports, keypad, pieces, and Ragtime
records against Ragtime's own worked example) and `emu_system.py --chat` (the real module on
the real image: its line as two pieces in one over, each twice, AG7EW in Morse, and the frame
read back as a Hello and a table-0 Text from AG7EW-5 that decodes to the line; with
`--chat-gear` after a shift to 4800 baud).

## On the radio

Job mini-chat-5b28392-a, 2026-12-08 01:55-02:08 UTC (chat.c of PR #399, power step 0x68, a
Ragtime test copy as AG7EW-2 behind `pluto_bench.py tnc --baud auto`, both on 440.850 MHz):
the Mini sent two typed lines (frames of 48 and 24 bytes, three packets) in one over; the Pluto
read them at 2400 baud with no bad packet, the data's deviation 2.9 kHz (95 % under) and 99 %
of its power in 7.7 kHz; Ragtime showed both lines exactly. Ragtime's reply (18 characters,
13 bytes in table 0) came back in one over and the Mini showed it. Battery 740 raw before,
738 keyed.

Job mini-chatkbd-b189017-a, 2026-12-08 05:55-06:04 UTC (chatkbd.c from b189017, power step
0x68, the BlueZ stand-in keyboard, the same Ragtime copy and Pluto): the stand-in typed
"CQ de AG7EW-5", Enter, Up, "kbd at 4800", Enter. The Mini sent the first line at 2400 baud
(2 packets), shifted to 4800 between overs and sent the second (1 packet); the Pluto read both
with no bad packet (deviation 2.9 and 3.0 kHz, 95 % under) and Ragtime showed both lines; its
reply came back and the Mini showed it. Pairing took four tries: on three the link came up and
then sat 40 s before the passkey.

Pairing stalls. On many tries that night the link came up and then sat 40 s before the
passkey, in the chat build and, later, in the keyboard-only build too. The layer's send trace
showed our pairing request leaving the radio, and hamlet's kernel log had "ACL packet for
unknown connection handle" at every stalled try and at none of the good ones: the request can
reach Linux before Linux has taken in the new connection, and it is dropped. So the stalls are
the stand-in's, a coin toss per try, and the chat's work in the loop was not shown to matter.
The fix is in the layer: it sends the request again when no answer comes (PR #415). The chat's switches from that hunt
stay for bench use: `CHAT_KEY_MS` (radio keys read every 20 ms, as the layer does), `-D
CHAT_HUSH=1` (no key reads, RF reads or drawing while the keyboard connects and pairs; off by
default), and `CHAT_DIAG` bits 1 no RF link, 2 no drawing, 4 no radio key reads, 8 no keyboard
autorepeat.
