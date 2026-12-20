/* SPDX-License-Identifier: GPL-2.0-only
 * wddm69: the only display-controller access of the direct scanout (the display include q2q_wddm_disp_w11.inc keeps
 * touching no register; it calls these three functions).
 *
 * Evidence: the inner panel is fed by VIG0 -> LM0 and VIG1 -> LM1 (CTL0 LAYER 0x01000005 / 0x01000028 and
 * FETCH_PIPE_ACTIVE 0x00030000 in wddm56 dsi-probe.csv); pipe offsets qcom,sde-sspp-off 0x5000/0x7000 and CTL0
 * qcom,sde-ctl-off 0x16000 from the MDSS base 0xAE00000 (firmware/dt/live-twrp-bitj.dts). SSPP registers: SRC0_ADDR 0x14
 * (32-bit), SRC_YSTRIDE0 0x24 (plane 0 in bits 0-15), SRC_FORMAT 0x30 (bytes-1 in bits 9-10); CTL_FLUSH 0x18 with
 * VIG0 = bit 0, VIG1 = bit 1.
 *
 * Writes: VIG0/VIG1 SRC0_ADDR and the plane-0 field of SRC_YSTRIDE0, then CTL0 FLUSH of those two pipes. Nothing else.
 * Setup refuses unless both pipes fetch 32 bpp, with the framebuffer pitch, from inside the framebuffer dxgkrnl
 * handed over; their row/column offsets in it are kept so another buffer is fetched at the same place.
 */
#define Q2Q_MDP_VIG0 0x0AE05000ULL
#define Q2Q_MDP_VIG1 0x0AE07000ULL
#define Q2Q_MDP_CTL0 0x0AE16000ULL
static volatile ULONG *Q2qMdpVig[2], *Q2qMdpCtl;
static ULONG Q2qMdpFbAddr[2], Q2qMdpFbStride[2], Q2qMdpRow[2], Q2qMdpCol[2];
static ULONG Q2qMdpActiveMask; /* bit k: VIGk is live (a pipe with addr/stride/format all 0 is unused, e.g. single-pipe firmware) */

static volatile ULONG *q2q_mdp_map(ULONGLONG address)
{
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)address;
    return MmMapIoSpaceEx(pa, 0x100, PAGE_READWRITE | PAGE_NOCACHE);
}

/* PASSIVE_LEVEL. Fills values[0..5] for the journal: addr/stride/format of each pipe. */
static BOOLEAN q2q_mdp_scan_setup(ULONGLONG fb, SIZE_T fbBytes, ULONG fbPitch, ULONG values[6])
{
    ULONG k, mask = 0;
    Q2qMdpActiveMask = 0;
    Q2qMdpVig[0] = q2q_mdp_map(Q2Q_MDP_VIG0);
    Q2qMdpVig[1] = q2q_mdp_map(Q2Q_MDP_VIG1);
    Q2qMdpCtl = q2q_mdp_map(Q2Q_MDP_CTL0);
    if (!Q2qMdpVig[0] || !Q2qMdpVig[1] || !Q2qMdpCtl) return FALSE;
    for (k = 0; k < 2; ++k) {
        ULONG addr = READ_REGISTER_ULONG(Q2qMdpVig[k] + 5), stride = READ_REGISTER_ULONG(Q2qMdpVig[k] + 9);
        ULONG format = READ_REGISTER_ULONG(Q2qMdpVig[k] + 12);
        values[3 * k] = addr;
        values[3 * k + 1] = stride;
        values[3 * k + 2] = format;
        /* Current firmware programs only VIG0 (CTL0 LAYER0=0x01000005, LAYER1=0; VIG1 addr/stride/format all 0). */
        if (k == 1 && addr == 0 && stride == 0 && format == 0) {
            Q2qMdpFbAddr[k] = 0;
            Q2qMdpFbStride[k] = 0;
            Q2qMdpRow[k] = 0;
            Q2qMdpCol[k] = 0;
            continue;
        }
        if (((format >> 9) & 3U) != 3U || (stride & 0xffffU) != fbPitch || addr < fb || (ULONGLONG)addr >= fb + fbBytes)
            return FALSE;
        Q2qMdpFbAddr[k] = addr;
        Q2qMdpFbStride[k] = stride;
        Q2qMdpRow[k] = (ULONG)(addr - fb) / fbPitch;
        Q2qMdpCol[k] = (ULONG)(addr - fb) % fbPitch;
        mask |= 1U << k;
    }
    if (!(mask & 1U)) return FALSE; /* VIG0 is always required */
    Q2qMdpActiveMask = mask;
    return TRUE;
}

/* Any IRQL. Both pipes fetch the buffer at pa with this pitch from the next frame on. */
static VOID q2q_mdp_scan_point(ULONG pa, ULONG pitch)
{
    ULONG k;
    for (k = 0; k < 2; ++k) {
        if (!(Q2qMdpActiveMask & (1U << k))) continue;
        WRITE_REGISTER_ULONG(Q2qMdpVig[k] + 9, (Q2qMdpFbStride[k] & 0xffff0000U) | (pitch & 0xffffU));
        WRITE_REGISTER_ULONG(Q2qMdpVig[k] + 5, pa + Q2qMdpRow[k] * pitch + Q2qMdpCol[k]);
    }
    WRITE_REGISTER_ULONG(Q2qMdpCtl + 6, Q2qMdpActiveMask); /* CTL_FLUSH: VIG0 bit0, VIG1 bit1 */
}

/* Any IRQL. Both pipes back on the framebuffer, as the firmware left them. */
static VOID q2q_mdp_scan_restore(VOID)
{
    ULONG k;
    if (!Q2qMdpActiveMask) return;
    for (k = 0; k < 2; ++k) {
        if (!(Q2qMdpActiveMask & (1U << k))) continue;
        WRITE_REGISTER_ULONG(Q2qMdpVig[k] + 9, Q2qMdpFbStride[k]);
        WRITE_REGISTER_ULONG(Q2qMdpVig[k] + 5, Q2qMdpFbAddr[k]);
    }
    WRITE_REGISTER_ULONG(Q2qMdpCtl + 6, Q2qMdpActiveMask);
}
