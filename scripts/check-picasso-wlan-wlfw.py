#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Host/CI verification for the step-3 WLFW-over-QMI injected transport skeleton.

Compiles the REAL state machine (PicassoWlanWlfw.cpp) with a deterministic
injected-boundary harness and runs every failure-injection mode. Source-text
checks pin the honesty contract: no WCN6750/ath11k service id, no ADSP servreg
special-case, no fabricated identifiers, hardware_tested=false.

NOT a hardware test: no QRTR/QMI packet is sent to a device, no MPSS is started,
no MMIO is written. results.json records hardware_tested=false honestly.
Supports --zig for the Windows host (no clang).
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]
# Pinned protocol blueprint (SOURCE-PIN.md). Its msg ids are the ONLY accepted
# expected values; every one is re-grepped live here, fail-closed on drift.
BLUEPRINT = ROOT / 'scripts/tests/fixtures/qmi_wlfw_v01.h'
PIN_COMMIT = 'fcbdb70debc261f9df6734bbb76d81cdc88e0e26'
GENERATED = ROOT / 'package/PicassoWlfwMsgIds.generated.h'
BLUEPRINT_MACROS = [
    'QMI_WLFW_IND_REGISTER_REQ_V01', 'QMI_WLFW_FW_READY_IND_V01',
    'QMI_WLFW_WLAN_MODE_REQ_V01', 'QMI_WLFW_WLAN_CFG_REQ_V01',
    'QMI_WLFW_CAP_REQ_V01', 'QMI_WLFW_BDF_DOWNLOAD_REQ_V01',
    'QMI_WLFW_CAL_REPORT_REQ_V01', 'QMI_WLFW_MSA_INFO_REQ_V01',
    'QMI_WLFW_MSA_READY_REQ_V01', 'QMI_WLFW_HOST_CAP_REQ_V01',
]

MODES = [
    'normal', 'discovery-no-answer', 'discovery-timeout', 'wrong-service',
    'wrong-instance', 'wrong-node-port', 'fabricated-provisional', 'presence-missing',
    'cap-fail', 'config-fail', 'indreg-fail', 'ini-fail', 'msa-info-fail', 'mode-fail',
    'retransmit-exhausted', 'fifo-full', 'kick-fail', 'fw-ready-timeout',
    'msa-ready-timeout', 'stale-indication', 'tlv-overrun', 'fw-ready-malformed-tlv',
    'msa-misaligned', 'no-transport', 'restart',
]


def check(cond, msg):
    # Explicit raise (not assert) so python -O cannot disable the guard.
    if not cond:
        raise SystemExit('CHECK failed: ' + msg)


def read_generated():
    check(GENERATED.is_file(), 'generated msg id header missing: ' + str(GENERATED))
    text = GENERATED.read_text(encoding='utf8')
    m = re.search(r'^// commit = ([0-9a-f]{40})$', text, re.M)
    check(m is not None and m.group(1) == PIN_COMMIT,
          'generated.h commit is missing or not the pinned blueprint commit')
    m = re.search(r'^// sha256\(qmi_wlfw_v01\.h\) = ([0-9a-f]{64})$', text, re.M)
    check(m is not None, 'generated.h missing blueprint sha256')
    digest = m.group(1)

    table = {}
    for m in re.finditer(
            r'^\s*\{"([A-Z0-9_]+)",\s*(0x[0-9A-Fa-f]+)u,\s*(\d+),\s*"([^"]+)"\},$',
            text, re.M):
        macro, value, line, provenance = m.group(1), m.group(2), m.group(3), m.group(4)
        check(macro not in table, 'duplicate generated entry: ' + macro)
        table[macro] = (int(value, 16), int(line), provenance)
    check(set(table) == set(BLUEPRINT_MACROS),
          'generated.h entries do not match the 10 blueprint macros: ' +
          repr(sorted(set(BLUEPRINT_MACROS) ^ set(table))))

    # The exported enum and the provenance table must agree value-for-value.
    enums = {}
    for m in re.finditer(
            r'^\s*(PicassoWlfwMsg\w+)\s*=\s*(0x[0-9A-Fa-f]+)u,\s*//\s*([A-Z0-9_]+)\s+@\s+',
            text, re.M):
        enums[m.group(3)] = int(m.group(2), 16)
    check(set(enums) == set(BLUEPRINT_MACROS), 'generated enum does not cover all 10 macros')
    for macro in BLUEPRINT_MACROS:
        check(enums[macro] == table[macro][0],
              'generated enum/table disagree for ' + macro)
    return digest, table


