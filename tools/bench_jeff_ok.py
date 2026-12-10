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
CHANNELS = {
    145_750_000: {
        "gain_max": -30.0,
        "why": "standing 2 m experimental/digital simplex channel (ARRL and WWARA 145.50-145.80 MHz"
               " miscellaneous and experimental segment), Jeff 2026-12-09",
    },
    223_440_000: {
        "gain_max": -30.0,
        "why": "standing 1.25 m simplex test channel, Jeff 2026-12-09 11:05 PM PT",
    },
}
CHANNEL_SPAN_HZ = 12_500    # the signal (25 kHz wide at most) stays inside its channel

SPAN_HZ = 600_000           # the TX LO and the IQ image may sit this far from the entry's frequency

FM2M = {
    "hz": 146_520_000,
    "until": "2026-12-16",
    "gain_max": -30.0,
    "why": "Jeff's OK 2026-12-09 18:15Z (decision card, thread on the Mini's JieLi chip): the Pluto "
           "on 146.520 at low power, ID first and last, while the Mini's own FM tuner listens",
}

# An inbox id is used once (a refused job keeps its id), so an OK'd test lists a few ids for retries.
OK = {
    "mini-fm2m-a": FM2M,
    "mini-fm2m-b": FM2M,
    "mini-fm2m-c": FM2M,
}


def entry(job_id, today=None):
    """the job's entry while its day has not passed, else None"""
    e = OK.get(str(job_id or ""))
    if e is None:
        return None
    today = today or datetime.date.today()
    return e if today <= datetime.date.fromisoformat(e["until"]) else None


def channel(hz, span_hz=0):
    """the standing channel within span_hz of hz, else None"""
    for c, e in CHANNELS.items():
        if abs(hz - c) <= span_hz:
            return dict(e, hz=c)
    return None


def allows(job_id, hz, gain=None, today=None, span_hz=0):
    """may job_id send on hz (within span_hz of its entry or a standing channel) at TX gain `gain`
    (None: not checked)?"""
    for e in (entry(job_id, today), channel(hz, span_hz)):
        if e is not None and abs(hz - e["hz"]) <= span_hz and (gain is None or gain <= e["gain_max"]):
            return True
    return False
