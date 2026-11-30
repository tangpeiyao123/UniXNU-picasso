#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Export the WLFW 11-step msg ids from the PINNED ath10k-ct protocol blueprint.

No msg id is hand-written here: every value and its line number are scraped from
--hdr at generation time. The output header is the single source of truth for
PicassoWlanWlfw.h and the host harness; the check script re-greps the blueprint
at runtime and fails closed on any drift.

Usage:
  python scripts/gen-wlfw-expected.py --hdr <qmi_wlfw_v01.h> --out <generated.h>
"""
import argparse
import hashlib
import re
import sys
from pathlib import Path

COMMIT = 'fcbdb70debc261f9df6734bbb76d81cdc88e0e26'
REPO = 'greearb/ath10k-ct'
BLUEPRINT = 'qmi_wlfw_v01.h'

# (enum suffix, blueprint macro) -- FW_READY is an IND, not a REQ.
MACROS = [
    ('IND_REGISTER', 'QMI_WLFW_IND_REGISTER_REQ_V01'),
    ('FW_READY',     'QMI_WLFW_FW_READY_IND_V01'),
    ('WLAN_MODE',    'QMI_WLFW_WLAN_MODE_REQ_V01'),
    ('WLAN_CFG',     'QMI_WLFW_WLAN_CFG_REQ_V01'),
    ('CAP',          'QMI_WLFW_CAP_REQ_V01'),
    ('BDF_DOWNLOAD', 'QMI_WLFW_BDF_DOWNLOAD_REQ_V01'),
    ('CAL_REPORT',   'QMI_WLFW_CAL_REPORT_REQ_V01'),
    ('MSA_INFO',     'QMI_WLFW_MSA_INFO_REQ_V01'),
    ('MSA_READY',    'QMI_WLFW_MSA_READY_REQ_V01'),
    ('HOST_CAP',     'QMI_WLFW_HOST_CAP_REQ_V01'),
]
ENUM_NAMES = {
    'IND_REGISTER': 'PicassoWlfwMsgIndRegister',
    'FW_READY':     'PicassoWlfwMsgFwReadyInd',
    'WLAN_MODE':    'PicassoWlfwMsgWlanMode',
    'WLAN_CFG':     'PicassoWlfwMsgWlanCfg',
    'CAP':          'PicassoWlfwMsgCap',
    'BDF_DOWNLOAD': 'PicassoWlfwMsgBdfDownload',
    'CAL_REPORT':   'PicassoWlfwMsgCalReport',
    'MSA_INFO':     'PicassoWlfwMsgMsaInfo',
    'MSA_READY':    'PicassoWlfwMsgMsaReady',
    'HOST_CAP':     'PicassoWlfwMsgHostCap',
}

# One regex as specified: nine *_REQ_V01 macros plus the FW_READY IND macro.
MACRO_RE = re.compile(
    r'^[ \t]*#define[ \t]+QMI_WLFW_'
    r'(?:(IND_REGISTER|HOST_CAP|MSA_INFO|MSA_READY|CAP|BDF_DOWNLOAD|'
    r'CAL_REPORT|WLAN_CFG|WLAN_MODE)_REQ_V01|FW_READY_IND_V01)'
    r'[ \t]+(0x[0-9A-Fa-f]+)[ \t]*$',
    re.MULTILINE,
)


def export(hdr_path: Path):
    text = hdr_path.read_text(encoding='utf8')
    found = {}
    for m in MACRO_RE.finditer(text):
        macro = m.group(0).split()[1]
        suffix = 'FW_READY' if macro == 'QMI_WLFW_FW_READY_IND_V01' else m.group(1)
        line = text.count('\n', 0, m.start()) + 1
        value = int(m.group(2), 16)
        if suffix in found:
            raise SystemExit('duplicate blueprint macro for %s (lines %d, %d)'
                             % (macro, found[suffix][2], line))
        found[suffix] = (macro, value, line)

    missing = [macro for _, macro in MACROS if not any(v[0] == macro for v in found.values())]
    if missing:
        raise SystemExit('blueprint macro(s) missing: ' + ', '.join(missing))
    values = [v[1] for v in found.values()]
    if len(set(values)) != len(values):
        raise SystemExit('blueprint msg ids are not pairwise distinct: ' + repr(values))
    return found, hashlib.sha256(hdr_path.read_bytes()).hexdigest()


def render(found, digest):
    provenance = lambda suffix: '%s@%s:%s:%d' % (
        REPO, COMMIT[:8], BLUEPRINT, found[suffix][2])
    out = [
        '// SPDX-License-Identifier: BSD-2-Clause-Patent',
        '// GENERATED FILE -- DO NOT EDIT BY HAND.',
        '// Regenerate: python scripts/gen-wlfw-expected.py --hdr <qmi_wlfw_v01.h> '
        '--out package/PicassoWlfwMsgIds.generated.h',
        '// Blueprint: %s@%s:%s' % (REPO, COMMIT, BLUEPRINT),
        '// sha256(qmi_wlfw_v01.h) = %s' % digest,
        '// commit = %s' % COMMIT,
        '#ifndef PICASSO_WLFW_MSG_IDS_GENERATED_H',
        '#define PICASSO_WLFW_MSG_IDS_GENERATED_H',
        '#include <stdint.h>',
        '',
        '// Every value below is exported from the pinned blueprint; the comment',
        '// on each entry is its exact source line. No hand-written msg id.',
        'enum PicassoWlfwMsgId : uint32_t {',
    ]
    for suffix, _ in MACROS:
        macro, value, line = found[suffix]
        out.append('    %-24s = 0x%04Xu, // %s @ %s@%s:%s:%d' % (
            ENUM_NAMES[suffix], value, macro, REPO, COMMIT[:8], BLUEPRINT, line))
    out += [
        '};',
        '',
        '// Machine-readable provenance table: (blueprint macro, exported value,',
        '// blueprint line, full provenance). The check script re-greps the live',
        '// blueprint and compares every value against this table (fail-closed).',
        'struct PicassoWlfwExpectedEntry {',
        '    const char *macro;',
        '    uint32_t value;',
        '    unsigned line;',
        '    const char *provenance;',
        '};',
        '[[maybe_unused]] static const PicassoWlfwExpectedEntry picasso_wlfw_expected[] = {',
    ]
    for suffix, _ in MACROS:
        macro, value, line = found[suffix]
        out.append('    {"%s", 0x%04Xu, %d, "%s"},' % (
            macro, value, line, provenance(suffix)))
    out += [
        '};',
        '[[maybe_unused]] static const unsigned picasso_wlfw_expected_len =',
        '    sizeof(picasso_wlfw_expected) / sizeof(picasso_wlfw_expected[0]);',
        '',
        '#endif // PICASSO_WLFW_MSG_IDS_GENERATED_H',
        '',
    ]
    return '\n'.join(out)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--hdr', type=Path, required=True, help='pinned qmi_wlfw_v01.h')
    p.add_argument('--out', type=Path, required=True, help='generated header path')
    a = p.parse_args()
    if not a.hdr.is_file():
        raise SystemExit('blueprint header not found: ' + str(a.hdr))
    found, digest = export(a.hdr)
    a.out.parent.mkdir(parents=True, exist_ok=True)
    a.out.write_text(render(found, digest), encoding='utf8', newline='\n')
    print('PASS export %d msg ids from %s (sha256=%s)' % (len(found), a.hdr, digest[:12]))
    for suffix, _ in MACROS:
        macro, value, line = found[suffix]
        print('  0x%04X %-32s :%d' % (value, macro, line))
    return 0


if __name__ == '__main__':
    sys.exit(main())
