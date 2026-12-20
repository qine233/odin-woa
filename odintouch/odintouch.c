#include "wdm_min.h"
#include "OdinClocks.h"
#include "OdinTouchBoard.h"
#include "OdinTouchBus.h"
#include "FtsProtocol.h"
#include "OdinSpmiKeys.h"

static void *my_memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
    return dst;
}

static void *my_memset(void *dst, int c, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    for (size_t i = 0; i < n; i++) d[i] = (uint8_t)c;
    return dst;
}

void *memcpy(void *dst, const void *src, size_t n) { return my_memcpy(dst, src, n); }
void *memset(void *dst, int c, size_t n) { return my_memset(dst, c, n); }

/* ---- Windows 11 10-Finger Multi-Touch HID Report Descriptor ---- */
#define MAX_CONTACTS 10
#define REPORT_ID_TOUCH    0x01
#define REPORT_ID_MAXCOUNT 0x02
#define REPORT_ID_VOLUME   0x03
#define REPORT_ID_POWER    0x04

#define FINGER_COLLECTION \
    0x05, 0x0D,       /* Usage Page (Digitizers) */ \
    0x09, 0x22,       /* Usage (Finger) */ \
    0xA1, 0x02,       /* Collection (Logical) */ \
    0x09, 0x42,       /*   Usage (Tip Switch) */ \
    0x15, 0x00,       /*   Logical Minimum (0) */ \
    0x25, 0x01,       /*   Logical Maximum (1) */ \
    0x75, 0x01,       /*   Report Size (1) */ \
    0x95, 0x01,       /*   Report Count (1) */ \
    0x81, 0x02,       /*   Input (Data,Var,Abs) */ \
    0x95, 0x07,       /*   Report Count (7) - padding */ \
    0x81, 0x03,       /*   Input (Const,Var,Abs) */ \
    0x75, 0x08,       /*   Report Size (8) */ \
    0x95, 0x01,       /*   Report Count (1) */ \
    0x09, 0x51,       /*   Usage (Contact Identifier) */ \
    0x25, 0x7F,       /*   Logical Maximum (127) */ \
    0x81, 0x02,       /*   Input (Data,Var,Abs) */ \
    0x05, 0x01,       /*   Usage Page (Generic Desktop) */ \
    0x75, 0x10,       /*   Report Size (16) */ \
    0x55, 0x0E,       /*   Unit Exponent (-2) */ \
    0x65, 0x11,       /*   Unit (cm) */ \
    0x09, 0x30,       /*   Usage (X) */ \
    0x35, 0x00,       /*   Physical Minimum (0) */ \
    0x46, 0xAE, 0x02, /*   Physical Maximum (686 = 6.86 cm) */ \
    0x15, 0x00,       /*   Logical Minimum (0) */ \
    0x26, 0x2F, 0x2A, /*   Logical Maximum (10799) */ \
    0x81, 0x02,       /*   Input (Data,Var,Abs) */ \
    0x09, 0x31,       /*   Usage (Y) */ \
    0x46, 0xF8, 0x05, /*   Physical Maximum (1528 = 15.28 cm) */ \
    0x26, 0xBF, 0x5D, /*   Logical Maximum (23999) */ \
    0x81, 0x02,       /*   Input (Data,Var,Abs) */ \
    0xC0              /* End Collection */

static const UCHAR g_ReportDescriptor[] = {
    0x05, 0x0D,       /* Usage Page (Digitizers) */
    0x09, 0x04,       /* Usage (Touch Screen) */
    0xA1, 0x01,       /* Collection (Application) */
    0x85, REPORT_ID_TOUCH,
    FINGER_COLLECTION,
    FINGER_COLLECTION,
    FINGER_COLLECTION,
    FINGER_COLLECTION,
    FINGER_COLLECTION,
    FINGER_COLLECTION,
    FINGER_COLLECTION,
    FINGER_COLLECTION,
    FINGER_COLLECTION,
    FINGER_COLLECTION,
    0x05, 0x0D,       /* Usage Page (Digitizers) */
    0x25, MAX_CONTACTS,
    0x75, 0x08,       /* Report Size (8) */
    0x95, 0x01,       /* Report Count (1) */
    0x09, 0x54,       /* Usage (Contact Count) */
    0x81, 0x02,       /* Input (Data,Var,Abs) */
    0x09, 0x56,       /* Usage (Scan Time) */
    0x66, 0x01, 0x10, /* Unit (Seconds) */
    0x55, 0x0C,       /* Unit Exponent (-4 = 100us) */
    0x27, 0xFF, 0xFF, 0x00, 0x00,
    0x75, 0x10,       /* Report Size (16) */
    0x95, 0x01,       /* Report Count (1) */
    0x81, 0x02,       /* Input (Data,Var,Abs) */
    /* Feature Report: Contact Count Maximum */
    0x85, REPORT_ID_MAXCOUNT,
    0x09, 0x55,       /* Usage (Contact Count Maximum) */
    0x15, 0x00,
    0x25, MAX_CONTACTS,
    0x75, 0x08,
    0x95, 0x01,
    0xB1, 0x02,       /* Feature (Data,Var,Abs) */
    0xC0,             /* End Collection (Touch Screen) */
    /* Top-Level Collection 2: Volume Up / Volume Down (Consumer Control) */
    0x05, 0x0C,       /* Usage Page (Consumer) */
    0x09, 0x01,       /* Usage (Consumer Control) */
    0xA1, 0x01,       /* Collection (Application) */
    0x85, REPORT_ID_VOLUME,
    0x15, 0x00,
    0x25, 0x01,
    0x75, 0x01,
    0x95, 0x02,
    0x09, 0xE9,       /*   Usage (Volume Increment) - bit 0 */
    0x09, 0xEA,       /*   Usage (Volume Decrement) - bit 1 */
    0x81, 0x02,       /*   Input (Data,Var,Abs) */
    0x95, 0x06,
    0x81, 0x03,       /*   Input (Const,Var,Abs) - padding */
    0xC0,             /* End Collection */
    /* Top-Level Collection 3: Power Button (System Control) */
    0x05, 0x01,       /* Usage Page (Generic Desktop) */
    0x09, 0x80,       /* Usage (System Control) */
    0xA1, 0x01,       /* Collection (Application) */
    0x85, REPORT_ID_POWER,
    0x15, 0x00,
    0x25, 0x01,
    0x75, 0x01,
    0x95, 0x01,
    0x09, 0x81,       /*   Usage (System Power Down) - bit 0 */
    0x81, 0x02,       /*   Input (Data,Var,Abs) */
    0x95, 0x07,
    0x81, 0x03,       /*   Input (Const,Var,Abs) - padding */
    0xC0              /* End Collection */
};

