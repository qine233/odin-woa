/* SPDX-License-Identifier: GPL-2.0-only
 * wddm74: the cover panel's display-controller access for its own VidPN source (the inner panel keeps
 * q2q_wddm_scan_mdp.inc unchanged).
 *
 * Evidence: CTL1 LAYER(LM2) 0x01000140 / LAYER(LM3) 0x15000000 and FETCH_PIPE_ACTIVE 0x000c0000 (wddm65
 * cover-probe.csv: VIG2 -> LM2, VIG3 -> LM3); wddm68 SSPP probe: VIG2/VIG3 SRC0_ADDR = 0xE4000000 (the firmware
 * framebuffer), SRC_SIZE 416x2268 each, SRC_XY y = 1768 (x = 0 and 416), YSTRIDE0 8832, 32 bpp; pipe offsets
 * qcom,sde-sspp-off 0x9000/0xb000 and CTL1 qcom,sde-ctl-off 0x17000 from the MDSS base 0xAE00000
 * (firmware/dt/live-twrp-bitj.dts). wddm69 cover experiment (camera logs/camera/wddm69/): an 832x2268 buffer of pitch
 * 3328 from the contiguous allocator was shown for 15 s with SRC0_ADDR = pa - 1768 * 3328, YSTRIDE0 = 3328 and the
 * CTL1 flush of VIG2 (bit 2) and VIG3 (bit 18), then restored the same way.
 *
 * Reads at setup: SRC_SIZE 0x00, SRC_XY 0x08, SRC0_ADDR 0x14, YSTRIDE0 0x24, FORMAT 0x30 of both pipes.
 * Writes: VIG2/VIG3 SRC0_ADDR and the plane-0 field of YSTRIDE0, then the CTL1 flush of those two pipes. Nothing else.
 * Setup refuses unless both pipes fetch 32 bpp from the same address inside the framebuffer dxgkrnl handed over, at
 * the same row, side by side from column 0, with the framebuffer pitch.
 */
#define Q2Q_MDP_VIG2 0x0AE09000ULL
#define Q2Q_MDP_VIG3 0x0AE0B000ULL
#define Q2Q_MDP_CTL1 0x0AE17000ULL
static volatile ULONG *Q2qCovVig[2], *Q2qCovCtl;
static ULONG Q2qCovFbAddr, Q2qCovFbStride[2], Q2qCovRow, Q2qCovWidth, Q2qCovHeight;

static volatile ULONG *q2q_cov_map(ULONGLONG address)
{
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)address;
    return MmMapIoSpaceEx(pa, 0x100, PAGE_READWRITE | PAGE_NOCACHE);
}

/* PASSIVE_LEVEL. values[0..5]: size/xy/addr of VIG2, size/xy/addr of VIG3 for the journal. */
static BOOLEAN q2q_cov_setup(ULONGLONG fb, SIZE_T fbSpan, ULONG fbPitch, ULONG values[6])
{
    ULONG size2, size3, xy2, xy3, a2, a3, s2, s3, f2, f3;
    Q2qCovVig[0] = q2q_cov_map(Q2Q_MDP_VIG2);
    Q2qCovVig[1] = q2q_cov_map(Q2Q_MDP_VIG3);
    Q2qCovCtl = q2q_cov_map(Q2Q_MDP_CTL1);
    if (!Q2qCovVig[0] || !Q2qCovVig[1] || !Q2qCovCtl) return FALSE;
    size2 = READ_REGISTER_ULONG(Q2qCovVig[0] + 0); size3 = READ_REGISTER_ULONG(Q2qCovVig[1] + 0);
    xy2 = READ_REGISTER_ULONG(Q2qCovVig[0] + 2);   xy3 = READ_REGISTER_ULONG(Q2qCovVig[1] + 2);
    a2 = READ_REGISTER_ULONG(Q2qCovVig[0] + 5);    a3 = READ_REGISTER_ULONG(Q2qCovVig[1] + 5);
    s2 = READ_REGISTER_ULONG(Q2qCovVig[0] + 9);    s3 = READ_REGISTER_ULONG(Q2qCovVig[1] + 9);
    f2 = READ_REGISTER_ULONG(Q2qCovVig[0] + 12);   f3 = READ_REGISTER_ULONG(Q2qCovVig[1] + 12);
    values[0] = size2; values[1] = xy2; values[2] = a2; values[3] = size3; values[4] = xy3; values[5] = a3;
    if (((f2 >> 9) & 3U) != 3U || ((f3 >> 9) & 3U) != 3U || a2 != a3 || (s2 & 0xffffU) != fbPitch ||
            (s3 & 0xffffU) != fbPitch || (xy2 & 0xffffU) != 0 || (xy3 & 0xffffU) != (size2 & 0xffffU) ||
            (xy2 >> 16) != (xy3 >> 16) || (size2 >> 16) != (size3 >> 16) || !(size2 & 0xffffU) || !(size3 & 0xffffU) ||
            a2 != (ULONG)fb || (ULONGLONG)((xy2 >> 16) + (size2 >> 16)) * fbPitch > fbSpan)
        return FALSE;
    Q2qCovFbAddr = a2;
    Q2qCovFbStride[0] = s2;
    Q2qCovFbStride[1] = s3;
    Q2qCovRow = xy2 >> 16;
    Q2qCovWidth = (size2 & 0xffffU) + (size3 & 0xffffU);
    Q2qCovHeight = size2 >> 16;
    return TRUE;
}

/* Any IRQL. Both cover pipes fetch the cover image from the buffer at pa (pitch) from the next frame on: the pipes
 * add SRC_XY.y * stride, so SRC0_ADDR = pa - row * pitch (pa >= row * pitch is checked by the caller). */
static VOID q2q_cov_point(ULONG pa, ULONG pitch)
{
    ULONG k;
    for (k = 0; k < 2; ++k) {
        WRITE_REGISTER_ULONG(Q2qCovVig[k] + 9, (Q2qCovFbStride[k] & 0xffff0000U) | (pitch & 0xffffU));
        WRITE_REGISTER_ULONG(Q2qCovVig[k] + 5, pa - Q2qCovRow * pitch);
    }
    WRITE_REGISTER_ULONG(Q2qCovCtl + 6, (1U << 2) | (1U << 18)); /* CTL_FLUSH: VIG2 | VIG3 */
}

/* Any IRQL. Both cover pipes back on the framebuffer rows the firmware left them on. */
static VOID q2q_cov_restore(VOID)
{
    ULONG k;
    for (k = 0; k < 2; ++k) {
        WRITE_REGISTER_ULONG(Q2qCovVig[k] + 9, Q2qCovFbStride[k]);
        WRITE_REGISTER_ULONG(Q2qCovVig[k] + 5, Q2qCovFbAddr);
    }
    WRITE_REGISTER_ULONG(Q2qCovCtl + 6, (1U << 2) | (1U << 18));
}
