"""Transmissions outside 70 cm that Jeff OK'd: standing bench channels (CHANNELS, any job) and
one-off tests, each tied to one bench job (OK).

The bench authorization covers 430.010-449.990 MHz only; anything else needs Jeff's OK. When he
gives it for one test, a PR adds one entry here (his merge is a second look) naming the job id,
the frequency, the last day it may run and the most power. The runner then lets that job (and no
other) claim the whole bench and send there, and passes --jeff-ok JOB to pluto_bench.py, which
checks the same entry before keying. An entry past its day is dead; delete it in a later PR.
"""
import datetime

# Standing channels outside 70 cm (Jeff 2026-12-09 5:06 PM PT: "add an appropriate 2m experimental
# digi channel to our permanent allowances at the bench"; in the project's bench authorization):
# any job, under a whole-bench claim, ID as AG7EW first and last, low power first. Jeff 2026-12-09
# 11:05 PM PT: "Let's add 223.44 as another automated testing frequency" (1.25 m simplex).
# Jeff 2026-12-17 (plan doc, PigAlarm AFSK hardening: "Yes please unrestrict current overly
# conservative cap"): both at the project rule's -3 dB, the carrier anywhere CHANNEL_SPAN_HZ from
# the channel's centre.
CHANNELS = {
    145_750_000: {
        "gain_max": -3.0,
        "why": "standing 2 m experimental/digital simplex channel (ARRL and WWARA 145.50-145.80 MHz"
               " miscellaneous and experimental segment), Jeff 2026-12-09",
    },
    223_440_000: {
        "gain_max": -3.0,
        "why": "standing 1.25 m simplex test channel, Jeff 2026-12-09 11:05 PM PT",
    },
}
CHANNEL_SPAN_HZ = 6_000     # the carrier's offset from the channel's centre at most: an FM signal
                            # 12.5 kHz wide stays inside the 25 kHz channel (145.7375-145.7625)

SPAN_HZ = 600_000           # the TX LO and the IQ image may sit this far from the entry's frequency

FM2M = {
    "hz": 146_520_000,
    "until": "2026-12-16",
    "gain_max": -30.0,
    "why": "Jeff's OK 2026-12-09 18:15Z (decision card, thread on the Mini's JieLi chip): the Pluto "
           "on 146.520 at low power, ID first and last, while the Mini's own FM tuner listens",
}

# The IC-7100 below 70 MHz (Jeff 2026-12-10 10:37 PM PT, thread hacking the Mini's FM receiver: "You
# can use the ic7100 to transmit on 1.875 and 52 MHz at low power levels"; 10:38 PM PT: "5 watts
# should be more than enough"). One steady tone in PKTUSB, so the carrier sits 1 kHz above the dial
# (hz below); the runner's ic7100.tune leaves RF power at 0 (about 2 W on HF and 6 m), and the
# send's CW ID goes out in the same mode. Entries with "rig" are for that rig only, never the Pluto.
HF160 = {
    "hz": 1_874_000,
    "rig": "ic7100",
    "mode": "PKTUSB",
    "until": "2026-12-17",
    "why": "Jeff's OK 2026-12-10 10:37 PM PT: the IC-7100 at low power (5 W at most) on 1.875 MHz"
           " (160 m) for the Mini's FM-chip direct-IF test (its 1.875 MHz IF mode)",
}
SIX = {
    "hz": 51_999_000,
    "rig": "ic7100",
    "mode": "PKTUSB",
    "until": "2026-12-17",
    "why": "Jeff's OK 2026-12-10 10:37 PM PT: the IC-7100 at low power (5 W at most) on 52 MHz"
           " (6 m) for the Mini's FM-chip divider hunt below its 65 MHz floor",
}

# The Pluto on 13 cm (Jeff 2026-12-12 13:54Z, decision card in the thread hacking the Mini's FM
# receiver: "Yes, 2405 MHz at -30 or lower"): a CW marker for the Mini's Bluetooth receiver
# (btsdrprobe modes 2 and 3, PR 477). 2405.000 MHz is inside the US 13 cm amateur band.
BT13 = {
    "hz": 2_405_000_000,
    "until": "2026-12-19",
    "gain_max": -30.0,
    "why": "Jeff's OK 2026-12-12 13:54Z (decision card): the Pluto on 2405.000 MHz (13 cm) at gain"
           " -30 or lower, ID first and last, as a marker for the Mini's Bluetooth receiver",
}

