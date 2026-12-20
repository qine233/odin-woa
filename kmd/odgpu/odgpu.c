/*
 * odgpu -- P1a minimal, read-only GPU MMIO probe (odin / SM8350 / Adreno 660).
 *
 * Deliberately tiny: 4 dwords from the GPU (RBBM) aperture and 4 from the GMU
 * aperture, nothing else.  Qualcomm collapses GPU power domains when no driver
 * owns them; reading a collapsed block can hang the interconnect and reset the
 * SoC, so the first step touches the absolute minimum needed to answer:
 *
 *   - is 0x03D00000 really the GPU register window, and is it powered?
 *   - what does the chip-id family look like?
 *
 * Results go to Services\QCDXTEST, which already exists in the hive, so no key
 * has to be created offline (libhivex cannot add keys on this host).
 */
#include <ntddk.h>

#define kRegPath L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\QCDXTEST"

PVOID g_RelocAnchor = (PVOID)&g_RelocAnchor;

static HANDLE g_key = NULL;

static VOID
OpenKey(VOID)
{
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING p;

    if (g_key)
    {
        return;
    }
    RtlInitUnicodeString(&p, kRegPath);
    InitializeObjectAttributes(&oa, &p, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&g_key, KEY_SET_VALUE, &oa)))
    {
        g_key = NULL;
    }
}

static VOID
PutDword(_In_z_ const char *name, _In_ ULONG v)
{
    UNICODE_STRING n;
    WCHAR w[32];
    int i = 0;

    OpenKey();
    if (!g_key)
    {
        return;
    }
    while (name[i] && i < 31)
    {
        w[i] = (WCHAR)(UCHAR)name[i];
        ++i;
    }
    w[i] = 0;
    RtlInitUnicodeString(&n, w);
    ZwSetValueKey(g_key, &n, 0, REG_DWORD, &v, sizeof(v));
}

/* Read n (<=4) dwords from a physical window.  Returns status, fills out[]. */
static ULONG
Probe(_In_ ULONG64 phys, _Out_writes_(4) PULONG out, _In_ ULONG n)
{
    PHYSICAL_ADDRESS pa;
    PVOID map;
    ULONG st = 0;

    for (ULONG i = 0; i < 4; ++i)
    {
        out[i] = 0xDEADDEAD;
    }
    pa.QuadPart = phys;
    map = MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READONLY);
    if (!map)
    {
        return 0xE1;
    }
    __try
    {
        for (ULONG i = 0; i < n && i < 4; ++i)
        {
            out[i] = *(volatile ULONG *)((PUCHAR)map + i * 4);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        st = (ULONG)GetExceptionCode();
    }
    MmUnmapIoSpace(map, PAGE_SIZE);
    return st;
}

static VOID
Worker(_In_ PVOID Ctx)
{
    ULONG g[4], m[4];
    ULONG sg, sm;
    LARGE_INTEGER d;

    UNREFERENCED_PARAMETER(Ctx);
    PutDword("V", 0x0101);
    PutDword("SPAWN", 1);

    /* Let PnP settle; MMIO itself does not need it, but a quieter bus helps. */
    d.QuadPart = -20000000;
    KeDelayExecutionThread(KernelMode, FALSE, &d);

    sg = Probe(0x03D00000ULL, g, 4);
    PutDword("SG", sg);
    PutDword("G0", g[0]);
    PutDword("G1", g[1]);
    PutDword("G2", g[2]);
    PutDword("G3", g[3]);

    sm = Probe(0x03D60000ULL, m, 4);
    PutDword("SM", sm);
    PutDword("M0", m[0]);
    PutDword("M1", m[1]);
    PutDword("M2", m[2]);
    PutDword("M3", m[3]);

    PutDword("DONE", 1);
    if (g_key)
    {
        ZwFlushKey(g_key);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    HANDLE th = NULL;
    NTSTATUS st;

    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);

    st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, Worker, NULL);
    PutDword("SPAWNRC", (ULONG)st);
    if (NT_SUCCESS(st) && th)
    {
        ZwClose(th);
    }
    return STATUS_SUCCESS;
}
