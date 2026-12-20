/* SPDX-License-Identifier: GPL-2.0-only
 * wddm136port_h4r6cv2 (2026-12-06): a Q2qCoverBr request with bit 9 (owner) while folded makes q2qfold the only source of the
 *   cover level until the unfold; Windows calls then set the inner level only (scripts/derive/make_wddm136port_h4r6cv2.py).
 * wddm136port_covbr: q2q_wddm_brightness3.inc + q2q_covbr_poll at the end: while folded (inner panel off, cover on) Windows has
 *   no brightness device, so q2qfold writes the level it wants for the cover (ambient light or the user level) into Parameters Q2qCoverBr
 *   and this applies it with q2q_br_set_cover. Nothing above changes.
 * wddm133: q2q_wddm_brightness2.inc + no WRDISBV to a panel that is off (the level is kept for its DCS 0x29) (scripts/derive/lid_swap_133.py).
 * wddm58: Windows brightness of the inner panel (DXGK_BRIGHTNESS_INTERFACE through DxgkDdiQueryInterface on the
 * internal VidPN target): 101 levels (0-100 %), a level sets WRDISBV (DCS 0x51, 11 bits on this S6E3XA2 panel, the
 * bootloader leaves 0x07ff) through the panel's gamma_mode2_normal command set over DSI0 (q2q_wddm_dsi_cmd2.inc), then
 * reads it back with DCS 0x52. Level 0 is clamped to 1 % (never a black panel). Calls are serialised by a mutex; the
 * DSI0 registers are mapped for each call. Windows' calls and the read-back values are recorded as events.
 */
/* wddm79 (q2q_wddm_brightness2.inc): the cover panel follows the same level. After the inner panel, the same flow on
 * DSI1 (qcom,mdss_dsi_ctrl1@ae96000, reg 0xae96000 0x400, live-twrp-bitj.dts l. 29920) with the cover panel's own
 * command set (ss_dsi_panel_S6E3FAB_AMB623ZF01_HD, l. 28611: level1_key_enable f0 5a 5a, gamma_mode2_normal_tx_cmds
 * 53 28 / b0 05 c6 / c6 16 00 / b0 0b 92 / 92 6f / b0 2d c6 / c6 19 / 51 <11-bit level> / f7 0f, level1_key_disable
 * f0 a5 a5), WRDISBV read back with DCS 0x52. Only when DSI1 is enabled (DSI_CTRL bit 0, the bootloader leaves the cover
 * running); a cover failure does not fail the Windows call (the inner panel decides). */
/* GUID_DEVINTERFACE_BRIGHTNESS {FDE5BBA4-B3F9-46FB-BDAA-0728CE3100B4} (ntddvdeo.h), defined here (no initguid unit). */
static const GUID Q2qBrGuid = { 0xfde5bba4, 0xb3f9, 0x46fb, { 0xbd, 0xaa, 0x07, 0x28, 0xce, 0x31, 0x00, 0xb4 } };
static KMUTEX Q2qBrLock;
static volatile LONG Q2qBrInit, Q2qBrCalls, Q2qBrFailures;
static UCHAR Q2qBrLevel = 100;

