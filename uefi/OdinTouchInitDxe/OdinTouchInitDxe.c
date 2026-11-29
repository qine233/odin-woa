#include <Uefi.h>
#include <Guid/EventGroup.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/UefiLib.h>

#include "OdinClocks.h"
#include "OdinTouchBoard.h"
#include "OdinTouchBus.h"
#include "FtsProtocol.h"

STATIC UINT32
GccRd (VOID *Ctx, UINT32 Off)
{
  return MmioRead32 ((UINTN)Ctx + Off);
}

STATIC VOID
GccWr (VOID *Ctx, UINT32 Off, UINT32 Val)
{
  MmioWrite32 ((UINTN)Ctx + Off, Val);
}

STATIC VOID
TouchDelayUs (VOID *Ctx, unsigned Us)
{
  gBS->Stall (Us);
}

STATIC VOID
TouchDelayMs (VOID *Ctx, unsigned Ms)
{
  gBS->Stall ((UINTN)Ms * 1000u);
}

STATIC VOID
TlmmWritePin (UINT32 Gpio, UINT32 Mux, UINT32 Bias, UINT32 DriveMa, BOOLEAN OutputEnable, BOOLEAN OutHigh)
{
  UINTN Base = (UINTN)TB_TLMM_BASE;
  UINT32 Ctl = tb_ctl_value (Mux, Bias, DriveMa, OutputEnable ? 1 : 0);
  if (OutputEnable) {
    MmioWrite32 (Base + tb_pin_io (Gpio), OutHigh ? (1u << TB_IO_OUT_SHIFT) : 0u);
  }
  MmioWrite32 (Base + tb_pin_ctl (Gpio), Ctl);
}

STATIC int
FtsBusXfer (VOID *Ctx, const uint8_t *Tx, uint8_t *Rx, size_t Len, int KeepCs)
{
  struct odin_ts_bus *Bus = (struct odin_ts_bus *)Ctx;
  return geni_spi_transfer (&Bus->spi, Tx, Rx, Len, KeepCs);
}

typedef EFI_STATUS (EFIAPI *QCOM_USB_PWR_SET_VBUS_EN)(IN UINT8 PortIndex, IN BOOLEAN bVbusEn);

STATIC EFI_GUID mQcomUsbPwrCtrlProtocolGuid = {
  0xe07df17e, 0xe79e, 0x4150, { 0x93, 0x78, 0x50, 0x62, 0x3a, 0x14, 0x99, 0x4a }
};

STATIC BOOLEAN mVbusEnabled = FALSE;

STATIC
VOID
EFIAPI
OnReadyToBootEnableVbus (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINT64  *Proto = NULL;
  EFI_STATUS St;

  if (mVbusEnabled) {
    return;
  }
  mVbusEnabled = TRUE;

  St = gBS->LocateProtocol (&mQcomUsbPwrCtrlProtocolGuid, NULL, (VOID **)&Proto);
  if (!EFI_ERROR (St) && Proto != NULL && Proto[10] != 0) {
    QCOM_USB_PWR_SET_VBUS_EN SetVbusEn = (QCOM_USB_PWR_SET_VBUS_EN)(UINTN)Proto[10];
    St = SetVbusEn (0, TRUE);
    DEBUG ((DEBUG_ERROR, "[OdinUsb] UsbPwrCtrl SetVbusEn(0, TRUE) -> %r\n", St));
  } else {
    DEBUG ((DEBUG_ERROR, "[OdinUsb] UsbPwrCtrl LocateProtocol -> %r\n", St));
  }
}

