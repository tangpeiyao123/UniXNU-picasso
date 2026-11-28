#!/usr/bin/env python3
"""Q2 offline App-bundle verifier (V0, fail-closed, zero side effects).

Validates that a candidate App can be *carried* by the Picasso Q2 payload
contract: an Info.plist with the LS-required keys plus a thin arm64
MH_EXECUTE Mach-O whose ad-hoc SHA256 signature is byte-consistent. This is
the offline half of §8.5 / BRINGUP_STATE.md §9: it proves the wire format is
accepted, NOT that the App launches (SpringBoard/LS network/FairPlay/SE are
out of scope).

V0 scope (per lead-review ruling 2026-11-28):
 - standalone; does NOT import or modify make()/existing checkers/patches
 - fail-closed: any mismatch -> exit != 0 and passed=false JSON
 - self-test builds a synthetic valid fixture in memory (no external binary,
   `out/` is gitignored and not present in a clean tree)

Usage:
  python check-q2-app.py --app /path/to/Foo.app
  python check-q2-app.py --self-test
  python check-q2-app.py --app /path/to/Foo.app --json out.json
"""
import argparse
import hashlib
import json
import plistlib
import struct
import sys
from pathlib import Path

# Mach-O / codesigning constants (same wire rules as picasso_ui_trust.py, which
# is already proven on-device for kind=2 BlueTool / BlueTool-adjacent binaries).
MH_MAGIC_64 = 0xFEEDFACF
CPU_TYPE_ARM64 = 0x0100000C
MH_EXECUTE = 2
LC_CODE_SIGNATURE = 0x1D
SUPERBLOB_MAGIC = 0xFADE0CC0
CODEDIRECTORY_MAGIC = 0xFADE0C02
CD_HASH_SIZE = 32
CD_HASH_TYPE_SHA256 = 2
SUPPORTED_PAGE_SHIFTS = (12, 14)
CD_VERSION_MIN, CD_VERSION_MAX = 0x20001, 0x20600
CD_FLAG_ADHOC = 0x2
# Payload FAT is 96 MiB / 95% gate shared with the WiFi addon; an App must be
# a few-hundred-KB-class single binary. Bound the read to fail closed before
# a hostile oversized input can exhaust memory.
MAX_APP_BYTES = 16 * 1024 * 1024
REQUIRED_MODE = 0o755

REQUIRED_PLIST_KEYS = {
    'CFBundleIdentifier': str,
    'CFBundleExecutable': str,
    'CFBundlePackageType': str,
    'MinimumOSVersion': str,
}


class CheckFailure(Exception):
    pass


def _check(condition, message):
    if not condition:
        raise CheckFailure(message)


def verify_plist(bundle):
    info = bundle / 'Info.plist'
    _check(info.is_file(), 'Info.plist missing')
    try:
        with info.open('rb') as handle:
            meta = plistlib.load(handle)
    except Exception as exc:  # malformed plist is a hard failure
        raise CheckFailure('Info.plist unreadable: %s' % exc)
    _check(isinstance(meta, dict), 'Info.plist is not a dict')
    for key, typ in REQUIRED_PLIST_KEYS.items():
        _check(key in meta, 'Info.plist missing %s' % key)
        _check(isinstance(meta[key], typ), 'Info.plist %s has wrong type' % key)
    _check(meta['CFBundlePackageType'] == 'APPL', 'CFBundlePackageType != APPL')
    _check(meta['CFBundleIdentifier'], 'CFBundleIdentifier empty')
    _check(meta['CFBundleExecutable'], 'CFBundleExecutable empty')
    _check(meta['MinimumOSVersion'], 'MinimumOSVersion empty')
    return meta


