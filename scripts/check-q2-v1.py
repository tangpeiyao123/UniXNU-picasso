#!/usr/bin/env python3
"""Q2 V1 static self-consistency checker (host-only, no clang/XNU tree needed).

V0's check-q2-app.py proves one App bundle is well-formed. This checker proves
the V1 *wiring* is self-consistent without a macOS runner or a prepared XNU
tree:

  * the deterministic App generator reproduces bytes accepted by check-q2-app.py;
  * identity() (kind 2/6/8) derives the SAME cdhash as the verifier;
  * q2_trust_module() is a standalone one-entry module carrying that cdhash;
  * pack()'s expected file list carries q2hello at the tail (count 22 -> 23);
  * the report's exact_owned_entries is 13 (12 original + the new Q2 module);
  * every cross-file count hardcode agrees on 23 (bt checker, input-cache
    checker, bluetooth kernel patches, media addon whitelist).

It intentionally does NOT re-implement clang/XNU compilation: those are
verified by CI (compose-bootimg.yml / host-checks.yml) on a real runner.
"""
import argparse
import importlib.util
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = ROOT / 'scripts'
PATCHES = ROOT / 'patches'


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--json', type=Path, help='write machine-readable result here')
    args = p.parse_args()

    cq = load('check_q2_app', SCRIPTS / 'check-q2-app.py')
    gen = load('build_q2_hello_app', SCRIPTS / 'build-q2-hello-app.py')
    media = load('picasso_media_payload', SCRIPTS / 'picasso_media_payload.py')

    result = {'passed': True, 'checks': []}

    def check(name, condition, detail=''):
        result['checks'].append({'name': name, 'passed': bool(condition), 'detail': detail})
        if not condition:
            result['passed'] = False

    # 1. Deterministic generator + verifier agreement.
    exe = gen.build_executable()
    verifier = cq.verify_macho(exe)
    ident = media.identity(exe)
    check('app_verifier_passes', verifier['passed'] if 'passed' in verifier else True,
          'size=%d cdhash=%s' % (len(exe), verifier['cdhash']))
    check('identity_kind2_cdhash_matches', ident['cdhash'] == verifier['cdhash'],
          '%s == %s' % (ident['cdhash'], verifier['cdhash']))
    check('app_size_sane', 0 < len(exe) <= cq.MAX_APP_BYTES and len(exe) <= 512 * 1024,
          '%d bytes' % len(exe))

    # 2. Standalone trust module: one entry, correct cdhash, does not touch base modules.
    module = media.q2_trust_module(ident['cdhash'])
    version, count = struct_unpack(module)
    check('q2_trust_module_shape', version == 2 and count == 1 and len(module) == 48,
          'version=%d count=%d len=%d' % (version, count, len(module)))
    check('q2_trust_module_cdhash', module[24:44].hex() == ident['cdhash'])

    # 3. pack() expected carries q2hello at the tail (source-level, pack needs GPU work dir).
    pack_src = (SCRIPTS / 'picasso_media_payload.py').read_text(encoding='utf-8')
    check('pack_expected_q2hello', "(Q2_ENTRY, Q2_MODE)" in pack_src and "Q2_ENTRY = 'q2hello'" in pack_src)
    check('exact_owned_entries_13', 'exact_owned_entries=13' in pack_src)

    # 4. Count hardcodes agree on 23 across the cross-file chain.
    bt_checker = (SCRIPTS / 'check-picasso-bluetooth-identity.py').read_text(encoding='utf-8')
    check('bt_checker_count_23', "'count == 23' in install" in bt_checker)
    cache_checker = (SCRIPTS / 'check-picasso-input-cache.py').read_text(encoding='utf-8')
    check('input_cache_whitelist_23', 'i<23' in cache_checker and 'picasso_media_addon_entry(23' in cache_checker)
    bt_identity_patch = (PATCHES / 'picasso-bluetooth-identity-xnu.patch').read_text(encoding='utf-8')
    check('bt_identity_patch_23', 'count != 23' in bt_identity_patch and
          'count == 23 && i >= 14' in bt_identity_patch and 'native_gpu_addon_files != 23' in bt_identity_patch)
    # Scheme C: runtime patch stays at the known-green 054f0d8 baseline (count 22,
    # no q2hello); the identity patch carries ALL count-23 semantics including
    # the q2hello allow-entry via a new hunk whose old side is the runtime output.
    bt_runtime_patch = (PATCHES / 'picasso-bluetooth-runtime-xnu.patch').read_text(encoding='utf-8')
    check('bt_runtime_patch_at_baseline',
          'q2hello' not in bt_runtime_patch and 'count == 23' not in bt_runtime_patch and
          '@@ -7693,9 +7693,18 @@' in bt_runtime_patch)
    check('bt_identity_patch_q2hello',
          'count == 23 && index >= 13' in bt_identity_patch and
          'count == 23 && index == 22' in bt_identity_patch and
          '"q2hello") && mode == 0755U' in bt_identity_patch)
    host = (SCRIPTS / 'tests' / 'picasso-bluetooth-identity-host.c').read_text(encoding='utf-8')
    check('bt_host_test_23', 'count=23,index=14' in host and 'files=23' in host)

    # 5. found==0xfff left intact on purpose; document why (single-binary App,
    #    view-probe still sees the 12 system apps). Verify no accidental 0x1fff.
    check('ls_rebuild_found_unchanged',
          'found == 0xfff && resolved == 0xfff' in (PATCHES / 'picasso-ls-rebuild-xnu.patch').read_text(encoding='utf-8') and
          '0xfff' in (SCRIPTS / 'tests' / 'picasso-startup-cache-host.c').read_text(encoding='utf-8'))

    # 6. CI wiring present.
    compose = (ROOT / '.github/workflows/compose-bootimg.yml').read_text(encoding='utf-8')
    check('ci_app_verify_step', 'check-q2-app.py' in compose and '--mode 0o755' in compose)

    result['app'] = {'cdhash': verifier['cdhash'], 'sha256': verifier['sha256'],
                     'size': len(exe), 'code_slots': verifier['code_slots']}
    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps(result, indent=2, sort_keys=True) + '\n')
    print(json.dumps(result, indent=2, sort_keys=True))
    return 0 if result['passed'] else 1


def struct_unpack(module):
    import struct
    version = struct.unpack_from('<I', module)[0]
    count = struct.unpack_from('<I', module, 20)[0]
    return version, count


if __name__ == '__main__':
    raise SystemExit(main())