EFI_STATUS
EFIAPI
OdinTouchInitDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE *SystemTable
  )
{
  struct og_io        GccIo;
  struct odin_ts_io   TsIo;
  struct odin_ts_bus  TsBus;
  struct fts_bus      FtsBus;
  const struct og_rate *XoRate = NULL;
  UINT32              Vote, S3Cfg, CoreCfg, Core2xCfg;
  int                 RcRcg = -1, RcInfo = -1, RcCfg = -1, RcSpi4 = -1, RcId = -1, RcRdy = -1;
  uint8_t             Id0 = 0, Id1 = 0;

  GccIo.ctx      = (VOID *)(UINTN)OG_GCC_BASE;
  GccIo.rd       = GccRd;
  GccIo.wr       = GccWr;
  GccIo.delay_us = TouchDelayUs;

  // 1. Vote ON QUPv3 Wrapper 1 (CORE_2X=18, CORE=19, M_AHB=20, S_AHB=21) and SE11 (S3=25) in GCC 0x52008
  Vote = MmioRead32 (OG_GCC_BASE + OG_VOTE_52008);
  Vote |= (1u << OG_QUP1_CORE_2X_VOTE_BIT)
        | (1u << OG_QUP1_CORE_VOTE_BIT)
        | (1u << OG_M_AHB_VOTE_BIT)
        | (1u << OG_S_AHB_VOTE_BIT)
        | (1u << OG_SE11_VOTE_BIT);
  MmioWrite32 (OG_GCC_BASE + OG_VOTE_52008, Vote);
  gBS->Stall (200);

  // Set SE11 RCG to 19.2 MHz (XO)
  if (og_rate_lookup (og_ser_rates, sizeof og_ser_rates / sizeof og_ser_rates[0], OG_RATE_XO_HZ, &XoRate) == OG_OK) {
    RcRcg = og_rcg_set_rate (&GccIo, OG_SE11_RCG, XoRate, 1);
  }
  gBS->Stall (200);

  Vote      = MmioRead32 (OG_GCC_BASE + OG_VOTE_52008);
  S3Cfg     = MmioRead32 (OG_GCC_BASE + OG_SE11_CFG);
  CoreCfg   = MmioRead32 (OG_GCC_BASE + OG_QUP1_CORE_CFG);
  Core2xCfg = MmioRead32 (OG_GCC_BASE + OG_QUP1_CORE_2X_CFG);

  DEBUG ((
    DEBUG_ERROR,
    "[OdinTouch] 1: vote=%08x rcg=%d s3=%08x core=%08x c2x=%08x\n",
    Vote, RcRcg, S3Cfg, CoreCfg, Core2xCfg
  ));

  // 2. Power on AVDD (GPIO 132), configure SPI11 pins (48..51), IRQ (23), pulse RESET (22)
  TlmmWritePin (TB_AVDD_GPIO, TB_FUNC_GPIO_MUX, TB_TS_BIAS_ACTIVE, TB_TS_DRIVE_ACTIVE_MA, TRUE, TRUE);
  gBS->Stall (10000);

  TlmmWritePin (TB_GPIO_SPI_A,  TB_FUNC_QUP11_MUX, TB_SPI_BIAS_ODIN, TB_SPI_DRIVE_MA, FALSE, FALSE);
  TlmmWritePin (TB_GPIO_SPI_B,  TB_FUNC_QUP11_MUX, TB_SPI_BIAS_ODIN, TB_SPI_DRIVE_MA, FALSE, FALSE);
  TlmmWritePin (TB_GPIO_SPI_C,  TB_FUNC_QUP11_MUX, TB_SPI_BIAS_ODIN, TB_SPI_DRIVE_MA, FALSE, FALSE);
  TlmmWritePin (TB_GPIO_SPI_CS, TB_FUNC_QUP11_MUX, TB_SPI_BIAS_ODIN, TB_SPI_DRIVE_MA, FALSE, FALSE);

  TlmmWritePin (TB_GPIO_IRQ,    TB_FUNC_GPIO_MUX,  TB_TS_BIAS_ACTIVE, TB_TS_DRIVE_ACTIVE_MA, FALSE, FALSE);
  TlmmWritePin (TB_GPIO_RESET,  TB_FUNC_GPIO_MUX,  TB_TS_BIAS_ACTIVE, TB_TS_DRIVE_ACTIVE_MA, TRUE,  FALSE);
  gBS->Stall (FTS_RESET_LOW_US);
  TlmmWritePin (TB_GPIO_RESET,  TB_FUNC_GPIO_MUX,  TB_TS_BIAS_ACTIVE, TB_TS_DRIVE_ACTIVE_MA, TRUE,  TRUE);
  gBS->Stall (30000);

  DEBUG ((DEBUG_ERROR, "[OdinTouch] 2: TLMM pins configured\n"));

  // 3. Only touch SE11 MMIO if SE11 clock branch is confirmed running (BIT31 == 0)
  if ((S3Cfg & OG_BRANCH_CLK_OFF) == 0u) {
    TsIo.se_ctx      = (VOID *)(UINTN)TB_SE_BASE;
    TsIo.wrapper_ctx = (VOID *)(UINTN)TB_WRAPPER_BASE;
    TsIo.delay_ctx   = NULL;
    TsIo.delay_us    = TouchDelayUs;

    if (odin_ts_prepare (&TsBus, &TsIo) == 0) {
      RcInfo = odin_ts_read_info (&TsBus);
      if (RcInfo == 0) {
        RcCfg = odin_ts_configure (&TsBus, OG_RATE_XO_HZ);
        if (RcCfg == 0) {
          FtsBus.ctx      = &TsBus;
          FtsBus.xfer     = FtsBusXfer;
          FtsBus.delay_us = TouchDelayUs;
          FtsBus.delay_ms = TouchDelayMs;

          RcRdy  = fts_wait_controller_ready (&FtsBus);
          RcSpi4 = fts_spi4_mode_set (&FtsBus);
          gBS->Stall (10000);
          RcId   = fts_read_chip_id (&FtsBus, &Id0, &Id1);
        }
      }
    }
  } else {
    DEBUG ((DEBUG_ERROR, "[OdinTouch] 3: SKIP SE11 MMIO (s3 clock still halted: %08x)\n", S3Cfg));
  }

  DEBUG ((
    DEBUG_ERROR,
    "[OdinTouch] DONE info=%d(proto=%u,fifo=%d,fw=%x) cfg=%d rdy=%d spi4=%d id=%d(%02x:%02x)\n",
    RcInfo, TsBus.spi.info.protocol, TsBus.fifo_mode, TsBus.spi.info.fw_revision,
    RcCfg, RcRdy, RcSpi4, RcId, Id0, Id1
  ));
  // 4. Properly reset & switch DWC3 primary USB controller (0x0A600000) from fastboot
  //    Device mode into Host mode (clear QSCRATCH device-mode VBUS/SESSVLD override,
  //    soft-reset DWC3 core + USB2/USB3 PHYs, set PRTCAPDIR=HOST).
  {
    UINT32 SnpsId = MmioRead32 (0x0A60C120UL);
    if ((SnpsId >> 16) == 0x5533u || (SnpsId >> 16) == 0x3331u) {
      /* Clear fastboot's device-mode UTMI_OTG_VBUS_VALID (BIT20) & SW_SESSVLD_SEL (BIT28) */
      UINT32 HsPhyCtrl = MmioRead32 (0x0A6F8810UL);
      HsPhyCtrl &= ~((1u << 20) | (1u << 28));
      MmioWrite32 (0x0A6F8810UL, HsPhyCtrl);

      /* DWC3 Core + PHY soft reset */
      UINT32 Gctl = MmioRead32 (0x0A60C110UL);
      Gctl |= (1u << 11); /* CORESOFTRESET */
      MmioWrite32 (0x0A60C110UL, Gctl);

      UINT32 Usb2Cfg = MmioRead32 (0x0A60C200UL);
      Usb2Cfg |= (1u << 31);  /* PHYSOFTRST */
      Usb2Cfg &= ~(1u << 6);  /* clear SUSPHY */
      MmioWrite32 (0x0A60C200UL, Usb2Cfg);

      UINT32 Usb3Pipe = MmioRead32 (0x0A60C2C0UL);
      Usb3Pipe |= (1u << 31); /* PHYSOFTRST */
      Usb3Pipe &= ~(1u << 17);/* clear SUSPHY */
      MmioWrite32 (0x0A60C2C0UL, Usb3Pipe);

      gBS->Stall (5000);

      Usb2Cfg &= ~(1u << 31);
      MmioWrite32 (0x0A60C200UL, Usb2Cfg);
      Usb3Pipe &= ~(1u << 31);
      MmioWrite32 (0x0A60C2C0UL, Usb3Pipe);

      gBS->Stall (5000);

      Gctl &= ~(1u << 11);    /* clear CORESOFTRESET */
      Gctl &= ~(3u << 12);
      Gctl |=  (1u << 12);    /* PRTCAPDIR = HOST (1) */
      MmioWrite32 (0x0A60C110UL, Gctl);

      gBS->Stall (5000);
      DEBUG ((DEBUG_ERROR, "[OdinUsb] DWC3 SnpsId=%08x HsPhy=%08x GCTL->%08x (HOST)\n", SnpsId, HsPhyCtrl, Gctl));
    } else {
      DEBUG ((DEBUG_ERROR, "[OdinUsb] DWC3 SnpsId=%08x (skip)\n", SnpsId));
    }
  }

  {
    EFI_EVENT ReadyEvt = NULL;
    gBS->CreateEventEx (
           EVT_NOTIFY_SIGNAL,
           TPL_CALLBACK,
           OnReadyToBootEnableVbus,
           NULL,
           &gEfiEventReadyToBootGuid,
           &ReadyEvt
           );
  }

  return EFI_SUCCESS;
}
