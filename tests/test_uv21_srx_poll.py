"""[S12] the UV-21 receiver core's packet poll (radios/uv21/mod/sottorx_core.h, the sottorx module's
and the port's built-in receiver's) against a scripted BK4829 FSK receiver on this machine
(radios/uv21/sotto/srx_poll_host.c). Needs only a C compiler."""
import os
import subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
def _poll_host(tmp_path, *flags):
    exe = tmp_path / ("srxp" + "".join(f.replace("-D", "_").replace("=", "") for f in flags))
    subprocess.run([os.environ.get("CC", "cc"), "-O1", "-std=c99", "-Wall", "-Werror",
                    "-DSR_58=0x00E9u", "-DSR_72=0x60CBu", "-DSR_BAUD=2400u", "-DSR_2B_OR=0x0400u", *flags,
                    "-I" + os.path.join(ROOT, "radios", "uv21", "mod"),
                    os.path.join(ROOT, "radios", "uv21", "sotto", "srx_poll_host.c"), "-o", str(exe)], check=True)
    return lambda stray, sync: subprocess.run([str(exe), str(stray), str(sync)], capture_output=True,
                                              text=True, check=True).stdout.split()


def test_idle_keep_holds_a_packet_that_a_rearm_on_a_stray_rx_done_loses(tmp_path):
    """an RX-done with no sync just before the first packet (on noise or the lead-in) leaves the
    receiver armed: re-arming there cleared the chip's bit lock in the preamble, the K6 pager's
    first-packet loss that its idlekeep fixed. SR_IDLE_REARM=1 (the default: the UV-21's BK4829
    gave no such RX-done on air, s12p0-old-2 / new-2) re-arms and loses it."""
    keep, rearm = _poll_host(tmp_path, "-DSR_IDLE_REARM=0"), _poll_host(tmp_path)
    for stray, sync in [(0, 200), (100, 150), (130, 150), (30, 200)]:
        assert keep(stray, sync) == ["syncs=1", "got=128", "rearm_in_preamble=0"], (stray, sync)
    assert rearm(100, 150) == ["syncs=0", "got=-1", "rearm_in_preamble=1"]
    assert rearm(30, 200) == ["syncs=1", "got=128", "rearm_in_preamble=0"]
