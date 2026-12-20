/*
 * odinrpmh.c -- Minimal ARM64 kernel driver to read/program the SM8350 apps_rsc
 * RPMh TCS registers (drv-2 @ 0x18220000, TCS base +0xd00), used to cast the
 * proxy ARC votes (mx.lvl/lcx.lvl/xo.lvl) that Linux's subsys-pil-tz performs
 * before releasing ADSP from reset.
 *
 * Device:   \Device\OdinRpmh  (symlink \DosDevices\OdinRpmh)
 * IOCTLs (buffered):
 *   0x80002000  READLOG : copy kernel text log to output buffer
 *   0x80002010  DUMP    : dump RSC config + TCS0/TCS1 registers into log
 *   0x80002014  VOTE    : input {u32 addr; u32 data;} -> active-only TCS write
 */
#include "wdm_min.h"

typedef char CHAR;

#define IOCTL_ODINRPMH_READLOG 0x80002000u
#define IOCTL_ODINRPMH_DUMP    0x80002010u
#define IOCTL_ODINRPMH_VOTE    0x80002014u

#define IRP_MJ_CLEANUP          0x12
#define FILE_DEVICE_UNKNOWN     0x00000022u
#define DO_BUFFERED_IO          0x00000004u
#define DO_DEVICE_INITIALIZING  0x00000080u

DLLIMP NTSTATUS IoCreateDevice(PDRIVER_OBJECT DriverObject, ULONG DeviceExtensionSize,
                               PUNICODE_STRING DeviceName, ULONG DeviceType,
                               ULONG DeviceCharacteristics, BOOLEAN Exclusive,
                               PDEVICE_OBJECT *DeviceObject);
DLLIMP VOID     IoDeleteDevice(PDEVICE_OBJECT DeviceObject);
DLLIMP NTSTATUS IoCreateSymbolicLink(PUNICODE_STRING SymbolicLinkName, PUNICODE_STRING DeviceName);
DLLIMP NTSTATUS IoDeleteSymbolicLink(PUNICODE_STRING SymbolicLinkName);

/* ---- RSC hardware layout (SM8350 apps_rsc, drv-2, tcs-offset 0xd00) ---- */
#define RSC_PHYS        0x18220000ULL
#define RSC_SIZE        0x10000u
#define TCS_BASE_OFF    0xD00u
#define TCS_STRIDE      672u
#define TCS_COUNT       2u            /* ACTIVE_TCS = 2 */

#define REG_DRV_SOLVER_CONFIG     0x04u
#define REG_DRV_PRNT_CHLD_CONFIG  0x0Cu
#define REG_IRQ_ENABLE            0x00u
#define REG_IRQ_STATUS            0x04u
#define REG_IRQ_CLEAR             0x08u

#define TCS_CMD_WAIT_FOR_CMPL     0x10u
#define TCS_CONTROL               0x14u
#define TCS_STATUS                0x18u
#define TCS_CMD_ENABLE            0x1Cu

#define TCS_CMD_MSGID             0x30u
#define TCS_CMD_ADDR              0x34u
#define TCS_CMD_DATA              0x38u
#define TCS_CMD_STATUS            0x3Cu
#define TCS_CMD_RESP_DATA         0x40u
#define TCS_CMD_STRIDE            20u

#define TCS_AMC_MODE_ENABLE       (1u << 16)
#define TCS_AMC_MODE_TRIGGER      (1u << 24)
#define CMD_MSGID_LEN             8u
#define CMD_MSGID_RESP_REQ        (1u << 8)
#define CMD_MSGID_WRITE           (1u << 16)
#define CMD_STATUS_ISSUED         (1u << 8)
#define CMD_STATUS_COMPL          (1u << 16)

#define LOG_CAP 16384
static CHAR g_Log[LOG_CAP];
static ULONG g_LogLen = 0;
static KSPIN_LOCK g_LogLock;
static PDEVICE_OBJECT g_DevObj = NULL;
static volatile UCHAR *g_Rsc = NULL;

static VOID MemZero(PVOID dst, SIZE_T n) {
    PUCHAR p = (PUCHAR)dst;
    for (SIZE_T i = 0; i < n; ++i) p[i] = 0;
}
static VOID MemCopy(PVOID dst, const VOID *src, SIZE_T n) {
    PUCHAR d = (PUCHAR)dst;
    const UCHAR *s = (const UCHAR *)src;
    for (SIZE_T i = 0; i < n; ++i) d[i] = s[i];
}

