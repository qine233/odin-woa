// Odin GPU bring-up probe: run from the KMDOD's DriverEntry, which is the one
// place we *know* our own kernel code executes on every boot. Records the exact
// NTSTATUS of loading other drivers, plus which interesting modules are already
// resident (bitmask), into C:\Windows\odinkmdod.log and the QCDX Parameters key.
#include "BDD.hxx"

extern VOID OdinTrack(_In_z_ const WCHAR* Name, _In_ ULONG Value);

#define ODIN_SVC(p) L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\" p

extern "C" {
NTSTATUS NTAPI ZwLoadDriver(_In_ PUNICODE_STRING DriverServiceName);
NTSTATUS NTAPI ZwUnloadDriver(_In_ PUNICODE_STRING DriverServiceName);
NTSTATUS NTAPI ZwQuerySystemInformation(ULONG Class, PVOID Buffer, ULONG Length, PULONG ReturnLength);
VOID OdinGpuProbe(VOID);
}

static NTSTATUS
OdinTryLoad(
    _In_z_ const WCHAR* Service,
    _In_ BOOLEAN        UnloadAfter)
{
    UNICODE_STRING svc;
    RtlInitUnicodeString(&svc, Service);

    NTSTATUS st = ZwLoadDriver(&svc);
    if (NT_SUCCESS(st) && UnloadAfter)
    {
        ZwUnloadDriver(&svc);
    }
    return st;
}

// Presence bitmask over the modules that matter for the qcdx import chain and
// for the graphics stack.
static ULONG
OdinModuleMask(VOID)
{
    typedef struct _ODIN_MOD {
        HANDLE Section;
        PVOID  MappedBase;
        PVOID  ImageBase;
        ULONG  ImageSize;
        ULONG  Flags;
        USHORT LoadOrderIndex;
        USHORT InitOrderIndex;
        USHORT LoadCount;
        USHORT OffsetToFileName;
        UCHAR  FullPathName[256];
    } ODIN_MOD;

    typedef struct _ODIN_MODS {
        ULONG Number;
        ODIN_MOD Mods[1];
    } ODIN_MODS;

    static const char* kWanted[] = {
        "ksecdd.sys", "dxgkrnl.sys", "WdfLdr.sys", "Wdf01000.sys",
        "hal.dll", "qcpep.sys", "monitor.sys", "ntfs.sys",
    };

    ODIN_MODS* mods = (ODIN_MODS*)ExAllocatePoolWithTag(NonPagedPool, 64 * 1024, 'mOdi');
    if (mods == NULL)
    {
        return 0;
    }

    ULONG needed = 0;
    NTSTATUS st = ZwQuerySystemInformation(11 /*SystemModuleInformation*/,
                                           mods, 64 * 1024, &needed);
    if (!NT_SUCCESS(st))
    {
        ExFreePoolWithTag(mods, 'mOdi');
        return 0;
    }

    ULONG mask = 0;
    const ULONG wantedCount = (ULONG)(sizeof(kWanted) / sizeof(kWanted[0]));
    for (ULONG i = 0; i < mods->Number; i++)
    {
        const char* name = (const char*)&mods->Mods[i].FullPathName[mods->Mods[i].OffsetToFileName];
        for (ULONG w = 0; w < wantedCount; w++)
        {
            const char* a = name;
            const char* b = kWanted[w];
            while (*a && *b && (*a == *b || ((*a | 0x20) == (*b | 0x20))))
            {
                a++;
                b++;
            }
            if (*a == 0 && *b == 0)
            {
                mask |= (1u << w);
            }
        }
    }

    ExFreePoolWithTag(mods, 'mOdi');
    return mask;
}

static volatile LONG g_OdinProbeDone = 0;

static VOID
OdinProbeWatchdog(
    _In_ PVOID Context)
{
    LARGE_INTEGER delay;
    UNREFERENCED_PARAMETER(Context);

    delay.QuadPart = -1800000000LL;   // 180 s
    KeDelayExecutionThread(KernelMode, FALSE, &delay);

    if (g_OdinProbeDone == 0)
    {
        // Something wedged inside the load probe: force the box back to TWRP.
        KeBugCheckEx(0xDEAD0001, 0, 0, 0, 0);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

extern "C" VOID
OdinGpuProbe(
    VOID)
{
    HANDLE hThread = NULL;

    OdinTrack(L"S0_ModMask", OdinModuleMask());

    if (NT_SUCCESS(PsCreateSystemThread(&hThread, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                        OdinProbeWatchdog, NULL)))
    {
        ZwClose(hThread);
    }

    OdinTrack(L"S0_LdHello", (ULONG)OdinTryLoad(ODIN_SVC(L"odinhello"), TRUE));
    OdinTrack(L"S0_Ld115",   (ULONG)OdinTryLoad(ODIN_SVC(L"odinwdf115"), TRUE));
    OdinTrack(L"S0_Ld125",   (ULONG)OdinTryLoad(ODIN_SVC(L"odinwdf125"), TRUE));
    OdinTrack(L"S0_Ld127",   (ULONG)OdinTryLoad(ODIN_SVC(L"odinwdf127"), TRUE));
    OdinTrack(L"S0_Ld131",   (ULONG)OdinTryLoad(ODIN_SVC(L"odinwdf131"), TRUE));
    OdinTrack(L"S0_Ld133",   (ULONG)OdinTryLoad(ODIN_SVC(L"odinwdf133"), TRUE));
    OdinTrack(L"S0_LdW135",  (ULONG)OdinTryLoad(ODIN_SVC(L"odinwdf135"), TRUE));
    OdinTrack(L"S0_LdQcdx",  (ULONG)OdinTryLoad(ODIN_SVC(L"QCDXTEST"), TRUE));

    InterlockedExchange(&g_OdinProbeDone, 1);
    OdinTrack(L"S0_ModMask2", OdinModuleMask());
}
