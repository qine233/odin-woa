#!/usr/bin/env python3
"""Print the bugcheck code + parameters out of a Windows kernel dump header.

Works for both small (C:\\Windows\\Minidump\\*.dmp) and full dumps: both start
with DUMP_HEADER64, whose layout is stable for x64/ARM64:

  0x00 'PAGE'   0x04 'DUMP'   0x30 MachineImageType   0x34 NumberProcessors
  0x38 BugCheckCode (u32)     0x40 Param1 .. 0x58 Param4
  0x80 Comment[128]           0xFA0 DumpType (u32, full dumps)

usage: dumpcode.py <dump-file> [...]
"""
import struct
import sys

NAMES = {
    0x0A: "IRQL_NOT_LESS_OR_EQUAL",
    0x1E: "KMODE_EXCEPTION_NOT_HANDLED",
    0x3B: "SYSTEM_SERVICE_EXCEPTION",
    0x50: "PAGE_FAULT_IN_NONPAGED_AREA",
    0x7E: "SYSTEM_THREAD_EXCEPTION_NOT_HANDLED",
    0x7F: "UNEXPECTED_KERNEL_MODE_TRAP",
    0x9F: "DRIVER_POWER_STATE_FAILURE",
    0x109: "CRITICAL_STRUCTURE_CORRUPTION",
    0x113: "VIDEO_DXGKRNL_FATAL_ERROR",
    0x116: "VIDEO_TDR_FAILURE",
    0x117: "VIDEO_TDR_TIMEOUT_DETECTED",
    0x119: "VIDEO_SCHEDULER_INTERNAL_ERROR",
    0x133: "DPC_WATCHDOG_VIOLATION",
    0x139: "KERNEL_SECURITY_CHECK_FAILURE",
    0x1A: "MEMORY_MANAGEMENT",
    0xC2: "BAD_POOL_CALLER",
    0xC4: "DRIVER_VERIFIER_DETECTED_VIOLATION",
    0xC5: "DRIVER_CORRUPTED_EXPOOL",
    0xD1: "DRIVER_IRQL_NOT_LESS_OR_EQUAL",
    0xDEAD0003: "(our lab: deliberate KeBugCheckEx)",
}


def show(path: str) -> None:
    with open(path, "rb") as f:
        head = f.read(0x100)
    sig = head[0:4]
    valid = head[4:8]
    nproc, code = struct.unpack_from("<II", head, 0x34)
    params = struct.unpack_from("<QQQQ", head, 0x40)
    comment = head[0x80:0x100].split(b"\x00")[0].decode("latin-1", "replace")
    print(f"== {path}")
    print(f"   signature={sig!r} valid={valid!r} nproc={nproc}")
    name = NAMES.get(code, "")
    print(f"   bugcheck = 0x{code:08X} {name}")
    for i, p in enumerate(params, 1):
        print(f"   param{i}   = 0x{p:016X}")
    if comment:
        print(f"   comment  = {comment}")
    if sig != b"PAGE":
        print("   !! not a kernel dump (no PAGE signature)")


if __name__ == "__main__":
    if len(sys.argv) < 2:
        print(__doc__)
        sys.exit(2)
    for p in sys.argv[1:]:
        try:
            show(p)
        except Exception as e:  # noqa: BLE001
            print(f"== {p}\n   !! {e}")