def verify_macho(data):
    """Return identity dict for an ad-hoc-signed thin arm64 MH_EXECUTE."""
    _check(len(data) >= 32, 'Mach-O too short')
    _check(struct.unpack_from('<I', data)[0] == MH_MAGIC_64, 'Not a 64-bit Mach-O')
    _, cpu, _, kind, commands, command_bytes, _, _ = struct.unpack_from('<8I', data)
    _check(cpu == CPU_TYPE_ARM64, 'cpu type != arm64')
    _check(kind == MH_EXECUTE, 'filetype != MH_EXECUTE (expected 2)')
    _check(32 + command_bytes <= len(data), 'load commands exceed file')

    cursor, signatures = 32, []
    for _ in range(commands):
        _check(cursor + 8 <= 32 + command_bytes, 'Truncated load command')
        command, size = struct.unpack_from('<2I', data, cursor)
        _check(size >= 8 and cursor + size <= 32 + command_bytes, 'Invalid load command size')
        if command == LC_CODE_SIGNATURE:
            _check(size == 16, 'Invalid LC_CODE_SIGNATURE size')
            signatures.append(struct.unpack_from('<2I', data, cursor + 8))
        cursor += size
    _check(cursor == 32 + command_bytes, 'Load commands do not fill header')
    _check(len(signatures) == 1, 'Require exactly one LC_CODE_SIGNATURE')

    offset, length = signatures[0]
    _check(offset >= cursor, 'Signature overlaps load commands')
    _check(length >= 12 and offset + length == len(data), 'Invalid signature extent')
    signature = data[offset:]
    magic, extent, count = struct.unpack_from('>3I', signature)
    _check(magic == SUPERBLOB_MAGIC, 'Invalid superblob magic')
    _check(12 + count * 8 <= extent <= length, 'Invalid superblob extent')

    directories = []
    for index in range(count):
        slot, start = struct.unpack_from('>2I', signature, 12 + index * 8)
        _check(start >= 12 + count * 8 and start + 8 <= extent, 'Invalid blob offset')
        blob_magic, size = struct.unpack_from('>2I', signature, start)
        _check(size >= 8 and start + size <= extent, 'Invalid blob size')
        if slot == 0:
            _check(blob_magic == CODEDIRECTORY_MAGIC and size >= 44, 'Invalid primary CodeDirectory')
            directories.append(signature[start:start + size])
    _check(len(directories) == 1, 'Require one primary CodeDirectory')

    directory = directories[0]
    _, _, version, flags, hash_offset, identifier, special, slots, limit = struct.unpack_from('>9I', directory)
    hash_size, hash_type, _, page_shift = directory[36:40]
    _check(CD_VERSION_MIN <= version <= CD_VERSION_MAX, 'Unsupported CodeDirectory version')
    _check(flags & CD_FLAG_ADHOC, 'Signature is not ad-hoc')
    _check(hash_size == CD_HASH_SIZE and hash_type == CD_HASH_TYPE_SHA256, 'Require SHA256 code slots')
    _check(page_shift in SUPPORTED_PAGE_SHIFTS, 'Unsupported code slot size')
    page_size = 1 << page_shift
    _check(limit == offset, 'Signed extent does not cover code up to signature')
    _check(slots == (limit + page_size - 1) // page_size, 'Wrong number of code slots')
    _check(44 <= identifier < len(directory), 'Invalid CodeDirectory identifier offset')
    _check(b'\0' in directory[identifier:], 'CodeDirectory identifier not NUL-terminated')
    _check(hash_offset >= special * CD_HASH_SIZE, 'Invalid special slot offset')
    _check(hash_offset + slots * CD_HASH_SIZE <= len(directory), 'Code slots exceed CodeDirectory')

    for slot in range(slots):
        page = data[slot * page_size:min((slot + 1) * page_size, limit)]
        expected = directory[hash_offset + slot * CD_HASH_SIZE:hash_offset + (slot + 1) * CD_HASH_SIZE]
        _check(hashlib.sha256(page).digest() == expected, 'Code page %d differs from signature' % slot)

    return {
        'sha256': hashlib.sha256(data).hexdigest(),
        'cdhash': hashlib.sha256(directory).digest()[:20].hex(),
        'code_page_bytes': page_size,
        'code_slots': slots,
        'signed_bytes': limit,
        'size': len(data),
    }


def verify_app(bundle, mode=None):
    """Verify an App bundle.

    `mode` is the payload-declared permission (from the media.addon entry
    metadata), NOT the host filesystem mode: on Windows os.chmod cannot store
    Unix execute bits, and in the real Q2 flow the binary is unpacked from the
    addon where the mode lives as a 32-bit field. When omitted, fall back to
    the host stat mode (useful on macOS/Linux).
    """
    bundle = Path(bundle)
    _check(bundle.is_dir(), 'App bundle is not a directory')
    meta = verify_plist(bundle)
    executable = bundle / meta['CFBundleExecutable']
    _check(executable.is_file(), 'CFBundleExecutable file missing')
    stat = executable.stat()
    _check(stat.st_size > 0, 'CFBundleExecutable is empty')
    _check(stat.st_size <= MAX_APP_BYTES, 'CFBundleExecutable exceeds %d bytes' % MAX_APP_BYTES)
    effective_mode = mode if mode is not None else (stat.st_mode & 0o777)
    _check(effective_mode == REQUIRED_MODE, 'CFBundleExecutable mode != 0755')
    identity = verify_macho(executable.read_bytes())
    return {
        'bundle': str(bundle),
        'identifier': meta['CFBundleIdentifier'],
        'executable': meta['CFBundleExecutable'],
        'minimum_os': meta['MinimumOSVersion'],
        'mode': oct(effective_mode),
        'macho': identity,
    }


# ---- synthetic fixture for offline self-test (no external binary needed) ----
def _build_fixture():
    page_shift = 14
    page_size = 1 << page_shift
    code = bytearray(b'\0' * page_size)
    # 32-byte mach_header_64: magic, cpu, subtype, filetype, ncmds, sizeofcmds, flags, reserved
    struct.pack_into('<8I', code, 0, MH_MAGIC_64, CPU_TYPE_ARM64, 0, MH_EXECUTE, 1, 16, 0, 0)
    # one LC_CODE_SIGNATURE command; data offset/length live at +8 within the command
    struct.pack_into('<2I', code, 32, LC_CODE_SIGNATURE, 16)

    limit = len(code)
    slots = 1
    identifier = b'q2.selftest.app\0'
    special = 0
    hash_offset = 44 + len(identifier)
    directory = bytearray(hash_offset + slots * CD_HASH_SIZE)

    # Build the superblob layout first so LC data offset/length are known before hashing code.
    cd_offset = 12 + 8
    superblob_size = cd_offset + len(directory)
    sig_offset = limit
    # Fill the code-signature load command BEFORE computing the code page hash;
    # datasize must be the FINAL superblob size (index + CodeDirectory).
    struct.pack_into('<2I', code, 40, sig_offset, superblob_size)
    superblob = bytearray(struct.pack('>3I', SUPERBLOB_MAGIC, superblob_size, 1))
    superblob += struct.pack('>2I', 0, cd_offset)

    struct.pack_into('>9I', directory, 0,
                     CODEDIRECTORY_MAGIC, len(directory), 0x20001, CD_FLAG_ADHOC,
                     hash_offset, 44, special, slots, limit)
    struct.pack_into('<4B', directory, 36, CD_HASH_SIZE, CD_HASH_TYPE_SHA256, 0, page_shift)
    directory[44:44 + len(identifier)] = identifier
    page_hash = hashlib.sha256(bytes(code[:limit])).digest()
    directory[hash_offset:hash_offset + CD_HASH_SIZE] = page_hash
    superblob += directory
    return bytes(code) + bytes(superblob)


def self_test():
    import tempfile

    data = _build_fixture()
    identity = verify_macho(data)
    _check(identity['code_slots'] == 1, 'self-test slot count')

    # Drive the FULL verify_app path (plist + mode + size + Mach-O + signature)
    # with a synthetic bundle, not just the Mach-O core.
    with tempfile.TemporaryDirectory(prefix='q2-selftest-') as temp:
        bundle = Path(temp) / 'SelfTest.app'
        bundle.mkdir()
        info = {
            'CFBundleIdentifier': 'com.picasso.q2.selftest',
            'CFBundleExecutable': 'SelfTest',
            'CFBundlePackageType': 'APPL',
            'MinimumOSVersion': '16.0',
        }
        with (bundle / 'Info.plist').open('wb') as handle:
            plistlib.dump(info, handle)
        exe = bundle / 'SelfTest'
        exe.write_bytes(data)
        reported = verify_app(bundle, mode=REQUIRED_MODE)
        _check(reported['macho']['cdhash'] == identity['cdhash'], 'self-test cdhash mismatch')

        # corruption of a signed code page -> must fail closed
        broken = bytearray(data)
        broken[128] ^= 0xFF
        exe.write_bytes(bytes(broken))
        try:
            verify_app(bundle, mode=REQUIRED_MODE)
        except CheckFailure:
            pass
        else:
            raise CheckFailure('self-test: corrupted page was not rejected')

        # mode 0644 -> must fail closed (mode is payload-declared, not host fs)
        exe.write_bytes(data)
        try:
            verify_app(bundle, mode=0o644)
        except CheckFailure:
            pass
        else:
            raise CheckFailure('self-test: non-0755 mode was not rejected')

        # missing plist key -> must fail closed
        with (bundle / 'Info.plist').open('wb') as handle:
            plistlib.dump({'CFBundleIdentifier': 'com.picasso.q2.selftest'}, handle)
        try:
            verify_app(bundle, mode=REQUIRED_MODE)
        except CheckFailure:
            pass
        else:
            raise CheckFailure('self-test: incomplete plist was not rejected')

    return {
        'passed': True,
        'synthetic_cdhash': identity['cdhash'],
        'corruption_rejected': True,
        'bad_mode_rejected': True,
        'full_verify_app_path': True,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--app', type=Path, help='App bundle directory to verify')
    parser.add_argument('--mode', type=lambda s: int(s, 0), default=None,
                        help='payload-declared executable mode (e.g. 0o755); default: host stat mode')
    parser.add_argument('--self-test', action='store_true', help='verify the verifier with a synthetic fixture')
    parser.add_argument('--json', type=Path, help='write result JSON here')
    args = parser.parse_args()
    _check(bool(args.app) != bool(args.self_test), 'specify exactly one of --app or --self-test')

    result = {'passed': False}
    try:
        if args.self_test:
            result = {'passed': True, 'self_test': self_test()}
        else:
            result = {'passed': True, 'app': verify_app(args.app, mode=args.mode)}
    except CheckFailure as exc:
        result = {'passed': False, 'reason': str(exc)}
    except Exception as exc:  # unexpected -> still fail closed
        result = {'passed': False, 'reason': 'unexpected: %s' % exc}

    if args.json:
        args.json.write_text(json.dumps(result, indent=2, sort_keys=True) + '\n')
    print(json.dumps(result, indent=2, sort_keys=True))
    return 0 if result['passed'] else 1


if __name__ == '__main__':
    sys.exit(main())
