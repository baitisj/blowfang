"""tools/fw_check.py: the checkers' self-tests on hand-written code (no compiler or radio build),
and the target table's shape. The real images are checked in each radio's CI job.
SPDX-License-Identifier: MIT
"""
import os
import subprocess
import sys

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))

from fwcheck import selftest  # noqa: E402
from fwcheck.targets import TARGETS  # noqa: E402

HAVE_OBJDUMP = subprocess.run(["sh", "-c", "command -v llvm-objdump"], capture_output=True).returncode == 0


@pytest.mark.skipif(not HAVE_OBJDUMP, reason="llvm-objdump not installed")
@pytest.mark.parametrize("case", selftest.CASES, ids=lambda f: f.__name__)
def test_selftest(case, tmp_path):
    case(str(tmp_path))


def test_every_target_names_its_radio_and_input():
    for name, t in TARGETS.items():
        assert t.get("radio"), name
        assert sum(k in t for k in ("elf", "elfs", "sources")) == 1, name
        if "sources" in t:
            assert t.get("base") in TARGETS or t.get("room"), name
            assert t.get("entry"), name


def test_list_runs():
    r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "fw_check.py"), "--list"],
                       capture_output=True, text=True, check=True)
    for name in TARGETS:
        assert name in r.stdout
