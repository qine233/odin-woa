#ifndef WDM_MIN_H
#define WDM_MIN_H

#include <stdint.h>
#include <stddef.h>

typedef uint8_t  UCHAR, BOOLEAN, *PUCHAR;
typedef uint16_t USHORT, WCHAR, *PWSTR;
typedef int16_t  CSHORT;
typedef uint32_t ULONG, *PULONG;
typedef int32_t  LONG, NTSTATUS;
typedef uint64_t ULONGLONG, ULONG_PTR, SIZE_T, KSPIN_LOCK, *PKSPIN_LOCK;
typedef int64_t  LONGLONG, LONG_PTR;
typedef void     VOID, *PVOID, *HANDLE, *PHANDLE;
typedef UCHAR    KIRQL, *PKIRQL;
typedef LONG     KPRIORITY;

#define TRUE  1
#define FALSE 0
#define STATUS_SUCCESS                ((NTSTATUS)0x00000000L)
#define STATUS_PENDING                ((NTSTATUS)0x00000103L)
#define STATUS_UNSUCCESSFUL           ((NTSTATUS)0xC0000001L)
#define STATUS_NOT_SUPPORTED          ((NTSTATUS)0xC00000BBL)
#define STATUS_BUFFER_TOO_SMALL       ((NTSTATUS)0xC0000023L)
#define STATUS_INVALID_PARAMETER      ((NTSTATUS)0xC000000DL)
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#define STATUS_CANCELLED              ((NTSTATUS)0xC0000120L)
#define NT_SUCCESS(s)                 ((NTSTATUS)(s) >= 0)

#define PAGE_READWRITE                0x04
#define PAGE_NOCACHE                  0x200
#define POOL_FLAG_NON_PAGED           0x0000000000000040ULL
#define IO_NO_INCREMENT               0
#define KernelMode                    0
#define SynchronizationEvent          1
#define Executive                     0

#define IRP_MJ_CREATE                 0x00
#define IRP_MJ_CLOSE                  0x02
#define IRP_MJ_DEVICE_CONTROL         0x0E
#define IRP_MJ_INTERNAL_DEVICE_CONTROL 0x0F
#define IRP_MJ_POWER                  0x16
#define IRP_MJ_SYSTEM_CONTROL         0x17
#define IRP_MJ_PNP                    0x1B
#define IRP_MJ_MAXIMUM_FUNCTION       0x1B

#define IRP_MN_START_DEVICE           0x00
#define IRP_MN_REMOVE_DEVICE          0x02
#define IRP_MN_STOP_DEVICE            0x04
#define IRP_MN_SURPRISE_REMOVAL       0x17

#define SL_PENDING_RETURNED           0x01

#define IOCTL_HID_GET_DEVICE_DESCRIPTOR 0x000B0003u
#define IOCTL_HID_GET_REPORT_DESCRIPTOR 0x000B0007u
#define IOCTL_HID_READ_REPORT           0x000B000Bu
#define IOCTL_HID_WRITE_REPORT          0x000B000Fu
#define IOCTL_HID_GET_STRING            0x000B0013u
#define IOCTL_HID_ACTIVATE_DEVICE       0x000B001Fu
#define IOCTL_HID_DEACTIVATE_DEVICE     0x000B0023u
#define IOCTL_HID_GET_DEVICE_ATTRIBUTES 0x000B0027u
#define IOCTL_HID_GET_FEATURE           0x000B0192u

#define HID_REVISION                  1

typedef union _LARGE_INTEGER {
    struct { ULONG LowPart; LONG HighPart; };
    LONGLONG QuadPart;
} LARGE_INTEGER, *PLARGE_INTEGER;

typedef LARGE_INTEGER PHYSICAL_ADDRESS;

typedef struct _LIST_ENTRY {
    struct _LIST_ENTRY *Flink;
    struct _LIST_ENTRY *Blink;
} LIST_ENTRY, *PLIST_ENTRY;

typedef struct _UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR  Buffer;
} UNICODE_STRING, *PUNICODE_STRING;

