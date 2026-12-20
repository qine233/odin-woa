#!/usr/bin/env python3
"""Rewrite \\_SB.GPU0._CRS in odin's DSDT.aml to the Adreno 660 WDDM miniport's
expected resource list (the q2q / Galaxy Z Fold3 layout).

Why: q2q_gmu_cold_pnp.inc:pnp_resources() requires exactly 11 descriptors and
    ordinal 2 = GFX   0x03D00000 / 0x00040000
    ordinal 3 = CONT  0x03D60000 / 0x0003F000
    ordinal 4 = interrupt
    ordinal 8 = GPUCC 0x03D90000 / 0x00009000
    ordinal 9 = RSC   0x03DE0000 / 0x00010000
The DSDT shipped 16 descriptors (10 memory + 6 interrupts, one of them with a
resource source), so DxgkDdiStartDevice returned STATUS_DEVICE_CONFIGURATION_ERROR
(0xC0000182) before touching hardware  (round r128, journal stage
"pnp_translated_resources_verified").

The buffer is a fixed 0xD3 bytes inside the AML, so the edit keeps the length and
pads with zeroes after the EndTag; the DSDT checksum is recomputed.

Usage: python tools/dsdt_gpu_crs.py <DSDT.aml> [--patch]
"""
import sys

# Exact 0xD3-byte buffer currently in odin's DSDT.aml (\\_SB.GPU0._CRS).
OLD = bytes.fromhex(
    "860900010000E00A00002000"      # mem 0x0AE00000 / 0x00200000
    "8609000100008E0800400300"      # mem 0x088E0000 / 0x00034000
    "890600010173000000"            # int 0x73
    "890600010175030000"            # int 0x375
    "89060001016E030000"            # int 0x36E
    "860900010000D00310F00300"      # mem 0x03D00000 / 0x0003F010
    "860900010000D60300F00300"      # mem 0x03D60000 / 0x0003F000
    "89060001014C010000"            # int 0x14C
    "89060001014D010000"            # int 0x14D
    "860900010000290B00000100"      # mem 0x0B290000 / 0x00010000
    "860900010000490B00000100"      # mem 0x0B490000 / 0x00010000
    "860900010000D90300900000"      # mem 0x03D90000 / 0x00009000
    "860900010000DE0300000100"      # mem 0x03DE0000 / 0x00010000
    "860900010000200CFFFF0000"      # mem 0x0C200000 / 0x0000FFFF
    "860900010000A00A00001000"      # mem 0x0AA00000 / 0x00100000
    "8906000101CE000000"            # int 0xCE
    # extended interrupt 0xCE with resource source \\_SB.GIO0
    "8C2000010101000000010000000017000019002300000026005C5F53422E47494F3000"
    "7900"                          # EndTag
)


def mem32(base, length):
    return bytes([0x86, 0x09, 0x00, 0x01]) + base.to_bytes(4, "little") + length.to_bytes(4, "little")


def intr(vector):
    return bytes([0x89, 0x06, 0x00, 0x01, 0x01]) + vector.to_bytes(4, "little")


# Fold3's \\_SB.GPU0._CRS: 8 memory + 3 interrupts = the 11 descriptors the
# miniport insists on, in the order it indexes them.
NEW_ITEMS = (
    mem32(0x0AE00000, 0x00084000),   # 0 MDP_REGS
    intr(0x73),                      # 1 VSYNC_INTERRUPT
    mem32(0x03D00000, 0x00040000),   # 2 GFX_REGS
    mem32(0x03D60000, 0x0003F000),   # 3 GFX_REG_CONT
    intr(0x14C),                     # 4 GFX_INTERRUPT
    intr(0x14D),                     # 5 GFX_LPAC_INTERRUPT
    mem32(0x0B290000, 0x00010000),   # 6 GPU_PDC_SEQ_MEM
    mem32(0x0B490000, 0x00010000),   # 7 GPU_PDC_REGS
    mem32(0x03D90000, 0x00009000),   # 8 GPU_CC
    mem32(0x03DE0000, 0x00010000),   # 9 GPU_RSCC
    mem32(0x0C200000, 0x0000FFFF),   # 10 GPU_RPMH_CPRF
)


def new_buffer(size=0xD3):
    body = b"".join(NEW_ITEMS) + b"\x79\x00"
    if len(body) > size:
        raise SystemExit("template does not fit: %d > %d" % (len(body), size))
    return body + bytes(size - len(body))


def fix_checksum(table):
    table[9] = 0
    table[9] = (-sum(table)) & 0xFF
    return table


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    path = sys.argv[1]
    patch = "--patch" in sys.argv[2:]
    raw = bytearray(open(path, "rb").read())
    if len(OLD) != 0xD3:
        sys.exit("bad OLD template length %d" % len(OLD))
    hits = [i for i in range(len(raw)) if raw.startswith(OLD, i)]
    if len(hits) != 1:
        sys.exit("expected exactly one GPU0 _CRS buffer, found %d" % len(hits))
    offset = hits[0]
    print("GPU0 _CRS buffer at file offset %#x, %d descriptors in it" % (offset, 16))
    if not patch:
        print("dry run; pass --patch to write")
        return
    raw[offset:offset + 0xD3] = new_buffer()
    fix_checksum(raw)
    open(path, "wb").write(raw)
    print("patched: 11 descriptors, checksum %#04x" % raw[9])


if __name__ == "__main__":
    main()