# The same channel with BLE-style data packets (Jeff 2026-12-12 16:39Z, decision card in the same
# thread: "Yes, BLE packets at -30, ID'd"): pluto_bench.py adv, adverts named AG7EW with the MCW ID
# first and last, so the Mini's Bluetooth receiver (mod/btrx.c) can show it decodes 2405 MHz.
BT13PKT = dict(
    BT13,
    packets=True,
    why="Jeff's OK 2026-12-12 16:39Z (decision card): BLE-style packets from the Pluto on 2405.000 MHz"
        " (13 cm) at gain -30 or lower, named AG7EW, ID first and last, for the Mini's Bluetooth receiver",
)

# The packets again with more of the Pluto's power (Jeff 2026-12-12 19:22Z, decision card in the same
# thread: "Yes, -10 or lower, to 12-19"): at -30 the Mini decoded none of them (runs mini-btpkt-a..c)
# though its receiver was shown tuned to 2405 (run mini-btmap-a). Packets only, 2405.000 MHz only.
BT13PKT_HI = dict(
    BT13PKT,
    gain_max=-10.0,
    why="Jeff's OK 2026-12-12 19:22Z (decision card): BLE-style packets from the Pluto on 2405.000 MHz"
        " (13 cm) at gain -10 or lower, named AG7EW, ID first and last, for the Mini's Bluetooth receiver",
)

# The same packets on 2402.000 MHz, BLE advertising channel 37 (inside 13 cm), where the Mini
# listens with its table untouched (Jeff 2026-12-12 21:14Z, decision card: "Yes, 2402.000 at -30,
# 90 s"): a check of the Pluto's packets against a real receiver after none were decoded on 2405.
BT13PKT_2402 = dict(
    BT13PKT,
    hz=2_402_000_000,
    why="Jeff's OK 2026-12-12 21:14Z (decision card): BLE-style packets from the Pluto on 2402.000 MHz"
        " (13 cm, BLE channel 37) at gain -30 or lower, named AG7EW, ID first and last, 90 s runs, to"
        " check them against the Mini's untouched Bluetooth receiver",
)

# The 2402 packets with more of the Pluto's power (Jeff 2026-12-13 00:55Z, decision card: "Yes, -10
# or lower, to 12-19"): the Pluto's own RX decoded them right (run mini-btpkt37-c, --check) but the
# Mini took none at -30 while it heard nearby devices, so the level at the Mini is the next suspect.
BT13PKT_2402_HI = dict(
    BT13PKT_2402,
    gain_max=-10.0,
    why="Jeff's OK 2026-12-13 00:55Z (decision card): BLE-style packets from the Pluto on 2402.000 MHz"
        " (13 cm, BLE channel 37) at gain -10 or lower, named AG7EW, ID first and last, to 12-19, for"
        " the Mini's untouched Bluetooth receiver",
)

# Twenty more runs of the -10 packets for the hunt for a receive level (Jeff 2026-12-13 16:32Z,
# decision card: "Yes, 20 more at -10 or lower"), ten on each frequency, to 12-19.
BT13PKT_LVL_2402 = dict(
    BT13PKT_2402_HI,
    why="Jeff's OK 2026-12-13 16:32Z (decision card): 20 more Pluto packet runs on 2402/2405 MHz at"
        " gain -10 or lower, to 12-19, named AG7EW, ID first and last; this entry 2402.000 MHz, for the"
        " Mini's receive-level hunt",
)
BT13PKT_LVL_2405 = dict(
    BT13PKT_HI,
    why="Jeff's OK 2026-12-13 16:32Z (decision card): 20 more Pluto packet runs on 2402/2405 MHz at"
        " gain -10 or lower, to 12-19, named AG7EW, ID first and last; this entry 2405.000 MHz, for the"
        " Mini's receive-level hunt",
)

# A plain CW marker (FM carrier, no audio, MCW ID first and last) on 2402.000 MHz (Jeff 2026-12-13
# 17:49Z, decision card: "Yes, CW at -10 to 12-19"): with the Pluto's packets the Mini's raw RX tap
# only shifted its DC (run mini-btlvl-a); a steady tone shows whether it is a narrow zero-IF path.
BT13CW = dict(
    BT13,
    hz=2_402_000_000,
    gain_max=-10.0,
    why="Jeff's OK 2026-12-13 17:49Z (decision card): a CW marker from the Pluto on 2402.000 MHz (13 cm)"
        " at gain -10 or lower, ID first and last, to 12-19, for the Mini's raw receive tap",
)