static ULONG q2q_br_set_level(UCHAR level)
{
    PHYSICAL_ADDRESS pa;
    ULONG value, sent = 0, back = 0;
    if (level < 1) level = 1;
    if (level > 100) level = 100;
    value = ((ULONG)level * 0x7ffU + 50U) / 100U;
    pa.QuadPart = 0x0AE94000LL;
    Q2qDsiCmdRegs = MmMapIoSpaceEx(pa, 0x400, PAGE_READWRITE | PAGE_NOCACHE);
    if (!Q2qDsiCmdRegs) return 0;
    if (Q2Q_DSI_R(0x004) & 1U) {
        static const UCHAR c00[] = { 0xf0, 0x5a, 0x5a };
        static const UCHAR c01[] = { 0xb0, 0x00, 0x0d, 0x66 };
        static const UCHAR c02[] = { 0x66, 0x60 };
        static const UCHAR c03[] = { 0x53, 0x28 };
        static const UCHAR c04[] = { 0xb0, 0x00, 0x09, 0xb1 };
        static const UCHAR c05[] = { 0xb1, 0x19 };
        static const UCHAR c06[] = { 0xb0, 0x00, 0x0e, 0x66 };
        static const UCHAR c07[] = { 0x66, 0x18 };
        static const UCHAR c09[] = { 0xf0, 0xa5, 0xa5 };
        UCHAR c08[3];
        c08[0] = 0x51;
        c08[1] = (UCHAR)((value >> 8) & 7);
        c08[2] = (UCHAR)(value & 0xff);
        if (q2q_dsi_write(c00, sizeof(c00))) ++sent;
        if (sent == 1 && q2q_dsi_write(c01, sizeof(c01))) ++sent;
        if (sent == 2 && q2q_dsi_write(c02, sizeof(c02))) ++sent;
        if (sent == 3 && q2q_dsi_write(c03, sizeof(c03))) ++sent;
        if (sent == 4 && q2q_dsi_write(c04, sizeof(c04))) ++sent;
        if (sent == 5 && q2q_dsi_write(c05, sizeof(c05))) ++sent;
        if (sent == 6 && q2q_dsi_write(c06, sizeof(c06))) ++sent;
        if (sent == 7 && q2q_dsi_write(c07, sizeof(c07))) ++sent;
        if (sent == 8 && q2q_dsi_write(c08, sizeof(c08))) ++sent;
        q2q_dsi_write(c09, sizeof(c09));
        if (q2q_dsi_send(0x37, 2, 0, NULL, 0, FALSE)) {
            Q2Q_DSI_W(0x1d0, 1);
            Q2Q_DSI_W(0x1d0, 0);
            if (q2q_dsi_send(0x06, 0x52, 0, NULL, 0, TRUE)) {
                KeStallExecutionProcessor(500);
                back = Q2Q_DSI_R(0x06c);
            }
        }
    }
    MmUnmapIoSpace(Q2qDsiCmdRegs, 0x400);
    Q2qDsiCmdRegs = NULL;
    q2q_wddm_event("wddm58_brightness_level_value_sent", sent == 9 ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL,
        ((ULONGLONG)level << 48) | ((ULONGLONG)value << 32) | sent);
    q2q_wddm_event("wddm58_brightness_readback_raw", STATUS_SUCCESS, back);
    return sent;
}

/* wddm79: the cover panel (DSI1) at the same level; returns the number of commands sent (11 = all). */
static ULONG q2q_br_set_cover(UCHAR level)
{
    PHYSICAL_ADDRESS pa;
    ULONG value, sent = 0, back = 0;
    if (level < 1) level = 1;
    if (level > 100) level = 100;
    value = ((ULONG)level * 0x7ffU + 50U) / 100U;
    pa.QuadPart = 0x0AE96000LL;
    Q2qDsiCmdRegs = MmMapIoSpaceEx(pa, 0x400, PAGE_READWRITE | PAGE_NOCACHE);
    if (!Q2qDsiCmdRegs) return 0;
    if (Q2Q_DSI_R(0x004) & 1U) {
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
        UCHAR k08[3];
        k08[0] = 0x51;
        k08[1] = (UCHAR)((value >> 8) & 7);
        k08[2] = (UCHAR)(value & 0xff);
        if (q2q_dsi_write(k00, sizeof(k00))) ++sent;
        if (sent == 1 && q2q_dsi_write(k01, sizeof(k01))) ++sent;
        if (sent == 2 && q2q_dsi_write(k02, sizeof(k02))) ++sent;
        if (sent == 3 && q2q_dsi_write(k03, sizeof(k03))) ++sent;
        if (sent == 4 && q2q_dsi_write(k04, sizeof(k04))) ++sent;
        if (sent == 5 && q2q_dsi_write(k05, sizeof(k05))) ++sent;
        if (sent == 6 && q2q_dsi_write(k06, sizeof(k06))) ++sent;
        if (sent == 7 && q2q_dsi_write(k07, sizeof(k07))) ++sent;
        if (sent == 8 && q2q_dsi_write(k08, sizeof(k08))) ++sent;
        if (sent == 9 && q2q_dsi_write(k09, sizeof(k09))) ++sent;
        if (q2q_dsi_write(k10, sizeof(k10)) && sent == 10) ++sent;
        if (q2q_dsi_send(0x37, 2, 0, NULL, 0, FALSE)) {
            Q2Q_DSI_W(0x1d0, 1);
            Q2Q_DSI_W(0x1d0, 0);
            if (q2q_dsi_send(0x06, 0x52, 0, NULL, 0, TRUE)) {
                KeStallExecutionProcessor(500);
                back = Q2Q_DSI_R(0x06c);
            }
        }
    }
    MmUnmapIoSpace(Q2qDsiCmdRegs, 0x400);
    Q2qDsiCmdRegs = NULL;
    q2q_wddm_event("wddm79_cover_brightness_level_value_sent", sent == 11 ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL,
        ((ULONGLONG)level << 48) | ((ULONGLONG)value << 32) | sent);
    q2q_wddm_event("wddm79_cover_brightness_readback_raw", STATUS_SUCCESS, back);
    return sent;
}

