/*
 * odinpep.c -- Standard WDM PnP driver for ACPI\QCOM1A17 (PEP0) +
 * \Device\QCOM_PEPDriver stub for Xiaomi MIX 4 (odin, SM8350) GPU bring-up.
 *
 * Self-contained ARM64 KM driver (zero external WDK dependency).
 *
 * Responsibilities:
 *   1. Control device \Device\QCOM_PEPDriver (+ \DosDevices\QCOM_PEPDriver)
 *      for qcdxkm8350.sys QUERY_INTERFACE + user-mode IOCTL_ODINPEP_READLOG.
 *   2. Standard WDM AddDevice / PnP / Power FDO when bound to ACPI\QCOM1A17:
 *      - Satisfies ACPI _DEP on \_SB.PEP0 for GPU0, SMMU, PIL, PMIC alarms.
 *      - Registers and enables {55BECA03-BA2C-4FBC-9EFC-EE8ECA56F0C7} on the
 *        real ACPI PDO so qcsmmu8350 / qcscm / qci2c / qcuart open our FDO.
 *   3. Captures qcdxkm8350.sys Channel-0 error ring and logs every CREATE,
 *      QUERY_INTERFACE, IOCTL, and callback safely into a 32 KB NonPaged log.
 */
#include "wdm_min.h"

typedef char CHAR;
typedef struct _GUID {
    ULONG Data1;
    USHORT Data2;
    USHORT Data3;
    UCHAR Data4[8];
} GUID;

typedef VOID (*PINTERFACE_REFERENCE)(PVOID Context);
typedef VOID (*PINTERFACE_DEREFERENCE)(PVOID Context);

typedef struct _INTERFACE {
    USHORT Size;
    USHORT Version;
    PVOID Context;
    PINTERFACE_REFERENCE InterfaceReference;
    PINTERFACE_DEREFERENCE InterfaceDereference;
} INTERFACE, *PINTERFACE;

typedef struct _QI_PARAMS {
    const GUID *InterfaceType;
    USHORT Size;
    USHORT Version;
    PINTERFACE Interface;
    PVOID InterfaceSpecificData;
} QI_PARAMS;

_Static_assert(sizeof(INTERFACE) == 0x20, "INTERFACE size");
_Static_assert(offsetof(QI_PARAMS, Interface) == 0x10, "QI_PARAMS.Interface offset");

#define IRP_MJ_CLEANUP          0x12
#define IRP_MN_QUERY_INTERFACE  0x08
#define FILE_DEVICE_UNKNOWN     0x00000022u
#define DO_BUFFERED_IO          0x00000004u
#define DO_DEVICE_INITIALIZING  0x00000080u
#define DO_POWER_PAGABLE        0x00002000u
#define SL_INVOKE_ON_SUCCESS    0x40u
#define SL_INVOKE_ON_ERROR      0x80u
#define SL_INVOKE_ON_CANCEL     0x20u
#define STATUS_MORE_PROCESSING_REQUIRED ((NTSTATUS)0xC0000016L)

#define IOCTL_ODINPEP_READLOG   0x80002000u

typedef struct _ANSI_STRING {
    USHORT Length;
    USHORT MaximumLength;
    CHAR *Buffer;
} ANSI_STRING, *PANSI_STRING;

typedef VOID (*PDEBUG_PRINT_CALLBACK)(PANSI_STRING Output, ULONG ComponentId, ULONG Level);

DLLIMP NTSTATUS IoCreateDevice(PDRIVER_OBJECT DriverObject, ULONG DeviceExtensionSize,
                               PUNICODE_STRING DeviceName, ULONG DeviceType,
                               ULONG DeviceCharacteristics, BOOLEAN Exclusive,
                               PDEVICE_OBJECT *DeviceObject);
DLLIMP VOID     IoDeleteDevice(PDEVICE_OBJECT DeviceObject);
DLLIMP PDEVICE_OBJECT IoAttachDeviceToDeviceStack(PDEVICE_OBJECT SourceDevice, PDEVICE_OBJECT TargetDevice);
DLLIMP VOID     IoDetachDevice(PDEVICE_OBJECT TargetDevice);
DLLIMP NTSTATUS IoCreateSymbolicLink(PUNICODE_STRING SymbolicLinkName, PUNICODE_STRING DeviceName);
DLLIMP NTSTATUS IoDeleteSymbolicLink(PUNICODE_STRING SymbolicLinkName);
DLLIMP NTSTATUS IoRegisterDeviceInterface(PDEVICE_OBJECT PhysicalDeviceObject,
                                          const GUID *InterfaceClassGuid,
                                          PUNICODE_STRING ReferenceString,
                                          PUNICODE_STRING SymbolicLinkName);
DLLIMP NTSTATUS IoSetDeviceInterfaceState(PUNICODE_STRING SymbolicLinkName, BOOLEAN Enable);
DLLIMP VOID     PoStartNextPowerIrp(PIRP Irp);
DLLIMP NTSTATUS PoCallDriver(PDEVICE_OBJECT DeviceObject, PIRP Irp);
DLLIMP VOID     RtlFreeUnicodeString(PUNICODE_STRING UnicodeString);
DLLIMP NTSTATUS DbgSetDebugPrintCallback(PDEBUG_PRINT_CALLBACK DebugPrintCallback, BOOLEAN Enable);
DLLIMP NTSTATUS PoFxRegisterPluginEx(PVOID PepInformation, ULONGLONG Flags, PVOID KernelInformation);
DLLIMP KIRQL    KeGetCurrentIrql(VOID);

typedef struct _FDO_EXT {
    ULONG Magic;
    PDEVICE_OBJECT Pdo;
    PDEVICE_OBJECT Lower;
    UNICODE_STRING SymLink;
    UNICODE_STRING SymLinkIcb;
    UNICODE_STRING SymLinkRes;
} FDO_EXT, *PFDO_EXT;

#define FDO_MAGIC 0x50455046u /* 'PEPF' */

/* {55BECA03-BA2C-4FBC-9EFC-EE8ECA56F0C7} -- Qualcomm PEP Device Interface GUID */
static const GUID GUID_QCOM_PEP_INTERFACE = {
    0x55BECA03u, 0xBA2Cu, 0x4FBCu, {0x9Eu, 0xFCu, 0xEEu, 0x8Eu, 0xCAu, 0x56u, 0xF0u, 0xC7u}
};

/* {99F8BBDB-5B65-444B-ADBE-5B87EFEDD76C} -- Qualcomm PEP ICB/DCVS Interface GUID */
static const GUID GUID_QCOM_PEP_ICB = {
    0x99F8BBDBu, 0x5B65u, 0x444Bu, {0xADu, 0xBEu, 0x5Bu, 0x87u, 0xEFu, 0xEDu, 0xD7u, 0x6Cu}
};

/* {FF4F9890-6DA8-4BEB-A515-FCA745286F3D} -- Qualcomm PEP AOP GPU ACD QMP Interface GUID */
static const GUID GUID_QCOM_PEP_ACD = {
    0xFF4F9890u, 0x6DA8u, 0x4BEBu, {0xA5u, 0x15u, 0xFCu, 0xA7u, 0x45u, 0x28u, 0x6Fu, 0x3Du}
};

/* {A0E1DD36-DFB9-4C0E-BBAA-78F0746BE181} -- Qualcomm PEP ACD ASL resource Interface GUID */
static const GUID GUID_QCOM_PEP_RES = {
    0xA0E1DD36u, 0xDFB9u, 0x4C0Eu, {0xBBu, 0xAAu, 0x78u, 0xF0u, 0x74u, 0x6Bu, 0xE1u, 0x81u}
};

/* Anchor for .reloc emission */
PVOID g_RelocAnchor = (PVOID)&g_RelocAnchor;

#define LOG_CAP 32768
static CHAR g_Log[LOG_CAP];
static ULONG g_LogLen = 0;
static KSPIN_LOCK g_LogLock;
#define HI_LOG_CAP 8192
static CHAR g_HiLog[HI_LOG_CAP];
static volatile ULONG g_HiLogLen = 0;
static VOID MemCopy(PVOID dst, const VOID *src, SIZE_T n) __attribute__((noinline));
static VOID HiLogAppend(const CHAR *s, ULONG n) {
    if (n == 0 || n > HI_LOG_CAP) n = (n > HI_LOG_CAP) ? HI_LOG_CAP : n;
    if (n == 0) return;
    ULONG off = __atomic_fetch_add(&g_HiLogLen, n, __ATOMIC_RELAXED);
    if (off >= HI_LOG_CAP) return;
    ULONG room = HI_LOG_CAP - off;
    ULONG cpy = (n < room) ? n : room;
    MemCopy(g_HiLog + off, s, cpy);
    if (cpy < n) g_HiLog[HI_LOG_CAP - 1] = '\n';
}
static PDEVICE_OBJECT g_DevObj = NULL;
static LONG g_CreateCnt = 0;
static LONG g_QiCnt = 0;
static LONG g_IoctlCnt = 0;
static LONG g_CbCnt = 0;
static LONG g_DbgCnt = 0;

/* Safe NonPaged ring buffer for qcdxkm8350.sys channel 0 error trace (0x10668) */
#define QCDX_RING_ENTRIES 256u
#define QCDX_ENTRY_SIZE   0x28u
static UCHAR g_QcdxRing[QCDX_RING_ENTRIES * QCDX_ENTRY_SIZE];
static ULONG_PTR g_QcdxBase = 0;
static UCHAR *g_QcdxBuf = NULL;
static ULONG g_QcdxCap = 0;
static LONG g_QcdxArmed = 0;

static __attribute__((noinline)) VOID MemZero(PVOID dst, SIZE_T n) {
    PUCHAR p = (PUCHAR)dst;
    for (SIZE_T i = 0; i < n; ++i) p[i] = 0;
}

static __attribute__((noinline)) VOID MemCopy(PVOID dst, const VOID *src, SIZE_T n) {
    PUCHAR d = (PUCHAR)dst;
    const UCHAR *s = (const UCHAR *)src;
    for (SIZE_T i = 0; i < n; ++i) d[i] = s[i];
}

static __attribute__((noinline)) VOID LogAppendRaw(const CHAR *s, ULONG n) {
    /* PEP PPM callbacks may run at HIGH_LEVEL (IRQL 15): spinlock APIs are illegal there. */
    if (KeGetCurrentIrql() > 2) { HiLogAppend(s, n); return; }
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_LogLock);
    if (g_LogLen + n < LOG_CAP - 1) {
        MemCopy(g_Log + g_LogLen, s, n);
        g_LogLen += n;
        g_Log[g_LogLen] = '\0';
    }
    KeReleaseSpinLock(&g_LogLock, irql);
}

static __attribute__((noinline)) ULONG FmtHex64(CHAR *dst, ULONGLONG v, int nibs) {
    for (int i = nibs - 1; i >= 0; --i) {
        ULONG nib = (ULONG)((v >> (i * 4)) & 0xF);
        *dst++ = (CHAR)(nib < 10 ? '0' + nib : 'A' + nib - 10);
    }
    return (ULONG)nibs;
}

static __attribute__((noinline)) ULONG FmtStr(CHAR *dst, const CHAR *s) {
    ULONG n = 0;
    while (*s) dst[n++] = *s++;
    return n;
}

static __attribute__((noinline)) VOID LogLine(const CHAR *msg) {
    CHAR buf[256];
    ULONG n = FmtStr(buf, msg);
    buf[n++] = '\r';
    buf[n++] = '\n';
    LogAppendRaw(buf, n);
}

static __attribute__((noinline)) VOID LogGuid(const CHAR *tag, const GUID *g, USHORT sz, USHORT ver) {
    CHAR buf[192];
    ULONG n = 0;
    n += FmtStr(buf + n, tag);
    n += FmtStr(buf + n, " {");
    n += FmtHex64(buf + n, g->Data1, 8);
    buf[n++] = '-';
    n += FmtHex64(buf + n, g->Data2, 4);
    buf[n++] = '-';
    n += FmtHex64(buf + n, g->Data3, 4);
    buf[n++] = '-';
    n += FmtHex64(buf + n, g->Data4[0], 2);
    n += FmtHex64(buf + n, g->Data4[1], 2);
    buf[n++] = '-';
    for (int i = 2; i < 8; ++i) n += FmtHex64(buf + n, g->Data4[i], 2);
    n += FmtStr(buf + n, "} sz=0x");
    n += FmtHex64(buf + n, sz, 4);
    n += FmtStr(buf + n, " ver=");
    n += FmtHex64(buf + n, ver, 2);
    buf[n++] = '\r';
    buf[n++] = '\n';
    LogAppendRaw(buf, n);
}

static __attribute__((noinline)) VOID LogCall(const CHAR *tag, ULONGLONG a0, ULONGLONG a1, ULONGLONG a2, ULONGLONG a3) {
    CHAR buf[220];
    ULONG n = 0;
    n += FmtStr(buf + n, tag);
    n += FmtStr(buf + n, " a0=0x");
    n += FmtHex64(buf + n, a0, 16);
    n += FmtStr(buf + n, " a1=0x");
    n += FmtHex64(buf + n, a1, 16);
    n += FmtStr(buf + n, " a2=0x");
    n += FmtHex64(buf + n, a2, 16);
    n += FmtStr(buf + n, " a3=0x");
    n += FmtHex64(buf + n, a3, 16);
    buf[n++] = '\r';
    buf[n++] = '\n';
    LogAppendRaw(buf, n);
}

static BOOLEAN IsFdo(PDEVICE_OBJECT dev) {
    if (!dev || dev == g_DevObj || !dev->DeviceExtension) return FALSE;
    return ((PFDO_EXT)dev->DeviceExtension)->Magic == FDO_MAGIC;
}

static VOID StubRef(PVOID Context) { (void)Context; }
static VOID StubDeref(PVOID Context) { (void)Context; }

#define DEF_STUB_FN(OFF) \
    static NTSTATUS StubFn_##OFF(ULONGLONG a0, ULONGLONG a1, ULONGLONG a2, ULONGLONG a3) { \
        LONG c = __atomic_add_fetch(&g_CbCnt, 1, __ATOMIC_SEQ_CST); \
        if (c <= 128) LogCall("CB +" #OFF, a0, a1, a2, a3); \
        return STATUS_SUCCESS; \
    }

