"""One-off transmissions outside 70 cm that Jeff OK'd, each tied to one bench job.

The bench authorization covers 430.010-449.990 MHz only; anything else needs Jeff's OK. When he
gives it for one test, a PR adds one entry here (his merge is a second look) naming the job id,
the frequency, the last day it may run and the most power. The runner then lets that job (and no
other) claim the whole bench and send there, and passes --jeff-ok JOB to pluto_bench.py, which
checks the same entry before keying. An entry past its day is dead; delete it in a later PR.
"""
import datetime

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


def allows(job_id, hz, gain=None, today=None, span_hz=0):
    """may job_id send on hz (within span_hz of its entry) at TX gain `gain` (None: not checked)?"""
    e = entry(job_id, today)
    if e is None or abs(hz - e["hz"]) > span_hz:
        return False
    return gain is None or gain <= e["gain_max"]
