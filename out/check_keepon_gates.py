#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""§9.129 keep-on-gated tri-state static assertions.

Asserts the three boot-arg gates (pump / geometry / keepon) and that
cfg.keepAopOn skips the aop(false) that poisoned the last boot. Also asserts
NO new boot-arg literal was introduced (args line must stay at 1018B).

Exit codes: PASS=0, FAIL=1, INVALID=2 (missing/unreadable source).
Use --root to point at a (possibly mutated) source tree for mutation tests.
"""
import argparse
import re
import sys
from pathlib import Path

DEFAULT_ROOT = Path(__file__).resolve().parents[1]
FILES = (
    "package/PicassoSmp2pDevice.cpp",
    "package/PicassoWlanStage1Adapter.cpp",
    "package/PicassoWlanModemPil.cpp",
    "package/PicassoWlanModemPil.h",
)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--root", type=Path, default=DEFAULT_ROOT)
    a = ap.parse_args()
    root = a.root.resolve()

    src = {}
    for rel in FILES:
        p = root / rel
        try:
            src[rel] = p.read_text(encoding="utf8")
        except (OSError, UnicodeError) as e:
            print("INVALID: cannot read %s: %s" % (p, e), file=sys.stderr)
            return 2

    pump = src["package/PicassoSmp2pDevice.cpp"]
    stage = src["package/PicassoWlanStage1Adapter.cpp"]
    pil = src["package/PicassoWlanModemPil.cpp"]
    hdr = src["package/PicassoWlanModemPil.h"]

    checks = [
        ("pump gate ==1 || ==3",
         bool(re.search(r"mpssOnline==1\s*\|\|\s*mpssOnline==3", pump))),
        ("geometry gate ==2 || ==3",
         bool(re.search(r"mpssOnline == 2\s*\|\|\s*mpssOnline == 3", stage))),
        ("keepon gate ==3 -> cfg.keepAopOn=true",
         bool(re.search(r"mpssOnline==3\)\s*\n\s*cfg\.keepAopOn\s*=\s*true\s*;", stage))),
        ("config field bool keepAopOn", "bool keepAopOn;" in hdr),
        ("default cfg->keepAopOn=false",
         bool(re.search(r"cfg->keepAopOn\s*=\s*false\s*;", pil))),
        ("aop(false) skip guarded by !keepAopOn",
         bool(re.search(r"if\s*\(!s->quarantined\s*&&\s*s->aop\s*&&\s*!r->cfg->keepAopOn\)", pil))
         and "aop(r->io->context, false)" in pil),
        ("no new boot-arg literal sheng-wlan-aop-keepon",
         not any("sheng-wlan-aop-keepon" in v for v in src.values())),
    ]

    failed = []
    for name, ok in checks:
        print("%s %s" % ("PASS" if ok else "FAIL", name))
        if not ok:
            failed.append(name)

    if failed:
        print("FAIL: %d gate assertion(s) failed" % len(failed))
        return 1
    print("PASS: all 7 §9.129 keepon-gate assertions hold")
    return 0


if __name__ == "__main__":
    sys.exit(main())
