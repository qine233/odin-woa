/* odintiny - minimal kernel driver, used only to answer one question:
 * can this Windows instance load ANY driver through NtLoadDriver (sc start)?
 *
 * Build with the same clang/lld recipe as the primer so the PE shape is
 * comparable, but with none of the static buffers.
 */
#include <ntddk.h>

/* Force one absolute fixup so the linker emits a real .reloc block. */
PVOID g_RelocAnchor = (PVOID)&g_RelocAnchor;

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);
    return STATUS_SUCCESS;
}