static VOID APIENTRY q2q_br_reference(PVOID context) { UNREFERENCED_PARAMETER(context); }
static VOID APIENTRY q2q_br_dereference(PVOID context) { UNREFERENCED_PARAMETER(context); }

static NTSTATUS APIENTRY q2q_br_get_possible(IN_CONST_PVOID context, IN ULONG bufferSize, OUT PUCHAR levelCount,
    OUT PUCHAR levels)
{
    ULONG i;
    UNREFERENCED_PARAMETER(context);
    if (!levelCount) return STATUS_INVALID_PARAMETER;
    *levelCount = 101;
    if (!levels) return STATUS_SUCCESS;
    if (bufferSize < 101) return STATUS_BUFFER_TOO_SMALL;
    for (i = 0; i <= 100; ++i) levels[i] = (UCHAR)i;
    return STATUS_SUCCESS;
}

/* wddm133: a panel turned off by the display include (brightness 0 + DCS 0x28; DCS 0x28 alone does not darken these
 * panels) must not get a Windows level: WRDISBV lights it again with the last image (the power button standby dims and
 * restores the level after the monitors were turned off). The level is kept; q2q_panel_dcs(0x29) sends it on power-on.
 * Q2qPanelIsOff is written by q2q_panel_apply under Q2qBrLock. */
static volatile LONG Q2qPanelIsOff[2];
static volatile LONG Q2qBrKeptEvents;
static volatile LONG Q2qCovBrOwn, Q2qCovBrOwnEvents; /* h4r6cv2: 1 = folded and q2qfold owns the cover level */
static NTSTATUS APIENTRY q2q_br_set(IN_CONST_PVOID context, IN UCHAR brightness)
{
    ULONG sent;
    UNREFERENCED_PARAMETER(context);
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !Q2qBrInit) return STATUS_INVALID_DEVICE_STATE;
    InterlockedIncrement(&Q2qBrCalls);
    KeWaitForSingleObject(&Q2qBrLock, Executive, KernelMode, FALSE, NULL);
    if (Q2qPanelIsOff[0]) sent = 9; /* wddm133: inner off: keep the level only */
    else sent = q2q_br_set_level(brightness);
    if (Q2qCovBrOwn && Q2qFoldState != 1) InterlockedExchange(&Q2qCovBrOwn, 0); /* h4r6cv2: unfolded: ownership ends */
    if (sent == 9 && !Q2qPanelIsOff[1] && !Q2qCovBrOwn) q2q_br_set_cover(brightness); /* wddm79; wddm133: not while the cover is off; h4r6cv2: not while q2qfold owns it */
    if ((Q2qPanelIsOff[0] || Q2qPanelIsOff[1]) && InterlockedIncrement(&Q2qBrKeptEvents) <= 64)
        q2q_wddm_event("wddm133_brightness_kept_panel_off", STATUS_SUCCESS,
            ((ULONGLONG)(KeQueryInterruptTime() / 10000000ULL) << 32) | ((ULONG)brightness << 8) |
            (Q2qPanelIsOff[0] ? 1U : 0U) | (Q2qPanelIsOff[1] ? 2U : 0U));
    if (sent == 9) Q2qBrLevel = brightness > 100 ? 100 : brightness;
    else InterlockedIncrement(&Q2qBrFailures);
    KeReleaseMutex(&Q2qBrLock, FALSE);
    return sent == 9 ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

static NTSTATUS APIENTRY q2q_br_get(IN_CONST_PVOID context, OUT PUCHAR brightness)
{
    UNREFERENCED_PARAMETER(context);
    if (!brightness) return STATUS_INVALID_PARAMETER;
    *brightness = Q2qBrLevel;
    return STATUS_SUCCESS;
}

/* DxgkDdiStartDevice (display start), before any query. */
static VOID q2q_br_init(VOID)
{
    KeInitializeMutex(&Q2qBrLock, 0);
    InterlockedExchange(&Q2qBrInit, 1);
}