#pragma pack(push, 1)
typedef struct _TOUCH_CONTACT {
    UCHAR  Flags;     /* bit 0 = TipSwitch */
    UCHAR  ContactId;
    USHORT X;
    USHORT Y;
} TOUCH_CONTACT;

typedef struct _TOUCH_INPUT_REPORT {
    UCHAR         ReportId;
    TOUCH_CONTACT Contacts[MAX_CONTACTS];
    UCHAR         ContactCount;
    USHORT        ScanTime;
} TOUCH_INPUT_REPORT;
#pragma pack(pop)

_Static_assert(sizeof(TOUCH_INPUT_REPORT) == 64, "TOUCH_INPUT_REPORT must be 64 bytes");

typedef struct _ODIN_SLOT {
    UCHAR  Active;
    UCHAR  WasDown;
    USHORT X;
    USHORT Y;
} ODIN_SLOT;

typedef struct _ODIN_TOUCH_EXT {
    volatile uint32_t *Gcc;
    volatile uint32_t *Se;
    volatile uint32_t *Wrap;
    volatile uint32_t *Tlmm;

    struct odin_ts_bus TsBus;
    struct fts_bus     FtsBus;

    KSPIN_LOCK Lock;
    PIRP       PendingReadIrp;
    UCHAR      QueuedReport[sizeof(TOUCH_INPUT_REPORT)];
    ULONG      QueuedReportLen;
    BOOLEAN    HasQueuedReport;

    ODIN_SLOT  Slots[MAX_CONTACTS];
    USHORT     ScanTime;

    BOOLEAN    StopThread;
    PVOID      ThreadObj;
} ODIN_TOUCH_EXT;

static uint32_t mmio_rd32(volatile uint32_t *base, uint32_t off) {
    uint32_t v = base[off / 4u];
    __asm__ volatile("dmb ld" ::: "memory");
    return v;
}

