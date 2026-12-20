/* SPDX-License-Identifier: GPL-2.0-only
 * wddm136port_h4r6cv (2026-12-06): h4r6it2 + Parameters Q2qFoldKeep = 1 keeps the inner child connected while folded, and the
 * cover commit / first flip stamped for the published fold state (scripts/derive/make_wddm136port_h4r6cv.py)
 * wddm136port_h4r6it2 (2026-12-03 night): h4r6it + Parameters Q2qItOff = 1 keeps the 0.5 ms tick (in-boot A/B; scripts/derive/make_wddm136port_h4r6it2.py)
 * wddm136port_h4r6it (2026-12-03, idle tick): after 100 ms with the vsync interrupt off and nothing pending the 0.5 ms display tick
 *   runs at the vsync period; any activity seen at a tick restores 0.5 ms (scripts/derive/make_wddm136port_h4r6it.py).
 * wddm136port_h4r6 (2026-12-02, h4 rev 6): + every cofunctional modality call with target 2 journalled at entry and exit, 64 calls per
 *   hot-plug of child 2 (scripts/derive/make_wddm136port_h4r6.py).
 * wddm136port_h4r5 (2026-12-02, h4 rev 5): + clone of VidPN source 0 (inner) to target 2 (external): IsSupportedVidPn, cofunctional
 *   modes, CommitVidPn flag, q2q_ext_thread presents source 0 with the DpxRot flips (scripts/derive/make_wddm136port_h4r5.py).
 * wddm136port_h4r4 (2026-12-02, h4 rev 4): + per-plug VidPN diagnostics of source / target 2 (own caps reset at each child 2 hot-plug, clone
 *   refusals counted apart, cofunctional failure step and pins, child status / monitor modes / recommend / commit rows) (scripts/derive/make_wddm136port_h4r4.py).
 * wddm136port_h4r3 (2026-12-02, h4 rev 3): + H4c, scanout of source 2 over the DP link (DMA0 -> LM4 -> PP4 -> INTF0 under CTL2) from
 *   q2q_ext_thread, and journal rows for every refused / new VidPN path list (scripts/derive/make_wddm136port_h4r3.py).
 * wddm136port_h4 (2026-12-01): + the external DisplayPort monitor as VidPN source / target / child 2 behind Parameters\DpxChild
 *   (1 = H4a, child always disconnected; 2 = H4b, HPD poll thread + EDID + hot-plug, no scanout) (scripts/derive/make_wddm136port_h4.py).
 * wddm136port_reclaim (2026-11-29): q2q_wddm_disp_w34_pool16.inc + q2q_scan_reclaim: when no inner pool entry is free, the
 *   least recently scanned inner entry idle for >= 2 s is given back to its buffer's original pages (copy + GPU remap) and
 *   reused; journal rows reclaim_* and the periodic reclaim_scan_reclaimed_refused_none. Lines added only.
 * wddm136port_pool16: q2q_wddm_disp_w34_gate3.inc with the inner scan pool entries sized for the primaries DWM really flips:
 *   pitch rounded to 256 bytes (8960 for 2208 px) and the buffer to 1 MiB (16 MiB), not the framebuffer pitch (8832, 15.6 MB). cpd1
 *   (2026-11-29): every adoption failed with wddm72_adopt_no_pool_entry (bo 16 MiB > entry), so 2148 of 2176 flips were whole-frame
 *   CPU copies. Nothing else changes.
 * wddm136port_gate3: q2q_wddm_disp_w34.inc + panel reason 2 set for the cover at display start (dxgkrnl commits only the source it
 *   uses at boot, so with "inner only" the cover never got reason 2 and its touch stayed live until the first fold, uf1 2026-11-29).
 * wddm133: q2q_wddm_disp_w33.inc + make-before-break hot-plug (disconnect only after the other monitor has a path) and a journal of committed source paths (scripts/derive/lid_swap_133.py).
 * wddm132: q2q_wddm_disp_w32.inc + path power transitions of CommitVidPn turn the panel off/on (reason 16) (scripts/derive/path_power_132.py).
 * wddm131: q2q_wddm_disp_w31.inc + fold/case off panel reported disconnected to dxgkrnl (hot-plug), the other screen becomes primary (scripts/derive/hpd_fold_131.py).
 * wddm124: q2q_wddm_disp_w30.inc with a read-only 5-pixel sample of every directly flipped inner primary (scripts/derive/flip_sample_124.py).
 * wddm118: q2q_wddm_disp_w26.inc with brightness 0 before display-off and the Windows level restored after display-on (scripts/derive/panel_black_118.py).
 * wddm117: q2q_wddm_disp_w25.inc with every SetPowerState call journalled (scripts/derive/setpower_117.py).
 * wddm115: q2q_wddm_disp_w20.inc with the panel power helpers (DCS display off/on when the monitor child leaves D0 or the source loses its path; scripts/derive/panel_power_115.py).
 * wddm88: q2q_wddm_disp_w19.inc with a 0.5 ms display tick and the cover's own refresh rate and vsync deadline (scripts/derive/disp_w20_88.py).
 * wddm87: q2q_wddm_disp_w18.inc with each source mode also in A8R8G8B8 (the GDI mode list; scripts/derive/modelist_87.py).
 * wddm83: q2q_wddm_disp_w17.inc with the cover EDID size of the DT (54 x 148 mm) and its own product code (scripts/derive/edid_cover_83.py).
 * wddm77: q2q_wddm_disp_w16.inc plus the CPU performance hooks (q2q_wddm_cpuperf.inc, scripts/derive/cpuperf_77.py).
 * wddm75: plus the GPU DCVS governor hooks (q2q_wddm_dcvs.inc, scripts/derive/dcvs_75.py).
 * wddm75: q2q_wddm_disp_w15.inc with flip completions only at the vsync tick (scripts/derive/vsync_flip_75.py).
 * wddm74: q2q_wddm_disp_w14.inc with the cover panel as VidPN source/target 1 scanned out by VIG2/VIG3 (scripts/derive/cover_disp_74.py).
 * wddm72: q2q_wddm_disp_w13.inc with pool adoption of flipped primaries at their GPU address and the adoption witness (scripts/derive/scan_adopt_72.py).
 * wddm71: q2q_wddm_disp_w12.inc with the contiguous scanout pool, engine->scan lock order and the flipped buffer's own fence instead of the GPU idle wait (scripts/derive/scan_pool_71.py).
 * wddm70: q2q_wddm_disp_w11.inc without the SSPP probe / cover experiment call (scripts/derive/scan_direct_70.py).
 * wddm69: q2q_wddm_disp_w10.inc with direct scanout of contiguous primaries (scripts/derive/scan_direct_69.py).
 * wddm67: q2q_wddm_disp_w9.inc with the SSPP probe and the bounded cover scanout experiment after the cover probe (scripts/derive/sspp_probe_67.py).
 * wddm65: q2q_wddm_disp_w8.inc with the read-only cover-panel probe after the DSI probe (scripts/derive/cover_probe_65.py).
 * wddm64: q2q_wddm_disp_w7.inc with 60 and 120 Hz target modes and the vsync period of the committed mode (scripts/derive/disp_w8_64.py).
 * wddm62: q2q_wddm_disp_w5.inc with framebuffer copies on the 4 copy workers (scripts/derive/disp_w7_62.py).
 * wddm58: q2q_wddm_disp_w3.inc with Q2Q_DISP_REFRESH set by the driver source and the brightness interface of the inner panel (scripts/derive/disp_w5_58.py).
 * wddm56: q2q_wddm_disp_w2.inc + the read-only display-controller probe after the framebuffer is taken over.
 * wddm55: q2q_wddm_disp.inc with the scanout copy after the submitted GPU work (scripts/derive/alloc_w10_55.py).
 * wddm16: the display side of the own adapter, in the model of the reference miniport of the
 * user-mode driver (build/q2q-topaz-render-source-bfe5c15/drivers/TopazGpuW/disp.c and the
 * display DDIs of its ddi.c): one VidPN source and one target, the internal panel.
 *
 * Scanout: no MDP or DSI register is touched. The panel keeps scanning the framebuffer the
 * firmware left running; its address, size, pitch and format are the ones dxgkrnl hands over
 * in DxgkCbAcquirePostDisplayOwnership (no constant of another platform). A flip to a primary
 * allocation is a CPU copy of that allocation into the framebuffer, done by the copy thread of
 * q2q_wddm_alloc_disp.inc; blts into the scanned-out primary copy their rectangles too.
 * VSync is a timer, reported as DXGK_INTERRUPT_CRTC_VSYNC through DxgkCbSynchronizeExecution;
 * a flip is reported done only after its copy reached the framebuffer.
 * No GPU register is read or written here.
 */
#ifndef Q2Q_DISP_REFRESH
#define Q2Q_DISP_REFRESH 60
#endif
#define Q2Q_DISP_PERIOD (10000000LL / Q2qDispRefreshNow) /* wddm64: committed mode */
#define Q2Q_DISP_REFRESH_ALT (Q2Q_DISP_REFRESH == 60 ? 120 : 60)
static volatile LONG Q2qDispCommitRows;
#define Q2Q_DISP_HBLANK 160U
#define Q2Q_DISP_VBLANK 32U
#define Q2Q_DISP_DETAIL 6

static DXGK_DISPLAY_INFORMATION Q2qDispPost;
static PUCHAR Q2qDispFb;
static SIZE_T Q2qDispFbBytes;
static volatile LONG Q2qDispOn;
static volatile LONG Q2qDispVisible = 1;
static Q2Q_WA_ALLOC *volatile Q2qDispScanCur;
static PHYSICAL_ADDRESS Q2qDispScanPa, Q2qDispShownPa;
static volatile LONG Q2qDispScanSeq, Q2qDispScanDone, Q2qDispKicked;
static volatile LONG Q2qDispFlipPending;
static PEX_TIMER Q2qDispTimer;
static volatile LONG Q2qDispIdleTicks, Q2qDispSlow, Q2qDispSlowEnters, Q2qDispSlowExits, Q2qDispSlowRows; /* h4r6it */
static LONG64 Q2qDispNextVsync, Q2qDispLastFlipDone, Q2qDispStatStart;
static volatile LONG64 Q2qDispLastVsync;
static volatile LONG Q2qDispFlips, Q2qDispCopies, Q2qDispRectCopies, Q2qDispNotifies, Q2qDispCopyUs;
static LONG Q2qDispStatRows;
static volatile LONG Q2qDispSeen[20];
/* wddm74: cover panel = VidPN source 1, target 1, child 1 */
#define Q2Q_COVER_FB_SPAN 0x2300000ULL /* splash_region of firmware/dt/live-twrp-bitj.dts: 0xE4000000 + 0x2300000 */
static volatile LONG Q2qCovOn, Q2qCovVisible = 1, Q2qCovFlips, Q2qCovDirect, Q2qCovStaged, Q2qCovEvents, Q2qCovGen;
static Q2Q_WA_ALLOC *volatile Q2qCovScanCur;
static PHYSICAL_ADDRESS Q2qCovScanPa, Q2qCovShownPa;
static volatile LONG Q2qCovScanSeq, Q2qCovScanDone, Q2qCovFlipPending;
static LONG64 Q2qCovLastFlipDone;
static PUCHAR Q2qCovStage;
static ULONG Q2qCovStagePa, Q2qCovStagePitch;
static volatile LONG Q2qCovRefreshNow = Q2Q_DISP_REFRESH; /* wddm88: the cover target's committed rate */
static LONG64 Q2qCovNextVsync;
static volatile LONG64 Q2qCovLastVsync;
#define Q2Q_COV_PERIOD (10000000LL / Q2qCovRefreshNow)
static VOID q2q_cov_event(const char *stage, NTSTATUS status, ULONGLONG value)
{
    if (InterlockedIncrement(&Q2qCovEvents) <= 64) q2q_wddm_event(stage, status, value);
}
/* h4 (2026-12-01): the external DisplayPort monitor (USB-C DP alt mode) as VidPN source / target / child 2, behind the persistent
 * Parameters\DpxChild (read once at display start, only with the cover as child 1): 1 = the child exists and is always disconnected
 * (H4a); 2 = + the poll thread q2q_ext_thread (HPD from q2qbatt's Q2qLive, AUX / DPCD / EDID, hot-plug; H4b). Nothing of the MDP or
 * the DP controller is written for source 2: its flips are recorded and completed at its own 60 Hz vsync tick. */
static volatile LONG Q2qExtOn, Q2qExtPath, Q2qExtFlipPending, Q2qExtFlips, Q2qExtEvents, Q2qExtEdidOk, Q2qExtVisible = 1;
static ULONG Q2qExtW = 1920, Q2qExtH = 1080;
static Q2Q_WA_ALLOC *volatile Q2qExtScanCur;
static PHYSICAL_ADDRESS Q2qExtScanPa, Q2qExtShownPa;
static LONG64 Q2qExtNextVsync;
static volatile LONG64 Q2qExtLastVsync;
static UCHAR Q2qExtEdid[128];
static volatile LONG Q2qExtCommitFlips; /* h4 rev 2: flips at the path commit, and when (0 = no pending check) */
static volatile LONG64 Q2qExtCommitAt;
/* h4 rev 3 (H4c): scanout of source 2 through DMA0 -> LM4 -> PP4 -> INTF0 (CTL2) over the trained DP link. All DP / MDP register
 * access for source 2 is done by q2q_ext_thread; its MDP writes are made under the scan lock while Q2qExtMdpLive, so that
 * q2q_disp_alloc_destroyed can take a directly fetched primary out of LM4 before it is freed. */
static volatile LONG Q2qExtScanSeq, Q2qExtScanDone, Q2qExtKicked, Q2qExtKickReady, Q2qExtGen, Q2qExtStreaming, Q2qExtFlipWait;
static volatile LONG Q2qExtCEvents, Q2qExtPresentsDirect, Q2qExtPresentsStaged, Q2qExtPresentsSkipped, Q2qExtRefuseEvents, Q2qExtOkEvents;
static volatile LONG Q2qExtMdpLive, Q2qExtShown, Q2qExtThreadAlive;
static KEVENT Q2qExtKick, Q2qExtExited;
static Q2Q_DPX_MDP_CTX Q2qExtMdp;
static Q2Q_WA_ALLOC *volatile Q2qExtDirectAlloc; /* the primary DMA0 fetches itself (NULL = an own buffer or nothing) */
#define Q2Q_EXT_STAGE_BYTES (1920U * 1080U * 4U)
static PUCHAR Q2qExtStage[2];
static ULONG Q2qExtStagePa[2];
static VOID q2q_extc_event(const char *stage, NTSTATUS status, ULONGLONG value)
{
    if (InterlockedIncrement(&Q2qExtCEvents) <= 200) q2q_wddm_event(stage, status, value);
}
/* h4 rev 3: scan lock held, Q2qExtMdpLive. DMA0 out of LM4 (border only, as q2q_dpx_mdp_start_border left it); the next present
 * stages it again with q2q_dpx_mdp_show_dma0. */
static VOID q2q_ext_unstage(VOID)
{
    Q2Q_DPX_WR(Q2qExtMdp.Ctl2, Q2Q_DPX_CTL_LAYER_LM4, Q2Q_DPX_CTL_BORDER_OUT);
    Q2Q_DPX_WR(Q2qExtMdp.Ctl2, Q2Q_DPX_CTL_FETCH_ACTIVE, 0);
    Q2Q_DPX_WR(Q2qExtMdp.Ctl2, Q2Q_DPX_CTL_FLUSH, Q2Q_DPX_FLUSH_DMA0 | Q2Q_DPX_FLUSH_LM4 | Q2Q_DPX_FLUSH_CTL);
    InterlockedExchange(&Q2qExtShown, 0);
}
/* h4 rev 4: VidPN diagnostics of source / target 2 with their own caps, reset at every hot-plug indication of child 2. */
static volatile LONG Q2qExtRefSup, Q2qExtOkSup, Q2qExtRefCof, Q2qExtOkCof, Q2qExtRefCommit, Q2qExtCommitRows, Q2qExtChildRows;
static volatile LONG Q2qExtMonModeRows, Q2qExtRecFuncRows, Q2qExtRecTopoRows, Q2qExtClone01, Q2qExtClone21, Q2qExtCloneLogged, Q2qExtCloneRows;
static ULONGLONG Q2qExtLastSupOk = ~0ULL, Q2qExtLastCofOk = ~0ULL;
static volatile LONG Q2qExtCofTrace; /* h4 rev 6: cofunctional calls with target 2 journalled since the last hot-plug */
static VOID q2q_ext_clone_summary(VOID)
{
    LONG sum = Q2qExtClone01 + Q2qExtClone21;
    if (sum == Q2qExtCloneLogged) return;
    InterlockedExchange(&Q2qExtCloneLogged, sum);
    if (InterlockedIncrement(&Q2qExtCloneRows) <= 200)
        q2q_wddm_event("h4_ext_clone_refusals_01_21", STATUS_SUCCESS, ((ULONGLONG)(ULONG)Q2qExtClone01 << 32) | (ULONG)Q2qExtClone21);
}
/* q2q_hpd_indicate(2, ...), PASSIVE, before the indication: the rows of this plug / unplug start from zero. */
static VOID q2q_ext_diag_reset(BOOLEAN connected)
{
    q2q_ext_clone_summary();
    q2q_wddm_event("h4_ext_diag_reset_connected_counts", STATUS_SUCCESS, ((ULONGLONG)(connected ? 1U : 0U) << 60) |
        ((ULONGLONG)((ULONG)Q2qExtRefSup & 0xfffU) << 48) | ((ULONGLONG)((ULONG)Q2qExtOkSup & 0xfffU) << 36) |
        ((ULONGLONG)((ULONG)Q2qExtRefCof & 0xfffU) << 24) | ((ULONGLONG)((ULONG)Q2qExtOkCof & 0xfffU) << 12) | ((ULONG)Q2qExtRefCommit & 0xfffU));
    InterlockedExchange(&Q2qExtRefSup, 0); InterlockedExchange(&Q2qExtOkSup, 0);
    InterlockedExchange(&Q2qExtRefCof, 0); InterlockedExchange(&Q2qExtOkCof, 0);
    InterlockedExchange(&Q2qExtRefCommit, 0); InterlockedExchange(&Q2qExtCommitRows, 0); InterlockedExchange(&Q2qExtChildRows, 0);
    InterlockedExchange(&Q2qExtMonModeRows, 0); InterlockedExchange(&Q2qExtRecFuncRows, 0); InterlockedExchange(&Q2qExtRecTopoRows, 0);
    Q2qExtLastSupOk = ~0ULL;
    Q2qExtLastCofOk = ~0ULL;
    InterlockedExchange(&Q2qExtCofTrace, 0); /* h4 rev 6 */
}
/* h4 rev 5: clone of VidPN source 0 to target 2 (set by the CommitVidPn of source 0), and the topology test used for it. */
static volatile LONG Q2qExtClone, Q2qExtCloneRows5;
static BOOLEAN q2q_ext_topology_clone(const DXGK_VIDPNTOPOLOGY_INTERFACE *ti, D3DKMDT_HVIDPNTOPOLOGY topology)
{
    const D3DKMDT_VIDPN_PRESENT_PATH *path = NULL, *next = NULL;
    BOOLEAN clone = FALSE;
    NTSTATUS st = ti->pfnAcquireFirstPathInfo(topology, &path);
    while (st == STATUS_SUCCESS && path) {
        if (path->VidPnSourceId == 0 && path->VidPnTargetId == 2) clone = TRUE;
        st = ti->pfnAcquireNextPathInfo(topology, path, &next);
        ti->pfnReleasePathInfo(topology, path);
        path = st == STATUS_SUCCESS ? next : NULL;
    }
    if (path) ti->pfnReleasePathInfo(topology, path);
    return clone;
}
/* h4 rev 6: path list of a topology (byte n = source << 4 | target of path n, at most 7) and whether target 2 is in it. */
static ULONGLONG q2q_ext_topology_list(const DXGK_VIDPNTOPOLOGY_INTERFACE *ti, D3DKMDT_HVIDPNTOPOLOGY topology, ULONG *n, BOOLEAN *t2)
{
    const D3DKMDT_VIDPN_PRESENT_PATH *path = NULL, *next = NULL;
    ULONGLONG list = 0;
    NTSTATUS st = ti->pfnAcquireFirstPathInfo(topology, &path);
    *n = 0; *t2 = FALSE;
    while (st == STATUS_SUCCESS && path) {
        if (*n < 7) list |= (ULONGLONG)(((path->VidPnSourceId & 0xfU) << 4) | (path->VidPnTargetId & 0xfU)) << (8 * *n);
        ++*n;
        if (path->VidPnTargetId == 2) *t2 = TRUE;
        st = ti->pfnAcquireNextPathInfo(topology, path, &next);
        ti->pfnReleasePathInfo(topology, path);
        path = st == STATUS_SUCCESS ? next : NULL;
    }
    if (path) ti->pfnReleasePathInfo(topology, path);
    return list;
}
static volatile LONG Q2qHpdOff[3]; /* wddm131: child reported disconnected; h4: 3 children */
#define Q2Q_EXT_PERIOD (10000000LL / 60)
static const USHORT Q2qExtModes[2][2] = { { 1920, 1080 }, { 640, 480 } };
static VOID q2q_ext_event(const char *stage, NTSTATUS status, ULONGLONG value)
{
    if (InterlockedIncrement(&Q2qExtEvents) <= 96) q2q_wddm_event(stage, status, value);
}
static VOID q2q_ext_start(VOID);
static ULONG q2q_disp_w(ULONG id) { return id == 2 && Q2qExtOn ? Q2qExtW : id == 1 && Q2qCovOn ? Q2qCovWidth : Q2qDispPost.Width; }
static ULONG q2q_disp_h(ULONG id) { return id == 2 && Q2qExtOn ? Q2qExtH : id == 1 && Q2qCovOn ? Q2qCovHeight : Q2qDispPost.Height; }
/* wddm69: direct scanout */
static volatile LONG Q2qScanReady, Q2qScanActive, Q2qScanDirectFlips, Q2qScanFallbacks, Q2qScanEvents;
static volatile LONG64 Q2qScanWaitUs;
static volatile LONG Q2qScanDestroyGen; /* wddm71 */
static volatile LONG Q2qScanAdoptBroken, Q2qScanAdoptSkips, Q2qScanAdoptFails, Q2qScanWitnessOk, Q2qScanWitnessFlat; /* wddm72 */
static volatile LONG Q2qFlipSampleLit, Q2qFlipSampleBlack, Q2qFlipSampleEvents, Q2qFlipSampleLast = -1; /* wddm124 */
static volatile LONG Q2qScanReclaimed, Q2qScanReclaimRefused, Q2qScanReclaimNone, Q2qScanReclaimOff, Q2qScanReclaimEvents; /* reclaim */
static volatile ULONG Q2qScanCurPa; /* reclaim: inner address last given to the pipes */
static VOID q2q_scan_reclaim_event(const char *stage, NTSTATUS status, ULONGLONG value) /* reclaim */
{
    if (InterlockedIncrement(&Q2qScanReclaimEvents) <= 48) q2q_wddm_event(stage, status, value);
}

static VOID q2q_disp_event(ULONG kind, const char *stage, NTSTATUS status, ULONGLONG value)
{
    if (InterlockedIncrement(&Q2qDispSeen[kind]) <= Q2Q_DISP_DETAIL) q2q_wddm_event(stage, status, value);
}

/* ---- vsync ---- */

static KSYNCHRONIZE_ROUTINE q2q_disp_vsync_sync;
static BOOLEAN q2q_disp_vsync_sync(PVOID context)
{
    DXGKARGCB_NOTIFY_INTERRUPT_DATA data;
    ULONG mask = context ? *(const ULONG *)context : 3U; /* wddm88: bit 0 inner, bit 1 cover */
    if (!Q2qWddmStarted) return FALSE;
    RtlZeroMemory(&data, sizeof(data));
    data.InterruptType = DXGK_INTERRUPT_CRTC_VSYNC;
    data.CrtcVsync.VidPnTargetId = 0;
    data.CrtcVsync.PhysicalAddress = Q2qDispShownPa;
    if (mask & 1U) Q2qWddmDxgk.DxgkCbNotifyInterrupt(Q2qWddmDxgk.DeviceHandle, &data);
    if (Q2qCovOn && (mask & 2U)) { /* wddm74 */
        RtlZeroMemory(&data, sizeof(data));
        data.InterruptType = DXGK_INTERRUPT_CRTC_VSYNC;
        data.CrtcVsync.VidPnTargetId = 1;
        data.CrtcVsync.PhysicalAddress = Q2qCovShownPa;
        Q2qWddmDxgk.DxgkCbNotifyInterrupt(Q2qWddmDxgk.DeviceHandle, &data);
    }
    if (Q2qExtPath && (mask & 4U)) { /* h4: source / target 2 */
        RtlZeroMemory(&data, sizeof(data));
        data.InterruptType = DXGK_INTERRUPT_CRTC_VSYNC;
        data.CrtcVsync.VidPnTargetId = 2;
        data.CrtcVsync.PhysicalAddress = Q2qExtShownPa;
        Q2qWddmDxgk.DxgkCbNotifyInterrupt(Q2qWddmDxgk.DeviceHandle, &data);
    }
    Q2qWddmDxgk.DxgkCbQueueDpc(Q2qWddmDxgk.DeviceHandle);
    return TRUE;
}