static VOID LogAppendRaw(const CHAR *s, ULONG n) {
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_LogLock);
    if (g_LogLen + n < LOG_CAP - 1) {
        MemCopy(g_Log + g_LogLen, s, n);
        g_LogLen += n;
        g_Log[g_LogLen] = '\0';
    }
    KeReleaseSpinLock(&g_LogLock, irql);
}
static ULONG FmtHex64(CHAR *dst, ULONGLONG v, int nibs) {
    for (int i = nibs - 1; i >= 0; --i) {
        ULONG nib = (ULONG)((v >> (i * 4)) & 0xF);
        *dst++ = (CHAR)(nib < 10 ? '0' + nib : 'A' + nib - 10);
    }
    return (ULONG)nibs;
}
static ULONG FmtStr(CHAR *dst, const CHAR *s) {
    ULONG n = 0;
    while (*s) dst[n++] = *s++;
    return n;
}
static VOID LogLine(const CHAR *msg) {
    CHAR buf[256];
    ULONG n = FmtStr(buf, msg);
    buf[n++] = '\r';
    buf[n++] = '\n';
    LogAppendRaw(buf, n);
}
static VOID LogKV(const CHAR *tag, ULONGLONG v) {
    CHAR buf[160];
    ULONG n = 0;
    n += FmtStr(buf + n, tag);
    n += FmtStr(buf + n, "=0x");
    n += FmtHex64(buf + n, v, 16);
    buf[n++] = '\r';
    buf[n++] = '\n';
    LogAppendRaw(buf, n);
}
static VOID LogKVD(const CHAR *tag, ULONG v) {
    CHAR buf[128];
    ULONG n = 0;
    n += FmtStr(buf + n, tag);
    n += FmtStr(buf + n, "=0x");
    n += FmtHex64(buf + n, (ULONGLONG)v, 8);
    buf[n++] = '\r';
    buf[n++] = '\n';
    LogAppendRaw(buf, n);
}

/* ---- MMIO helpers ---- */
static inline VOID Dsb(void) {
    __asm__ __volatile__("dsb sy" ::: "memory");
}
static inline ULONG Rd32(volatile UCHAR *base, ULONG off) {
    Dsb();
    ULONG v = *(volatile ULONG *)(base + off);
    Dsb();
    return v;
}
static inline VOID Wr32(volatile UCHAR *base, ULONG off, ULONG v) {
    *(volatile ULONG *)(base + off) = v;
    Dsb();
}

static BOOLEAN EnsureRsc(void) {
    if (g_Rsc) return TRUE;
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)RSC_PHYS;
    PVOID p = MmMapIoSpaceEx(pa, RSC_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (!p) {
        LogLine("MAP_FAIL");
        return FALSE;
    }
    g_Rsc = (volatile UCHAR *)p;
    LogKV("MAP_VA", (ULONGLONG)(ULONG_PTR)p);
    return TRUE;
}

static VOID DumpRsc(void) {
    if (!EnsureRsc()) return;
    volatile UCHAR *b = g_Rsc;
    ULONG solver = Rd32(b, REG_DRV_SOLVER_CONFIG);
    ULONG cfg = Rd32(b, REG_DRV_PRNT_CHLD_CONFIG);
    LogKVD("RSC_SOLVER", solver);
    LogKVD("RSC_CFG", cfg);
    LogKVD("RSC_MAXTCS2", (cfg >> 12) & 0x3Fu);   /* DRV_NUM_TCS_SHIFT(6)*drv_id(2) */
    LogKVD("RSC_NCPT", (cfg >> 27) & 0x1Fu);
    volatile UCHAR *tb = b + TCS_BASE_OFF;
    LogKVD("IRQ_EN", Rd32(tb, REG_IRQ_ENABLE));
    LogKVD("IRQ_ST", Rd32(tb, REG_IRQ_STATUS));
    for (ULONG t = 0; t < TCS_COUNT; ++t) {
        volatile UCHAR *tc = tb + TCS_STRIDE * t;
        if (t == 0) {
            LogKVD("T0_WFC",  Rd32(tc, TCS_CMD_WAIT_FOR_CMPL));
            LogKVD("T0_CTRL", Rd32(tc, TCS_CONTROL));
            LogKVD("T0_STAT", Rd32(tc, TCS_STATUS));
            LogKVD("T0_EN",   Rd32(tc, TCS_CMD_ENABLE));
            LogKVD("T0_C0_MSGID", Rd32(tc, TCS_CMD_MSGID));
            LogKVD("T0_C0_ADDR",  Rd32(tc, TCS_CMD_ADDR));
            LogKVD("T0_C0_DATA",  Rd32(tc, TCS_CMD_DATA));
            LogKVD("T0_C0_STS",   Rd32(tc, TCS_CMD_STATUS));
        } else {
            LogKVD("T1_WFC",  Rd32(tc, TCS_CMD_WAIT_FOR_CMPL));
            LogKVD("T1_CTRL", Rd32(tc, TCS_CONTROL));
            LogKVD("T1_STAT", Rd32(tc, TCS_STATUS));
            LogKVD("T1_EN",   Rd32(tc, TCS_CMD_ENABLE));
            LogKVD("T1_C0_MSGID", Rd32(tc, TCS_CMD_MSGID));
            LogKVD("T1_C0_ADDR",  Rd32(tc, TCS_CMD_ADDR));
            LogKVD("T1_C0_DATA",  Rd32(tc, TCS_CMD_DATA));
            LogKVD("T1_C0_STS",   Rd32(tc, TCS_CMD_STATUS));
        }
    }
}