static void mmio_wr32(volatile uint32_t *base, uint32_t off, uint32_t val) {
    __asm__ volatile("dmb st" ::: "memory");
    base[off / 4u] = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

static uint32_t gcc_rd(void *ctx, uint32_t off) { return mmio_rd32((volatile uint32_t *)ctx, off); }
static void gcc_wr(void *ctx, uint32_t off, uint32_t val) { mmio_wr32((volatile uint32_t *)ctx, off, val); }
static void drv_delay_us(void *ctx, unsigned us) { (void)ctx; KeStallExecutionProcessor(us); }
static void drv_delay_ms(void *ctx, unsigned ms) {
    (void)ctx;
    LARGE_INTEGER interval;
    interval.QuadPart = -((LONGLONG)ms * 10000LL);
    KeDelayExecutionThread(KernelMode, FALSE, &interval);
}

static int fts_xfer_cb(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len, int keep_cs) {
    struct odin_ts_bus *bus = (struct odin_ts_bus *)ctx;
    return geni_spi_transfer(&bus->spi, tx, rx, len, keep_cs);
}

/* TLMM base mapped at 0x0F100000 (pin 0 starts at offset 0x0) */
static void tlmm_cfg_pin(volatile uint32_t *tlmm, uint32_t gpio, uint32_t mux, uint32_t bias,
                         uint32_t drive_ma, int oe, int out_high) {
    uint32_t off = gpio * TB_PIN_REG_SIZE;
    uint32_t ctl = tb_ctl_value(mux, bias, drive_ma, oe);
    if (oe) {
        mmio_wr32(tlmm, off + TB_PIN_IO_OFF, out_high ? (1u << TB_IO_OUT_SHIFT) : 0u);
    }
    mmio_wr32(tlmm, off + TB_PIN_CTL_OFF, ctl);
}

static uint32_t tlmm_read_in(volatile uint32_t *tlmm, uint32_t gpio) {
    return mmio_rd32(tlmm, gpio * TB_PIN_REG_SIZE + TB_PIN_IO_OFF) & 1u;
}

static void write_diag_file(const WCHAR *wpath, const char *msg, ULONG len) {
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE h = NULL;

    RtlInitUnicodeString(&path, wpath);
    my_memset(&oa, 0, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = 0x00000040u | 0x00000200u; /* OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE */

    if (NT_SUCCESS(ZwCreateFile(&h, 0x40000000u, &oa, &iosb, NULL, 0x80u, 1u, 5u, 0x22u, NULL, 0))) {
        ZwWriteFile(h, NULL, NULL, NULL, &iosb, (PVOID)msg, len, NULL, NULL);
        ZwClose(h);
    }
}

/* ---- display-state snapshot (diagnosing qcpep display corruption) ---- */
static uint32_t g_SnapBuf[0x20000 / 4 + 0x100 / 4 + 4];

static void disp_snapshot(unsigned idx) {
    PHYSICAL_ADDRESS pa;
    volatile uint32_t *gcc_disp, *gcc_ahb, *dispcc;
    uint32_t n = 0;
    WCHAR wpath[] = L"\\SystemRoot\\odin_disp_00.bin";
    wpath[22] = (WCHAR)(L'0' + (idx / 10) % 10);
    wpath[23] = (WCHAR)(L'0' + idx % 10);

    /* GCC display block 0x127000..0x127100 (always readable) */
    pa.QuadPart = 0x00127000ULL;
    gcc_disp = (volatile uint32_t *)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    if (!gcc_disp) return;
    g_SnapBuf[n++] = 0x4F44534Eu; /* magic */
    g_SnapBuf[n++] = idx;
    for (uint32_t i = 0; i < 0x100 / 4; i++) g_SnapBuf[n++] = gcc_disp[i];
    uint32_t disp_ahb = gcc_disp[0x004 / 4];
    MmUnmapIoSpace((PVOID)gcc_disp, 0x1000);
    (void)gcc_ahb;

    /* DISP_CC only if GCC_DISP_AHB_CLK is running (CLK_OFF bit31 == 0) */
    g_SnapBuf[n++] = disp_ahb;
    if ((disp_ahb & 0x80000000u) == 0u) {
        pa.QuadPart = 0x0AF00000ULL;
        dispcc = (volatile uint32_t *)MmMapIoSpaceEx(pa, 0x20000, PAGE_READWRITE | PAGE_NOCACHE);
        if (dispcc) {
            for (uint32_t i = 0; i < 0x20000 / 4; i++) g_SnapBuf[n++] = dispcc[i];
            MmUnmapIoSpace((PVOID)dispcc, 0x20000);
        }
    }
    write_diag_file(wpath, (const char *)g_SnapBuf, n * 4u);
}

static void write_diag_log(const char *msg, ULONG len) {
    static const WCHAR log_path[] = L"\\SystemRoot\\odintouch.log";
    write_diag_file(log_path, msg, len);
}

static int fmt_hex32(char *p, uint32_t v) {
    static const char hx[] = "0123456789abcdef";
    for (int i = 7; i >= 0; i--) p[7 - i] = hx[(v >> (i * 4)) & 0xF];
    return 8;
}

static int fmt_int(char *p, int v) {
    char tmp[16];
    int n = 0, neg = 0;
    unsigned u;
    if (v < 0) { neg = 1; u = (unsigned)(-v); } else { u = (unsigned)v; }
    if (u == 0) tmp[n++] = '0';
    while (u > 0) { tmp[n++] = (char)('0' + (u % 10)); u /= 10; }
    int out = 0;
    if (neg) p[out++] = '-';
    while (n > 0) p[out++] = tmp[--n];
    return out;
}

static int fmt_str(char *p, const char *s) {
    int n = 0;
    while (s[n]) { p[n] = s[n]; n++; }
    return n;
}

static PIRP pop_pending_read_irp_locked(ODIN_TOUCH_EXT *ext) {
    PIRP candidate = ext->PendingReadIrp;
    if (candidate != NULL && IoSetCancelRoutine(candidate, NULL) != NULL) {
        ext->PendingReadIrp = NULL;
        return candidate;
    }
    return NULL;
}

static VOID OdinCancelReadIrp(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    IoReleaseCancelSpinLock(Irp->CancelIrql);
    PHID_DEVICE_EXTENSION hidExt = (PHID_DEVICE_EXTENSION)DeviceObject->DeviceExtension;
    ODIN_TOUCH_EXT *ext = (ODIN_TOUCH_EXT *)hidExt->MiniDeviceExtension;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
    if (ext->PendingReadIrp == Irp) {
        ext->PendingReadIrp = NULL;
    }
    KeReleaseSpinLock(&ext->Lock, irql);
    Irp->IoStatus.Status = STATUS_CANCELLED;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

static void submit_report_raw(ODIN_TOUCH_EXT *ext, const void *buf, ULONG len) {
    PIRP irp = NULL;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
    irp = pop_pending_read_irp_locked(ext);
    if (irp == NULL && len <= sizeof(ext->QueuedReport)) {
        my_memcpy(ext->QueuedReport, buf, len);
        ext->QueuedReportLen = len;
        ext->HasQueuedReport = TRUE;
    }
    KeReleaseSpinLock(&ext->Lock, irql);

    if (irp != NULL) {
        PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
        ULONG outLen = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (irp->UserBuffer != NULL && outLen >= len) {
            my_memcpy(irp->UserBuffer, buf, len);
            irp->IoStatus.Status = STATUS_SUCCESS;
            irp->IoStatus.Information = len;
        } else {
            irp->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
            irp->IoStatus.Information = 0;
        }
        IoCompleteRequest(irp, IO_NO_INCREMENT);
    }
}

static void submit_report(ODIN_TOUCH_EXT *ext, const TOUCH_INPUT_REPORT *rep) {
    submit_report_raw(ext, rep, sizeof(*rep));
}

static int rpmh_enable_ldoc2(uint32_t *out_addr, uint32_t *out_st) {
    PHYSICAL_ADDRESS pa;
    uint32_t vrm_addr = 0;

    pa.QuadPart = 0x80860000ULL;
    volatile uint8_t *cdb = (volatile uint8_t *)MmMapIoSpaceEx(pa, 0x20000, PAGE_READWRITE | PAGE_NOCACHE);
    if (cdb) {
        for (uint32_t off = 0; off + 24u <= 0x20000u; off += 8u) {
            if (cdb[off] == 'l' && cdb[off + 1] == 'd' && cdb[off + 2] == 'o' &&
                cdb[off + 3] == 'c' && cdb[off + 4] == '2' && cdb[off + 5] == 0 &&
                cdb[off + 6] == 0 && cdb[off + 7] == 0) {
                vrm_addr = *(volatile uint32_t *)(cdb + off + 16u);
                break;
            }
        }
        MmUnmapIoSpace((PVOID)cdb, 0x20000);
    }
    *out_addr = vrm_addr;
    if (vrm_addr == 0) return -2;

    pa.QuadPart = 0x18220000ULL; /* APPS HLOS RSC DRV2 */
    volatile uint32_t *rsc = (volatile uint32_t *)MmMapIoSpaceEx(pa, 0x10000, PAGE_READWRITE | PAGE_NOCACHE);
    if (!rsc) return -12;

    uint32_t t = 0x0D00u + 0x2A0u; /* Active TCS 1 (avoid colliding with qcpep on TCS 0) */
    int idle = 0;
    for (int i = 0; i < 2000; i++) {
        if (mmio_rd32(rsc, t + 0x18u) & 1u) { idle = 1; break; }
        drv_delay_us(NULL, 10);
    }
    if (!idle) {
        *out_st = mmio_rd32(rsc, t + 0x18u);
        MmUnmapIoSpace((PVOID)rsc, 0x10000);
        return -16; /* EBUSY */
    }
    uint32_t ctrl = mmio_rd32(rsc, t + 0x14u);
    ctrl &= ~(1u << 16);
    mmio_wr32(rsc, t + 0x14u, ctrl);

    uint32_t addrs[3] = { vrm_addr + 0u, vrm_addr + 4u, vrm_addr + 8u };
    uint32_t datas[3] = { 1800u, 1u, 7u }; /* 1800 mV, ENABLE=1, MODE=NPM(7) */
    uint32_t msgid = 8u | (1u << 8) | (1u << 16); /* LEN=8 | RESP_REQ | WRITE */
    for (uint32_t i = 0; i < 3u; i++) {
        mmio_wr32(rsc, t + 0x30u + i * 0x14u, msgid);
        mmio_wr32(rsc, t + 0x34u + i * 0x14u, addrs[i]);
        mmio_wr32(rsc, t + 0x38u + i * 0x14u, datas[i]);
    }
    mmio_wr32(rsc, t + 0x10u, 0x7u); /* CMD_WAIT_FOR_CMPL */
    mmio_wr32(rsc, t + 0x1Cu, 0x7u); /* CMD_ENABLE */
    mmio_wr32(rsc, t + 0x14u, (1u << 16));
    mmio_wr32(rsc, t + 0x14u, (1u << 16) | (1u << 24));

    uint32_t st = 0;
    int done = 0;
    for (int i = 0; i < 20000; i++) {
        st = mmio_rd32(rsc, t + 0x18u);
        if (st & 1u) { done = 1; break; }
        drv_delay_us(NULL, 10);
    }
    mmio_wr32(rsc, 0x0D00u + 0x08u, 2u); /* IRQ_CLEAR TCS 1 */
    *out_st = st;
    MmUnmapIoSpace((PVOID)rsc, 0x10000);
    return done ? 0 : -110;
}

static void odin_touch_thread(PVOID ctx) {
    ODIN_TOUCH_EXT *ext = (ODIN_TOUCH_EXT *)ctx;
    PHYSICAL_ADDRESS pa;
    struct og_io gcc_io;
    const struct og_rate *xo_rate = NULL;
    uint32_t vote = 0, s3cfg = 0, ldoc2_addr = 0, ldoc2_st = 0, irq_in = 0;
    int rc_ldoc2 = -1, rc_rcg = -1, rc_info = -1, rc_cfg = -1, rc_rdy = -1, rc_spi4 = -1, rc_id = -1, rc_scan = -1;
    uint8_t id0 = 0, id1 = 0;

    rc_ldoc2 = rpmh_enable_ldoc2(&ldoc2_addr, &ldoc2_st);
    drv_delay_ms(NULL, 10);

    pa.QuadPart = OG_GCC_BASE;
    ext->Gcc = (volatile uint32_t *)MmMapIoSpaceEx(pa, 0x60000, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = TB_SE_BASE;
    ext->Se = (volatile uint32_t *)MmMapIoSpaceEx(pa, TB_SE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = TB_WRAPPER_BASE;
    ext->Wrap = (volatile uint32_t *)MmMapIoSpaceEx(pa, TB_WRAPPER_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = TB_TLMM_BASE + TB_PIN_REG_BASE;
    ext->Tlmm = (volatile uint32_t *)MmMapIoSpaceEx(pa, 0xD0000, PAGE_READWRITE | PAGE_NOCACHE);

    if (ext->Gcc && ext->Se && ext->Wrap && ext->Tlmm) {
        gcc_io.ctx = (void *)ext->Gcc;
        gcc_io.rd = gcc_rd;
        gcc_io.wr = gcc_wr;
        gcc_io.delay_us = drv_delay_us;

        vote = mmio_rd32(ext->Gcc, OG_VOTE_52008);
        vote |= (1u << OG_QUP1_CORE_2X_VOTE_BIT)
              | (1u << OG_QUP1_CORE_VOTE_BIT)
              | (1u << OG_M_AHB_VOTE_BIT)
              | (1u << OG_S_AHB_VOTE_BIT)
              | (1u << OG_SE11_VOTE_BIT);
        mmio_wr32(ext->Gcc, OG_VOTE_52008, vote);
        drv_delay_us(NULL, 200);

        if (og_rate_lookup(og_ser_rates, sizeof(og_ser_rates)/sizeof(og_ser_rates[0]), OG_RATE_XO_HZ, &xo_rate) == OG_OK) {
            rc_rcg = og_rcg_set_rate(&gcc_io, OG_SE11_RCG, xo_rate, 1);
        }
        drv_delay_us(NULL, 200);
        vote  = mmio_rd32(ext->Gcc, OG_VOTE_52008);
        s3cfg = mmio_rd32(ext->Gcc, OG_SE11_CFG);

        tlmm_cfg_pin(ext->Tlmm, TB_AVDD_GPIO, TB_FUNC_GPIO_MUX, TB_TS_BIAS_ACTIVE, TB_TS_DRIVE_ACTIVE_MA, 1, 1);
        drv_delay_ms(NULL, 10);
        tlmm_cfg_pin(ext->Tlmm, TB_GPIO_SPI_A,  TB_FUNC_QUP11_MUX, TB_SPI_BIAS_ODIN, TB_SPI_DRIVE_MA, 0, 0);
        tlmm_cfg_pin(ext->Tlmm, TB_GPIO_SPI_B,  TB_FUNC_QUP11_MUX, TB_SPI_BIAS_ODIN, TB_SPI_DRIVE_MA, 0, 0);
        tlmm_cfg_pin(ext->Tlmm, TB_GPIO_SPI_C,  TB_FUNC_QUP11_MUX, TB_SPI_BIAS_ODIN, TB_SPI_DRIVE_MA, 0, 0);
        tlmm_cfg_pin(ext->Tlmm, TB_GPIO_SPI_CS, TB_FUNC_QUP11_MUX, TB_SPI_BIAS_ODIN, TB_SPI_DRIVE_MA, 0, 0);
        tlmm_cfg_pin(ext->Tlmm, TB_GPIO_IRQ,    TB_FUNC_GPIO_MUX,  TB_TS_BIAS_ACTIVE, TB_TS_DRIVE_ACTIVE_MA, 0, 0);
        tlmm_cfg_pin(ext->Tlmm, TB_GPIO_RESET,  TB_FUNC_GPIO_MUX,  TB_TS_BIAS_ACTIVE, TB_TS_DRIVE_ACTIVE_MA, 1, 0);
        drv_delay_ms(NULL, 10);
        tlmm_cfg_pin(ext->Tlmm, TB_GPIO_RESET,  TB_FUNC_GPIO_MUX,  TB_TS_BIAS_ACTIVE, TB_TS_DRIVE_ACTIVE_MA, 1, 1);
        drv_delay_ms(NULL, 30);
        irq_in = tlmm_read_in(ext->Tlmm, TB_GPIO_IRQ);

        if ((s3cfg & OG_BRANCH_CLK_OFF) == 0u) {
            struct odin_ts_io ts_io;
            ts_io.se_ctx = (void *)ext->Se;
            ts_io.wrapper_ctx = (void *)ext->Wrap;
            ts_io.delay_ctx = NULL;
            ts_io.delay_us = drv_delay_us;

            if (odin_ts_prepare(&ext->TsBus, &ts_io) == 0) {
                rc_info = odin_ts_read_info(&ext->TsBus);
                if (rc_info == 0) {
                    rc_cfg = odin_ts_configure(&ext->TsBus, OG_RATE_XO_HZ);
                    if (rc_cfg == 0) {
                        ext->FtsBus.ctx = &ext->TsBus;
                        ext->FtsBus.xfer = fts_xfer_cb;
                        ext->FtsBus.delay_us = drv_delay_us;
                        ext->FtsBus.delay_ms = drv_delay_ms;

                        rc_rdy  = fts_wait_controller_ready(&ext->FtsBus);
                        rc_spi4 = fts_spi4_mode_set(&ext->FtsBus);
                        drv_delay_ms(NULL, 10);
                        rc_id   = fts_read_chip_id(&ext->FtsBus, &id0, &id1);
                        rc_scan = fts_scan_mode_set(&ext->FtsBus, FTS_SCAN_MODE_ACTIVE, FTS_SCAN_ENABLE_SENSING);
                    }
                }
            }
        }
    }

    /* Write startup diagnostic log to \SystemRoot\odintouch.log */
    char logbuf[320];
    int p = 0;
    p += fmt_str(logbuf + p, "OdinTouch ldoc2="); p += fmt_int(logbuf + p, rc_ldoc2);
    p += fmt_str(logbuf + p, "(");                p += fmt_hex32(logbuf + p, ldoc2_addr);
    p += fmt_str(logbuf + p, "/");                p += fmt_hex32(logbuf + p, ldoc2_st);
    p += fmt_str(logbuf + p, ") irq=");           p += fmt_int(logbuf + p, (int)irq_in);
    p += fmt_str(logbuf + p, " vote=");           p += fmt_hex32(logbuf + p, vote);
    p += fmt_str(logbuf + p, " s3=");             p += fmt_hex32(logbuf + p, s3cfg);
    p += fmt_str(logbuf + p, " rcg=");            p += fmt_int(logbuf + p, rc_rcg);
    p += fmt_str(logbuf + p, " info=");           p += fmt_int(logbuf + p, rc_info);
    p += fmt_str(logbuf + p, " cfg=");            p += fmt_int(logbuf + p, rc_cfg);
    p += fmt_str(logbuf + p, " rdy=");            p += fmt_int(logbuf + p, rc_rdy);
    p += fmt_str(logbuf + p, " spi4=");           p += fmt_int(logbuf + p, rc_spi4);
    p += fmt_str(logbuf + p, " id=");             p += fmt_int(logbuf + p, rc_id);
    p += fmt_str(logbuf + p, "(");                p += fmt_hex32(logbuf + p, ((uint32_t)id0 << 8) | id1);
    p += fmt_str(logbuf + p, ") scan=");          p += fmt_int(logbuf + p, rc_scan);
    logbuf[p++] = '\r'; logbuf[p++] = '\n';
    write_diag_log(logbuf, (ULONG)p);

    /* Dump USB DWC3/xHCI registers at startup and again at ~20s into \SystemRoot\odinusb.log */
    volatile uint32_t *usb = NULL;
    {
        PHYSICAL_ADDRESS upa;
        upa.QuadPart = 0x0A600000ULL;
        usb = (volatile uint32_t *)MmMapIoSpaceEx(upa, 0x100000, PAGE_READWRITE | PAGE_NOCACHE);
    }
    static const WCHAR usb_log_path[] = L"\\SystemRoot\\odinusb.log";
    uint32_t usb_ticks = 0;

    /* Map SPMI PMIC arbiter read-only observer for hardware Volume/Power keys */
    struct zk_arbiter spmi_arb;
    struct zk_keys spmi_keys;
    my_memset(&spmi_arb, 0, sizeof(spmi_arb));
    spmi_keys.pon = -1;
    spmi_keys.gpio = -1;
    int spmi_ok = 0;
    {
        PHYSICAL_ADDRESS spa;
        spa.QuadPart = 0x0C440000ULL;
        spmi_arb.core = (volatile uint32_t *)MmMapIoSpaceEx(spa, 0x2000, PAGE_READWRITE | PAGE_NOCACHE);
        spa.QuadPart = 0x0C40A000ULL;
        spmi_arb.cnfg = (volatile uint32_t *)MmMapIoSpaceEx(spa, 0x2000, PAGE_READWRITE | PAGE_NOCACHE);
        spa.QuadPart = 0x0E600000ULL;
        spmi_arb.obs  = (volatile uint32_t *)MmMapIoSpaceEx(spa, 0x10000, PAGE_READWRITE | PAGE_NOCACHE);
        spmi_arb.ee   = 0;
        if (spmi_arb.core && spmi_arb.cnfg && spmi_arb.obs && zk_open(&spmi_arb, &spmi_keys) == 0) {
            spmi_ok = 1;
        }
    }
    uint8_t prev_keys = 0;

    /* Main touch + hardware keys polling loop (8ms = 125 Hz) */
    uint8_t raw[FTS_EVENT_SIZE * MAX_CONTACTS];
    while (!ext->StopThread) {
        if (spmi_ok && (usb_ticks % 3u) == 0u) {
            uint8_t cur_keys = 0;
            if (zk_sample(&spmi_arb, &spmi_keys, &cur_keys) == 0 && cur_keys != prev_keys) {
                uint8_t diff = cur_keys ^ prev_keys;
                if (diff & (ZK_KEY_VOLUP | ZK_KEY_VOLDOWN)) {
                    UCHAR vrep[2];
                    vrep[0] = REPORT_ID_VOLUME;
                    vrep[1] = (UCHAR)(((cur_keys & ZK_KEY_VOLUP) ? 0x01u : 0x00u) |
                                      ((cur_keys & ZK_KEY_VOLDOWN) ? 0x02u : 0x00u));
                    submit_report_raw(ext, vrep, sizeof(vrep));
                }
                if (diff & ZK_KEY_POWER) {
                    UCHAR prep[2];
                    prep[0] = REPORT_ID_POWER;
                    prep[1] = (UCHAR)((cur_keys & ZK_KEY_POWER) ? 0x01u : 0x00u);
                    submit_report_raw(ext, prep, sizeof(prep));
                }
                prev_keys = cur_keys;
            }
        }
        if (usb && (usb_ticks == 0 || usb_ticks == 2500)) {
            char ubuf[256];
            int q = 0;
            q += fmt_str(ubuf + q, usb_ticks == 0 ? "T0 " : "T20 ");
            q += fmt_str(ubuf + q, "snps="); q += fmt_hex32(ubuf + q, mmio_rd32(usb, 0xC120));
            q += fmt_str(ubuf + q, " gctl="); q += fmt_hex32(ubuf + q, mmio_rd32(usb, 0xC110));
            q += fmt_str(ubuf + q, " u2=");   q += fmt_hex32(ubuf + q, mmio_rd32(usb, 0xC200));
            q += fmt_str(ubuf + q, " u3=");   q += fmt_hex32(ubuf + q, mmio_rd32(usb, 0xC2C0));
            q += fmt_str(ubuf + q, " hs=");   q += fmt_hex32(ubuf + q, mmio_rd32(usb, 0xF8810));
            q += fmt_str(ubuf + q, " gen=");  q += fmt_hex32(ubuf + q, mmio_rd32(usb, 0xF8808));
            q += fmt_str(ubuf + q, " cmd=");  q += fmt_hex32(ubuf + q, mmio_rd32(usb, 0x0020));
            q += fmt_str(ubuf + q, " sts=");  q += fmt_hex32(ubuf + q, mmio_rd32(usb, 0x0024));
            q += fmt_str(ubuf + q, " p1=");   q += fmt_hex32(ubuf + q, mmio_rd32(usb, 0x0420));
            q += fmt_str(ubuf + q, " p2=");   q += fmt_hex32(ubuf + q, mmio_rd32(usb, 0x0430));
            ubuf[q++] = '\r'; ubuf[q++] = '\n';
            write_diag_file(usb_log_path, ubuf, (ULONG)q);
        }
        usb_ticks++;
        drv_delay_ms(NULL, 8);
        if (rc_cfg != 0) continue;

        /* Poll FIFO whenever IRQ (GPIO 23, active-low) is low OR any finger is currently down */
        int any_down = 0;
        for (int i = 0; i < MAX_CONTACTS; i++) if (ext->Slots[i].Active) any_down = 1;
        if (!any_down && tlmm_read_in(ext->Tlmm, TB_GPIO_IRQ) != 0u) {
            continue;
        }

        unsigned remaining = 0;
        int count = fts_fifo_read_events(&ext->FtsBus, raw, MAX_CONTACTS, &remaining);
        if (count <= 0) continue;

        int dirty = 0;
        for (int i = 0; i < count; i++) {
            const uint8_t *ev = raw + (unsigned)i * FTS_EVENT_SIZE;
            uint8_t ev_id = ev[0];
            if (ev_id == FTS_EVT_NOEVENT) break;
            if (ev_id == FTS_EVT_ENTER_POINT || ev_id == FTS_EVT_MOTION_POINT || ev_id == FTS_EVT_LEAVE_POINT) {
                struct fts_touch pt;
                if (fts_decode_point(ev, &pt) == FTS_OK && pt.id < MAX_CONTACTS &&
                    (pt.type == FTS_TOUCH_FINGER || ev_id == FTS_EVT_LEAVE_POINT)) {
                    if (ev_id == FTS_EVT_LEAVE_POINT) {
                        if (ext->Slots[pt.id].Active) {
                            ext->Slots[pt.id].Active = 0;
                            dirty = 1;
                        }
                    } else {
                        uint32_t cx = pt.x > 10799u ? 10799u : pt.x;
                        uint32_t cy = pt.y > 23999u ? 23999u : pt.y;
                        ext->Slots[pt.id].Active = 1;
                        ext->Slots[pt.id].WasDown = 1;
                        ext->Slots[pt.id].X = (USHORT)cx;
                        ext->Slots[pt.id].Y = (USHORT)cy;
                        dirty = 1;
                    }
                }
            }
        }

        if (dirty) {
            TOUCH_INPUT_REPORT rep;
            my_memset(&rep, 0, sizeof(rep));
            rep.ReportId = REPORT_ID_TOUCH;
            UCHAR n = 0;
            for (UCHAR i = 0; i < MAX_CONTACTS; i++) {
                if (ext->Slots[i].Active || ext->Slots[i].WasDown) {
                    rep.Contacts[n].Flags = ext->Slots[i].Active ? 0x01 : 0x00;
                    rep.Contacts[n].ContactId = i;
                    rep.Contacts[n].X = ext->Slots[i].X;
                    rep.Contacts[n].Y = ext->Slots[i].Y;
                    if (!ext->Slots[i].Active) ext->Slots[i].WasDown = 0;
                    n++;
                }
            }
            rep.ContactCount = n;
            ext->ScanTime += 80; /* 8ms in 100us units */
            rep.ScanTime = ext->ScanTime;
            submit_report(ext, &rep);
        }
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS OdinAddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT FunctionalDeviceObject) {
    (void)DriverObject;
    PHID_DEVICE_EXTENSION hidExt = (PHID_DEVICE_EXTENSION)FunctionalDeviceObject->DeviceExtension;
    ODIN_TOUCH_EXT *ext = (ODIN_TOUCH_EXT *)hidExt->MiniDeviceExtension;
    my_memset(ext, 0, sizeof(*ext));
    KeInitializeSpinLock(&ext->Lock);
    return STATUS_SUCCESS;
}

static NTSTATUS OdinPnp(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PHID_DEVICE_EXTENSION hidExt = (PHID_DEVICE_EXTENSION)DeviceObject->DeviceExtension;
    ODIN_TOUCH_EXT *ext = (ODIN_TOUCH_EXT *)hidExt->MiniDeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);

    if (sp->MinorFunction == IRP_MN_START_DEVICE) {
        if (ext->ThreadObj == NULL) {
            HANDLE hThread = NULL;
            ext->StopThread = FALSE;
            if (NT_SUCCESS(PsCreateSystemThread(&hThread, 0x001F03FFu, NULL, NULL, NULL, odin_touch_thread, ext))) {
                ObReferenceObjectByHandle(hThread, 0x001F03FFu, NULL, KernelMode, &ext->ThreadObj, NULL);
                ZwClose(hThread);
            }
        }
    } else if (sp->MinorFunction == IRP_MN_REMOVE_DEVICE || sp->MinorFunction == IRP_MN_STOP_DEVICE || sp->MinorFunction == IRP_MN_SURPRISE_REMOVAL) {
        PIRP pending = NULL;
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
        pending = pop_pending_read_irp_locked(ext);
        KeReleaseSpinLock(&ext->Lock, irql);
        if (pending != NULL) {
            pending->IoStatus.Status = STATUS_CANCELLED;
            pending->IoStatus.Information = 0;
            IoCompleteRequest(pending, IO_NO_INCREMENT);
        }
        ext->StopThread = TRUE;
        if (ext->ThreadObj != NULL) {
            KeWaitForSingleObject(ext->ThreadObj, Executive, KernelMode, FALSE, NULL);
            ObfDereferenceObject(ext->ThreadObj);
            ext->ThreadObj = NULL;
        }
        if (ext->Gcc)  { MmUnmapIoSpace((PVOID)ext->Gcc,  0x60000);         ext->Gcc  = NULL; }
        if (ext->Se)   { MmUnmapIoSpace((PVOID)ext->Se,   TB_SE_SIZE);      ext->Se   = NULL; }
        if (ext->Wrap) { MmUnmapIoSpace((PVOID)ext->Wrap, TB_WRAPPER_SIZE); ext->Wrap = NULL; }
        if (ext->Tlmm) { MmUnmapIoSpace((PVOID)ext->Tlmm, 0xD0000);         ext->Tlmm = NULL; }
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(hidExt->NextDeviceObject, Irp);
}

static NTSTATUS OdinPower(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PHID_DEVICE_EXTENSION hidExt = (PHID_DEVICE_EXTENSION)DeviceObject->DeviceExtension;
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(hidExt->NextDeviceObject, Irp);
}

static NTSTATUS OdinInternalIoctl(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PHID_DEVICE_EXTENSION hidExt = (PHID_DEVICE_EXTENSION)DeviceObject->DeviceExtension;
    ODIN_TOUCH_EXT *ext = (ODIN_TOUCH_EXT *)hidExt->MiniDeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG outLen = sp->Parameters.DeviceIoControl.OutputBufferLength;
    NTSTATUS status = STATUS_SUCCESS;
    ULONG_PTR info = 0;

    switch (code) {
        case IOCTL_HID_GET_DEVICE_DESCRIPTOR: {
            HID_DESCRIPTOR desc;
            my_memset(&desc, 0, sizeof(desc));
            desc.bLength = sizeof(desc);
            desc.bDescriptorType = 0x21;
            desc.bcdHID = 0x0100;
            desc.bNumDescriptors = 1;
            desc.DescriptorList[0].bReportType = 0x22;
            desc.DescriptorList[0].wReportLength = (USHORT)sizeof(g_ReportDescriptor);
            if (Irp->UserBuffer && outLen >= sizeof(desc)) {
                my_memcpy(Irp->UserBuffer, &desc, sizeof(desc));
                info = sizeof(desc);
            } else {
                status = STATUS_BUFFER_TOO_SMALL;
            }
            break;
        }
        case IOCTL_HID_GET_REPORT_DESCRIPTOR: {
            if (Irp->UserBuffer && outLen >= sizeof(g_ReportDescriptor)) {
                my_memcpy(Irp->UserBuffer, g_ReportDescriptor, sizeof(g_ReportDescriptor));
                info = sizeof(g_ReportDescriptor);
            } else {
                status = STATUS_BUFFER_TOO_SMALL;
            }
            break;
        }
        case IOCTL_HID_GET_DEVICE_ATTRIBUTES: {
            HID_DEVICE_ATTRIBUTES attr;
            my_memset(&attr, 0, sizeof(attr));
            attr.Size = sizeof(attr);
            attr.VendorID = 0x0483;
            attr.ProductID = 0x5210;
            attr.VersionNumber = 0x0100;
            if (Irp->UserBuffer && outLen >= sizeof(attr)) {
                my_memcpy(Irp->UserBuffer, &attr, sizeof(attr));
                info = sizeof(attr);
            } else {
                status = STATUS_BUFFER_TOO_SMALL;
            }
            break;
        }
        case IOCTL_HID_GET_FEATURE: {
            PHID_XFER_PACKET pkt = (PHID_XFER_PACKET)Irp->UserBuffer;
            if (pkt && pkt->reportId == REPORT_ID_MAXCOUNT && pkt->reportBuffer && pkt->reportBufferLen >= 2) {
                pkt->reportBuffer[0] = REPORT_ID_MAXCOUNT;
                pkt->reportBuffer[1] = MAX_CONTACTS;
                info = 2;
            } else {
                status = STATUS_INVALID_PARAMETER;
            }
            break;
        }
        case IOCTL_HID_READ_REPORT: {
            KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
            if (ext->HasQueuedReport && Irp->UserBuffer && outLen >= ext->QueuedReportLen) {
                ULONG rlen = ext->QueuedReportLen;
                my_memcpy(Irp->UserBuffer, ext->QueuedReport, rlen);
                ext->HasQueuedReport = FALSE;
                KeReleaseSpinLock(&ext->Lock, irql);
                info = rlen;
                break;
            }
            if (ext->PendingReadIrp == NULL) {
                IoSetCancelRoutine(Irp, OdinCancelReadIrp);
                if (Irp->Cancel && IoSetCancelRoutine(Irp, NULL) != NULL) {
                    KeReleaseSpinLock(&ext->Lock, irql);
                    status = STATUS_CANCELLED;
                    break;
                }
                IoMarkIrpPending(Irp);
                ext->PendingReadIrp = Irp;
                KeReleaseSpinLock(&ext->Lock, irql);
                return STATUS_PENDING;
            }
            KeReleaseSpinLock(&ext->Lock, irql);
            status = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }
        case IOCTL_HID_ACTIVATE_DEVICE:
        case IOCTL_HID_DEACTIVATE_DEVICE:
            status = STATUS_SUCCESS;
            break;
        default:
            status = STATUS_NOT_SUPPORTED;
            break;
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = info;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static VOID OdinUnload(PDRIVER_OBJECT DriverObject) {
    (void)DriverObject;
}

const void * volatile g_RelocAnchor = (const void *)g_ReportDescriptor;

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    HID_MINIDRIVER_REGISTRATION reg;
    if (g_RelocAnchor == NULL) return STATUS_UNSUCCESSFUL;

    write_diag_log("OdinTouch DriverEntry!\r\n", 24);

    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = OdinInternalIoctl;
    DriverObject->MajorFunction[IRP_MJ_PNP]                     = OdinPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER]                   = OdinPower;
    DriverObject->DriverExtension->AddDevice                    = OdinAddDevice;
    DriverObject->DriverUnload                                  = OdinUnload;

    my_memset(&reg, 0, sizeof(reg));
    reg.Revision = HID_REVISION;
    reg.DriverObject = DriverObject;
    reg.RegistryPath = RegistryPath;
    reg.DeviceExtensionSize = sizeof(ODIN_TOUCH_EXT);
    reg.DevicesArePolled = FALSE;

    return HidRegisterMinidriver(&reg);
}