/* DISPATCH_LEVEL, every 0.5 ms (wddm88). */
static volatile LONG Q2qItOff; /* h4r6it2: tentative definition, the same object as in the governor include */
static volatile LONG Q2qFoldKeep, Q2qCvCommitMs, Q2qCvFlipMs; /* h4r6cv: tentative definitions (governor / fold includes) */
static EXT_CALLBACK q2q_disp_tick;
static VOID q2q_disp_tick(PEX_TIMER timer, PVOID context)
{
    LONG64 now = (LONG64)KeQueryInterruptTime();
    BOOLEAN flip = FALSE, tick = FALSE, result = FALSE, ctick = FALSE, cflip = FALSE, etick = FALSE, eflip = FALSE; /* h4 */
    ULONG mask = 0;
    LONG seq;
    UNREFERENCED_PARAMETER(timer);
    UNREFERENCED_PARAMETER(context);
    if (!Q2qDispOn || !Q2qWddmStarted) return;
    q2q_dcvs_sample(*(volatile ULONG *)&Q2qMsmFence != *(volatile ULONG *)&Q2qMsmCompleted); /* wddm75 */
    /* wddm75: the vsync first; flips complete only at it */
    if (now >= Q2qDispNextVsync) {
        tick = TRUE;
        Q2qDispNextVsync += Q2Q_DISP_PERIOD;
        if (Q2qDispNextVsync <= now) Q2qDispNextVsync = now + Q2Q_DISP_PERIOD;
        Q2qDispLastVsync = now;
    }
    if (Q2qCovOn && now >= Q2qCovNextVsync) { /* wddm88: the cover's own deadline */
        ctick = TRUE;
        Q2qCovNextVsync += Q2Q_COV_PERIOD;
        if (Q2qCovNextVsync <= now) Q2qCovNextVsync = now + Q2Q_COV_PERIOD;
        Q2qCovLastVsync = now;
    }
    if (Q2qExtPath && now >= Q2qExtNextVsync) { /* h4: source 2 at 60 Hz; its flip completes at its own tick */
        etick = TRUE;
        Q2qExtNextVsync += Q2Q_EXT_PERIOD;
        if (Q2qExtNextVsync <= now) Q2qExtNextVsync = now + Q2Q_EXT_PERIOD;
        Q2qExtLastVsync = now;
        if (Q2qExtFlipPending && (!Q2qExtStreaming || Q2qExtScanSeq == Q2qExtScanDone || ++Q2qExtFlipWait >= 3)) { /* h4 rev 3 */
            InterlockedExchange(&Q2qExtFlipPending, 0);
            InterlockedExchange(&Q2qExtFlipWait, 0);
            Q2qExtShownPa = Q2qExtScanPa;
            eflip = TRUE;
        }
    }
    seq = Q2qDispScanSeq;
    if (seq != Q2qDispScanDone && seq != Q2qDispKicked) {
        InterlockedExchange(&Q2qDispKicked, seq);
        KeSetEvent(&Q2qWaKick, IO_NO_INCREMENT, FALSE);
    }
    if (tick && Q2qDispFlipPending && seq == Q2qDispScanDone) {
        InterlockedExchange(&Q2qDispFlipPending, 0);
        Q2qDispShownPa = Q2qDispScanPa;
        Q2qDispLastFlipDone = now;
        flip = TRUE;
    }
    if (Q2qCovOn) { /* wddm74: cover flips, same rules */
        LONG cseq = Q2qCovScanSeq;
        if (cseq != Q2qCovScanDone) KeSetEvent(&Q2qWaKick, IO_NO_INCREMENT, FALSE);
        if (ctick && Q2qCovFlipPending && cseq == Q2qCovScanDone) { /* wddm88: at the cover's tick */
            InterlockedExchange(&Q2qCovFlipPending, 0);
            Q2qCovShownPa = Q2qCovScanPa;
            Q2qCovLastFlipDone = now;
            cflip = TRUE;
        }
    }
    if (Q2qExtKickReady) { /* h4 rev 3: a new flip of source 2 for q2q_ext_thread */
        LONG eseq = Q2qExtScanSeq;
        if (eseq != Q2qExtScanDone && eseq != Q2qExtKicked) {
            InterlockedExchange(&Q2qExtKicked, eseq);
            KeSetEvent(&Q2qExtKick, IO_NO_INCREMENT, FALSE);
        }
    }
    if (flip || (tick && Q2qDispVsyncOn)) mask |= 1U; /* wddm88 */
    if (cflip || (ctick && Q2qDispVsyncOn)) mask |= 2U;
    if (eflip || (etick && Q2qDispVsyncOn)) mask |= 4U; /* h4 */
    if (mask) {
        InterlockedIncrement(&Q2qDispNotifies);
        Q2qWddmDxgk.DxgkCbSynchronizeExecution(Q2qWddmDxgk.DeviceHandle, q2q_disp_vsync_sync, &mask, 0, &result);
    }
    { /* h4r6it: idle tick (0.5 ms while anything is happening, the vsync period after 100 ms of nothing) */
        BOOLEAN active = Q2qDispVsyncOn || Q2qDispFlipPending || Q2qExtPath || Q2qExtFlipPending ||
            Q2qDispScanSeq != Q2qDispScanDone || (Q2qCovOn && (Q2qCovFlipPending || Q2qCovScanSeq != Q2qCovScanDone)) ||
            *(volatile ULONG *)&Q2qMsmFence != *(volatile ULONG *)&Q2qMsmCompleted;
        LONG64 period = Q2Q_DISP_PERIOD;
        if (active || Q2qItOff) { /* h4r6it2: Q2qItOff = 1 behaves as always active */
            Q2qDispIdleTicks = 0;
            if (Q2qDispSlow) {
                InterlockedExchange(&Q2qDispSlow, 0);
                ExSetTimer(Q2qDispTimer, -5000LL, 5000LL, NULL);
                InterlockedIncrement(&Q2qDispSlowExits);
                if (InterlockedIncrement(&Q2qDispSlowRows) <= 32)
                    q2q_wddm_event("it_slow_enter_exit", STATUS_SUCCESS, ((ULONGLONG)(ULONG)Q2qDispSlowEnters << 32) | (ULONG)Q2qDispSlowExits);
            }
        } else if (!Q2qDispSlow && ++Q2qDispIdleTicks >= 200 && period >= 20000LL && period <= 400000LL) {
            InterlockedExchange(&Q2qDispSlow, 1);
            ExSetTimer(Q2qDispTimer, -period, period, NULL);
            InterlockedIncrement(&Q2qDispSlowEnters);
            if (InterlockedIncrement(&Q2qDispSlowRows) <= 32)
                q2q_wddm_event("it_slow_enter_exit", STATUS_SUCCESS, ((ULONGLONG)(ULONG)Q2qDispSlowEnters << 32) | (ULONG)Q2qDispSlowExits);
        }
    }
    if (!Q2qDispStatStart) Q2qDispStatStart = now;
    else if (now - Q2qDispStatStart >= 100000000LL) {
        Q2qDispStatStart = now;
        if (Q2qDispStatRows < 24) {
            ++Q2qDispStatRows;
            q2q_wddm_event("wddm16_display_flips_copies", STATUS_SUCCESS,
                ((ULONGLONG)(ULONG)Q2qDispFlips << 32) | (ULONG)Q2qDispCopies);
            q2q_wddm_event("wddm16_display_notifies_rect_copies", STATUS_SUCCESS,
                ((ULONGLONG)(ULONG)Q2qDispNotifies << 32) | (ULONG)Q2qDispRectCopies);
            q2q_wddm_event("wddm16_display_copy_microseconds_total", STATUS_SUCCESS, (ULONG)Q2qDispCopyUs);
            q2q_wddm_event("wddm69_scan_direct_flips_fallbacks", STATUS_SUCCESS,
                ((ULONGLONG)(ULONG)Q2qScanDirectFlips << 32) | (ULONG)Q2qScanFallbacks);
            q2q_wddm_event("wddm69_scan_fence_wait_us_total", STATUS_SUCCESS, (ULONGLONG)Q2qScanWaitUs);
            q2q_wddm_event("wddm74_cover_flips_direct_staged", STATUS_SUCCESS,
                ((ULONGLONG)(ULONG)Q2qCovFlips << 40) | ((ULONGLONG)((ULONG)Q2qCovDirect & 0xfffff) << 20) |
                ((ULONG)Q2qCovStaged & 0xfffff));
            q2q_wddm_event("wddm77_epss_perf_state_d2_d1_d0", STATUS_SUCCESS, q2q_cpuperf_row());
            q2q_wddm_event("wddm75_dcvs_level_votes_fails_on", STATUS_SUCCESS,
                ((ULONGLONG)(ULONG)Q2qDcvsLevel << 48) | ((ULONGLONG)((ULONG)Q2qDcvsVotes & 0xffff) << 32) |
                ((ULONGLONG)((ULONG)Q2qDcvsFails & 0xffff) << 16) | (ULONG)(Q2qDcvsOn & 0xffff));
            q2q_wddm_event("wddm75_dcvs_windows_l0_l1_l2_l3_l4", STATUS_SUCCESS,
                ((ULONGLONG)((ULONG)Q2qDcvsWindows[0] & 0xfff) << 48) | ((ULONGLONG)((ULONG)Q2qDcvsWindows[1] & 0xfff) << 36) |
                ((ULONGLONG)((ULONG)Q2qDcvsWindows[2] & 0xfff) << 24) | ((ULONGLONG)((ULONG)Q2qDcvsWindows[3] & 0xfff) << 12) |
                ((ULONG)Q2qDcvsWindows[4] & 0xfff));
            q2q_wddm_event("wddm72_adopt_skips_fails_witness_ok_flat_broken", STATUS_SUCCESS,
                ((ULONGLONG)(ULONG)Q2qScanAdoptSkips << 48) | ((ULONGLONG)((ULONG)Q2qScanAdoptFails & 0xffff) << 32) |
                ((ULONGLONG)((ULONG)Q2qScanWitnessOk & 0xffff) << 16) | ((ULONG)(Q2qScanWitnessFlat & 0xff) << 8) |
                (ULONG)(Q2qScanAdoptBroken & 0xff));
            q2q_wddm_event("wddm124_flip_sample_lit_black", STATUS_SUCCESS,
                ((ULONGLONG)(ULONG)Q2qFlipSampleLit << 32) | (ULONG)Q2qFlipSampleBlack);
            q2q_wddm_event("wddm71_scan_pool_taken_missed_released", STATUS_SUCCESS,
                ((ULONGLONG)(ULONG)Q2qScanContigMade << 40) | ((ULONGLONG)(ULONG)Q2qScanContigMiss << 20) |
                (ULONG)Q2qScanPoolReleased);
            q2q_wddm_event("it_slow_now_enters_exits", STATUS_SUCCESS, /* h4r6it */
                ((ULONGLONG)(Q2qDispSlow & 1) << 63) | ((ULONGLONG)((ULONG)Q2qDispSlowEnters & 0x7fffffff) << 32) | (ULONG)Q2qDispSlowExits);
            q2q_wddm_event("reclaim_scan_reclaimed_refused_none", STATUS_SUCCESS, /* reclaim */
                ((ULONGLONG)(ULONG)Q2qScanReclaimed << 40) | ((ULONGLONG)((ULONG)Q2qScanReclaimRefused & 0xfffff) << 20) |
                ((ULONG)Q2qScanReclaimNone & 0xfffff));
            if (Q2qExtOn) q2q_wddm_event("h4_ext_flips_path_hpdoff_w_h", STATUS_SUCCESS, /* h4 */
                ((ULONGLONG)(ULONG)Q2qExtFlips << 40) | ((ULONGLONG)(Q2qExtPath & 1) << 36) | ((ULONGLONG)(Q2qHpdOff[2] & 1) << 32) |
                ((Q2qExtW & 0xffffU) << 16) | (Q2qExtH & 0xffffU));
        }
    }
}

static NTSTATUS q2q_disp_get_scan_line(DXGKARG_GETSCANLINE *arguments)
{
    LONG64 since, period;
    ULONG height, total, line;
    if (!arguments) return STATUS_INVALID_PARAMETER;
    period = arguments->VidPnTargetId == 2 && Q2qExtOn ? Q2Q_EXT_PERIOD : arguments->VidPnTargetId == 1 && Q2qCovOn ? Q2Q_COV_PERIOD : Q2Q_DISP_PERIOD; /* wddm88; h4 */
    since = (LONG64)KeQueryInterruptTime() - (arguments->VidPnTargetId == 2 && Q2qExtOn ? Q2qExtLastVsync :
        arguments->VidPnTargetId == 1 && Q2qCovOn ? Q2qCovLastVsync : Q2qDispLastVsync);
    height = q2q_disp_h(arguments->VidPnTargetId); /* wddm74 */
    total = height + Q2Q_DISP_VBLANK;
    if (since < 0 || since >= period) since = 0;
    line = (ULONG)(since * total / period);
    arguments->InVerticalBlank = line >= height;
    arguments->ScanLine = line;
    return STATUS_SUCCESS;
}

/* ---- wddm69: direct scanout of contiguous primaries through VIG0/VIG1 (scripts/derive/scan_direct_69.py, 69b.py;
 * the register accesses are q2q_wddm_scan_mdp.inc) ---- */

static VOID q2q_scan_event(const char *stage, NTSTATUS status, ULONGLONG value)
{
    if (InterlockedIncrement(&Q2qScanEvents) <= 64) q2q_wddm_event(stage, status, value);
}

/* PASSIVE_LEVEL, display start, after the framebuffer was taken over. */
static VOID q2q_scan_setup(VOID)
{
    ULONG values[6] = { 0, 0, 0, 0, 0, 0 };
    BOOLEAN ok = q2q_mdp_scan_setup((ULONGLONG)Q2qDispPost.PhysicAddress.QuadPart, Q2qDispFbBytes, Q2qDispPost.Pitch, values);
    q2q_scan_event("wddm69_scan_vig0_addr_stride", STATUS_SUCCESS, ((ULONGLONG)values[0] << 32) | values[1]);
    q2q_scan_event("wddm69_scan_vig1_addr_stride", STATUS_SUCCESS, ((ULONGLONG)values[3] << 32) | values[4]);
    q2q_scan_event("wddm69_scan_vig_formats", STATUS_SUCCESS, ((ULONGLONG)values[2] << 32) | values[5]);
    q2q_scan_event("wddm69_scan_vig_active_mask", STATUS_SUCCESS, Q2qMdpActiveMask);
    if (!ok) {
        q2q_scan_event("wddm69_scan_preconditions_failed", STATUS_NOT_SUPPORTED, 0);
        return;
    }
    q2q_scan_pool_init(max(ROUND_TO_PAGES((SIZE_T)Q2qDispPost.Pitch * Q2qDispPost.Height), /* wddm71: before any primary */
        (((SIZE_T)((Q2qDispPost.Width * 4U + 255U) & ~255U) * Q2qDispPost.Height + 0xFFFFFU) & ~(SIZE_T)0xFFFFF))); /* pool16: DWM primaries are 256-byte pitch, 1 MiB rounded */
    Q2qScanWantBytes = ROUND_TO_PAGES((SIZE_T)Q2qDispPost.Pitch * Q2qDispPost.Height);
    InterlockedExchange(&Q2qScanReady, 1);
    q2q_scan_event("wddm69_scan_ready_primary_bytes", STATUS_SUCCESS, Q2qScanWantBytes);
}

/* wddm71: copy thread, PASSIVE_LEVEL, engine lock THEN scan lock held (the order of every other path). Reports the
 * buffer object's last fence (known: it is an msm buffer) and TRUE with its scanout address when the pipes can fetch it
 * directly (mode size, 32 bpp pitch within the 16-bit stride, one contiguous run below 4 GiB). */
static BOOLEAN q2q_scan_lookup(Q2Q_WA_ALLOC *alloc, ULONG *pa, ULONG *fence, BOOLEAN *known)
{
    Q2Q_MSM_BO *bo;
    SIZE_T need;
    ULONG address = 0;
    *pa = 0; *fence = 0; *known = FALSE;
    if (!alloc || !alloc->Desc.bo) return FALSE;
    bo = q2q_msm_bo(alloc->Desc.bo);
    if (!bo) return FALSE;
    *fence = bo->LastFence;
    *known = TRUE;
    if (!Q2qScanReady || alloc->Desc.width != Q2qDispPost.Width ||
            alloc->Desc.height != Q2qDispPost.Height || alloc->Desc.pitch < alloc->Desc.width * 4U ||
            (alloc->Desc.pitch & 63U) || alloc->Desc.pitch > 0xffffU || (alloc->Desc.bo_offset & 63U)) return FALSE;
    need = (SIZE_T)alloc->Desc.bo_offset + (SIZE_T)alloc->Desc.pitch * alloc->Desc.height;
    if (!bo->Mdl || bo->Bytes < need || !q2q_scan_mdl_contiguous(bo->Mdl, need, &address)) return FALSE;
    *pa = address + alloc->Desc.bo_offset;
    return TRUE;
}

/* The pipes back on the framebuffer (its content must already be the frame to show). */
static VOID q2q_scan_restore(VOID)
{
    if (!Q2qScanReady || !InterlockedExchange(&Q2qScanActive, 0)) return;
    q2q_mdp_scan_restore();
    if (InterlockedIncrement(&Q2qScanFallbacks) <= 4) q2q_scan_event("wddm69_scan_back_to_framebuffer", STATUS_SUCCESS, 0);
}

/* wddm70: whole-frame copy into the framebuffer on the CALLING thread (never the copy workers, which only the copy
 * thread may feed): for DestroyAllocation and the display stop. */
static VOID q2q_scan_copy_plain(Q2Q_WA_ALLOC *alloc, PUCHAR pixels)
{
    ULONG y, rows = alloc->Desc.height < Q2qDispPost.Height ? alloc->Desc.height : Q2qDispPost.Height;
    SIZE_T bytes = (SIZE_T)(alloc->Desc.width < Q2qDispPost.Width ? alloc->Desc.width : Q2qDispPost.Width) * 4;
    for (y = 0; y < rows; ++y)
        RtlCopyMemory(Q2qDispFb + (SIZE_T)y * Q2qDispPost.Pitch, pixels + (SIZE_T)y * alloc->Desc.pitch, bytes);
}

/* ---- scanout (copy thread, PASSIVE_LEVEL, scan lock held) ---- */

static VOID q2q_disp_copy_rect(PUCHAR source, ULONG pitch, ULONG width, ULONG height, const RECT *rect)
{
    LONG l = rect->left, t = rect->top, r = rect->right, b = rect->bottom, y;
    /* wddm122: a smaller (centered) source mode lands in the middle of the panel */
    SIZE_T dx = width < Q2qDispPost.Width ? (Q2qDispPost.Width - width) / 2 : 0;
    SIZE_T dy = height < Q2qDispPost.Height ? (Q2qDispPost.Height - height) / 2 : 0;
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (r > (LONG)width) r = (LONG)width;
    if (b > (LONG)height) b = (LONG)height;
    if (r > (LONG)Q2qDispPost.Width) r = (LONG)Q2qDispPost.Width;
    if (b > (LONG)Q2qDispPost.Height) b = (LONG)Q2qDispPost.Height;
    if (r <= l || b <= t) return;
    /* wddm62: large copies in row bands on the copy workers (copy thread only, like every caller here) */
    if (q2q_pc_copy(Q2qDispFb + ((SIZE_T)t + dy) * Q2qDispPost.Pitch + ((SIZE_T)l + dx) * 4, Q2qDispPost.Pitch,
            source + (SIZE_T)t * pitch + (SIZE_T)l * 4, pitch, (ULONG)(r - l) * 4U, b - t)) return;
    for (y = t; y < b; ++y)
        RtlCopyMemory(Q2qDispFb + ((SIZE_T)y + dy) * Q2qDispPost.Pitch + ((SIZE_T)l + dx) * 4,
            source + (SIZE_T)y * pitch + (SIZE_T)l * 4, (SIZE_T)(r - l) * 4);
}

/* reclaim (2026-11-29): copy thread, engine lock THEN scan lock held, no free pool entry for a mode-size primary of
 * `bytes`. pool1/dpx0 measured that DWM never destroys the primaries of the boot after a fold/unfold or a rotation
 * (no >= 15 MiB allocation destroyed, pool "released" 0), so the 4 inner entries stay taken and the new primaries are
 * copied by the CPU (~5 ms each, 2 flips in 3). Here the inner entry that was scanned out least recently, and not for
 * at least 2 s, is given back: its buffer's last submission retired, no user view, not the address the pipes fetch now,
 * still adopted exactly as q2q_scan_adopt left it. Its contents go back to the buffer's ORIGINAL pages (kept since the
 * adoption) and Q2qGpuBoAdoptPages maps those pages again at the buffer's same GPU address (the adoption the other way
 * round); then the entry is free. Any refusal of the remap stops reclaiming for this boot. TRUE when an entry was freed. */
static BOOLEAN q2q_scan_reclaim(SIZE_T bytes, PVOID keep)
{
    LONG i, count = Q2qScanPoolCount, best = -1;
    LARGE_INTEGER now, frequency;
    Q2Q_SCAN_POOL_ENTRY *entry;
    Q2Q_MSM_BO *victim = NULL;
    PMDL poolMdl = NULL;
    PVOID poolCpu = NULL;
    NTSTATUS status;
    ULONG s, handle;
    LONG64 age;
    if (Q2qScanReclaimOff || !GpuBoOwner) return FALSE;
    now = KeQueryPerformanceCounter(&frequency);
    for (i = 0; i < count; ++i) {
        Q2Q_SCAN_POOL_ENTRY *e = &Q2qScanPool[i];
        Q2Q_MSM_BO *m;
        PVOID b = e->Bo;
        if (!e->Va || e->Kind != 1 || !b || b == Q2Q_SCAN_RESERVED || b == keep || bytes > e->Bytes ||
                !e->OldMdl || !e->OldCpu || !e->Mdl || e->Checked == 2) continue;
        if (now.QuadPart - e->LastScanQpc < 2 * frequency.QuadPart) continue;
        if (Q2qScanActive && Q2qScanCurPa >= e->Pa && (ULONGLONG)Q2qScanCurPa < (ULONGLONG)e->Pa + e->Bytes) continue;
        m = q2q_msm_bo(e->Handle);
        if (!m || m->Bo != (Q2Q_MMUI_BO *)b || m->Cpu != (PVOID)e->Va || m->Mdl != e->Mdl || !m->Bytes || m->Bytes > e->Bytes ||
                (m->Bytes & (PAGE_SIZE - 1))) continue;
        if (m->LastFence && !q2q_msm_done(m->LastFence)) continue;
        for (s = 0; s < Q2Q_MSM_SHARES; ++s) if (m->Share[s].Va) break;
        if (s < Q2Q_MSM_SHARES) continue;
        if (best < 0 || e->LastScanQpc < Q2qScanPool[best].LastScanQpc) { best = i; victim = m; }
    }
    if (best < 0 || !victim) {
        if (InterlockedIncrement(&Q2qScanReclaimNone) <= 8) q2q_scan_reclaim_event("reclaim_no_idle_entry", STATUS_NO_MEMORY, bytes);
        return FALSE;
    }
    entry = &Q2qScanPool[best];
    handle = entry->Handle;
    age = (now.QuadPart - entry->LastScanQpc) * 1000LL / frequency.QuadPart;
    if (!q2q_pc_copy((PUCHAR)entry->OldCpu, PAGE_SIZE, entry->Va, PAGE_SIZE, PAGE_SIZE, (LONG)(victim->Bytes >> PAGE_SHIFT)))
        RtlCopyMemory(entry->OldCpu, entry->Va, victim->Bytes);
    KeMemoryBarrier();
    status = Q2qGpuBoAdoptPages(GpuBoOwner, (Q2Q_MMUI_BO *)entry->Bo, entry->OldMdl, entry->OldCpu, &poolMdl, &poolCpu);
    if (!NT_SUCCESS(status)) { /* the buffer keeps the entry's pages (Q2qGpuBoAdoptPages maps them back on a failed map) */
        InterlockedExchange(&Q2qScanReclaimOff, 1);
        InterlockedIncrement(&Q2qScanReclaimRefused);
        q2q_scan_reclaim_event("reclaim_remap_refused_off_index", status, ((ULONGLONG)best << 32) | handle);
        return FALSE;
    }
    if (poolMdl != entry->Mdl || poolCpu != (PVOID)entry->Va) {
        /* not expected: the buffer maps its original pages again, the entry is left taken and never reused */
        victim->Cpu = entry->OldCpu;
        victim->Mdl = entry->OldMdl;
        entry->Kind = 0;
        InterlockedExchange(&Q2qScanReclaimOff, 1);
        InterlockedIncrement(&Q2qScanReclaimRefused);
        q2q_scan_reclaim_event("reclaim_remap_unexpected_pool_view_off_index", STATUS_UNSUCCESSFUL, ((ULONGLONG)best << 32) | handle);
        return FALSE;
    }
    victim->Cpu = entry->OldCpu;
    victim->Mdl = entry->OldMdl;
    entry->OldMdl = NULL;
    entry->OldCpu = NULL;
    MmUnlockPages(entry->Mdl);
    IoFreeMdl(entry->Mdl);
    entry->Mdl = NULL;
    entry->Kind = 0;
    entry->Handle = 0;
    InterlockedExchangePointer((PVOID volatile *)&entry->Bo, NULL);
    InterlockedIncrement(&Q2qScanReclaimed);
    q2q_scan_reclaim_event("reclaim_entry_index_handle_age_ms", STATUS_SUCCESS,
        ((ULONGLONG)best << 56) | ((ULONGLONG)(handle & 0xffffffU) << 32) | (ULONG)(age > 0xffffffffLL ? 0xffffffffLL : age));
    return TRUE;
}

