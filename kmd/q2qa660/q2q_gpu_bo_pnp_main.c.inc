/* SPDX-License-Identifier: GPL-2.0-only
 * Measured minimum votes plus fresh GPU OOB keepalive, no GPU submission.
 */
#include <ntifs.h>
#include "q2q_a660_hfi_v2.h"
#include "q2q_a660_mmui_memory.h"

static int hfi_query_before_release(VOID);
static NTSTATUS gpu_bo_after_fw_init(VOID);
#define Q2Q_GMU_PRE_RELEASE hfi_query_before_release
#define Q2Q_GMU_POST_INIT gpu_bo_after_fw_init
#include "q2q_timed_cold_start.c.inc"
#include "q2q_gmu_hfi_query.inc"
#include "q2q_captured_hfi_tables.inc"
#include "q2q_hfi_perf_exchange.inc"
#include "q2q_hfi_bw_exchange.inc"
#include "q2q_hfi_core_exchange.inc"
#include "q2q_hfi_postcore_exchange.inc"
#include "q2q_hfi_lowgx_exchange.inc"
#include "q2q_hfi_lowbw_exchange.inc"
#include "q2q_hfi_postvote_exchange.inc"
#include "q2q_gmu_gpu_oob.inc"
#include "q2q_gpu_bo_nc_stage.inc"
#include "q2q_gpu_sqe_stage.inc"
#include "q2q_gpu_gx_snapshot.inc"
#include "q2q_gpu_cp_preflight.inc"
#include "q2q_gpu_cp_prepare.inc"
#include "q2q_gpu_ifr_dump.inc"
#include "q2q_gpu_cp_state.inc"
NTSTATUS Q2qGpuBoLpacAssociationCheck(Q2Q_MMUI_MEMORY *);
#include "q2q_gmu_zap_native_early.inc" /* early start: volatile zap claim */
#include "q2q_gmu_zap_authreset.inc"
#include "q2q_hfi_postzap_exchange.inc"
#include "q2q_venus_probe.inc" /* SM8350 Venus (PAS 9) probe: PIL load/auth, video clocks, MMIO readback */