typedef struct _OBJECT_ATTRIBUTES {
    ULONG           Length;
    HANDLE          RootDirectory;
    PUNICODE_STRING ObjectName;
    ULONG           Attributes;
    PVOID           SecurityDescriptor;
    PVOID           SecurityQualityOfService;
} OBJECT_ATTRIBUTES, *POBJECT_ATTRIBUTES;

typedef struct _IO_STATUS_BLOCK {
    union {
        NTSTATUS Status;
        PVOID    Pointer;
    };
    ULONG_PTR Information;
} IO_STATUS_BLOCK, *PIO_STATUS_BLOCK;

typedef struct _DISPATCHER_HEADER {
    UCHAR      Type;
    UCHAR      Signalling;
    UCHAR      Size;
    UCHAR      Reserved;
    LONG       SignalState;
    LIST_ENTRY WaitListHead;
} DISPATCHER_HEADER;

typedef struct _KEVENT {
    DISPATCHER_HEADER Header;
} KEVENT, *PKEVENT;

typedef struct _DEVICE_OBJECT DEVICE_OBJECT, *PDEVICE_OBJECT;
typedef struct _DRIVER_OBJECT DRIVER_OBJECT, *PDRIVER_OBJECT;
typedef struct _IRP IRP, *PIRP;

typedef NTSTATUS (*PDRIVER_DISPATCH)(PDEVICE_OBJECT DeviceObject, PIRP Irp);
typedef NTSTATUS (*PDRIVER_ADD_DEVICE)(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT PhysicalDeviceObject);
typedef VOID     (*PDRIVER_UNLOAD)(PDRIVER_OBJECT DriverObject);
typedef VOID     (*PDRIVER_CANCEL)(PDEVICE_OBJECT DeviceObject, PIRP Irp);
typedef VOID     (*PKSTART_ROUTINE)(PVOID StartContext);

typedef struct _DRIVER_EXTENSION {
    PDRIVER_OBJECT     DriverObject;
    PDRIVER_ADD_DEVICE AddDevice;
    ULONG              Count;
    UNICODE_STRING     ServiceKeyName;
} DRIVER_EXTENSION, *PDRIVER_EXTENSION;

struct _DRIVER_OBJECT {
    CSHORT            Type;
    CSHORT            Size;
    PDEVICE_OBJECT    DeviceObject;
    ULONG             Flags;
    PVOID             DriverStart;
    ULONG             DriverSize;
    PVOID             DriverSection;
    PDRIVER_EXTENSION DriverExtension;
    UNICODE_STRING    DriverName;
    PUNICODE_STRING   HardwareDatabase;
    PVOID             FastIoDispatch;
    PVOID             DriverInit;
    PVOID             DriverStartIo;
    PDRIVER_UNLOAD    DriverUnload;
    PDRIVER_DISPATCH  MajorFunction[IRP_MJ_MAXIMUM_FUNCTION + 1];
};

struct _DEVICE_OBJECT {
    CSHORT         Type;
    USHORT         Size;
    LONG           ReferenceCount;
    PDRIVER_OBJECT DriverObject;
    PDEVICE_OBJECT NextDevice;
    PDEVICE_OBJECT AttachedDevice;
    PIRP           CurrentIrp;
    PVOID          Timer;
    ULONG          Flags;
    ULONG          Characteristics;
    PVOID          Vpb;
    PVOID          DeviceExtension;
    ULONG          DeviceType;
    UCHAR          StackSize;
};

typedef struct _IO_STACK_LOCATION {
    UCHAR MajorFunction;
    UCHAR MinorFunction;
    UCHAR Flags;
    UCHAR Control;
    union {
        struct {
            ULONG OutputBufferLength;
            ULONG _pad0;
            ULONG InputBufferLength;
            ULONG _pad1;
            ULONG IoControlCode;
            ULONG _pad2;
            PVOID Type3InputBuffer;
        } DeviceIoControl;
        struct {
            PVOID Arg1;
            PVOID Arg2;
            PVOID Arg3;
            PVOID Arg4;
        } Others;
    } Parameters;
    PDEVICE_OBJECT DeviceObject;
    PVOID          FileObject;
    PVOID          CompletionRoutine;
    PVOID          Context;
} IO_STACK_LOCATION, *PIO_STACK_LOCATION;