/* DxgkDdiQueryInterface. */
static NTSTATUS APIENTRY q2q_br_query_interface(IN_CONST_PVOID adapter, IN_PQUERY_INTERFACE query)
{
    DXGK_BRIGHTNESS_INTERFACE *out;
    UNREFERENCED_PARAMETER(adapter);
    if (!query || !query->InterfaceType) return STATUS_NOT_SUPPORTED;
    if (!IsEqualGUID(query->InterfaceType, &Q2qBrGuid)) {
        q2q_wddm_event("wddm58_query_interface_other", STATUS_NOT_SUPPORTED, query->Version);
        return STATUS_NOT_SUPPORTED;
    }
    if (query->Version != DXGK_BRIGHTNESS_INTERFACE_VERSION_1 || query->Size < sizeof(DXGK_BRIGHTNESS_INTERFACE) ||
            !query->Interface) {
        q2q_wddm_event("wddm58_brightness_interface_refused_version_size", STATUS_NOT_SUPPORTED,
            ((ULONGLONG)query->Version << 32) | query->Size);
        return STATUS_NOT_SUPPORTED;
    }
    out = (DXGK_BRIGHTNESS_INTERFACE *)query->Interface;
    out->Size = sizeof(*out);
    out->Version = DXGK_BRIGHTNESS_INTERFACE_VERSION_1;
    out->Context = NULL;
    out->InterfaceReference = q2q_br_reference;
    out->InterfaceDereference = q2q_br_dereference;
    out->GetPossibleBrightness = q2q_br_get_possible;
    out->SetBrightness = q2q_br_set;
    out->GetBrightness = q2q_br_get;
    q2q_wddm_event("wddm58_brightness_interface_given", STATUS_SUCCESS, query->Size);
    return STATUS_SUCCESS;
}

/* covbr (2026-11-29): DWORD Q2qCoverBr in the miniport's Parameters key, written by q2qfold while folded: bits 31:16 sequence,
 * bit 8 enable, bits 6:0 level 1..100. The value seen at the first read is a baseline only (a value of an earlier boot is never
 * applied). A NEW sequence is applied once with q2q_br_set_cover, under Q2qBrLock, only while the inner panel is off and the
 * cover is on (folded); otherwise it is dropped (journal applied=0). DCVS thread, PASSIVE_LEVEL, ~512 ms. */
static ULONG Q2qCovBrSeq;
static BOOLEAN Q2qCovBrBaseline;
static volatile LONG Q2qCovBrEvents;
static VOID q2q_covbr_poll(VOID)
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\Q2qA660Pnp\\Parameters");
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"Q2qCoverBr");
    OBJECT_ATTRIBUTES oa;
    HANDLE key;
    ULONG raw[(sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 16) / sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)raw;
    ULONG len = 0, v = 0, sent = 0, applied = 0;
    UCHAR level;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !Q2qBrInit) return;
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &oa))) {
        if (NT_SUCCESS(ZwQueryValueKey(key, &name, KeyValuePartialInformation, info, sizeof(raw), &len)) &&
                info->Type == REG_DWORD && info->DataLength == sizeof(ULONG))
            v = *(ULONG UNALIGNED *)info->Data;
        ZwClose(key);
    }
    if (Q2qCovBrOwn && Q2qFoldState != 1) { /* h4r6cv2 */
        InterlockedExchange(&Q2qCovBrOwn, 0);
        if (InterlockedIncrement(&Q2qCovBrOwnEvents) <= 64) q2q_wddm_event("cv2_cover_brightness_owner", STATUS_SUCCESS, 0);
    }
    if (!Q2qCovBrBaseline) { Q2qCovBrBaseline = TRUE; Q2qCovBrSeq = v >> 16; return; }
    if (!(v & 0x100U) || (v >> 16) == Q2qCovBrSeq) return;
    Q2qCovBrSeq = v >> 16;
    level = (UCHAR)(v & 0x7fU);
    if (level >= 1 && level <= 100) {
        KeWaitForSingleObject(&Q2qBrLock, Executive, KernelMode, FALSE, NULL);
        if (Q2qPanelIsOff[0] && !Q2qPanelIsOff[1]) { sent = q2q_br_set_cover(level); applied = 1; }
        if ((v & 0x200U) && Q2qFoldState == 1 && !Q2qCovBrOwn) { /* h4r6cv2 */
            InterlockedExchange(&Q2qCovBrOwn, 1);
            if (InterlockedIncrement(&Q2qCovBrOwnEvents) <= 64) q2q_wddm_event("cv2_cover_brightness_owner", STATUS_SUCCESS, 1);
        }
        KeReleaseMutex(&Q2qBrLock, FALSE);
    }
    if (InterlockedIncrement(&Q2qCovBrEvents) <= 256)
        q2q_wddm_event("covbr_cover_level_request", applied && sent == 11 ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL,
            ((ULONGLONG)(KeQueryInterruptTime() / 10000000ULL) << 32) | ((v >> 16) << 16) | (applied << 8) | level);
}