# STANDING 13 cm OK (Jeff 2026-12-13 17:51Z, decision card "Yes, 2400-2450 MHz standing OK", after "Can we work to reduce these prompts and
# increase automation?"): any job whose id begins with a PREFIX_OK key may use the Pluto anywhere in
# the entry's lo..hi (any test signal, packets included) at its gain_max or lower, ID first and last
# (the tools' own MCW ID), each send under the tools' own cap, until the day given. An entry with
# "lo"/"hi" is a band; its "hz" is only its middle.
BAND13 = {
    "lo": 2_400_000_000,
    "hi": 2_450_000_000,
    "hz": 2_425_000_000,
    "until": "2027-01-31",
    "gain_max": 0.0,
    "full_power": True,
    "packets": True,
    "why": "Jeff's standing OK 2026-12-13 17:51Z (decision card): the Pluto and the Mini's"
           " Bluetooth (lowest step) may send any test signal in 2400-2450 MHz (13 cm), AG7EW ID"
           " first and last, 150 s cap a send, to 2027-01-31; the Pluto up to full power (0 dB)"
           " since Jeff 2026-12-14 08:48Z (\"Let's change the rules\": the FSTV picture only"
           " reached a few inches at -10)",
}
PREFIX_OK = {
    "mini-13cm-": BAND13,
}

# No OK takes the Pluto above this, whatever its gain_max says (the tools' own cap is -30 dB; an
# entry may raise it for its job only, to here at most), unless the entry says "full_power"
# (Jeff's own word for that band): then up to FULL_POWER_CEILING, the Pluto's top gain.
GAIN_CEILING = -10.0
FULL_POWER_CEILING = 0.0

# An inbox id is used once (a refused job keeps its id), so an OK'd test lists a few ids for retries.
OK = {
    "mini-fm2m-a": FM2M,
    "mini-fm2m-b": FM2M,
    "mini-fm2m-c": FM2M,
    "mini-fmhf-a": HF160,
    "mini-fmhf-b": HF160,
    "mini-fmhf-c": HF160,
    "mini-fm6m-a": SIX,
    "mini-fm6m-b": SIX,
    "mini-fm6m-c": SIX,
    "mini-bt2405-a": BT13,
    "mini-bt2405-b": BT13,
    "mini-bt2405-c": BT13,
    "mini-bt2405-d": BT13,
    "mini-bt2405-e": BT13,
    "mini-bt2405-f": BT13,
    "mini-bt2405-g": BT13,
    "mini-bt2405-h": BT13,
    "mini-bt2405-i": BT13,
    "mini-bt2405-j": BT13,
    "mini-bt2405-k": BT13,
    "mini-bt2405-l": BT13,
    "mini-btpkt-a": BT13PKT,
    "mini-btpkt-b": BT13PKT,
    "mini-btpkt-c": BT13PKT,
    "mini-btpkt-d": BT13PKT,
    "mini-btpkt-e": BT13PKT,
    "mini-btpkt-f": BT13PKT,
    "mini-btpkthi-a": BT13PKT_HI,
    "mini-btpkthi-b": BT13PKT_HI,
    "mini-btpkthi-c": BT13PKT_HI,
    "mini-btpkthi-d": BT13PKT_HI,
    "mini-btpkthi-e": BT13PKT_HI,
    "mini-btpkthi-f": BT13PKT_HI,
    "mini-btpkt37-a": BT13PKT_2402,
    "mini-btpkt37-b": BT13PKT_2402,
    "mini-btpkt37-c": BT13PKT_2402,
    "mini-btpkt37-d": BT13PKT_2402,
    "mini-btpkt37hi-a": BT13PKT_2402_HI,
    "mini-btpkt37hi-b": BT13PKT_2402_HI,
    "mini-btpkt37hi-c": BT13PKT_2402_HI,
    "mini-btpkt37hi-d": BT13PKT_2402_HI,
    "mini-btpkt37hi-e": BT13PKT_2402_HI,
    "mini-btpkt37hi-f": BT13PKT_2402_HI,
    "mini-btlvl-a": BT13PKT_LVL_2402,
    "mini-btlvl-b": BT13PKT_LVL_2402,
    "mini-btlvl-c": BT13PKT_LVL_2402,
    "mini-btlvl-d": BT13PKT_LVL_2402,
    "mini-btlvl-e": BT13PKT_LVL_2402,
    "mini-btlvl-f": BT13PKT_LVL_2402,
    "mini-btlvl-g": BT13PKT_LVL_2402,
    "mini-btlvl-h": BT13PKT_LVL_2402,
    "mini-btlvl-i": BT13PKT_LVL_2402,
    "mini-btlvl-j": BT13PKT_LVL_2402,
    "mini-btlvl5-a": BT13PKT_LVL_2405,
    "mini-btlvl5-b": BT13PKT_LVL_2405,
    "mini-btlvl5-c": BT13PKT_LVL_2405,
    "mini-btlvl5-d": BT13PKT_LVL_2405,
    "mini-btlvl5-e": BT13PKT_LVL_2405,
    "mini-btlvl5-f": BT13PKT_LVL_2405,
    "mini-btlvl5-g": BT13PKT_LVL_2405,
    "mini-btlvl5-h": BT13PKT_LVL_2405,
    "mini-btlvl5-i": BT13PKT_LVL_2405,
    "mini-btlvl5-j": BT13PKT_LVL_2405,
    "mini-btcw-a": BT13CW,
    "mini-btcw-b": BT13CW,
    "mini-btcw-c": BT13CW,
    "mini-btcw-d": BT13CW,
    "mini-btcw-e": BT13CW,
    "mini-btcw-f": BT13CW,
    "mini-btcw-g": BT13CW,
    "mini-btcw-h": BT13CW,
    "mini-btcw-i": BT13CW,
    "mini-btcw-j": BT13CW,
}