DEF_STUB_FN(20)
static NTSTATUS StubFn_28(ULONGLONG a0, ULONGLONG a1, ULONGLONG a2, ULONGLONG a3) {
    LONG c = __atomic_add_fetch(&g_CbCnt, 1, __ATOMIC_SEQ_CST);
    ULONG_PTR lr = (ULONG_PTR)__builtin_return_address(0);
    if (c <= 128) LogCall("CB +28", a0, a1, lr, a3);

    if (__atomic_exchange_n(&g_QcdxArmed, 1, __ATOMIC_SEQ_CST) == 0) {
        ULONG_PTR base = lr - 0x2e55a8ULL;
        if ((base & 0xFFFULL) == 0 && *(const USHORT *)base == 0x5A4Du) {
            g_QcdxBase = base;
            volatile ULONGLONG *pBuf  = (volatile ULONGLONG *)(base + 0x213e00ULL);
            volatile ULONG     *pCap  = (volatile ULONG     *)(base + 0x213e2cULL);
            volatile ULONGLONG *pMask = (volatile ULONGLONG *)(base + 0x213e30ULL);
            ULONGLONG oldBuf = *pBuf;
            ULONG oldCap = *pCap;
            ULONGLONG oldMask = *pMask;
            MemZero(g_QcdxRing, sizeof(g_QcdxRing));
            *pBuf = (ULONGLONG)(ULONG_PTR)g_QcdxRing;
            *pCap = QCDX_RING_ENTRIES;
            *pMask = 0xFFFFFFFFFFFFFFFFULL;
            g_QcdxBuf = g_QcdxRing;
            g_QcdxCap = QCDX_RING_ENTRIES;
            LogCall("QCDX_TRACE_ARMED", base, oldBuf, oldCap, oldMask);
        } else {
            LogCall("QCDX_BASE_MISMATCH", lr, base, 0, 0);
        }
    }
    return STATUS_SUCCESS;
}
DEF_STUB_FN(30)
DEF_STUB_FN(38)
DEF_STUB_FN(40)
DEF_STUB_FN(48)
DEF_STUB_FN(50)
DEF_STUB_FN(58)

