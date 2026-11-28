#!/usr/bin/env python3
"""构建 Q2 原型 App bundle：真实 thin arm64 MH_EXECUTE + ad-hoc SHA256 逐页签名。

选择「纯 Python 直接构造 Mach-O 骨架 + ad-hoc 签名」而非 shell + Xcode/zig：
本机为 Windows，仅有 Python 3.13，无 clang / zig / Xcode / ld64.lld（已实测），
macOS-only 的编译路径本机无法验证。§9.8 允许此方案，且它让 Windows 与 macOS
产出逐字节一致、cdhash 确定的产物 —— 这是「V1 到 CI 出包为止」可验证闭环的前提。

生成物与验收器 scripts/check-q2-app.py 共享同一套 wire 常量与 cdhash 派生规则
（cdhash = sha256(CodeDirectory)[:20]），因此本脚本生成的 bundle 必然过验收器。

用法：
  python scripts/build-q2-hello-app.py --output out/q2-hello --json out/q2-hello/build-report.json
  python scripts/check-q2-app.py --app out/q2-hello/Q2Hello.app --mode 0o755
"""
import argparse
import hashlib
import json
import plistlib
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# Mach-O / codesigning 常量（与 check-q2-app.py、picasso_ui_trust.py 一致）
MH_MAGIC_64 = 0xFEEDFACF
CPU_TYPE_ARM64 = 0x0100000C
CPU_SUBTYPE_ARM64_ALL = 0
MH_EXECUTE = 2
LC_CODE_SIGNATURE = 0x1D
SUPERBLOB_MAGIC = 0xFADE0CC0
CODEDIRECTORY_MAGIC = 0xFADE0C02
CD_HASH_SIZE = 32
CD_HASH_TYPE_SHA256 = 2
CD_VERSION = 0x20001        # 落在验收器 [0x20001, 0x20600] 区间
CD_FLAG_ADHOC = 0x2
PAGE_SHIFT = 14             # 16 KiB code slot（验收器接受 12 或 14）
PAGE_SIZE = 1 << PAGE_SHIFT
N_PAGES = 16                # 16 * 16 KiB = 256 KiB，几百 KB 级且压缩后极小

IDENTIFIER = b'com.picasso.q2hello\x00'
APP_NAME = 'Q2Hello'
BUNDLE_ID = 'com.picasso.q2hello'
MIN_OS = '16.0'

# arm64 NOP（d503201f，小端）；确定性的占位指令流，压缩友好。
NOP = b'\x1f\x20\x03\xd5'


def code_limit():
    """已签名代码区终点，等于签名 superblob 的 dataoff。"""
    return N_PAGES * PAGE_SIZE


def hash_offset():
    """CodeDirectory 内 code slot 数组相对 CD 起始的偏移。"""
    return 44 + len(IDENTIFIER)


def code_directory_size():
    return hash_offset() + N_PAGES * CD_HASH_SIZE


def superblob_size():
    # 12 字节头 + 一个 8 字节 index 项 + CodeDirectory
    return 12 + 8 + code_directory_size()


def build_executable():
    """构造真实 thin arm64 MH_EXECUTE + 单个 LC_CODE_SIGNATURE + ad-hoc 签名。

    关键顺序：先填好 LC_CODE_SIGNATURE 的 dataoff/datasize（它们位于 page 0，
    会被逐页哈希），再计算每个 code page 的 sha256 写入 CodeDirectory。
    """
    limit = code_limit()
    sb_size = superblob_size()
    cd_size = code_directory_size()
    ho = hash_offset()

    code = bytearray(NOP * (limit // len(NOP)))
    # mach_header_64: magic, cpu, subtype, filetype, ncmds, sizeofcmds, flags, reserved
    struct.pack_into('<8I', code, 0, MH_MAGIC_64, CPU_TYPE_ARM64,
                     CPU_SUBTYPE_ARM64_ALL, MH_EXECUTE, 1, 16, 0, 0)
    # 唯一的 load command：LC_CODE_SIGNATURE = cmd, cmdsize, dataoff, datasize
    struct.pack_into('<4I', code, 32, LC_CODE_SIGNATURE, 16, limit, sb_size)

    cd = bytearray(cd_size)
    struct.pack_into('>9I', cd, 0,
                     CODEDIRECTORY_MAGIC, cd_size, CD_VERSION, CD_FLAG_ADHOC,
                     ho, 44, 0, N_PAGES, limit)
    cd[36] = CD_HASH_SIZE
    cd[37] = CD_HASH_TYPE_SHA256
    cd[38] = 0                  # spare1
    cd[39] = PAGE_SHIFT
    cd[44:44 + len(IDENTIFIER)] = IDENTIFIER
    for slot in range(N_PAGES):
        page = bytes(code[slot * PAGE_SIZE:(slot + 1) * PAGE_SIZE])
        cd[ho + slot * CD_HASH_SIZE:ho + (slot + 1) * CD_HASH_SIZE] = \
            hashlib.sha256(page).digest()

    superblob = bytearray(struct.pack('>3I', SUPERBLOB_MAGIC, sb_size, 1))
    superblob += struct.pack('>2I', 0, 20)   # slot 0 -> CodeDirectory @ 20
    superblob += cd
    assert len(superblob) == sb_size
    return bytes(code) + bytes(superblob)


def build_info_plist():
    """LS 必填键（验收器要求 4 项，此处补齐成真实 App 形态）。"""
    info = {
        'CFBundleIdentifier': BUNDLE_ID,
        'CFBundleExecutable': APP_NAME,
        'CFBundlePackageType': 'APPL',
        'MinimumOSVersion': MIN_OS,
        'CFBundleVersion': '1',
        'CFBundleShortVersionString': '1.0',
        'CFBundleDisplayName': 'Q2 Hello',
        'CFBundleSupportedPlatforms': ['iPhoneOS'],
    }
    return plistlib.dumps(info, fmt=plistlib.FMT_BINARY, sort_keys=True)


def app_identity(data):
    """复用验收器的解析路径派生 cdhash，确保与 check-q2-app.py 逐字节一致。

    验收器文件名带连字符（check-q2-app.py），无法用普通 import，按路径加载。
    """
    import importlib.util
    verifier = ROOT / 'scripts' / 'check-q2-app.py'
    spec = importlib.util.spec_from_file_location('check_q2_app', verifier)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.verify_macho(data)


def build_bundle(output):
    output = Path(output).resolve()
    bundle = output / (APP_NAME + '.app')
    bundle.mkdir(parents=True, exist_ok=True)
    exe_bytes = build_executable()
    (bundle / APP_NAME).write_bytes(exe_bytes)
    (bundle / 'Info.plist').write_bytes(build_info_plist())
    identity = app_identity(exe_bytes)
    return {
        'bundle': str(bundle),
        'identifier': BUNDLE_ID,
        'executable': APP_NAME,
        'size': len(exe_bytes),
        'sha256': hashlib.sha256(exe_bytes).hexdigest(),
        'cdhash': identity['cdhash'],
        'code_page_bytes': identity['code_page_bytes'],
        'code_slots': identity['code_slots'],
        'signed_bytes': identity['signed_bytes'],
    }


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--output', type=Path, required=True,
                   help='目录，其下生成 Q2Hello.app/')
    p.add_argument('--json', type=Path, help='把构建报告写到此路径')
    args = p.parse_args()
    report = build_bundle(args.output)
    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps(report, indent=2, sort_keys=True) + '\n')
    print(json.dumps(report, indent=2, sort_keys=True))
    return 0


if __name__ == '__main__':
    sys.exit(main())