static NTSTATUS gpu_bo_after_fw_init(VOID)
{
    NTSTATUS status = hfi_query_after_fw_init();
    if (!NT_SUCCESS(status)) return status;
    status = hfi_perf_exchange();
    trace_val("hfi_tables_perf_result", status, 4);
    if (!NT_SUCCESS(status)) return status;
    status = hfi_bw_exchange();
    trace_val("hfi_tables_bw_result", status, 3);
    if (!NT_SUCCESS(status)) return status;
    status = hfi_core_exchange();
    trace_val("hfi_core_start_result", status, 14);
    if (!NT_SUCCESS(status)) return status;
    status = hfi_postcore_exchange();
    trace_val("hfi_core_post_version_result", status, 1);
    if (!NT_SUCCESS(status)) return status;
    trace_val("hfi_low_vote_power_before_raw", STATUS_SUCCESS,
        READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e340)));
    status = hfi_lowgx_exchange();
    trace_val("hfi_low_gx_result", status, 30);
    if (!NT_SUCCESS(status)) return status;
    status = hfi_lowbw_exchange();
    trace_val("hfi_low_bw_result", status, 30);
    if (!NT_SUCCESS(status)) return status;
    status = hfi_postvote_exchange();
    trace_val("hfi_low_post_version_result", status, 1);
    if (!NT_SUCCESS(status)) return status;
    trace_val("hfi_low_vote_power_after_raw", STATUS_SUCCESS,
        READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e340)));
    status = gpu_oob_keepalive();
    trace_val("gpu_oob_keepalive_result", status, 1);
    if (!NT_SUCCESS(status)) return status;
    status=gpu_bo_stage();
    trace_val("gpu_cb0_stage_result",status,1);
    if (!NT_SUCCESS(status)) return status;
    status=gpu_gx_snapshot();
    if (!NT_SUCCESS(status)) return status;
    status=gpu_cp_preflight();
    if (!NT_SUCCESS(status)) return status;
    if (!gpu_gx_live_gate()) return STATUS_DEVICE_NOT_READY;
    if (RunGpucc) trace_val("gpucc_cx_gdsc_before_zap_load_raw",STATUS_SUCCESS,
        READ_REGISTER_ULONG((volatile ULONG *)(RunGpucc+0x106c)));
    if (RunGpucc) trace_val("gpucc_gx_gdsc_before_zap_load_raw",STATUS_SUCCESS,
        READ_REGISTER_ULONG((volatile ULONG *)(RunGpucc+0x100c)));
    status=load_auth_zap_retained();
    trace_val("zap_original_load_auth_retained_result",status,1);
    if (!NT_SUCCESS(status)) return status;
    if (RunGpucc) trace_val("gpucc_cx_gdsc_after_zap_load_raw",STATUS_SUCCESS,
        READ_REGISTER_ULONG((volatile ULONG *)(RunGpucc+0x106c)));
    if (RunGpucc) trace_val("gpucc_gx_gdsc_after_zap_load_raw",STATUS_SUCCESS,
        READ_REGISTER_ULONG((volatile ULONG *)(RunGpucc+0x100c)));
    /* The original issues IOCTL_PIL_TZ_AUTH_IMAGE_AND_RESET right after the load, on the
     * same handle; without it the image is loaded and never authenticated and reset. */
    if (!gpu_gx_live_gate()) return STATUS_DEVICE_NOT_READY;
    status=zap_auth_and_reset_retained();
    trace_val("zap_original_auth_and_reset_result",status,1);
    if (!NT_SUCCESS(status)) return status;
    if (RunGpucc) trace_val("gpucc_cx_gdsc_after_zap_auth_reset_raw",STATUS_SUCCESS,
        READ_REGISTER_ULONG((volatile ULONG *)(RunGpucc+0x106c)));
    if (RunGpucc) trace_val("gpucc_gx_gdsc_after_zap_auth_reset_raw",STATUS_SUCCESS,
        READ_REGISTER_ULONG((volatile ULONG *)(RunGpucc+0x100c)));
    status=hfi_postzap_exchange();
    trace_val("zap_post_auth_hfi_roundtrip_result",status,9);
    if (!NT_SUCCESS(status)) return status;
    status=Q2qGpuBoAssociationCheck(GpuBoOwner);
    trace_val("zap_post_auth_cb0_active",status,1);
    if (NT_SUCCESS(status) && !gpu_bo_gate()) status=STATUS_DEVICE_NOT_READY;
    trace_val("zap_post_auth_gpu_keepalive",status,1);
    if (!NT_SUCCESS(status)) return status;
    status=Q2qGpuBoLpacAssociationCheck(GpuBoOwner);
    { NTSTATUS logged=trace_val("gpu_cb2_native_domain_retained_result",status,2);
      if (!NT_SUCCESS(logged)) return logged; }
    if (!NT_SUCCESS(status)) return status;
    status=gpu_lpac_initial_snapshot();
    if (!NT_SUCCESS(status)) return status;
    status=gpu_cp_prepare();
    if (RunGpucc) trace_val("gpucc_cx_gdsc_after_cp_stream_raw",STATUS_SUCCESS,
        READ_REGISTER_ULONG((volatile ULONG *)(RunGpucc+0x106c)));
    if (RunGpucc) trace_val("gpucc_gx_gdsc_after_cp_stream_raw",STATUS_SUCCESS,
        READ_REGISTER_ULONG((volatile ULONG *)(RunGpucc+0x100c)));
    { NTSTATUS observed=gpu_cp_state_snapshot();
      trace_val("cp_after_state_observer_return",observed,9); }
    { NTSTATUS observed=gpu_native_ifr_dump();
      trace_val("gpu_ifr_observer_return",observed,1); }
    { NTSTATUS observed=venus_probe_once();
      trace_val("venus_probe_return",observed,1); }
    return status;
}