static NTSTATUS AcdResStub(ULONGLONG a0, ULONGLONG a1, ULONGLONG a2, ULONGLONG a3) {
    LONG c = __atomic_add_fetch(&g_CbCnt, 1, __ATOMIC_SEQ_CST);
    ULONG h0 = 0, h1 = 0, h2 = 0, h3 = 0;
    if (a0) {
        const volatile ULONG *p = (const volatile ULONG *)(ULONG_PTR)a0;
        h0 = p[0]; h1 = p[1]; h2 = p[2]; h3 = p[3];
    }
    if (c <= 128) {
        LogCall("CB_ACDRES", a0, a1, a2, a3);
        LogCall("ACDRES_HDR", ((ULONGLONG)h0 << 32) | h1, ((ULONGLONG)h2 << 32) | h3, c, 0);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS IcbFailStub(ULONGLONG a0, ULONGLONG a1, ULONGLONG a2, ULONGLONG a3) {
    LONG c = __atomic_add_fetch(&g_CbCnt, 1, __ATOMIC_SEQ_CST);
    if (c <= 128) LogCall("ICB_FAIL", a0, a1, a2, a3);
    return STATUS_UNSUCCESSFUL;
}

static BOOLEAN StrContains(const CHAR *hay, const CHAR *sub) {
    if (!hay || !sub) return FALSE;
    for (ULONG i = 0; hay[i]; ++i) {
        ULONG j = 0;
        while (sub[j] && hay[i + j] == sub[j]) ++j;
        if (!sub[j]) return TRUE;
    }
    return FALSE;
}

typedef struct _ICB_BW_LEVEL {
    ULONGLONG Ib;
    ULONGLONG Ab;
} ICB_BW_LEVEL;

typedef struct _ICB_REQ {
    const CHAR *Master;
    const CHAR *Slave;
    ULONG NumLevels;
    ULONG Pad;
    const ICB_BW_LEVEL *Levels;
} ICB_REQ;

typedef struct _ICB_OUT {
    ULONG BufBytes;
    ULONG Pad;
    UCHAR *Buf;
} ICB_OUT;

typedef struct _ICB_BCM_ENTRY {
    ULONG Addr;
    ULONG Vote;
    ULONG WaitMask;
} ICB_BCM_ENTRY;

static BOOLEAN CmdDbLookupBcm(const CHAR *name, ULONG *outAddr, ULONG *outUnit, ULONG *outWidth, ULONG *outVcd) {
    PHYSICAL_ADDRESS pa;
    *outAddr = 0;
    *outUnit = 1000;
    *outWidth = 4;
    *outVcd = 0;

    pa.QuadPart = 0x0C300000LL;
    UCHAR *msg = (UCHAR *)MmMapIoSpaceEx(pa, 0x100000, PAGE_READWRITE | PAGE_NOCACHE);
    if (!msg) return FALSE;
    ULONG dbPa = *(const volatile ULONG *)(msg + 0xF000C);
    ULONG dbSz = *(const volatile ULONG *)(msg + 0xF0010);
    MmUnmapIoSpace(msg, 0x100000);
    if (!dbPa || !dbSz || dbSz > 0x100000) return FALSE;

    pa.QuadPart = (LONGLONG)(ULONGLONG)dbPa;
    UCHAR *db = (UCHAR *)MmMapIoSpaceEx(pa, dbSz, PAGE_READWRITE | PAGE_NOCACHE);
    if (!db) return FALSE;

    ULONG ver = *(const volatile ULONG *)(db + 0x00);
    ULONG mag = *(const volatile ULONG *)(db + 0x04);
    if (ver != 1 || mag != 0x0C0330DBu) {
        LogCall("CMDDB_BADHDR", dbPa, dbSz, ver, mag);
        MmUnmapIoSpace(db, dbSz);
        return FALSE;
    }

    ULONGLONG target = 0;
    for (ULONG k = 0; k < 8 && name[k]; ++k) {
        target |= ((ULONGLONG)(UCHAR)name[k]) << (k * 8);
    }

    BOOLEAN found = FALSE;
    for (ULONG r = 0; r < 8 && !found; ++r) {
        const UCHAR *rh = db + 0x08 + r * 0x10;
        USHORT hdrOff  = *(const volatile USHORT *)(rh + 0x02);
        USHORT dataOff = *(const volatile USHORT *)(rh + 0x04);
        USHORT cnt     = *(const volatile USHORT *)(rh + 0x06);
        for (ULONG i = 0; i < cnt; ++i) {
            ULONG eOff = 0x90u + (ULONG)hdrOff + i * 0x18u;
            if (eOff + 0x18u > dbSz) break;
            const UCHAR *ent = db + eOff;
            ULONGLONG id = *(const volatile ULONGLONG *)(ent + 0x00);
            if (id == target) {
                *outAddr = *(const volatile ULONG *)(ent + 0x10);
                USHORT auxLen = *(const volatile USHORT *)(ent + 0x14);
                USHORT auxOff = *(const volatile USHORT *)(ent + 0x16);
                ULONG aPos = 0x90u + (ULONG)dataOff + (ULONG)auxOff;
                if (auxLen >= 8 && aPos + 8 <= dbSz) {
                    *outUnit  = *(const volatile ULONG  *)(db + aPos + 0);
                    *outWidth = *(const volatile USHORT *)(db + aPos + 4);
                    *outVcd   = *(const volatile UCHAR  *)(db + aPos + 6);
                }
                found = TRUE;
                break;
            }
        }
    }
    MmUnmapIoSpace(db, dbSz);
    return found;
}

static inline ULONG MakeBcmVote(ULONG commit, ULONG valid, ULONG vx, ULONG vy) {
    return ((commit & 1u) << 30) | ((valid & 1u) << 29) | ((vx & 0x3FFFu) << 14) | (vy & 0x3FFFu);
}

static NTSTATUS IcbGetRouteCount(const CHAR *master, const CHAR *slave, ULONG *outCount) {
    ULONG cnt = 1;
    if (StrContains(slave, "EBI1")) {
        cnt = 3; /* SH0, MC0, ACV */
    } else if (StrContains(slave, "GFX3D_CFG")) {
        cnt = 1; /* CN0 */
    }
    if (outCount) *outCount = cnt;
    LogCall("ICB_CNT", (ULONGLONG)(ULONG_PTR)master, (ULONGLONG)(ULONG_PTR)slave, cnt, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS IcbGetRouteBcms(const ICB_REQ *req, ICB_OUT *out) {
    if (!req || !out || !out->Buf) return STATUS_INVALID_PARAMETER;
    BOOLEAN isDdr = StrContains(req->Slave, "EBI1");
    ULONG cnt = isDdr ? 3u : 1u;
    ULONG nLvl = req->NumLevels;
    if (out->BufBytes < cnt * nLvl * (ULONG)sizeof(ICB_BCM_ENTRY)) {
        LogCall("ICB_SMALL", out->BufBytes, cnt, nLvl, 0);
        return STATUS_BUFFER_TOO_SMALL;
    }

    ICB_BCM_ENTRY *ents = (ICB_BCM_ENTRY *)out->Buf;
    if (!isDdr) {
        ULONG addr = 0, unit = 1000, width = 4, vcd = 0;
        BOOLEAN ok = CmdDbLookupBcm("CN0", &addr, &unit, &width, &vcd);
        LogCall("ICB_CN0", ok, addr, unit, ((ULONGLONG)width << 16) | vcd);
        for (ULONG l = 0; l < nLvl; ++l) {
            ULONGLONG ib = req->Levels ? req->Levels[l].Ib : 0;
            ents[l].Addr = addr;
            ents[l].Vote = (ib == 0) ? MakeBcmVote(1, 0, 0, 0) : MakeBcmVote(1, 1, 0, 1);
            ents[l].WaitMask = 0x1u;
        }
    } else {
        ULONG shA = 0, shU = 1000, shW = 4, shV = 0;
        ULONG mcA = 0, mcU = 1000, mcW = 4, mcV = 0;
        ULONG acA = 0, acU = 1,    acW = 1, acV = 0;
        BOOLEAN ok0 = CmdDbLookupBcm("SH0", &shA, &shU, &shW, &shV);
        BOOLEAN ok1 = CmdDbLookupBcm("MC0", &mcA, &mcU, &mcW, &mcV);
        BOOLEAN ok2 = CmdDbLookupBcm("ACV", &acA, &acU, &acW, &acV);
        LogCall("ICB_DDR_ADDR", ((ULONGLONG)ok0 << 2) | ((ULONGLONG)ok1 << 1) | ok2, shA, mcA, acA);
        LogCall("ICB_DDR_META", ((ULONGLONG)shU << 16) | shW, ((ULONGLONG)mcU << 16) | mcW, nLvl,
                req->Levels ? req->Levels[0].Ib : 0);
        if (req->Levels && nLvl > 1) {
            LogCall("ICB_DDR_LVLS", req->Levels[0].Ib, req->Levels[1].Ib, req->Levels[nLvl - 1].Ib, 0);
        }

        for (ULONG l = 0; l < nLvl; ++l) {
            ICB_BCM_ENTRY *row = &ents[l * 3u];
            row[0].Addr = shA;
            row[0].Vote = 0x40000000u;
            row[0].WaitMask = 0x7u;

            row[1].Addr = mcA;
            row[1].Vote = 0x40000000u;
            row[1].WaitMask = 0x7u;

            row[2].Addr = acA;
            row[2].Vote = 0x40000000u;
            row[2].WaitMask = 0x7u;
        }
    }
    return STATUS_SUCCESS;
}

static BOOLEAN GuidEq(const GUID *a, const GUID *b) {
    if (!a || !b) return FALSE;
    const UCHAR *pa = (const UCHAR *)a;
    const UCHAR *pb = (const UCHAR *)b;
    for (ULONG i = 0; i < 16; ++i) {
        if (pa[i] != pb[i]) return FALSE;
    }
    return TRUE;
}

static PVOID const g_StubTable[] = {
    (PVOID)StubFn_20, (PVOID)StubFn_28, (PVOID)StubFn_30, (PVOID)StubFn_38,
    (PVOID)StubFn_40, (PVOID)StubFn_48, (PVOID)StubFn_50, (PVOID)StubFn_58,
};

static inline ULONG Rd32(const UCHAR *base, ULONG off) {
    return *(const volatile ULONG *)(base + off);
}

static inline VOID Wr32(UCHAR *base, ULONG off, ULONG val) {
    *(volatile ULONG *)(base + off) = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

static VOID OdinPowerOnGpu(VOID) {
    PHYSICAL_ADDRESS pa;
    UCHAR *gcc = NULL, *cc = NULL;
    ULONG v, i;

    pa.QuadPart = 0x00100000LL;
    gcc = (UCHAR *)MmMapIoSpaceEx(pa, 0x80000, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = 0x03D90000LL;
    cc = (UCHAR *)MmMapIoSpaceEx(pa, 0x9000, PAGE_READWRITE | PAGE_NOCACHE);
    if (!gcc || !cc) {
        LogCall("GPUPWR_MAP_FAIL", (ULONGLONG)(ULONG_PTR)gcc, (ULONGLONG)(ULONG_PTR)cc, 0, 0);
        if (gcc) MmUnmapIoSpace(gcc, 0x80000);
        if (cc) MmUnmapIoSpace(cc, 0x9000);
        return;
    }

    /* 1. GCC GPU clocks: cfg_ahb (0x71004), gpll0 votes (0x52000 b15/16), memnoc_gfx (0x7100C), snoc_dvm (0x71018) */
    ULONG gcc_pre = Rd32(gcc, 0x71004);
    if (!(gcc_pre & 1u)) Wr32(gcc, 0x71004, gcc_pre | 1u);
    for (i = 0; i < 20; ++i) {
        if ((Rd32(gcc, 0x71004) & 0x80000000u) == 0) break;
        KeStallExecutionProcessor(100);
    }
    ULONG gpll = Rd32(gcc, 0x52000);
    if ((gpll & (3u << 15)) != (3u << 15)) Wr32(gcc, 0x52000, gpll | (3u << 15));
    ULONG memnoc = Rd32(gcc, 0x7100C);
    if (!(memnoc & 1u)) Wr32(gcc, 0x7100C, memnoc | 1u);
    ULONG snoc = Rd32(gcc, 0x71018);
    if (!(snoc & 1u)) Wr32(gcc, 0x71018, snoc | 1u);
    KeStallExecutionProcessor(200);
    ULONG gcc_post = Rd32(gcc, 0x71004);

    /* 2. GPU_CC CX GDSC (0x106C) un-collapse (never touch < +0x1000) */
    ULONG cx_pre = Rd32(cc, 0x106C);
    if (cx_pre & 1u) {
        Wr32(cc, 0x106C, (cx_pre & ~1u) & ~(0xFu << 12));
        for (i = 0; i < 25; ++i) {
            KeStallExecutionProcessor(200);
            if (Rd32(cc, 0x106C) & 0x80000000u) break;
        }
    }
    ULONG cx_post = Rd32(cc, 0x106C);

    /* 3. Leave GPU_CC GX GDSC (0x100C) and GX BCR (0x1008) to GMU (just like Linux a6xx_gmu.c) */
    ULONG gx_pre  = Rd32(cc, 0x100C);
    ULONG gx_post = gx_pre;
    ULONG gx_cfg  = Rd32(cc, 0x1010);

    /* 4. GPU_CC CX/GMU/AON/SLEEP branch clocks (sm8350: 0x1004=cxo_aon, 0x1090=sleep_clk!) */
    static const ULONG clk_offs[] = {
        0x1004u, 0x1064u, 0x1078u, 0x107Cu, 0x1088u, 0x108Cu,
        0x1090u, 0x1098u, 0x109Cu, 0x1170u, 0x1204u, 0x5000u, 0x802Cu, 0x8030u
    };
    for (i = 0; i < (ULONG)(sizeof(clk_offs) / sizeof(clk_offs[0])); ++i) {
        ULONG cv = Rd32(cc, clk_offs[i]);
        if (!(cv & 1u)) Wr32(cc, clk_offs[i], cv | 1u);
    }
    KeStallExecutionProcessor(500);

    LogCall("GPUPWR_GCC_CX", gcc_pre, gcc_post, cx_pre, cx_post);
    LogCall("GPUPWR_GX_CLK", gx_pre, gx_post, gx_cfg, Rd32(cc, 0x1090));
    LogCall("GPUPWR_GMU_SMMU", Rd32(cc, 0x1098), Rd32(cc, 0x1004), Rd32(cc, 0x1170), Rd32(cc, 0x1204));

    /* 5. Ensure GCC DISP (AHB + HF_AXI + SF_AXI) and DISP_CC clocks are enabled, log MDSS_HW_VERSION */
    static const ULONG gcc_disp_clks[] = { 0x27004u, 0x2700Cu, 0x27014u };
    for (i = 0; i < (ULONG)(sizeof(gcc_disp_clks) / sizeof(gcc_disp_clks[0])); ++i) {
        ULONG gv = Rd32(gcc, gcc_disp_clks[i]);
        if (!(gv & 1u)) Wr32(gcc, gcc_disp_clks[i], gv | 1u);
    }
    for (i = 0; i < 20; ++i) {
        if ((Rd32(gcc, 0x27004) & 0x80000000u) == 0) break;
        KeStallExecutionProcessor(100);
    }
    ULONG d_gcc_post = Rd32(gcc, 0x27004);
    ULONG d_gdsc = 0, d_ahb = 0, mdss_ver = 0;
    if ((d_gcc_post & 0x80000000u) == 0) {
        pa.QuadPart = 0x0AF00000LL;
        UCHAR *dcc = (UCHAR *)MmMapIoSpaceEx(pa, 0x5000, PAGE_READWRITE | PAGE_NOCACHE);
        if (dcc) {
            d_gdsc = Rd32(dcc, 0x3000);
            if (d_gdsc & 1u) {
                Wr32(dcc, 0x3000, d_gdsc & ~1u);
                for (i = 0; i < 25; ++i) {
                    KeStallExecutionProcessor(200);
                    if (Rd32(dcc, 0x3000) & 0x80000000u) break;
                }
                d_gdsc = Rd32(dcc, 0x3000);
            }
            /* Linux mainline dispcc-sm8250.c (SM8350): ahb=0x2080, mdp=0x200C, rot=0x2014, lut=0x201C, vsync=0x2024, non_gdsc_ahb=0x4004, rscc_vsync=0x4008, rscc_ahb=0x400C */
            static const ULONG disp_clks[] = {
                0x2080u, 0x200Cu, 0x2014u, 0x201Cu, 0x2024u,
                0x4004u, 0x4008u, 0x400Cu
            };
            for (i = 0; i < (ULONG)(sizeof(disp_clks) / sizeof(disp_clks[0])); ++i) {
                ULONG dv = Rd32(dcc, disp_clks[i]);
                if (!(dv & 1u)) Wr32(dcc, disp_clks[i], dv | 1u);
            }
            KeStallExecutionProcessor(200);
            d_ahb = Rd32(dcc, 0x2080);
            MmUnmapIoSpace(dcc, 0x5000);
        }
        pa.QuadPart = 0x0AE00000LL;
        UCHAR *mdss = (UCHAR *)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
        if (mdss) {
            mdss_ver = Rd32(mdss, 0x0);
            MmUnmapIoSpace(mdss, 0x1000);
        }
    }
    LogCall("DISPPWR_MDSS", d_gcc_post, d_gdsc, d_ahb, mdss_ver);

    MmUnmapIoSpace(cc, 0x9000);
    MmUnmapIoSpace(gcc, 0x80000);
}

/*
 * EPSS CPU performance-state vote for SM8350 (DT: qcom,cpufreq-hw-epss).
 * Windows has no _PSS/_CPC and no PEP perf states, so XBL leaves the clusters at
 * low default OPPs (little 1498MHz, big 710MHz, prime 845MHz).  Linux
 * qcom-cpufreq-hw drives EPSS by writing a LUT index to base+0x320.
 *   domain0 0x18591000 cpu0-3 (4), domain1 0x18592000 cpu4-6 (3),
 *   domain2 0x18593000 cpu7 (1)
 *   +0x000 ENABLE (bit0), +0x0b0 DCVS_CTRL (bit0 per-core),
 *   +0x100 + i*4 FREQ_LUT (row: lval[7:0], core_count[18:16], src[31:30]),
 *   +0x320 + j*4 PERF_STATE index (j=0..cores-1 when per-core DCVS).
 * Pick the highest-frequency valid LUT row per cluster and vote it; a system
 * thread re-applies the vote every 500ms if firmware/OSM resets it, and a
 * private IOCTL exposes state read/force-write for runtime diagnostics.
 */
#define IOCTL_ODINPEP_EPSS 0x80002004u

typedef struct _EPSS_REQ {
    ULONG Domain;
    ULONG Op;
    ULONG Off;
    ULONG Val;
} EPSS_REQ;

typedef struct _EPSS_RESP {
    ULONG Status;
    ULONG Enable;
    ULONG Dcvs;
    ULONG Perf;
    ULONG Perf1;
    ULONG Perf2;
    ULONG Perf3;
    ULONG DomState;
    ULONG Target;
    ULONG FixCnt;
    ULONG WatchLogs;
    ULONG Valid;
} EPSS_RESP;

static UCHAR *g_EpssMap[3] = { NULL, NULL, NULL };
static ULONG g_EpssTarget[3] = { 0, 0, 0 };
static ULONG g_EpssTargetValid[3] = { 0, 0, 0 };
static volatile ULONG g_EpssPending[3] = { 0, 0, 0 };
static const ULONG g_EpssNcores[3] = { 4, 3, 1 };
static ULONG g_EpssDcvs[3] = { 0, 0, 0 };
static LONG g_EpssThreadStarted = 0;
static LONG g_EpssWatchLogs = 0;
static LONG g_EpssFixCnt = 0;
static LONG g_EpssIoctlLogs = 0;

static VOID OdinEpssApply(ULONG d) {
    UCHAR *b = g_EpssMap[d];
    if (!b || !g_EpssTargetValid[d]) return;
    Wr32(b, 0x320, g_EpssTarget[d]);
    if (g_EpssDcvs[d] & 1) {
        for (ULONG j = 1; j < g_EpssNcores[d]; ++j)
            Wr32(b, 0x320 + j * 4, g_EpssTarget[d]);
    }
}

static VOID OdinEpssVote(VOID) {
    static const ULONG bases[3] = { 0x18591000u, 0x18592000u, 0x18593000u };
    for (ULONG d = 0; d < 3; d++) {
        if (!g_EpssMap[d]) {
            PHYSICAL_ADDRESS pa;
            pa.QuadPart = (LONGLONG)bases[d];
            g_EpssMap[d] = (UCHAR *)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
        }
        UCHAR *b = g_EpssMap[d];
        if (!b) {
            LogCall("EPSS_MAP_FAIL", d, 0, 0, 0);
            continue;
        }
        ULONG en = Rd32(b, 0x0);
        ULONG dcvs = Rd32(b, 0xb0);
        ULONG cur = Rd32(b, 0x320);
        if (!g_EpssTarget[d]) {
            ULONG best_idx = 0, best_lval = 0, best_raw = 0, valid = 0;
            for (ULONG i = 0; i < 40; i++) {
                ULONG v = Rd32(b, 0x100 + i * 4);
                ULONG src = (v >> 30) & 3;
                ULONG lval = v & 0xff;
                if (v == 0 || v == 0xffffffffu) continue;
                valid++;
                if (src && lval > best_lval) {
                    best_lval = lval;
                    best_idx = i;
                    best_raw = v;
                }
            }
            LogCall("EPSS_DOM", ((ULONGLONG)d << 32) | (en & 1),
                    ((ULONGLONG)(dcvs & 1) << 32) | cur,
                    ((ULONGLONG)best_idx << 32) | best_lval,
                    ((ULONGLONG)valid << 32) | (best_raw & 0xffffffffu));
            g_EpssDcvs[d] = dcvs & 1;
            if ((en & 1) && best_lval > 0) {
                g_EpssTarget[d] = best_idx;
                g_EpssTargetValid[d] = 1;
            }
        }
        if ((en & 1) && g_EpssTargetValid[d]) {
            OdinEpssApply(d);
            KeStallExecutionProcessor(100);
            LogCall("EPSS_SET", d, g_EpssTarget[d], Rd32(b, 0x320), Rd32(b, 0x20));
        }
    }
}


/* ---- v17b: legal PoFx PEP plugin + discrete processor performance states ---- */
#define PEP_CPU_HANDLE_BASE 0x4F440000ULL

typedef struct _PEP_INFORMATION {
    USHORT Version;
    USHORT Size;
    PVOID AcceptDeviceNotification;
    PVOID AcceptProcessorNotification;
    PVOID AcceptAcpiNotification;
} PEP_INFORMATION, *PPEP_INFORMATION;
_Static_assert(sizeof(PEP_INFORMATION) == 0x20, "PEP_INFORMATION size");

typedef struct _PEP_KERNEL_INFORMATION_V2 {
    USHORT Version;
    USHORT Size;
    PVOID Plugin;
    PVOID Fn[9];
} PEP_KERNEL_INFORMATION_V2, *PPEP_KERNEL_INFORMATION_V2;
_Static_assert(offsetof(PEP_KERNEL_INFORMATION_V2, Plugin) == 8, "KI.Plugin");
_Static_assert(sizeof(PEP_KERNEL_INFORMATION_V2) == 0x58, "KI size");

typedef struct _PEP_PREPARE_DEVICE {
    PVOID DeviceId;
    UCHAR DeviceAccepted;
} PEP_PREPARE_DEVICE, *PPEP_PREPARE_DEVICE;

typedef struct _PEP_REGISTER_DEVICE_V2 {
    PVOID DeviceId;
    PVOID KernelHandle;
    PVOID Register;
    PVOID DeviceHandle;
    ULONG DeviceAccepted;
} PEP_REGISTER_DEVICE_V2, *PPEP_REGISTER_DEVICE_V2;
_Static_assert(offsetof(PEP_REGISTER_DEVICE_V2, DeviceHandle) == 0x18, "RD.DeviceHandle");
_Static_assert(offsetof(PEP_REGISTER_DEVICE_V2, DeviceAccepted) == 0x20, "RD.DeviceAccepted");

typedef struct _PEP_DEVICE_POWER_STATE {
    PVOID DeviceHandle;
    ULONG PowerState;
    UCHAR Complete;
    UCHAR SystemTransition;
} PEP_DEVICE_POWER_STATE, *PPEP_DEVICE_POWER_STATE;
_Static_assert(offsetof(PEP_DEVICE_POWER_STATE, Complete) == 0xC, "DPS.Complete");

typedef struct _PEP_PPM_QUERY_CAPABILITIES {
    ULONG FeedbackCounterCount;
    ULONG IdleStateCount;
    UCHAR PerformanceStatesSupported;
    UCHAR ParkingSupported;
    UCHAR DiscretePerformanceStateCount;
    UCHAR Reserved;
} PEP_PPM_QUERY_CAPABILITIES, *PPEP_PPM_QUERY_CAPABILITIES;
_Static_assert(offsetof(PEP_PPM_QUERY_CAPABILITIES, PerformanceStatesSupported) == 8, "QC.ps");
_Static_assert(offsetof(PEP_PPM_QUERY_CAPABILITIES, DiscretePerformanceStateCount) == 0xA, "QC.disc");

typedef struct _PEP_PROCESSOR_FEEDBACK_COUNTER {
    ULONG Flags;
    ULONG NominalRate;
} PEP_PROCESSOR_FEEDBACK_COUNTER;

typedef struct _PEP_PPM_QUERY_FEEDBACK_COUNTERS {
    ULONG Count;
    PEP_PROCESSOR_FEEDBACK_COUNTER Counters[2];
} PEP_PPM_QUERY_FEEDBACK_COUNTERS, *PPEP_PPM_QUERY_FEEDBACK_COUNTERS;
_Static_assert(offsetof(PEP_PPM_QUERY_FEEDBACK_COUNTERS, Counters) == 4, "QFC.off");

typedef struct _PEP_PPM_FEEDBACK_READ {
    ULONG CounterIndex;
    ULONG Reserved;
    union {
        ULONGLONG InstantaneousValue;
        struct {
            ULONGLONG NominalCount;
            ULONGLONG ActualCount;
        };
    };
} PEP_PPM_FEEDBACK_READ, *PPEP_PPM_FEEDBACK_READ;
_Static_assert(offsetof(PEP_PPM_FEEDBACK_READ, NominalCount) == 8, "FB.nom");
_Static_assert(offsetof(PEP_PPM_FEEDBACK_READ, ActualCount) == 0x10, "FB.act");
_Static_assert(sizeof(PEP_PPM_FEEDBACK_READ) == 0x18, "FB size");

typedef struct _PEP_PPM_QUERY_PERF_CAPABILITIES {
    ULONG HighestPerformance;
    ULONG NominalPerformance;
    ULONG LowestNonlinearPerformance;
    ULONG LowestPerformance;
    ULONG DomainId;
    ULONG DomainMembers;
} PEP_PPM_QUERY_PERF_CAPABILITIES, *PPEP_PPM_QUERY_PERF_CAPABILITIES;
_Static_assert(sizeof(PEP_PPM_QUERY_PERF_CAPABILITIES) == 0x18, "PC size");

typedef struct _PEP_PPM_QUERY_PERF_CONSTRAINTS {
    ULONG GuaranteedPerformanceLimit;
    ULONG LimitReasons;
} PEP_PPM_QUERY_PERF_CONSTRAINTS, *PPEP_PPM_QUERY_PERF_CONSTRAINTS;

typedef struct _PEP_PPM_QUERY_DOMAIN_INFO {
    ULONG DomainId;
    UCHAR CoordinationType;
    UCHAR IdleProcessorsDiscounted;
    UCHAR SchedulerDirectedTransitionsSupported;
    UCHAR AffinitizePerfSet;
    ULONG WorstCaseTransitionLatency;
    ULONG WorstCaseTransitionOverhead;
} PEP_PPM_QUERY_DOMAIN_INFO, *PPEP_PPM_QUERY_DOMAIN_INFO;
_Static_assert(offsetof(PEP_PPM_QUERY_DOMAIN_INFO, WorstCaseTransitionLatency) == 8, "DI.lat");

typedef struct _PEP_PROCESSOR_PERF_STATE {
    ULONG Performance;
    ULONG Frequency;
    ULONG Reserved[4];
} PEP_PROCESSOR_PERF_STATE, *PPEP_PROCESSOR_PERF_STATE;
_Static_assert(sizeof(PEP_PROCESSOR_PERF_STATE) == 0x18, "PPS size");

typedef struct _PEP_PPM_QUERY_DISCRETE_PERF_STATES {
    ULONG Count;
    ULONG Reserved;
    PPEP_PROCESSOR_PERF_STATE States;
} PEP_PPM_QUERY_DISCRETE_PERF_STATES, *PPEP_PPM_QUERY_DISCRETE_PERF_STATES;
_Static_assert(offsetof(PEP_PPM_QUERY_DISCRETE_PERF_STATES, States) == 8, "QD.States");

typedef struct _PEP_PPM_PERF_SET_STATE {
    UCHAR MinimumPerformanceState;
    UCHAR MaximumPerformanceState;
    UCHAR DesiredPerformanceState;
    UCHAR EnergyPerformancePreference;
} PEP_PPM_PERF_SET_STATE, *PPEP_PPM_PERF_SET_STATE;
_Static_assert(sizeof(PEP_PPM_PERF_SET_STATE) == 4, "PSS size");

typedef struct _PEP_PPM_TEST_IDLE_STATE {
    ULONG ProcessorState;
    ULONG PlatformState;
    ULONG VetoReason;
} PEP_PPM_TEST_IDLE_STATE, *PPEP_PPM_TEST_IDLE_STATE;
_Static_assert(offsetof(PEP_PPM_TEST_IDLE_STATE, VetoReason) == 8, "TIS.veto");

typedef struct _PEP_OPP {
    ULONG Perf;
    ULONG Lval;
    ULONG LutIdx;
} PEP_OPP;

typedef struct _PEP_DOM {
    ULONG N;
    PEP_OPP Opps[40];
} PEP_DOM;

static PEP_DOM g_PepDom[3];
static ULONG g_PepPerfOk = 0;
static LONG g_PepRegStatus = 0x7fffffff;
static PVOID g_PepPlugin = NULL;
static volatile LONG g_PepDevCb = 0;
static volatile LONG g_PepProcCb = 0;
static volatile LONG g_PepPrepAcc = 0;
static volatile LONG g_PepSetCnt = 0;
static ULONG g_PepCpuDes[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
static ULONG g_PepCpuValidMask = 0;
static ULONG g_PepCurIdx[3] = { 0, 0, 0 };
static ULONGLONG g_PepFbLast[3][2];
static LONG g_PepPrepCpuLogCnt = 0;
static LONG g_PepPrepNonCpuLogCnt = 0;
static LONG g_PepRegLogCnt = 0;
static LONG g_PepDevEtcLogCnt = 0;
static LONG g_PepCapsLogCnt = 0;
static LONG g_PepFbLogCnt = 0;
static LONG g_PepDiscLogCnt = 0;
static LONG g_PepDomLogCnt = 0;
static LONG g_PepLpiLogCnt = 0;
static LONG g_PepIdleLogCnt = 0;
static LONG g_PepUnhLogCnt = 0;
static LONG g_PepSetLogCnt = 0;

typedef struct _LBUF {
    CHAR b[240];
    ULONG n;
} LBUF;

static ULONG FmtU32(CHAR *dst, ULONG v) __attribute__((noinline));

static __attribute__((noinline)) VOID LB_S(LBUF *l, const CHAR *s) {
    l->n += FmtStr(l->b + l->n, s);
}
static __attribute__((noinline)) VOID LB_U(LBUF *l, const CHAR *k, ULONG v) {
    LB_S(l, k);
    l->n += FmtU32(l->b + l->n, v);
}
static __attribute__((noinline)) VOID LB_H(LBUF *l, const CHAR *k, ULONGLONG v, int nibs) {
    LB_S(l, k);
    l->n += FmtHex64(l->b + l->n, v, nibs);
}
static __attribute__((noinline)) VOID LB_Flush(LBUF *l) {
    l->b[l->n++] = '\r';
    l->b[l->n++] = '\n';
    LogAppendRaw(l->b, l->n);
}

static __attribute__((noinline)) ULONG FmtU32(CHAR *dst, ULONG v) {
    CHAR tmp[12];
    int n = 0;
    if (v == 0) { dst[0] = '0'; return 1; }
    while (v) { tmp[n++] = (CHAR)('0' + (v % 10u)); v /= 10u; }
    for (int i = 0; i < n; ++i) dst[i] = tmp[n - 1 - i];
    return (ULONG)n;
}

/* ---- v17d: live kernel trace (event ring + disk logger thread) ---- */
#define PEP_EVT_N 64u
typedef struct _PEP_EVT {
    volatile ULONG Seq;
    volatile ULONG Kind;    /* 1 = DPM/AcceptDevice, 2 = PPM/AcceptProcessor */
    volatile ULONG Notif;
    volatile ULONG Cpu;
    volatile ULONG Irql;
    volatile ULONG Pad;
    volatile ULONGLONG Arg; /* dev: Data ptr; proc: PEPHANDLE */
    volatile ULONGLONG Aux; /* dev: *Data; proc: Data ptr */
    volatile ULONGLONG Lr;  /* return address */
} PEP_EVT;
static PEP_EVT g_PepEvt[PEP_EVT_N];
static volatile ULONG g_PepEvtSeq = 0;
static volatile ULONG g_LastDevNotif = 0xffffffffu;
static volatile ULONG g_LastDevIrql = 0;
static volatile ULONGLONG g_LastDevLr = 0;
static volatile ULONG g_LastProcNotif = 0xffffffffu;
static volatile ULONG g_LastProcCpu = 0;
static volatile ULONG g_LastProcIrql = 0;
static volatile ULONGLONG g_LastProcHandle = 0;
static volatile ULONGLONG g_LastProcLr = 0;
static volatile LONG g_LiveOpenTries = 0;
static volatile LONG g_LiveOpenOk = 0;
static volatile ULONG g_LiveLastOpenSt = 0;
static volatile ULONG g_LiveWriteErr = 0;
static volatile LONG g_LiveStarted = 0;
static VOID OdinLiveStart(VOID);

static __attribute__((noinline)) VOID OdinEvtRecord(ULONG kind, ULONG notif, ULONG cpu, ULONGLONG arg, ULONGLONG aux, ULONGLONG lr) {
    KIRQL irql = KeGetCurrentIrql();
    ULONG seq = __atomic_add_fetch(&g_PepEvtSeq, 1u, __ATOMIC_SEQ_CST);
    PEP_EVT *e = &g_PepEvt[(seq - 1u) & (PEP_EVT_N - 1u)];
    __atomic_store_n(&e->Seq, 0u, __ATOMIC_RELEASE);
    e->Kind = kind; e->Notif = notif; e->Cpu = cpu; e->Irql = (ULONG)irql;
    e->Arg = arg; e->Aux = aux; e->Lr = lr;
    __atomic_store_n(&e->Seq, seq, __ATOMIC_RELEASE);
}

static __attribute__((noinline)) ULONG OdinUsToAscii(PVOID pUs, CHAR *out, ULONG cap) {
    const UNICODE_STRING *us = (const UNICODE_STRING *)pUs;
    if (cap == 0) return 0;
    out[0] = 0;
    if (!us || !us->Buffer || us->Length == 0) return 0;
    ULONG n = (ULONG)us->Length / 2u;
    if (n > cap - 1) n = cap - 1;
    for (ULONG i = 0; i < n; ++i) {
        WCHAR c = us->Buffer[i];
        out[i] = (c >= 0x20 && c < 0x7f) ? (CHAR)c : '.';
    }
    out[n] = 0;
    return n;
}

static __attribute__((noinline)) LONG OdinCpuFromId(const CHAR *s) {
    LONG found = -1;
    for (ULONG i = 0; s[i]; ++i) {
        if ((s[i] == 'C' || s[i] == 'c') &&
            (s[i + 1] == 'P' || s[i + 1] == 'p') &&
            (s[i + 2] == 'U' || s[i + 2] == 'u')) {
            CHAR d = s[i + 3];
            CHAR e = s[i + 4];
            if (d >= '0' && d <= '7' &&
                (e == 0 || e == '.' || e == '\\' || e == '_' || e == ' ')) {
                found = (LONG)(d - '0');
            }
        }
    }
    return found;
}

static ULONG OdinPepDomainOfCpu(ULONG cpu) {
    return (cpu <= 3) ? 0 : (cpu <= 6 ? 1 : 2);
}

static inline ULONGLONG OdinCntvct(VOID) {
    ULONGLONG v;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v) :: "memory");
    return v;
}

static BOOLEAN OdinPepAcceptDevice(ULONG Notification, PVOID Data) {
    ULONGLONG lr = (ULONGLONG)(ULONG_PTR)__builtin_return_address(0);
    ULONGLONG d0 = Data ? *(volatile ULONGLONG *)Data : 0;
    __atomic_add_fetch(&g_PepDevCb, 1, __ATOMIC_SEQ_CST);
    g_LastDevNotif = Notification;
    g_LastDevIrql = (ULONG)KeGetCurrentIrql();
    g_LastDevLr = lr;
    OdinEvtRecord(1u, Notification, 0u, (ULONGLONG)(ULONG_PTR)Data, d0, lr);
    if (Notification == 0x01u) { /* PEP_NOTIFY_DPM_PREPARE_DEVICE */
        if (Data) {
            PVOID us = *(PVOID *)Data;
            UCHAR *pAcc = (UCHAR *)Data + 8;
            CHAR id[64];
            OdinUsToAscii(us, id, sizeof(id));
            LONG cpu = OdinCpuFromId(id);
            if (cpu >= 0) {
                *pAcc = 2; /* PepDeviceAccepted */
                __atomic_add_fetch(&g_PepPrepAcc, 1, __ATOMIC_SEQ_CST);
                LONG lc = __atomic_add_fetch(&g_PepPrepCpuLogCnt, 1, __ATOMIC_SEQ_CST);
                if (lc <= 16) {
                    LBUF l; l.n = 0;
                    LB_S(&l, "PEP_PREP cpu="); l.n += FmtU32(l.b + l.n, (ULONG)cpu);
                    LB_S(&l, " acc=2 id="); LB_S(&l, id);
                    LB_Flush(&l);
                }
            } else {
                *pAcc = 0;
                LONG lc = __atomic_add_fetch(&g_PepPrepNonCpuLogCnt, 1, __ATOMIC_SEQ_CST);
                if (lc <= 12) {
                    LBUF l; l.n = 0;
                    LB_S(&l, "PEP_PREP noncpu acc=0 id="); LB_S(&l, id);
                    LB_Flush(&l);
                }
            }
        }
        return TRUE;
    }
    if (Notification == 0x02u) { /* PEP_NOTIFY_DPM_ABANDON_DEVICE */
        if (Data) *((UCHAR *)Data + 8) = 0;
        return TRUE;
    }
    if (Notification == 0x03u) { /* PEP_NOTIFY_DPM_REGISTER_DEVICE */
        if (Data) {
            PVOID us = *(PVOID *)Data;
            PVOID *pHandle = (PVOID *)((UCHAR *)Data + 0x18);
            ULONG *pAcc = (ULONG *)((UCHAR *)Data + 0x20);
            CHAR id[64];
            OdinUsToAscii(us, id, sizeof(id));
            LONG cpu = OdinCpuFromId(id);
            LONG lc = __atomic_add_fetch(&g_PepRegLogCnt, 1, __ATOMIC_SEQ_CST);
            if (cpu >= 0) {
                ULONGLONG hv = PEP_CPU_HANDLE_BASE + (ULONGLONG)cpu;
                *pHandle = (PVOID)(ULONG_PTR)hv;
                *pAcc = 2;
                if (lc <= 16) {
                    LBUF l; l.n = 0;
                    LB_S(&l, "PEP_REGDEV cpu="); l.n += FmtU32(l.b + l.n, (ULONG)cpu);
                    LB_H(&l, " h=", hv, 8);
                    LB_S(&l, " k=");
                    l.n += FmtHex64(l.b + l.n, (ULONGLONG)(ULONG_PTR)*(PVOID *)((UCHAR *)Data + 8), 16);
                    LB_S(&l, " id="); LB_S(&l, id);
                    LB_Flush(&l);
                }
            } else {
                *pHandle = NULL;
                *pAcc = 0;
                if (lc <= 16) {
                    LBUF l; l.n = 0;
                    LB_S(&l, "PEP_REGDEV noncpu acc=0 id="); LB_S(&l, id);
                    LB_Flush(&l);
                }
            }
        }
        return TRUE;
    }
    if (Notification == 0x04u) { /* UNREGISTER_DEVICE */
        LONG lc = __atomic_add_fetch(&g_PepDevEtcLogCnt, 1, __ATOMIC_SEQ_CST);
        if (lc <= 24) {
            LBUF l; l.n = 0;
            LB_S(&l, "PEP_UNREG h=");
            l.n += FmtHex64(l.b + l.n, Data ? *(ULONGLONG *)Data : 0, 16);
            LB_Flush(&l);
        }
        return TRUE;
    }
    if (Notification == 0x05u) { /* DEVICE_POWER_STATE */
        if (Data) {
            ULONG ps = *(ULONG *)((UCHAR *)Data + 8);
            UCHAR *pComplete = (UCHAR *)Data + 0xC;
            UCHAR sysTr = *((UCHAR *)Data + 0xD);
            *pComplete = TRUE;
            LONG lc = __atomic_add_fetch(&g_PepDevEtcLogCnt, 1, __ATOMIC_SEQ_CST);
            if (lc <= 40) {
                LBUF l; l.n = 0;
                LB_S(&l, "PEP_PWRST h=");
                l.n += FmtHex64(l.b + l.n, *(ULONGLONG *)Data, 16);
                LB_U(&l, " st=", ps);
                LB_U(&l, " sys=", sysTr);
                LB_S(&l, " cmp=1");
                LB_Flush(&l);
            }
        }
        return TRUE;
    }
    if (Notification == 0x07u) { /* COMPONENT_ACTIVE */
        if (Data) *((UCHAR *)Data + 0x18) = FALSE; /* NeedWork */
        return TRUE;
    }
    /* Never return FALSE from AcceptDevice (DPM wrappers bugcheck 0x605 on FALSE). */
    LONG lc = __atomic_add_fetch(&g_PepDevEtcLogCnt, 1, __ATOMIC_SEQ_CST);
    if (lc <= 40) {
        LBUF l; l.n = 0;
        LB_S(&l, "PEP_DEVN n=0x"); l.n += FmtHex64(l.b + l.n, Notification, 2);
        LB_S(&l, " d0="); l.n += FmtHex64(l.b + l.n, Data ? *(ULONGLONG *)Data : 0, 16);
        LB_Flush(&l);
    }
    return TRUE;
}

static ULONG OdinPepCurMhz(ULONG d) {
    PEP_DOM *dom = &g_PepDom[d];
    ULONG mhz = 0;
    if (g_EpssMap[d]) {
        ULONG lv = Rd32(g_EpssMap[d], 0x20) & 0xffu;
        mhz = (lv * 192u) / 10u;
    }
    if (!mhz && dom->N) {
        ULONG ci = g_PepCurIdx[d];
        if (ci >= dom->N) ci = 0;
        mhz = dom->Opps[ci].Perf;
    }
    if (dom->N) {
        ULONG maxmhz = dom->Opps[0].Perf;
        if (mhz > maxmhz) mhz = maxmhz;
    }
    return mhz ? mhz : 1u;
}

static BOOLEAN OdinPepAcceptProcessor(PVOID Handle, ULONG Notification, PVOID Data) {
    __atomic_add_fetch(&g_PepProcCb, 1, __ATOMIC_SEQ_CST);
    if (KeGetCurrentIrql() <= 2) {
        for (ULONG pd = 0; pd < 3u; ++pd) {
            if (__atomic_exchange_n(&g_EpssPending[pd], 0u, __ATOMIC_ACQ_REL))
                OdinEpssApply(pd);
        }
    }
    ULONG_PTR h = (ULONG_PTR)Handle;
    BOOLEAN hOk = (h >= PEP_CPU_HANDLE_BASE && h < PEP_CPU_HANDLE_BASE + 8u);
    ULONG cpu = hOk ? (ULONG)(h - PEP_CPU_HANDLE_BASE) : 0u;
    ULONG d = OdinPepDomainOfCpu(cpu);
    PEP_DOM *dom = &g_PepDom[d];
    {
        ULONGLONG lr = (ULONGLONG)(ULONG_PTR)__builtin_return_address(0);
        __atomic_store_n(&g_LastProcNotif, Notification, __ATOMIC_RELAXED);
        __atomic_store_n(&g_LastProcCpu, cpu, __ATOMIC_RELAXED);
        __atomic_store_n(&g_LastProcIrql, (ULONG)KeGetCurrentIrql(), __ATOMIC_RELAXED);
        __atomic_store_n(&g_LastProcHandle, (ULONGLONG)h, __ATOMIC_RELAXED);
        __atomic_store_n(&g_LastProcLr, lr, __ATOMIC_RELAXED);
        OdinEvtRecord(2u, Notification, cpu, (ULONGLONG)h, (ULONGLONG)(ULONG_PTR)Data, lr);
    }
    BOOLEAN ok = (g_PepPerfOk != 0 && dom->N >= 2);

    switch (Notification) {
    case 0x01u: { /* QUERY_CAPABILITIES */
        if (Data) {
            PEP_PPM_QUERY_CAPABILITIES *c = (PEP_PPM_QUERY_CAPABILITIES *)Data;
            c->FeedbackCounterCount = ok ? 2u : 0u;
            c->IdleStateCount = 0u;
            c->PerformanceStatesSupported = ok ? 1 : 0;
            c->ParkingSupported = 0;
            c->DiscretePerformanceStateCount = ok ? (UCHAR)(dom->N > 255u ? 255u : dom->N) : 0;
            c->Reserved = 0;
            LONG lc = __atomic_add_fetch(&g_PepCapsLogCnt, 1, __ATOMIC_SEQ_CST);
            if (lc <= 20) {
                LBUF l; l.n = 0;
                LB_U(&l, "PEP_CAPS cpu=", cpu);
                LB_U(&l, " h=", hOk ? 1u : 0u);
                LB_U(&l, " fb=", c->FeedbackCounterCount);
                LB_U(&l, " ps=", c->PerformanceStatesSupported);
                LB_U(&l, " disc=", c->DiscretePerformanceStateCount);
                LB_Flush(&l);
            }
        }
        return TRUE;
    }
    case 0x09u: { /* QUERY_FEEDBACK_COUNTERS */
        if (Data) {
            PEP_PPM_QUERY_FEEDBACK_COUNTERS *q = (PEP_PPM_QUERY_FEEDBACK_COUNTERS *)Data;
            ULONG orig = q->Count;
            ULONG req = orig;
            if (req > 2u) req = 2u;
            ULONG maxmhz = dom->N ? dom->Opps[0].Perf : 1u;
            if (!maxmhz) maxmhz = 1u;
            PEP_PROCESSOR_FEEDBACK_COUNTER *ctrs = (PEP_PROCESSOR_FEEDBACK_COUNTER *)((UCHAR *)Data + 4);
            if (req >= 1u) { ctrs[0].Flags = 0x83u; ctrs[0].NominalRate = maxmhz; }
            if (req >= 2u) { ctrs[1].Flags = 0x8Bu; ctrs[1].NominalRate = maxmhz; }
            if (orig > 2u && orig <= 64u) {
                for (ULONG ci = 2u; ci < orig; ++ci) { ctrs[ci].Flags = 0u; ctrs[ci].NominalRate = 0u; }
            }
            LONG lc = __atomic_add_fetch(&g_PepCapsLogCnt, 1, __ATOMIC_SEQ_CST);
            if (lc <= 28) {
                LBUF l; l.n = 0;
                LB_U(&l, "PEP_QFB cpu=", cpu);
                LB_U(&l, " cnt=", req);
                LB_U(&l, " nom=", maxmhz);
                LB_Flush(&l);
            }
        }
        return TRUE;
    }
    case 0x0Au: { /* FEEDBACK_READ */
        if (Data) {
            PEP_PPM_FEEDBACK_READ *f = (PEP_PPM_FEEDBACK_READ *)Data;
            ULONG idx = f->CounterIndex;
            if (ok && idx < 2u) {
                ULONGLONG now = OdinCntvct();
                ULONGLONG dt = now - g_PepFbLast[d][idx];
                g_PepFbLast[d][idx] = now;
                if (dt == 0 || dt > (1ULL << 32)) dt = (1ULL << 20);
                ULONG maxmhz = dom->Opps[0].Perf;
                ULONG cur = OdinPepCurMhz(d);
                f->NominalCount = dt * (ULONGLONG)maxmhz;
                f->ActualCount = dt * (ULONGLONG)cur;
            } else {
                f->NominalCount = 0;
                f->ActualCount = 0;
            }
            LONG lc = __atomic_add_fetch(&g_PepFbLogCnt, 1, __ATOMIC_SEQ_CST);
            if (lc <= 8) {
                LBUF l; l.n = 0;
                LB_U(&l, "PEP_FB cpu=", cpu);
                LB_U(&l, " i=", idx);
                LB_H(&l, " nomc=", f->NominalCount, 16);
                LB_H(&l, " actc=", f->ActualCount, 16);
                LB_Flush(&l);
            }
        }
        return TRUE;
    }
    case 0x0Bu: { /* QUERY_PERF_CAPABILITIES */
        if (!ok) return FALSE;
        if (Data) {
            PEP_PPM_QUERY_PERF_CAPABILITIES *p = (PEP_PPM_QUERY_PERF_CAPABILITIES *)Data;
            p->HighestPerformance = dom->Opps[0].Perf;
            p->NominalPerformance = dom->Opps[0].Perf;
            p->LowestNonlinearPerformance = dom->Opps[dom->N - 1u].Perf;
            p->LowestPerformance = dom->Opps[dom->N - 1u].Perf;
            p->DomainId = d;
            p->DomainMembers = g_EpssNcores[d];
            LONG lc = __atomic_add_fetch(&g_PepCapsLogCnt, 1, __ATOMIC_SEQ_CST);
            if (lc <= 36) {
                LBUF l; l.n = 0;
                LB_U(&l, "PEP_PCAPS cpu=", cpu);
                LB_U(&l, " hi=", p->HighestPerformance);
                LB_U(&l, " lo=", p->LowestPerformance);
                LB_U(&l, " dom=", p->DomainId);
                LB_U(&l, " mem=", p->DomainMembers);
                LB_Flush(&l);
            }
        }
        return TRUE;
    }
    case 0x0Cu: { /* PERF_CONSTRAINTS */
        if (!ok) return FALSE;
        if (Data) {
            PEP_PPM_QUERY_PERF_CONSTRAINTS *c = (PEP_PPM_QUERY_PERF_CONSTRAINTS *)Data;
            c->GuaranteedPerformanceLimit = dom->Opps[0].Perf;
            c->LimitReasons = 0;
            LONG lc = __atomic_add_fetch(&g_PepCapsLogCnt, 1, __ATOMIC_SEQ_CST);
            if (lc <= 44) {
                LBUF l; l.n = 0;
                LB_U(&l, "PEP_CONSTR cpu=", cpu);
                LB_U(&l, " g=", c->GuaranteedPerformanceLimit);
                LB_U(&l, " r=", c->LimitReasons);
                LB_Flush(&l);
            }
        }
        return TRUE;
    }
    case 0x0Du: { /* PERF_SET legacy continuous: unsupported (discrete mode) */
        return FALSE;
    }
    case 0x29u: { /* QUERY_DISCRETE_PERF_STATES */
        if (!ok) return FALSE;
        if (Data) {
            PEP_PPM_QUERY_DISCRETE_PERF_STATES *q = (PEP_PPM_QUERY_DISCRETE_PERF_STATES *)Data;
            if (!q->States) return FALSE;
            ULONG want = q->Count;
            ULONG n = want < dom->N ? want : dom->N;
            for (ULONG i = 0; i < n; ++i) {
                q->States[i].Performance = dom->Opps[i].Perf;
                q->States[i].Frequency = dom->Opps[i].Perf;
                q->States[i].Reserved[0] = 0;
                q->States[i].Reserved[1] = 0;
                q->States[i].Reserved[2] = 0;
                q->States[i].Reserved[3] = 0;
            }
            for (ULONG i = n; i < want; ++i) {
                q->States[i].Performance = 0;
                q->States[i].Frequency = 0;
                q->States[i].Reserved[0] = 0;
                q->States[i].Reserved[1] = 0;
                q->States[i].Reserved[2] = 0;
                q->States[i].Reserved[3] = 0;
            }
            LONG lc = __atomic_add_fetch(&g_PepDiscLogCnt, 1, __ATOMIC_SEQ_CST);
            if (lc <= 20) {
                LBUF l; l.n = 0;
                LB_U(&l, "PEP_DISC cpu=", cpu);
                LB_U(&l, " want=", want);
                LB_U(&l, " n=", n);
                LB_U(&l, " f0=", n ? dom->Opps[0].Perf : 0u);
                LB_U(&l, " fN=", n ? dom->Opps[n - 1u].Perf : 0u);
                LB_Flush(&l);
            }
        }
        return TRUE;
    }
    case 0x2Au: { /* QUERY_DOMAIN_INFO */
        if (Data) {
            PEP_PPM_QUERY_DOMAIN_INFO *di = (PEP_PPM_QUERY_DOMAIN_INFO *)Data;
            di->DomainId = d;
            di->CoordinationType = 2; /* PROCESSOR_DOMAIN_COORDINATION_HW_ALL */
            di->IdleProcessorsDiscounted = 1;
            di->SchedulerDirectedTransitionsSupported = 1;
            di->AffinitizePerfSet = 1;
            di->WorstCaseTransitionLatency = 100;
            di->WorstCaseTransitionOverhead = 50;
            LONG lc = __atomic_add_fetch(&g_PepDomLogCnt, 1, __ATOMIC_SEQ_CST);
            if (lc <= 20) {
                LBUF l; l.n = 0;
                LB_U(&l, "PEP_DOMINFO cpu=", cpu);
                LB_U(&l, " dom=", d);
                LB_U(&l, " ct=", di->CoordinationType);
                LB_U(&l, " sdt=", di->SchedulerDirectedTransitionsSupported);
                LB_Flush(&l);
            }
        }
        return TRUE;
    }
    case 0x2Bu: { /* PERF_SET_STATE */
        if (Data) {
            PEP_PPM_PERF_SET_STATE *ps = (PEP_PPM_PERF_SET_STATE *)Data;
            UCHAR mn = ps->MinimumPerformanceState;
            UCHAR mx = ps->MaximumPerformanceState;
            UCHAR des = ps->DesiredPerformanceState;
            UCHAR epp = ps->EnergyPerformancePreference;
            if (ok) {
                ULONG idx = (des == 0xFFu) ? 0u : (ULONG)des;
                if (idx >= dom->N) idx = dom->N - 1u;
                KIRQL nowIrql = KeGetCurrentIrql();
                __atomic_store_n(&g_PepCpuDes[cpu & 7u], idx, __ATOMIC_RELEASE);
                ULONG vmask = __atomic_or_fetch(&g_PepCpuValidMask, 1u << (cpu & 7u), __ATOMIC_ACQ_REL);
                ULONG best = 0xffffffffu;
                ULONG c0 = (d == 0u) ? 0u : (d == 1u ? 4u : 7u);
                ULONG cn = g_EpssNcores[d];
                for (ULONG i = 0; i < cn; ++i) {
                    ULONG cc = c0 + i;
                    if (vmask & (1u << cc)) {
                        ULONG di2 = __atomic_load_n(&g_PepCpuDes[cc], __ATOMIC_ACQUIRE);
                        if (di2 >= dom->N) di2 = dom->N - 1u;
                        if (di2 < best) best = di2;
                    }
                }
                if (best == 0xffffffffu) best = 0u;
                ULONG lut = dom->Opps[best].LutIdx;
                g_PepCurIdx[d] = best;
                g_EpssTarget[d] = lut;
                __atomic_store_n(&g_EpssTargetValid[d], 1u, __ATOMIC_RELEASE);
                if (nowIrql <= 2) {
                    OdinEpssApply(d);
                } else {
                    __atomic_store_n(&g_EpssPending[d], 1u, __ATOMIC_RELEASE);
                }
                __atomic_add_fetch(&g_PepSetCnt, 1, __ATOMIC_SEQ_CST);
                LONG lc = __atomic_add_fetch(&g_PepSetLogCnt, 1, __ATOMIC_SEQ_CST);
                if (lc <= 110) {
                    ULONG hwv = 0xffu, lvv = 0xffu;
                    if (nowIrql <= 2 && g_EpssMap[d]) {
                        hwv = Rd32(g_EpssMap[d], 0x320) & 0xffu;
                        lvv = Rd32(g_EpssMap[d], 0x20) & 0xffu;
                    }
                    LBUF l; l.n = 0;
                    LB_U(&l, "PEP_SET cpu=", cpu);
                    LB_U(&l, " mn=", mn);
                    LB_U(&l, " mx=", mx);
                    LB_U(&l, " des=", des);
                    LB_U(&l, " epp=", epp);
                    LB_U(&l, " st=", idx);
                    LB_U(&l, " best=", best);
                    LB_U(&l, " lut=", lut);
                    LB_U(&l, " hw=", hwv);
                    LB_U(&l, " lv=", lvv);
                    LB_Flush(&l);
                }
            } else {
                LONG lc = __atomic_add_fetch(&g_PepSetLogCnt, 1, __ATOMIC_SEQ_CST);
                if (lc <= 8) {
                    LBUF l; l.n = 0;
                    LB_U(&l, "PEP_SET ok=0 cpu=", cpu);
                    LB_U(&l, " des=", des);
                    LB_Flush(&l);
                }
            }
        }
        return TRUE;
    }
    case 0x2Cu: { /* QUERY_PERF_EPP_SUPPORT */
        if (Data) *((UCHAR *)Data) = 0;
        return TRUE;
    }
    case 0x2Fu: { /* QUERY_AUTONOMOUS_SUPPORT */
        if (Data) *((UCHAR *)Data) = 0;
        return TRUE;
    }
    case 0x21u: /* PERF_CHECK_COMPLETE */
        return TRUE;
    case 0x22u: { /* LPI_SUPPORTED */
        if (Data) *((UCHAR *)Data) = 0; /* no PEP LPI override */
        LONG lc = __atomic_add_fetch(&g_PepLpiLogCnt, 1, __ATOMIC_SEQ_CST);
        if (lc <= 8) {
            LBUF l; l.n = 0;
            LB_U(&l, "PEP_LPI cpu=", cpu);
            LB_S(&l, " override=0");
            LB_Flush(&l);
        }
        return TRUE;
    }
    case 0x06u: /* IDLE_COMPLETE */
    case 0x14u: { /* TEST_IDLE_STATE */
        if (Notification == 0x14u && Data)
            ((PEP_PPM_TEST_IDLE_STATE *)Data)->VetoReason = 0;
        LONG lc = __atomic_add_fetch(&g_PepIdleLogCnt, 1, __ATOMIC_SEQ_CST);
        if (lc <= 12) {
            LBUF l; l.n = 0;
            LB_U(&l, "PEP_IDLE n=", Notification);
            LB_U(&l, " cpu=", cpu);
            LB_Flush(&l);
        }
        return TRUE;
    }
    case 0x07u: { /* IS_PROCESSOR_HALTED */
        if (Data) *((UCHAR *)Data) = 0; /* not halted: OS keeps wake path simple */
        return TRUE;
    }
    case 0x08u: { /* INITIATE_WAKE */
        if (Data) *((UCHAR *)Data) = 1; /* request interrupt for completion */
        return TRUE;
    }
    default: {
        LONG lc = __atomic_add_fetch(&g_PepUnhLogCnt, 1, __ATOMIC_SEQ_CST);
        if (lc <= 20) {
            LBUF l; l.n = 0;
            LB_U(&l, "PEP_UNH n=0x", Notification);
            LB_U(&l, " cpu=", cpu);
            LB_S(&l, " d0="); l.n += FmtHex64(l.b + l.n, Data ? *(ULONGLONG *)Data : 0, 16);
            LB_Flush(&l);
        }
        return FALSE;
    }
    }
}

static VOID OdinBuildOpps(VOID) {
    ULONG totalOk = 1;
    for (ULONG d = 0; d < 3u; ++d) {
        PEP_DOM *dom = &g_PepDom[d];
        dom->N = 0;
        UCHAR *b = g_EpssMap[d];
        if (!b) {
            totalOk = 0;
            LogCall("PEP_OPPS_MAPFAIL", d, 0, 0, 0);
            continue;
        }
        ULONG raw[40];
        /* Dump raw LUT rows (4 per line, 10 lines per domain) for diagnosis. */
        for (ULONG i = 0; i < 40u; i += 4u) {
            ULONG v0 = Rd32(b, 0x100u + (i + 0u) * 4u);
            ULONG v1 = Rd32(b, 0x100u + (i + 1u) * 4u);
            ULONG v2 = Rd32(b, 0x100u + (i + 2u) * 4u);
            ULONG v3 = Rd32(b, 0x100u + (i + 3u) * 4u);
            raw[i + 0u] = v0; raw[i + 1u] = v1; raw[i + 2u] = v2; raw[i + 3u] = v3;
            LogCall("EPSS_LUT", d, i,
                    ((ULONGLONG)v1 << 32) | v0,
                    ((ULONGLONG)v3 << 32) | v2);
        }
        /* Collect unique valid rows: src!=0, lval>0, keep first lut index per lval. */
        ULONG nl = 0;
        ULONG lvals[40];
        ULONG lidx[40];
        for (ULONG i = 0; i < 40u; ++i) {
            ULONG v = raw[i];
            if (v == 0 || v == 0xffffffffu) continue;
            ULONG src = (v >> 30) & 3u;
            ULONG lval = v & 0xffu;
            if (!src || !lval) continue;
            BOOLEAN dup = FALSE;
            for (ULONG k = 0; k < nl; ++k) {
                if (lvals[k] == lval) { dup = TRUE; break; }
            }
            if (dup) continue;
            lvals[nl] = lval;
            lidx[nl] = i;
            nl++;
        }
        /* Sort descending by lval (simple insertion sort). */
        for (ULONG i = 1; i < nl; ++i) {
            ULONG lv = lvals[i], li = lidx[i];
            LONG j = (LONG)i - 1;
            while (j >= 0 && lvals[j] < lv) {
                lvals[j + 1] = lvals[j];
                lidx[j + 1] = lidx[j];
                --j;
            }
            lvals[j + 1] = lv;
            lidx[j + 1] = li;
        }
        ULONG n = nl > 40u ? 40u : nl;
        dom->N = n;
        for (ULONG i = 0; i < n; ++i) {
            ULONG mhz = (lvals[i] * 192u) / 10u;
            dom->Opps[i].Perf = mhz;
            dom->Opps[i].Lval = lvals[i];
            dom->Opps[i].LutIdx = lidx[i];
        }
        LogCall("PEP_OPPS", d, n,
                n ? ((ULONGLONG)dom->Opps[0].Perf << 16) | dom->Opps[0].LutIdx : 0,
                n ? ((ULONGLONG)dom->Opps[n - 1u].Perf << 16) | dom->Opps[n - 1u].LutIdx : 0);
        if (n < 2u) totalOk = 0;
    }
    g_PepPerfOk = totalOk;
    LogCall("PEP_OPP_DONE", g_PepPerfOk, g_PepDom[0].N, g_PepDom[1].N, g_PepDom[2].N);
}

static NTSTATUS OdinPepRegisterPlugin(VOID) {
    PEP_INFORMATION pi;
    PEP_KERNEL_INFORMATION_V2 ki;
    MemZero(&pi, sizeof(pi));
    MemZero(&ki, sizeof(ki));
    pi.Version = 2;
    pi.Size = (USHORT)sizeof(pi);
    pi.AcceptDeviceNotification = (PVOID)OdinPepAcceptDevice;
    pi.AcceptProcessorNotification = (PVOID)OdinPepAcceptProcessor;
    pi.AcceptAcpiNotification = NULL;
    ki.Version = 2;
    ki.Size = (USHORT)sizeof(ki);
    NTSTATUS st = PoFxRegisterPluginEx(&pi, 0ULL, &ki);
    g_PepRegStatus = st;
    g_PepPlugin = ki.Plugin;
    LogCall("PEPREG", (ULONGLONG)(ULONG)st, (ULONG_PTR)ki.Plugin,
            (ULONG_PTR)OdinPepAcceptDevice, (ULONG_PTR)OdinPepAcceptProcessor);
    return st;
}

/* ---- v17a: read-only PoFx plugin / KCFG diagnostic (never registers) ---- */
static BOOLEAN OdinPepDiagCb(PVOID Handle, ULONG Notification, PVOID Data) {
    (void)Handle; (void)Notification; (void)Data;
    return TRUE;
}

static BOOLEAN OdinPtrOk(ULONG_PTR p) {
    return (p >> 48) == 0xFFFFu && (p & 7u) == 0;
}

static VOID OdinPepDiag(VOID) {
    ULONG_PTR fn = (ULONG_PTR)&PoFxRegisterPluginEx;
    ULONG_PTR kbase, head, cfg, p;
    if ((fn >> 48) != 0xFFFFu) {
        LogCall("PEPDIAG_BADFN", fn, 0, 0, 0);
        return;
    }
    kbase = fn - 0x5232b0ULL;
    if ((kbase & 0xFFFu) != 0) {
        LogCall("PEPDIAG_BADBASE", fn, kbase, 0, 0);
        return;
    }
    head = *(const volatile ULONG_PTR *)(kbase + 0xd84030ULL);
    cfg = *(const volatile ULONG_PTR *)(kbase + 0x1001940ULL);
    LogCall("PEPDIAG_KRNL", kbase, head, cfg, (ULONG_PTR)&OdinPepDiagCb);
    LogCall("PEPREGDIAG", (ULONGLONG)(ULONG)g_PepRegStatus, (ULONG_PTR)g_PepPlugin,
            ((ULONGLONG)g_PepPerfOk << 32) | ((ULONGLONG)g_PepDom[0].N << 16) |
            ((ULONGLONG)g_PepDom[1].N << 8) | g_PepDom[2].N,
            ((ULONGLONG)g_PepCurIdx[0] << 16) | ((ULONGLONG)g_PepCurIdx[1] << 8) | g_PepCurIdx[2]);
    LogCall("PEPCALL", (ULONGLONG)(ULONG)g_PepDevCb, (ULONGLONG)(ULONG)g_PepProcCb,
            (ULONGLONG)(ULONG)g_PepPrepAcc, ((ULONGLONG)(ULONG)g_PepSetCnt << 32) | g_PepCpuValidMask);
    LogCall("PEPSTATE", g_PepCurIdx[0], g_PepCurIdx[1], g_PepCurIdx[2],
            ((ULONGLONG)g_PepCpuDes[0] << 24) | ((ULONGLONG)g_PepCpuDes[4] << 16) |
            ((ULONGLONG)g_PepCpuDes[7] << 8) | (g_PepCpuDes[3] & 0xffu));
    {
        ULONG cb = 0;
        if (cfg && OdinPtrOk(cfg)) {
            ULONG_PTR da = (ULONG_PTR)&OdinPepDiagCb;
            UCHAR v = ((const volatile UCHAR *)cfg)[da >> 6];
            ULONG bit = (ULONG)((da >> 3) & 7u);
            if ((da & 0xfu) == 0) cb = (v >> bit) & 1u;
            else { bit &= ~1u; cb = (v >> bit) & 3u; }
        }
        LogCall("PEPDIAG_CFG", (ULONG_PTR)&OdinPepDiagCb, cb, 0, 0);
    }
    if (!OdinPtrOk(head))
        return;
    p = *(const volatile ULONG_PTR *)head;
    for (ULONG i = 0; i < 6; ++i) {
        if (!OdinPtrOk(p) || p == head)
            break;
        ULONG ver = *(const volatile USHORT *)(p + 0x10u);
        ULONG_PTR flags = *(const volatile ULONG_PTR *)(p + 0x18u);
        ULONG_PTR aDev = *(const volatile ULONG_PTR *)(p + 0x60u);
        ULONG_PTR aProc = *(const volatile ULONG_PTR *)(p + 0x68u);
        ULONG_PTR aAcpi = *(const volatile ULONG_PTR *)(p + 0x70u);
        ULONG_PTR fl = *(const volatile ULONG_PTR *)p;
        ULONG_PTR bl = *(const volatile ULONG_PTR *)(p + 8u);
        LogCall("PEP_PLUGIN", p, ((ULONG_PTR)(ver & 0xffffu) << 32) | (flags & 0xffffffffu), aDev, aProc);
        LogCall("PEP_PLUGIN2", p, aAcpi, fl, bl);
        if (OdinPtrOk(aProc)) {
            ULONG_PTR qb = aProc - 0x941a0ULL;
            if ((qb & 0xFFFu) == 0 && OdinPtrOk(qb)) {
                UCHAR pflags = *(const volatile UCHAR *)(qb + 0x1bd4faULL);
                ULONG park = *(const volatile ULONG *)(qb + 0x1c30bcULL);
                ULONG ndom = *(const volatile ULONG *)(qb + 0x22284cULL);
                ULONG_PTR tblA = *(const volatile ULONG_PTR *)(qb + 0x222850ULL);
                ULONG_PTR tblB = *(const volatile ULONG_PTR *)(qb + 0x222858ULL);
                ULONG_PTR tblC = *(const volatile ULONG_PTR *)(qb + 0x2228e8ULL);
                LogCall("QCPEP_GLOB", qb, ((ULONG_PTR)pflags << 32) | (park & 0xffffffffu), ndom, 0);
                LogCall("QCPEP_TBL", tblA, tblB, tblC, 0);
            }
        }
        if (fl == head)
            break;
        p = fl;
    }
}

static NTSTATUS PnpSyncCompletion(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context) {
    (void)DeviceObject;
    (void)Irp;
    KeSetEvent((PKEVENT)Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS ForwardPnpSync(PFDO_EXT ext, PIRP Irp) {
    KEVENT evt;
    KeInitializeEvent(&evt, SynchronizationEvent, FALSE);

    /* CopyCurrentIrpStackLocationToNext */
    PIO_STACK_LOCATION cur = IoGetCurrentIrpStackLocation(Irp);
    PIO_STACK_LOCATION nxt = cur - 1;
    MemCopy(nxt, cur, offsetof(IO_STACK_LOCATION, DeviceObject));
    nxt->Control = SL_INVOKE_ON_SUCCESS | SL_INVOKE_ON_ERROR | SL_INVOKE_ON_CANCEL;
    nxt->CompletionRoutine = (PVOID)PnpSyncCompletion;
    nxt->Context = &evt;

    NTSTATUS st = IoCallDriver(ext->Lower, Irp);
    if (st == STATUS_PENDING) {
        KeWaitForSingleObject(&evt, Executive, KernelMode, FALSE, NULL);
        st = Irp->IoStatus.Status;
    }
    return st;
}

static NTSTATUS OdinPepAddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT Pdo) {
    PDEVICE_OBJECT fdo = NULL;
    OdinLiveStart();
    NTSTATUS st = IoCreateDevice(DriverObject, sizeof(FDO_EXT), NULL,
                                 FILE_DEVICE_UNKNOWN, 0, FALSE, &fdo);
    if (!NT_SUCCESS(st) || !fdo) {
        LogCall("ADDDEV_FAIL", (ULONGLONG)(ULONG)st, 0, 0, 0);
        return st;
    }
    PFDO_EXT ext = (PFDO_EXT)fdo->DeviceExtension;
    MemZero(ext, sizeof(*ext));
    ext->Magic = FDO_MAGIC;
    ext->Pdo = Pdo;
    ext->Lower = IoAttachDeviceToDeviceStack(fdo, Pdo);
    if (!ext->Lower) {
        IoDeleteDevice(fdo);
        LogLine("ADDDEV_ATTACH_FAIL");
        return STATUS_UNSUCCESSFUL;
    }

    NTSTATUS stIf = IoRegisterDeviceInterface(Pdo, &GUID_QCOM_PEP_INTERFACE, NULL, &ext->SymLink);
    NTSTATUS stIcb = IoRegisterDeviceInterface(Pdo, &GUID_QCOM_PEP_ICB, NULL, &ext->SymLinkIcb);
    NTSTATUS stRes = IoRegisterDeviceInterface(Pdo, &GUID_QCOM_PEP_RES, NULL, &ext->SymLinkRes);
    LogCall("ADDDEV_OK", (ULONGLONG)(ULONG_PTR)fdo, (ULONGLONG)(ULONG_PTR)Pdo,
            (ULONGLONG)(ULONG)stIf, (ULONGLONG)(ULONG)stIcb);
    LogCall("ADDDEV_IFRES", (ULONGLONG)(ULONG)stRes, (ULONGLONG)(ULONG_PTR)ext->SymLinkRes.Buffer, 0, 0);

    fdo->Flags |= DO_BUFFERED_IO | DO_POWER_PAGABLE;
    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static NTSTATUS DispatchCreateClose(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    if (sp->MajorFunction == IRP_MJ_CREATE) {
        LONG c = __atomic_add_fetch(&g_CreateCnt, 1, __ATOMIC_SEQ_CST);
        if (c <= 64) LogCall("CREATE", (ULONGLONG)c, IsFdo(DeviceObject) ? 1 : 0, 0, 0);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS HandleQueryInterface(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    const QI_PARAMS *qi = (const QI_PARAMS *)&sp->Parameters.Others;
    const GUID *guid = qi->InterfaceType;
    USHORT reqSize = qi->Size;
    USHORT reqVer = qi->Version;
    PINTERFACE iface = qi->Interface;
    NTSTATUS st;

    __atomic_add_fetch(&g_QiCnt, 1, __ATOMIC_SEQ_CST);
    if (guid) LogGuid(IsFdo(DeviceObject) ? "QI_FDO" : "QI", guid, reqSize, reqVer);
    else LogLine("QI null-guid");

    if (iface && reqSize >= sizeof(INTERFACE)) {
        MemZero(iface, reqSize);
        iface->Size = reqSize;
        iface->Version = reqVer;
        iface->Context = (PVOID)DeviceObject;
        iface->InterfaceReference = StubRef;
        iface->InterfaceDereference = StubDeref;

        ULONG nSlots = (reqSize - (ULONG)sizeof(INTERFACE)) / (ULONG)sizeof(PVOID);
        PVOID *slots = (PVOID *)((PUCHAR)iface + sizeof(INTERFACE));
        ULONG maxSlots = (ULONG)(sizeof(g_StubTable) / sizeof(g_StubTable[0]));
        BOOLEAN isIcb = GuidEq(guid, &GUID_QCOM_PEP_ICB);
        BOOLEAN isAcd = GuidEq(guid, &GUID_QCOM_PEP_ACD);
        BOOLEAN isRes = GuidEq(guid, &GUID_QCOM_PEP_RES);
        for (ULONG i = 0; i < nSlots; ++i) {
            if (isIcb) {
                if (i == 0) slots[i] = (PVOID)IcbGetRouteBcms;
                else if (i == 1) slots[i] = (PVOID)IcbGetRouteCount;
                else slots[i] = (PVOID)IcbFailStub;
            } else if (isAcd) {
                slots[i] = (PVOID)IcbFailStub;
            } else if (isRes) {
                slots[i] = (i == 0) ? (PVOID)AcdResStub : (PVOID)IcbFailStub;
            } else {
                slots[i] = g_StubTable[i < maxSlots ? i : (maxSlots - 1)];
            }
        }
        st = STATUS_SUCCESS;
    } else {
        st = STATUS_INVALID_PARAMETER;
    }

    Irp->IoStatus.Status = st;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}

static NTSTATUS DispatchPnp(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    UCHAR mn = sp->MinorFunction;

    if (mn == IRP_MN_QUERY_INTERFACE) {
        if (IsFdo(DeviceObject)) {
            PFDO_EXT ext = (PFDO_EXT)DeviceObject->DeviceExtension;
            const QI_PARAMS *qi = (const QI_PARAMS *)&sp->Parameters.Others;
            if (qi->InterfaceType) LogGuid("QI_FDO_IN", qi->InterfaceType, qi->Size, qi->Version);
            NTSTATUS st = ForwardPnpSync(ext, Irp);
            if (NT_SUCCESS(st)) {
                Irp->IoStatus.Status = st;
                IoCompleteRequest(Irp, IO_NO_INCREMENT);
                return st;
            }
        }
        return HandleQueryInterface(DeviceObject, Irp);
    }

    if (!IsFdo(DeviceObject)) {
        NTSTATUS st = Irp->IoStatus.Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return st;
    }

    PFDO_EXT ext = (PFDO_EXT)DeviceObject->DeviceExtension;
    if (mn == IRP_MN_START_DEVICE) {
        NTSTATUS st = ForwardPnpSync(ext, Irp);
        if (NT_SUCCESS(st) && ext->SymLink.Buffer) {
            OdinPowerOnGpu();
            NTSTATUS st2 = IoSetDeviceInterfaceState(&ext->SymLink, TRUE);
            NTSTATUS st3 = ext->SymLinkIcb.Buffer ? IoSetDeviceInterfaceState(&ext->SymLinkIcb, TRUE) : STATUS_UNSUCCESSFUL;
            NTSTATUS st4 = ext->SymLinkRes.Buffer ? IoSetDeviceInterfaceState(&ext->SymLinkRes, TRUE) : STATUS_UNSUCCESSFUL;
            LogCall("FDO_START_OK", (ULONGLONG)(ULONG)st, (ULONGLONG)(ULONG)st2, (ULONGLONG)(ULONG)st3, (ULONGLONG)(ULONG)st4);
        } else {
            LogCall("FDO_START_DONE", (ULONGLONG)(ULONG)st, 0, 0, 0);
        }
        Irp->IoStatus.Status = st;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return st;
    }

    if (mn == IRP_MN_REMOVE_DEVICE) {
        if (ext->SymLink.Buffer) {
            IoSetDeviceInterfaceState(&ext->SymLink, FALSE);
            RtlFreeUnicodeString(&ext->SymLink);
            ext->SymLink.Buffer = NULL;
        }
        if (ext->SymLinkIcb.Buffer) {
            IoSetDeviceInterfaceState(&ext->SymLinkIcb, FALSE);
            RtlFreeUnicodeString(&ext->SymLinkIcb);
            ext->SymLinkIcb.Buffer = NULL;
        }
        if (ext->SymLinkRes.Buffer) {
            IoSetDeviceInterfaceState(&ext->SymLinkRes, FALSE);
            RtlFreeUnicodeString(&ext->SymLinkRes);
            ext->SymLinkRes.Buffer = NULL;
        }
        PDEVICE_OBJECT lower = ext->Lower;
        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoSkipCurrentIrpStackLocation(Irp);
        NTSTATUS st = IoCallDriver(lower, Irp);
        IoDetachDevice(lower);
        IoDeleteDevice(DeviceObject);
        return st;
    }

    if (mn == 0x01 || mn == 0x03 || mn == 0x04 || mn == 0x05 || mn == 0x06 || mn == 0x17) {
        Irp->IoStatus.Status = STATUS_SUCCESS;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(ext->Lower, Irp);
}

static NTSTATUS DispatchPower(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PoStartNextPowerIrp(Irp);
    if (IsFdo(DeviceObject)) {
        PFDO_EXT ext = (PFDO_EXT)DeviceObject->DeviceExtension;
        IoSkipCurrentIrpStackLocation(Irp);
        return PoCallDriver(ext->Lower, Irp);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS DispatchSysCtrl(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    if (IsFdo(DeviceObject)) {
        PFDO_EXT ext = (PFDO_EXT)DeviceObject->DeviceExtension;
        IoSkipCurrentIrpStackLocation(Irp);
        return IoCallDriver(ext->Lower, Irp);
    }
    NTSTATUS st = Irp->IoStatus.Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}

static NTSTATUS DispatchIoctl(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG inLen = sp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG outLen = sp->Parameters.DeviceIoControl.OutputBufferLength;

    if (code == IOCTL_ODINPEP_READLOG) {
        if (g_QcdxBuf && g_QcdxCap > 0) {
            UCHAR *buf = g_QcdxBuf;
            ULONG cap = g_QcdxCap;
            ULONG baseLo = (ULONG)g_QcdxBase;
            g_QcdxBuf = NULL;
            LogLine("--- QCDX CH0 TRACE ---");
            for (ULONG i = 0; i < cap; ++i) {
                const UCHAR *e = buf + i * QCDX_ENTRY_SIZE;
                ULONGLONG ts = *(const ULONGLONG *)(e + 0x00);
                ULONG seq    = *(const ULONG *)(e + 0x08);
                ULONG lrLo   = *(const ULONG *)(e + 0x0c);
                ULONG stVal  = *(const ULONG *)(e + 0x10);
                ULONG tid    = *(const ULONG *)(e + 0x24);
                if (ts == 0 && seq == 0 && tid == 0) continue;
                ULONG rva = lrLo - baseLo;
                LogCall("QTRC", ((ULONGLONG)seq << 32) | tid, stVal, rva,
                        ((ULONGLONG)(*(const ULONG *)(e + 0x14)) << 32) | (*(const ULONG *)(e + 0x18)));
            }
        }
        for (ULONG pd = 0; pd < 3u; ++pd) {
            if (__atomic_exchange_n(&g_EpssPending[pd], 0u, __ATOMIC_ACQ_REL))
                OdinEpssApply(pd);
        }
        OdinPepDiag();
        {
            ULONG hiLen = __atomic_load_n(&g_HiLogLen, __ATOMIC_ACQUIRE);
            if (hiLen > HI_LOG_CAP) hiLen = HI_LOG_CAP;
            if (hiLen > 0) {
                LogLine("--- HI-IRQL LOG ---");
                LogAppendRaw(g_HiLog, hiLen);
                LogLine("");
            }
        }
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

    if (code == IOCTL_ODINPEP_EPSS) {
        EPSS_RESP resp;
        MemZero(&resp, sizeof(resp));
        for (ULONG pd = 0; pd < 3u; ++pd) {
            if (__atomic_exchange_n(&g_EpssPending[pd], 0u, __ATOMIC_ACQ_REL))
                OdinEpssApply(pd);
        }
        if (inLen >= sizeof(EPSS_REQ) && Irp->AssociatedIrp.SystemBuffer) {
            EPSS_REQ req;
            MemCopy(&req, Irp->AssociatedIrp.SystemBuffer, sizeof(req));
            ULONG d = req.Domain;
            if (d < 3 && g_EpssMap[d]) {
                UCHAR *b = g_EpssMap[d];
                if (req.Op == 1) {
                    Wr32(b, 0x320, req.Val);
                    if (g_EpssDcvs[d] & 1) {
                        for (ULONG j = 1; j < g_EpssNcores[d]; ++j)
                            Wr32(b, 0x320 + j * 4, req.Val);
                    }
                    KeStallExecutionProcessor(50);
                    LONG lc = __atomic_add_fetch(&g_EpssIoctlLogs, 1, __ATOMIC_SEQ_CST);
                    if (lc <= 16) LogCall("EPSS_IOCW", d, req.Val, Rd32(b, 0x320), Rd32(b, 0x20));
                }
                resp.Enable = Rd32(b, 0x0);
                resp.Dcvs = Rd32(b, 0xb0);
                resp.Perf = Rd32(b, 0x320);
                resp.Perf1 = Rd32(b, 0x324);
                resp.Perf2 = Rd32(b, 0x328);
                resp.Perf3 = Rd32(b, 0x32c);
                resp.DomState = Rd32(b, 0x20);
                resp.Target = g_EpssTarget[d];
                resp.FixCnt = (ULONG)g_EpssFixCnt;
                resp.WatchLogs = (ULONG)g_EpssWatchLogs;
                resp.Valid = 1;
            } else {
                resp.Status = 1;
            }
        } else {
            resp.Status = 2;
        }
        ULONG copyLen = 0;
        if (Irp->AssociatedIrp.SystemBuffer && outLen > 0) {
            copyLen = outLen < (ULONG)sizeof(resp) ? outLen : (ULONG)sizeof(resp);
            MemCopy(Irp->AssociatedIrp.SystemBuffer, &resp, copyLen);
        }
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = copyLen;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }

    LONG c = __atomic_add_fetch(&g_IoctlCnt, 1, __ATOMIC_SEQ_CST);
    if (c <= 128) {
        LogCall(sp->MajorFunction == IRP_MJ_INTERNAL_DEVICE_CONTROL ? "IIOCTL" : "IOCTL",
                code, inLen, outLen, IsFdo(DeviceObject) ? (0x10000ULL | (ULONGLONG)c) : (ULONGLONG)c);
    }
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

static BOOLEAN ContainsSub(const CHAR *hay, ULONG len, const CHAR *sub) {
    ULONG slen = 0;
    while (sub[slen]) ++slen;
    if (slen == 0 || len < slen) return FALSE;
    for (ULONG i = 0; i + slen <= len; ++i) {
        ULONG j = 0;
        while (j < slen && hay[i + j] == sub[j]) ++j;
        if (j == slen) return TRUE;
    }
    return FALSE;
}

static VOID DbgCallback(PANSI_STRING Output, ULONG ComponentId, ULONG Level) {
    (void)ComponentId;
    (void)Level;
    if (!Output || !Output->Buffer || Output->Length == 0) return;
    ULONG len = Output->Length;
    if (len > 220) len = 220;
    if (!ContainsSub(Output->Buffer, len, "Smmu") &&
        !ContainsSub(Output->Buffer, len, "SMMU") &&
        !ContainsSub(Output->Buffer, len, "PIL") &&
        !ContainsSub(Output->Buffer, len, "Error") &&
        !ContainsSub(Output->Buffer, len, "QCDX")) {
        return;
    }
    LONG c = __atomic_add_fetch(&g_DbgCnt, 1, __ATOMIC_SEQ_CST);
    if (c > 80) return;
    CHAR buf[256];
    ULONG n = FmtStr(buf, "DBG: ");
    for (ULONG i = 0; i < len && n < 252; ++i) {
        CHAR ch = Output->Buffer[i];
        if (ch == '\r' || ch == '\n') continue;
        buf[n++] = (ch >= 0x20 && ch < 0x7f) ? ch : '.';
    }
    buf[n++] = '\r';
    buf[n++] = '\n';
    LogAppendRaw(buf, n);
}

/* ---- v18: live kernel logger thread -> existing preallocated non-resident file (raw-cluster readable) ---- */
static const WCHAR g_LiveLogPath0W[] = L"\\??\\C:\\woa-diag\\topaz_prev\\umd-1708.log";
static const WCHAR g_LiveLogPath1W[] = L"\\??\\C:\\woa-diag\\topaz_prev\\umd-1712.log";
static const WCHAR g_LiveLogPath2W[] = L"\\??\\C:\\woa-diag\\topaz_prev\\umd-1696.log";
#define LIVE_MAX_BYTES 700000u
static const CHAR g_LiveSentinel[] = "<ODIN-EOF>\r\n";

static __attribute__((noinline)) BOOLEAN OdinLiveWrite(HANDLE *ph, LONGLONG *pOff, const CHAR *data, ULONG len) {
    IO_STATUS_BLOCK iosb;
    LARGE_INTEGER off;
    if (!*ph || !len) return TRUE;
    if (*pOff >= (LONGLONG)LIVE_MAX_BYTES) return TRUE;
    if ((LONGLONG)len > (LONGLONG)LIVE_MAX_BYTES - *pOff)
        len = (ULONG)((LONGLONG)LIVE_MAX_BYTES - *pOff);
    iosb.Status = 0; iosb.Information = 0;
    off.QuadPart = *pOff;
    NTSTATUS st = ZwWriteFile(*ph, NULL, NULL, NULL, &iosb, (PVOID)data, len, &off, NULL);
    if (!NT_SUCCESS(st)) {
        g_LiveWriteErr = (ULONG)st;
        ZwClose(*ph);
        *ph = NULL;
        *pOff = 0;
        return FALSE;
    }
    *pOff += (LONGLONG)len;
    iosb.Status = 0; iosb.Information = 0;
    ZwFlushBuffersFile(*ph, &iosb);
    return TRUE;
}

static __attribute__((noinline)) BOOLEAN OdinLiveSeal(HANDLE *ph, LONGLONG *pOff) {
    IO_STATUS_BLOCK iosb;
    LARGE_INTEGER off;
    ULONG slen = (ULONG)(sizeof(g_LiveSentinel) - 1u);
    if (!*ph) return FALSE;
    if (*pOff + (LONGLONG)slen > (LONGLONG)LIVE_MAX_BYTES) return TRUE;
    iosb.Status = 0; iosb.Information = 0;
    off.QuadPart = *pOff;
    NTSTATUS st = ZwWriteFile(*ph, NULL, NULL, NULL, &iosb, (PVOID)g_LiveSentinel, slen, &off, NULL);
    if (!NT_SUCCESS(st)) {
        g_LiveWriteErr = (ULONG)st;
        ZwClose(*ph);
        *ph = NULL;
        *pOff = 0;
        return FALSE;
    }
    return TRUE;
}

static __attribute__((noinline)) VOID OdinLiveThread(PVOID Context) {
    UNICODE_STRING us;
    OBJECT_ATTRIBUTES oa;
    HANDLE h = NULL;
    LONGLONG fileOff = 0;
    ULONG logPos = 0;
    ULONG hiPos = 0;
    ULONG lastEvt = 0;
    ULONG loop = 0;
    CHAR buf[512];
    LARGE_INTEGER iv;
    ULONG openPath = 0;
    (void)Context;
    oa.Length = (ULONG)sizeof(oa);
    oa.RootDirectory = NULL;
    oa.ObjectName = &us;
    oa.Attributes = 0x00000240u; /* OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE */
    oa.SecurityDescriptor = NULL;
    oa.SecurityQualityOfService = NULL;
    iv.QuadPart = -300000LL; /* 30 ms */
    for (;;) {
        if (!h) {
            const WCHAR *paths[3];
            IO_STATUS_BLOCK iosb;
            NTSTATUS st = (NTSTATUS)0xC0000034L;
            paths[0] = g_LiveLogPath0W;
            paths[1] = g_LiveLogPath1W;
            paths[2] = g_LiveLogPath2W;
            for (ULONG pi = 0; pi < 3u && !h; ++pi) {
                RtlInitUnicodeString(&us, paths[pi]);
                oa.ObjectName = &us;
                iosb.Status = 0; iosb.Information = 0;
                st = ZwCreateFile(&h, 0x00100002u, &oa, &iosb, NULL,
                                  0x00000080u, 0x00000003u, 0x00000001u,
                                  0x00000062u, NULL, 0u);
                if (NT_SUCCESS(st) && h) { openPath = pi; break; }
                h = NULL;
            }
            if (!h) {
                __atomic_add_fetch(&g_LiveOpenTries, 1, __ATOMIC_RELAXED);
                g_LiveLastOpenSt = (ULONG)st;
                KeDelayExecutionThread(0, FALSE, &iv);
                continue;
            }
            __atomic_add_fetch(&g_LiveOpenOk, 1, __ATOMIC_RELAXED);
            fileOff = 0; logPos = 0; hiPos = 0; lastEvt = 0;
            {
                ULONG n = FmtStr(buf, "=== ODINPEP18 LIVE OPEN p=");
                n += FmtU32(buf + n, openPath);
                n += FmtStr(buf + n, " tries=");
                n += FmtU32(buf + n, (ULONG)__atomic_load_n(&g_LiveOpenTries, __ATOMIC_RELAXED));
                n += FmtStr(buf + n, " ok=");
                n += FmtU32(buf + n, (ULONG)__atomic_load_n(&g_LiveOpenOk, __ATOMIC_RELAXED));
                n += FmtStr(buf + n, " ===\r\n");
                if (!OdinLiveWrite(&h, &fileOff, buf, n)) continue;
                if (!OdinLiveSeal(&h, &fileOff)) continue;
            }
        }
        /* drain g_Log */
        for (ULONG guard = 0; guard < 64u; ++guard) {
            ULONG got = 0;
            KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_LogLock);
            ULONG len = g_LogLen;
            if (logPos < len) {
                ULONG avail = len - logPos;
                if (avail > sizeof(buf)) avail = sizeof(buf);
                MemCopy(buf, g_Log + logPos, avail);
                logPos += avail;
                got = avail;
            }
            KeReleaseSpinLock(&g_LogLock, irql);
            if (!got) break;
            if (!OdinLiveWrite(&h, &fileOff, buf, got)) break;
            if (got < sizeof(buf)) break;
        }
        /* drain g_HiLog */
        if (h) {
            ULONG hlen = __atomic_load_n(&g_HiLogLen, __ATOMIC_ACQUIRE);
            if (hlen > HI_LOG_CAP) hlen = HI_LOG_CAP;
            if (hiPos < hlen) {
                ULONG avail = hlen - hiPos;
                if (avail > sizeof(buf)) avail = sizeof(buf);
                MemCopy(buf, g_HiLog + hiPos, avail);
                if (OdinLiveWrite(&h, &fileOff, buf, avail)) hiPos += avail;
            }
        }
        if (!h) {
            KeDelayExecutionThread(0, FALSE, &iv);
            continue;
        }
        /* heartbeat every ~16 loops (~480 ms) */
        if ((loop++ & 15u) == 0u) {
            {
                LBUF l; l.n = 0;
                LB_S(&l, "HB dev=");
                l.n += FmtU32(l.b + l.n, (ULONG)__atomic_load_n(&g_PepDevCb, __ATOMIC_RELAXED));
                LB_S(&l, " proc=");
                l.n += FmtU32(l.b + l.n, (ULONG)__atomic_load_n(&g_PepProcCb, __ATOMIC_RELAXED));
                LB_S(&l, " reg=");
                l.n += FmtHex64(l.b + l.n, (ULONGLONG)(ULONG)g_PepRegStatus, 8);
                LB_S(&l, " ok=");
                l.n += FmtU32(l.b + l.n, g_PepPerfOk);
                LB_S(&l, " set=");
                l.n += FmtU32(l.b + l.n, (ULONG)__atomic_load_n(&g_PepSetCnt, __ATOMIC_RELAXED));
                LB_S(&l, " open=");
                l.n += FmtU32(l.b + l.n, (ULONG)__atomic_load_n(&g_LiveOpenOk, __ATOMIC_RELAXED));
                LB_S(&l, " werr=");
                l.n += FmtHex64(l.b + l.n, g_LiveWriteErr, 8);
                LB_S(&l, " N=");
                l.n += FmtU32(l.b + l.n, g_PepDom[0].N);
                l.b[l.n++] = '/';
                l.n += FmtU32(l.b + l.n, g_PepDom[1].N);
                l.b[l.n++] = '/';
                l.n += FmtU32(l.b + l.n, g_PepDom[2].N);
                l.b[l.n++] = '\r'; l.b[l.n++] = '\n';
                if (!OdinLiveWrite(&h, &fileOff, l.b, l.n)) {
                    KeDelayExecutionThread(0, FALSE, &iv);
                    continue;
                }
            }
            {
                LBUF l; l.n = 0;
                LB_S(&l, "HB2 ldev=0x");
                l.n += FmtHex64(l.b + l.n, g_LastDevNotif, 2);
                LB_S(&l, " lproc=0x");
                l.n += FmtHex64(l.b + l.n, g_LastProcNotif, 2);
                LB_S(&l, " lcpu=");
                l.n += FmtU32(l.b + l.n, g_LastProcCpu);
                LB_S(&l, " lh=0x");
                l.n += FmtHex64(l.b + l.n, g_LastProcHandle, 16);
                LB_S(&l, " irql=");
                l.n += FmtU32(l.b + l.n, g_LastDevIrql);
                l.b[l.n++] = '/';
                l.n += FmtU32(l.b + l.n, g_LastProcIrql);
                LB_S(&l, " lrD=0x");
                l.n += FmtHex64(l.b + l.n, g_LastDevLr, 16);
                LB_S(&l, " lrP=0x");
                l.n += FmtHex64(l.b + l.n, g_LastProcLr, 16);
                l.b[l.n++] = '\r'; l.b[l.n++] = '\n';
                if (!OdinLiveWrite(&h, &fileOff, l.b, l.n)) {
                    KeDelayExecutionThread(0, FALSE, &iv);
                    continue;
                }
            }
        }
        /* event ring drain every loop (~30 ms) */
        {
            ULONG curSeq = __atomic_load_n(&g_PepEvtSeq, __ATOMIC_ACQUIRE);
            if (curSeq != lastEvt) {
                ULONG start = lastEvt;
                if (curSeq > start && (curSeq - start) > 24u)
                    start = (curSeq > 24u) ? (curSeq - 24u) : 0u;
                for (ULONG s = start + 1u; s <= curSeq; ++s) {
                    PEP_EVT *e = &g_PepEvt[(s - 1u) & (PEP_EVT_N - 1u)];
                    if (__atomic_load_n(&e->Seq, __ATOMIC_ACQUIRE) != s) continue;
                    ULONG k = e->Kind, nf = e->Notif, cp = e->Cpu, iq = e->Irql;
                    ULONGLONG a = e->Arg, x = e->Aux, lr2 = e->Lr;
                    if (__atomic_load_n(&e->Seq, __ATOMIC_ACQUIRE) != s) continue;
                    LBUF l; l.n = 0;
                    LB_S(&l, "EVT s=");
                    l.n += FmtU32(l.b + l.n, s);
                    LB_S(&l, k == 1u ? " D n=0x" : " P n=0x");
                    l.n += FmtHex64(l.b + l.n, nf, 2);
                    LB_S(&l, " cpu=");
                    l.n += FmtU32(l.b + l.n, cp);
                    LB_S(&l, " iq=");
                    l.n += FmtU32(l.b + l.n, iq);
                    LB_S(&l, " a=0x");
                    l.n += FmtHex64(l.b + l.n, a, 16);
                    LB_S(&l, " x=0x");
                    l.n += FmtHex64(l.b + l.n, x, 16);
                    LB_S(&l, " lr=0x");
                    l.n += FmtHex64(l.b + l.n, lr2, 16);
                    l.b[l.n++] = '\r'; l.b[l.n++] = '\n';
                    if (!OdinLiveWrite(&h, &fileOff, l.b, l.n)) break;
                }
                lastEvt = curSeq;
            }
        }
        if (h) OdinLiveSeal(&h, &fileOff);
        KeDelayExecutionThread(0, FALSE, &iv);
    }
}

static __attribute__((noinline)) VOID OdinLiveStart(VOID) {
    HANDLE th = NULL;
    NTSTATUS tst;
    if (__atomic_exchange_n(&g_LiveStarted, 1, __ATOMIC_SEQ_CST))
        return;
    tst = PsCreateSystemThread(&th, 0x001F03FFu, NULL, NULL, NULL, OdinLiveThread, NULL);
    if (NT_SUCCESS(tst) && th) ZwClose(th);
    LogCall("LIVE_THR", (ULONGLONG)(ULONG)tst, (ULONG_PTR)th, 0, 0);
    if (!NT_SUCCESS(tst))
        __atomic_store_n(&g_LiveStarted, 0, __ATOMIC_SEQ_CST);
}

static VOID DriverUnload(PDRIVER_OBJECT DriverObject) {
    UNICODE_STRING sym;
    (void)DriverObject;
    DbgSetDebugPrintCallback(DbgCallback, FALSE);
    RtlInitUnicodeString(&sym, L"\\DosDevices\\QCOM_PEPDriver");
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

    KeInitializeSpinLock(&g_LogLock);
    LogLine("odinpep v18 (existing scratch file raw-cluster live log; per-30ms EVT drain) DriverEntry start");
    DbgSetDebugPrintCallback(DbgCallback, TRUE);

    for (ULONG i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; ++i) {
        DriverObject->MajorFunction[i] = DispatchDefault;
    }
    DriverObject->MajorFunction[IRP_MJ_CREATE] = DispatchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = DispatchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = DispatchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_PNP] = DispatchPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = DispatchPower;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = DispatchSysCtrl;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = DispatchIoctl;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = DispatchIoctl;
    DriverObject->DriverExtension->AddDevice = OdinPepAddDevice;
    DriverObject->DriverUnload = DriverUnload;

    RtlInitUnicodeString(&devName, L"\\Device\\QCOM_PEPDriver");
    RtlInitUnicodeString(&symName, L"\\DosDevices\\QCOM_PEPDriver");

    st = IoCreateDevice(DriverObject, 0, &devName, FILE_DEVICE_UNKNOWN, 0, FALSE, &g_DevObj);
    if (!NT_SUCCESS(st)) {
        LogCall("IoCreateDevice_FAIL", (ULONGLONG)(ULONG)st, 0, 0, 0);
        return STATUS_SUCCESS;
    }

    IoCreateSymbolicLink(&symName, &devName);
    g_DevObj->Flags |= DO_BUFFERED_IO;
    g_DevObj->Flags &= ~DO_DEVICE_INITIALIZING;

    LogLine("odinpep \\Device\\QCOM_PEPDriver ready");
    OdinLiveStart();
    OdinEpssVote();
    LogCall("DRV_EPSS_DONE", g_EpssMap[0] ? 1 : 0, g_EpssMap[1] ? 1 : 0, g_EpssMap[2] ? 1 : 0, 0);
    OdinBuildOpps();
    LogCall("DRV_OPPS_DONE", g_PepPerfOk, g_PepDom[0].N, g_PepDom[1].N, g_PepDom[2].N);
    OdinPepRegisterPlugin();
    LogCall("DRV_REG_DONE", (ULONGLONG)(ULONG)g_PepRegStatus, (ULONG_PTR)g_PepPlugin, 0, 0);
    return STATUS_SUCCESS;
}
