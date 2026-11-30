#include <Uefi.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/DebugLib.h>

/*
 * OdinClockDiagDxe (RPMh ARC Voltage Floor Guard for Xiaomi MIX 4 / SM8350-AC)
 *
 * When chainloaded from ABL, SM8350-AC clocks (CPU/MDSS/UFS/DDR) remain at
 * Nominal/Turbo frequencies. During ClockDxe -> VcsDxe initialization, the
 * first active RPMh vote drops mx.lvl/cx.lvl/mxc.lvl (0x0003xxxx) to
 * MIN_SVS/LOW_SVS (1/2), causing an immediate SoC brownout freeze/glitch.
 * Clamping active 0x0003xxxx ARC rail votes to >= 6 (Nominal_L1) prevents
 * the brownout and lets ClockDxe + all dependent Qcom DXEs initialize cleanly.
 */

STATIC EFI_GUID  gRpmhProtocolGuid = {
  0xE1D0B573, 0xF29F, 0x495D, { 0x93, 0x52, 0xCA, 0x0D, 0xD4, 0x2A, 0x0A, 0x74 }
};

typedef UINT64 (EFIAPI *RPMH_ISSUE_CMD_SET_FN)(UINT64 a0, UINT64 a1, UINT64 a2, UINT64 a3, UINT64 a4, UINT64 a5);

STATIC RPMH_ISSUE_CMD_SET_FN  mOrigIssueCmdSet = NULL;

STATIC
UINT64
EFIAPI
WrapIssueCmdSet (
  UINT64  a0,
  UINT64  a1,
  UINT64  a2,
  UINT64  a3,
  UINT64  a4,
  UINT64  a5
  )
{
  if ((a0 != 0) && (a1 != 0)) {
    UINT32  Set     = *(UINT32 *)(UINTN)a1;
    UINT32  NumCmds = *(UINT32 *)(UINTN)(a1 + 4);
    if (Set == 0) {
      for (UINT32 k = 0; k < NumCmds && k < 16; k++) {
        UINT32  *AddrPtr = (UINT32 *)(UINTN)(a1 + 12 + k * 12);
        UINT32  *DataPtr = (UINT32 *)(UINTN)(a1 + 16 + k * 12);
        if (((*AddrPtr & 0xFFFF0000U) == 0x00030000U) && (*DataPtr < 6)) {
          *DataPtr = 6;
        }
      }
    }
  }
  return mOrigIssueCmdSet (a0, a1, a2, a3, a4, a5);
}

EFI_STATUS
EFIAPI
OdinClockDiagEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  UINT64      *RpmhTbl = NULL;

  Status = gBS->LocateProtocol (&gRpmhProtocolGuid, NULL, (VOID **)&RpmhTbl);
  if (!EFI_ERROR (Status) && (RpmhTbl != NULL) && (RpmhTbl[15] != 0)) {
    mOrigIssueCmdSet = (RPMH_ISSUE_CMD_SET_FN)(UINTN)RpmhTbl[15];
    RpmhTbl[15]      = (UINT64)(UINTN)WrapIssueCmdSet;
    DEBUG ((DEBUG_INFO, "[OdinRpmhFloor] Clamping active 0x0003xxxx ARC votes >= 6\n"));
  }
  return EFI_SUCCESS;
}