struct _IRP {
    CSHORT          Type;
    USHORT          Size;
    PVOID           MdlAddress;
    ULONG           Flags;
    union {
        PIRP  MasterIrp;
        PVOID SystemBuffer;
    } AssociatedIrp;
    LIST_ENTRY      ThreadListEntry;
    IO_STATUS_BLOCK IoStatus;
    UCHAR           RequestorMode;
    BOOLEAN         PendingReturned;
    UCHAR           StackCount;
    UCHAR           CurrentLocation;
    BOOLEAN         Cancel;
    KIRQL           CancelIrql;
    UCHAR           ApcEnvironment;
    UCHAR           AllocationFlags;
    PIO_STATUS_BLOCK UserIosb;
    PKEVENT         UserEvent;
    ULONGLONG       Overlay[2];
    PDRIVER_CANCEL  CancelRoutine;
    PVOID           UserBuffer;
    union {
        struct {
            PVOID      DriverContext[4];
            PVOID      Thread;
            PVOID      AuxiliaryBuffer;
            LIST_ENTRY ListEntry;
            PIO_STACK_LOCATION CurrentStackLocation;
            PVOID      OriginalFileObject;
        } Overlay;
    } Tail;
};

_Static_assert(offsetof(DRIVER_OBJECT, MajorFunction) == 0x70, "DRIVER_OBJECT.MajorFunction offset");
_Static_assert(offsetof(DEVICE_OBJECT, DeviceExtension) == 0x40, "DEVICE_OBJECT.DeviceExtension offset");
_Static_assert(offsetof(IRP, IoStatus) == 0x30, "IRP.IoStatus offset");
_Static_assert(offsetof(IRP, UserBuffer) == 0x70, "IRP.UserBuffer offset");
_Static_assert(offsetof(IRP, Tail.Overlay.CurrentStackLocation) == 0xB8, "IRP.CurrentStackLocation offset");
_Static_assert(sizeof(IO_STACK_LOCATION) == 0x48, "IO_STACK_LOCATION size");

typedef struct _HID_MINIDRIVER_REGISTRATION {
    ULONG           Revision;
    PDRIVER_OBJECT  DriverObject;
    PUNICODE_STRING RegistryPath;
    ULONG           DeviceExtensionSize;
    BOOLEAN         DevicesArePolled;
    UCHAR           Reserved[3];
} HID_MINIDRIVER_REGISTRATION, *PHID_MINIDRIVER_REGISTRATION;

typedef struct _HID_DEVICE_EXTENSION {
    PDEVICE_OBJECT PhysicalDeviceObject;
    PDEVICE_OBJECT NextDeviceObject;
    PVOID          MiniDeviceExtension;
} HID_DEVICE_EXTENSION, *PHID_DEVICE_EXTENSION;

#pragma pack(push, 1)
typedef struct _HID_DESCRIPTOR {
    UCHAR  bLength;
    UCHAR  bDescriptorType;
    USHORT bcdHID;
    UCHAR  bCountry;
    UCHAR  bNumDescriptors;
    struct {
        UCHAR  bReportType;
        USHORT wReportLength;
    } DescriptorList[1];
} HID_DESCRIPTOR, *PHID_DESCRIPTOR;
#pragma pack(pop)

typedef struct _HID_DEVICE_ATTRIBUTES {
    ULONG  Size;
    USHORT VendorID;
    USHORT ProductID;
    USHORT VersionNumber;
    USHORT Reserved[11];
} HID_DEVICE_ATTRIBUTES, *PHID_DEVICE_ATTRIBUTES;

typedef struct _HID_XFER_PACKET {
    PUCHAR reportBuffer;
    ULONG  reportBufferLen;
    UCHAR  reportId;
} HID_XFER_PACKET, *PHID_XFER_PACKET;

static inline PIO_STACK_LOCATION IoGetCurrentIrpStackLocation(PIRP Irp) {
    return Irp->Tail.Overlay.CurrentStackLocation;
}

static inline VOID IoSkipCurrentIrpStackLocation(PIRP Irp) {
    Irp->CurrentLocation++;
    Irp->Tail.Overlay.CurrentStackLocation++;
}

static inline VOID IoMarkIrpPending(PIRP Irp) {
    IoGetCurrentIrpStackLocation(Irp)->Control |= SL_PENDING_RETURNED;
}