def entry(job_id, today=None, rig="pluto"):
    """the job's entry for `rig` (an entry without "rig" is the Pluto's) while its day has not
    passed, else None: its own id's, or a standing band's whose prefix the id begins with"""
    jid = str(job_id or "")
    e = OK.get(jid)
    if e is None and jid:
        e = next((b for p, b in PREFIX_OK.items() if jid.startswith(p) and len(jid) > len(p)), None)
    if e is None or e.get("rig", "pluto") != rig:
        return None
    today = today or datetime.date.today()
    return e if today <= datetime.date.fromisoformat(e["until"]) else None


def gain_cap(job_id, default, today=None):
    """the most TX gain the job may use on the Pluto: `default` (the tools' own cap), or its OK's
    gain_max where that is higher, never above GAIN_CEILING (FULL_POWER_CEILING for an entry
    marked full_power)"""
    e = entry(job_id, today)
    if e is None or e.get("gain_max", default) <= default:
        return default
    return min(float(e["gain_max"]), FULL_POWER_CEILING if e.get("full_power") else GAIN_CEILING)


def channel_gain_cap(hz, default):
    """the most TX gain on a standing channel (hz within CHANNEL_SPAN_HZ of it): its gain_max where
    that is higher than `default`, never above FULL_POWER_CEILING; `default` off the channels"""
    c = channel(hz, CHANNEL_SPAN_HZ)
    if c is None or c["gain_max"] <= default:
        return default
    return min(float(c["gain_max"]), FULL_POWER_CEILING)


def channel(hz, span_hz=0):
    """the standing channel within span_hz of hz, else None"""
    for c, e in CHANNELS.items():
        if abs(hz - c) <= span_hz:
            return dict(e, hz=c)
    return None


def allows(job_id, hz, gain=None, today=None, span_hz=0, rig="pluto"):
    """may job_id send on hz with `rig` (within span_hz of its entry or, for the Pluto, a standing
    channel) at TX gain `gain` (the Pluto's; None: not checked)?"""
    chans = (channel(hz, span_hz),) if rig == "pluto" else ()
    for e in (entry(job_id, today, rig),) + chans:
        if e is None or not (gain is None or gain <= e["gain_max"]):
            continue
        if "lo" in e:                    # a standing band: hz inside it (LO and image within span_hz)
            if e["lo"] - span_hz <= hz <= e["hi"] + span_hz:
                return True
        elif abs(hz - e["hz"]) <= span_hz:
            return True
    return False