static BOOLEAN WrSync(volatile UCHAR *base, ULONG off, ULONG v) {
    Wr32(base, off, v);
    for (ULONG i = 0; i < 2000; ++i) {
        if (Rd32(base, off) == v) return TRUE;
        KeStallExecutionProcessor(1);
    }
    return FALSE;
}

static NTSTATUS DoVote(ULONG addr, ULONG data) {
    if (!EnsureRsc()) return STATUS_UNSUCCESSFUL;
    volatile UCHAR *tb = g_Rsc + TCS_BASE_OFF;
    ULONG pick = 0xFFFFFFFFu, fallback = 0xFFFFFFFFu;
    for (ULONG t = 0; t < TCS_COUNT; ++t) {
        volatile UCHAR *tc = tb + TCS_STRIDE * t;
        ULONG en = Rd32(tc, TCS_CMD_ENABLE);
        ULONG st = Rd32(tc, TCS_STATUS);
        if (en == 0) {
            if (st != 0) { pick = t; break; }
            if (fallback == 0xFFFFFFFFu) fallback = t;
        }
    }
    if (pick == 0xFFFFFFFFu) pick = fallback;
    if (pick == 0xFFFFFFFFu) {
        LogLine("VOTE_NO_FREE_TCS");
        return STATUS_UNSUCCESSFUL;
    }
    ULONG t = pick;
    volatile UCHAR *tc = tb + TCS_STRIDE * t;
    ULONG irqen_save = Rd32(tb, REG_IRQ_ENABLE);
    LogKVD("VOTE_TCS", t);
    LogKVD("VOTE_ADDR", addr);
    LogKVD("VOTE_DATA", data);
    LogKVD("V_PRE_CTRL", Rd32(tc, TCS_CONTROL));
    LogKVD("V_PRE_STAT", Rd32(tc, TCS_STATUS));
    LogKVD("V_PRE_EN", Rd32(tc, TCS_CMD_ENABLE));
    LogKVD("V_PRE_IRQEN", irqen_save);
    LogKVD("V_PRE_IRQST", Rd32(tb, REG_IRQ_STATUS));

    /* silence interrupts during our transaction */
    Wr32(tb, REG_IRQ_ENABLE, 0);
    Wr32(tc, TCS_CMD_ENABLE, 0);

    ULONG msgid = CMD_MSGID_LEN | CMD_MSGID_RESP_REQ | CMD_MSGID_WRITE; /* 0x10108 */
    Wr32(tc, TCS_CMD_MSGID, msgid);
    Wr32(tc, TCS_CMD_ADDR, addr);
    Wr32(tc, TCS_CMD_DATA, data);
    Wr32(tc, TCS_CMD_ENABLE, 1u);

    ULONG ctrl = Rd32(tc, TCS_CONTROL);
    BOOLEAN syncok = TRUE;
    ctrl &= ~TCS_AMC_MODE_TRIGGER;
    syncok = WrSync(tc, TCS_CONTROL, ctrl) && syncok;
    ctrl &= ~TCS_AMC_MODE_ENABLE;
    syncok = WrSync(tc, TCS_CONTROL, ctrl) && syncok;
    syncok = WrSync(tc, TCS_CONTROL, TCS_AMC_MODE_ENABLE) && syncok;
    Wr32(tc, TCS_CONTROL, TCS_AMC_MODE_ENABLE | TCS_AMC_MODE_TRIGGER);
    LogKVD("V_SYNCOK", syncok ? 1u : 0u);

    ULONG sts = 0;
    ULONG it = 0;
    BOOLEAN done = FALSE;
    for (it = 0; it < 20000u; ++it) {
        sts = Rd32(tc, TCS_CMD_STATUS);
        if ((sts & CMD_STATUS_ISSUED) && (sts & CMD_STATUS_COMPL)) {
            done = TRUE;
            break;
        }
        KeStallExecutionProcessor(50);
    }
    LogKVD("V_DONE", done ? 1u : 0u);
    LogKVD("V_ITERS", it);
    LogKVD("V_STS", sts);
    LogKVD("V_CTRL", Rd32(tc, TCS_CONTROL));
    LogKVD("V_STAT", Rd32(tc, TCS_STATUS));
    LogKVD("V_EN", Rd32(tc, TCS_CMD_ENABLE));
    LogKVD("V_IRQST", Rd32(tb, REG_IRQ_STATUS));

    Wr32(tc, TCS_CMD_ENABLE, 0);
    Wr32(tb, REG_IRQ_CLEAR, (1u << t));
    Wr32(tb, REG_IRQ_ENABLE, irqen_save);
    if (done) KeStallExecutionProcessor(1000);
    return done ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

static NTSTATUS DispatchCreateClose(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    (void)DeviceObject;
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS DispatchDefault(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    (void)DeviceObject;
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS DispatchIoctl(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG inLen = sp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG outLen = sp->Parameters.DeviceIoControl.OutputBufferLength;
    (void)DeviceObject;

    if (code == IOCTL_ODINRPMH_READLOG) {
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_LogLock);
        ULONG copyLen = 0;
        if (Irp->AssociatedIrp.SystemBuffer && outLen > 0) {
            copyLen = (g_LogLen < outLen) ? g_LogLen : outLen;
            if (copyLen > 0) MemCopy(Irp->AssociatedIrp.SystemBuffer, g_Log, copyLen);
        }
        KeReleaseSpinLock(&g_LogLock, irql);
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = copyLen;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }
    if (code == IOCTL_ODINRPMH_DUMP) {
        LogLine("--- DUMP ---");
        DumpRsc();
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }
    if (code == IOCTL_ODINRPMH_VOTE) {
        NTSTATUS st = STATUS_INVALID_PARAMETER;
        if (Irp->AssociatedIrp.SystemBuffer && inLen >= 8) {
            const ULONG *p = (const ULONG *)Irp->AssociatedIrp.SystemBuffer;
            ULONG addr = p[0];
            ULONG data = p[1];
            LogLine("--- VOTE ---");
            st = DoVote(addr, data);
        } else {
            LogLine("VOTE_BAD_INPUT");
        }
        LogKVD("VOTE_RET", (ULONG)st);
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }
    LogKVD("IOCTL_UNKNOWN", code);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static VOID DriverUnload(PDRIVER_OBJECT DriverObject) {
    UNICODE_STRING sym;
    (void)DriverObject;
    if (g_Rsc) {
        MmUnmapIoSpace((PVOID)g_Rsc, RSC_SIZE);
        g_Rsc = NULL;
    }
    RtlInitUnicodeString(&sym, L"\\DosDevices\\OdinRpmh");
    IoDeleteSymbolicLink(&sym);
    if (g_DevObj) {
        IoDeleteDevice(g_DevObj);
        g_DevObj = NULL;
    }
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    UNICODE_STRING devName, symName;
    NTSTATUS st;
    (void)RegistryPath;

    MemZero(g_Log, sizeof(g_Log));
    g_LogLen = 0;
    KeInitializeSpinLock(&g_LogLock);
    LogLine("odinrpmh v1 DriverEntry");

    for (ULONG i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; ++i) {
        DriverObject->MajorFunction[i] = DispatchDefault;
    }
    DriverObject->MajorFunction[IRP_MJ_CREATE] = DispatchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = DispatchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = DispatchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = DispatchIoctl;
    DriverObject->DriverUnload = DriverUnload;

    RtlInitUnicodeString(&devName, L"\\Device\\OdinRpmh");
    RtlInitUnicodeString(&symName, L"\\DosDevices\\OdinRpmh");
    st = IoCreateDevice(DriverObject, 0, &devName, FILE_DEVICE_UNKNOWN, 0, FALSE, &g_DevObj);
    if (!NT_SUCCESS(st)) {
        LogKVD("IoCreateDevice_FAIL", (ULONG)st);
        return STATUS_SUCCESS;
    }
    st = IoCreateSymbolicLink(&symName, &devName);
    if (!NT_SUCCESS(st)) {
        LogKVD("IoCreateSymLink_FAIL", (ULONG)st);
    }
    g_DevObj->Flags |= DO_BUFFERED_IO;
    g_DevObj->Flags &= ~DO_DEVICE_INITIALIZING;
    LogLine("odinrpmh \\Device\\OdinRpmh ready");
    return STATUS_SUCCESS;
}