/* reclaim: scan lock held, direct inner flip to `pa`: the entry holding it was just scanned out. */
static VOID q2q_scan_touch(ULONG pa)
{
    LONG i, count = Q2qScanPoolCount;
    LONG64 now = KeQueryPerformanceCounter(NULL).QuadPart;
    InterlockedExchange((volatile LONG *)&Q2qScanCurPa, (LONG)pa);
    for (i = 0; i < count; ++i)
        if (Q2qScanPool[i].Va && pa >= Q2qScanPool[i].Pa && (ULONGLONG)pa < (ULONGLONG)Q2qScanPool[i].Pa + Q2qScanPool[i].Bytes)
            Q2qScanPool[i].LastScanQpc = now;
}

/* wddm72: copy thread, engine lock THEN scan lock held, the flipped primary unchanged since the lookup. Gives a
 * mode-size primary that is not contiguous a pool entry at its GPU address; TRUE with its scanout address. */
static BOOLEAN q2q_scan_adopt(Q2Q_WA_ALLOC *alloc, ULONG *pa)
{
    Q2Q_MSM_BO *bo;
    Q2Q_SCAN_POOL_ENTRY *entry;
    SIZE_T need;
    ULONG i, address = 0;
    NTSTATUS status;
    LARGE_INTEGER now;
    *pa = 0;
    if (!Q2qScanReady || Q2qScanAdoptBroken || !alloc || !alloc->Desc.bo || alloc->Desc.width != Q2qDispPost.Width ||
            alloc->Desc.height != Q2qDispPost.Height || alloc->Desc.pitch < alloc->Desc.width * 4U ||
            (alloc->Desc.pitch & 63U) || alloc->Desc.pitch > 0xffffU || (alloc->Desc.bo_offset & 63U)) return FALSE;
    need = (SIZE_T)alloc->Desc.bo_offset + (SIZE_T)alloc->Desc.pitch * alloc->Desc.height;
    bo = q2q_msm_bo(alloc->Desc.bo);
    if (!bo || bo->Zombie || !bo->Bo || !bo->Cpu || !bo->Mdl || bo->Bytes < need) return FALSE;
    if (bo->LastFence && !q2q_msm_done(bo->LastFence)) {
        if (InterlockedIncrement(&Q2qScanAdoptSkips) <= 8) q2q_scan_event("wddm72_adopt_skipped_busy", STATUS_DEVICE_BUSY, bo->LastFence);
        return FALSE;
    }
    for (i = 0; i < Q2Q_MSM_SHARES; ++i)
        if (bo->Share[i].Va) {
            if (InterlockedIncrement(&Q2qScanAdoptSkips) <= 8)
                q2q_scan_event("wddm72_adopt_skipped_user_view", STATUS_SHARING_VIOLATION, alloc->Desc.bo);
            return FALSE;
        }
    entry = q2q_scan_pool_reserve(bo->Bytes);
    if (!entry && q2q_scan_reclaim(bo->Bytes, bo->Bo)) entry = q2q_scan_pool_reserve(bo->Bytes); /* reclaim */
    if (!entry) {
        if (InterlockedIncrement(&Q2qScanAdoptFails) <= 8)
            q2q_scan_event("wddm72_adopt_no_pool_entry", STATUS_NO_MEMORY, ((ULONGLONG)alloc->Desc.bo << 32) | (ULONG)bo->Bytes);
        return FALSE;
    }
    if (!q2q_pc_copy(entry->Va + alloc->Desc.bo_offset, alloc->Desc.pitch, (PUCHAR)bo->Cpu + alloc->Desc.bo_offset,
            alloc->Desc.pitch, alloc->Desc.pitch, (LONG)alloc->Desc.height))
        RtlCopyMemory(entry->Va + alloc->Desc.bo_offset, (PUCHAR)bo->Cpu + alloc->Desc.bo_offset,
            (SIZE_T)alloc->Desc.pitch * alloc->Desc.height);
    status = q2q_scan_pool_commit(entry, GpuBoOwner, bo->Bo);
    if (!NT_SUCCESS(status)) {
        if (InterlockedIncrement(&Q2qScanAdoptFails) <= 8) q2q_scan_event("wddm72_adopt_remap_failed", status, alloc->Desc.bo);
        return FALSE;
    }
    entry->WitnessOld = q2q_scan_witness((PUCHAR)entry->OldCpu + alloc->Desc.bo_offset, alloc->Desc.pitch,
        alloc->Desc.height, alloc->Desc.width * 4U);
    entry->WitnessNew = entry->WitnessOld;
    now = KeQueryPerformanceCounter(NULL);
    entry->AdoptQpc = now.QuadPart;
    entry->LastScanQpc = now.QuadPart; entry->Handle = alloc->Desc.bo; entry->Kind = 1; /* reclaim */
    bo->Cpu = entry->Va;
    bo->Mdl = entry->Mdl;
    q2q_scan_event("wddm72_adopted_bo_pa", STATUS_SUCCESS, ((ULONGLONG)alloc->Desc.bo << 32) | entry->Pa);
    if (!q2q_scan_mdl_contiguous(bo->Mdl, need, &address)) return FALSE;
    *pa = address + alloc->Desc.bo_offset;
    return TRUE;
}

/* wddm72: scan lock held, before a direct flip of `alloc`. FALSE when adoption is now known broken (the buffer's CPU
 * view was moved back to the pages the GPU still writes). */
static BOOLEAN q2q_scan_witness_check(Q2Q_WA_ALLOC *alloc)
{
    Q2Q_MSM_BO *bo = alloc ? q2q_msm_bo(alloc->Desc.bo) : NULL;
    LONG i, count = Q2qScanPoolCount;
    LARGE_INTEGER now, frequency;
    if (!bo || !bo->Bo) return TRUE;
    for (i = 0; i < count; ++i) {
        Q2Q_SCAN_POOL_ENTRY *entry = &Q2qScanPool[i];
        ULONG oldNow, newNow;
        if (entry->Bo != (PVOID)bo->Bo || entry->Checked || !entry->OldCpu) continue;
        now = KeQueryPerformanceCounter(&frequency);
        if (now.QuadPart - entry->AdoptQpc < 2 * frequency.QuadPart) return TRUE;
        oldNow = q2q_scan_witness((PUCHAR)entry->OldCpu + alloc->Desc.bo_offset, alloc->Desc.pitch,
            alloc->Desc.height, alloc->Desc.width * 4U);
        newNow = q2q_scan_witness(entry->Va + alloc->Desc.bo_offset, alloc->Desc.pitch,
            alloc->Desc.height, alloc->Desc.width * 4U);
        if (oldNow != entry->WitnessOld) {
            InterlockedExchange(&Q2qScanAdoptBroken, 1);
            bo->Cpu = entry->OldCpu;
            bo->Mdl = entry->OldMdl;
            entry->Checked = 2;
            q2q_scan_event("wddm72_witness_original_pages_written_adoption_off", STATUS_UNSUCCESSFUL,
                ((ULONGLONG)oldNow << 32) | entry->WitnessOld);
            return FALSE;
        }
        if (newNow != entry->WitnessOld) {
            entry->Checked = 1;
            InterlockedIncrement(&Q2qScanWitnessOk);
            q2q_scan_event("wddm72_witness_ok_new_pages_written", STATUS_SUCCESS, ((ULONGLONG)newNow << 32) | entry->WitnessOld);
        } else if (InterlockedIncrement(&Q2qScanWitnessFlat) <= 8) {
            q2q_scan_event("wddm72_witness_inconclusive_unchanged", STATUS_SUCCESS, entry->WitnessOld);
        }
        return TRUE;
    }
    return TRUE;
}

/* wddm124: scan lock held, direct path. Read-only sample of the flipped primary (diagnostic). */
static VOID q2q_flip_sample(Q2Q_WA_ALLOC *alloc)
{
    static const UCHAR fx[5] = { 2, 2, 2, 1, 3 }, fy[5] = { 2, 1, 3, 2, 2 };
    Q2Q_MSM_BO *bo = alloc ? q2q_msm_bo(alloc->Desc.bo) : NULL;
    PUCHAR cpu;
    ULONG w, h, p, i, v[5], lit = 0;
    if (!bo || !bo->Cpu) return;
    w = alloc->Desc.width; h = alloc->Desc.height; p = alloc->Desc.pitch;
    cpu = (PUCHAR)bo->Cpu + alloc->Desc.bo_offset;
    for (i = 0; i < 5; ++i) {
        v[i] = *(volatile ULONG *)(cpu + (SIZE_T)(h * fy[i] / 4) * p + (SIZE_T)(w * fx[i] / 4) * 4);
        if ((v[i] & 0xffU) > 12 || ((v[i] >> 8) & 0xffU) > 12 || ((v[i] >> 16) & 0xffU) > 12) lit = 1;
    }
    if (lit) InterlockedIncrement(&Q2qFlipSampleLit); else InterlockedIncrement(&Q2qFlipSampleBlack);
    if ((LONG)lit != Q2qFlipSampleLast && InterlockedIncrement(&Q2qFlipSampleEvents) <= 96)
        q2q_wddm_event("wddm124_flip_sample_bo_lit_up_center", STATUS_SUCCESS,
            ((ULONGLONG)(alloc->Desc.bo & 0xffffU) << 48) | ((ULONGLONG)lit << 47) |
            (((ULONGLONG)(KeQueryInterruptTime() / 10000000ULL) & 0x7fffULL) << 32) | v[0]);
    InterlockedExchange(&Q2qFlipSampleLast, (LONG)lit);
}

static VOID q2q_disp_scanout(VOID)
{
    Q2Q_WA_ALLOC *alloc;
    PUCHAR pixels;
    LARGE_INTEGER frequency, before, after;
    ULONG pa = 0, fence = 0;
    BOOLEAN direct = FALSE, known = FALSE;
    LONG generation;
    /* wddm71: engine lock, then scan lock; nothing waits while holding either */
    KeWaitForSingleObject(&Q2qEngineLock, Executive, KernelMode, FALSE, NULL);
    KeWaitForSingleObject(&Q2qDispScanLock, Executive, KernelMode, FALSE, NULL);
    alloc = Q2qDispScanCur;
    generation = Q2qScanDestroyGen;
    if (alloc && Q2qDispVisible) direct = q2q_scan_lookup(alloc, &pa, &fence, &known);
    KeReleaseMutex(&Q2qDispScanLock, FALSE);
    KeReleaseMutex(&Q2qEngineLock, FALSE);
    if (!alloc) return;
    before = KeQueryPerformanceCounter(&frequency);
    if (known) {
        if (fence) (void)q2q_msm_wait_seqno(fence, q2q_msm_after_ms(100)); /* wddm71: this buffer's own work only */
    } else {
        q2q_msm_wait_idle(); /* wddm55: a primary without an msm buffer object */
    }
    after = KeQueryPerformanceCounter(NULL);
    InterlockedAdd64(&Q2qScanWaitUs, (after.QuadPart - before.QuadPart) * 1000000LL / frequency.QuadPart);
    if (!direct && known && Q2qScanReady && !Q2qScanAdoptBroken && Q2qDispVisible) {
        /* wddm72: adoption, engine lock then scan lock like every other path */
        KeWaitForSingleObject(&Q2qEngineLock, Executive, KernelMode, FALSE, NULL);
        KeWaitForSingleObject(&Q2qDispScanLock, Executive, KernelMode, FALSE, NULL);
        if (Q2qDispScanCur == alloc && Q2qScanDestroyGen == generation) direct = q2q_scan_adopt(alloc, &pa);
        KeReleaseMutex(&Q2qDispScanLock, FALSE);
        KeReleaseMutex(&Q2qEngineLock, FALSE);
    }
    KeWaitForSingleObject(&Q2qDispScanLock, Executive, KernelMode, FALSE, NULL);
    if (Q2qDispScanCur != alloc || Q2qScanDestroyGen != generation) {
        KeReleaseMutex(&Q2qDispScanLock, FALSE); /* replaced or destroyed meanwhile: its own path handles it */
        return;
    }
    if (direct && Q2qDispVisible && !q2q_scan_witness_check(alloc)) direct = FALSE; /* wddm72 */
    if (direct && Q2qDispVisible) {
        q2q_flip_sample(alloc); /* wddm124 */
        q2q_scan_touch(pa); /* reclaim */
        q2q_mdp_scan_point(pa, alloc->Desc.pitch);
        InterlockedExchange(&Q2qScanActive, 1);
        if (InterlockedIncrement(&Q2qScanDirectFlips) <= 4)
            q2q_scan_event("wddm69_scan_direct_flip_pa_pitch", STATUS_SUCCESS, ((ULONGLONG)pa << 32) | alloc->Desc.pitch);
        KeReleaseMutex(&Q2qDispScanLock, FALSE);
        return;
    }
    if (Q2qDispFb && Q2qDispVisible && (pixels = q2q_wa_pixels(alloc)) != NULL &&
            alloc->Desc.pitch >= alloc->Desc.width * 4) {
        RECT all;
        all.left = all.top = 0;
        all.right = (LONG)alloc->Desc.width;
        all.bottom = (LONG)alloc->Desc.height;
        before = KeQueryPerformanceCounter(&frequency);
        q2q_disp_copy_rect(pixels, alloc->Desc.pitch, alloc->Desc.width, alloc->Desc.height, &all);
        after = KeQueryPerformanceCounter(NULL);
        InterlockedExchangeAdd(&Q2qDispCopyUs, (LONG)((after.QuadPart - before.QuadPart) * 1000000 / frequency.QuadPart));
        InterlockedIncrement(&Q2qDispCopies);
        q2q_disp_event(0, "wddm16_scanout_copy", STATUS_SUCCESS,
            ((ULONGLONG)alloc->Desc.bo << 48) | ((ULONGLONG)(alloc->Desc.pitch & 0xffff) << 32) |
            ((ULONGLONG)(alloc->Desc.width & 0xffff) << 16) | (alloc->Desc.height & 0xffff));
        q2q_scan_restore(); /* wddm69: the framebuffer holds this frame now */
    } else {
        q2q_disp_event(1, "wddm16_scanout_without_pixels", STATUS_UNSUCCESSFUL, alloc->Desc.bo);
    }
    KeReleaseMutex(&Q2qDispScanLock, FALSE);
}

/* ---- wddm74: the cover source ---- */

/* PASSIVE_LEVEL, display start, after the inner scanout setup. TRUE: the cover is VidPN source/target 1. */
static BOOLEAN q2q_cov_start(VOID)
{
    ULONG values[6] = { 0, 0, 0, 0, 0, 0 }, pa = 0;
    SIZE_T bytes;
    BOOLEAN ok;
    if (!Q2qScanReady) return FALSE;
    ok = q2q_cov_setup((ULONGLONG)Q2qDispPost.PhysicAddress.QuadPart, (SIZE_T)Q2Q_COVER_FB_SPAN, Q2qDispPost.Pitch, values);
    q2q_cov_event("wddm74_cover_vig2_size_xy", STATUS_SUCCESS, ((ULONGLONG)values[0] << 32) | values[1]);
    q2q_cov_event("wddm74_cover_vig3_size_xy", STATUS_SUCCESS, ((ULONGLONG)values[3] << 32) | values[4]);
    q2q_cov_event("wddm74_cover_vig2_vig3_addr", STATUS_SUCCESS, ((ULONGLONG)values[2] << 32) | values[5]);
    if (!ok || Q2qCovWidth > 4096 || Q2qCovHeight > 4096 || (Q2qCovWidth * 4U) & 63U) {
        q2q_cov_event("wddm74_cover_preconditions_failed", STATUS_NOT_SUPPORTED, ((ULONGLONG)Q2qCovWidth << 32) | Q2qCovHeight);
        return FALSE;
    }
    Q2qCovStagePitch = Q2qCovWidth * 4U;
    bytes = ROUND_TO_PAGES((SIZE_T)Q2qCovStagePitch * Q2qCovHeight);
    Q2qCovStage = q2q_scan_contig_alloc(bytes, &pa);
    if (!Q2qCovStage || pa < Q2qCovRow * Q2qCovStagePitch) {
        q2q_cov_event("wddm74_cover_staging_refused", STATUS_INSUFFICIENT_RESOURCES, bytes);
        return FALSE;
    }
    Q2qCovStagePa = pa;
    RtlZeroMemory(Q2qCovStage, bytes);
    q2q_scan_pool_add(bytes, 3);
    q2q_cov_event("wddm74_cover_ready_width_height", STATUS_SUCCESS, ((ULONGLONG)Q2qCovWidth << 32) | Q2qCovHeight);
    return TRUE;
}

static BOOLEAN q2q_cov_geometry(Q2Q_WA_ALLOC *alloc)
{
    return alloc && alloc->Desc.bo && alloc->Desc.width == Q2qCovWidth && alloc->Desc.height == Q2qCovHeight &&
        alloc->Desc.pitch >= alloc->Desc.width * 4U && !(alloc->Desc.pitch & 63U) && alloc->Desc.pitch <= 0xffffU &&
        !(alloc->Desc.bo_offset & 63U);
}

/* Copy thread, engine lock then scan lock held. Like q2q_scan_lookup/q2q_scan_adopt for the cover size. */
static BOOLEAN q2q_cov_lookup(Q2Q_WA_ALLOC *alloc, BOOLEAN adopt, ULONG *pa, ULONG *fence, BOOLEAN *known)
{
    Q2Q_MSM_BO *bo;
    Q2Q_SCAN_POOL_ENTRY *entry;
    SIZE_T need;
    ULONG i, address = 0;
    *pa = 0; *fence = 0; *known = FALSE;
    if (!alloc || !alloc->Desc.bo) return FALSE;
    bo = q2q_msm_bo(alloc->Desc.bo);
    if (!bo) return FALSE;
    *fence = bo->LastFence;
    *known = TRUE;
    if (!q2q_cov_geometry(alloc)) return FALSE;
    need = (SIZE_T)alloc->Desc.bo_offset + (SIZE_T)alloc->Desc.pitch * alloc->Desc.height;
    if (!bo->Mdl || bo->Bytes < need) return FALSE;
    if (!q2q_scan_mdl_contiguous(bo->Mdl, need, &address)) {
        if (!adopt || Q2qScanAdoptBroken || bo->Zombie || !bo->Bo || !bo->Cpu || (bo->LastFence && !q2q_msm_done(bo->LastFence)))
            return FALSE;
        for (i = 0; i < Q2Q_MSM_SHARES; ++i) if (bo->Share[i].Va) return FALSE;
        entry = q2q_scan_pool_reserve(bo->Bytes);
        if (!entry) return FALSE;
        RtlCopyMemory(entry->Va + alloc->Desc.bo_offset, (PUCHAR)bo->Cpu + alloc->Desc.bo_offset,
            (SIZE_T)alloc->Desc.pitch * alloc->Desc.height);
        if (!NT_SUCCESS(q2q_scan_pool_commit(entry, GpuBoOwner, bo->Bo))) return FALSE;
        entry->WitnessOld = q2q_scan_witness((PUCHAR)entry->OldCpu + alloc->Desc.bo_offset, alloc->Desc.pitch,
            alloc->Desc.height, alloc->Desc.width * 4U);
        entry->WitnessNew = entry->WitnessOld;
        entry->AdoptQpc = KeQueryPerformanceCounter(NULL).QuadPart;
        bo->Cpu = entry->Va;
        bo->Mdl = entry->Mdl;
        q2q_cov_event("wddm74_cover_adopted_bo_pa", STATUS_SUCCESS, ((ULONGLONG)alloc->Desc.bo << 32) | entry->Pa);
        if (!q2q_scan_mdl_contiguous(bo->Mdl, need, &address)) return FALSE;
    }
    if (address + alloc->Desc.bo_offset < Q2qCovRow * alloc->Desc.pitch) return FALSE;
    *pa = address + alloc->Desc.bo_offset;
    return TRUE;
}

/* Copy thread. */
static VOID q2q_cov_scanout(VOID)
{
    Q2Q_WA_ALLOC *alloc;
    PUCHAR pixels;
    ULONG pa = 0, fence = 0, y;
    BOOLEAN direct = FALSE, known = FALSE;
    LONG generation;
    KeWaitForSingleObject(&Q2qEngineLock, Executive, KernelMode, FALSE, NULL);
    KeWaitForSingleObject(&Q2qDispScanLock, Executive, KernelMode, FALSE, NULL);
    alloc = Q2qCovScanCur;
    generation = Q2qCovGen;
    if (alloc && Q2qCovVisible) direct = q2q_cov_lookup(alloc, FALSE, &pa, &fence, &known);
    KeReleaseMutex(&Q2qDispScanLock, FALSE);
    KeReleaseMutex(&Q2qEngineLock, FALSE);
    if (!alloc) return;
    if (known) { if (fence) (void)q2q_msm_wait_seqno(fence, q2q_msm_after_ms(100)); }
    else q2q_msm_wait_idle();
    if (!direct && known && Q2qCovVisible) {
        KeWaitForSingleObject(&Q2qEngineLock, Executive, KernelMode, FALSE, NULL);
        KeWaitForSingleObject(&Q2qDispScanLock, Executive, KernelMode, FALSE, NULL);
        if (Q2qCovScanCur == alloc && Q2qCovGen == generation) direct = q2q_cov_lookup(alloc, TRUE, &pa, &fence, &known);
        KeReleaseMutex(&Q2qDispScanLock, FALSE);
        KeReleaseMutex(&Q2qEngineLock, FALSE);
    }
    KeWaitForSingleObject(&Q2qDispScanLock, Executive, KernelMode, FALSE, NULL);
    if (Q2qCovScanCur != alloc || Q2qCovGen != generation || !Q2qCovVisible) {
        KeReleaseMutex(&Q2qDispScanLock, FALSE);
        return;
    }
    if (direct && !q2q_scan_witness_check(alloc)) direct = FALSE;
    if (direct) {
        q2q_cov_point(pa, alloc->Desc.pitch);
        if (InterlockedIncrement(&Q2qCovDirect) <= 4)
            q2q_cov_event("wddm74_cover_direct_flip_pa_pitch", STATUS_SUCCESS, ((ULONGLONG)pa << 32) | alloc->Desc.pitch);
    } else if (q2q_cov_geometry(alloc) && (pixels = q2q_wa_pixels(alloc)) != NULL) {
        for (y = 0; y < Q2qCovHeight; ++y)
            RtlCopyMemory(Q2qCovStage + (SIZE_T)y * Q2qCovStagePitch, pixels + (SIZE_T)y * alloc->Desc.pitch,
                (SIZE_T)Q2qCovStagePitch);
        KeMemoryBarrier();
        q2q_cov_point(Q2qCovStagePa, Q2qCovStagePitch);
        if (InterlockedIncrement(&Q2qCovStaged) <= 4)
            q2q_cov_event("wddm74_cover_staged_flip", STATUS_SUCCESS, alloc->Desc.bo);
    } else {
        q2q_cov_event("wddm74_cover_flip_without_pixels", STATUS_UNSUCCESSFUL,
            ((ULONGLONG)alloc->Desc.width << 32) | alloc->Desc.height);
    }
    KeReleaseMutex(&Q2qDispScanLock, FALSE);
}

/* Copy thread, between two queue items. */
static VOID q2q_disp_thread_work(VOID)
{
    LONG seq;
    if (!Q2qDispOn) return;
    seq = Q2qDispScanSeq;
    if (seq != Q2qDispScanDone) {
        q2q_disp_scanout();
        InterlockedExchange(&Q2qDispScanDone, seq);
    }
    if (Q2qCovOn) { /* wddm74 */
        seq = Q2qCovScanSeq;
        if (seq != Q2qCovScanDone) {
            q2q_cov_scanout();
            InterlockedExchange(&Q2qCovScanDone, seq);
        }
    }
}

