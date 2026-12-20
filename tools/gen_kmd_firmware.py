#!/usr/bin/env python3
"""Generate the Q2qA660Pnp firmware C include files from user-supplied blobs.

The Qualcomm/Adreno firmware is NOT redistributed in this repository.  Supply
the files from your own device/BSP and this script produces the four `.inc`
arrays included by `kmd/q2qa660`:

  fw_gmu_firmware.inc  a660_gmu.bin as-is (55256 bytes)
  fw_gmu_code.inc      GMU code slice of a660_gmu.bin: [684 : 684 + 54476]
  fw_sqe.inc           a660_sqe.fw payload without the 4-byte container prefix
  fw_g1md_f0.inc       G1MD F0 blob from qcdxkmbase8350.bin: [4320 : 4320 + 2072]

The SHA-256 of each input is checked against the hashes of the blobs used for
the tested build unless --force is given.

Usage:
  python3 tools/gen_kmd_firmware.py --gmu a660_gmu.bin --sqe a660_sqe.fw \
      --qcdxkm qcdxkmbase8350.bin --out kmd/q2qa660
"""
import argparse
import hashlib
import sys
from pathlib import Path

EXPECTED_SHA256 = {
    "gmu": "6bb9360a1601253a86ee3ae1b9b916f5f1832a72d55e9b8573567f1740c94e2b",
    "sqe": "f911a4badf7b56719cb130492bc39f9edb85335f54e8b4983b5c67eb9e6204bb",
    "qcdxkm": "13ede4df11ecc78866c20efd59d111d817df12b9048c3555e459153f3f9c9189",
}

GMU_CODE_OFFSET = 684
GMU_CODE_BYTES = 54476
SQE_PREFIX_BYTES = 4
G1MD_OFFSET = 4320
G1MD_BYTES = 2072
# Two state bytes in the BSP's G1MD blob are 1; the tested driver image uses 0.
G1MD_ZERO_OFFSETS = (1123, 1158)


def emit_inc(path, data):
    lines = []
    for i in range(0, len(data), 32):
        lines.append(",".join(str(b) for b in data[i:i + 32]))
    path.write_text(",\n".join(lines) + "\n")


def load(path, kind, force):
    data = path.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    expected = EXPECTED_SHA256[kind]
    if digest != expected:
        msg = (f"{path}: sha256 {digest} does not match expected {expected} ({kind})")
        if not force:
            raise SystemExit(msg + "\nPass --force to use a different blob anyway.")
        print("warning: " + msg, file=sys.stderr)
    return data


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--gmu", required=True, type=Path, help="a660_gmu.bin from /vendor/firmware")
    ap.add_argument("--sqe", required=True, type=Path, help="a660_sqe.fw from /vendor/firmware")
    ap.add_argument("--qcdxkm", required=True, type=Path, help="qcdxkmbase8350.bin from the BSP DXKM package")
    ap.add_argument("--out", default=Path("."), type=Path, help="output directory")
    ap.add_argument("--force", action="store_true", help="skip input SHA-256 verification")
    ap.add_argument("--raw-g1md", action="store_true",
                    help="do not clear the two BSP state bytes in fw_g1md_f0.inc")
    args = ap.parse_args()

    gmu = load(args.gmu, "gmu", args.force)
    sqe = load(args.sqe, "sqe", args.force)
    qcdxkm = load(args.qcdxkm, "qcdxkm", args.force)

    if len(gmu) < GMU_CODE_OFFSET + GMU_CODE_BYTES:
        raise SystemExit(f"{args.gmu}: too short for GMU code slice ({len(gmu)} bytes)")
    if len(sqe) < SQE_PREFIX_BYTES:
        raise SystemExit(f"{args.sqe}: too short for SQE payload ({len(sqe)} bytes)")
    if len(qcdxkm) < G1MD_OFFSET + G1MD_BYTES:
        raise SystemExit(f"{args.qcdxkm}: too short for G1MD F0 blob ({len(qcdxkm)} bytes)")

    gmu_code = gmu[GMU_CODE_OFFSET:GMU_CODE_OFFSET + GMU_CODE_BYTES]
    sqe_payload = sqe[SQE_PREFIX_BYTES:]
    g1md = bytearray(qcdxkm[G1MD_OFFSET:G1MD_OFFSET + G1MD_BYTES])
    if not args.raw_g1md:
        for off in G1MD_ZERO_OFFSETS:
            g1md[off] = 0

    outputs = {
        "fw_gmu_firmware.inc": gmu,
        "fw_gmu_code.inc": gmu_code,
        "fw_sqe.inc": sqe_payload,
        "fw_g1md_f0.inc": bytes(g1md),
    }
    args.out.mkdir(parents=True, exist_ok=True)
    for name, data in outputs.items():
        dest = args.out / name
        emit_inc(dest, data)
        print(f"{name}: {len(data)} bytes sha256={hashlib.sha256(data).hexdigest()}")


if __name__ == "__main__":
    main()