def read_blueprint():
    # Fail closed if the pinned blueprint is missing -- never fall back to a
    # remembered value or to the generated header itself.
    check(BLUEPRINT.is_file(), 'pinned blueprint not found: ' + str(BLUEPRINT))
    text = BLUEPRINT.read_text(encoding='utf8')
    digest = hashlib.sha256(BLUEPRINT.read_bytes()).hexdigest()
    live = {}
    for m in re.finditer(
            r'^[ \t]*#define[ \t]+(QMI_WLFW_[A-Z0-9_]+)[ \t]+(0x[0-9A-Fa-f]+)[ \t]*$',
            text, re.M):
        macro = m.group(1)
        if macro not in BLUEPRINT_MACROS:
            continue
        line = text.count('\n', 0, m.start()) + 1
        check(macro not in live, 'duplicate live blueprint macro: ' + macro)
        live[macro] = (int(m.group(2), 16), line)
    check(set(live) == set(BLUEPRINT_MACROS),
          'live blueprint missing macros: ' +
          repr(sorted(set(BLUEPRINT_MACROS) ^ set(live))))
    return digest, live


def assert_blueprint_pins():
    gen_digest, table = read_generated()
    live_digest, live = read_blueprint()
    check(gen_digest == live_digest,
          'blueprint sha256 drift: generated=%s live=%s' % (gen_digest, live_digest))
    for macro in BLUEPRINT_MACROS:
        gval, gline, provenance = table[macro]
        lval, lline = live[macro]
        check(gval == lval,
              'MSG ID DRIFT %s: generated=0x%04X live-blueprint=0x%04X' %
              (macro, gval, lval))
        check(gline == lline,
              'PROVENANCE LINE DRIFT %s: generated=:%d live=:%d' %
              (macro, gline, lline))
        check(provenance == 'greearb/ath10k-ct@fcbdb70d:qmi_wlfw_v01.h:%d' % lline,
              'provenance string mismatch for ' + macro + ': ' + provenance)
    values = [table[m][0] for m in BLUEPRINT_MACROS]
    check(len(set(values)) == len(values), 'generated msg ids are not pairwise distinct')
    print('PASS blueprint pin: 10/10 msg ids + lines + sha256 match live grep')


