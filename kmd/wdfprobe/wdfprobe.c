/* odinwdf - minimal KMDF driver used as a framework-binding probe.
 * DriverEntry does nothing but WdfDriverCreate; if the service reaches
 * RUNNING, WdfVersionBind succeeded for the KMDF version it was linked with.
 */
#include <ntddk.h>
#include <wdf.h>

NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, WDF_NO_EVENT_CALLBACK);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
}