/* Copy thread, after a blt or a fill into dst. */
static VOID q2q_disp_present_rects(Q2Q_WA_ALLOC *dst, const RECT *rects, ULONG count)
{
    PUCHAR pixels;
    ULONG i;
    if (!Q2qDispOn || dst != Q2qDispScanCur || !Q2qDispFb || !Q2qDispVisible) return;
    if (Q2qScanActive) return; /* wddm69: the pipes fetch this primary itself */
    KeWaitForSingleObject(&Q2qDispScanLock, Executive, KernelMode, FALSE, NULL);
    if (dst == Q2qDispScanCur && (pixels = q2q_wa_pixels(dst)) != NULL && dst->Desc.pitch >= dst->Desc.width * 4) {
        for (i = 0; i < count; ++i)
            q2q_disp_copy_rect(pixels, dst->Desc.pitch, dst->Desc.width, dst->Desc.height, &rects[i]);
        InterlockedIncrement(&Q2qDispRectCopies);
    }
    KeReleaseMutex(&Q2qDispScanLock, FALSE);
}

/* DxgkDdiDestroyAllocation, before the allocation is freed. */
static VOID q2q_disp_alloc_destroyed(Q2Q_WA_ALLOC *alloc)
{
    BOOLEAN extWait = FALSE; /* h4 rev 3 */
    if (!Q2qWddmInitialised) return;
    KeWaitForSingleObject(&Q2qDispScanLock, Executive, KernelMode, FALSE, NULL);
    if (Q2qDispScanCur == alloc) {
        PUCHAR pixels;
        if (Q2qScanActive && Q2qDispFb && (pixels = q2q_wa_pixels(alloc)) != NULL && alloc->Desc.pitch >= alloc->Desc.width * 4) {
            q2q_scan_copy_plain(alloc, pixels); /* wddm70: its last frame, on this thread */
        }
        q2q_scan_restore();
        Q2qDispScanCur = NULL;
        InterlockedIncrement(&Q2qScanDestroyGen); /* wddm71 */
        q2q_disp_event(2, "wddm16_scanned_primary_destroyed", STATUS_SUCCESS, 0);
    }
    if (Q2qCovOn && Q2qCovScanCur == alloc) { /* wddm74: its last frame stays in the staging buffer */
        PUCHAR pixels = q2q_cov_geometry(alloc) ? q2q_wa_pixels(alloc) : NULL;
        ULONG y;
        if (pixels) {
            for (y = 0; y < Q2qCovHeight; ++y)
                RtlCopyMemory(Q2qCovStage + (SIZE_T)y * Q2qCovStagePitch, pixels + (SIZE_T)y * alloc->Desc.pitch,
                    (SIZE_T)Q2qCovStagePitch);
            KeMemoryBarrier();
            q2q_cov_point(Q2qCovStagePa, Q2qCovStagePitch);
        }
        Q2qCovScanCur = NULL;
        InterlockedIncrement(&Q2qCovGen);
    }
    if (Q2qExtScanCur == alloc) { /* h4; h4 rev 3: a copy of it stops at its next band */
        Q2qExtScanCur = NULL;
        InterlockedIncrement(&Q2qExtGen);
        q2q_ext_event("h4_ext_primary_destroyed", STATUS_SUCCESS, 0);
    }
    if (Q2qExtDirectAlloc == alloc) { /* h4 rev 3: DMA0 fetches this primary itself: LM4 back to its border, the frame waited out */
        Q2qExtDirectAlloc = NULL;
        if (Q2qExtMdpLive) {
            q2q_ext_unstage();
            extWait = TRUE;
        }
        q2q_extc_event("h4c_direct_primary_destroyed_unstaged", STATUS_SUCCESS, extWait);
    }
    KeReleaseMutex(&Q2qDispScanLock, FALSE);
    if (extWait) q2q_dpx_sleep_us(25000);
}

/* ---- start / stop ---- */

/* DxgkDdiStartDevice, after the adapter was offered to the port. Leaves 0 sources and 0
 * children when the firmware framebuffer cannot be taken over. */