static inline PDRIVER_CANCEL IoSetCancelRoutine(PIRP Irp, PDRIVER_CANCEL CancelRoutine) {
    return __atomic_exchange_n(&Irp->CancelRoutine, CancelRoutine, __ATOMIC_SEQ_CST);
}

#define DLLIMP __declspec(dllimport)
DLLIMP PVOID    MmMapIoSpaceEx(PHYSICAL_ADDRESS PhysicalAddress, SIZE_T NumberOfBytes, ULONG Protect);
DLLIMP VOID     MmUnmapIoSpace(PVOID BaseAddress, SIZE_T NumberOfBytes);
DLLIMP VOID     KeStallExecutionProcessor(ULONG MicroSeconds);
DLLIMP NTSTATUS KeDelayExecutionThread(UCHAR WaitMode, BOOLEAN Alertable, PLARGE_INTEGER Interval);
DLLIMP NTSTATUS PsCreateSystemThread(PHANDLE ThreadHandle, ULONG DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes, HANDLE ProcessHandle, PVOID ClientId, PKSTART_ROUTINE StartRoutine, PVOID StartContext);
DLLIMP NTSTATUS PsTerminateSystemThread(NTSTATUS ExitStatus);
DLLIMP PVOID    ExAllocatePool2(ULONGLONG Flags, SIZE_T NumberOfBytes, ULONG Tag);
DLLIMP VOID     ExFreePool(PVOID P);
DLLIMP VOID     IofCompleteRequest(PIRP Irp, UCHAR PriorityBoost);
DLLIMP NTSTATUS IofCallDriver(PDEVICE_OBJECT DeviceObject, PIRP Irp);
DLLIMP VOID     KeInitializeEvent(PKEVENT Event, ULONG Type, BOOLEAN State);
DLLIMP LONG     KeSetEvent(PKEVENT Event, KPRIORITY Increment, BOOLEAN Wait);
DLLIMP NTSTATUS KeWaitForSingleObject(PVOID Object, ULONG WaitReason, UCHAR WaitMode, BOOLEAN Alertable, PLARGE_INTEGER Timeout);
DLLIMP VOID     KeInitializeSpinLock(PKSPIN_LOCK SpinLock);
DLLIMP KIRQL    KeAcquireSpinLockRaiseToDpc(PKSPIN_LOCK SpinLock);
DLLIMP VOID     KeReleaseSpinLock(PKSPIN_LOCK SpinLock, KIRQL NewIrql);
DLLIMP VOID     IoReleaseCancelSpinLock(KIRQL Irql);
DLLIMP NTSTATUS ObReferenceObjectByHandle(HANDLE Handle, ULONG DesiredAccess, PVOID ObjectType, UCHAR AccessMode, PVOID *Object, PVOID HandleInformation);
DLLIMP VOID     ObfDereferenceObject(PVOID Object);
DLLIMP NTSTATUS ZwClose(HANDLE Handle);
DLLIMP NTSTATUS ZwCreateFile(PHANDLE FileHandle, ULONG DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes, PIO_STATUS_BLOCK IoStatusBlock, PLARGE_INTEGER AllocationSize, ULONG FileAttributes, ULONG ShareAccess, ULONG CreateDisposition, ULONG CreateOptions, PVOID EaBuffer, ULONG EaLength);
DLLIMP NTSTATUS ZwWriteFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, PIO_STATUS_BLOCK IoStatusBlock, PVOID Buffer, ULONG Length, PLARGE_INTEGER ByteOffset, PULONG Key);
DLLIMP NTSTATUS ZwFlushBuffersFile(HANDLE FileHandle, PIO_STATUS_BLOCK IoStatusBlock);
DLLIMP VOID     RtlInitUnicodeString(PUNICODE_STRING DestinationString, const WCHAR *SourceString);
DLLIMP ULONG    DbgPrintEx(ULONG ComponentId, ULONG Level, const char *Format, ...);
DLLIMP NTSTATUS HidRegisterMinidriver(PHID_MINIDRIVER_REGISTRATION MinidriverRegistration);

#define IoCompleteRequest IofCompleteRequest
#define IoCallDriver      IofCallDriver

#endif /* WDM_MIN_H */