def main():
    global BLUEPRINT
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--cxx', default=shutil.which('clang++'))
    p.add_argument('--zig', action='store_true', help='use "python -m ziglang c++"')
    p.add_argument('--blueprint', type=Path, default=BLUEPRINT,
                   help='protocol blueprint header (default: in-repo ISC fixture)')
    a = p.parse_args()
    BLUEPRINT = a.blueprint
    out = a.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    cxx = ['python', '-m', 'ziglang', 'c++'] if a.zig else [a.cxx]
    if not a.zig and not a.cxx:
        raise SystemExit('no C++ compiler: pass --cxx or --zig')
    inc = [x for d in (ROOT / 'package', ROOT / 'drivers/NativeWlan', ROOT / 'scripts/tests')
           for x in ('-I', str(d))]
    ext = '.exe' if __import__('os').name == 'nt' else ''
    runs = []

    def run(name, cmd):
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=180)
        (out / (name + '.log')).write_text(r.stdout + r.stderr, encoding='utf8', newline='\n')
        if r.returncode:
            raise RuntimeError(name + '\n' + r.stdout + r.stderr)
        runs.append(dict(name=name, passed=True))
        return r.stdout

    # 1) Source-text honesty checks (raise, not assert).
    hdr = (ROOT / 'package/PicassoWlanWlfw.h').read_text(encoding='utf8')
    impl = (ROOT / 'package/PicassoWlanWlfw.cpp').read_text(encoding='utf8')
    for needle in ['cfg->service = 0; cfg->instance = 0', 'cfg->provisional = true',
                   '0x8ba00000ULL', '0x200000ULL', '0xa0000000ULL', '0x10000000ULL',
                   'PICASSO_WLAN_WLFW_SID       0xc0u', 'PICASSO_WLAN_WLFW_SID_IPA   0x521u']:
        check(needle in hdr or needle in impl, 'missing pinned honesty constant: ' + needle)
    # Forbid fabricating a Picasso service id from the WCN6750 reference and
    # forbid reusing the ADSP servreg special-case in the implementation body.
    for forbidden in ['ATH11K_QMI_WLFW_SERVICE_ID_V01', 'WCN6750', 'service==0x42',
                      '0x89200000', '0x02800000', 'ath10k']:
        check(forbidden.lower() not in impl.lower(), 'forbidden symbol in skeleton: ' + forbidden)
    # Header blind-spot: a fabricated WCN6750/ath11k service id must never be
    # minted in the header either. Source attributions in comments are allowed
    # (they carry the "SECOND-HAND / never injected" disclaimer); only the
    # concrete fabricated-id symbol is forbidden.
    check('ATH11K_QMI_WLFW_SERVICE_ID_V01' not in hdr,
          'fabricated WCN6750 service id in header')
    check('svc.service != cfg->service || svc.instance != cfg->instance' in impl,
          'missing four-dimensional discovery match (modem binding)')
    check('cfg->provisional || unresolved' in impl, 'missing fabrication guard')
    check('hardwareTouched = false' in impl, 'missing hardwareTouched=false invariant')

    # 1b) Fail-closed blueprint comparison: re-grep the pinned header and demand
    # that every generated msg id, its source line and the pin sha256 still match.
    # A hand-edited generated.h or a moved blueprint makes this script exit non-zero.
    assert_blueprint_pins()

    # 2) Compile + run the real skeleton across every mode.
    exe = out / ('wlfw-host' + ext)
    run('wlfw-compile', cxx + ['-std=c++17', '-O1', '-Wall', '-Wextra', '-Werror',
        '-fno-exceptions', '-fno-rtti', *inc,
        str(ROOT / 'scripts/tests/picasso-wlan-wlfw-host.cpp'),
        str(ROOT / 'package/PicassoWlanWlfw.cpp'), '-o', str(exe)])
    for mode in MODES:
        run('wlfw-' + mode, [str(exe), mode])

    inputs = [ROOT / 'package/PicassoWlanWlfw.h', ROOT / 'package/PicassoWlanWlfw.cpp',
              GENERATED, ROOT / 'scripts/gen-wlfw-expected.py',
              ROOT / 'scripts/tests/picasso-wlan-wlfw-host.cpp', Path(__file__)]
    (out / 'results.json').write_text(json.dumps(dict(
        passed=True, skipped=False, hardware_tested=False, kernel_sdk_compiled=False,
        service_id_provisional=True, scope=__doc__, runs=runs,
        note='offline injected WLFW/QMI transport only; no QRTR/QMI to device, no MPSS, no MMIO',
        inputs={str(p.relative_to(ROOT)): hashlib.sha256(p.read_bytes()).hexdigest() for p in inputs}),
        indent=2) + '\n', encoding='utf8', newline='\n')
    print('PASS WLFW/QMI skeleton: %d modes + source honesty pins' % len(MODES))


if __name__ == '__main__':
    main()