static NTSTATUS q2q_disp_start(PULONG sources, PULONG children)
{
    NTSTATUS status;
    if (Q2qWddmDxgk.Size < FIELD_OFFSET(DXGKRNL_INTERFACE, DxgkCbAcquirePostDisplayOwnership) +
            sizeof(Q2qWddmDxgk.DxgkCbAcquirePostDisplayOwnership) || !Q2qWddmDxgk.DxgkCbAcquirePostDisplayOwnership ||
            !Q2qWddmDxgk.DxgkCbQueryVidPnInterface)
        return STATUS_REVISION_MISMATCH;
    RtlZeroMemory(&Q2qDispPost, sizeof(Q2qDispPost));
    status = Q2qWddmDxgk.DxgkCbAcquirePostDisplayOwnership(Q2qWddmDxgk.DeviceHandle, &Q2qDispPost);
    q2q_wddm_event("wddm16_acquire_post_width_height", status,
        ((ULONGLONG)Q2qDispPost.Width << 32) | Q2qDispPost.Height);
    q2q_wddm_event("wddm16_acquire_post_pitch_format", status,
        ((ULONGLONG)Q2qDispPost.Pitch << 32) | (ULONG)Q2qDispPost.ColorFormat);
    q2q_wddm_event("wddm16_acquire_post_physical_address", status, (ULONGLONG)Q2qDispPost.PhysicAddress.QuadPart);
    q2q_wddm_event("wddm16_acquire_post_target_acpi", status,
        ((ULONGLONG)Q2qDispPost.TargetId << 32) | Q2qDispPost.AcpiId);
    if (!NT_SUCCESS(status)) return status;
    if (!Q2qDispPost.Width || !Q2qDispPost.Height || !Q2qDispPost.PhysicAddress.QuadPart ||
            Q2qDispPost.Width > 8192 || Q2qDispPost.Height > 8192 || Q2qDispPost.Pitch < Q2qDispPost.Width * 4 ||
            (Q2qDispPost.ColorFormat != D3DDDIFMT_X8R8G8B8 && Q2qDispPost.ColorFormat != D3DDDIFMT_A8R8G8B8))
        return STATUS_GRAPHICS_INVALID_DISPLAY_ADAPTER;
    Q2qDispFbBytes = (SIZE_T)Q2qDispPost.Pitch * Q2qDispPost.Height;
    Q2qDispFb = MmMapIoSpaceEx(Q2qDispPost.PhysicAddress, Q2qDispFbBytes, PAGE_READWRITE | PAGE_WRITECOMBINE);
    if (!Q2qDispFb) return STATUS_INSUFFICIENT_RESOURCES;
    Q2qDispNextVsync = (LONG64)KeQueryInterruptTime() + Q2Q_DISP_PERIOD;
    Q2qCovNextVsync = Q2qDispNextVsync; /* wddm88 */
    Q2qDispTimer = ExAllocateTimer(q2q_disp_tick, NULL, EX_TIMER_HIGH_RESOLUTION);
    if (!Q2qDispTimer) {
        MmUnmapIoSpace(Q2qDispFb, Q2qDispFbBytes);
        Q2qDispFb = NULL;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    q2q_dsi_probe(); /* wddm56: q2q_wddm_dsi_probe.inc */
    q2q_cover_probe(); /* wddm65: q2q_wddm_cover_probe.inc (read-only) */
    q2q_scan_setup(); /* wddm69: direct scanout */
    if (q2q_cov_start()) InterlockedExchange(&Q2qCovOn, 1); /* wddm74: the cover as source/target 1 */
    if (Q2qCovOn) InterlockedOr(&Q2qPanelWantOff[1], 2); /* gate3: the cover has no path until a CommitVidPn gives it one (touch gate; panel power acts at the next reason change) */
    if (Q2qCovOn) { /* h4: the external DisplayPort child 2 (persistent Parameters\DpxChild, read once) */
        ULONG child = q2q_dpx_param(L"DpxChild");
        if (child == 1 || child == 2) {
            InterlockedExchange(&Q2qHpdOff[2], 1);
            InterlockedExchange(&Q2qExtOn, (LONG)child);
        }
        q2q_ext_event("h4_ext_child_gate", STATUS_SUCCESS, child);
    }
    q2q_dsi_cmd_trial(); /* wddm56: DCS reads only (q2q_wddm_dsi_cmd.inc) */
    q2q_br_init(); /* wddm58: brightness interface (q2q_wddm_brightness.inc) */
    q2q_dcvs_start(); /* wddm75: GPU DCVS governor (q2q_wddm_dcvs.inc) */
    q2q_cpuperf_start(); /* wddm77: CPU clusters at the top EPSS level (q2q_wddm_cpuperf.inc) */
    InterlockedExchange(&Q2qDispOn, 1);
    InterlockedExchange(&Q2qDispSlow, 0); /* h4r6it: the start always arms 0.5 ms */
    Q2qDispIdleTicks = 0;
    ExSetTimer(Q2qDispTimer, -5000LL, 5000LL, NULL); /* wddm88: 0.5 ms */
    if (Q2qExtOn == 2) q2q_ext_start(); /* h4b */
    *sources = Q2qExtOn ? 3 : Q2qCovOn ? 2 : 1; /* h4 */
    *children = Q2qExtOn ? 3 : Q2qCovOn ? 2 : 1;
    return STATUS_SUCCESS;
}

/* PASSIVE_LEVEL. The framebuffer stays mapped for DxgkDdiSystemDisplayWrite. */
static VOID q2q_disp_stop(VOID)
{
    q2q_dcvs_stop(); /* wddm75 */
    q2q_cpuperf_stop(); /* wddm77 */
    if (!InterlockedExchange(&Q2qDispOn, 0)) return;
    if (Q2qDispTimer) {
        EXT_DELETE_PARAMETERS parameters;
        ExInitializeDeleteTimerParameters(&parameters);
        ExDeleteTimer(Q2qDispTimer, TRUE, TRUE, &parameters);
        Q2qDispTimer = NULL;
    }
    KeFlushQueuedDpcs();
    if (Q2qExtThreadAlive) { /* h4 rev 3: q2q_ext_thread takes the link and the MDP down (at most 3 s) */
        LARGE_INTEGER extWait;
        extWait.QuadPart = -30000000LL;
        KeSetEvent(&Q2qExtKick, IO_NO_INCREMENT, FALSE);
        (VOID)KeWaitForSingleObject(&Q2qExtExited, Executive, KernelMode, FALSE, &extWait);
    }
    KeWaitForSingleObject(&Q2qDispScanLock, Executive, KernelMode, FALSE, NULL);
    if (Q2qScanActive && Q2qDispScanCur) {
        PUCHAR pixels = q2q_wa_pixels(Q2qDispScanCur);
        if (pixels && Q2qDispFb && Q2qDispScanCur->Desc.pitch >= Q2qDispScanCur->Desc.width * 4) {
            q2q_scan_copy_plain(Q2qDispScanCur, pixels); /* wddm70: on this thread */
        }
    }
    q2q_scan_restore();
    Q2qDispScanCur = NULL;
    InterlockedIncrement(&Q2qScanDestroyGen); /* wddm71 */
    if (Q2qCovOn) { /* wddm74: the cover pipes back on the framebuffer rows */
        q2q_cov_restore();
        Q2qCovScanCur = NULL;
        InterlockedIncrement(&Q2qCovGen);
    }
    Q2qExtScanCur = NULL; /* h4 */
    InterlockedIncrement(&Q2qExtGen); /* h4 rev 3 */
    InterlockedExchange(&Q2qExtPath, 0);
    KeReleaseMutex(&Q2qDispScanLock, FALSE);
}

/* ---- children / EDID ---- */

static NTSTATUS q2q_disp_child_relations(PDXGK_CHILD_DESCRIPTOR relations, ULONG bytes)
{
    q2q_disp_event(3, "wddm16_query_child_relations", STATUS_SUCCESS, bytes);
    if (!Q2qDispOn) return STATUS_NOT_SUPPORTED;
    if (!relations || bytes < (Q2qExtOn ? 4U : Q2qCovOn ? 3U : 2U) * sizeof(*relations)) return STATUS_BUFFER_TOO_SMALL; /* h4 */
    RtlZeroMemory(relations, (Q2qExtOn ? 3U : Q2qCovOn ? 2U : 1U) * sizeof(*relations));
    if (Q2qExtOn) { /* h4: the external DisplayPort monitor (USB-C DP alt mode) */
        relations[2].ChildDeviceType = TypeVideoOutput;
        relations[2].ChildCapabilities.HpdAwareness = HpdAwarenessInterruptible;
        relations[2].ChildCapabilities.Type.VideoOutput.InterfaceTechnology = D3DKMDT_VOT_DISPLAYPORT_EXTERNAL;
        relations[2].ChildCapabilities.Type.VideoOutput.MonitorOrientationAwareness = D3DKMDT_MOA_NONE;
        relations[2].ChildCapabilities.Type.VideoOutput.SupportsSdtvModes = FALSE;
        relations[2].AcpiUid = 2;
        relations[2].ChildUid = 2;
    }
    if (Q2qCovOn) { /* wddm74: the cover panel */
        relations[1].ChildDeviceType = TypeVideoOutput;
        relations[1].ChildCapabilities.HpdAwareness = HpdAwarenessInterruptible; /* wddm131 */
        relations[1].ChildCapabilities.Type.VideoOutput.InterfaceTechnology = D3DKMDT_VOT_INTERNAL;
        relations[1].ChildCapabilities.Type.VideoOutput.MonitorOrientationAwareness = D3DKMDT_MOA_NONE;
        relations[1].ChildCapabilities.Type.VideoOutput.SupportsSdtvModes = FALSE;
        relations[1].AcpiUid = 1;
        relations[1].ChildUid = 1;
    }
    relations[0].ChildDeviceType = TypeVideoOutput;
    relations[0].ChildCapabilities.HpdAwareness = HpdAwarenessInterruptible; /* wddm131 */
    relations[0].ChildCapabilities.Type.VideoOutput.InterfaceTechnology = D3DKMDT_VOT_INTERNAL;
    relations[0].ChildCapabilities.Type.VideoOutput.MonitorOrientationAwareness = D3DKMDT_MOA_NONE;
    relations[0].ChildCapabilities.Type.VideoOutput.SupportsSdtvModes = FALSE;
    relations[0].AcpiUid = 0;
    relations[0].ChildUid = 0;
    return STATUS_SUCCESS;
}

/* wddm131: Q2qHpdOff (child reported disconnected) is declared above (h4: 3 children) */
static NTSTATUS q2q_disp_child_status(PDXGK_CHILD_STATUS status)
{
    if (!Q2qDispOn || !status) return STATUS_NOT_SUPPORTED;
    q2q_disp_event(4, "wddm16_query_child_status", STATUS_SUCCESS, (ULONG)status->Type);
    switch (status->Type) {
    case StatusConnection:
        status->HotPlug.Connected = (status->ChildUid <= 2 && Q2qHpdOff[status->ChildUid]) ? FALSE : TRUE; /* wddm131; h4: child 2 */
        if (status->ChildUid == 2 && Q2qExtOn && InterlockedIncrement(&Q2qExtChildRows) <= 16) /* h4 rev 4 */
            q2q_wddm_event("h4_ext_query_child_status_connected", STATUS_SUCCESS, status->HotPlug.Connected ? 1U : 0U);
        return STATUS_SUCCESS;
    case StatusRotation:
        status->Rotation.Angle = 0;
        return STATUS_SUCCESS;
    default:
        return STATUS_NOT_SUPPORTED;
    }
}

/* EDID 1.4 with the one mode of the firmware framebuffer: a DSI panel has no DDC. */
static VOID q2q_disp_edid(UCHAR *e, ULONG child)
{
    static const UCHAR header[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
    static const UCHAR chroma[10] = { 0xEE, 0x91, 0xA3, 0x54, 0x4C, 0x99, 0x26, 0x0F, 0x50, 0x54 };
    static const char name[13] = { 'q','2','q',' ','P','a','n','e','l','\n',' ',' ',' ' };
    static const char coverName[13] = { 'q','2','q',' ','C','o','v','e','r','\n',' ',' ',' ' }; /* wddm74 */
    const ULONG hActive = q2q_disp_w(child), hFp = 64, hSync = 32, hBp = Q2Q_DISP_HBLANK - 96;
    const ULONG vActive = q2q_disp_h(child), vFp = 16, vSync = 2, vBp = Q2Q_DISP_VBLANK - 18;
    const ULONG hBlank = Q2Q_DISP_HBLANK, vBlank = Q2Q_DISP_VBLANK;
    const ULONG clk10k = (hActive + hBlank) * (vActive + vBlank) * Q2Q_DISP_REFRESH / 10000;
    /* 7.6 inch diagonal with the aspect of the mode */
    /* wddm83: the cover panel S6E3FAB is 54 x 148 mm (qcom,mdss-pan-physical-*-dimension of the DT) */
    const ULONG wMm = child == 1 ? 54 : hActive >= vActive ? 150 : 120;
    const ULONG hMm = child == 1 ? 148 : hActive >= vActive ? 120 : 150;
    UCHAR *d;
    ULONG i, sum = 0;
    UNREFERENCED_PARAMETER(hBp);
    UNREFERENCED_PARAMETER(vBp);
    RtlZeroMemory(e, 128);
    RtlCopyMemory(e, header, sizeof(header));
    e[8] = 0x45; e[9] = 0x51;                       /* "QJQ" */
    e[10] = child == 1 ? 0x61 : 0x60; e[11] = 0x06; /* wddm83: the cover's own product code (0x0661) */
    e[16] = 1; e[17] = 2026 - 1990;
    e[18] = 1; e[19] = 4;
    e[20] = 0xA0;
    e[21] = (UCHAR)((wMm + 5) / 10);
    e[22] = (UCHAR)((hMm + 5) / 10);
    e[23] = 0x78;
    e[24] = 0x02;
    RtlCopyMemory(&e[25], chroma, sizeof(chroma));
    for (i = 38; i < 54; ++i) e[i] = 0x01;
    d = &e[54];
    d[0] = (UCHAR)(clk10k & 0xFF);
    d[1] = (UCHAR)(clk10k >> 8);
    d[2] = (UCHAR)(hActive & 0xFF);
    d[3] = (UCHAR)(hBlank & 0xFF);
    d[4] = (UCHAR)(((hActive >> 8) << 4) | (hBlank >> 8));
    d[5] = (UCHAR)(vActive & 0xFF);
    d[6] = (UCHAR)(vBlank & 0xFF);
    d[7] = (UCHAR)(((vActive >> 8) << 4) | (vBlank >> 8));
    d[8] = (UCHAR)(hFp & 0xFF);
    d[9] = (UCHAR)(hSync & 0xFF);
    d[10] = (UCHAR)(((vFp & 0xF) << 4) | (vSync & 0xF));
    d[11] = (UCHAR)(((hFp >> 8) << 6) | ((hSync >> 8) << 4) | ((vFp >> 4) << 2) | (vSync >> 4));
    d[12] = (UCHAR)(wMm & 0xFF);
    d[13] = (UCHAR)(hMm & 0xFF);
    d[14] = (UCHAR)(((wMm >> 8) << 4) | (hMm >> 8));
    d[17] = 0x1E;
    d = &e[72];
    d[3] = 0xFC;
    RtlCopyMemory(&d[5], child == 1 ? coverName : name, sizeof(name));
    e[90 + 3] = 0x10;
    e[108 + 3] = 0x10;
    for (i = 0; i < 127; ++i) sum += e[i];
    e[127] = (UCHAR)(256 - (sum & 0xFF));
}

static NTSTATUS q2q_disp_device_descriptor(ULONG child, PDXGK_DEVICE_DESCRIPTOR descriptor)
{
    UCHAR edid[128];
    ULONG count;
    if (!Q2qDispOn || !descriptor) return STATUS_NOT_SUPPORTED;
    if (child == 2 && Q2qExtOn) { /* h4: the sink's own EDID block 0, only while child 2 is connected */
        if (Q2qHpdOff[2] || !Q2qExtEdidOk || descriptor->DescriptorOffset >= sizeof(Q2qExtEdid)) return STATUS_MONITOR_NO_MORE_DESCRIPTOR_DATA;
        count = sizeof(Q2qExtEdid) - descriptor->DescriptorOffset;
        if (count > descriptor->DescriptorLength) count = descriptor->DescriptorLength;
        RtlCopyMemory(descriptor->DescriptorBuffer, Q2qExtEdid + descriptor->DescriptorOffset, count);
        q2q_ext_event("h4_ext_descriptor_offset_count", STATUS_SUCCESS, ((ULONGLONG)descriptor->DescriptorOffset << 32) | count);
        return STATUS_SUCCESS;
    }
    if ((child != 0 && !(child == 1 && Q2qCovOn)) || descriptor->DescriptorOffset >= sizeof(edid))
        return STATUS_MONITOR_NO_MORE_DESCRIPTOR_DATA;
    q2q_disp_edid(edid, child);
    count = sizeof(edid) - descriptor->DescriptorOffset;
    if (count > descriptor->DescriptorLength) count = descriptor->DescriptorLength;
    RtlCopyMemory(descriptor->DescriptorBuffer, edid + descriptor->DescriptorOffset, count);
    q2q_disp_event(5, "wddm16_query_device_descriptor", STATUS_SUCCESS,
        ((ULONGLONG)descriptor->DescriptorOffset << 32) | count);
    return STATUS_SUCCESS;
}

/* ---- VidPN ---- */

static VOID q2q_disp_signal(D3DKMDT_VIDEO_SIGNAL_INFO *signal, ULONG refresh, ULONG target)
{
    ULONG htotal = q2q_disp_w(target) + Q2Q_DISP_HBLANK, vtotal = q2q_disp_h(target) + Q2Q_DISP_VBLANK;
    signal->VideoStandard = D3DKMDT_VSS_OTHER;
    signal->TotalSize.cx = htotal;
    signal->TotalSize.cy = vtotal;
    signal->ActiveSize.cx = q2q_disp_w(target);
    signal->ActiveSize.cy = q2q_disp_h(target);
    signal->VSyncFreq.Numerator = refresh;
    signal->VSyncFreq.Denominator = 1;
    signal->HSyncFreq.Numerator = vtotal * refresh;
    signal->HSyncFreq.Denominator = 1;
    signal->PixelRate = (SIZE_T)htotal * vtotal * refresh;
    signal->ScanLineOrdering = D3DDDI_VSSLO_PROGRESSIVE;
}

static NTSTATUS q2q_disp_add_source_mode(const DXGK_VIDPNSOURCEMODESET_INTERFACE *interface,
    D3DKMDT_HVIDPNSOURCEMODESET set, ULONG source)
{
    /* wddm87: X8R8G8B8 (bring-up) and A8R8G8B8 (the only format of the KMDOD reference; GDI's mode list);
     * wddm119: + A8B8G8R8 = DXGI R8G8B8A8_UNORM, whose mode list was empty (Unity Screen.resolutions -> 1x1) */
    static const D3DDDIFORMAT formats[3] = { D3DDDIFMT_X8R8G8B8, D3DDDIFMT_A8R8G8B8, D3DDDIFMT_A8B8G8R8 };
    /* wddm122: centered smaller sizes for the inner panel (CPU copy with an offset, q2q_disp_copy_rect) */
    static const USHORT listed[11][2] = { { 0, 0 }, { 1920, 1080 }, { 1600, 900 }, { 1366, 768 }, { 1280, 720 },
        { 1680, 1050 }, { 1440, 900 }, { 1280, 800 }, { 1600, 1200 }, { 1280, 1024 }, { 1024, 768 } };
    ULONG i, s;
    for (s = 0; s < 11; ++s)
    for (i = 0; i < 3; ++i) {
        D3DKMDT_VIDPN_SOURCE_MODE *mode = NULL;
        ULONG w = s ? listed[s][0] : q2q_disp_w(source), h = s ? listed[s][1] : q2q_disp_h(source);
        NTSTATUS status;
        if (s && (source != 0 || w >= q2q_disp_w(source) || h >= q2q_disp_h(source))) break;
        status = interface->pfnCreateNewModeInfo(set, &mode);
        if (!NT_SUCCESS(status)) return status;
        mode->Type = D3DKMDT_RMT_GRAPHICS;
        mode->Format.Graphics.PrimSurfSize.cx = w;
        mode->Format.Graphics.PrimSurfSize.cy = h;
        mode->Format.Graphics.VisibleRegionSize = mode->Format.Graphics.PrimSurfSize;
        mode->Format.Graphics.Stride = w * 4;
        mode->Format.Graphics.PixelFormat = formats[i];
        mode->Format.Graphics.ColorBasis = D3DKMDT_CB_SCRGB;
        mode->Format.Graphics.PixelValueAccessMode = D3DKMDT_PVAM_DIRECT;
        status = interface->pfnAddMode(set, mode);
        if (!NT_SUCCESS(status)) {
            interface->pfnReleaseModeInfo(set, mode);
            if (status != STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET) return status;
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS q2q_disp_add_target_mode(const DXGK_VIDPNTARGETMODESET_INTERFACE *interface,
    D3DKMDT_HVIDPNTARGETMODESET set, ULONG target)
{
    static const ULONG rates[2] = { Q2Q_DISP_REFRESH, Q2Q_DISP_REFRESH_ALT }; /* wddm64 */
    ULONG i;
    for (i = 0; i < ((target & 0x100U) ? 1U : 2U); ++i) { /* h4 rev 5: 0x100 = clone to the external, target 0 at 60 Hz only */
        D3DKMDT_VIDPN_TARGET_MODE *mode = NULL;
        NTSTATUS status = interface->pfnCreateNewModeInfo(set, &mode);
        if (!NT_SUCCESS(status)) return status;
        q2q_disp_signal(&mode->VideoSignalInfo, (target & 0x100U) ? 60U : rates[i], target & 0xffU);
        mode->Preference = i ? D3DKMDT_MP_NOTPREFERRED : D3DKMDT_MP_PREFERRED;
        status = interface->pfnAddMode(set, mode);
        if (!NT_SUCCESS(status)) {
            interface->pfnReleaseModeInfo(set, mode);
            if (status != STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET) return status;
        }
    }
    return STATUS_SUCCESS;
}

/* ---- h4: source / target 2 modes. 0 = 1920x1080@60 (the sink's EDID DTD, 148.5 MHz, 2200 x 1125), 1 = 640x480@60 (25.2 MHz, 800 x 525) ---- */
static VOID q2q_ext_signal(D3DKMDT_VIDEO_SIGNAL_INFO *signal, ULONG i)
{
    ULONG ht = i ? 800U : 2200U, vt = i ? 525U : 1125U, rate = i ? 25200000U : 148500000U;
    signal->VideoStandard = D3DKMDT_VSS_OTHER;
    signal->TotalSize.cx = ht;
    signal->TotalSize.cy = vt;
    signal->ActiveSize.cx = Q2qExtModes[i][0];
    signal->ActiveSize.cy = Q2qExtModes[i][1];
    signal->VSyncFreq.Numerator = 60;           /* h4 rev 2: exactly 60/1, the rate DescribeAllocation gives a source 2 primary */
    signal->VSyncFreq.Denominator = 1;
    signal->HSyncFreq.Numerator = vt * 60U;
    signal->HSyncFreq.Denominator = 1;
    signal->PixelRate = rate;
    signal->ScanLineOrdering = D3DDDI_VSSLO_PROGRESSIVE;
}

/* The size pinned on the other side of path 2 in this VidPN (0 x 0 = none), so that source and target sizes match (identity only). */
static VOID q2q_ext_pinned(const DXGK_VIDPN_INTERFACE *vidpn, D3DKMDT_HVIDPN h, BOOLEAN target, ULONG source, ULONG *w, ULONG *hh) /* h4 rev 5: source id */
{
    *w = *hh = 0;
    if (target) {
        D3DKMDT_HVIDPNTARGETMODESET set = 0;
        const DXGK_VIDPNTARGETMODESET_INTERFACE *i = NULL;
        const D3DKMDT_VIDPN_TARGET_MODE *m = NULL;
        if (!NT_SUCCESS(vidpn->pfnAcquireTargetModeSet(h, 2, &set, &i))) return;
        if (NT_SUCCESS(i->pfnAcquirePinnedModeInfo(set, &m)) && m) {
            *w = (ULONG)m->VideoSignalInfo.ActiveSize.cx; *hh = (ULONG)m->VideoSignalInfo.ActiveSize.cy;
            i->pfnReleaseModeInfo(set, m);
        }
        vidpn->pfnReleaseTargetModeSet(h, set);
    } else {
        D3DKMDT_HVIDPNSOURCEMODESET set = 0;
        const DXGK_VIDPNSOURCEMODESET_INTERFACE *i = NULL;
        const D3DKMDT_VIDPN_SOURCE_MODE *m = NULL;
        if (!NT_SUCCESS(vidpn->pfnAcquireSourceModeSet(h, source, &set, &i))) return;
        if (NT_SUCCESS(i->pfnAcquirePinnedModeInfo(set, &m)) && m) {
            *w = (ULONG)m->Format.Graphics.PrimSurfSize.cx; *hh = (ULONG)m->Format.Graphics.PrimSurfSize.cy;
            i->pfnReleaseModeInfo(set, m);
        }
        vidpn->pfnReleaseSourceModeSet(h, set);
    }
}

static NTSTATUS q2q_ext_add_source_modes(const DXGK_VIDPN_INTERFACE *vidpn, D3DKMDT_HVIDPN h,
    const DXGK_VIDPNSOURCEMODESET_INTERFACE *interface, D3DKMDT_HVIDPNSOURCEMODESET set)
{
    static const D3DDDIFORMAT formats[3] = { D3DDDIFMT_X8R8G8B8, D3DDDIFMT_A8R8G8B8, D3DDDIFMT_A8B8G8R8 };
    ULONG i, f, pw, ph;
    q2q_ext_pinned(vidpn, h, TRUE, 2, &pw, &ph);
    for (i = 0; i < 2; ++i) {
        if (pw && (pw != Q2qExtModes[i][0] || ph != Q2qExtModes[i][1])) continue;
        for (f = 0; f < 3; ++f) {
            D3DKMDT_VIDPN_SOURCE_MODE *mode = NULL;
            NTSTATUS status = interface->pfnCreateNewModeInfo(set, &mode);
            if (!NT_SUCCESS(status)) return status;
            mode->Type = D3DKMDT_RMT_GRAPHICS;
            mode->Format.Graphics.PrimSurfSize.cx = Q2qExtModes[i][0];
            mode->Format.Graphics.PrimSurfSize.cy = Q2qExtModes[i][1];
            mode->Format.Graphics.VisibleRegionSize = mode->Format.Graphics.PrimSurfSize;
            mode->Format.Graphics.Stride = Q2qExtModes[i][0] * 4U;
            mode->Format.Graphics.PixelFormat = formats[f];
            mode->Format.Graphics.ColorBasis = D3DKMDT_CB_SCRGB;
            mode->Format.Graphics.PixelValueAccessMode = D3DKMDT_PVAM_DIRECT;
            status = interface->pfnAddMode(set, mode);
            if (!NT_SUCCESS(status)) {
                interface->pfnReleaseModeInfo(set, mode);
                if (status != STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET) return status;
            }
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS q2q_ext_add_target_modes(const DXGK_VIDPN_INTERFACE *vidpn, D3DKMDT_HVIDPN h,
    const DXGK_VIDPNTARGETMODESET_INTERFACE *interface, D3DKMDT_HVIDPNTARGETMODESET set, ULONG source) /* h4 rev 5: the path's source */
{
    ULONG i, pw, ph;
    q2q_ext_pinned(vidpn, h, FALSE, source, &pw, &ph);
    for (i = 0; i < 2; ++i) {
        D3DKMDT_VIDPN_TARGET_MODE *mode = NULL;
        NTSTATUS status;
        if (pw && (pw != Q2qExtModes[i][0] || ph != Q2qExtModes[i][1])) continue;
        status = interface->pfnCreateNewModeInfo(set, &mode);
        if (!NT_SUCCESS(status)) return status;
        q2q_ext_signal(&mode->VideoSignalInfo, i);
        mode->Preference = i ? D3DKMDT_MP_NOTPREFERRED : D3DKMDT_MP_PREFERRED;
        status = interface->pfnAddMode(set, mode);
        if (!NT_SUCCESS(status)) {
            interface->pfnReleaseModeInfo(set, mode);
            if (status != STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET) return status;
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY q2q_disp_recommend_monitor_modes(IN_CONST_HANDLE adapter,
    IN_CONST_PDXGKARG_RECOMMENDMONITORMODES_CONST arguments)
{
    static const ULONG rates[2] = { Q2Q_DISP_REFRESH, Q2Q_DISP_REFRESH_ALT }; /* wddm64 */
    D3DKMDT_MONITOR_SOURCE_MODE *mode = NULL;
    NTSTATUS status = STATUS_SUCCESS;
    ULONG i;
    UNREFERENCED_PARAMETER(adapter);
    for (i = 0; i < 2 && NT_SUCCESS(status); ++i) {
    mode = NULL;
    status = arguments->pMonitorSourceModeSetInterface->pfnCreateNewModeInfo(arguments->hMonitorSourceModeSet, &mode);
    if (NT_SUCCESS(status)) {
        if (arguments->VideoPresentTargetId == 2 && Q2qExtOn) q2q_ext_signal(&mode->VideoSignalInfo, i); /* h4: both modes at 60 Hz */
        else q2q_disp_signal(&mode->VideoSignalInfo, rates[i], arguments->VideoPresentTargetId);
        mode->Origin = D3DKMDT_MCO_DRIVER;
        mode->Preference = i ? D3DKMDT_MP_NOTPREFERRED : D3DKMDT_MP_PREFERRED;
        mode->ColorBasis = D3DKMDT_CB_SRGB;
        mode->ColorCoeffDynamicRanges.FirstChannel = 8;
        mode->ColorCoeffDynamicRanges.SecondChannel = 8;
        mode->ColorCoeffDynamicRanges.ThirdChannel = 8;
        mode->ColorCoeffDynamicRanges.FourthChannel = 8;
        status = arguments->pMonitorSourceModeSetInterface->pfnAddMode(arguments->hMonitorSourceModeSet, mode);
        if (!NT_SUCCESS(status)) {
            arguments->pMonitorSourceModeSetInterface->pfnReleaseModeInfo(arguments->hMonitorSourceModeSet, mode);
            if (status == STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET) status = STATUS_SUCCESS;
        }
    }
    }
    q2q_disp_event(6, "wddm16_recommend_monitor_modes", status, arguments->VideoPresentTargetId);
    if (arguments->VideoPresentTargetId == 2 && Q2qExtOn && InterlockedIncrement(&Q2qExtMonModeRows) <= 16) /* h4 rev 4 */
        q2q_wddm_event("h4_ext_recommend_monitor_modes_added", status, i);
    return status;
}

static NTSTATUS APIENTRY q2q_disp_enum_cofunc_modality(IN_CONST_HANDLE adapter,
    IN_CONST_PDXGKARG_ENUMVIDPNCOFUNCMODALITY_CONST arguments)
{
    const DXGK_VIDPN_INTERFACE *vidpn = NULL;
    const DXGK_VIDPNTOPOLOGY_INTERFACE *topologyInterface = NULL;
    D3DKMDT_HVIDPNTOPOLOGY topology = 0;
    const D3DKMDT_VIDPN_PRESENT_PATH *path = NULL, *next = NULL;
    NTSTATUS status;
    ULONGLONG plist = 0; /* h4 rev 3: byte n = source << 4 | target of path n */
    ULONG npaths = 0, step = 0, curPath = 0xffU; /* h4 rev 4: the step that failed and its path */
    BOOLEAN clone = FALSE; /* h4 rev 5: the topology holds 0->2 */
    BOOLEAN etrace = FALSE, et2 = FALSE; /* h4 rev 6 */
    ULONG en = 0;
    ULONGLONG elist = 0;
    UNREFERENCED_PARAMETER(adapter);
    status = Q2qWddmDxgk.DxgkCbQueryVidPnInterface(arguments->hConstrainingVidPn, DXGK_VIDPN_INTERFACE_VERSION_V1, &vidpn);
    if (NT_SUCCESS(status)) status = vidpn->pfnGetTopology(arguments->hConstrainingVidPn, &topology, &topologyInterface);
    if (NT_SUCCESS(status) && Q2qExtOn == 2) clone = q2q_ext_topology_clone(topologyInterface, topology); /* h4 rev 5 */
    if (NT_SUCCESS(status) && Q2qExtOn == 2) { /* h4 rev 6: entry of every call whose topology includes target 2 */
        elist = q2q_ext_topology_list(topologyInterface, topology, &en, &et2);
        if (et2 && InterlockedIncrement(&Q2qExtCofTrace) <= 64) {
            ULONG pid = arguments->EnumPivotType == D3DKMDT_EPT_VIDPNSOURCE ? arguments->EnumPivot.VidPnSourceId :
                arguments->EnumPivotType == D3DKMDT_EPT_VIDPNTARGET ? arguments->EnumPivot.VidPnTargetId :
                (arguments->EnumPivotType == D3DKMDT_EPT_SCALING || arguments->EnumPivotType == D3DKMDT_EPT_ROTATION) ?
                ((arguments->EnumPivot.VidPnSourceId & 0xffffU) << 16) | (arguments->EnumPivot.VidPnTargetId & 0xffffU) : 0xffffffffU;
            etrace = TRUE;
            q2q_wddm_event("h4_ext_cofunc_enter_pivot_n_paths", (NTSTATUS)pid, ((ULONGLONG)((ULONG)arguments->EnumPivotType & 0xfU) << 60) |
                ((ULONGLONG)(en & 0xfU) << 56) | (elist & 0xffffffffffffffULL));
        }
    }
    if (NT_SUCCESS(status)) {
        status = topologyInterface->pfnAcquireFirstPathInfo(topology, &path);
        if (status == STATUS_GRAPHICS_DATASET_IS_EMPTY) {
            path = NULL;
            status = STATUS_SUCCESS;
        }
    }
    while (NT_SUCCESS(status) && path) {
        D3DKMDT_HVIDPNSOURCEMODESET sourceSet = 0;
        D3DKMDT_HVIDPNTARGETMODESET targetSet = 0;
        const DXGK_VIDPNSOURCEMODESET_INTERFACE *sourceInterface = NULL;
        const DXGK_VIDPNTARGETMODESET_INTERFACE *targetInterface = NULL;
        const D3DKMDT_VIDPN_SOURCE_MODE *sourcePinned = NULL;
        const D3DKMDT_VIDPN_TARGET_MODE *targetPinned = NULL;
        D3DKMDT_VIDPN_PRESENT_PATH local;
        BOOLEAN modified = FALSE;
        if (npaths < 7) plist |= (ULONGLONG)(((path->VidPnSourceId & 0xfU) << 4) | (path->VidPnTargetId & 0xfU)) << (8 * npaths); /* h4 rev 3 */
        ++npaths;
        curPath = ((path->VidPnSourceId & 0xfU) << 4) | (path->VidPnTargetId & 0xfU); /* h4 rev 4 */
        if (!(arguments->EnumPivotType == D3DKMDT_EPT_VIDPNSOURCE &&
              arguments->EnumPivot.VidPnSourceId == path->VidPnSourceId)) {
            step = 1; /* h4 rev 4 */
            status = vidpn->pfnAcquireSourceModeSet(arguments->hConstrainingVidPn, path->VidPnSourceId,
                &sourceSet, &sourceInterface);
            if (!NT_SUCCESS(status)) break;
            step = 2; /* h4 rev 4 */
            status = sourceInterface->pfnAcquirePinnedModeInfo(sourceSet, &sourcePinned);
            if (NT_SUCCESS(status) && !sourcePinned) {
                vidpn->pfnReleaseSourceModeSet(arguments->hConstrainingVidPn, sourceSet);
                sourceSet = 0;
                step = 3; /* h4 rev 4 */
                status = vidpn->pfnCreateNewSourceModeSet(arguments->hConstrainingVidPn, path->VidPnSourceId,
                    &sourceSet, &sourceInterface);
                if (NT_SUCCESS(status)) step = 4; /* h4 rev 4 */
                if (NT_SUCCESS(status)) status = (path->VidPnSourceId == 2 || (path->VidPnSourceId == 0 && clone)) && Q2qExtOn ? /* h4; h4 rev 5: clone */
                    q2q_ext_add_source_modes(vidpn, arguments->hConstrainingVidPn, sourceInterface, sourceSet) :
                    q2q_disp_add_source_mode(sourceInterface, sourceSet, path->VidPnSourceId);
                if (NT_SUCCESS(status)) {
                    step = 5; /* h4 rev 4 */
                    status = vidpn->pfnAssignSourceModeSet(arguments->hConstrainingVidPn, path->VidPnSourceId, sourceSet);
                    if (NT_SUCCESS(status)) sourceSet = 0;
                }
            } else if (sourcePinned) sourceInterface->pfnReleaseModeInfo(sourceSet, sourcePinned);
            if (sourceSet) vidpn->pfnReleaseSourceModeSet(arguments->hConstrainingVidPn, sourceSet);
            if (!NT_SUCCESS(status)) break;
        }
        if (!(arguments->EnumPivotType == D3DKMDT_EPT_VIDPNTARGET &&
              arguments->EnumPivot.VidPnTargetId == path->VidPnTargetId)) {
            step = 6; /* h4 rev 4 */
            status = vidpn->pfnAcquireTargetModeSet(arguments->hConstrainingVidPn, path->VidPnTargetId,
                &targetSet, &targetInterface);
            if (!NT_SUCCESS(status)) break;
            step = 7; /* h4 rev 4 */
            status = targetInterface->pfnAcquirePinnedModeInfo(targetSet, &targetPinned);
            if (NT_SUCCESS(status) && !targetPinned) {
                vidpn->pfnReleaseTargetModeSet(arguments->hConstrainingVidPn, targetSet);
                targetSet = 0;
                step = 8; /* h4 rev 4 */
                status = vidpn->pfnCreateNewTargetModeSet(arguments->hConstrainingVidPn, path->VidPnTargetId,
                    &targetSet, &targetInterface);
                if (NT_SUCCESS(status)) step = 9; /* h4 rev 4 */
                if (NT_SUCCESS(status)) status = path->VidPnTargetId == 2 && Q2qExtOn ? /* h4 */
                    q2q_ext_add_target_modes(vidpn, arguments->hConstrainingVidPn, targetInterface, targetSet, path->VidPnSourceId) :
                    q2q_disp_add_target_mode(targetInterface, targetSet, path->VidPnTargetId | (clone && path->VidPnTargetId == 0 ? 0x100U : 0U)); /* h4 rev 5 */
                if (NT_SUCCESS(status)) {
                    step = 10; /* h4 rev 4 */
                    status = vidpn->pfnAssignTargetModeSet(arguments->hConstrainingVidPn, path->VidPnTargetId, targetSet);
                    if (NT_SUCCESS(status)) targetSet = 0;
                }
            } else if (targetPinned) targetInterface->pfnReleaseModeInfo(targetSet, targetPinned);
            if (targetSet) vidpn->pfnReleaseTargetModeSet(arguments->hConstrainingVidPn, targetSet);
            if (!NT_SUCCESS(status)) break;
        }
        local = *path;
        if (!(arguments->EnumPivotType == D3DKMDT_EPT_SCALING &&
              arguments->EnumPivot.VidPnSourceId == path->VidPnSourceId &&
              arguments->EnumPivot.VidPnTargetId == path->VidPnTargetId) &&
                path->ContentTransformation.Scaling == D3DKMDT_VPPS_UNPINNED) {
            RtlZeroMemory(&local.ContentTransformation.ScalingSupport, sizeof(local.ContentTransformation.ScalingSupport));
            local.ContentTransformation.ScalingSupport.Identity = 1;
            if (path->VidPnSourceId == 0 && path->VidPnTargetId == 0) local.ContentTransformation.ScalingSupport.Centered = 1; /* wddm122; h4 rev 5: not 0->2 */
            modified = TRUE;
        }
        if (!(arguments->EnumPivotType == D3DKMDT_EPT_ROTATION &&
              arguments->EnumPivot.VidPnSourceId == path->VidPnSourceId &&
              arguments->EnumPivot.VidPnTargetId == path->VidPnTargetId) &&
                path->ContentTransformation.Rotation == D3DKMDT_VPPR_UNPINNED) {
            RtlZeroMemory(&local.ContentTransformation.RotationSupport, sizeof(local.ContentTransformation.RotationSupport));
            local.ContentTransformation.RotationSupport.Identity = 1;
            local.ContentTransformation.RotationSupport.Offset0 = 1;
            modified = TRUE;
        }
        if (modified) {
            step = 11; /* h4 rev 4 */
            status = topologyInterface->pfnUpdatePathSupportInfo(topology, &local);
            if (!NT_SUCCESS(status)) break;
        }
        step = 12; /* h4 rev 4 */
        status = topologyInterface->pfnAcquireNextPathInfo(topology, path, &next);
        topologyInterface->pfnReleasePathInfo(topology, path);
        path = NULL;
        if (status == STATUS_GRAPHICS_NO_MORE_ELEMENTS_IN_DATASET) {
            status = STATUS_SUCCESS;
            break;
        }
        if (!NT_SUCCESS(status)) break;
        path = next;
    }
    if (path) topologyInterface->pfnReleasePathInfo(topology, path);
    q2q_disp_event(NT_SUCCESS(status) ? 7 : 8, "wddm16_enum_vidpn_cofunc_modality", status, (ULONG)arguments->EnumPivotType);
    if (etrace) q2q_wddm_event("h4_ext_cofunc_exit_step_n", status, ((ULONGLONG)step << 32) | npaths); /* h4 rev 6 */
    if (Q2qExtOn) { /* h4 rev 3: every failure, and every new path list that succeeded (pivot type in bits 63:60, count in 59:56) */
        ULONGLONG v = ((ULONGLONG)((ULONG)arguments->EnumPivotType & 0xfU) << 60) | ((ULONGLONG)(npaths & 0xfU) << 56) | (plist & 0xffffffffffffffULL);
        if (!NT_SUCCESS(status)) {
            if (InterlockedIncrement(&Q2qExtRefCof) <= 64) { /* h4 rev 4: + the step, the failing path and the pins of source / target 2 */
                ULONG sw = 0, sh = 0, tw = 0, th = 0;
                q2q_wddm_event("h4_ext_cofunc_failed_pivot_n_paths", status, v);
                q2q_wddm_event("h4_ext_cofunc_fail_step_path", status, ((ULONGLONG)step << 32) | curPath);
                if (vidpn) {
                    q2q_ext_pinned(vidpn, arguments->hConstrainingVidPn, FALSE, (curPath >> 4) & 0xfU, &sw, &sh); /* h4 rev 5: the failing path's source */
                    q2q_ext_pinned(vidpn, arguments->hConstrainingVidPn, TRUE, 2, &tw, &th);
                }
                q2q_wddm_event("h4_ext_cofunc_fail_pinned_src_tgt", status,
                    ((ULONGLONG)(sw & 0xffffU) << 48) | ((ULONGLONG)(sh & 0xffffU) << 32) | ((tw & 0xffffU) << 16) | (th & 0xffffU));
            }
        } else if ((v & 0x0fffffffffffffffULL) != Q2qExtLastCofOk && InterlockedIncrement(&Q2qExtOkCof) <= 64) {
            Q2qExtLastCofOk = v & 0x0fffffffffffffffULL;
            q2q_wddm_event("h4_ext_cofunc_ok_pivot_n_paths", STATUS_SUCCESS, v);
        }
    }
    return status;
}

/* wddm115 panel power (scripts/q2q_wddm_panel_power.py): a panel is off while any reason is set for its target
 * (1 = its monitor child is not in D0 by set_power_state, 2 = CommitVidPn left its source without a path). The change is
 * a MIPI DCS short write without parameter (0x05): 0x28 display off / 0x29 display on, over DSI0 (inner) or DSI1 (cover),
 * only when that DSI controller is enabled, serialised with the brightness calls (Q2qBrLock), PASSIVE_LEVEL only. */
static volatile LONG Q2qPanelWantOff[2]; /* wddm133: Q2qPanelIsOff[2] is declared in q2q_wddm_brightness3.inc */

/* wddm118: WRDISBV 0 with the panel's brightness command set (inner S6E3XA2 over DSI0, cover S6E3FAB over DSI1), as
 * q2q_br_set_level / q2q_br_set_cover send it, the value 0 (black) instead of the >= 1 % clamp. Caller holds Q2qBrLock and
 * has mapped Q2qDsiCmdRegs for that target with DSI_CTRL enabled. Returns the number of commands acknowledged. */
static ULONG q2q_panel_black(ULONG target)
{
    ULONG sent = 0;
    static const UCHAR z51[] = { 0x51, 0x00, 0x00 };
    if (!target) {
        static const UCHAR c00[] = { 0xf0, 0x5a, 0x5a };
        static const UCHAR c01[] = { 0xb0, 0x00, 0x0d, 0x66 };
        static const UCHAR c02[] = { 0x66, 0x60 };
        static const UCHAR c03[] = { 0x53, 0x28 };
        static const UCHAR c04[] = { 0xb0, 0x00, 0x09, 0xb1 };
        static const UCHAR c05[] = { 0xb1, 0x19 };
        static const UCHAR c06[] = { 0xb0, 0x00, 0x0e, 0x66 };
        static const UCHAR c07[] = { 0x66, 0x18 };
        static const UCHAR c09[] = { 0xf0, 0xa5, 0xa5 };
        if (q2q_dsi_write(c00, sizeof(c00))) ++sent;
        if (sent == 1 && q2q_dsi_write(c01, sizeof(c01))) ++sent;
        if (sent == 2 && q2q_dsi_write(c02, sizeof(c02))) ++sent;
        if (sent == 3 && q2q_dsi_write(c03, sizeof(c03))) ++sent;
        if (sent == 4 && q2q_dsi_write(c04, sizeof(c04))) ++sent;
        if (sent == 5 && q2q_dsi_write(c05, sizeof(c05))) ++sent;
        if (sent == 6 && q2q_dsi_write(c06, sizeof(c06))) ++sent;
        if (sent == 7 && q2q_dsi_write(c07, sizeof(c07))) ++sent;
        if (sent == 8 && q2q_dsi_write(z51, sizeof(z51))) ++sent;
        q2q_dsi_write(c09, sizeof(c09));
    } else {
        static const UCHAR k00[] = { 0xf0, 0x5a, 0x5a };
        static const UCHAR k01[] = { 0x53, 0x28 };
        static const UCHAR k02[] = { 0xb0, 0x05, 0xc6 };
        static const UCHAR k03[] = { 0xc6, 0x16, 0x00 };
        static const UCHAR k04[] = { 0xb0, 0x0b, 0x92 };
        static const UCHAR k05[] = { 0x92, 0x6f };
        static const UCHAR k06[] = { 0xb0, 0x2d, 0xc6 };
        static const UCHAR k07[] = { 0xc6, 0x19 };
        static const UCHAR k09[] = { 0xf7, 0x0f };
        static const UCHAR k10[] = { 0xf0, 0xa5, 0xa5 };
        if (q2q_dsi_write(k00, sizeof(k00))) ++sent;
        if (sent == 1 && q2q_dsi_write(k01, sizeof(k01))) ++sent;
        if (sent == 2 && q2q_dsi_write(k02, sizeof(k02))) ++sent;
        if (sent == 3 && q2q_dsi_write(k03, sizeof(k03))) ++sent;
        if (sent == 4 && q2q_dsi_write(k04, sizeof(k04))) ++sent;
        if (sent == 5 && q2q_dsi_write(k05, sizeof(k05))) ++sent;
        if (sent == 6 && q2q_dsi_write(k06, sizeof(k06))) ++sent;
        if (sent == 7 && q2q_dsi_write(k07, sizeof(k07))) ++sent;
        if (sent == 8 && q2q_dsi_write(z51, sizeof(z51))) ++sent;
        if (sent == 9 && q2q_dsi_write(k09, sizeof(k09))) ++sent;
        q2q_dsi_write(k10, sizeof(k10));
    }
    return sent;
}

static ULONG q2q_panel_dcs(ULONG target, UCHAR dcs)
{
    PHYSICAL_ADDRESS pa;
    ULONG done = 0;
    pa.QuadPart = target ? 0x0AE96000LL : 0x0AE94000LL;
    Q2qDsiCmdRegs = MmMapIoSpaceEx(pa, 0x400, PAGE_READWRITE | PAGE_NOCACHE);
    if (!Q2qDsiCmdRegs) return 0;
    if (Q2Q_DSI_R(0x004) & 1U) {
        ULONG black = dcs == 0x28 ? q2q_panel_black(target) : 0; /* wddm118: brightness 0 first */
        done = q2q_dsi_send(0x05, dcs, 0, NULL, 0, FALSE);
        q2q_wddm_event("wddm118_panel_black_sent", STATUS_SUCCESS, ((ULONGLONG)target << 32) | black);
    }
    MmUnmapIoSpace(Q2qDsiCmdRegs, 0x400);
    Q2qDsiCmdRegs = NULL;
    if (done && dcs == 0x29) { /* wddm118: the Windows level again */
        if (target) q2q_br_set_cover(Q2qBrLevel);
        else q2q_br_set_level(Q2qBrLevel);
    }
    return done;
}

static VOID q2q_panel_apply(ULONG target)
{
    LONG want;
    ULONG done = 0;
    BOOLEAN off;
    if (target > 1 || KeGetCurrentIrql() != PASSIVE_LEVEL || !Q2qBrInit) return;
    if (target == 1 && !Q2qCovOn) return;
    KeWaitForSingleObject(&Q2qBrLock, Executive, KernelMode, FALSE, NULL);
    want = Q2qPanelWantOff[target];
    off = want != 0;
    if (off != (Q2qPanelIsOff[target] != 0)) {
        done = q2q_panel_dcs(target, off ? 0x28 : 0x29);
        if (done) InterlockedExchange(&Q2qPanelIsOff[target], off ? 1 : 0);
        q2q_wddm_event("wddm115_panel_power", done ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL,
            ((ULONGLONG)(KeQueryInterruptTime() / 10000000ULL) << 48) | ((ULONGLONG)target << 40) |
            ((ULONGLONG)(ULONG)want << 8) | (off ? 0U : 1U)); /* wddm118: uptime s in bits 48+ */
    }
    KeReleaseMutex(&Q2qBrLock, FALSE);
}

/* wddm131: hot-plug style disconnect of a panel that the fold (8) or the cover case (4) turned off. */
static volatile LONG Q2qHpdEvents; /* reasons 4 and 8 come only from the DCVS thread: no lock needed */
static VOID q2q_hpd_indicate(ULONG child, BOOLEAN connected)
{
    DXGK_CHILD_STATUS s;
    NTSTATUS status = STATUS_NOT_SUPPORTED;
    RtlZeroMemory(&s, sizeof(s));
    s.Type = StatusConnection;
    s.ChildUid = child;
    s.HotPlug.Connected = connected;
    InterlockedExchange(&Q2qHpdOff[child], connected ? 0 : 1);
    if (child == 2) q2q_ext_diag_reset(connected); /* h4 rev 4 */
    if (Q2qWddmDxgk.DxgkCbIndicateChildStatus) status = Q2qWddmDxgk.DxgkCbIndicateChildStatus(Q2qWddmDxgk.DeviceHandle, &s);
    if (InterlockedIncrement(&Q2qHpdEvents) <= 256) /* wddm133: was 64 */
        q2q_wddm_event("wddm131_hpd_child_connected", status,
            ((ULONGLONG)(KeQueryInterruptTime() / 10000000ULL) << 32) | (child << 8) | (connected ? 1U : 0U));
}

/* wddm133: make before break. wddm131/132 connected the screen being opened and disconnected the only monitor with a path
 * in the same call; Windows then left the new monitor without a path (user feedback 3: case closed, folded, case opened ->
 * cover black). A disconnect now waits until the other monitor is connected AND has a committed path (panel reason 2
 * clear), or Q2Q_HPD_SWAP_100NS (the old behaviour as the fallback); q2q_hpd_poll (DCVS thread, ~128 ms) re-evaluates
 * while one is pending. Only the DCVS thread calls these. */
#define Q2Q_HPD_SWAP_100NS 40000000LL /* 4 s */
static volatile LONG Q2qHpdPending, Q2qHpdWaitEvents;
static LONGLONG Q2qHpdWaitSince[2];
static VOID q2q_hpd_disconnect_after_other(ULONG child)
{
    ULONG other = child ^ 1U;
    LONGLONG now = (LONGLONG)KeQueryInterruptTime();
    BOOLEAN ready = !Q2qHpdOff[other] && (Q2qPanelWantOff[other] & 2) == 0 && (other == 0 || Q2qCovOn);
    BOOLEAN late;
    if (!Q2qHpdWaitSince[child]) Q2qHpdWaitSince[child] = now ? now : 1;
    late = now - Q2qHpdWaitSince[child] >= Q2Q_HPD_SWAP_100NS;
    if (!ready && !late) {
        InterlockedExchange(&Q2qHpdPending, 1);
        return;
    }
    if (InterlockedIncrement(&Q2qHpdWaitEvents) <= 64)
        q2q_wddm_event("wddm133_hpd_disconnect_child_late_ms", STATUS_SUCCESS,
            ((ULONGLONG)child << 48) | ((ULONGLONG)(late ? 1U : 0U) << 32) | (ULONG)((now - Q2qHpdWaitSince[child]) / 10000));
    Q2qHpdWaitSince[child] = 0;
    q2q_hpd_indicate(child, FALSE);
}

static VOID q2q_hpd_apply(VOID)
{
    BOOLEAN want0, want1;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !Q2qDispOn) return;
    InterlockedExchange(&Q2qHpdPending, 0); /* wddm133 */
    want0 = (Q2qPanelWantOff[0] & 8) == 0 || Q2qFoldKeep; /* h4r6cv: Q2qFoldKeep = 1, the inner child stays connected folded */
    want1 = !Q2qCovOn || (Q2qPanelWantOff[1] & 4) == 0;
    if (!want0 && !want1) { /* never zero monitors: keep the one that is connected (the inner if both are) */
        if (!Q2qHpdOff[0]) want0 = TRUE;
        else want1 = TRUE;
    }
    if (!Q2qCovOn) want1 = TRUE; /* no cover child: nothing to report for it */
    if (want0) Q2qHpdWaitSince[0] = 0; /* wddm133: a pending disconnect no longer wanted */
    if (want1) Q2qHpdWaitSince[1] = 0;
    if (want0 && Q2qHpdOff[0]) q2q_hpd_indicate(0, TRUE);   /* connects first */
    if (want1 && Q2qHpdOff[1] && Q2qCovOn) q2q_hpd_indicate(1, TRUE);
    if (!want0 && !Q2qHpdOff[0]) q2q_hpd_disconnect_after_other(0); /* wddm133: after the other has a path */
    if (!want1 && !Q2qHpdOff[1] && Q2qCovOn) q2q_hpd_disconnect_after_other(1);
}

/* wddm133: DCVS thread, ~128 ms. */
static VOID q2q_hpd_poll(VOID)
{
    if (Q2qHpdPending) q2q_hpd_apply();
}

/* h4b + h4 rev 3 (H4c): PASSIVE thread (Parameters\DpxChild = 2). HPD = q2qbatt's volatile Enum\ACPI\Q2QC0B02\1\Device Parameters\Q2qLive:
 * AltState 8 and AltHpd 1, orientation CcStatus0 bits 7:6 (1 = CC1, 2 = CC2), lanes from AltPin (8 = pin D, 2 lanes; 4 / 16 = 4).
 * Preconditions are the trial thread's levels 1-3 in this boot: clock snapshot, dp_aux clock, first DP read, DpxIn\DpxRails = 1
 * (the hook's PMIC read), first QMP read. On HPD high: AUX on, DPCD, EDID block 0 (aux2), AUX off, up to 3 tries 2 s apart; a
 * valid EDID -> child 2 connected. HPD low -> child 2 disconnected. The dp_aux clock stays on until the thread ends.
 * H4c: while child 2 is connected and source 2 has a path, the link and the stream run at the committed mode and DMA0 shows the
 * flipped primary (q2q_ext_link_up / q2q_ext_present / q2q_ext_link_down below). The live state is polled every 250 ms; between
 * polls the thread waits for the tick's kick (a new flip of source 2). */
#define Q2Q_LIVE_KEY L"\\Registry\\Machine\\System\\CurrentControlSet\\Enum\\ACPI\\Q2QC0B02\\1\\Device Parameters\\Q2qLive"
typedef struct _Q2Q_EXT_LINK {
    Q2Q_DPX_AUX_CTX Aux;
    Q2Q_DPX_LINK_CTX L;
    volatile ULONG *P0;
    const Q2Q_DPX_MODE *Mode;
    ULONG Khz, W, H, Stage, Next;
    BOOLEAN AuxOn, Streamed, Up, Force;
    BOOLEAN Clone;                                      /* h4 rev 5: this present shows source 0 (clone) */
    ULONG WantFlips, Flips;                             /* h4 rev 5: DMA0 FLIP_LR | FLIP_UD wanted / written */
} Q2Q_EXT_LINK;
static Q2Q_EXT_LINK Q2qExtLk;
#define Q2Q_EXT_CUR(k) ((k)->Clone ? Q2qDispScanCur : Q2qExtScanCur)     /* h4 rev 5 */
#define Q2Q_EXT_GEN(k) ((k)->Clone ? Q2qScanDestroyGen : Q2qExtGen)

/* h4 rev 3: q2q_dpx_level5's off: / unmap: sequence after the MDP is stopped (under the scan lock). Leaves *k zeroed. */
static VOID q2q_ext_link_down(Q2Q_EXT_LINK *k, ULONG reason)
{
    BOOLEAN stopped = FALSE;
    KeWaitForSingleObject(&Q2qDispScanLock, Executive, KernelMode, FALSE, NULL);
    InterlockedExchange(&Q2qExtStreaming, 0);
    InterlockedExchange(&Q2qExtMdpLive, 0);
    InterlockedExchange(&Q2qExtShown, 0);
    Q2qExtDirectAlloc = NULL;
    if (Q2qExtMdp.Running) { q2q_dpx_mdp_stop(&Q2qExtMdp); stopped = TRUE; }
    KeReleaseMutex(&Q2qDispScanLock, FALSE);
    if (stopped) q2q_dpx_sleep_us(50000);      /* timing engine off, blocks as found; DMA0 no longer fetches */
    if (k->L.Link && k->Stage >= 8) {
        if (k->Streamed) q2q_dpx_stream_off(&k->L, k->P0, k->Mode);
        Q2Q_DPX_WR(k->L.Link, Q2Q_DPX_MAINLINK_CTRL, Q2Q_DPX_RD(k->L.Link, Q2Q_DPX_MAINLINK_CTRL) & ~1U);
        Q2Q_DPX_WR(k->Aux.Ahb, Q2Q_DPX_DP_SW_RESET, Q2Q_DPX_RD(k->Aux.Ahb, Q2Q_DPX_DP_SW_RESET) | 1U);
        q2q_dpx_sleep_us(1000);
        Q2Q_DPX_WR(k->Aux.Ahb, Q2Q_DPX_DP_SW_RESET, Q2Q_DPX_RD(k->Aux.Ahb, Q2Q_DPX_DP_SW_RESET) & ~1U);
        (VOID)q2q_dpx_link_clk(&k->L, FALSE);
        Q2Q_DPX_WR(k->Aux.Phy, Q2Q_DPX_PHY_PD_CTL, 0x02);
    }
    if (k->L.Link) MmUnmapIoSpace((PVOID)k->L.Link, 0x200);
    if (k->L.Tx0) MmUnmapIoSpace((PVOID)k->L.Tx0, 0x100);
    if (k->L.Tx1) MmUnmapIoSpace((PVOID)k->L.Tx1, 0x100);
    if (k->L.Cc) MmUnmapIoSpace((PVOID)k->L.Cc, 0x1000);
    if (k->P0) MmUnmapIoSpace((PVOID)k->P0, 0x100);
    q2q_dpx_mdp_unmap(&Q2qExtMdp);
    if (k->AuxOn) q2q_dpx_aux_off(&k->Aux);
    q2q_extc_event("h4c_link_down_reason_stage", STATUS_SUCCESS, ((ULONGLONG)reason << 32) | k->Stage);
    RtlZeroMemory(k, sizeof(*k));
}

/* h4 rev 3: q2q_dpx_level5 up to "stream on" at the committed mode, then level 7's MDP path up to the LM4 border (grey). FALSE =
 * everything off again. Stage: 5 AUX on, 6 DPCD, 8 sink awake, 9 trained, 10 stream on, 21 border running, 22 DMA0 shown. */
static BOOLEAN q2q_ext_link_up(Q2Q_EXT_LINK *k, ULONG pin, ULONG lanes)
{
    UCHAR dpcd[16], b = 0;
    ULONG result[2] = { 0, 0 }, step = 0, maxRate, sinkLanes, out[3];
    NTSTATUS st;
    RtlZeroMemory(k, sizeof(*k));
    k->W = Q2qExtW; k->H = Q2qExtH;
    if (k->W == 1920 && k->H == 1080) { k->Mode = &Q2qDpx1080; k->Khz = 148500U; }
    else if (k->W == 640 && k->H == 480) { k->Mode = &Q2qDpxFailSafe; k->Khz = Q2Q_DPX_FAILSAFE_KHZ; }
    else { q2q_extc_event("h4c_link_mode_not_built_w_h", STATUS_NOT_SUPPORTED, ((ULONGLONG)k->W << 32) | k->H); RtlZeroMemory(k, sizeof(*k)); return FALSE; }
    q2q_extc_event("h4c_link_up_w_h_pin_lanes", STATUS_SUCCESS, ((ULONGLONG)k->W << 48) | ((ULONGLONG)k->H << 32) | (pin << 8) | lanes);
    if (!q2q_dpx_aux_on(&k->Aux, (BOOLEAN)(pin == 2))) { q2q_extc_event("h4c_link_aux_on_failed", STATUS_DEVICE_NOT_READY, 0); RtlZeroMemory(k, sizeof(*k)); return FALSE; }
    k->AuxOn = TRUE; k->Stage = 5;
    st = q2q_dpx_read_dpcd_caps(&k->Aux, dpcd);
    if (!NT_SUCCESS(st)) { q2q_extc_event("h4c_link_dpcd_failed_isr", st, k->Aux.LastIsr); goto fail; }
    k->Stage = 6;
    sinkLanes = dpcd[2] & 0x1F;                         /* DPCD MAX_LANE_COUNT */
    if (sinkLanes < 2 || (lanes != 2 && lanes != 4)) { q2q_extc_event("h4c_link_lanes_unsupported", STATUS_NOT_SUPPORTED, ((ULONGLONG)sinkLanes << 32) | lanes); goto fail; }
    if (sinkLanes < lanes) lanes = 2;
    if (dpcd[1] >= 0x14) maxRate = 2;                   /* DPCD MAX_LINK_RATE: HBR2 at most, as level 5 */
    else if (dpcd[1] >= 0x0A) maxRate = 1;
    else if (dpcd[1] == 0x06) maxRate = 0;
    else { q2q_extc_event("h4c_link_sink_rate_unknown", STATUS_NOT_SUPPORTED, dpcd[1]); goto fail; }
    k->L.Aux = &k->Aux;
    k->L.Flip = (BOOLEAN)(pin == 2);
    RtlCopyMemory(k->L.Dpcd, dpcd, sizeof(k->L.Dpcd));
    k->L.Link = q2q_dpx_map(Q2Q_DPX_DP_LINK, 0x200);
    k->L.Tx0 = q2q_dpx_map(Q2Q_DPX_DP_LN_TX0, 0x100);
    k->L.Tx1 = q2q_dpx_map(Q2Q_DPX_DP_LN_TX1, 0x100);
    k->L.Cc = q2q_dpx_map(Q2Q_DPX_DISPCC + 0x2000, 0x1000);
    k->P0 = q2q_dpx_map(Q2Q_DPX_DP_P0, 0x100);
    if (!k->L.Link || !k->L.Tx0 || !k->L.Tx1 || !k->L.Cc || !k->P0) { q2q_extc_event("h4c_link_map_failed", STATUS_INSUFFICIENT_RESOURCES, 0); goto fail; }
    k->L.HwVersion = Q2Q_DPX_RD(k->Aux.Ahb, Q2Q_DPX_DP_HW_VERSION);
    if (dpcd[0] >= 0x11) {                              /* DPCD SET_POWER 0x600 = D0, then 1-2 ms (level 5) */
        if (!NT_SUCCESS(q2q_dpx_aux_xfer(&k->Aux, TRUE, TRUE, 0x600, &b, 1))) { q2q_extc_event("h4c_link_sink_power_failed", STATUS_IO_DEVICE_ERROR, k->Aux.LastIsr); goto fail; }
        b = (UCHAR)((b & ~0x03) | 0x01);
        if (!NT_SUCCESS(q2q_dpx_aux_xfer(&k->Aux, TRUE, FALSE, 0x600, &b, 1))) { q2q_extc_event("h4c_link_sink_power_failed", STATUS_IO_DEVICE_ERROR, k->Aux.LastIsr); goto fail; }
        q2q_dpx_sleep_us(2000);
    }
    k->Stage = 8;
    if (!q2q_dpx_link_setup(&k->L, maxRate, lanes, result)) {
        q2q_extc_event("h4c_link_failed_code_pll", STATUS_UNSUCCESSFUL, ((ULONGLONG)result[0] << 32) | result[1]);
        goto fail;
    }
    k->Stage = 9;
    q2q_extc_event("h4c_link_trained_rate_lanes_vp", STATUS_SUCCESS, ((ULONGLONG)k->L.RateIndex << 32) | (k->L.Lanes << 8) | (k->L.VLevel << 4) | k->L.PLevel);
    k->Streamed = TRUE;
    if (!q2q_dpx_stream_on(&k->L, k->P0, k->Mode, k->Khz, FALSE, &step)) {
        q2q_extc_event("h4c_stream_failed_step", STATUS_UNSUCCESSFUL, step);
        goto fail;
    }
    k->Stage = 10;
    q2q_extc_event("h4c_stream_on_mvid_nvid", STATUS_SUCCESS, ((ULONGLONG)Q2Q_DPX_RD(k->L.Link, Q2Q_DPX_SOFTWARE_MVID) << 32) | Q2Q_DPX_RD(k->L.Link, Q2Q_DPX_SOFTWARE_NVID));
    /* the MDP blocks: Q2qExtMdpLive is 0, so nobody else touches Q2qExtMdp while it is mapped and started */
    if (!q2q_dpx_mdp_snapshot(&Q2qExtMdp)) {
        q2q_extc_event("h4c_mdp_not_free_intfactive_timingen", STATUS_DEVICE_BUSY, ((ULONGLONG)Q2qExtMdp.Ctl2IntfActive << 32) | Q2qExtMdp.Intf0TimingEn);
        goto fail;
    }
    if (!q2q_dpx_mdp_start_border(&Q2qExtMdp, k->Mode, 0x800, FALSE)) { q2q_extc_event("h4c_mdp_border_refused", STATUS_UNSUCCESSFUL, 0); goto fail; }
    k->Stage = 21;
    q2q_dpx_sleep_us(100000);
    out[0] = Q2Q_DPX_RD(Q2qExtMdp.Ctl2, Q2Q_DPX_CTL_FLUSH);
    out[1] = Q2Q_DPX_RD(Q2qExtMdp.Intf0, Q2Q_DPX_INTF_LINE_COUNT);
    q2q_dpx_sleep_us(3000);
    out[2] = Q2Q_DPX_RD(Q2qExtMdp.Intf0, Q2Q_DPX_INTF_LINE_COUNT);
    q2q_extc_event("h4c_mdp_border_flushleft_line1_line2", (out[0] == 0 && out[1] != out[2]) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL,
        ((ULONGLONG)(out[0] & 0xffffU) << 48) | ((ULONGLONG)(out[1] & 0xffffffU) << 24) | (out[2] & 0xffffffU));
    KeWaitForSingleObject(&Q2qDispScanLock, Executive, KernelMode, FALSE, NULL);
    InterlockedExchange(&Q2qExtShown, 0);
    InterlockedExchange(&Q2qExtMdpLive, 1);
    KeReleaseMutex(&Q2qDispScanLock, FALSE);
    k->Up = TRUE;
    k->Force = TRUE;                                    /* show the current primary without waiting for the next flip */
    return TRUE;
fail:
    q2q_ext_link_down(k, 1);
    return FALSE;
}

/* h4 rev 3: scan lock held, Q2qExtMdpLive. The first call stages DMA0 on LM4 (q2q_dpx_mdp_show_dma0, op mode without flips), the
 * next ones only re-point it (stride, address, DMA0 flush; the hardware takes them at the next frame start). */
static BOOLEAN q2q_ext_point(Q2Q_EXT_LINK *k, ULONG pa, ULONG pitch)
{
    static volatile LONG refusals;
    ULONG f = 0;
    if (!Q2qExtShown) {
        if (!q2q_dpx_mdp_show_dma0(&Q2qExtMdp, k->Mode, pa, pitch, &f)) {
            if (InterlockedIncrement(&refusals) <= 8) q2q_extc_event("h4c_show_refused_vig0_field", STATUS_NOT_SUPPORTED, f);
            return FALSE;
        }
        Q2Q_DPX_WR(Q2qExtMdp.Dma0, 0x38, (Q2Q_DPX_RD(Q2qExtMdp.Dma0, 0x38) & ~0x6000U) | k->WantFlips);   /* SSPP_SRC_OP_MODE; h4 rev 5: flips in clone */
        k->Flips = k->WantFlips;
        Q2Q_DPX_WR(Q2qExtMdp.Ctl2, Q2Q_DPX_CTL_FLUSH, Q2Q_DPX_FLUSH_DMA0 | Q2Q_DPX_FLUSH_LM4 | Q2Q_DPX_FLUSH_CTL);
        InterlockedExchange(&Q2qExtShown, 1);
        InterlockedExchange(&Q2qExtStreaming, 1);
        k->Stage = 22;
        q2q_extc_event("h4c_show_dma0_pa_pitch_field", STATUS_SUCCESS, ((ULONGLONG)pa << 32) | ((pitch & 0xffffU) << 8) | (f & 0xffU));
        return TRUE;
    }
    if (k->Flips != k->WantFlips) { /* h4 rev 5: the inner orientation changed (taken with the DMA0 flush below) */
        Q2Q_DPX_WR(Q2qExtMdp.Dma0, 0x38, (Q2Q_DPX_RD(Q2qExtMdp.Dma0, 0x38) & ~0x6000U) | k->WantFlips);
        k->Flips = k->WantFlips;
        q2q_extc_event("h4c_dma0_flips", STATUS_SUCCESS, k->Flips);
    }
    Q2Q_DPX_WR(Q2qExtMdp.Dma0, 0x24, pitch & 0xFFFFU);                  /* SSPP_SRC_YSTRIDE0 */
    q2q_dpx_mdp_point_dma0(&Q2qExtMdp, pa);
    return TRUE;
}

/* h4 rev 3: the current primary of source 2 to DMA0 (thread, link up). Engine lock then scan lock for the lookup, as the copy thread. */
static VOID q2q_ext_present(Q2Q_EXT_LINK *k)
{
    Q2Q_WA_ALLOC *alloc;
    Q2Q_MSM_BO *bo;
    PUCHAR pixels, dst;
    ULONG pa = 0, fence = 0, pitch = 0, row, y, y1, aw = 0, ah = 0, ap = 0, abo = 0;
    SIZE_T need;
    BOOLEAN direct = FALSE, known = FALSE, copy = FALSE, done = TRUE, shown = FALSE;
    LONG seq = Q2qExtScanSeq, gen;
    if (!k->Force && seq == Q2qExtScanDone) return;
    k->Force = FALSE;
    row = k->W * 4U;
    KeWaitForSingleObject(&Q2qEngineLock, Executive, KernelMode, FALSE, NULL);
    KeWaitForSingleObject(&Q2qDispScanLock, Executive, KernelMode, FALSE, NULL);
    k->Clone = (BOOLEAN)(Q2qExtClone != 0); /* h4 rev 5: clone shows source 0's primary */
    alloc = k->Clone ? (Q2qDispVisible ? Q2qDispScanCur : NULL) : (Q2qExtVisible ? Q2qExtScanCur : NULL);
    gen = Q2Q_EXT_GEN(k);
    if (alloc) { aw = alloc->Desc.width; ah = alloc->Desc.height; ap = alloc->Desc.pitch; abo = alloc->Desc.bo; } /* for the rows below, read under the lock */
    if (alloc && alloc->Desc.width == k->W && alloc->Desc.height == k->H && alloc->Desc.pitch >= row &&
            (SIZE_T)alloc->Desc.size >= (SIZE_T)alloc->Desc.pitch * alloc->Desc.height) {
        pitch = alloc->Desc.pitch;
        copy = TRUE;
        if (alloc->Desc.bo && (bo = q2q_msm_bo(alloc->Desc.bo)) != NULL) {
            known = TRUE;
            fence = bo->LastFence;
            need = (SIZE_T)alloc->Desc.bo_offset + (SIZE_T)pitch * alloc->Desc.height;
            if (!(pitch & 63U) && pitch <= 0xffffU && !(alloc->Desc.bo_offset & 63U) && bo->Mdl && bo->Bytes >= need &&
                    q2q_scan_mdl_contiguous(bo->Mdl, need, &pa)) {
                pa += alloc->Desc.bo_offset;
                direct = TRUE;
            }
        }
    }
    KeReleaseMutex(&Q2qDispScanLock, FALSE);
    KeReleaseMutex(&Q2qEngineLock, FALSE);
    if (!copy) {
        if (alloc && InterlockedIncrement(&Q2qExtPresentsSkipped) <= 4)
            q2q_extc_event("h4c_present_skipped_geometry_w_h_pitch", STATUS_NOT_SUPPORTED,
                ((ULONGLONG)aw << 48) | ((ULONGLONG)ah << 32) | ap);
        InterlockedExchange(&Q2qExtScanDone, seq);
        return;
    }
    if (known) { if (fence) (void)q2q_msm_wait_seqno(fence, q2q_msm_after_ms(100)); }
    else q2q_msm_wait_idle();
    if (direct) {
        KeWaitForSingleObject(&Q2qDispScanLock, Executive, KernelMode, FALSE, NULL);
        if (Q2Q_EXT_CUR(k) == alloc && Q2Q_EXT_GEN(k) == gen && Q2qExtMdpLive && q2q_ext_point(k, pa, pitch)) { Q2qExtDirectAlloc = alloc; shown = TRUE; }
        KeReleaseMutex(&Q2qDispScanLock, FALSE);
        if (shown && InterlockedIncrement(&Q2qExtPresentsDirect) <= 4) q2q_extc_event("h4c_present_direct_pa_pitch", STATUS_SUCCESS, ((ULONGLONG)pa << 32) | pitch);
    } else if (Q2qExtStage[k->Next]) {
        dst = Q2qExtStage[k->Next];
        for (y = 0; done && y < k->H; ) {                  /* bands of 120 rows: the scan lock is never held for a whole frame */
            y1 = y + 120U < k->H ? y + 120U : k->H;
            KeWaitForSingleObject(&Q2qDispScanLock, Executive, KernelMode, FALSE, NULL);
            if (Q2Q_EXT_CUR(k) != alloc || Q2Q_EXT_GEN(k) != gen || (pixels = q2q_wa_pixels(alloc)) == NULL) done = FALSE;
            else for (; y < y1; ++y) RtlCopyMemory(dst + (SIZE_T)y * row, pixels + (SIZE_T)y * pitch, row);
            KeReleaseMutex(&Q2qDispScanLock, FALSE);
        }
        if (done) {
            KeMemoryBarrier();
            KeWaitForSingleObject(&Q2qDispScanLock, Executive, KernelMode, FALSE, NULL);
            if (Q2qExtMdpLive && q2q_ext_point(k, Q2qExtStagePa[k->Next], row)) { Q2qExtDirectAlloc = NULL; shown = TRUE; }
            KeReleaseMutex(&Q2qDispScanLock, FALSE);
            if (shown) {
                if (InterlockedIncrement(&Q2qExtPresentsStaged) <= 4)
                    q2q_extc_event("h4c_present_staged_index_pa_srcpitch", STATUS_SUCCESS, ((ULONGLONG)k->Next << 56) | ((ULONGLONG)Q2qExtStagePa[k->Next] << 16) | (pitch & 0xffffU));
                if (Q2qExtStage[1]) k->Next ^= 1U;
            }
        }
    } else if (InterlockedIncrement(&Q2qExtPresentsSkipped) <= 4) q2q_extc_event("h4c_present_no_stage_not_contiguous", STATUS_NO_MEMORY, abo);
    InterlockedExchange(&Q2qExtScanDone, seq);
}

static KSTART_ROUTINE q2q_ext_thread;
static VOID q2q_ext_thread(PVOID context)
{
    Q2Q_DPX_CLK_STATE clk;
    Q2Q_DPX_AUX_CTX aux;
    Q2Q_EXT_LINK *k = &Q2qExtLk;
    UCHAR dpcd[16], edid[128], sum;
    ULONG values[4] = { 0, 0, 0, 0 }, waited, tries = 0, connects = 0, st8, hpd, pin = 0, ap, lanes = 0, i, upS;
    ULONG linkFails = 0, bad = 0, polls = 0, relinks = 0, statusRows = 0, rotFlips = 0; /* h4 rev 5: rotFlips */
    BOOLEAN auxClk = FALSE, up = FALSE, last = FALSE, first = TRUE, gaveUp = FALSE, want;
    LONG64 hpdAt = 0, now, nextPoll = 0, linkRetryAt = 0, lastCommit = 0;
    LARGE_INTEGER timeout;
    NTSTATUS st;
    UNREFERENCED_PARAMETER(context);
    RtlZeroMemory(k, sizeof(*k));
    q2q_dpx_sleep_us(15000000);                         /* after the display start has settled */
    q2q_ext_event("h4_ext_thread_start", STATUS_SUCCESS, (ULONG)Q2qExtOn);
    RtlZeroMemory(&aux, sizeof(aux));
    RtlZeroMemory(&clk, sizeof(clk));
    if (!q2q_dpx_clk_snapshot(&clk)) { q2q_ext_event("h4_ext_clk_gate_failed", STATUS_UNSUCCESSFUL, ((ULONGLONG)clk.Stage << 32) | clk.GccDispAhb); goto done; }
    auxClk = q2q_dpx_aux_clk(&clk, TRUE);
    if (!auxClk || !q2q_dpx_first_dp_read(&clk, values)) { q2q_ext_event("h4_ext_dp_read_failed", STATUS_UNSUCCESSFUL, auxClk ? 1U : 0U); goto done; }
    for (waited = 0; waited < 300 && Q2qDispOn && q2q_dpx_in(L"DpxRails") != 1; ++waited) q2q_dpx_sleep_us(2000000);
    if (q2q_dpx_in(L"DpxRails") != 1) { q2q_ext_event("h4_ext_rails_not_proven", STATUS_TIMEOUT, waited); goto done; }
    if (!q2q_dpx_first_qmp_read(&clk, TRUE, values)) { q2q_ext_event("h4_ext_qmp_gate_failed", STATUS_UNSUCCESSFUL, 0); goto done; }
    q2q_ext_event("h4_ext_poll_ready_waited", STATUS_SUCCESS, waited);
    while (Q2qDispOn) {
        now = (LONG64)KeQueryInterruptTime();
        if (now >= nextPoll) {
            nextPoll = now + 2500000LL;                 /* 250 ms */
            ++polls;
            st8 = q2q_dpx_param_at(Q2Q_LIVE_KEY, L"AltState");
            hpd = q2q_dpx_param_at(Q2Q_LIVE_KEY, L"AltHpd");
            pin = (q2q_dpx_param_at(Q2Q_LIVE_KEY, L"CcStatus0") >> 6) & 3U;
            ap = q2q_dpx_param_at(Q2Q_LIVE_KEY, L"AltPin");
            lanes = ap == 8 ? 2U : (ap == 4 || ap == 16) ? 4U : 0U;
            up = (BOOLEAN)(st8 == 8 && hpd == 1 && (pin == 1 || pin == 2) && lanes != 0);
            if (up != last || first) {
                upS = (ULONG)(now / 10000000LL);
                q2q_ext_event("h4_ext_live_state_hpd_pin_altpin_up", STATUS_SUCCESS,
                    ((ULONGLONG)(st8 & 0xffU) << 40) | ((ULONGLONG)(hpd & 0xffU) << 32) | ((pin & 0xffU) << 24) | ((ap & 0xffU) << 16) | (up ? 1U : 0U));
                i = up ? 1U : 0U;
                q2q_dpx_out(L"ExtHpd", REG_DWORD, &i, sizeof(i));
                q2q_dpx_out(L"ExtHpdUp", REG_DWORD, &upS, sizeof(upS));
                last = up; first = FALSE; tries = 0; hpdAt = now;
                if (!up) gaveUp = FALSE;                  /* h4 rev 2: a re-plug may connect again */
                linkFails = 0;                            /* h4 rev 3: a re-plug may train again */
            }
            /* h4 rev 2 (pdl13): 15 s after the path commit with no flip beyond the mode-change one, child 2 is reported
             * disconnected until the next re-plug. */
            if (!Q2qHpdOff[2] && Q2qExtPath && Q2qExtCommitAt && now - Q2qExtCommitAt >= 150000000LL && Q2qExtFlips - Q2qExtCommitFlips <= 1) {
                InterlockedExchange64(&Q2qExtCommitAt, 0);
                gaveUp = TRUE;
                q2q_ext_event("h4_ext_gave_up_no_flips_since_commit", STATUS_TIMEOUT, ((ULONGLONG)(ULONG)Q2qExtCommitFlips << 32) | (ULONG)Q2qExtFlips);
                q2q_hpd_indicate(2, FALSE);
                InterlockedExchange(&Q2qExtEdidOk, 0);
            }
            /* h4 rev 3: the link follows child 2 and the path of source 2; it goes down first, before any other AUX use */
            if (Q2qExtCommitAt && Q2qExtCommitAt != lastCommit) { lastCommit = Q2qExtCommitAt; linkFails = 0; }
            want = (BOOLEAN)(up && !gaveUp && !Q2qHpdOff[2] && Q2qExtEdidOk && (Q2qExtPath || Q2qExtClone)); /* h4 rev 5: or the clone */
            rotFlips = (Q2qExtClone && q2q_dpx_in(L"DpxRot") == 2) ? 0x6000U : 0U; /* h4 rev 5: 180 degrees inner = DMA0 FLIP_LR | FLIP_UD */
            if (k->Up && k->WantFlips != rotFlips) { k->WantFlips = rotFlips; k->Force = TRUE; }
            if (k->Up && (!want || k->W != Q2qExtW || k->H != Q2qExtH)) q2q_ext_link_down(k, !want ? (up ? 2U : 3U) : 4U);
            if (polls % 40 == 0) q2q_ext_clone_summary(); /* h4 rev 4 */
            if (k->Up && polls % 40 == 0) {               /* every 10 s: the sink's own lane status, and the present counters */
                BOOLEAN ok = q2q_dpx_status(&k->L);
                if (ok && (!q2q_dpx_lanes_ok(&k->L, 0x7) || !(k->L.Status[2] & 0x01))) ok = FALSE;
                bad = ok ? 0U : bad + 1U;
                if (statusRows++ < 48 || !ok)
                    q2q_extc_event("h4c_up_sink_status_staged_direct", ok ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL,
                        ((ULONGLONG)(*(ULONG UNALIGNED *)k->L.Status) << 32) | (((ULONG)Q2qExtPresentsStaged & 0xffffU) << 16) | ((ULONG)Q2qExtPresentsDirect & 0xffffU));
                if (bad >= 3 && relinks < 3) {
                    ++relinks;
                    q2q_ext_link_down(k, 5);
                    linkRetryAt = now + 10000000LL;
                }
            }
            if (up && !gaveUp && Q2qHpdOff[2] && !k->Up && tries < 3 && now - hpdAt >= (LONG64)tries * 20000000LL) {
                ++tries;
                RtlZeroMemory(&aux, sizeof(aux));
                if (q2q_dpx_aux_on(&aux, (BOOLEAN)(pin == 2))) {
                    st = q2q_dpx_read_dpcd_caps(&aux, dpcd);
                    if (NT_SUCCESS(st)) st = q2q_dpx_read_edid_block0(&aux, edid);
                    q2q_dpx_aux_off(&aux);
                } else st = STATUS_DEVICE_NOT_READY;
                q2q_ext_event("h4_ext_edid_try_isr", st, ((ULONGLONG)tries << 32) | aux.LastIsr);
                if (NT_SUCCESS(st)) {
                    q2q_ext_event("h4_ext_dpcd_caps", STATUS_SUCCESS, *(ULONGLONG UNALIGNED *)dpcd);
                    q2q_ext_event("h4_ext_edid_id_ext", STATUS_SUCCESS, ((ULONGLONG)edid[8] << 40) | ((ULONGLONG)edid[9] << 32) | ((ULONG)edid[10] << 16) | ((ULONG)edid[11] << 8) | edid[126]);
                    edid[126] = 0;                        /* block 0 only is served */
                    for (sum = 0, i = 0; i < 127; ++i) sum = (UCHAR)(sum + edid[i]);
                    edid[127] = (UCHAR)(0x100U - sum);
                    RtlCopyMemory(Q2qExtEdid, edid, sizeof(edid));
                    q2q_dpx_out(L"ExtEdid", REG_BINARY, edid, sizeof(edid));
                    KeMemoryBarrier();
                    InterlockedExchange(&Q2qExtEdidOk, 1);
                    ++connects;
                    q2q_dpx_out(L"ExtConnects", REG_DWORD, &connects, sizeof(connects));
                    q2q_hpd_indicate(2, TRUE);
                }
            }
            if (!up && !Q2qHpdOff[2]) {
                q2q_hpd_indicate(2, FALSE);
                InterlockedExchange(&Q2qExtEdidOk, 0);
            }
            if (want && !k->Up && linkFails < 3 && now >= linkRetryAt) {
                if (!q2q_ext_link_up(k, pin, lanes)) { ++linkFails; linkRetryAt = now + 30000000LL; }
                else { bad = 0; k->WantFlips = rotFlips; } /* h4 rev 5 */
                q2q_dpx_out(L"ExtLinkStage", REG_DWORD, &k->Stage, sizeof(ULONG));
                nextPoll = (LONG64)KeQueryInterruptTime() + 2500000LL;
            }
        }
        if (k->Up) q2q_ext_present(k);
        else InterlockedExchange(&Q2qExtScanDone, Q2qExtScanSeq);
        now = (LONG64)KeQueryInterruptTime();
        timeout.QuadPart = -(nextPoll > now ? nextPoll - now : 10000LL);
        (VOID)KeWaitForSingleObject(&Q2qExtKick, Executive, KernelMode, FALSE, &timeout);
    }
    if (k->Up || k->AuxOn) q2q_ext_link_down(k, 6);
done:
    if (auxClk) (VOID)q2q_dpx_aux_clk(&clk, FALSE);
    q2q_ext_event("h4_ext_thread_done_connects", STATUS_SUCCESS, connects);
    InterlockedExchange(&Q2qExtThreadAlive, 0);
    KeSetEvent(&Q2qExtExited, IO_NO_INCREMENT, FALSE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* Display start, DpxChild 2 only. Exclusive with the DpxTrial thread (the same Q2qDpxStarted flag). h4 rev 3: the kick and exit
 * events and the two own contiguous buffers for copied flips (8 MB each, below 4 GiB, kept for the boot). */
static VOID q2q_ext_start(VOID)
{
    OBJECT_ATTRIBUTES attributes;
    HANDLE thread = NULL;
    NTSTATUS status;
    ULONG i;
    if (InterlockedCompareExchange(&Q2qDpxStarted, 1, 0) != 0) { q2q_ext_event("h4_ext_thread_refused_trial_running", STATUS_DEVICE_BUSY, 0); return; }
    KeInitializeEvent(&Q2qExtKick, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Q2qExtExited, NotificationEvent, FALSE);
    for (i = 0; i < 2; ++i) {
        Q2qExtStage[i] = (PUCHAR)q2q_scan_contig_alloc(Q2Q_EXT_STAGE_BYTES, &Q2qExtStagePa[i]);
        if (Q2qExtStage[i]) RtlZeroMemory(Q2qExtStage[i], Q2Q_EXT_STAGE_BYTES);
    }
    q2q_extc_event("h4c_stage_pa0_pa1", Q2qExtStage[0] ? STATUS_SUCCESS : STATUS_NO_MEMORY, ((ULONGLONG)Q2qExtStagePa[0] << 32) | Q2qExtStagePa[1]);
    InterlockedExchange(&Q2qExtKickReady, 1);
    InitializeObjectAttributes(&attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    InterlockedExchange(&Q2qExtThreadAlive, 1);
    status = PsCreateSystemThread(&thread, THREAD_ALL_ACCESS, &attributes, NULL, NULL, q2q_ext_thread, NULL);
    if (NT_SUCCESS(status)) ZwClose(thread);
    else { InterlockedExchange(&Q2qExtThreadAlive, 0); q2q_ext_event("h4_ext_thread_create_failed", status, 0); }
}

static VOID q2q_panel_reason(ULONG target, LONG reason, BOOLEAN set)
{
    if (target > 1) return;
    if (set) InterlockedOr(&Q2qPanelWantOff[target], reason);
    else InterlockedAnd(&Q2qPanelWantOff[target], ~reason);
    q2q_panel_apply(target);
    if (reason & 12) q2q_hpd_apply(); /* wddm131: fold (8) / cover case (4) */
}

static volatile LONG Q2qSetPowerEvents;
static VOID q2q_panel_monitor_power(ULONG uid, DEVICE_POWER_STATE state)
{
    if (InterlockedIncrement(&Q2qSetPowerEvents) <= 64)
        q2q_wddm_event("wddm117_set_power_state_uid_state", STATUS_SUCCESS, ((ULONGLONG)uid << 32) | (ULONG)state);
    if (uid <= 1) q2q_panel_reason(uid, 1, state != PowerDeviceD0);
}

static volatile LONG Q2qDispFormatRows; /* wddm119 */
static volatile LONG Q2qPathPowerEvents; /* wddm132 */
static VOID q2q_path_power(ULONG source, BOOLEAN off)
{
    ULONG s;
    for (s = 0; s <= 1; ++s) {
        if (source != s && source != D3DDDI_ID_ALL) continue;
        if (InterlockedIncrement(&Q2qPathPowerEvents) <= 64)
            q2q_wddm_event("wddm132_path_power_source_off", STATUS_SUCCESS,
                ((ULONGLONG)(KeQueryInterruptTime() / 10000000ULL) << 32) | (s << 8) | (off ? 1U : 0U));
        q2q_panel_reason(s, 16, off);
    }
}

static NTSTATUS APIENTRY q2q_disp_commit_vidpn(IN_CONST_HANDLE adapter, IN_CONST_PDXGKARG_COMMITVIDPN_CONST arguments)
{
    const DXGK_VIDPN_INTERFACE *vidpn = NULL;
    const DXGK_VIDPNTOPOLOGY_INTERFACE *topologyInterface = NULL;
    D3DKMDT_HVIDPNTOPOLOGY topology = 0;
    D3DKMDT_HVIDPNSOURCEMODESET sourceSet = 0;
    const DXGK_VIDPNSOURCEMODESET_INTERFACE *sourceInterface = NULL;
    const D3DKMDT_VIDPN_SOURCE_MODE *pinned = NULL;
    SIZE_T paths = 0;
    NTSTATUS status;
    UNREFERENCED_PARAMETER(adapter);
    if (arguments->Flags.PathPowerTransition) { /* wddm132: monitor power off/on of a path */
        q2q_path_power(arguments->AffectedVidPnSourceId, arguments->Flags.PathPoweredOff ? TRUE : FALSE);
        if (arguments->Flags.PathPoweredOff) return STATUS_SUCCESS;
    }
    if (arguments->Flags.PathPoweredOff) return STATUS_SUCCESS;
    status = Q2qWddmDxgk.DxgkCbQueryVidPnInterface(arguments->hFunctionalVidPn, DXGK_VIDPN_INTERFACE_VERSION_V1, &vidpn);
    if (NT_SUCCESS(status)) status = vidpn->pfnGetTopology(arguments->hFunctionalVidPn, &topology, &topologyInterface);
    if (NT_SUCCESS(status)) status = topologyInterface->pfnGetNumPaths(topology, &paths);
    if (NT_SUCCESS(status) && paths) {
        status = vidpn->pfnAcquireSourceModeSet(arguments->hFunctionalVidPn, arguments->AffectedVidPnSourceId,
            &sourceSet, &sourceInterface);
        if (NT_SUCCESS(status)) status = sourceInterface->pfnAcquirePinnedModeInfo(sourceSet, &pinned);
    }
    if (NT_SUCCESS(status) && paths && arguments->AffectedVidPnSourceId == 0) {   /* wddm64: target 0 sets the rate */
        D3DKMDT_HVIDPNTARGETMODESET targetSet = 0;
        const DXGK_VIDPNTARGETMODESET_INTERFACE *targetInterface = NULL;
        const D3DKMDT_VIDPN_TARGET_MODE *targetPinned = NULL;
        ULONG rate = 0;
        NTSTATUS rateStatus = vidpn->pfnAcquireTargetModeSet(arguments->hFunctionalVidPn, 0, &targetSet, &targetInterface);
        if (NT_SUCCESS(rateStatus)) rateStatus = targetInterface->pfnAcquirePinnedModeInfo(targetSet, &targetPinned);
        if (NT_SUCCESS(rateStatus) && targetPinned) {
            ULONG num = targetPinned->VideoSignalInfo.VSyncFreq.Numerator;
            ULONG den = targetPinned->VideoSignalInfo.VSyncFreq.Denominator;
            rate = den ? (num + den / 2) / den : 0;
            if (rate == 60 || rate == 120) InterlockedExchange(&Q2qDispRefreshNow, (LONG)rate);
            targetInterface->pfnReleaseModeInfo(targetSet, targetPinned);
        }
        if (targetSet) vidpn->pfnReleaseTargetModeSet(arguments->hFunctionalVidPn, targetSet);
        if (InterlockedIncrement(&Q2qDispCommitRows) <= 32)
            q2q_wddm_event("wddm64_commit_refresh_pinned_now", rateStatus,
                ((ULONGLONG)rate << 32) | (ULONG)Q2qDispRefreshNow);
    }
    if (NT_SUCCESS(status) && paths && arguments->AffectedVidPnSourceId == 1 && Q2qCovOn) { /* wddm88: cover rate */
        D3DKMDT_HVIDPNTARGETMODESET targetSet = 0;
        const DXGK_VIDPNTARGETMODESET_INTERFACE *targetInterface = NULL;
        const D3DKMDT_VIDPN_TARGET_MODE *targetPinned = NULL;
        ULONG rate = 0;
        NTSTATUS rateStatus = vidpn->pfnAcquireTargetModeSet(arguments->hFunctionalVidPn, 1, &targetSet, &targetInterface);
        if (NT_SUCCESS(rateStatus)) rateStatus = targetInterface->pfnAcquirePinnedModeInfo(targetSet, &targetPinned);
        if (NT_SUCCESS(rateStatus) && targetPinned) {
            ULONG num = targetPinned->VideoSignalInfo.VSyncFreq.Numerator;
            ULONG den = targetPinned->VideoSignalInfo.VSyncFreq.Denominator;
            rate = den ? (num + den / 2) / den : 0;
            if (rate == 60 || rate == 120) InterlockedExchange(&Q2qCovRefreshNow, (LONG)rate);
            targetInterface->pfnReleaseModeInfo(targetSet, targetPinned);
        }
        if (targetSet) vidpn->pfnReleaseTargetModeSet(arguments->hFunctionalVidPn, targetSet);
        if (InterlockedIncrement(&Q2qDispCommitRows) <= 32)
            q2q_wddm_event("wddm88_commit_cover_refresh_pinned_now", rateStatus,
                ((ULONGLONG)rate << 32) | (ULONG)Q2qCovRefreshNow);
    }
    if (NT_SUCCESS(status) && arguments->AffectedVidPnSourceId == 0 && Q2qExtOn == 2) { /* h4 rev 5: clone of source 0 to target 2 */
        BOOLEAN clone = (BOOLEAN)(paths && pinned && q2q_ext_topology_clone(topologyInterface, topology)), sized = FALSE;
        ULONG cw = 0, ch = 0;
        if (clone) {
            q2q_ext_pinned(vidpn, arguments->hFunctionalVidPn, TRUE, 0, &cw, &ch);
            sized = (BOOLEAN)(cw == (ULONG)pinned->Format.Graphics.PrimSurfSize.cx && ch == (ULONG)pinned->Format.Graphics.PrimSurfSize.cy &&
                ((cw == 1920 && ch == 1080) || (cw == 640 && ch == 480)));
            if (sized) { Q2qExtW = cw; Q2qExtH = ch; }
        }
        if ((LONG)(clone && sized) != Q2qExtClone) {
            InterlockedExchange(&Q2qExtClone, (clone && sized) ? 1 : 0);
            InterlockedIncrement(&Q2qExtScanSeq);
        }
        if (InterlockedIncrement(&Q2qExtCloneRows5) <= 64)
            q2q_wddm_event("h4_ext_clone_commit_flag_w_h", sized || !clone ? STATUS_SUCCESS : STATUS_NOT_SUPPORTED,
                ((ULONGLONG)(clone ? 1U : 0U) << 60) | ((ULONGLONG)(sized ? 1U : 0U) << 56) | ((ULONGLONG)(cw & 0xfffU) << 44) | ((ULONGLONG)(ch & 0xfffU) << 32) |
                (pinned ? ((((ULONG)pinned->Format.Graphics.PrimSurfSize.cx & 0xffffU) << 16) | ((ULONG)pinned->Format.Graphics.PrimSurfSize.cy & 0xffffU)) : 0U));
    }
    if (NT_SUCCESS(status)) {
        KeWaitForSingleObject(&Q2qDispScanLock, Executive, KernelMode, FALSE, NULL);
        if (arguments->AffectedVidPnSourceId == 2 && Q2qExtOn) { /* h4: source 2 bookkeeping only (no scanout yet) */
            if (pinned) {
                Q2qExtW = (ULONG)pinned->Format.Graphics.PrimSurfSize.cx;
                Q2qExtH = (ULONG)pinned->Format.Graphics.PrimSurfSize.cy;
                if (arguments->hPrimaryAllocation) { /* h4 rev 3: a new generation and a present for q2q_ext_thread */
                    Q2qExtScanCur = (Q2Q_WA_ALLOC *)arguments->hPrimaryAllocation;
                    InterlockedIncrement(&Q2qExtGen);
                    InterlockedIncrement(&Q2qExtScanSeq);
                }
                if (!Q2qExtPath) {
                    Q2qExtNextVsync = (LONG64)KeQueryInterruptTime() + Q2Q_EXT_PERIOD;
                    InterlockedExchange(&Q2qExtCommitFlips, Q2qExtFlips); /* h4 rev 2: the no-flip safety net of q2q_ext_thread */
                    InterlockedExchange64(&Q2qExtCommitAt, (LONG64)KeQueryInterruptTime());
                }
                InterlockedExchange(&Q2qExtPath, 1);
            } else {
                Q2qExtScanCur = NULL;
                InterlockedIncrement(&Q2qExtGen); /* h4 rev 3 */
                InterlockedExchange(&Q2qExtPath, 0);
                InterlockedExchange(&Q2qExtFlipPending, 0);
            }
            KeReleaseMutex(&Q2qDispScanLock, FALSE);
            q2q_ext_event("h4_ext_commit_path_primary_w_h", STATUS_SUCCESS, ((ULONGLONG)(pinned ? 1U : 0U) << 48) |
                ((ULONGLONG)(arguments->hPrimaryAllocation ? 1U : 0U) << 40) | ((Q2qExtW & 0xffffU) << 16) | (Q2qExtH & 0xffffU));
        } else if (arguments->AffectedVidPnSourceId == 1 && Q2qCovOn) { /* wddm74 */
            if (!pinned) Q2qCovScanCur = NULL;
            else if (arguments->hPrimaryAllocation) Q2qCovScanCur = (Q2Q_WA_ALLOC *)arguments->hPrimaryAllocation;
            InterlockedIncrement(&Q2qCovGen);
            KeReleaseMutex(&Q2qDispScanLock, FALSE);
            InterlockedIncrement(&Q2qCovScanSeq);
        } else {
        if (pinned && Q2qDispFb && (pinned->Format.Graphics.PrimSurfSize.cx != Q2qDispPost.Width ||
                pinned->Format.Graphics.PrimSurfSize.cy != Q2qDispPost.Height)) { /* wddm122: centered: black borders */
            q2q_scan_restore();
            RtlZeroMemory(Q2qDispFb, (SIZE_T)Q2qDispPost.Pitch * Q2qDispPost.Height);
            q2q_wddm_event("wddm122_commit_centered_source_size", STATUS_SUCCESS,
                ((ULONGLONG)(pinned->Format.Graphics.PrimSurfSize.cx & 0xffff) << 16) |
                (pinned->Format.Graphics.PrimSurfSize.cy & 0xffff));
        }
        if (!pinned) Q2qDispScanCur = NULL;
        else if (arguments->hPrimaryAllocation) Q2qDispScanCur = (Q2Q_WA_ALLOC *)arguments->hPrimaryAllocation;
        KeReleaseMutex(&Q2qDispScanLock, FALSE);
        InterlockedIncrement(&Q2qDispScanSeq);
        if (Q2qExtClone) InterlockedIncrement(&Q2qExtScanSeq); /* h4 rev 5 */
        }
    }
    if (Q2qExtOn && !NT_SUCCESS(status) && InterlockedIncrement(&Q2qExtRefCommit) <= 64) /* h4 rev 3; h4 rev 4: own cap */
        q2q_wddm_event("h4_ext_commit_failed_source_paths", status, ((ULONGLONG)arguments->AffectedVidPnSourceId << 32) | (ULONG)paths);
    if (Q2qExtOn && InterlockedIncrement(&Q2qExtCommitRows) <= 48) /* h4 rev 4: every commit of this plug: source, paths, pinned size */
        q2q_wddm_event("h4_ext_commit_source_paths_pinned_w_h", status, ((ULONGLONG)(arguments->AffectedVidPnSourceId & 0xffU) << 56) |
            ((ULONGLONG)((ULONG)paths & 0xffU) << 48) | ((ULONGLONG)(pinned ? pinned->Format.Graphics.PrimSurfSize.cx & 0xffff : 0) << 16) |
            (pinned ? pinned->Format.Graphics.PrimSurfSize.cy & 0xffff : 0));
    q2q_disp_event(9, "wddm16_commit_vidpn", status,
        ((ULONGLONG)(ULONG)paths << 48) | ((ULONGLONG)(arguments->hPrimaryAllocation ? 1 : 0) << 40) |
        ((ULONGLONG)(pinned ? pinned->Format.Graphics.PrimSurfSize.cx & 0xffff : 0) << 16) |
        (pinned ? pinned->Format.Graphics.PrimSurfSize.cy & 0xffff : 0));
    if (pinned && InterlockedIncrement(&Q2qDispFormatRows) <= 32) /* wddm119 */
        q2q_wddm_event("wddm119_commit_pinned_source_format", STATUS_SUCCESS,
            ((ULONGLONG)arguments->AffectedVidPnSourceId << 32) | (ULONG)pinned->Format.Graphics.PixelFormat);
    if (NT_SUCCESS(status) && arguments->AffectedVidPnSourceId <= 1) { /* wddm115: no path -> that panel off */
        static volatile LONG commitPathEvents; /* wddm133 */
        if (InterlockedIncrement(&commitPathEvents) <= 192)
            q2q_wddm_event("wddm133_commit_source_path", STATUS_SUCCESS,
                ((ULONGLONG)(KeQueryInterruptTime() / 10000000ULL) << 32) | (arguments->AffectedVidPnSourceId << 8) |
                (pinned ? 1U : 0U));
        q2q_panel_reason(arguments->AffectedVidPnSourceId, 2, pinned == NULL);
        if (arguments->AffectedVidPnSourceId == 1 && pinned) { /* h4r6cv */
            InterlockedExchange(&Q2qCvFlipMs, 0);
            InterlockedExchange(&Q2qCvCommitMs, (LONG)(KeQueryInterruptTime() / 10000ULL));
        }
    }
    if (pinned) sourceInterface->pfnReleaseModeInfo(sourceSet, pinned);
    if (sourceSet) vidpn->pfnReleaseSourceModeSet(arguments->hFunctionalVidPn, sourceSet);
    return status;
}

/* May run at device interrupt level: plain stores only; the timer does the rest. */
static NTSTATUS APIENTRY q2q_disp_set_source_address(IN_CONST_HANDLE adapter,
    IN_CONST_PDXGKARG_SETVIDPNSOURCEADDRESS arguments)
{
    UNREFERENCED_PARAMETER(adapter);
    if (arguments->VidPnSourceId == 2 && Q2qExtOn) { /* h4: recorded, completed at the source 2 vsync tick */
        Q2qExtScanCur = (Q2Q_WA_ALLOC *)arguments->hAllocation;
        Q2qExtScanPa = arguments->PrimaryAddress;
        InterlockedIncrement(&Q2qExtScanSeq); /* h4 rev 3: q2q_ext_thread points DMA0 at it (the tick kicks it) */
        InterlockedExchange(&Q2qExtFlipPending, 1);
        if (InterlockedIncrement(&Q2qExtFlips) <= 6)
            q2q_ext_event("h4_ext_set_source_address_flags_seg_pa", STATUS_SUCCESS,
                ((ULONGLONG)arguments->Flags.Value << 48) | ((ULONGLONG)(arguments->PrimarySegment & 0xff) << 40) |
                ((ULONGLONG)arguments->PrimaryAddress.QuadPart & 0xffffffffffULL));
        return STATUS_SUCCESS;
    }
    if (arguments->VidPnSourceId == 1 && Q2qCovOn) { /* wddm74 */
        Q2qCovScanCur = (Q2Q_WA_ALLOC *)arguments->hAllocation;
        Q2qCovScanPa = arguments->PrimaryAddress;
        InterlockedIncrement(&Q2qCovScanSeq);
        InterlockedExchange(&Q2qCovFlipPending, 1);
        InterlockedIncrement(&Q2qCovFlips);
        if (!Q2qCvFlipMs) InterlockedCompareExchange(&Q2qCvFlipMs, (LONG)(KeQueryInterruptTime() / 10000ULL) | 1, 0); /* h4r6cv */
        return STATUS_SUCCESS;
    }
    Q2qDispScanCur = (Q2Q_WA_ALLOC *)arguments->hAllocation;
    Q2qDispScanPa = arguments->PrimaryAddress;
    InterlockedIncrement(&Q2qDispScanSeq);
    if (Q2qExtClone) InterlockedIncrement(&Q2qExtScanSeq); /* h4 rev 5: q2q_ext_thread shows it on the external too */
    InterlockedExchange(&Q2qDispFlipPending, 1);
    InterlockedIncrement(&Q2qDispFlips);
    q2q_disp_event(10, "wddm16_set_vidpn_source_address", STATUS_SUCCESS,
        ((ULONGLONG)arguments->Flags.Value << 48) | ((ULONGLONG)(arguments->PrimarySegment & 0xff) << 40) |
        ((ULONGLONG)arguments->PrimaryAddress.QuadPart & 0xffffffffffULL));
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY q2q_disp_set_source_visibility(IN_CONST_HANDLE adapter,
    IN_CONST_PDXGKARG_SETVIDPNSOURCEVISIBILITY arguments)
{
    UNREFERENCED_PARAMETER(adapter);
    if (arguments->VidPnSourceId == 2 && Q2qExtOn) { /* h4: nothing is scanned out for source 2 yet */
        InterlockedExchange(&Q2qExtVisible, arguments->Visible ? 1 : 0);
        if (arguments->Visible) InterlockedIncrement(&Q2qExtScanSeq); /* h4 rev 3 */
    } else if (arguments->VidPnSourceId == 1 && Q2qCovOn) { /* wddm74 */
        InterlockedExchange(&Q2qCovVisible, arguments->Visible ? 1 : 0);
        if (arguments->Visible) InterlockedIncrement(&Q2qCovScanSeq);
    } else {
    InterlockedExchange(&Q2qDispVisible, arguments->Visible ? 1 : 0);
    if (arguments->Visible) InterlockedIncrement(&Q2qDispScanSeq);
    if (arguments->Visible && Q2qExtClone) InterlockedIncrement(&Q2qExtScanSeq); /* h4 rev 5 */
    }
    q2q_disp_event(11, "wddm16_set_vidpn_source_visibility", STATUS_SUCCESS,
        ((ULONGLONG)arguments->VidPnSourceId << 32) | (arguments->Visible ? 1 : 0));
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY q2q_disp_is_supported_vidpn(IN_CONST_HANDLE adapter, INOUT_PDXGKARG_ISSUPPORTEDVIDPN arguments)
{
    const DXGK_VIDPN_INTERFACE *vidpn = NULL;
    const DXGK_VIDPNTOPOLOGY_INTERFACE *topologyInterface = NULL;
    D3DKMDT_HVIDPNTOPOLOGY topology = 0;
    const D3DKMDT_VIDPN_PRESENT_PATH *path = NULL, *next = NULL;
    NTSTATUS status;
    BOOLEAN supported = TRUE, has00 = FALSE, has02 = FALSE; /* h4 rev 5 */
    ULONGLONG plist = 0; /* h4 rev 3: byte n = source << 4 | target of path n */
    ULONG npaths = 0;
    UNREFERENCED_PARAMETER(adapter);
    /* wddm74: every path must be source N -> target N (the panels have their own pipes; no clone) */
    status = arguments->hDesiredVidPn ? Q2qWddmDxgk.DxgkCbQueryVidPnInterface(arguments->hDesiredVidPn,
        DXGK_VIDPN_INTERFACE_VERSION_V1, &vidpn) : STATUS_SUCCESS;
    if (NT_SUCCESS(status) && vidpn) status = vidpn->pfnGetTopology(arguments->hDesiredVidPn, &topology, &topologyInterface);
    if (NT_SUCCESS(status) && topologyInterface) {
        status = topologyInterface->pfnAcquireFirstPathInfo(topology, &path);
        while (status == STATUS_SUCCESS && path) {
            if (path->VidPnSourceId == 0 && path->VidPnTargetId == 2 && Q2qExtOn == 2) has02 = TRUE; /* h4 rev 5: clone of the inner source */
            else if (path->VidPnSourceId != path->VidPnTargetId || path->VidPnSourceId > (Q2qExtOn == 2 ? 2U : Q2qCovOn ? 1U : 0U)) supported = FALSE; /* h4b: 2 -> 2 */
            if (path->VidPnSourceId == 0 && path->VidPnTargetId == 0) has00 = TRUE;
            if (npaths < 7) plist |= (ULONGLONG)(((path->VidPnSourceId & 0xfU) << 4) | (path->VidPnTargetId & 0xfU)) << (8 * npaths); /* h4 rev 3 */
            ++npaths;
            status = topologyInterface->pfnAcquireNextPathInfo(topology, path, &next);
            topologyInterface->pfnReleasePathInfo(topology, path);
            path = status == STATUS_SUCCESS ? next : NULL;
        }
        if (path) topologyInterface->pfnReleasePathInfo(topology, path);
    }
    if (has02 && !has00) supported = FALSE; /* h4 rev 5: 0->2 only next to 0->0 */
    arguments->IsVidPnSupported = supported;
    if (Q2qExtOn) { /* h4 rev 3: every refusal, and every new accepted path list (count in bits 63:56) */
        ULONGLONG v = ((ULONGLONG)(npaths & 0xffU) << 56) | (plist & 0xffffffffffffffULL);
        ULONG b0 = (ULONG)(plist & 0xffU), b1 = (ULONG)((plist >> 8) & 0xffU), lo = b0 < b1 ? b0 : b1, hi = b0 < b1 ? b1 : b0;
        if (!supported && npaths == 2 && lo == 0x00 && hi == 0x01) InterlockedIncrement(&Q2qExtClone01); /* h4 rev 4: clone {0->0, 0->1} */
        else if (!supported && npaths == 2 && lo == 0x00 && hi == 0x21) InterlockedIncrement(&Q2qExtClone21); /* clone {0->0, 2->1} */
        else if (!supported) {
            if (InterlockedIncrement(&Q2qExtRefSup) <= 64) q2q_wddm_event("h4_ext_issupported_refused_n_paths", STATUS_NOT_SUPPORTED, v);
        } else if (v != Q2qExtLastSupOk && InterlockedIncrement(&Q2qExtOkSup) <= 64) {
            Q2qExtLastSupOk = v;
            q2q_wddm_event("h4_ext_issupported_ok_n_paths", STATUS_SUCCESS, v);
        }
    }
    q2q_disp_event(12, "wddm16_is_supported_vidpn", STATUS_SUCCESS, supported);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY q2q_disp_recommend_functional_vidpn(IN_CONST_HANDLE adapter,
    IN_CONST_PDXGKARG_RECOMMENDFUNCTIONALVIDPN_CONST arguments)
{
    UNREFERENCED_PARAMETER(adapter);
    UNREFERENCED_PARAMETER(arguments);
    q2q_disp_event(13, "wddm16_recommend_functional_vidpn", STATUS_GRAPHICS_NO_RECOMMENDED_FUNCTIONAL_VIDPN, 0);
    if (Q2qExtOn && InterlockedIncrement(&Q2qExtRecFuncRows) <= 8) /* h4 rev 4 */
        q2q_wddm_event("h4_ext_recommend_functional_vidpn", STATUS_GRAPHICS_NO_RECOMMENDED_FUNCTIONAL_VIDPN, 0);
    return STATUS_GRAPHICS_NO_RECOMMENDED_FUNCTIONAL_VIDPN;
}

static NTSTATUS APIENTRY q2q_disp_recommend_vidpn_topology(IN_CONST_HANDLE adapter,
    IN_CONST_PDXGKARG_RECOMMENDVIDPNTOPOLOGY_CONST arguments)
{
    UNREFERENCED_PARAMETER(adapter);
    if (Q2qExtOn && arguments && InterlockedIncrement(&Q2qExtRecTopoRows) <= 8) /* h4 rev 4 */
        q2q_wddm_event("h4_ext_recommend_topology_source_reason", STATUS_GRAPHICS_NO_RECOMMENDED_VIDPN_TOPOLOGY,
            ((ULONGLONG)arguments->VidPnSourceId << 32) | (ULONG)arguments->RequestReason);
    return STATUS_GRAPHICS_NO_RECOMMENDED_VIDPN_TOPOLOGY;
}

static NTSTATUS APIENTRY q2q_disp_update_active_path(IN_CONST_HANDLE adapter,
    IN_CONST_PDXGKARG_UPDATEACTIVEVIDPNPRESENTPATH_CONST arguments)
{
    UNREFERENCED_PARAMETER(adapter);
    UNREFERENCED_PARAMETER(arguments);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY q2q_disp_get_scan_line_ddi(IN_CONST_HANDLE adapter, INOUT_PDXGKARG_GETSCANLINE arguments)
{
    UNREFERENCED_PARAMETER(adapter);
    return q2q_disp_get_scan_line(arguments);
}

static NTSTATUS APIENTRY q2q_disp_stop_capture(IN_CONST_HANDLE adapter, IN_CONST_PDXGKARG_STOPCAPTURE arguments)
{
    UNREFERENCED_PARAMETER(adapter);
    UNREFERENCED_PARAMETER(arguments);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY q2q_disp_set_palette(IN_CONST_HANDLE adapter, IN_CONST_PDXGKARG_SETPALETTE arguments)
{
    UNREFERENCED_PARAMETER(adapter);
    UNREFERENCED_PARAMETER(arguments);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY q2q_disp_set_pointer_position(IN_CONST_HANDLE adapter,
    IN_CONST_PDXGKARG_SETPOINTERPOSITION arguments)
{
    UNREFERENCED_PARAMETER(adapter);
    UNREFERENCED_PARAMETER(arguments);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY q2q_disp_set_pointer_shape(IN_CONST_HANDLE adapter, IN_CONST_PDXGKARG_SETPOINTERSHAPE arguments)
{
    UNREFERENCED_PARAMETER(adapter);
    UNREFERENCED_PARAMETER(arguments);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY q2q_disp_query_vidpn_hw_capability(IN_CONST_HANDLE adapter,
    INOUT_PDXGKARG_QUERYVIDPNHWCAPABILITY arguments)
{
    UNREFERENCED_PARAMETER(adapter);
    RtlZeroMemory(&arguments->VidPnHWCaps, sizeof(arguments->VidPnHWCaps));
    return STATUS_SUCCESS;
}

static NTSTATUS q2q_disp_stop_and_release_post(PVOID context, D3DDDI_VIDEO_PRESENT_TARGET_ID target,
    PDXGK_DISPLAY_INFORMATION information)
{
    UNREFERENCED_PARAMETER(context);
    q2q_wddm_event("wddm16_stop_device_and_release_post", STATUS_SUCCESS, target);
    if (information) *information = Q2qDispPost;
    q2q_disp_stop();
    return STATUS_SUCCESS;
}

static NTSTATUS q2q_disp_system_display_enable(PVOID context, D3DDDI_VIDEO_PRESENT_TARGET_ID target,
    PDXGKARG_SYSTEM_DISPLAY_ENABLE_FLAGS flags, UINT *width, UINT *height, D3DDDIFORMAT *format)
{
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(target);
    UNREFERENCED_PARAMETER(flags);
    if (!Q2qDispFb) return STATUS_UNSUCCESSFUL;
    *width = Q2qDispPost.Width;
    *height = Q2qDispPost.Height;
    *format = D3DDDIFMT_X8R8G8B8;
    return STATUS_SUCCESS;
}

static VOID q2q_disp_system_display_write(PVOID context, PVOID source, UINT width, UINT height, UINT stride,
    UINT x, UINT y)
{
    UINT row;
    UNREFERENCED_PARAMETER(context);
    if (!Q2qDispFb || x >= Q2qDispPost.Width) return;
    if (x + width > Q2qDispPost.Width) width = Q2qDispPost.Width - x;
    for (row = 0; row < height && y + row < Q2qDispPost.Height; ++row)
        RtlCopyMemory(Q2qDispFb + (SIZE_T)(y + row) * Q2qDispPost.Pitch + (SIZE_T)x * 4,
            (PUCHAR)source + (SIZE_T)row * stride, (SIZE_T)width * 4);
}

static VOID q2q_disp_fill(DRIVER_INITIALIZATION_DATA *init)
{
    init->DxgkDdiIsSupportedVidPn = q2q_disp_is_supported_vidpn;
    init->DxgkDdiRecommendFunctionalVidPn = q2q_disp_recommend_functional_vidpn;
    init->DxgkDdiEnumVidPnCofuncModality = q2q_disp_enum_cofunc_modality;
    init->DxgkDdiSetVidPnSourceAddress = q2q_disp_set_source_address;
    init->DxgkDdiSetVidPnSourceVisibility = q2q_disp_set_source_visibility;
    init->DxgkDdiCommitVidPn = q2q_disp_commit_vidpn;
    init->DxgkDdiUpdateActiveVidPnPresentPath = q2q_disp_update_active_path;
    init->DxgkDdiRecommendMonitorModes = q2q_disp_recommend_monitor_modes;
    init->DxgkDdiRecommendVidPnTopology = q2q_disp_recommend_vidpn_topology;
    init->DxgkDdiGetScanLine = q2q_disp_get_scan_line_ddi;
    init->DxgkDdiStopCapture = q2q_disp_stop_capture;
    init->DxgkDdiSetPalette = q2q_disp_set_palette;
    init->DxgkDdiSetPointerPosition = q2q_disp_set_pointer_position;
    init->DxgkDdiSetPointerShape = q2q_disp_set_pointer_shape;
    init->DxgkDdiQueryVidPnHWCapability = q2q_disp_query_vidpn_hw_capability;
    init->DxgkDdiStopDeviceAndReleasePostDisplayOwnership = q2q_disp_stop_and_release_post;
    init->DxgkDdiSystemDisplayEnable = q2q_disp_system_display_enable;
    init->DxgkDdiSystemDisplayWrite = q2q_disp_system_display_write;
    init->DxgkDdiQueryInterface = q2q_br_query_interface; /* wddm58 */
}
