# odin 自研驱动方案（路线 C：自己搓驱动）

> 目标机：小米 MIX 4 / `odin` / SM8350 / **Adreno 660**（A6xx）
> 参考项目：[onepluspad-2pro-woa](https://github.com/zlj857857-alt/onepluspad-2pro-woa)（自研 `qcom_gpu.sys` + `a830_umd` + Turnip + Zink）
> 更新：2026-12-13（P1 真机两轮崩溃的结论 + DSDT 复核后重写）

---

## 0. 现状更正（先读这一段，它推翻了旧版的 P1 假设）

旧版把 `0x03D60000` 当作 GMU，这是**错的**。按 `\_SB.GPU0._CRS`（`Silicium-ACPI/Platforms/Xiaomi/odin/DSDT.dsl:11044`）逐字节解码：

| `RESI` 名 | 物理基址 | 长度 | 真正的身份 |
|---|---|---|---|
| `MDP_REGS` | `0x0AE00000` | 0x200000 | MDSS（显示，**已确认有电**） |
| `DP_PHY_REGS` | `0x088E0000` | 0x34000 | DP PHY |
| `GFX_REGS` | `0x03D00000` | 0x3F010 | GPU 核心（RBBM/CP/GRAS…） |
| `GFX_REG_CONT` | `0x03D60000` | 0x3F000 | GPU 控制窗（含 `GPU_CC`） |
| `GPU_CC` | **`0x03D90000`** | 0x9000 | 时钟/GDSC 控制器（CX 域） |
| `GPU_RSCC` | `0x03DE0000` | 0x10000 | RSCC |
| `GPU_PDC_SEQ_MEM` | `0x0B290000` | 0x10000 | PDC 序列内存 |
| `GPU_PDC_REGS` | `0x0B490000` | 0x10000 | PDC 寄存器 |
| `GMU` | **`0x0AA00000`** | 0x100000 | GMU（真正的 GMU） |

两条硬结论：

1. **`GPU0` 里没有 `_PS0` / `_PR0` / `_PR3` / `_DSM` / `PowerResource`。** ACPI 只有 `_HID/_SUB/_UID/_CLS/_DEP/_CRS/_ROM/RESI`。
   ⇒ **ACPI 与 Windows 永远不会给 GPU 上电**。devnode 处于"D0"只是名义上的；CX/GX 域、时钟、GMU 全得驱动自己做。
2. **P1 的探针（sleep 20 s 后读 `0x03D00000`）就是两次 45 s 崩溃的元凶**（真机证据：`logs/p1/SYSTEM` 与推下去的 hive md5 完全相同、`odinkmdod.log` 与 p0 完全相同 ⇒ Windows 一个字节都没写、KMDOD 一次都没起来；45 s 回来 = 内核起来约 35 s 后死，正好是第一次 MMIO 读的时刻）。GX 域是塌的，读它就是总线错误 → WHEA。

> 教训固定下来：**先上电，再映射**。任何 MMIO 之前先证明那个域是 on 的。

---

## 1. 路线（不变的部分仍然成立）

| 目标 | 手段 | 是否需要 VidMm |
|---|---|---|
| 桌面显示、亮度 | **已有 KMDOD**（`odinKmdod.sys`，已跑通、DSI DCS `0x51` 调光可用） | 不需要 |
| Vulkan 3D | **Mesa Turnip** + 自研 KMD 的 IOCTL | 不需要 |
| OpenGL | **Zink**（GL→Vulkan） | 不需要 |
| D3D9/10/11 | **DXVK**（D3D→Vulkan，有 arm64ec 构建） | 不需要 |
| D3D12 | 暂缓 | — |

```
应用 (x64/ARM64) ── DXVK / Zink ──┐
应用 (原生 Vulkan) ───────────────┴──> Turnip ICD (用户态, ARM64/ARM64EC)
                                        │  IOCTL: 分配/映射/提交/栅栏
                                        v
                              odgpu.sys  (自研 KMD)
                                 ├ 上电: GPU_CC 0x03D90000 (CX→GX GDSC) + RPEN 投票
                                 ├ GPU MMIO 0x03D00000 / PDC 0x0B490000
                                 ├ GMU 0x0AA00000: 固件加载 + HFI 协议
                                 ├ SMMU / 页表
                                 └ CP ring buffer 提交
桌面合成 ──> odinKmdod.sys (KMDOD, 仅扫描输出, 已有)
```

**为什么不写完整 WDDM 小端口**：参考项目写完整小端口是因为它要自带 D3D11 UMD。我们用 DXVK 代替 UMD，就不需要 `DxgkDdiPresent`/驻留/补丁位置那一整套 VidMm 语义——那正是参考项目耗时最久、3D 最不稳的地方。

---

## 2. 阶段（路线 C，按"上电优先"重排）

| 阶段 | 内容 | 验收 | 预估 |
|---|---|---|---|
| **C0** | 回滚到已知可用配置：`SYSTEM.good2` + `odinKmdod.good.110488.sys`，删掉所有探针驱动 | 桌面正常、亮度可调、无 BSOD | 0.5 h |
| **C1** | **阶梯探针**（放在 `odinKmdod` 自身 `StartDevice` 之后，带注册表开关）：`MDSS 0x0AE00000`（必有电，验证通路）→ `GPU_CC 0x03D90000`（读 GDSCR 就知道 CX/GX 是否塌）→ 最后才碰 `0x03D00000`。**每步 `ZwFlushKey` 落盘** | 拿到三点事实：通路 OK / CX 是否 on / GX 的 `PWR_STAT` | 1 天 |
| **C2** | 上电：`GPU_CC +0x1004`（CX GDSCR）→ `+0x100C`（GX GDSCR，`clamp_io_ctrl 0x1014`），配合 `\Device\RPEN` 投 CX/GX 电压与时钟；用 `GPU_CC HW_REV` + `GFX RBBM_GPU_ID` 验证 | 读出 `RBBM_GPU_ID` = A660 族（`0x06000600`） | 3–5 天 |
| **C3** | GMU：载 `qcdxkmsuc8350.mbn` 到 GMU 内存，走 PDC（`0x0B490000`/`0x0B290000`）握手，起 HFI 队列 | GMU 从 reset 到 running，HFI 首包往返 | 1–2 周 |
| **C4** | 内存与提交：连续页 + SMMU 页表 + `CP_RB` ring + memstore/fence | 提交一条只写寄存器的 IB，CP 执行完并回写 fence | 1–2 周 |
| **C5** | Turnip winsys：把 `DRM_IOCTL_*` 语义映射到 `odgpu.sys` 的 IOCTL；`vkCreateDevice` + 清屏三角形 | `vulkaninfo` 认出 Adreno 660；清屏三角形出画面 | 1–2 周 |
| **C6** | Zink（GL）+ DXVK（D3D9/10/11）落地，DWM 仍走 KMDOD | 一个 D3D11 小样例有硬件加速帧 | 3–5 天 |

---

## 3. 最大风险

1. **a660 的 `zap` shader**：Linux 上必须先用 secure PIL 载 `a660_zap.mbn`（我们包里已有 `odin_a660_zap.mbn`），把 GPU 从 secure 态拉到非 secure，否则 CP 起不来。Windows 侧 TZ 通道未验证（`\Device\QcTrEE` / `qcscm` 在跑，但没有从内核调 PAS 的现成例子）。
2. **RPEN 投票接口未知**：`\Device\RPEN` 存在，但它是 Qualcomm 私有 IOCTL；CX/GX 没有电压/时钟可能根本点不亮 GDSC。这是 C2 的主要未知，**优先离线逆 `rpen*.sys`**。
3. **HFI 协议**要照 Linux `adreno_gmu.c` / `a6xx_gmu.c` 自己实现。
4. **硬复位风险**：每阶段都以"只读、单变量、每步落盘"为前提；写寄存器前先确认读得回合理值。
5. **工作量**：顺利也是数周。

---

## 4. 立刻要做的三件事

1. **C0 回滚**（本轮正在跑）：`SYSTEM.good2` + `odinKmdod.good.110488.sys`，删 `odgpu.sys`/`dxpatch.sys`/`pepprobe.sys`，并删掉 `SYSTEM.LOG1/LOG2` 以免旧事务日志被重放。
2. **C1 阶梯探针**：改 `kmd/kmdod`（我们自己的 KMDOD 源码），在 `StartDevice` 成功后按开关做三级读，每级 `ZwSetValueKey` + `ZwFlushKey`。
3. **并行（离线、零风险）**：逆 `rpen8350.sys` 的 IOCTL，找 CX/GX 投票入口 —— 这是 C2 的钥匙。

> `qcdx` 那条线**暂停不删**：它其实已经走到 `StartDevice` 内部才失败（m18/m19 把 AddDevice 打通了），IAT 打点工具仍在，万一 C2 撞墙可以回去继续。
