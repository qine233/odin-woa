/* SPDX-License-Identifier: GPL-2.0-only
 * wddm136port_h4r6cv2 (2026-12-06): h4r6cv with the brightness include of scripts/derive/make_wddm136port_h4r6cv2.py.
 * wddm136port_h4r6cv (2026-12-06): h4r6it2 with the governor / display includes of scripts/derive/make_wddm136port_h4r6cv.py.
 * The blitts64 stream (original PIL load then auth-and-reset, ME_INIT, CP_SET_SECURE_MODE 0,
 * GMEM clear+resolve, TSB_ADDR_MODE_CNTL=1) with RB_BLIT_SCISSOR_TL/BR programmed for the
 * 16x16 tile and RB_BLIT_DST_PITCH in the register's 64-byte units (1), not the byte pitch:
 * blitscis programmed a 4096-byte pitch and only row 0 of the one-page destination landed.
 * The canary scan of the result page reports every changed byte instead of stopping at the
 * first one (count, first/last offset and dwords); its status is unchanged.
 * Each CP_EVENT_WRITE|TIMESTAMP slot is 8 bytes in that scan, as measured by blitcanary.
 * draw1: the rest of fd6_emit_restore, the GMEM render-target state and one triangle with
 * constant-colour shaders (Mesa 62f1e49 reference stream) between the clear and the resolve;
 * shaders and vertices live in the register-list BO; every destination pixel is recorded.
 * irq1: the translated GFX interrupt (resource ordinal 4) is connected around the stream,
 * RBBM_INT_0_MASK is CP_CACHE_FLUSH_TS only while connected, and a counting service routine
 * acknowledges through RBBM_INT_CLEAR_CMD; masked and disconnected after the stream.
 * irq2: no connection by this driver; the registered DxgkDdiInterruptRoutine runs that
 * service routine while the stream has it armed (irq1 measured the second connection refused).
 * wddm1: DxgkDdiStartDevice returns STATUS_SUCCESS after that same bring-up, interface
 * version 0x5023 / WDDMVersion 0x2000, render-only DDI table (q2q_wddm_render_core.inc);
 * no allocation, no ring submission and no register access is added.
 * wddm2: the same driver; the trial changes only UserModeDriverName in the driver key.
 * wddm3: the same driver; the trial adds GraphicsDrivers\DisableAutoAcpiPostDeivce=1 so
 * that the render-only adapter is not taken for the POST display device.
 * wddm4: the mappings and the engine stay after a successful StartDevice; DxgkDdiEscape
 * resubmits the verified indirect buffer with caller-chosen fragment-shader immediates
 * (one CP_INDIRECT_BUFFER, CP_RB_WPTR) and waits for the fence interrupt through the port
 * DPC (q2q_wddm_engine.inc). No allocation and no user-mode driver.
 * wddm5: buffers created live in the active CB0 range (q2q_gpu_bo_live.c) and the msm
 * ioctl protocol of the Mesa user-mode driver over DxgkDdiEscape (q2q_wddm_msm.inc):
 * GEM_NEW/INFO/CLOSE, MMAP into the caller, GEM_SUBMIT of caller-written command
 * buffers with the verified fence, WAIT_FENCE.
 * wddm6: the CB0 range is 256 MiB, buffers up to 64 MiB, and the adapter is declared as
 * WDDM 1.3 (interface and caps, QUERYSEGMENT3, HISTORYBUFFERPRECISION, UMDRIVERPRIVATE).
 * wddm7: buffers belong to the miniport device whose escape created them and are released
 * with it; a submission starts with the CCU invalidation of a6xx_submit; up to 512
 * command buffers per submission. The Mesa user-mode driver is deployed by the trial.
 * wddm8: the same driver; the Direct3D client of the trial opts in to the user-mode driver.
 * wddm9: the same driver; the Direct3D client runs a broader exercise (q2q_d3d11_wide.inc).
 * wddm10: WDDM allocations (struct topazgpu_alloc), standard allocations in the aperture
 * backing, Present as a CPU copy in submission order (q2q_wddm_alloc.inc).
 * wddm11: buffer names in the msm layer (GEM_FLINK: name = handle; GEM_OPEN: one more reference).
 * wddm12: the same driver; the trial deploys the user-mode driver rebuilt with shared buffer names.
 * wddm13: msm layer for several client processes (a reference and a view per client device,
 * 2048 buffers); the trial opens the user-mode driver gate for every process during its boot.
 * wddm14: the same driver; the probe of the trial adds timed animations near full screen.
 * wddm15: buffers created live are MmWriteCombined (pages, kernel view, user views), not MmNonCached.
 * wddm16: display adapter of the internal panel: one VidPN source and one child, the firmware
 * framebuffer taken over (DxgkCbAcquirePostDisplayOwnership) and fed by a CPU copy of the scanned-out
 * primary, timer vsync (q2q_wddm_disp.inc); GDI texture surfaces get a buffer object.
 * wddm17: the CB0 range and the aperture bookkeeping segment are 1 GiB; a refused buffer creation is recorded.
 * wddm18: the same driver; the probe of the trial goes on with a longer session.
 * wddm19: DXGKQAITYPE_UMDRIVERPRIVATE also tells whether the user-mode driver gate file existed at the start;
 * a WDDM allocation keeps a reference on its buffer object (q2q_wddm_alloc_ref.inc).
 * wddm20: the image names of the processes that create devices or ask for the gate are recorded.
 * wddm21: same miniport; the user-mode driver announces the Direct3D 10.1 DDI.
 * wddm22: the adapter is declared as WDDM 2.0 again (dxgmms2), legacy patch model, same DDIs.
 * wddm23: same miniport; the user-mode driver supports 2x/4x multisampling.
 * wddm24: same miniport; the probe runs the turnip Vulkan smoke test.
 * wddm25: same miniport; user-mode driver MSAA v3, Vulkan test first in the probe child.
 * wddm26: allocation layer with records for the WDDM 2.0 blt present (q2q_wddm_alloc_diag.inc).
 * wddm27: same miniport; user-mode driver MSAA v4.
 * wddm28: same miniport; the known-good user-mode driver (no MSAA) again.
 * wddm29: allocation layer with the WDDM 2.0 open/present contract (q2q_wddm_alloc_w2.inc).
 * wddm30: same miniport as wddm29; user-mode driver v5 (MSAA mode per device).
 * wddm31: same miniport as wddm29/30; user-mode driver v6 (residency + MSAA modes).
 * wddm32: escape engine wraps the ring; msm limits 8192 BOs / 4096 per submit / 256 MiB.
 * wddm33: same miniport as wddm32; user-mode driver v7 (MSAA mode 9 by default).
 * wddm34: msm GEM_SUBMIT without command buffers / buffer objects accepted.
 * wddm35: scheduler markers: msm submissions accounted by the GPU scheduler (alloc_w3).
 * wddm36: blt presents between buffer objects copied by the GPU (CP_MEMCPY, alloc_w4).
 * wddm37: same miniport as wddm36 (turnip v10 in C:\q2q-vk is the trial variable).
 * wddm38: same miniport as wddm37. DXVK v2.7.1 ARM64 staged in C:/q2q-vk/dx is the trial variable.
 * wddm39: blt presents into standard allocations copied by the GPU through a GPU view of their aperture pages (alloc_w5).
 * wddm40: large blt copies on 4 CPU threads, aperture GPU copies off (alloc_w6); probe session40 (Task Manager under load, x64 DX test, DXVK/vkd3d presentation).
 * wddm41: blt copies by the GPU 2D engine (CP_BLIT, turnip r2d sequence) into GPU views of aperture pages (alloc_w7).
 * wddm42: RB_DBG_ECO_CNTL / WFI framing of the gallium fd6 blit around CP_BLIT, UCHE invalidate, 2D sample diagnostics (alloc_w8).
 * wddm43: 2D engine source coordinates in the GRAS_2D_SRC_* encoding (<< 8), alloc_w9.
 * wddm44: same miniport as wddm43. ARM64X user-mode driver set (pure forwarder to the ARM64 v8 and ARM64EC builds) is the trial variable.
 * wddm45: same miniport as wddm44. q2q_dx_test v3 (DXVK D3D11 draw demo, 20000 triangles per frame) staged in C:/q2q-vk/dx is the trial variable.
 * wddm46: same miniport as wddm45. q2q_dx_test v4 (DXVK D3D11 draw without culling and vkd3d-proton D3D12 draw, 20000 triangles per frame) staged in C:/q2q-vk/dx is the trial variable.
 * wddm47: same miniport as wddm46. q2q_dx_test v5 (D3D11 draw also with TU_DEBUG sysmem and nobin) staged in C:/q2q-vk/dx is the trial variable.
 * wddm48: same miniport as wddm47. q2q_dx_test v6 (D3D11 draw without vertex buffer and with DXVK pipeline libraries off) staged in C:/q2q-vk/dx is the trial variable.
 * wddm49: same miniport as wddm48. q2q_dx_test v7 (D3D11 draw with a DEFAULT-usage vertex buffer filled at creation) staged in C:/q2q-vk/dx is the trial variable.
 * wddm50: same miniport as wddm49. variable outside the driver: q2q_vk_test with native Vulkan vertex-buffer draws (q2q_vk_vb.inc) and a turnip FD_RD_DUMP child, q2q_dx_test v8 with an FD_RD_DUMP trigger in d3d11draw
 * wddm51: same miniport as wddm50. variable outside the driver: turnip v12 (tu_native_format.fmt 9-bit field, MSVC signed enum bitfield fix) in C:/q2q-vk, dx and dx64; tests unchanged from wddm50
 * wddm52: same miniport as wddm51. variable outside the driver: turnip v13 (GDI WSI: IMMEDIATE mode + DwmFlush for FIFO) and q2q_dx_test v9 (game-like D3D11 scene on DXVK ARM64, system D3D11 and DXVK x64)
 * wddm53: same miniport as wddm52. variable outside the driver: turnip v14 (GDI WSI: 4-band threaded copy, FIFO pacing to the DWM refresh period instead of DwmFlush) and q2q_dx_test v10 (d3d11scene1x without MSAA)
 * wddm54: same miniport as wddm53. variable outside the driver: turnip ARM64EC v15 (no threaded WSI copy on ARM64EC) for the x64 scene, q2q_dx_test v11 (x64 scene journal in x64scene)
 * wddm55: asynchronous msm submissions: GEM_SUBMIT returns at once, retirement by the fence interrupt and the stamped seqno, blocking WAIT_FENCE/CPU_PREP, zombie buffers, hang detection (q2q_wddm_async_edits.py); markers done at retirement and CPU copies after the GPU work (alloc_w10, disp_w2).
 * wddm56: read-only probe of MDSS top, MDP top, CTL0, INTF1, PP0, PP1, DSC0 and DSI0 (two passes 100 ms apart) into C:/q2q-session/dsi-probe.csv at StartDevice (q2q_wddm_dsi_probe.inc, disp_w3); turnip v17 outside the driver.
 * wddm57: same miniport as wddm56. DSI0 command trial mode 13: DCS reads, the 120HS panel sequence of ss_vrr (LFD_SET 120HS, FREQ_SETTING max_div 12, TE_MOD 0x01, F7 update, level-1 key) and PP0 counter rates before and after (q2q_wddm_dsi_cmd2.inc).
 * wddm58: same miniport as wddm57. inner panel 120 Hz: the XA2 120HS DCS sequence then INTF1 autorefresh at every TE (dsi_cmd3 mode 29), VidPN and vsync at 120 Hz (disp_w5), Windows brightness interface over DCS 0x51 (q2q_wddm_brightness.inc); turnip ARM64EC v18 outside the driver.
 * wddm59: same miniport as wddm58. Windows refresh back to 60 Hz (Q2Q_DISP_REFRESH 60) with the panel still at 120HS and INTF1 autorefresh every TE, to separate the early GPU-range exhaustion of wddm58 from the 120 Hz Windows mode; bounded GPU queue (q2q_wddm_async2_edits.py: wait outside the lock above 24 submissions in flight down to 12).
 * wddm60: same miniport as wddm59. Windows at 120 Hz again (Q2Q_DISP_REFRESH 120) with the CB0 range at 3 GiB (0x100000000-0x1C0000000) and the aperture bookkeeping segment moved to 0x200000000: wddm58 ran out of the 1 GiB range at 29 s with Windows at 120 Hz, wddm59 at 60 Hz did not; turnip ARM64EC back to v17 (v18 hung the x64 scene).
 * wddm61: same miniport as wddm60. scanout of the flipped primary into the firmware framebuffer by the GPU 2D engine (alloc_w11/disp_w6, CPU copy only as fallback); Windows back at 60 Hz (at 120 Hz DWM almost never flipped in wddm58/60) with the panel at 120HS, CB0 range 3 GiB kept.
 * wddm62: same miniport as wddm61. Windows at 120 Hz with DescribeAllocation at the mode rate (alloc_w12: it reported 60 Hz primaries for the 120 Hz mode, DWM churned 13.8k allocations and barely flipped in wddm58/60); framebuffer copies back on the CPU but on the 4 copy workers (disp_w7), the GPU scanout of wddm61 dropped (the GPU cannot write the firmware framebuffer: CP stalled, CP_INTERRUPT_STATUS 0x80).
 * wddm63: same miniport as wddm62. repeat of wddm62 unchanged (second sample of Windows at 120 Hz, brightness, bounded queue and the 3 GiB range).
 * wddm64: same miniport as wddm63. Windows display modes 60 and 120 Hz selectable: both target and monitor modes, CommitVidPn takes the pinned target rate for the vsync timer, flip pacing and DescribeAllocation (disp_w8, alloc_w13; panel stays at 120HS); q2q_dx_test v12 lists the modes and switches to 60 and back to 120 Hz with the system D3D11 scene at each.
 * wddm65: same miniport as wddm64. Read-only cover-panel probe (q2q_wddm_cover_probe.inc, disp_w9): CTL1, INTF2, PP2, PP3, DSC1 two passes, TLMM GPIO 14/17/76/77/82/83 and the TE edges of GPIO 82 (inner) and 83 (cover) over 50 ms into C:/q2q-session/cover-probe.csv; no DSI1, PHY, clock or PMIC access, nothing written.
 * wddm66: same miniport as wddm65. q2q_dx_test v14 launching q2q_fluid_test first (Direct2D keyboard-like frames vs WARP with the UMD map variants TOPAZ_SYNCMAP 1 and 2, TOPAZ_UPDFLUSH 3 and per-frame GPU idle; DWM drag, scroll and idle timing; event-query fence latency; touch keyboard shown and captured); UMD per-call log switch left off as in the baseline; first trial armed after a baseline verification return, the wddm65 evidence named by its absolute path
 * wddm67: same miniport as wddm66. SSPP probe (VIG0-3, DMA0-3, LM0-3) and one bounded experiment on the cover panel only: its two pipes VIG2/VIG3 pointed for 12 s at a physically contiguous HLOS buffer with bands, then restored (can the display controller scan out of ordinary memory, the step before zero-copy flips); tests unchanged from wddm66
 * wddm68: same miniport as wddm67. SSPP probe with the device-tree pipe and mixer addresses (q2q_wddm_sspp_probe2.inc; wddm67 read a hole at 0xAE04000 and the boot reset) and the same bounded cover-panel experiment; machine-wide TOPAZ_SYNCMAP=1 for the touch-keyboard glitch; evidence = wddm66 (wddm67 reset before any result)
 * wddm69: same miniport as wddm68. direct scanout of contiguous primaries: primary-size buffers physically contiguous below 4 GiB and flips by VIG0/VIG1 source address + CTL0 flush after that buffer's own fence, no CPU copy (fallback copy kept); no SSPP probe or cover experiment
 * wddm70: same miniport as wddm69. wddm69 direct scanout without the cover experiment (read-only SSPP probe not called), candidate for the persistent baseline; machine-wide TOPAZ_SYNCMAP=2 tested against the touch-keyboard glitch
 * wddm71: same miniport as wddm70. direct scanout from a pool of 4 physically contiguous primary buffers below 4 GiB reserved once at the display start (MmAllocateContiguousMemorySpecifyCache write-combined, the allocation the cover experiment proved), handed to primary-size GEM_NEW requests without allocating pages under the engine lock and returned to the pool on close; the CPU-copy fallback waits for the flipped buffer fence instead of the whole GPU idle
 * wddm72: same miniport as wddm71. flipped primaries adopt a contiguous pool entry at their first flip (same GPU address: MMUI unmap and map of the existing suballocation to the pool pages, contents copied, original pages kept until release), so all DWM primaries are scanned out directly; a runtime witness checks that the GPU writes the adopted pages and turns adoption off otherwise; GEM_NEW allocates normal buffers again
 * wddm73: same miniport as wddm72. variable outside the driver: machine-wide TOPAZ_SYNCMAP=2 (flush pending batches before NO_OVERWRITE maps without waiting, instead of the synchronized maps of 1) against the touch-keyboard glitch and its fluidity cost, with the fluid test v2 that toggles the touch keyboard until its window is uncloaked; per-call UMD log off
 * wddm74: same miniport as wddm73. the cover panel as an independent second Windows display: VidPN source/target 1 and child 1 (own EDID, the cover image size from its pipes), flips scanned out directly by VIG2/VIG3 (CTL1 flush) from cover-size pool entries adopted at the first flip, or from a staging buffer the CPU fills when a buffer cannot be adopted; only source N to target N paths; TOPAZ_SYNCMAP=2 kept; fluid test v3 with an ETW trace of drag and scroll
 * wddm75: same miniport as wddm74. fluidity: flips complete only at the vsync tick (no extra CRTC_VSYNC notifications between ticks: ETW showed VSyncDPC every 7.06 ms at 120 Hz) and a GPU DCVS governor that votes GX frequency and DDR bandwidth pairs of the captured KGSL tables (315/2 .. 840/11) by load instead of the fixed minimum vote of the bring-up; cover display kept; fluid test v4 with a virtual-desktop capture
 * wddm76: same miniport as wddm75. same miniport as wddm75 (vsync-gated flips, DCVS governor, cover display); variable outside the driver: fluid test v5 that first sets the Windows topology to Extend (the cover had come up as Duplicate: one monitor, the inner desktop letterboxed on the cover) and records the CPU frequency of every core and the DWM CPU time around drag and scroll
 * wddm77: same miniport as wddm76. CPU clusters at their top EPSS performance level while the display runs (q2q_wddm_cpuperf.inc, scripts/derive/cpuperf_77.py): Windows has no processor performance control here and left cores 4-7 at their minimum level (710/845 MHz)
 * wddm78: same miniport as wddm77. CPU performance with the EPSS limit notification off per raised domain and a DPC liveness guard (q2q_wddm_cpuperf2.inc, scripts/derive/cpuperf_78.py; wddm77 ended in 0x133 from an LMH interrupt storm on GSIV 51); evidence = wddm76 (wddm77 reset before any result)
 * wddm79: same miniport as wddm78. READ-ONLY EPSS monitor (q2q_wddm_cpuperf3.inc, scripts/derive/cpuperf_79.py) with fluid test v7 (per-core clock, 60/120 Hz from the user session); evidence = wddm76 (wddm77 and wddm78 reset before any result)
 * wddm80: same miniport as wddm79. GPU DCVS floor at 840 MHz while DWM flips (q2q_wddm_dcvs2.inc, scripts/derive/dcvs2_80.py) and the cover panel brightness following Windows over DSI1 (q2q_wddm_brightness2.inc, scripts/derive/brightness2_80.py); read-only EPSS monitor kept
 * wddm81: same miniport as wddm80. GPU DCVS back to the wddm75 governor (the flip floor did not change the drag), cover brightness over DSI1 and the read-only EPSS monitor kept (scripts/derive/dcvs_back_81.py); baseline candidate
 * wddm82: same miniport as wddm81. same miniport as wddm81 (baseline); test chain started with the elevated linked token and the runner waits for the fluid drags (session42, scripts/derive/session42.py); fluid test v9 with WPR CPU+GPU and Dwm-Core traces of the drags and DWM affinity experiments
 * wddm83: same miniport as wddm82. miniport of wddm82 with the msm hot-path GX liveness gate re-evaluated in full at most every 20 ms (q2q_wddm_gxgate_edits.py, scripts/derive/gxgate_83.py; WPR showed a third of DWM CPU in those gates) and the cover EDID with the DT size 54x148 mm and its own product code (q2q_wddm_disp_w18.inc, scripts/derive/edid_cover_83.py)
 * wddm84: same miniport as wddm83. same miniport as wddm83; variable outside the driver: fluid test v11 restarts DWM with umd.env variants (TOPAZ_NOMARKER=1, TOPAZ_SYNCMAP=0) for one drag each plus touch-keyboard captures, then without the file; per-monitor DPI rows
 * wddm85: same miniport as wddm84. same miniport as wddm84; variable outside the driver: UMD v9 (TOPAZ_SYNCMAP=5 mode, TOPAZ switches cached) staged as System32 q2qa660umd_arm64.dll and fluid test v12 restarting DWM with TOPAZ_SYNCMAP=5 and 5 plus TOPAZ_UPDFLUSH=2 (drag and touch-keyboard captures each)
 * wddm86: same miniport as wddm85. same miniport as wddm85 (new baseline); verification of the new defaults: machine environment TOPAZ_SYNCMAP=5 and TOPAZ_UPDFLUSH=2 with UMD v9; fluid test v13 with a WPR trace of the drag
 * wddm87: same miniport as wddm86. miniport of wddm86 with the four per-submission GX register reads through the cached gate (q2q_wddm_gxgate2_edits.py, scripts/derive/gxgate2_87.py: cp_read evaluated the full gate twice per read, 8 full gates per submission) and every source mode also offered in A8R8G8B8 for the GDI mode list (q2q_wddm_disp_w19.inc, scripts/derive/modelist_87.py)
 * wddm88: same miniport as wddm87. miniport of wddm87 (baseline) with a 0.5 ms display tick and the cover's own refresh rate and vsync deadline (q2q_wddm_disp_w20.inc, scripts/derive/disp_w20_88.py); fluid test v14 restarts DWM with TOPAZ_UPDFLUSH=0 for one drag and the touch keyboard
 * wddm89: same miniport as wddm88. same miniport as wddm88 (baseline); variable outside the driver: system-wide Vulkan (Khronos loader ARM64X + Adreno turnip ICD registered as VulkanDriverName, stage_vulkan_system.py) probed by fluid test v15 for an ARM64 and an emulated x64 process, plus the per-monitor scale ranges
 * wddm90: same miniport as wddm89. same miniport as wddm89; variable outside the driver: system OpenGL ICD (Mesa zink WGL ARM64X over the Vulkan ICD, OpenGLDriverName) and the per-game DirectX tool on the desktop, probed by fluid test v16 (glsys probes ARM64/x64, gametool install plus DXVK d3d11 run for x64 and ARM64)
 * wddm91: same miniport as wddm90. miniport of wddm90 with the GPU DCVS flip floor of wddm80 again (q2q_wddm_dcvs2.inc, scripts/derive/dcvs_floor_91.py): DWM's CPU per frame is now low, so the GPU time is the next variable for the remaining two-vsync drag steps; fluid test v17 also reruns the per-game DXVK/vkd3d path with its output folder
 * wddm92: same miniport as wddm91. miniport of wddm91 with the DCVS governor of wddm75 again (scripts/derive/dcvs_back_81.py: the flip floor changed nothing) = the wddm88 baseline miniport; variable outside the driver: the ARM64EC half of UMD v9 (x64 processes on the system D3D11) staged in System32
 * wddm93: same miniport as wddm92. wddm93: miniport of wddm92 with the GPU DCVS flip floor again (scripts/derive/dcvs_floor_93.py): the per-game DXVK present test ran 2.6x faster with the floor (wddm91) than with the wddm75 governor (wddm92), with the same drag; reproduction before it becomes the default
 * wddm94: same miniport as wddm93. wddm94: miniport of wddm93 with the wddm75 DCVS governor again (scripts/derive/dcvs_back_81.py; the flip floor did not reproduce a games gain) = the wddm88 baseline miniport; variable outside the driver: turnip v16 with a present timing journal (q2q-session/wsi) in the system Vulkan ICD
 * wddm95: same miniport as wddm94. wddm95: miniport of wddm94 (= wddm88 baseline); variable outside the driver: turnip v19 in the system Vulkan ICD, GDI presents on a swapchain thread so the CPU copy of frame N overlaps the rendering of frame N+1 (wddm94 measured 13 ms frames with 7.7 ms of CPU copy from write-combined memory)
 * wddm96: same miniport as wddm95. wddm96: miniport of wddm95 (= wddm88) with cacheable msm buffers for the CPU image of the Vulkan software WSI (scripts/q2q_wddm_cached_edits.py, scripts/derive/cached_96.py: MSM_BO_CACHED pages and views MmCached, CPU cache invalidation on GEM_CPU_PREP read); turnip v20 asks for them (wddm94: 7.7 ms of each 13.5 ms present frame was the CPU copy from write-combined memory)
 * wddm113: same miniport as wddm96. GPU from the first frame: the miniport starts in the normal PnP order at boot (Start 3); the journal folder is created and the previous journal kept as entry-prev.jsonl, the once-per-boot zap claim is a volatile registry key (scripts/q2q_wddm_early_edits.py, scripts/derive/early_113.py)
 * wddm114: same miniport as wddm113. early DriverEntry diagnostics in the volatile key EarlyDiag plus tolerance of guard registry errors and a deferred journal (scripts/q2q_wddm_early_diag.py, scripts/derive/early_diag_114.py)
 * wddm115: same miniport as wddm114. panel power: the monitor children leaving D0 (set_power_state) or a source left without a path (CommitVidPn) turn that panel off with DCS 0x28 and back on with 0x29 (scripts/q2q_wddm_panel_power.py, scripts/derive/panel_power_115.py)
 * wddm116: same miniport as wddm115. GPU thermal cap in the DCVS governor: tsens1 sensors 1, 2 (gpuss) and 7 (ddr) read-only, 88 C -> 540 MHz, 95 C -> 315 MHz, released below 83 C (q2q_wddm_dcvs3.inc, scripts/derive/thermal_116.py)
 * wddm117: same miniport as wddm116. every DxgkDdiSetPowerState call journalled (uid, state) to find how dxgkrnl powers the monitors off (scripts/q2q_wddm_setpower_trace.py, scripts/derive/setpower_117.py)
 * wddm118: same miniport as wddm117. panels turned off also get brightness 0 (WRDISBV with the panel command set) before DCS 0x28, and the Windows level again after 0x29; panel events carry the uptime (scripts/derive/panel_black_118.py)
 * wddm119: same miniport as wddm118. wddm119: DXGI R8G8B8A8 display modes (A8B8G8R8 source modes) so apps and Unity see their resolutions
 * wddm122: same miniport as wddm119. wddm122: inner panel supports the usual smaller resolutions as centered modes so games find a supported size
 * wddm123: same miniport as wddm122. wddm123: wddm122 plus cover screen off while the cover-case hall gpio26 reads closed
 * wddm124: same miniport as wddm123. wddm123 plus a read-only 5-pixel sample of every directly flipped inner primary (smb black panel diagnostic)
 * wddm125: same miniport as wddm124. wddm124 plus the fold sensor AKM read from the DCVS thread (s2mpb02 LDO8 on, values journalled, no action)
 * wddm126: same miniport as wddm125. wddm125 plus fold detection: folded (AKM SW gpio80 high) turns the inner panel off, unfolded turns it on
 * wddm127: same miniport as wddm126. wddm126 with an earlier GPU thermal cap (lowest level from 90 C, level 1 from 85 C, released below 80 C)
 * wddm128: same miniport as wddm127. wddm127 with the thermal cap on a decaying peak of the hottest GPU sensor
 * wddm129: same miniport as wddm128. wddm128 with a step-wise GPU thermal governor (one level down per 128 ms at 90 C or more, lowest level at 100 C, one level up after 1 s below 84 C) and a DCVS summary every 4 s
 * wddm130: same miniport as wddm129. wddm129 with DescribeAllocation of a cover primary at the cover committed refresh rate (only-cover at 60 Hz fix)
 * wddm131: same miniport as wddm130. fold or cover-case off panel reported disconnected to dxgkrnl so the other screen becomes primary (hot-plug), restored on open
 * wddm132: same miniport as wddm131. path power transitions of CommitVidPn (power button standby) turn the panel off and on again
 * wddm133: same miniport as wddm132. fold and cover-case hot-plug make before break (disconnect after the other monitor has a path), no brightness to a panel that is off (power button standby), lid simulation for tests
 * wddm134: same miniport as wddm133. Fold and case state published to the two touch drivers through the callback object Q2qTouchGate (q2q_wddm_dcvs11.inc, scripts/derive/touch_gate_134.py).
 * wddm136port: same miniport as wddm135. ONE logical change, portability: the journal folder, the payload folder (a660_zap.elf, approval.bin)
 * and the qcpil.sys path come from Services\Q2qA660Pnp\Parameters (JournalFolder, PayloadFolder, PilProviderPath) with the wddm135 build-time
 * strings as defaults (scripts/q2q_wddm_portpaths_w16port.inc, included from the generated q2q_gmu_cold_pnp.c.inc; builder
 * scripts/build_q2q_a660_gpu_cp_wddm136port.py). No include below changes.
 * wddm136port_h4r6 (2026-12-02): h4 rev 6, + cofunctional modality entry/exit rows for target 2 (q2q_wddm_disp_w34_reclaim_h4r6.inc).
 * wddm136port_h4r5 (2026-12-02): h4 rev 5, + clone of VidPN source 0 to target 2 (q2q_wddm_disp_w34_reclaim_h4r5.inc).
 * wddm136port_h4r4 (2026-12-02): h4 rev 4, + per-plug VidPN diagnostics of source / target 2 (q2q_wddm_disp_w34_reclaim_h4r4.inc).
 * wddm136port_h4r3 (2026-12-02): h4 rev 3, + H4c scanout of VidPN source 2 over the DP link and the VidPN path-list rows (q2q_wddm_disp_w34_reclaim_h4r3.inc).
 * wddm136port_h4 (2026-12-01): rcldpx9 + the external DisplayPort monitor as VidPN child 2 behind Parameters DpxChild (q2q_wddm_disp_w34_reclaim_h4.inc).
 * wddm136port_rcldpx9 (2026-12-01): rcldpx8 + DpxMode (640x480 / 1080p), centred mirror window, flips for a 180-degree inner orientation (q2q_wddm_dp_trial9_dpx.inc).
 * wddm136port_rcldpx8 (2026-12-01): rcldpx7f + DpxTrial 8 = the external DMA0 follows what VIG0 scans out (q2q_wddm_dp_trial8_dpx.inc).
 * wddm136port_rcldpx7f (2026-12-01): rcldpx7e + read-only stream path readback rows (q2q_wddm_dp_trial7f_dpx.inc).
 * wddm136port_rcldpx7e (2026-12-01): rcldpx7 with q2q_wddm_dp_trial7e_dpx.inc (EDID offset per read, level 5 on DPCD, 3 hand-offs).
 * wddm136port_rcldpx7 (2026-12-01): same miniport as wddm136port_reclaim 4ef03981 (the daily KMD) + the DisplayPort trial levels 1-7 of
 * wddm136port_dpx7 (q2q_wddm_dp_trial7_dpx.inc, OFF unless Parameters\DpxTrial is set), the include line of wddm136port_p16dpx7.
 * wddm136port_pool16: same miniport as wddm136port_covbr + inner scan pool entries sized for 256-byte-pitch 16 MiB primaries (q2q_wddm_disp_w34_pool16.inc).
 * wddm136port_covbr: same miniport as wddm136port_gate3 + cover brightness while folded from Parameters Q2qCoverBr (written by q2qfold),
 * q2q_wddm_dcvs11_covbr.inc + q2q_wddm_brightness3_covbr.inc (builder scripts/build_q2q_a660_gpu_cp_wddm136port_covbr.py).
 * wddm136port_gate3: same miniport as wddm136port_gate2 + the cover starts with panel reason 2 (no path) at display start
 * (q2q_wddm_disp_w34_gate3.inc; builder scripts/build_q2q_a660_gpu_cp_wddm136port_gate3.py). Same logical variable: touch gate of a pathless panel.
 * wddm136port_gate2: same miniport as wddm136port. ONE logical change: the touch gate also mutes the touch of a panel whose source has no
 * path (q2q_wddm_dcvs11_gate2.inc in place of q2q_wddm_dcvs11.inc; builder scripts/build_q2q_a660_gpu_cp_wddm136port_gate2.py).
 * wddm135: same miniport as wddm134. CPU view of a standard allocation unmapped only after the engine lock and the scan lock were held, early start 0x50 use-after-unmap in a memcpy source (q2q_wddm_alloc_w15.inc, scripts/derive/unmap_lock_135.py, docs/gpu-early-0x50-analysis.md).
 * wddm136port_h4r6it2 (2026-12-03 night): h4r6it + Parameters Q2qItOff runtime switch of the idle tick (q2q_wddm_disp_w34_reclaim_h4r6it2.inc, q2q_wddm_dcvs11_covbr_ab_it2.inc).
 * wddm136port_h4r6it (2026-12-03 evening): h4r6ab + idle display tick (q2q_wddm_disp_w34_reclaim_h4r6it.inc).
 * wddm136port_h4r6ab (2026-12-03 night): h4r6pf + animation boost of the GPU governor (q2q_wddm_dcvs11_covbr_ab.inc; Parameters Q2qDcvsAnim).
 * wddm136port_h4r6pf (2026-12-03 night): h4r6 + runtime GPU level floor Parameters Q2qDcvsFloor (q2q_wddm_dcvs11_covbr_pf.inc; absent = h4r6).
 * No CPU write of RBBM_SECVID_TRUST_CNTL, of the TSB base/size/cntl or of any GDSCR.
 */
#include <ntifs.h>
#include <bcrypt.h>
static PUCHAR RunGfx;
#include "q2q_gpu_bo_pnp_main.c.inc"
#include "q2q_wddm_engine_async.inc"
#include "q2q_wddm_dsi_probe.inc"
#include "q2q_wddm_cover_probe.inc"
#include "q2q_wddm_sspp_probe3.inc"
#include "q2q_wddm_scan_adopt2_reclaim.inc"
#include "q2q_wddm_scan_mdp.inc"
#include "q2q_wddm_scan_mdp_cover.inc"
#include "q2q_wddm_dcvs11_covbr_ab_cv.inc"
#include "q2q_wddm_cpuperf3.inc"
#define Q2Q_DSI_CMD_MODE 29
#include "q2q_wddm_dsi_cmd3.inc"
#include "q2q_wddm_brightness3_covbr_own.inc"
#define Q2Q_DISP_REFRESH 120
#include "q2q_wddm_msm_umd.inc"
#include "q2q_wddm_alloc_w15_h4.inc"
#include "q2q_wddm_dp_trial9_dpx.inc"
#include "q2q_wddm_disp_w34_reclaim_h4r6cv.inc"
