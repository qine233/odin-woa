# odin 显示驱动 / 原生亮度：实验台账

> 设备：Xiaomi MIX 4 (`odin`, SM8350, serial `ODIN_SERIAL_PLACEHOLDER`)，Windows 11 ARM64 26100
> 目标：自研 KMDOD 显示驱动 + 面板原生亮度（DCS `0x51`）

> [!IMPORTANT] 已完成：Windows 亮度滑块直接驱动 AMOLED 面板
> 用户亲自拖动滑块验证通过；系统侧同时闭环：
> `WmiSetBrightness(30) → 回读 30 → 面板变暗`，`WmiSetBrightness(100) → 回读 100`。
> 证据链：`WmiMonitorBrightness Active=True Current=100 Levels=0..100`，
> `WmiMonitorBrightnessMethods PRESENT`，`VideoOutputTechnology=0x80000000 (internal)`，
> 显示器 `FriendlyName = "Integrated Monitor (ODIN AMOLED)"`，`HardwareID = MONITOR\XMD0300`。

## 两个决定性根因

### 1. 命令发不出去：MDP 从不让路

固件把 **`DSI_COMMAND_MODE_MDP_CTRL2 (0x1B8)` bit16** 置 1，语义是"**关闭 MDP idle 让路**"。
MDP 命令模式流于是永不释放总线，DSI 的 DMA 命令引擎拿不到机会，
`SW_TRIGGER` 从固件交接那刻起就是 1，任何触发都不会被消费 —— 拖了十几轮的真凶。

```c
/* dsi_ctrl_hw_cmn_cmd_engine_setup() */
if (!cfg->mdp_idle_ctrl_en) { reg |= BIT(16); }   /* <- 固件处于这个分支 */
```

修法：清 bit16 + `COMMAND_MODE_MDP_IDLE_CTRL (0x194) = BIT(12) | len`。

### 2. Windows 不调用：输出类型报成了外接显示器

`QueryChildRelations` 一直走 `Flags.IsInternal ? VOT_INTERNAL : D3DKMDT_VOT_OTHER`，
而 `IsInternal` 从未被置位 ⇒ `VOT_OTHER` ⇒ Windows 认为这是外接显示器，**不提供亮度滑块，也从不调用 SetBrightness**。

改为强制 `D3DKMDT_VOT_INTERNAL` 后，Windows 开机即自动下发
`100% (0x0FFF)` → `75% (0x0909)` 三次调用。

### 3. 没有滑块：驱动从未上报 EDID

链路通了（`SetBrightness` 被调用、面板真的变亮变暗）但 UI 里始终没有滑块。
离线读设备 SYSTEM 注册表找到原因：

```
Enum\DISPLAY\  →  只有 Default_Monitor
Class\{4d36e96e-...}\0000..0002  →  "Generic Non-PnP Monitor"，MaxResolution=1600,1200
```

`bdd.cxx` 里 `GetEdid()` 是**空桩**：清零缓冲区、置 `EDID_Attempted`、直接返回成功，
`EDID_Retrieved/ValidHeader/ValidChecksum` 永远是 FALSE ⇒ `QueryDeviceDescriptor` 一直答
"无 EDID" ⇒ Windows 退回通用非 PnP 显示器 ⇒ `monitor.sys` 不加载 ⇒
**`WmiMonitorBrightness` / `WmiMonitorBrightnessMethods` 根本不存在**，
而设置页和快捷设置的亮度滑块绑定的就是这两个 WMI 类。

修法：`tools/gen_edid.py` 生成合法 EDID 1.4 基础块（1080×2400@60、RGB 8bpc、6.9×15.2 cm、
厂商 `XMD`、名称 `ODIN AMOLED`、校验和正确），`GetEdid()` 直接返回该块并置位三个有效标志。
Windows 随即创建 PnP 显示器 `DISPLAY\XMD0300\...`（FriendlyName 被识别成 **Integrated Monitor**），
亮度滑块出现。

## 可用的 DSI 发送序列（硬件验证）

```
MDP idle 打开:  0x1B8 &= ~BIT(16) ; 0x194 = BIT(12) | 0x20
包(寄存器 FIFO): 0x15C=0 → 0x1EC=1 → 延时 → 0x1EC=0 → 0x15C=(BIT1|BIT2|3<<16)
                 0x17C = dword0 (WC | DT<<16 | 0xC0<<24)
                 0x17C = dword1 (payload)
                 0x4C  = 8
配置:            0x84 = (原值 & ~0xF) | 0x4     ← 保持固件的 TE+SW
                 0x3C = 0x14000000              ← 嵌入模式 + LPM（关键：不能改成 HS）
触发:            0x90 = 0 ; barrier ; 0x90 = 1 ; 延时
```

- 亮度包：`DT=0x39, WC=3, payload = 51 hi lo FF`（`bl-inverted-dbv`，12 bit）
- 睡眠包：`DT=0x05, WC=1, payload = 10`（DCS enter sleep，用于确认通道）

## 驱动实现要点

- `OdinBlSet()` 只记录目标值 + `KeSetEvent`，**绝不在调用上下文里碰 DSI**
  （Present 期间访问 DSI 会硬挂整机，且 bugcheck 自身都跑不完，deadman 会失效）
- 专属工作线程 `OdinLevelWorker`：先让启动稳定 20 s，然后把排队的请求逐个写进面板
- `DXGK_BRIGHTNESS_INTERFACE_2`，101 级，OLED 感知曲线 `0x18 .. 0x0FFF`

## 无人值守闭环

`boot_a` 已刷 TWRP ⇒ 任何 reset 自动落回 TWRP；deadman = 定时 `KeBugCheckEx` + `CrashDumpEnabled=0`。

| 命令 | 作用 |
|---|---|
| `odinctl.sh cycle --bl N --deadman S` | 回TWRP → 挂载 → 刷驱动 → 写开关 → 校验 → 启动 → 等自愈 → 拉日志 |
| `odinctl.sh param <Name> [keypath]` | 离线读回注册表值 |
| `odinctl.sh nodump` | 关崩溃转储 |
| `odinctl.sh twrp / mount / getlog / push / win / rollback` | 单步 |

## 踩过的坑（全部已修）

1. **`hivexsh setval` 是替换整个节点的所有值**，不是设一个值 → `BlTest` 之前从未真正写入。且必须写 `dword:0x%08x`（base-0 解析）。
2. **日志带缓冲写入**（`FILE_WRITE_THROUGH` 只在注释里）→ 前 5 轮实验全部盲飞。已加 write-through + `ZwFlushKey`。
3. **`slot-unbootable:a: yes`** → 引导器拒绝 `fastboot boot`（`Load Error`）。修：`fastboot set_active a`，已固化进 `fb_boot`。
4. **Present 期间碰 DSI 会硬挂整机** ⇒ 所有 DSI 访问放到系统线程。
5. `cycle` 等待逻辑 0 秒返回（fastboot 移交镜像后仍枚举几秒）→ 改成"先等消失再等出现"。

## 关键实验索引

| BlTest | 做法 | 结果 |
|---|---|---|
| 0 | 只读审计 | 读 `0x50` 挂 ⇒ 读有风险 |
| 1 | 内存 DMA（Present 内） | 卡在 `SW_TRIGGER` 写 |
| 4 | 寄存器 FIFO（Present 内） | 同一行也挂 ⇒ 与 SMMU 无关 |
| 5/6 | 60 s 后延迟读 / 写回读 | 寄存器块**完全健康** |
| 7 | 128 寄存器快照 | `TRIG=0x4`、`SW=1`、`DMA=0x14000000`、`CTRL2=0x00110008` |
| 9 | 发送挪进系统线程 | 全程不挂，但触发不消费 |
| 10 | 窗口调度 | 配置写入正确，仍不发 |
| 11 | 控制器软复位 | 卡死状态清不掉 |
| 12 | 三分支 + INT 判读 | `INT_CTRL` 只回显使能位（判据失效） |
| 13 | LPM/触发源 4 组合 | 首次出现"稍微变暗" |
| **14** | **打开 MDP idle 让路** | **DCS 0x10 → 屏幕彻底变黑 ✅** |
| **15** | **亮度阶梯** | **逐级变暗再回亮 ✅** |
| **2** | **接口模式 + 强制 VOT_INTERNAL** | **Windows 自动下发 75%，面板生效 ✅** |
| **EDID** | **上报静态 EDID 1.4** | **`DISPLAY\XMD0300` 出现，WMI 亮度类出现，滑块可用 ✅** |

## 当前配置

| 值 | 内容 |
|---|---|
| `QCDX\Parameters\BlTest` | **不存在**（驱动默认即 `2`，全新安装无需改注册表） |
| `QCDX\Parameters\BlDeadmanSec` | `0`（关闭自动重启） |
| `Control\CrashControl\CrashDumpEnabled` | `0` |
| `odinKmdod.sys` | `a3c0097cd4f17e9ee2e10d87966fe166` |
| Startup 项 | 已清空（`OdinAutoReport.cmd` 已删除，不再自动重启） |

开关语义（`BlTest`）：缺席或 `2` = 生产行为（亮度完全由 Windows 驱动）；
`0` = 完全不碰 DSI；`1` = 单次 `0x51`；`>2` = 各类诊断探针。
`OdinBacklightLoadConfig()` 已从 `StartDevice` 提前到 `DdiAddDevice`，
因为 `dxgkrnl` 在 `StartDevice` 之前就会 `QueryInterface`（之前每次启动会先答 7 次"不支持"）。

## 可选后续

- 亮度曲线微调（当前二次曲线在低段偏暗，可按观感改成 `pow 2.2`）
- `DxgBoot` AutoLogger 保持 `Start=0`
- 清理 `C:\gpu\*` 旧脚本、`/sdcard/boot_*.orig.img`
- 继续方案 A：接管 MDP/DSI，让 Windows 自己拥有整条显示管线

## 纪律

- 只动 `boot` 分区（已备份 `backup/boot_a.orig.img`, `boot_b.orig.img`），其他分区不刷
- 保护 Wi-Fi / PMIC / PILC / 电池 / 触摸 / `C:` 208 GiB
- `BlTest=0` 必须始终稳定（完全不碰 DSI）
- 每次启动前 `set_active a`，避免 A 槽被标记不可启动

---

## GPU / 3D / DX12（2026-12-10 勘察结论）

现状：**没有硬件 3D**。dxdiag 当前渲染器是「Microsoft 基本显示驱动程序」（WARP，软件 D3D12 FL 12_1）。
Adreno 660 那条 WDDM 适配器存在但状态是 **Code 43（`CM_PROB_FAILED_POST_START`）**，即驱动加载、资源也分配了，
但在 StartDevice/适配器初始化阶段失败 → Windows 回退到 Basic Display Driver（所以屏幕仍然可用，不黑屏）。

已确认的事实（真机取证）：

| 项 | 状态 |
|---|---|
| 厂商驱动包落盘 | ✅ `DriverStore\FileRepository\surfaceduo2_dx.inf_arm64_0e3a23bb9db59a5a\`（sys/mbn/bin/UMD 全在） |
| 扩展 INF | ✅ `surfaceduo2_dxext_mtp8350.inf_...`，`AcpiExtFile=qcdxkmext8350_AND.bin` |
| ACPI 设备 | ✅ DSDT 里 `\_SB.GPU0`（`_HID QCOM1A36`, `_SUB AND08350`）带完整 `_CRS`（MDSS `0x0AE00000`、GPU `0x03D00000`、GMU `0x03D60000`、中断 0x73/0x375/0x36E/0x14C/0x14D/0xCE）与 `_DEP`（MMU/IMM/PEP/PMIC/PILC/RPEN/TREE/SCM） |
| 平台链 | ✅ `qcpep`(boot) / `qcPILC` / `qcscm` / `QcTrEE` / `qcsmmu` 都在；`ACPI\QCOM1AE0`(PIL) 绑定正常 |
| ZAP | ⚠️ 已把 `qcdxkmsuc8350.mbn` 换成 odin 自己的 `a660_zap`，**但没有任何日志证明 PIL auth/load 成功** |
| 设备节点归属 | 活节点 `...SUBSYS_AND08350&REV_000F\0` → `Driver=Class\{4d36e968}\0001`（我们的 KMDOD）；`Class\0000` 才是厂商条目（含 UMD 路径、AcpiBaseFile） |
| `AcpiBaseFile` | ⚠️ 被手工设成 `qcdxkmbase8350_54.bin`，而按 INF 规则 REV_000F 应走 `qcdxkmbase8350.bin` |
| 历史 livedump | `LiveKernelReports\WATCHDOG-20240401-1854.dmp`：bugcheck `0x193`(VIDEO_DXGKRNL_LIVEDUMP)，arg2=`0x4D4F4351`("QCOM") → 厂商驱动确实曾进到 WDDM 层 |

取证缺口：qcdx 侧没有任何可用日志（无 ETW manifest、QDSS 已放弃、USB 无法做内核调试）。
下一步靠 `Microsoft-Windows-DxgKrnl/Operational` + `System` 事件 + ProblemCode 变化来二分。

新增基础设施（本轮）：
- `tools/hiveset`（C + libhivex）：**能正确写 REG_SZ / REG_EXPAND_SZ / REG_MULTI_SZ / DWORD**，
  解决了 `hivexsh` 写字符串会把值写成乱码、无法离线改 `ImagePath` 的死穴 → GPU 驱动切换现在可以安全回滚。
- `odinhello.sys` 改成**引导看门狗**：`Start=0`，读 `Services\odinhello\BootDeadmanSec`（读后立刻清零＝一次性），
  到点 `KeBugCheckEx(0x0D1D0002)`。不碰显示，所以显示管线挂死时它仍能自愈重启回 TWRP。当前值 `0`＝未武装。
  （2026-12-11 收尾：该服务与文件已删除，看门狗改由 `odinKmdod` 内置的 `BlDeadmanSec` 承担。）

---

## 2026-12-11 凌晨：Code 39 解决 → 亮度滑块真机恢复 ✅

### 结果

「Windows 里没有亮度滑块 / 适配器 Code 39」这个问题**已彻底解决并真机验证**：

- Device Manager / `Win32_VideoController` 里出现 **Odin Display Only Adapter (KMDOD)**，`Status=OK`、`Problem=0`、`ConfigManagerErrorCode=0`
- `WmiMonitorBrightness`：`levels=0..100`（101 级）、`WmiMonitorBrightnessMethods` 1 个
- 探针连续 `WmiSetBrightness 30 / 70 / 100`，每次 900 ms 后读回 **30 / 70 / 100**，完全一致
- 用户手动拖动滑块时，驱动日志同步出现 17 组 `BL_SetPct` / `BL_SetHw` / `P15_Level`（如 `0x0B→0x49`、`0x2E→0x375`、`0xFFF`），
  即 **Windows 亮度请求 → KMDOD → DSI 背光寄存器** 整条链路是通的
- 长时间运行（>2 分钟，多次拖动）**不再卡死**

### 根因 1：`tools/hiveset` 写 REG_SZ 缺结尾 NUL（今晚大部分失败的元凶）

`utf8_to_utf16le()` 写完字符后直接返回，没有补 `\0\0`。于是所有经它写的字符串值都少了终止符：

- 设备 `Service` 变成 `odinKmdodICEID`（把相邻数据一起吃进来）
- `ImagePath` 尾部带脏字节 → `IopLoadDriver` 返回 `0xC000026C`
- `Group` / `Start` 解析异常 → SCM 拒绝启动

修复：`utf8_to_utf16le()` 末尾补两个 0 并重编。`hivesetmulti.py` / `hivesetbin.py` 走 libhivex 传长度，不受影响。
**教训：离线改 hive 的字符串值后，必须用 `hivexget` 回读确认尾巴干净。**

### 根因 2：PnP 的"反复失败粘滞态"

`Start=3`（需求启动）连试 6 轮全是 39/0x26C，即便驱动本身没问题（用 `Services\odinTEST` + `Start=0` 手动加载
能证明 `DriverEntry` 成功、`DxgkInitializeDisplayOnlyDriver` 返回 `STATUS_SUCCESS`）。
把设备键 `ConfigFlags` 置 `0x20`（`CONFIGFLAG_REINSTALL`）强制 PnP 重装后，PnP 才恢复正常
（K 轮：设备变 `Status=OK`，但被 `display.inf` 抢成 "Microsoft Basic Display Adapter"）。

### 根因 3：绑定身份不干净

厂商的 `Class\{4d36e968}\0000` 条目里带着 UMD 路径、`AcpiBaseFile`、`AcpiExtFile`，PnP 用它启动必失败。
最终做法是**造一个全新的 `Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}\0002`**：

| 值 | 内容 |
|---|---|
| `InfPath` | `oem42.inf` |
| `InfSection` | `QCDX_Inst_Base.NT` |
| `MatchingDeviceId` | `ACPI\VEN_QCOM&DEV_1A36` |
| `DriverDesc` | `Odin Display Only Adapter (KMDOD)` |
| `DriverVersion` | `1.0.0.1` |

设备实例 `...\REV_000F\0`：`Driver={4d36e968…}\0002`、`Service=odinKmdod`、`ServiceOld=qcdxkm8350`、`ConfigFlags=0`；
`Services\odinKmdod`：`Type=1, Start=3, ErrorControl=1, ImagePath=\SystemRoot\System32\drivers\odinKmdod.sys`。

### 之前误判的"卡死"

Round L 之后机器回到 TWRP，被当成 `PresentFirst` 之后挂死。实际原因是当时用的自编二进制（带注册表镜像标记）
确实有问题；Round M 换成已知可用二进制 `backup/odinKmdod.good.110488.sys`（sha256 `874b9810…ba05`）后，
日志显示流程全部走完，且 **没有 `BL_DeadmanFired`** —— 机器是被 `verify.ps1` 里的 `shutdown /r` 自己重启的。
教训：**看门狗日志行是判断"真挂死 vs 正常重启"的关键证据。**

### 本轮完整成功日志（`C:\Windows\odinkmdod.log`，FILE_WRITE_THROUGH）

```
S0_Entry=0x1   S1_DxgkInit=0x0   DdiAdd=0x0     DdiAddOK=0x0   DdiStart=0x0
S2_StartDevice=0x1  S3_GetDevInfo=0x0  S4_Acquire=0x0
S5_Width=0x438  S6_Height=0x960  S7_Stride=0x10E0
BL_InitEnter=0x0  BL_MapOK=0x0  BL_CmdPa=0xFBA47000  BL_InitOK=0x0  BL_WorkerArmed=0x0
StartOK=0x0  QAI_CapsOut=0x220  QAI_CapsMin=0x21F  QAI_CapsOK=0x0
EDID_Hdr=0x1  EDID_Chk=0x1  BL_QI_V2=0x0  PresentFirst=0x0
BL_SetCount=0x01..0x11  (BL_SetPct / BL_SetHw / P15_Level …)
```

### 诊断配方（保留）

- 内核看门狗：`Services\QCDX\Parameters\BlDeadmanSec = N`（秒）。驱动读后**立即清零并 `ZwFlushKey`**，
  到点写 `BL_DeadmanFired` 后 `KeBugCheckEx(0x0D1D0001)` → SoC 复位 → 因为 UEFI 是 `fastboot boot` 一次性加载的，
  复位后自动落回 `boot_a` = TWRP，不会形成重启死循环。
- 探针：`C:\gpu\verify.ps1` + Startup 里的 `OdinGpuLab.cmd`（**收尾时已删除**；主机副本见 `tools/OdinVerify.ps1`）。
- 探针写文件后必须 `Start-Sleep 8` 再重启/关机，否则 NTFS 没刷盘，读到的全是旧内容。

### 本轮工具

| 路径 | 说明 |
|---|---|
| `tools/hiveset.c` | 修 NUL bug + 重编 |
| `tools/hivesetbin.py` | 写 REG_BINARY（`GroupOrderList`） |
| `tools/hivesetmulti.py` | 写 REG_MULTI_SZ |
| `backup/SYSTEM.good-brightness-2026-12-11.hive` | **已验证可用**的 SYSTEM hive 快照（亮度可用状态） |
| `backup/odinKmdod.good.110488.sys` | 已验证可用的驱动 |

### 收尾状态（2026-12-11 00:14）

- 删除 Startup 项 `OdinGpuLab.cmd`（不再自动重启/探测）
- 删除实验残留：`System32\drivers\odin{hello,gpu,wdf115,wdf125,wdf127,wdf131,wdf133,wdf135,wdfreg}.sys`、
  `System32\odinboot.exe`、`C:\gpu\verify.ps1`、`C:\gpu\lab\*`
- 删除实验服务键：`odinboot`、`odinwdfmm`、`odinwdfreg`；现存 `odinKmdod`、`odintouch` 两个
- `BlDeadmanSec` 已为 `0`（未武装）；`BlTest=2`
- 设备名已修正为 `Odin Display Only Adapter (KMDOD)`；`DEVPKEY_Device_DriverDesc` 仍读作
  "Microsoft Basic Display Adapter"，那是 K 轮 `display.inf` 安装留下的属性缓存，不影响功能
  （`DeviceDesc`、适配器名、`Win32_VideoController.Name` 都已是我们的）
- NTFS：`sync` → `umount` → `fsck.ntfs -n` 通过

### 下一步（GPU 主线）

亮度这条线到此收口。要拿 3D/DX12 仍得回到厂商 `qcdxkm8350.sys`：
设备绑回 `Class\0000`（厂商身份）→ 先修 `AcpiBaseFile`（`REV_000F` 应走 `qcdxkmbase8350.bin`，不是 `_54.bin`）
→ `ConfigFlags=0x20` 让 PnP 重装 → 目标是从 Code 39 变成 Code 43 或 Code 0。
若失败，随时可用 `backup/SYSTEM.good-brightness-2026-12-11.hive` 回到"亮度可用"状态。

### 附录：2026-12-10 23:14 → 12-11 00:12 真机实验全表

| 轮 | 配置 | 结果 |
|---|---|---|
| A-D | `Services\QCDX` 三种 `ImagePath` 拼法 + 最小 WDM `odinhello.sys` | 全 Code 39 / 219 `0xC000026C` |
| — | `Services\odinTEST`（`Start=0`，无 Group）指向 `odinKmdod.sys` | `S0_Entry=1`、`S1_DxgkInit=0` ⇒ 镜像正常、`DxgkInitializeDisplayOnlyDriver` 成功 |
| B | `QCDX` `Start=1`/`Group=Video`/`Tag=2` | 启动阶段不加载，7026 列出 QCDX |
| C | `QCDX` `Start=0`、删 Group/Tag、`Driver=Class\0001` | `S0=1`、`S1=0`，Code 39 → **Code 31**（`CM_PROB_FAILED_ADD`, ProblemStatus `0xC00000BB`） |
| D | `Start=1`/`Group=Video`/`Tag=3` | 不加载（发现 `GroupOrderList\Video` 只有 `[1]`） |
| E | 同上 + `GroupOrderList\Video=[1,3]` | 仍不加载 ⇒ Group 不是唯一原因 |
| F | 删掉重建 `Services\QCDX`（`Start=3`、最小键） | 回到 Code 39 ⇒ PnP 需求启动路径对任何自装显示驱动都失败 |
| G | `Start=0`/`Group="Video Init"`/`Tag=2` | `S0=1`、`S1=0`，但 `M_DdiAdd` 不存在 ⇒ AddDevice 从未被调用 |
| H | 独立服务 `Services\odinKmdod` + `Service=odinKmdod` | 219: `Driver\odinKmdod 0x26C`；`ProblemStatus=0xC0000034` |
| I/J | 修 NUL bug 后重写全部关键字符串（绝对 `\SystemRoot\...`） | 未加载（探针输出是陈旧数据） |
| K | 设备 `ConfigFlags=0x20`（REINSTALL） | **PnP 重装成功**：`Status=OK`/Problem=0，但被绑成 MSBDA（`display.inf`） |
| L | 新建 `Class\0002`（我们自己的 KMDOD 身份）+ `Service=odinKmdod` | **驱动跑通**，但当时用的自编二进制有问题，且探针脚本自行重启 |
| M | 换回 `backup/odinKmdod.good.110488.sys` + `BlDeadmanSec=100` | **全流程成功**（见正文日志），亮度 WMI 读写一致 |
| N | 同上 + 去掉脚本内重启 + 设备名修正 + `BlDeadmanSec=300` | **真机亮度滑块可用**（用户手动验证），17 次拖拽全部生效 |

---

## 2026-12-11 00:20 → 00:45：厂商 qcdx 驱动真正跑起来了（Round O-U）

目标：回答"厂商 Adreno 驱动在这台机器上到底能走到哪一步"。**结论：它能加载、能被 PnP 启动，
并且真的执行到了 GPU 上电/固件阶段，最后在 SoC 侧崩掉（`SOC_SUBSYSTEM_FAILURE`）。**

### 关键结论（真机取证）

| # | 事实 | 证据 |
|---|---|---|
| 1 | 厂商镜像本身可加载 | 在我们的 KMDOD `DdiAddDevice` 里 `ZwLoadDriver(\Registry\...\Services\QCDXTEST)` → **`V_Load=0x0`**（STATUS_SUCCESS），系统不崩、亮度照常 |
| 2 | 厂商 INF 的服务名是 **`QCDX`** | `oem43.inf` = `SurfaceDuo2_dx.inf`：`AddService = QCDX, 0x2, QCDX_Service`、`ServiceBinary=%13%\qcdxkm8350.sys`、`StartType=3`、`ErrorControl=0` |
| 3 | INF 的 `AddReg` 值落在 **class key**（不是设备键） | `Class\{4d36e968}\0000` 里同时有 `UserModeDriverName`/`InstalledDisplayDrivers`/`AcpiBaseFile`/`AcpiExtFile`/`FeatureScore`，与 INF 完全对应 |
| 4 | `ConfigFlags=0x20` 只是"重装当前驱动" | PnP 重装成 MSBDA（`display.inf`），`setupapi.dev.log` 里连 `1A36` 都没有 ⇒ 它**不重新排名驱动**，不能用来换驱动 |
| 5 | 设备绑 `Service=QCDX` + `Driver=Class\0000` 后，驱动**加载成功** | 设备管理器 **Code 31**（`CM_PROB_FAILED_ADD`），不再是 Code 39 / `0x26C` |
| 6 | Code 31 的真实 NTSTATUS = **`0xC0000182`**（`STATUS_DEVICE_CONFIGURATION_ERROR`） | `C:\Windows\LiveKernelReports\WATCHDOG\WATCHDOG-*.dmp` 头：bugcheck `0x193`、`arg1=0x801`（AddDevice 失败）、`arg2=0xC0000182` |
| 7 | KMD 依赖三个伴生驱动（本机全缺） | 二进制里成对的表项：`qcdispproxy.sys`（Qualcomm Display Proxy）、`paneldriver.sys`、`bridgedriver.sys`，路径都是 `\SystemRoot\System32\drivers\`；全盘搜索 Windows 目录无任何匹配 |
| 8 | `AcpiBaseFile` 的两种变体**不改变** AddDevice 的结果 | Round T（`qcdxkmbase8350.bin`）= `0xC0000182`；Round U（`_54`）的 live dump `WATCHDOG-...0044.dmp` 同样是 `0xC0000182` |
| 9 | Round U 的蓝屏是**偶发**的，不可复现 | Round V 用完全相同配置（仅多开 `CrashDumpEnabled=3`）→ 稳定到桌面、只是 Code 31，没有蓝屏 |

### live dump 解析法（新工具，很好用）

dxgkrnl 在 miniport 启动失败时会丢一个 live dump 到 `C:\Windows\LiveKernelReports\WATCHDOG\`，
文件头是标准 `DUMP_HEADER64`：

```
offset 0x38 : BugCheckCode
offset 0x40 : Parameter1   (0x801 = AddDevice/StartAdapter 失败)
offset 0x48 : Parameter2   (失败的 NTSTATUS)
```

三行 python 就能读，比翻事件日志可靠得多：

```python
import struct
d = open(dmp, 'rb').read(0x200)
code, = struct.unpack_from('<I', d, 0x38)
p1, p2, p3, p4 = struct.unpack_from('<QQQQ', d, 0x40)
```

本机已有的对照：

| 文件 | arg1 | arg2 | 含义 |
|---|---|---|---|
| `WATCHDOG-20240401-1854.dmp` | `0x80B` | `0x4D4F4351`("QCOM") | 较早的实验，QCOM 自己报的 live dump |
| `...-0023.dmp` / `...-0025.dmp` | `0x801` | `0xC00000BB` | `STATUS_NOT_SUPPORTED` |
| `...-0037.dmp`（Round T） | `0x801` | `0xC0000182` | `STATUS_DEVICE_CONFIGURATION_ERROR` |

### 失败路径分析（代码推断，未证实）

`0xC0000182`（`STATUS_DEVICE_CONFIGURATION_ERROR`）在 Round T / U / V 三轮里**完全稳定**，
与 `AcpiBaseFile` 取 `qcdxkmbase8350.bin` 还是 `_54` 无关 ⇒ 不是"找不到基址文件"，而是驱动拿到了
它认为**不合法**的配置。两种可能：

1. 驱动在 `DxgkDdiAddDevice` 里就给 GPU 上电（走 ACPI/RPMh），上电序列失败 → 返回配置错误；
   Round U 那次 `SOC_SUBSYSTEM_FAILURE` 蓝屏正好是这个路径偶发地炸掉，与之一致。
2. 设备键/class key 里还有驱动必需的值没写全（`WDTFSOCDeviceCategory` 这个 device property 我们没补）。

第一次出现的是 `0xC00000BB`（`STATUS_NOT_SUPPORTED`，见 `...-0023/0025.dmp`，那时设备键还没有 INF 的那套值），
补上 INF 值之后变成 `0xC0000182` ⇒ **驱动确实读设备键**，而且往前推进了一步。

### 未解决 / 下一步

1. 让我们的 KMDOD 把 `ACPI\VEN_QCOM&DEV_1A36` 的 `_CRS`/`_DSD`/`_STA` 转储到文件，
   和 `qcdxkmbase8350_54.bin` 里的期望值对照 —— 这是判断"是不是 ACPI 配置不匹配"的唯一干净办法。
2. 补 device property `{5D078032-6378-437B-8DA5-9B32B7CA3FDD}`（INF 的 `AddProperty = WDTFSOCDeviceCategory`）。
3. 继续用 `0xC0000182` 作为判据做小步实验（每轮 ~4 分钟）。
4. 崩溃转储预案（本轮已开但未用上）：`CrashControl\CrashDumpEnabled=3` + pagefile 存在时，
   bugcheck 头会写进 `C:\pagefile.sys` 开头，TWRP 里 `dd` 前 4KB 即可读，**不必再进一次 Windows**。

### 本轮教训

- **`ConfigFlags=0x20` 不是"重新选驱动"**，只是重装当前驱动；想换驱动必须手工改 `Service`/`Driver` 并补全 class key 的值。
- **boot-time 实验框架（BootExecute + boot-start 看门狗）在这台机器上不可靠**：Round O/P 加了
  `Services\odinhello`(Start=0) + `BootExecute=odinboot.exe` 后，两次都在 `DdiAddOK` 之后 ~15-20 s 复位，
  而 `BootDeadmanSec` 没有被消费（看门狗根本没加载）。同样的启动项删掉后（Round Q）立刻恢复正常。
  ⇒ 需要"早期加载"时，改成**由我们自己的 KMDOD 在 `DdiAddDevice` 里做**（已验证可行）。
- 内核看门狗（`BlDeadmanSec`）在 Round Q 里 `BL_DeadmanArmed=120` 已打印，但 3 分钟过去**没有触发**，
  可靠性存疑；不要再把它当作无人值守的保险。
- 设备当前状态已恢复为**可用配置**（`backup/SYSTEM.good2-2026-12-11.hive` → `Service=odinKmdod`、`Driver=Class\0002`），
  真机确认桌面正常、亮度可调。

---

## Round W–Y（2026-12-11 01:00–01:30，厂商"原件"对照 + 取证）

目标：排除"我们改过的东西把驱动弄坏了"这一类原因，并拿到 PnP 侧的真实失败记录。

### W：恢复厂商原件（1 次开机）

先量后改，实测哈希：

| 文件 | 开机前 | 结论 |
|---|---|---|
| `System32\qcdxkmsuc8350.mbn` | `8988c28e…`（= odin 的 a660 zap） | **被 12-07 的 `install_gpu.cmd` 换过**，恢复为 `89c97f4c…` |
| DriverStore 同名文件 | `8988c28e…` | 同上，已恢复 |
| `System32\qcvss8350.mbn` | **不存在** | 已补（2 MB，来自驱动包） |
| `qcdxkmext8350_AND.bin` | `519e0446…` = 原版 | 无需动 |
| `qcdxkmbase8350.bin` / `_54` | 原版 | 无需动 |

同时把 `AcpiBaseFile` 从 `_54` 改回 INF 对 `REV_000F` 指定的通用版 `qcdxkmbase8350.bin`（设备键 + class key 都改）。
开机结果：**仍然 Code 31**（`STATUS_DEVICE_CONFIGURATION_ERROR` 不变）。

### X：取证（只读，`out/roundX_diag.sh`）

- 本轮**没有产生新的 WATCHDOG live dump**（`LiveKernelReports\WATCHDOG\*` 全是旧的 7 个），
  说明这次失败是**干净、快速的 AddDevice 失败**，不是超时/挂死。
- `System.evtx` 里 Kernel-PnP **219** 事件的字段结构已确认：
  `DriverName`=设备实例，`Status`=NTSTATUS，`FailureName`=`\Driver\QCDX`。
  - 更早的几轮（16:17–16:22，设备时钟）里 QCDX 连续失败 60+ 次，`Status=0xC000026C`
    （`STATUS_DRIVER_UNABLE_TO_LOAD`，即 **DriverEntry 阶段**就失败）；
  - 最新一轮（服务为 demand-start、`DriverEntry` 成功）**没有 219 事件**，
    与"`DriverEntry` 成功、`DxgkDdiAddDevice` 返回 `0xC0000182`"的判断一致。
- 取回的 `SYSTEM` hive 与开机前 `c1` 快照 diff：**PnP 没有把 `Service` 改回 MSBDA**，
  `Service=QCDX`、`Driver=Class\0000`、`ConfigFlags=0` 保持住了 ⇒ 绑定不是问题。
- live dump 里的模块列表确认 `qcdxkm8350.sys` 确实被加载（列表最后一项），
  同批还有 `qcpep8350`、`qcppx8350`、`qcsmmu8350`、`qciommu`、`qcpil`、`BasicDisplay/Render`。
- `setupapi.dev.log` 尾部早已停在 2024-04-02（镜像构建期），没有新内容。

### Y：目录假设（1 次开机）

INF 给的是**裸文件名**（`AcpiBaseFile=qcdxkmbase8350.bin`），驱动必须自己拼目录。
三个候选目录里只有 `System32\drivers\` 是空的，于是把 `qcdxkmbase8350*.bin`、
`qcdxkmext8350_AND.bin`、`qcdxkmsuc8350.mbn`、`qcvss8350.mbn` 全部补进 `System32\drivers\`。
开机结果：**仍然 Code 31**。

### 结论（本轮定性）

1. 不是"我们改坏了文件"：ZAP、`qcvss`、ext、base 全部原件，结果一模一样。
2. 不是"驱动装不上/绑定丢了"：`DriverEntry` 能跑通，PnP 也没重置绑定。
3. 不是"找不到基址文件"：三种目录都铺满了还是同样的错。
4. 剩下的差异只在**平台侧**——驱动拿到的 ACPI/PEP 组合它认为不合法
   （`AddDevice` 内部直接返回配置错误，且不写任何事件日志）。

### 新证据：配置里的 GDSC 名字

`qcdxkmbase8350.bin` 的 `PROPERTIES` 段里有：

```
gpu_cc_cx_gdsc
mdss_0_disp_cc_mdss_core_gdsc
video_cc_mvs0_gdsc / video_cc_mvs0c_gdsc
```

即驱动是按**名字**向平台的时钟/PEP 框架要电源域的。这台机器的 ACPI `\_SB.GPU0`
（`_HID QCOM1A36`、`_SUB AND08350`）`_CRS` 是完整的（MDSS `0x0AE00000`、
GPU `0x03D00000`、GMU `0x03D60000`、中断 `0x73/0x375/0x36E/0x14C/0x14D/0xCE`），
但"名字→电源域"的映射要由 PEP/时钟栈提供，**这一层无法从注册表或文件侧修补**。

### 当前状态

- 设备跑在厂商配置上（`Service=QCDX`），因此是 Code 31 + `BasicDisplay` 兜底：
  **能用，但没有亮度控制**。
- 可用配置快照仍在 `backup/SYSTEM.good2-2026-12-11.hive`，回 TWRP 一条命令即可恢复亮度。

### 剩下的两条路（都不便宜）

| 路线 | 内容 | 成本 | 成功概率 |
|---|---|---|---|
| A. 停在这里 | 亮度 + 软件渲染的可用 WoA | 0 | — |
| B. 补丁式逆向 | 已开 `TESTSIGNING`，可加载未签名驱动。需要先定位 `DxgkDdiAddDevice` 里返回 `0xC0000182` 的分支，改成跳过或伪造成功，再逐级看下一个失败点 | 数天，每轮 ~5 分钟 | 中低 |
| C. 平台数据 | 拿到 odin 专属的 GPU 平台配置（PEP/ACPI 侧 GDSC 映射） | 需要厂商固件，短期不可得 | 低 |

### 下一步（若继续）

1. 在 TWRP 里校验 `System32\drivers\qcpep8350.sys` / `qcppx8350.sys` 是否被早前实验替换过
   （`out/qcpep8350-*.sys` 有一堆变体），若是则恢复原件再测一轮 —— 这是唯一还没验证的"我们可能改坏过"的组件。
2. 路线 B 第一步：用 `RtlQueryModuleInformation` 的调用点反查 DDI 表位置，定位 `AddDevice`。

---

## Round Z（2026-12-11 01:28）——决定性发现：`0xC0000182` 的根因在 PEP/时钟层，不在显卡驱动

### 做了什么

在 TWRP 里核对 PEP 栈：

```
DriverStore\...\qcpep.wp8350.inf_arm64_197487082d8e6200\qcpep8350.sys
  实测 a2d6c414… (2844056 B)  ← 我们 11-30 自己改的 "WORKING" 版本
  厂商  0e05bc33… (2853104 B)
qcppx8350.sys 实测 3cf57f26… = 厂商原件 ✓
```

把厂商原版 PEP 换上去开机 ⇒ **卡在转圈（SoC 锁死，和 README 里记录的现象一模一样）**。
随即换回可启动的那版 PEP + `good2` 配置，恢复亮度可用状态。

### 结论（这次是闭环的）

- `qcpep8350` 的**原版在 odin 上必然挂死**（README 早已记录：`ClockDxe.efi` 同样挂，
  指向 SM8350-AC(odin) 的 **XBL/RPMh/ClockBSP 交接不匹配**）。我们能启动的 PEP 是**被阉过的**版本。
- `qcdxkmbase8350.bin` 的 `PROPERTIES` 明确要求按名字取电源域：
  `gpu_cc_cx_gdsc` / `mdss_0_disp_cc_mdss_core_gdsc` / `video_cc_mvs0[c]_gdsc`。
  这些域由 PEP/时钟框架提供；PEP 被阉 ⇒ **`DxgkDdiAddDevice` 拿不到 GPU 电源域 ⇒ 直接返回
  `STATUS_DEVICE_CONFIGURATION_ERROR (0xC0000182)`**，且不写任何事件日志。
- 这与全部实测现象自洽：驱动能加载、`DriverEntry` 能过、绑定不丢、文件齐全，
  但 `AddDevice` 一律在极短时间内失败，且换任何 `AcpiBaseFile`/ZAP/ext/目录都**完全不变**。

⇒ **GPU 3D 与 Wi-Fi / 基带 / 睡眠是同一个根**：PEP/时钟交接。不是显卡驱动配置问题，
   继续在 `qcdx` 侧做实验的期望收益接近 0。

### 状态（收尾）

- 已恢复：可启动 PEP（`a2d6c414…`）+ `good2` hive（`Service=odinKmdod`、`Driver=Class\0002`）。
- 设备：桌面正常、亮度可调；无硬件 3D（`BasicDisplay` 兜底）。

### 若真要继续（按性价比排序）

1. **修 PEP/时钟交接**（唯一有意义的方向）：目标是让厂商 `qcpep8350.sys` 在 odin 上不锁死。
   已定位的差异面：XBL/RPMh 版本、ClockBSP 的 BCM/rsc 表、PMIC 型号（odin 用 PM8350 系列但板级 rail 名字不同）。
   这条路一旦通，Wi-Fi 基带睡眠和 GPU 会一起解。
2. 路线 B（补丁 `AddDevice` 跳过电源域投票）：即使跳过，GPU 没上电，3D 依然跑不起来 ⇒ **无意义，已放弃**。
3. 路线 C（odin 专属平台数据）：与 1 等价，且依赖厂商固件。



---

## Round AA（2026-12-11 01:32）——修正：`PEP 缺 GPU 电源域名` 这个推断是错的

### 状态（用户实测）
- 桌面正常、亮度可调，设备管理器里 GPU = **odin display only adapter**（我们的 KMDOD）⇒ 已知可用配置。
- 之前那次"卡转圈"是厂商 PEP 没清干净导致的，本次冷启动自行进入桌面，监听脚本没被触发。

### 新证据（离线，真数据）
把两份 PEP 二进制的字符串表全量对比：

```
厂商原件 0e05bc33… (2853104 B)   GDSC 名 55 条
可启动版 a2d6c414… (2844056 B)   GDSC 名 55 条
comm 结果：两边的差集为空
```

两边**都含** `gpu_cc_cx_gdsc`、`gpu_cc_gx_gdsc`、`mdss_0_disp_cc_mdss_core_gdsc`、
`video_cc_mvs0_gdsc`、`video_cc_mvs0c_gdsc`——即 `qcdxkmbase8350.bin` PROPERTIES 点名要的
四个域在**可启动的那版 PEP 里也全都有**。

⇒ Round Z 里"PEP 被阉掉了 GPU 域 ⇒ AddDevice 拿不到电源域"的结论**不成立**，
   那条是把"原版必挂 + 域名表存在"两件事错误地串起来的推断，现在被真数据推翻。

### 修正后的判断
1. PEP 二进制层面不缺名字，缺的可能是**运行时是否真的把域发布出来**（取决于 ACPI 侧 PEP 设备表 /
   PEP 的配置块，odin 的板级 rail 名与 Duo 2 不同）。
2. 另一个同等可能的解释：`AddDevice` 失败**与 PEP 无关**，是 `qcdxkmbase8350.bin` 在平台信息
   （`_DSM`/资源描述符/GPU 频率表）上做了别的校验。Round Z 的"闭环"其实没闭环。
3. 因此**路线 B（补丁 `AddDevice`）重新有意义**：先定位它返回 `0xC0000182` 的具体分支，
   看这个失败是不是真的在等电源域——这决定后面是修平台还是修驱动。

### 下一步（不需要设备，可离线做）
1. 在 `analysis/qcdx.dis` 里定位 `DxgkDdiAddDevice`：从 `DXGK_INITIALIZATION_DATA` 的填写点
   （`DxgkInitialize` 的第一个参数）反查函数地址，再顺着 `0xC0000182` 的产生路径找调用点。
2. 查 `qcdxkmbase8350.bin` 的 PROPERTIES 里"域名字符串表"是被谁消费的（KMD 还是 base 里的解析器），
   确认它是"必须成功"还是"可降级"。
3. 若确认卡在电源域 ⇒ 回平台侧（PEP/ACPI 发布表）；若确认不是 ⇒ 继续驱动侧，这才有戏。

## Round AB–AN（2026-12-11 01:35–02:12）——阻塞点转移到「驱动包不被接受」，清幽灵把系统清崩

| Round | 内容 | 结果（用户实测 / 真机日志） |
|---|---|---|
| AB | 关快启、删 hiberfil、补 UMD 值、绑回 `Service=QCDX` | 桌面正常、**Code 31**、无亮度 |
| AC | 推 5 个 ARM64 UMD DLL、类键指向真实路径 | 仍 Code 31 |
| AD | PATCH1：`0x140317c34` `mov w19,w0`→`mov w19,wzr` | 仍 Code 31 |
| AF | 拉 evtx+7 个 live dump；PATCH2 完全跳过 PEP 调用 | 仍 Code 31 |
| AG | 只读取证（evtx/pnp/setupapi/盘上 md5/hive 快照/dxgkrnl.sys） | 拿到决定性证据（下） |
| AI–AL | 装 `woagpu` 采集服务（cmd / powershell 三种写法） | SCM 启动 3 次（7034），**零产物** |
| AM | 把 `woagpu` 改 Start=4 后开机 | 蓝屏 |
| AN | 删幽灵实例 `QCOM1A36`、`SUBSYS_MTP08350`；删 `woagpu`；开 minidump=3 | 开机数分钟内蓝屏，**无 dump、无事件** |

### 决定性证据（真机日志，真数据）

1. **PnP 选的是 MSBDA，不是 qcdx**（`Kernel-PnP/Configuration` id=410）：
   `DeviceInstanceId=ACPI\VEN_QCOM&DEV_1A36&SUBSYS_AND08350&REV_000F\0`、
   `DriverName=display.inf`、`DriverSection=MSBDA`、`DriverRank=0x00fb2006`、
   `MatchingDeviceId=ACPI\CLS_0003&SUBCLS_0000`、
   `OutrankedDrivers=oem43.inf:ACPI\VEN_QCOM&DEV_1A36:80D12001`。
   ⇒ 厂商包排名带 **bit31（签名不信任）**，永远输给 inbox 的 `0x00FB2006`。
   同机 `oem25.inf`（Qualcomm）是 `0x00ff0001`、**无** bit31 ⇒ bit31 是逐包校验，不是 TESTSIGNING 全局影响。
2. **`surfaceduo2_dx.cat` 只覆盖 4 个文件**（`qcdxkmbase8350.bin` 等），
   `qcdxkm8350.sys` 和 29 个 DLL/UMD 的 SHA1+SHA256 **都不在目录里** ⇒ 包内容与目录不匹配 = 被当作篡改
   ⇒ 这才是 rank 掉 0x80000000 的原因。
3. DriverStore 包目录原本缺 INF 列出的 `qcdxkmbase8350_75.bin`、`qcdxkmext8350_AND.bin`（AJ 已补）。
4. 机器上有过 **3 个 GPU 实例**：`ACPI\QCOM1A36\1`（旧 SSDT_GPU 幽灵，Service=QCDX）、
   `...SUBSYS_AND08350...\0`（真设备，Service=odinKmdod）、`...SUBSYS_MTP08350...\0`（ConfigFlags=0x20，Code 31 那个）。
5. `DxgKrnl-Admin` id=549 反复：`Status=0xC0000017 STATUS_NO_MEMORY, FailureReason=1`，
   最后一条 `Status=0xC0000023 STATUS_BUFFER_TOO_SMALL, FailureReason=3`；
   `DxgKrnl-Operational` **0 条**。
6. `woagpu` 服务：`ImagePath` 用内核写法 `\SystemRoot\...` 用户态解析不了；改 `cmd.exe /c`、`powershell -File`
   都只得到 7034（意外终止），`C:\Windows\Temp\woagpu_state.txt` 始终不生成
   ⇒ **Windows 侧远程执行通道没打通**（此路放弃）。

### AN 蓝屏的原因：**未定**（一条推断已被自己推翻）

原先的推断：AN 删了 `Enum\ACPI\QCOM1A36`（qcdx 绑定的幽灵实例）和 `MTP08350` 幽灵，
但没删显示类键 `{4d36e968}\0000`，类键成了孤儿引用，开机 PnP 重扫时崩掉。

**这条推断的证据不成立**：我原以为崩溃后 hive 里会多出 `ServiceOld=qcdxkm8350`，
但实际上 **`backup/SYSTEM.good2`（稳定基线）里就已经有 `ServiceOld=qcdxkm8350`**，
三份 hive（good2 / AN 前 / AN 崩溃后）该键完全一致：

```
AND08350\0   Service=odinKmdod   ServiceOld=qcdxkm8350   ConfigFlags=0   Driver={4d36e968}\0002
显示类键 0000=Surface Duo 2 Adreno(TM) 660 GPU (oem42.inf, FeatureScore=0xd1)
        0001=Microsoft Basic Display Adapter (display.inf, 0xfb)
        0002=Odin Display Only Adapter (KMDOD) (oem42.inf, 0xd1)
```

⇒ 崩溃后 hive 与 good2 的差别**只有**「两个幽灵 Enum 键被删掉」这一处，
所以「删枚举键触发了开机 PnP 重扫」仍是**唯一 plausible 的差异**，但没有直接证据（无 dump、无事件）。

另外一个此前没重视的线索：`System.evtx` 里 C: 卷反复报 **Ntfs id=55 索引损坏**
（`:I30:INDEX_ALLOCATION`，多个目录/文件，含 `\Windows\System32\SleepStudy`、
`\ProgramData\Microsoft\Windows\WER\ReportQueue`）。这类损坏在本机上长期存在，
不能排除它参与偶发蓝屏；后续应安排一次真正的 `chkdsk C: /f`。

**教训（写进纪律）：以后不再删 Enum 实例/类键；要换绑定就改实例的 `Service`/`Driver` 值。**

---

## Round AO（2026-12-11 02:12–02:20）——蓝屏没留 dump；`UEFIDisplayInfo` 确认不存在

### 取证结果（真机文件）

- `C:\Windows\Minidump` 最新仍是 `040224-9875-01.dmp`（旧），`MEMORY.DMP` 更旧
  ⇒ 这次蓝屏**没写 dump**（崩得太早/pagfile 未就绪），System.evtx 也没有本次启动的任何事件
  （日志最后一条停在 2026-11-29 00:12，本次启动是 2026-11-30 05:4x）。
- `C:\Windows\LiveKernelReports\WATCHDOG\` 共 11 个 live dump，全部解析完成（新工具 `out/dmp.py`）：
  ```
  0x193 VIDEO_DXGKRNL_LIVEDUMP, P1=0x801 (全部)
  P2 = 0xC00000BB (STATUS_NOT_SUPPORTED)  ← 未加载 qcdxkm8350 的会话
      0xC0000182 (STATUS_DEVICE_CONFIGURATION_ERROR) ← 加载了 qcdxkm8350 的会话
  栈: watchdog.sys+0x17fdc ← qcdxkm8350.sys+0x319710 ← watchdog.sys+0x17ddc
      ← dxgkrnl.sys+0x287d94 / +0x20fad0 / +0x1ef870
  ```
  `qcdx+0x319710` 落在 `0x140319690`（RemoveDevice/StopDevice，176 B）内部
  ⇒ **挂住的是「移除/停止」路径**，不是 StartDevice 本身；0x182 是之前那次启动失败的残留状态。

### 新结论（代码，非推断）

1. **`0xC0000182` 不是 qcdx 构造的**。全代码扫 `movz/movk` 立即数 0x182 共 34 处，
   逐一看过：全部是**日志行号**（`mov w0,#0x182; bl <logger 0x1400107b8>`），
   `.rdata` 里那 1 处也是同一用途 ⇒ 状态码是从 **callee 原样传出**的
   （候选：`DXGKRNL_INTERFACE` 回调、`qcpep8350.sys`、`acpiex`）。
   （同时修正之前的一句记录：「驱动里只有 1 处 0x182」是对的，但含义是日志号。）
2. **驱动确实依赖 UEFI 运行时变量 `UEFIDisplayInfo`**（`0x1400dc440`）：
   ```
   RtlInitUnicodeString(L"UEFIDisplayInfo")
   ExGetFirmwareEnvironmentVariable(name, guid, buf=120B, &size, 0)
   VendorGuid = 9042a9de-23dc-4a38-96fb-7aded080516a   ← 就是 EFI GOP 的 GUID
   成功(要求 size==0x78)后取字段：+0x10 / +0x28 / +0x30(亮度,clamp 1..100) / +0x38 / +0x4c
   所有失败分支只打日志然后 return 0（不直接致命）
   ```
3. **这个变量在我们平台上不存在**：把 `uefivarstore`（`/dev/block/sde60`，512 KB）整块拉下来搜，
   UTF-16 名 `UEFIDisplayInfo` **0 命中**；变量表里只有 ConIn/ConOut/SetupMode/SecureBoot/
   VarTableInit/RunCycles/VolatileTables/HwErrRec/RTCInfo/MemoryOverwriteRequestControl 等。
   （GOP GUID 只出现在变量描述表里，不是同名变量。）
   ⇒ 我们的 UEFI（Mu-Silicium 系）**没有 DuoWOA 那套写 `UEFIDisplayInfo` 的显示 DXE**。

### 本轮动作
- 恢复 `backup/SYSTEM.good2-2026-12-11.hive`（KMDOD + 亮度可用），并只额外开
  `CrashDumpEnabled=3` / `AutoReboot=1`，02:18:39 启动。

### 下一步（按信息量排序）
1. **给平台补 `UEFIDisplayInfo`**：最干净的做法不是手改 varstore，而是做一个极小 UEFI 应用
   （`SetVariable` + 链式加载 `bootmgfw.efi`）放进 ESP，替换 `\EFI\Boot\bootaa64.efi`。
   需要先反推 120 B 布局（已知 +0x30=亮度）与 MIX 4 面板参数（DSDT `RESI` 里 1080x2400 24bpp）。
2. **定位 `0xC0000182` 的发出者**：在 StartDevice 各失败分支注入唯一状态码，
   靠 0x193 live dump 的 P2 读回（这是目前唯一可用的反馈通道），逐个二分。
3. 若两件事都做完仍失败，则问题在 GMU/PIL 固件装载与 GPU 显存预留（DuoWOA UEFI 做的事），
   需要移植对应 DXE，而不是继续改驱动。

---

## Round AP–AR（2026-12-11 02:20–02:35）——「证书修好了」但 PnP 仍不选包；RunOnce 是蓝屏地雷

### AP（02:20–02:28，1 次开机）

| 动作 | 结果 |
|---|---|
| 装 `Windows OEM Root 2017 (TEST ONLY)` 到 Root / TrustedPublisher / AuthRoot | 成功（`certs/win-oem-root-2017-testonly.cer`，SHA1 `24994193…`） |
| 把 v2611.73 包 50 个文件全部铺进 `DriverStore\FileRepository\surfaceduo2_dx.inf_arm64_0e3a23bb9db59a5a` | 成功 |
| GPU devnode `ConfigFlags=1`（强制重装） | 开机后 GPU = **Code 22**；用户点「启用」→ **Code 45（幽灵）**；实际仍是 KMDOD |

结论（真机取证）：`setupapi.dev.log` 最近一段仍是 2026-11-29 08:10（旧会话）⇒ **本次启动没有产生新的 install 段**，
`ConfigFlags=1` 没有触发重装（或被跳过）。证书信任是否生效**至今未被验证**。

### AQ（02:28–02:31，1 次开机）

桌面放 `C:\woa-gpu.cmd`（自提升 + `pnputil /add-driver /install`）+ RunOnce，开机即**蓝屏**。

- `C:\woa-diag.txt` 只有 **109 B**，断在 `=== Get-PnpDevice -Class Display ===`
  ⇒ 脚本死在枚举 Display 类设备那一刻，`pnputil` **根本没跑到**。
- 无新 minidump、无新 `MEMORY.DMP`、`System.evtx` 无本次启动记录（崩得比日志落盘早）。

### AR（02:31–02:35，恢复 + 拆雷）

取证时发现的关键事实（真机 hive）：

1. **`RunOnce\WoAGpu` 还在**（RunOnce 跑完才会被删，蓝屏发生在跑的过程中）
   ⇒ 下轮开机会**再跑一次** `pnputil` ⇒ 再触发一次同样的崩溃。必须先拆。
2. **`good2` 里 devnode 本来就是 `Service=QCDX` / `Driver=\0000` / `ConfigFlags=0`**
   ⇒ 这个绑定不是 AP 引入的；AP 的 `ConfigFlags=1` 已在崩溃前被 PnP 复位为 0。
3. **桌面是 `ROOT\BasicDisplay\0000`（`basicdisplay.inf`，MSBDD）在驱动**，不是我们的 KMDOD
   ⇒ 显卡实验**不会弄丢桌面**，这是本机最重要的安全裕度（此前一直误以为桌面靠 KMDOD）。

处置：

| 动作 | 结果 |
|---|---|
| `SYSTEM` 恢复为 `backup/SYSTEM.good2-2026-12-11.hive` | 已推回 |
| 清空 `SOFTWARE\...\RunOnce`（见下「新工具」） | 已确认 0 值 |
| 删 `C:\woa-gpu.cmd`、`C:\woa-diag.cmd`、`C:\woa-diag.txt`、桌面副本 | 已删 |
| `sync` → `umount` → `fsck.ntfs -n` | 干净（`$MFT`/`$MFTMirr`/备用引导扇区全部 OK） |
| 启动 | 02:33:15 |

### 新工具 / 新知识

- **`hiveset del` 不删值，只把值清成 `hex(0)`**；libhivex **没有** value-delete API。
  正确做法：`hivex_node_set_values(h, node, 0, NULL, 0)` 把整个节点的值列表置空。
  已落盘 `tools/clrvals.c`（编译需 `-I/opt/homebrew/include -L…/hivex/1.3.26/lib -lhivex`，
  打开 hive 必须带 `Hivex_Open_Write`，否则 `set_values` 报 `Read-only file system`）。
- `Microsoft-Windows-DxgKrnl/Diagnostic`、`/Power`、`/Contention`、`/Performance`、`DxgKrnl-SysMm/Debug`
  在本机**全部 `Enabled=0`**（`SOFTWARE\Microsoft\Windows\CurrentVersion\WINEVT\Channels\…`）。
  其中 `Diagnostic` 是 dxgkrnl 的 verbose miniport 日志 → 打开后能落成可读 EVTX。
- `Enum\ACPI\` 下现在只剩 `QCOM1A36\1` 一个 GPU 实例；`VEN_QCOM&DEV_1A36&SUBSYS_*` 已不存在（AN 清理的后果）。

### 下一步（Round AS，已备好脚本）

`out/roundAS.sh`：只做一件事 —— 打开 `DxgKrnl/Diagnostic` + `/Power` 两个通道（`Enabled=1`），
绑定保持 `Service=QCDX`。下一次启动后 TWRP 里拉
`Windows\System32\winevt\Logs\Microsoft-Windows-DxgKrnl-Diagnostic.evtx`，
用 `out/evtxdump.py` 读出 miniport 初始化的逐步状态 —— 这是第一次能拿到**失败前最后一步**的可读证据。

---

## Round AS（2026-12-11 02:36–02:41）——ETW 诊断通道这条路走不通；因果链闭合；发现「另一套 INF」

### AS-1：打开 DxgKrnl 诊断通道（1 次开机）

把 `SOFTWARE\...\WINEVT\Channels\` 下 `Microsoft-Windows-DxgKrnl/{Diagnostic,Power,Performance,Contention}`
全部 `Enabled=1`（各限 64 MB），绑定保持 `Service=QCDX`。备份：`backup/SOFTWARE.pre-roundAS-20261211-023644.hive`。

**结果：卡在开机转圈。**

取证（真机）：

- `Windows\System32\winevt\Logs\` **没有生成任何** `Microsoft-Windows-DxgKrnl-*.evtx`；
- `System.evtx` 时间戳仍是旧的（2024-04-01 17:32），**本次启动一条事件都没写**；
- `LiveKernelReports\WATCHDOG\` 无新 dump。

⇒ 卡死发生在**事件日志服务起来之前**，追踪一条都没落地。
把 SOFTWARE 恢复到备份、重开 ⇒ 桌面正常。

**结论：ETW 详细追踪在本机不可用（会导致启动挂死），此路作废，不要再试。**

### AS-2：因果链闭合（真机 live dump + 现象）

```
枚举 Display（设备管理器 / Get-PnpDevice / PnP 重平衡）
  → PnP 尝试启动 ACPI\QCOM1A36\1（Service=QCDX）
  → qcdx AddDevice 返回 0xC0000182
  → dxgkrnl 拆适配器（RemoveDevice/StopDevice）
  → qcdx 的 StopDevice 路径挂死（live dump 栈：qcdx+0x319710）
  → watchdog 0x193 → 蓝屏
```

这解释了全部历史现象：为什么「开设备管理器就蓝」「装驱动瞬间正常随即蓝」「开机一两分钟蓝」（PnP 后台重扫）。
⇒ **修好 AddDevice 的失败，蓝屏会一起消失**；在那之前，`Service=QCDX` 就是一颗地雷。

### AS-3：新事实（代码/文件，非推断）

1. `qcdxkm8350.sys` **没有导入 `dxgkrnl`，也没有 `DxgkInitialize` 字符串**；
   导入表只有 `ntoskrnl / HAL / ksecdd / WDFLDR`，且导入 `WdfVersionBind*` ⇒ **它是 KMDF 驱动**。
   它同时导入 `PoFxRegisterComponentPerfStates` / `PoFxIssueComponentPerfStateChange`（电源组件性能状态）、
   `ExGetFirmwareEnvironmentVariable`、`ZwLoadDriver`/`ZwUnloadDriver`、`MmAddPhysicalMemory`、`KeBugCheckEx`。
   ⇒ 之前「已定位 StartDevice/StopDevice」的结论要打问号：**函数身份是靠调用模式猜的**，不是符号。
2. `qcdxkmbase8350*.bin` 不是 PE（头 `34 00 00 00 70 70 80 80`）⇒ 是配置 blob，不是代码。
   所以真正要逆向的就是那 3.2 MB 的 `.sys`，没有别的代码可看。
3. 驱动里有 ACPI 名字 `GPU0.AVS%u` / `GPU0.AVS0 Interface`（AVS = 自适应电压），
   以及 `nDecMaxFPS from ACPI` ⇒ 它确实向 ACPI 要平台数据。
4. **包里还有第二套 INF**：`components/QC8350/Drivers/Graphics/DXKM/qcdx8350.inf`
   （Qualcomm 原生，`CatalogFile=qcdx8350.cat`，1.1 MB；`[Manufacturer]` 第一行就是
   `%QC_Device% = QCDX_Inst_Base, ACPI\VEN_QCOM&DEV_1A36`）。
   我们一直装的是 Surface 的 `SurfaceDuo2_dx.inf`（`surfaceduo2_dx.cat`，只 25 项、不含 `.sys` 哈希）。
   两个 cat 都由同一张社区证书签（`CN=Windows On Andromeda KMCI Codesigning`，
   issuer `Windows On Andromeda Production PCA 2023`），**都不是微软签**。
5. 包里有 `KMDOD/sampledisplay.inf` + `SampleDisplay.sys`（Surface 的 display-only 样例）——
   这是 WDDM 的正式 KMDOD 样例，可作为「证明本机 WDDM 栈本身没问题」的对照。

### AS-4：还没做过的那件事 —— **一次正规的 `pnputil` 安装**

至今所有「绑定」都是我在注册表里手工拼的（`Service`/`Driver`/class key 的值）。
INF 的 `AddReg` 会写一整套值（`InstalledDisplayDrivers`、`UserModeDriverName*`、
`GpuStatisticsDriverName*`、`ContentProtectionDriverName`、`AcpiBaseFile/ExtFile`、`EvtLogMask`…），
手工拼的版本**未必自洽**，而 AddDevice 很可能就在校验这些。

⇒ 下一轮唯一值得做的实验：**用 Qualcomm 原生 `qcdx8350.inf` + `qcdx8350.cat` 走一次真正的
`pnputil /add-driver … /install`**，让 PnP 自己把值写全，再看 410 事件的 rank 和 Code。

前置：把 `Windows On Andromeda Production PCA 2023` 根证书装进 Root（否则 cat 仍不被信任）。

### 状态

- 设备：**Windows 桌面正常、亮度可调**，GPU = `ACPI\QCOM1A36\1` **Code 31**，显示由 `ROOT\BasicDisplay`（MSBDD）驱动。
- 通道配置已还原；`SYSTEM` = `good2`。
- 本轮教训（写进纪律）：**不要在这台机器上开 dxgkrnl 详细 ETW 通道**（启动必挂，且写不出日志）。

---

## Round AT–AX（2026-12-11 02:42–02:57）——正规安装打通了，但**发现三台"GPU"设备里一直绑错**

### 关键发现 1：本机有三个 Display 类 devnode（真机 `reg query`）

| 实例 | HardwareID | Service | 状态 |
|---|---|---|---|
| `...VEN_QCOM&DEV_1A36&SUBSYS_AND08350&REV_000F\0` | 带 `REV_000F`，**有完整 `_CRS`** | 原 `odinKmdod`（KMDOD） | 正常 ← 真设备 |
| `ACPI\QCOM1A36\1` | 只有 `ACPI\VEN_QCOM&DEV_1A36&SUBSYS_AND08350` + `ACPI\QCOM1A36` | `QCDX` | Code 31 ← **幽灵**（早前 SSDT 实验留下的第二个 ACPI 节点） |
| `...SUBSYS_MTP08350&REV_000F\0` | Duo 2 子系统 ID | 无 | 幽灵 |

⇒ **Round O–AS 全部实验都是在给幽灵 `QCOM1A36\1` 装 qcdx**。这是整个上半场的定位错误。

### 关键发现 2：正规 `pnputil` 安装是通的

```
pnputil /add-driver qcdx8350.inf /install            → oem36.inf，rc=0
pnputil /add-driver SurfaceDuo2_dxext_and8350.inf    → oem45.inf，rc=0
```

```
display.inf (MSBDA)   Rank 00FB2006   Signer Score Inbox (0D000003)      Selected
oem36.inf (qcdx8350)  Rank 80D12001   Signer Score Unsigned (80000000)   Outranked
oem45.inf (ext)       Rank 80FF0001   Signer Score Unsigned (80000000)   Outranked
```

⇒ 只差 Signer Score。若签名被信任 → `00D12001`，`0xD1 < 0xFB` ⇒ qcdx 反而赢。

### 关键发现 3：我之前的证书注入从来没生效过

- `hiveset set-bin` 写 `SystemCertificates\Root\Certificates\<sha1>\Blob` **Windows 读不到**：
  `certutil -store Root <sha1>` → `0x80090011 NTE_NOT_FOUND`。
- 改用 `certutil -addstore -f Root` 后立刻可见。
- 但即使进库，signer score 仍是 `Unsigned`：cat 的链是
  `KMCI Codesigning ← Production PCA 2023 ← Windows On Andromeda CA ← Windows On Andromeda Root`，
  根证书不在包里；中间 CA 放进 Root 被标"非根证书"，不算信任锚。
  ⇒ 要签名通过必须拿到 `Windows On Andromeda Root`。

### 关键发现 4：幽灵/资源假设排除

Round AX 把真设备改绑 `QCDX`、两个幽灵 `CSConfigFlags=1` 禁用 →
**桌面正常，仍 Code 31** ⇒ `0xC0000182` 不是"绑到了没有资源的幽灵"。

### 关键发现 5：缺伴生驱动不是原因

`EnableOEMDriverDependency` / `EnableBridgeDriverDependency` 读自 `qcdxkmbase8350.bin`，
实测两者**都是 0** ⇒ 不依赖 oem/bridge driver。

### 关键发现 6：`qcdxkm8350.sys` 是 KMDF 驱动

- 导入表只有 `ntoskrnl / HAL / ksecdd / WDFLDR`，含 `WdfVersionBind*`；**没有** `dxgkrnl`、**没有** `DxgkInitialize` 字符串。
- 入口 `0x140155950`：`bl 0x1403d9000`（INIT 段 KMDF loader thunk）→ `bl 0x140155988`（真 `DriverEntry`，2 个参数）。
⇒ 之前"已定位 DdiStartDevice/DdiRemoveDevice"的结论必须降级为未证实。

### 当前状态

- 真设备目前 `Service=QCDX`（Code 31），两个幽灵已禁用；桌面由 `ROOT\BasicDisplay`（MSBDD）兜底。
- 待恢复：真设备 → `Service=odinKmdod` / `Driver={4d36e968}\0002`。

### 下一步

1. 恢复 `odinKmdod` 绑定收尾。
2. 若继续 3D：唯一没排除的是 **AddDevice 里返回 `0xC0000182` 的那个 callee**。
   定位 `DriverEntry` → `DxgkInitialize` → `DRIVER_INITIALIZATION_DATA` → `AddDevice`，
   把 callee 返回值替换成唯一标记码，用 0x193 live dump 的 P2 读回。

---

## Round AY–BA（2026-12-11 02:58–03:13）——配置层全部排除；拿到真实 stop code；发现转储与事件日志都坏了

### AY：`DisableVideo`

驱动字符串里有 `HKLM\SOFTWARE\QCOM\Drivers\DxShared`（UTF-16），实测注册表：

```
HKLM\SOFTWARE\QCOM\Drivers\DxShared\VIDEO\DisableVideo = 1   ← 早期 clean-config 实验留下的
```

设为 0 后开机：**仍 Code 31**（真设备，`Service=QCDX`）⇒ 排除。

### AZ：Driver Verifier（第一次拿到真实 stop code）

离线写法（不需要进 Windows）：

```
HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Memory Management
  VerifyDrivers     = "qcdxkm8350.sys"
  VerifyDriverLevel = 0x2AF   ; special pool|force irql|pool tracking|io verify|deadlock|security|DDI
```

开机后稳定几分钟内蓝屏。**用户拍照取证（真机屏幕）**：

```
Stop code: PAGE_FAULT IN NONPAGED AREA     (0x50)
```

⇒ Verifier 的 **Special Pool** 把分配块贴到页尾后，`qcdxkm8350.sys` 越界访问了分配块外的页。
驱动导入了 `__C_specific_handler`（有 try/except），平时这类访问会被异常处理吃掉、转成返回码；
Verifier 让它变成硬缺页。

**结论：驱动在初始化路径上会访问非法内存。** 这与 `0xC0000182` 的"配置错误"互为表里 ——
它读的平台数据结构在这台机器上不存在/形状不同，于是读到了垃圾指针。

### AZ-2：本机的崩溃转储管道一直是坏的

`ControlSet001\Control\CrashControl` 原本**只有** `CrashDumpEnabled`，缺：

| 值 | 应有 | 实测 |
|---|---|---|
| `DumpFilters` | `dumpfve.sys` | **缺失** |
| `MinidumpDir` | `%SystemRoot%\Minidump` | **缺失** |
| `DumpFile` | `%SystemRoot%\MEMORY.DMP` | **缺失** |

补上并设 `CrashDumpEnabled=2` 后**仍然没有新 dump** ⇒ 这些蓝屏要么发生在转储栈就绪之前，
要么根本不是 bugcheck（SoC 硬复位，屏幕上只是残留画面）。`MEMORY.DMP` 仍是镜像制作期
（2024-04-01 08:46，396 MB），说明机制在 QEMU 阶段是好的。
**⇒ 以后不能用 dump 做反馈通道，只能靠 0x193 live dump 的 P2 和屏幕拍照。**

### AZ-3：事件日志从镜像制作起就没再写入过

`System.evtx` 最后一条是 **2024-04-01 17:45**，今晚十几次启动**一条都没有**。
原因在 `Ntfs id=55` 事件里写得很清楚：`\Windows\ServiceState\EventLog\Data`、
`\Windows\security\EDP\Logs`、`\ProgramData\Microsoft\Diagnosis\Temp` 等多处
`:$I30:$INDEX_ALLOCATION` 索引损坏。
⇒ **需要一次真正的 `chkdsk C: /f`**，否则事件日志、WER、部分服务都会持续异常。

### BA：收尾（已执行）

| 动作 | 结果 |
|---|---|
| 关 Verifier（`VerifyDrivers=hex(0)`、`VerifyDriverLevel=hex(0)`） | 已确认 |
| 真设备恢复 `Service=odinKmdod` / `Driver={4d36e968}\0002` / `CSConfigFlags=0` | 已确认 |
| 两个幽灵保持 `CSConfigFlags=1` | 保持 |
| `sync` → `umount` → `fsck.ntfs -n` | 干净 |

### 今晚总账（一句话）

配置层已穷尽：签名/排名、幽灵设备/资源、伴生驱动、`DisableVideo`、`UEFIDisplayInfo`、
`AcpiBaseFile` 三变体、文件目录 —— **全部排除**。
剩下的唯一事实是：**`qcdxkm8350.sys` 在这台机器上初始化时读到非法内存并返回
`STATUS_DEVICE_CONFIGURATION_ERROR`**，它要的平台数据（Duo 2 的显示 DXE 变量 + odin 侧
PEP/时钟 BSP）不存在，这不是任何注册表开关能补的。

---

## Round BB–BC（2026-12-11 03:16 起）—— 交接自主化 + 三个真结论

用户把整机交给我、要求「自己跑、别再问、顺便修声音和蓝牙」，并从本轮起不再做屏幕确认。
所以这一轮的第一件事不是改驱动，而是**把环路做成不需要人**。

### 1. 自动化环路（已跑通两轮）

```
TWRP(adb) --push hive/probe--> fastboot boot <uefi.img> --> Windows 自动登录
   --> 启动文件夹里的 woaprobe.cmd 跑 probe.ps1（写 C:\Users\Public\woa-diag\probe.txt）
   --> shutdown /r --> ABL 落回 boot_a = TWRP --> 主机 pull probe.txt
```

- 时间：一轮 **≈150 s**（实测「BACK IN TWRP after 151s」）。
- 看门狗：probe 启动时先 `Start-Process cmd /c ping 240 & shutdown /r /t 5 /f`，
  探针自身卡死也会被重启回 TWRP。
- 踩坑（已修）：第一版用 `RunOnce`，**执行后被系统自动删除**，第二轮就没有探针了，
  机器停在桌面、USB 不枚举 ⇒ 卡死，需人工断电。**改为「启动」文件夹 + 跑完自删**。

### 2. Wi-Fi 不是坏了（真机日志，决定性）

```
PCI\VEN_17CB&DEV_1103&SUBSYS_010817CB&REV_01\4&2B53B255&0&0000
  Status=OK   DEVPKEY_Device_ProblemCode=0   Service=qcwlan   Driver=oem40.inf
  Get-NetAdapter: "WLAN / WLAN 3 / WLAN 4" 均为 Disconnected
  WlanLogger 事件: "set new country=CN, environment flag=0x20"   ← 射频已起来
```

- 驱动、PCIe、射频、国家码全部正常。
- `C:\ProgramData\Microsoft\Wlansvc` **目录不存在** ⇒ 这台机器**从未保存过任何 Wi-Fi 配置**，
  所以「没有 Wi-Fi」= 没有 profile，不是故障。
- 恢复办法：写一个 WLAN profile（需要一次 SSID/密码）。`netsh wlan show networks`
  因**位置权限**被拒（系统提示 ms-settings:privacy-location），下一轮把
  `CapabilityAccessManager\ConsentStore\location` 置 Allow 后可扫描。

### 3. 蓝牙：根因找到，且不靠猜

`DSDT.dsl`（就是固件里那张 96824 B 的表）本来就有完整节点：

```
Device (BTH0) { _HID "QCOM1A6B"; Alias(\_SB.PSUB,_SUB) → MTP08350;
                _DEP {PEP0, PMIC, UR21}; _PRW; _S4W=2; _S0W=2;
                _CRS = SerialBus(\_SB.UR21) + GPIO Int(\_SB.GIO0);
                _STA { Return (Zero) } }        ← 关键：返回 0
```

两处不满足，任何注册表都补不了：

1. `_STA = 0` ⇒ 不枚举（所以 Enum\ACPI 里没有 1A6B）。
2. `_SUB` 继承 `PSUB = "MTP08350"`，而 Duo 2 的蓝牙 INF 只匹配
   `ACPI\VEN_QCOM&DEV_1A6B&SUBSYS_AND08350`（`SurfaceDuo2_btfmuart_hsp8350.inf`）。

**做法（不改 DSDT，避免 iasl 回编风险）**：新增 `SSDT_BT.asl`，在 `\_SB` 下发布
`BTH1`（`_HID QCOM1A6B`、`_UID 1`、`_SUB "AND08350"`、同一份 `_CRS` 原始字节、
`_PRW/_S0W/_S4W`、`_STA 0x0F`），编译成 214 B 的 `SSDT_BT.aml` 并加进
`Silicium-ACPI/Platforms/Xiaomi/odin/AcpiTables.inf`。

- 已验证编译进固件：`SSDT 0xd6 QCOM / BTHP`，同 FV 里 DSDT 仍是 `0x17a38` 未变。
- iasl 回编 DSDT **不可行**（201 错误）：`_DEP` 引用了其它 SSDT 的 `\_SB.GLNK/IPC0/ARPC`，
  回编需要 `External` 声明 —— 所以 SSDT 增补是唯一低风险路径。
- 副产物：`iasl` 编译我们自己的 SSDT 是完全可复现的（SSDT_GPU 回编 297 B 逐字节相同）。

### 4. 事件日志恢复可用（诊断能力跃升）

之前认定「事件日志从镜像制作起就没再写」，本轮实测**新事件在写**：

```
2024/4/2 1:48:54  WlanLogger 1500  set new country=CN
2024/4/2 1:49:17  SCM 7031  XtaCache 服务意外终止
2024/4/2 1:48:56  Ntfs 55    \ProgramData\...\WER\ReportQueue\AppCrash_... :$I30:$INDEX_ALLOCATION 损坏
```

⇒ 上一轮「日志死」的结论作废（当时是坏在特定目录的索引上，系统日志本身还能写）。
NTFS 仍有局部索引损坏（WER 队列、`System Volume Information`），需要一次 `chkdsk C: /f`，
但不是当前瓶颈。

### 5. GPU：新证据（离线，来自真机 live dump）

`WATCHDOG-20240402-0142.dmp`（`0x193 VIDEO_DXGKRNL_LIVEDUMP`）：
`P2 = 0xC0000182`，调用栈里有 `qcdxkm8350.sys+0x319710` 与
`dxgkrnl.sys+0x287d94/+0x20fad0/+0x1ef870`。
即 **dxgkrnl 确实进到了 miniport 启动路径**，失败状态由 `0x193` 记录 —— 
这与「AddDevice 里直接返回配置错误」一致。
`0x140319710` 处本身是 `mov w0,#0; ret`（成功返回的尾声），不是出错点；
qcdx 里 `mov w0,#0x182` 的命中全是**日志码**（`bl 0x1400107b8` 前），不是 NTSTATUS，
所以「找到返回 0xC0000182 的那条指令」仍未完成 —— 需要真 dump（不是 live dump）。

### 6. 音频：卡在枚举，先记录事实

- `ADSP`（`QCOM1A1B`，`_STA=0x0F`，有 `_CRS`）**没有被 Windows 枚举**。
- 同族缺失：`NSP0(1AB0)`、`TFTP(1ADC)`、`PDSR(1ADF)`；邻居 `1AD0/1AD3/1AD6/1AD7/1ADE` 都在。
- `ADSP._DEP = {PEP0, PILC, GLNK, IPC0, RPEN, SSDD, ARPC, TFTP, PDSR}`，
  其中 TFTP/PDSR 自己也不在 Enum 里 ⇒ 依赖链断在这里。
- `qcaudminiport_Base8350.inf` 是**非 PnP 的 WDM 音频 miniport**
  （`HKR,,Driver,,qcaudminiport8350.sys`、`wave/midi/mixer`），安装需要管理员，
  且依赖 ADSP 的 QMI/GLINK 通道 ⇒ 音频必须先把 ADSP 弄出来。

### 下一步（按已定顺序）

1. 等设备回到 TWRP → `out/roundBD.sh`：装启动文件夹探针 + 恢复 odinKmdod + boot `DEBUG.img`（带 SSDT_BT）
   → 看 `ACPI\VEN_QCOM&DEV_1A6B&SUBSYS_AND08350` 是否枚举、BT INF 是否自动匹配。
2. 打开位置权限后再探 Wi-Fi 扫描（验证射频可见性），拿到 SSID 后写 profile。
3. 音频：先解 ADSP/TFTP/PDSR 的枚举（怀疑 `_DEP` 链 + 无 `_CRS` 设备的处理）。
4. GPU：争取拿到真 dump（kernel dump）而不是 live dump。

---

## Round BD–BE（2026-12-11 03:28–03:40）：真 dump 找到了 / fastboot 兜底

### 1. round BD 失败但暴露了重要事实

03:28:48 用 `out/uefi-odin-woa-DEBUG.img`（含 SSDT_BT）开机，等 6 分钟**始终没回 TWRP**。

- `adb devices` 空、`fastboot devices` → `ODIN_SERIAL_PLACEHOLDER fastboot`
  ⇒ ABL 落到了 **fastboot**，而不是 recovery。旧脚本只认 `recovery`，所以整轮"看不见设备"。
- `C:\Users\Public\woa-diag\probe.txt` 时间戳仍是旧的、`Startup\woaprobe.cmd` **还在**
  ⇒ 这一轮**探针一次都没跑**（Windows 没到登录/或根本没起来）。
- 推下去的 `SYSTEM` hive 与本机备份 **md5 完全相同**
  ⇒ Windows 没有回写注册表 ⇒ 这轮 Windows 基本没进系统。
- 结论：**DEBUG 版固件不可用**（Mu-Silicium DEBUG 会走串口调试输出，无串口时极易卡住），
  以后一律用 RELEASE。

### 2. 新增自动化：fastboot 兜底

- `out/waitboot.sh <timeout> <label> [grace]`：轮询 adb，**同时**检测 `fastboot devices`；
  连续 2 次（且已过 grace=30 s）看到 fastboot → `fastboot reboot recovery` 拉回 TWRP。
  grace 是用来避开 `fastboot boot` 后那 1–2 秒仍在 fastboot 的假信号（第一版就被它坑了：
  在 0 s 就判定 fastboot 并 `reboot recovery`，把刚要启动的 UEFI 打断）。
- `out/finish.sh <round> [timeout]`：等待 → 挂载 → 拉 `probe.txt` → **自动拉 Minidump** → 报告。
- `out/roundBD.sh`、`out/cycle.sh` 的等待段全部改为调用上面两个脚本（不再只看 `recovery`）。

### 3. 关键发现：真 dump 一直都有！

`C:\Windows\Minidump\` 里有 **5 个真实 bugcheck 小转储**，另有 396 MB 的 `MEMORY.DMP`，
`pagefile.sys` 7.2 GB。之前"从未生成 dump"的判断 **作废**（当时看错了目录/时机）。

| 文件 | bugcheck | 参数 |
|---|---|---|
| 040124-12250-01 | `0x133` CLOCK_WATCHDOG_TIMEOUT | P1=0, P2=P3=0x500, P4=PRCB |
| 040124-12531-01 | `0x14E` PNP_DETECTED_FATAL_ERROR | P1=0x4014 |
| 040224-12390-01 | `0xCE` DRIVER_UNLOADED_WITHOUT_CANCELLING_PENDING_OPERATIONS | P1=0xfffff802336ec43c, P2=8 |
| **040224-9843-01** | **`0x50` PAGE_FAULT_IN_NONPAGED_AREA** | **P1=0xffff9f042e403000, P2=0(read), P3=0xfffff80028cd6d40, P4=0** |
| 040224-9875-01 | `0x14E` PNP_DETECTED_FATAL_ERROR | 全 0 |

`040224-9843-01` 里 **`qcdxkm8350.sys` 已加载**（base `0xfffff80256770000`，3960 KB），
`dxgkrnl.sys` 也在。

### 4. 0x50 的出错指令已定位（离线反汇编）

`P3 = 0xfffff80028cd6d40` 落在 `ntoskrnl.exe+0x626d40`，反汇编：

```
140626d40  ld1   {v0.8h}, [x5], #16      ; ← 出错指令（读 [x5]）
140626d44  uminv h1, v0.8h
140626d4c  cbnz  w2, #0x140626d40
140626d50  sub   x5, x5, #0x10
...
```

⇒ 是 NEON 版 **`strlen`/`wcslen`**（16 字节一读、找 0 结束符）。
`P1 = 0xffff9f042e403000` 是**页首对齐**的坏指针，P2=0 表示**读**。
即：某个驱动把一个野指针当字符串传给了 `strlen` 一类函数。

（这份 dump 的 "call stack" 落的是 `crashdmp.sys` 写转储的线程，
不是出错线程的栈 ⇒ 拿不到调用者。要拿调用者必须用**新一次崩溃 + 小转储的
Exception/Context** 来走栈，或者用 kernel dump。）

### 5. 其它 bugcheck 的含义

- `0xCE`：某驱动卸载时还有未取消的挂起 I/O（PnP 层面不干净，可能是我们反复热换
  hive/驱动绑定造成）。P1 指向的模块需在对应 dump 的模块表里换算。
- `0x14E PNP_DETECTED_FATAL_ERROR`（P1=0x4014）：PnP 管理器内部一致性被破坏 ——
  典型诱因是**离线手改 Enum/Class 键**后与实际设备状态不一致。
- `0x133 CLOCK_WATCHDOG_TIMEOUT`：某个 CPU 卡死 8 秒以上，ACPI/PEP 或时钟问题。

### 6. RELEASE 固件已重建并确认含 SSDT_BT

`./build-uefi.sh RELEASE` → `out/uefi-odin-woa-RELEASE.img`（1.78 MB，03:35，15 s）。
验证：`FVMAIN.Fv` 里 `strings` 出现 **`QCOM1A6B` ×2**（DSDT 的 BTH0 + 我们的 BTH1）
与 SSDT 表签名 **`QCOM  BTHP`** ⇒ `SSDT_BT.aml` 确实编进 RELEASE 镜像。

### 7. 探针升级（下一轮生效）

`out/probe.ps1` 新增段 `BUGCHECK EVIDENCE`：

- `Get-WinEvent -LogName System -MaxEvents 500` 过滤 **1001/41/6008/1003**
  → 直接给出 BugCheck 的**代码 + 4 个参数**（不用 dump 也能拿到 P1–P4）；
- `C:\Windows\MEMORY.DMP` 大小、`Minidump` 列表、`CrashControl` 全键、pagefile 大小。

### 8. round BE（03:35:57 起）被自己的 bug 打断

`out/cycle.sh` + 新 waitboot 的**旧版**（无 grace）在 `fastboot boot` 后 0 s 就判定
"fastboot 卡住"并发了 `fastboot reboot recovery`，把刚开始的 UEFI 启动打断。
之后 USB 上完全看不到设备（`ioreg` 无手机）——这在本机就是"Windows 正在跑"的特征
（Windows 里 USB 不枚举），所以按 Windows 已在跑处理，等探针/看门狗把它送回 TWRP。

## Round BF–BJ（2026-12-11 晚）— 找到「固件改动从未上机」的真因

### 1. 一句话结论（最重要）

`tools/odinctl.sh` 第 26 行无条件写死

```
UEFI="$ROOT/out/uefi-odin-woa-WIFI-VENUS57.img"
```

而 `cmd_win` 用的是这个 shell 变量。所有脚本都是 `UEFI="$IMG" ./tools/odinctl.sh win`
——**环境变量被脚本内部赋值直接覆盖**。结果：

> 从 **2026-12-09 22:06** 起，每一轮 `fastboot boot` 的都是那张旧的
> `WIFI-VENUS57.img`，`out/uefi-odin-woa-RELEASE.img` / `DEBUG` 一次都没上过机。

已修：`UEFI="${UEFI:-$ROOT/out/uefi-odin-woa-WIFI-VENUS57.img}"`。

### 2. 这条 bug 推翻了哪些旧结论（必须作废/重测）

| 旧结论 | 实际原因 |
|---|---|
| 「Windows 只收录 1 张 SSDT，我们的 SSDT_BT 被丢弃」 | VENUS57 是 12/9 的构建，那时**还没有 SSDT_BT**。SSDT 机制从未被证伪 |
| 「DSDT 的 `_STA` 补丁对 BTH0 无效」 | 补丁在 RELEASE 里，但 RELEASE 从未被 boot |
| 「BTH0 即使 `_STA=Ones` 也不枚举」 | 同上，从未实测 |
| round BD「DEBUG 镜像起不来 → DEBUG 不可用」 | 当轮跑的还是 VENUS57，失败来自 hive，不是 DEBUG |
| 探针所有 `ENUM\ACPI` / ACPI 表清单数据（AZ–BH） | 全部是 VENUS57 的 DSDT/SSDT，与当前源码树不对应 |

仍然成立的结论：`0x50` 蓝屏栈、`qcdx` 缺 `HardwareInformation.*`、
`display.inf(MSBDA)` Rank 压制 `qcdx`、Wi-Fi 只缺 profile、蓝牙 INF 匹配规则。

### 3. Round BF/BG/BH（跑的仍是 VENUS57）

- BF：探针 v3 对 Code 31 设备发 IRP 卡在核心态，4 小时才回；`shutdown /f` 也执行不了。
  → 探针 v4 改为**纯注册表**读法 + 150 s 看门狗 `/t 0`。
- BG：定位到 `qcdx` 在早期 StartAdapter 里 `strlen(野指针)`（`ntoskrnl+0x626d40` NEON strlen），
  QCDX 类键 `\0000` 缺 5 个 `HardwareInformation.*` → 生成 `/tmp/SYS.roundBG.hive`（未跑）。
- BH：推 59 个 BT 驱动文件到 `System32\drivers`，hive 预置 `QcBluetooth` service/class/10 个 Enum 键。
  结果：`BLUETOOTH CLASS` 空、`WLAN` 变成"系统上没有无线接口"、无新 dump。
  **这些都在 VENUS57 上测的，不能作为结论。**

### 4. Round BI — 两个标记实验（关键证据）

在 RELEASE 镜像里埋两个互不相关的标记：

1. `DSDT.aml` 头 OEM Table ID：`SDM8350 ` → `SDM835X `（1 字节 + 重算校验和）
2. `SSDT_BT.aml` 换成极简测试表：OEM `XIAOMI` / TableID `ODINTST`，内含 `Device(TST0){_HID,"ODIN0009"}`

本地验证：`FVMAIN.Fv` 里 `DSDT oti=SDM835X`、`SSDT oti=ODINTST`；
`FVMAIN_COMPACT.Fv` 用 LZMA 解出来同样含这两个标记（说明镜像本身没问题）。

上机结果（roundBI）：Windows 报

```
DSDT : QCOMM_ / SDM8350_      ← 旧值
SSDT : XIAOMI / ODINTS__      ← 旧值，且只有 1 张
```

两个独立标记**全部没生效** ⇒ 镜像没被启动 ⇒ 顺着查 `odinctl.sh`，找到第 1 节的 bug。

### 5. 顺带修正的静态分析方法

`Enum\ACPI` 里带 `_SUB` 的设备**不是**以 `QCOM1A6B` 命名，而是
`VEN_QCOM&DEV_1A6B&SUBSYS_MTP08350&REV_000F`。早前按 `QCOMxxxx` 前缀比对，
把 LLC/MMU0/MMU1 等误判为"不枚举"。修正后：DSDT 里 39 个 `QCOM*` 设备未枚举。
这 39 个**不是** `_DEP` 问题（18 个带 `_DEP` 的设备正常枚举）。
真实分布在 VENUS57 的 DSDT 上，需用新镜像重测。

### 6. 工具新增

`out/amlpatch.py dep <aml> <Device> <OldDep> <NewDep>`
—— 把设备 `_DEP` 包里的 `\_SB.XXXX` 换成另一个已启动设备（等长、只重算校验和）。
已在副本上验证：`dep TFTP IPC0 PEP0` → 1 处替换，长度/校验和均正确。
用途：如果新镜像上仍有一批设备因依赖未启动而不枚举，可用它逐个解链。

---

## Round BJ–BM 复盘 + Round BK2 突破（2026-12-11 23:0x–23:1x）

### 1. BJ/BK/BL/BM 为什么全失败

- BJ/BK/BL：45–50 s 就回 TWRP，探针没更新 —— **用户确认那不是 UEFI 没起来，而是蓝屏**
  （`PAGE_FAULT_IN_NONPAGED_AREA`, 0x50），蓝屏屏显 `collecting error info 0%` 卡住。
- 因此 `CrashDumpEnabled=3` 一点用没有：转储栈还没就绪，写盘又卡在 0%，**没有任何新 .dmp**，
  `Minidump` 里仍然只有 2024-04 的 5 个旧文件，`MEMORY.DMP` 未变。
- BM 卡死 6 min 的根因也是这个 0%：蓝屏没有自动重启。**不是**恢复菜单等人按键。
- 关键对照：BI（22:52）用同一份 hive（md5 `5a9c…`）+ 同一 `VENUS57` 镜像成功 121 s，
  紧接着的 BL 却蓝屏 ⇒ **与镜像、与 ACPI 补丁无关，是本机某个驱动/时序问题**。

### 2. 排查中排除的假设

| 假设 | 证据 | 结论 |
|---|---|---|
| `qcdxkm8350` 被 PnP 绑定后崩 | `Enum\…\0` 有 `ServiceOld=qcdxkm8350` | **排除**：`Services\qcdxkm8350` 键已不存在 |
| KMDOD 的 `ZwLoadDriver(QCDXTEST)` 试验装载 | `QCDX\Parameters` 里**没有** `VendorLoad` 值 ⇒ flag=0 | **排除**（本轮不触发） |
| hive 脏、需要回放 LOG | 各 hive 基块 `primary==secondary`（2780/2784/2783） | **排除** |
| `ControlSet001` 不是当前集 | `Select\Current=1 Default=1 LastKnownGood=1` | **排除**，改 001 有效 |
| 磁盘 `SYSTEM.LOG2` 损坏 | TWRP 删除报 `I/O error`，`-?????????` | 卷 fsck 通过、hive 干净 ⇒ 不影响引导，但**要清** |

引导期非微软内核驱动清单（`Start 0/1/2` + `Type=1`，共 90 项）里，**只有 `odinKmdod` 是我们自己写的**；
其余是 MS 自带 + 高通平台：`qcpep/qcppx/qcspmi/qcipcc/qcgpio/qcgpio_i/qcsyscache/QcTrEE/QcTrEE_i/qcsecapp/qcscm/QcSOCPartition/uiomap/storufs`。

### 3. Round BK2 — 决定性对照（成功）

唯一改动：`Services\odinKmdod` `Start=3 → 4`（禁用），`CrashDumpEnabled=3 → 0`（免得卡 0%）。

```
[roundBK2] adb=recovery after 132s (fastboot kicks: 0)
logs/roundBK2/probe.txt  338 行
```

同一镜像、同一 hive、同一 `fastboot boot` 流程，**只把 KMDOD 关掉就正常回来了**。

⇒ **蓝屏源 = `odinKmdod.sys`（我们自己移植的 KMDOD）**，不是 ACPI、不是高通平台驱动。

### 4. 顺带确认：固件改动终于真的上机了

roundBK2 的探针（同一镜像 `out/uefi-odin-woa-NOLOG.img`）：

```
DSDT : QCOMM_ / SDM8350_      ← 这个镜像用的是回退版 v56，符合预期
SSDT : XIAOMI / ODINTST_      ← 我们编进 FV 的测试 SSDT
```

`ODINTST` 是 roundBI 埋进 `SSDT_BT.aml` 的测试表（`Device(TST0){_HID,"ODIN0009"}`）。
它能出现在 Windows 的 `HKLM\HARDWARE\ACPI\SSDT` 里 ⇒ **`odinctl.sh` 硬编码 bug 修好后，
我们对 FV/ACPI 的改动第一次真正生效**。

注意：探针的 `(N oem ids)` 是按 OEM ID 去重后的目录数，不能据此判断"Windows 只收到 1 张 SSDT"；
要看 `HKLM\HARDWARE\ACPI\SSDT\<OEM>\<TableID>` 的子键个数。这条需要在下一轮补进探针。

### 5. KMDOD 里最可疑的三处（代码推断，待验证）

1. `odin_backlight.cxx` — `MmMapIoSpaceEx(DSI0)` 后对 DSI/MDP 寄存器做写；
   历史记录里"一次 DSI 读就能把 AXI/NoC 卡死"，`BlTest` 就是这堆试验的开关。
2. 亮度 worker（`BlTest==2`）在每次 Present 后发 DCS 51 命令，`BL_SetCount` 已累积到 21 次。
3. `odintrack.cxx` — 每次标记都 `ZwCreateFile(\SystemRoot\odinkmdod.log)` + `ZwFlushKey`，
   在 `AddDevice`（引导早期、文件系统栈刚起来）时机很敏感。

下一轮：保留 KMDOD，`BlTest=0`（不碰 DSI、不起 worker），验证"是不是背光/DSI 那条路"。

### 6. Round BK3 / BK4 — 背光不是唯一原因

| round | KMDOD | BlTest | 结果 |
|---|---|---|---|
| BK2 | Start=4（禁用） | 2 | **OK** 132 s，338 行 |
| BK3 | 启用 | 0（不碰 DSI） | **OK** 116 s，327 行 |
| BK4 | 启用 | 2（生产） | **OK** 121 s，327 行 |

⇒ 「BlTest=2 必然蓝屏」不成立。**蓝屏是间歇的**，与 BJ/BK/BL 那三次属于同一现象，
但 BK2–BK4 连跑三次都没复现。下一步改为**统计失败率**（同配置连跑 5 次），
并用 KMDOD 自带的黑盒（`C:\Windows\odinkmdod.log`，每次标记都 `FILE_WRITE_THROUGH` 落盘）
定位蓝屏发生的位置 —— 崩溃那一次的最后一条标记就是现场。

### 7. 黑盒已经能用了（BK4 完整时序）

```
BL_InitEnter → BL_MapOK → BL_CmdPa=0xFBA47000 → BL_InitOK → BL_WorkerArmed → StartOK
QAI_CapsOut=0x220 QAI_CapsMin=0x21F → EDID_Hdr=1 EDID_Chk=1 → BL_QI_V2
PresentFirst → BL_SetCount=1 (100%→0x0FFF) → BL_SetCount=2,3 (0%→0x18) → BL_WorkerUp → P15_Level=0x18
```

解读：
- `AcquirePostDisplayOwnership` 拿到的是 bootloader 的 GOP 缓冲：**1080×2400，stride 0x10E0**；
- 亮度请求在 worker 的 20 s 沉降期之前就到了（`BL_SetCount` 排在 `BL_WorkerUp` 前面），
  说明排队机制起作用；
- `P15_Level=0x18` 说明该次**真的把 DCS 0x51 写进了 DSI**，机器没死。

### 8. 代码缺陷（静态发现，待修）

生产路径（`BlTest==2`）的注释写着"从触发开始只写不读"，但实现不是：

| 函数 | 问题 |
|---|---|
| `OdinMdpIdleEnable()` | 先 `DsiRead(DSI_COMMAND_MODE_MDP_CTRL2)` —— **读** |
| `OdinSendDcs()`（`OdinSetLevel` 用它） | `DsiRead(DSI_TRIG_CTRL)` —— **读**，还切到 FIFO/TPG 通道 |
| `OdinBacklightSendDcs51()` | 纯写（DMA 通道，依赖 SMMU 映射我们的缓冲） |
| `OdinBacklightSendDcs51Fifo()` | 纯写（寄存器 FIFO 通道，**不**依赖 SMMU） |

修法（下一版 KMDOD）：`OdinSetLevel` 改走 `OdinBacklightSendDcs51Fifo`，
`OdinMdpIdleEnable` 去掉那次读；顺带把 worker 里的 `OdinTrack` 降频（每次都是
`ZwSetValueKey`+`ZwFlushKey`+`ZwCreateFile`，太贵）。

### 9. 失败率统计 + 关键否证（Round BKL）

同配置（KMDOD 启用、BlTest=2、NOLOG 镜像、CrashDumpEnabled=0）连跑 5 次：

| run | 结果 | 用时 |
|---|---|---|
| BKL_r1 | OK | 134 s |
| **BKL_r2** | **崩溃**（无探针） | **58 s** |
| BKL_r3 | OK | 129 s |
| BKL_r4 | OK | 129 s |
| BKL_r5 | OK | 144 s |

⇒ **失败率 ≈ 20%**，崩溃点固定在「上机后 ~50 s 返回」。

#### 9.1 KMDOD 不是元凶（黑盒否证）

`C:\Windows\odinkmdod.log` 已累积 **30 次启动**的记录，按 `S0_Entry` 切分：
**30 段全部越过 `PresentFirst`**（其中 BlTest=0 的几段止于 PresentFirst，属正常）。
崩溃那次（BKL_r2）**没有新增任何一段** —— 即 `odinKmdod` 的 `DriverEntry`（`S0_Entry`）
都没执行。**告警：BK2 单次成功曾被当成"KMDOD 是元凶"，在 20% 失败率下不成立，已作废。**

推论：崩溃发生在 **display miniport 装载之前**，即在引导驱动 / 早期 PnP 阶段。

#### 9.2 崩溃确实是 Windows 内部（不是 UEFI 起不来）

事件日志有 `Kernel-Power 41`「系统已在未先正常关机的情况下重新启动」——
UEFI 阶段失败不会留下这条。

### 10. C: 卷 NTFS 索引损坏（实测，需修）

探针抓到的 `Ntfs 55` 事件（都是 `:$I30:$INDEX_ALLOCATION`）：

```
\ProgramData\Microsoft\Windows\WER\ReportQueue\AppCrash_c000a2a7_...
\System Volume Information
\Windows\security\EDP\Logs
\ProgramData\Microsoft\Diagnosis\Temp
```

外加 `Ntfs 98`「卷 C: 需要在线扫描」、`Volsnap` 无法创建卷影存储、`Ntfs 55` 多次。
这也解释了 TWRP 里删不掉的 `config\SYSTEM.LOG2`（`I/O error`）。

修复办法（已备好脚本，未执行）：`out/rfsfix.sh`
—— 在 hive 里加一个 LocalSystem 开机服务 `woadirty`，跑 `fsutil dirty set C:`，
使**下一次**启动由 autochk（≈`chkdsk /f`）修卷。普通 Startup 项是提权不足的，
所以必须走服务。

### 11. Wi-Fi 现状（实测，比预期好）

- `Microsoft-Windows-WLAN-AutoConfig` 4000：**WLAN 自动配置服务启动成功**
- `WlanLogger 1500: set new country=CN, environment flag=0x20` —— WCN685x 驱动在工作
- `netsh wlan show interfaces`：`WLAN / WLAN 3 / WLAN 4` 均 `Disconnected`，`WLAN 2 Not Present`
- 但 `Kernel-PnP 219`：`WUDFRd` 对设备 `ACPI\QCOM1AD0` 装载失败（`0xC0000365`）

`QCOM1AD0` 在 DSDT 里是 `Device (WLDS)`（只有 `_HID`+`_SUB`，无 `_CRS/_DEP`）——**WLAN 的 ACPI 伴生设备**。
所以 Wi-Fi 缺的不是驱动本体，而是：① WLDS 的 UMDF 装载；② 一个已知 AP 的 SSID+密码。

### 12. QCDX 假设：先立后废（重要否证）

现象：Round BKN_r1（唯一改动 `Services\QCDX` → `Start=4`）**卡在 Windows 转圈**，用户报「卡转圈」。

初步解读（已作废）：以为"这次 GPU 真被 QCDX 抢绑"，禁用 QCDX 导致起不来。

复查事实：

```
HKLM\SYSTEM\ControlSet001\Services\QCDX
  ImagePath = \SystemRoot\System32\DriverStore\FileRepository\
              surfaceduo2_dx.inf_arm64_0e3a23bb9db59a5a\qcdxkm8350.sys
```
而 `C:\Windows\System32\DriverStore\FileRepository\` 里**没有** `surfaceduo2_dx.*` 目录
（`ls | grep -i "surfaceduo\|odin"` 为空），`C:\Windows\INF\oem*.inf`（46 个）里也没有
任何 INF 引用 `qcdxkm`/`odinKmdod`。

⇒ **QCDX 现在根本加载不起来**（ImagePath 指向不存在的路径），禁用它与开机无从相关。
那次「卡转圈」是这台机器间歇故障的**另一种形态**（与 BM 卡死同类：bugcheck 走不到、
也不自动重启），不是被这次改动弄出来的。

补充：`Enum\ACPI\QCOM1A36` 只有一个实例 `1`，是 QCOM1A36 → Surface Duo 2 Adreno 的
历史幽灵节点；4 月那份 0x50 dump 的栈确实是
`qcdxkm8350.sys+0x2e4be8 → ntoskrnl strlen(+0x626d40) → dxgkrnl.sys`，
但那是**原始安装时代**（驱动包当时还在）的问题，和现在的 20% 无关。

顺带记录：4 月 5 个旧 minidump 的 bugcheck 码（`out/dmp.py` 解出）：

| dump | code | 名称 |
|---|---|---|
| 040124-12250 | 0x133 | CLOCK_WATCHDOG_TIMEOUT |
| 040124-12531 | 0x14E | PNP_DETECTED_FATAL_ERROR |
| 040224-12390 | 0xCE  | DRIVER_UNLOADED_WITHOUT_CANCELLING_PENDING_OPERATIONS |
| 040224-9843  | 0x50  | PAGE_FAULT_IN_NONPAGED_AREA（栈含 qcdx） |
| 040224-9875  | 0x14E | PNP_DETECTED_FATAL_ERROR |

⇒ 这台机器从**原始安装**起就是多形态不稳定（0x133/0x14E/0xCE/0x50 都有），
不是我们移植引入的单一 bug。

### 13. 下一步主武器：内核引导日志（ntbtlog.txt）

崩溃点在 display miniport 之前，黑盒够不到；dump 写不出来（`0%` 卡住）。
唯一能覆盖该阶段的持久化痕迹是 **`C:\Windows\ntbtlog.txt`**：
内核逐个记录已装载/已初始化驱动，崩溃时最后一条就是现场。

启用方式（避开 BCD 元素 id 猜谜、避开 UAC）：
`out/rbcd.sh` 在 hive 里加 LocalSystem 开机服务 `woabcd`，执行
`bcdedit /set {default} bootlog Yes`，并把输出留到
`C:\Users\Public\woa-diag\bcd.txt`。

配套：`out/rloop.sh` 每轮额外抓 `ntbtlog.txt` 末尾 3 KB 到 `logs/<round>/ntbtlog.txt`，
失败那轮直接看尾巴。

### 14. 待验证的新假设：我们自己的 hive 推送在损坏卷

支撑：
- 卷上已确认 NTFS 索引损坏（`:$I30:$INDEX_ALLOCATION` 多处）、`SYSTEM.LOG2` 删不掉；
- 我们每轮都用 ntfs-3g 覆盖 14 MB 的 `SYSTEM`，然后 `umount`；
- 失败点在**驱动全都没起来的极早期**，与"注册表 hive 加载失败"高度吻合。

验证脚本（已写好，不写卷）：`out/rnopush.sh <label> <img> <n>`
—— 只 `fastboot boot`，不 mount、不 push、不写盘，用"回到 TWRP 的耗时"判 OK/FAIL
（≥100 s = 探针跑完自动重启；<90 s = 崩溃/卡死）。
若 8–12 次全绿，而带推送的轮次稳定出现 1/5 失败 ⇒ 就是我们的写入方式。

---

## Round bt1–bt5（2026-12-11 23:45 – 2026-12-12 00:0x）——写卷假设被否；`BTH0._STA` 是必崩点；转 SSDT

### 15. 结论 1：nopush 第一轮就失败 ⇒「我们的写卷造成 20% 崩溃」假设作废

`out/rnopush.sh nopush out/uefi-odin-woa-NOLOG.img 10` 于 23:45:19 启动第 1 轮，
**全程没有 mount、没有替换 hive、没有写 C:**，结果到 t+157 s（23:47:56）adb/fastboot
仍然全空，超过正常一轮 121 s 的回程时间，随后进入卡死形态（无出口）。
该脚本被主动 kill，避免用户重新开机后抢设备。

⇒ 不写卷也会失败，「hive 推送损坏卷」不能作为根因。之前的 20% 是机器/驱动层面的间歇故障。

### 16. 结论 2：`BTH0` 的 `_STA = Return (Ones)` 是**必崩**，不是概率问题

| 轮次 | 镜像 | DSDT `BTH0._STA` | hive | 结果 |
|---|---|---|---|---|
| bt3 | `NOLOG` | `A4 00`（v56） | good2 | **OK 116 s**，probe 332 行 |
| bt1 | `RELEASE` | `A4 FF` | good2 + btpre | **CRASH 51 s**，无 probe |
| bt2 | `RELEASE` | `A4 FF` | good2 | **CRASH 51 s**，无 probe |
| bt4 | `RELEASE` | `A4 FF` | good2 | **CRASH 50 s**，无 probe |

3/3 崩在 50–51 s，3/3 未打补丁的轮次 116–121 s 正常（若按 20% 基线算，
三次全崩的概率约 0.8%）。崩溃形态是最早的那种：`ntbtlog.txt` 不增长、
`odinkmdod.log` 不增长、无 minidump（dump 已关）。

构建同源性已排除：把重新编译出的 `RELEASE`（DSDT v56）解压出的 FV 与历史
`NOLOG` 镜像**逐字节比较完全相同**（2097344 B，diff = 0）。`out/uefi-odin-woa-REBUILD56.img`
就是这份证明物。因此 `BT-A4FF` 与它的全部差异只来自 DSDT 那 1 个字节
（外加随之重算的 FFS/FV 校验和与重压缩，FV 内 228,961 字节不同属预期）。

本地对镜像内 DSDT 的校验（`Build/.../FV/Ffs/7E374E25-…AcpiTables/*SEC2.2.raw`）：
`DSDT / SDM8350 / 96824 B / sum255=0`，`0x17934=A4 0x17935=FF` —— 补丁确实进了镜像。

⇒ 让 `BTH0` 通过 `_STA` 变成"存在"，Windows 在 PnP 阶段必蓝屏。
   机制未定：可能是 `_STATermArg=Ones(0xFFFFFFFF)` 本身，也可能是设备枚举后
   `_CRS`（UART `\_SB.UR21` + `\_SB.GIO0` 中断）被解析时炸。

### 17. 结论 3：蓝牙链路的其余部分都是好的（静态证据）

- `UR21` = `Device` @DSDT L10403，`_HID QCOM1A16`、`_UID 0x15`、
  `_STR "QUP_2_SE_4,4W,BT"`；probe 里 `QCOM1A16\15 svc=qcuart cfg=0` **已在跑**。
- 驱动包齐全：`C:\Windows\System32\drivers\qcbtfmuart_hsp8350.sys`（636,632 B）已在位；
  `drivers/zeta` 内还有 `SurfaceDuo2_btfmuart_hsp8350.inf`、`bsrc_bt.bin`、
  `hpbtfw10.tlv`、`hpnv10.b*`。
- INF 匹配 ID：`ACPI\VEN_QCOM&DEV_1A6B&SUBSYS_AND08350`；
  `AddService = QcBluetooth`，`StartType = 3`，`ServiceBinary = %13%\qcbtfmuart_hsp8350.sys`。
- 绑定脚本现成：`out/btpre.sh`（预置 Service/Class/Enum）与 `out/btbind.sh`（枚举后精确绑）。

### 18. 新路线：不动 DSDT，用 SSDT 新建同 `_HID` 设备

`Silicium-ACPI/.../odin/SSDT_BT.aml` 本来就在 `AcpiTables.inf` 里，改它不需要回编 DSDT。
新内容（`SSDT_BT.asl`，源文件备份 `SSDT_BT.asl.pre_bt21` / `.aml.pre_bt21`）：

```
DefinitionBlock ("SSDT_BT.aml", "SSDT", 2, "XIAOMI", "ODINBT  ", 1)
  Scope (\_SB) { Device (BT21) {
      _HID "QCOM1A6B"   _UID 0   _SUB "AND08350"
      _DEP { \_SB.PEP0, \_SB.PMIC, \_SB.UR21 }
      _S0W 0x02
      Method (_CRS) { Buffer (0x45) { ...BTH0 原样 69 字节... } }
  } }
```

要点：
- 设备名改成 `BT21`，避免与 DSDT 里已存在的 `BTH0` 命名冲突（`BTH0` 的 `_STA=0` 只影响
  枚举，不影响命名空间存在性，所以 SSDT 里不能再用同名）。
- 不写 `_STA`，缺省即 present+enabled（避开那个致命的 `Return (Ones)`）。
- `_CRS` 是**静态 Buffer**，不是 Method，资源描述符逐字节复制 DSDT 版（含
  `SerialBusConnectionDescriptor → \_SB.UR21` 与 `GpioInt → \_SB.GIO0`）。
- iasl 编译结果：`267 B`，`oti = "ODINBT  "`，`sum255 = 0`，FV 内 `SEC2.4.raw` 已确认含 `BT21`。

镜像：`out/uefi-odin-woa-SSDTBT.img`（DSDT 已回退 v56：`0x17935=0x00`，`sum255=0`；
SSDT `ODINBT` 267 B 在表内）。

`out/rstab.sh bt5 out/uefi-odin-woa-SSDTBT.img none 300` 于 00:02:20 上机，
目的：在**不预置绑定**的情况下验证「设备能被枚举且不崩」。
- 若 OK 且 probe 出现 `DEV_1A6B` ⇒ 枚举安全，`A4FF` 那个写法才是毒药；下一轮再绑 `QcBluetooth`。
- 若同样 50 s 崩 ⇒ 崩溃来自枚举/资源解析，蓝牙这条路要换思路（例如改 `_CRS`，
  去掉 GPIO 中断或换 UART 连接方式）。

### 19. 台账级提醒

- 20% 间歇失败仍然存在，且失败约一半会变成**卡转圈**（需长按电源）。今天已耗掉一次人工。
- 判断「是否崩溃」不能只看 adb：本轮就出现过 adb 在 00:01:19 空、实际 00:01:17 已回 TWRP
  的观测竞争；以 `waitboot.sh` 的计时为准。
- 崩溃窗口 45–58 s 是稳定的；>100 s = 正常一轮（探针跑完自动重启）。

### 20. 更新：SSDT 版也崩 ⇒ 变量不是 `_STA` 写法，而是「暴露 `QCOM1A6B`」

| 轮次 | 镜像 / 暴露方式 | `_CRS` | 结果 |
|---|---|---|---|
| bt5 | `SSDTBT` / `BT21`（SSDT 新建设备） | 完整 69 B | **CRASH 51 s** |
| bt6 | `REBUILD56`（= `NOLOG`，逐字节相同） | 无 BT 设备 | **OK 116 s**，probe 338 行 |

bt6 复测把「机器变脆了」这个解释排掉：同一份字节、同一 hour 内，正常 116 s。

累计：暴露 `QCOM1A6B` 的 4 轮（bt1/bt2/bt4/bt5）**全部** 50–51 s 崩；
不暴露的 3 轮（roundBCD/bt3/bt6）**全部** 116–121 s 正常。

### 21. 重要支线证据：SSDT 加设备本身是安全的

bt6 的 probe 里（该镜像的 SSDT 还是旧的 marker 版）：

```
--- SSDT (1 oem ids)
    XIAOMI / ODINTST_
...
ODIN0009\0  svc= drv= cfg=64
```

`ODIN0009` 是 SSDT 里 `Device (TST0)` 的 `_HID`，它**枚举成功**（cfg=64 = 无驱动）。
⇒ SSDT 注入设备这条机制没问题，`BT21` 崩的原因收缩到它的 `_CRS` / `_DEP`。

### 22. 正在做的三级二分

| 变体 | 设备名 | `_CRS` | `_DEP` | 镜像 | 目的 |
|---|---|---|---|---|---|
| A | `BT21` | 完整 69 B | PEP0/PMIC/UR21 | `out/uefi-odin-woa-SSDTBT.img` | 已测：崩 |
| B | `BT22` | **无** | **无** | `out/uefi-odin-woa-SSDTBT-NOCRS.img` | bt7，正在跑：区分「建节点」vs「申请资源」 |
| C | `BT23` | 仅串行连接 34 B（去掉 `GpioInt`） | 无 | 待编 | 若 B 正常：GPIO 中断是否为元凶 |

（B 的 SSDT：`86 B`，`oti = "ODINBC  "`，`sum255=0`，FV 内 `SEC2.4` 已确认含 `BT22` 且不含 `_CRS`；
DSDT 为 v56，`0x17935=0x00`。）

### 23. 分水岭：`BT22`（无 `_CRS`）→ 设备**枚举成功**且系统正常

| 轮次 | 变体 | 结果 | probe 关键行 |
|---|---|---|---|
| bt7 | `BT22`（`_HID QCOM1A6B` + `_SUB` + `_UID`，**无 `_CRS`**） | **OK 136 s**，329 行 | `QCOM1A6B\0  svc= drv= cfg=64`；表头 `XIAOMI / ODINBC__` |

⇒ 结论确定：**建设备节点、生成 `ACPI\QCOM1A6B` 这条硬件 ID，本身完全无害**。
   崩的是**给它 `_CRS` 资源**之后的那一步（PnP 去申请 UART / GPIO）。

补充：`cfg=64` 表示无匹配驱动（我们的 `SurfaceDuo2_btfmuart_hsp8350.inf` 从未通过 setupapi
进过 DriverStore），符合预期；这一轮也没有预置 `QcBluetooth`，所以 `svc=` 为空。

同时这也证明 `_SUB = "AND08350"`（SSDT 里直接写死）与 DSDT 的 `Alias (\_SB.PSUB, _SUB)`
产生同样的 SUBSYS，INF 的 `ACPI\VEN_QCOM&DEV_1A6B&SUBSYS_AND08350` 能对上。

### 24. 已编好的下一级变体 `BT23`（仅串行连接）

`out/uefi-odin-woa-SSDTBT-SER.img`：SSDT `ODINBD  `，143 B，`sum255=0`，含 `BT23`，
不含 GPIO 描述符（`8C 20` 不存在）。`_CRS` 只剩 34 B：
`8E 1D 00 … "\_SB.UR21\0"` + `79 00`（EndTag）。

bt8 正在跑：若 OK ⇒ 元凶是 `GpioInt(\_SB.GIO0, pin 65)`；
若同样 50 s 崩 ⇒ 元凶是 UART 串行连接的 claim（那就要考虑改 `_CRS` 让 BT 用别的方式拿 UART）。

### 25. `BT23`（仅 UART 串行连接，无 GPIO）→ 仍然崩

bt8 = **CRASH 50 s**。所以元凶不是 GPIO 中断，而是
**「设备向 `\_SB.UR21` 申请串行连接」**这一步本身。

### 26. 为什么：`qcuart` 是传统 COM 驱动，不是 SerCx2 UART 控制器

从卷上取到的实证：

| 对象 | 路径 | 结论 |
|---|---|---|
| `qcuart` 服务 | `ImagePath = \SystemRoot\System32\DriverStore\FileRepository\qcuart8350.inf_arm64_43f977dbdf32d9c4\qcuart8350.sys` | — |
| `qcuart8350.sys` | 117,872 B，imports = **ntoskrnl.exe + WDFLDR.SYS** | KMDF 传统串口，**不 import SerCx2/UartCx** |
| `oem31.inf` | `Class = Ports {4d36e978-…}`，`DisplayName = Qualcomm(R) UART Bus Device` | 同上 |
| 驱动包内声明 `QCOM1A16` 的 INF | 只有 `…/SOC/UART/qcuart8350.inf`（Unicode 扫描全包） | **没有** SerCx2 版 UART 控制器可用 |

Windows 的「UART 客户端」模型（`_CRS` 里带 `SerialBusConnectionDescriptor`）需要控制器侧是
**SerCx2/UartCx** 实现才能把连接交出去；`qcuart` 不是，PnP 在仲裁阶段直接蓝屏（0x50 类）。
这解释了为什么一旦给 `_CRS` 就必崩、而不给就完全正常。

### 27. `qcbtfmuart_hsp8350.sys` 的真实期望：它是 UART 的**子设备**

`qcbtfmuart_hsp8350.sys` imports = `ext-ms-win-ntos-werkernel-l1-1-1.dll` + `ntoskrnl` +
`HAL` + `WppRecorder` + `WDFLDR` —— 同样没有 SerCx2；但里面有 `UartIoTargetRemoveComplete`、
`Uart init for uart resume success`、`Uart_SendReadRequest` 等符号，配合
`IoBuildDeviceIoControlRequest` + `IofCallDriver`，说明它是**往自己的下层设备栈发 IRP**
去驱动 UART 的。

⇒ 正确的拓扑应该是：BT 设备是 UART 设备在 PnP 树里的**子节点**（`\_SB.UR21.BT24`），
   而不是像 odin DSDT 那样做 `UR21` 的**兄弟**再靠 `_CRS` 里的串行连接去 claim。

### 28. bt9：把设备挂到 `\_SB.UR21` 底下

`SSDT_BT.asl`（`oti = "ODINBE  "`，107 B，`sum255=0`，含 `BT24` 与 `UR21`）：

```
External (\_SB.UR21, DeviceObj)
Scope (\_SB.UR21) { Device (BT24) { _HID "QCOM1A6B"; _UID 0; _SUB "AND08350" } }
```

- **不带 `_CRS`**（bt7 已证明无 `_CRS` 绝对安全），先只验证「嵌套 + 绑定」这条拓扑；
- 镜像 `out/uefi-odin-woa-SSDTBT-NEST.img`；
- 用 `out/rbtpush.sh bt9 …` 跑（预置 `QcBluetooth` 服务 + Class + Enum 键），
  所以如果拓扑对了，`qcbtfmuart` 这一轮就会 load 并去开 UART。

判读方式：probe 里 `1A6B -> QCOM1A6B\0 svc=QcBluetooth`，并且
`BLUETOOTH CLASS` / `QCDX / Bluetooth SERVICE KEYS` 两节会显示服务状态；
只要不崩、`svc=QcBluetooth` 且 `cfg=0`，就说明驱动起来了。

### 29. bt9：嵌套 + 绑定 ⇒ **不再蓝屏，但卡死在启动过程**

- 镜像：`out/uefi-odin-woa-SSDTBT-NEST.img`（`Scope (\_SB.UR21) { Device (BT24) }`，无 `_CRS`）
- hive：`good2` + `btpre.sh` 预置 `QcBluetooth`（`Start=3`，`ImagePath=\SystemRoot\System32\drivers\qcbtfmuart_hsp8350.sys`）+ 枚举键
- 结果：**没有** 50 s 蓝屏（一直跑到 294 s，用户长按电源），`waitboot` 超时退出（EXIT=2），`adb=recovery after 294s`

关键取证 —— `C:\Users\Public\woa-diag\boots.log`（probe 每次登录时追加一行）：

```
BOOT … 06:46:55 pid=7680
BOOT … 06:48:18 pid=8092
BOOT … 06:49:45 pid=6668      <- 这 3 行分别对应 bt3 / bt6 / bt7 三次成功
```

bt9 的那次启动**没有新增行**，且 `probe.txt` 不存在 ⇒ **Windows 从未进到登录阶段**，
卡死在启动过程中（不是 probe 卡住、也不是 probe 没被安装；`woaprobe.cmd` 早在 bt8 那轮
就已经在启动目录里了）。

⇒ 结论：
- 兄弟拓扑 + `_CRS` 串行连接 ⇒ **50 s 蓝屏**（必现，4/4）
- 兄弟拓扑 + 无 `_CRS` ⇒ 正常，设备枚举 `cfg=64`（bt7）
- 嵌套到 `\_SB.UR21` 下 + 无 `_CRS` + **绑定驱动** ⇒ **启动期卡死**（不蓝屏）

bt10 = 同一嵌套镜像、**不预置绑定**，用来判定卡死是「嵌套设备本身」还是「驱动被绑上之后」。

### 30. bt10：嵌套 + **不绑定** → 121 s 正常，设备枚举成功

| 轮次 | 拓扑 | 绑定 | 结果 | 关键 probe 行 |
|---|---|---|---|---|
| bt10 | `Scope (\_SB.UR21) { Device (BT24) }` | **无** | **OK 121 s**，332 行 | `QCOM1A6B\0 svc= drv= cfg=64` |

同时 `QCOM1A16\15 svc=qcuart cfg=0`、`QCOM1A16\4 svc=qcuart cfg=0` 正常（UART 侧没问题）。

⇒ 嵌套拓扑本身安全。bt9 的卡死一定是**驱动被绑上之后**发生的（或那次的随机卡死形态）。

### 31. 驱动依赖文件核查（卷上实际状态）

`C:\Windows\System32\drivers\` 里**齐全**：

| 文件 | 大小 |
|---|---|
| `qcbtfmuart_hsp8350.sys` | 636,632 |
| `bsrc_bt.bin`（PEP ACPI 配置） | 1,284 |
| `hpbtfw10.tlv`（firmware） | 197,988 |
| `hpnv10.b03 … hpnv10.b*`（NVRAM 变体，全套） | 6,071–6,095 各一份 |

但 **`DriverStore\FileRepository` 下没有 qcbt 的包**（只有 MS 自带的 bth*.inf）。
⇒ INF 里的 `HKR, Resources, BinaryPath = "%13%\BSRC_BT.bin"`（`%13%` = 安装时的 DriverStore 目录）
在我们手工写进注册表时变成了**字面量** `%13%\BSRC_BT.bin`，是无效路径。
`btpre.sh` 就是这么写的（`set-expand ... '%13%\BSRC_BT.bin'`）。

驱动侧线索（`qcbtfmuart_hsp8350.sys` 字符串）：
- `GetPEPDeviceObject is failed, error:%X.` ⇒ 会去找 PEP 设备对象，失败有明确错误码；
- `DeepSleepPEPNotificationEnabled = 0x%X.`、`Uart init for uart resume success:%X.`
- imports 只有 `ext-ms-win-ntos-werkernel` / `ntoskrnl` / `HAL` / `WppRecorder` / `WDFLDR`
  ⇒ 无 SerCx2，靠向自己的下层栈发 IRP 访问 UART。

### 32. bt11：修正 `BinaryPath` 后再试一次嵌套 + 绑定

`out/rbind.sh`：`good2` → `CrashDump=0` → `btpre` → 把
`ControlSet001\Control\Class\{e0cbf06c-…}\0000\Resources\BinaryPath` 改成
**绝对路径** `C:\Windows\System32\drivers\bsrc_bt.bin` → 推送 → 启动。

判读：
- 若回到 TWRP 且有 probe ⇒ 绑定成功，看 `1A6B -> QCOM1A6B\0 svc=QcBluetooth`、`cfg=0`、
  `BLUETOOTH CLASS` 与 `QCDR/Bluetooth SERVICE KEYS`；蓝牙栈（bthserv、BthPort）应开始工作。
- 若再次卡死 ⇒ 卡点是驱动本身（不是路径问题），蓝牙要等驱动层调试，今晚到此为止。

### 33. bt11：修好 `BinaryPath` 仍然卡死 ⇒ 卡点是驱动本身

- 配置：`bt10` 同款嵌套镜像 + `btpre` 绑定 + `Resources\BinaryPath` 改为
  `C:\Windows\System32\drivers\bsrc_bt.bin`（已回读确认写入成功）
- 结果：越过 50 s 蓝屏窗口，但 **t+128 s 仍未回 TWRP**，最终超时 ⇒ 与 bt9 同样的启动期卡死。

⇒ `%13%` 字面量不是原因。**`qcbtfmuart_hsp8350.sys` 一旦被绑定就会卡住启动**（WDF/`GetPEPDeviceObject`
阶段的可能性最大），与 ACPI 拓扑、`_CRS`、绑定路径都无关。

### 34. bt12（已就绪，不需要人工介入的最后一招）

问题在于「驱动在启动阶段加载」会卡死整个 boot，所以把它挪到运行时：

`out/rbind2.sh`：
1. `good2` → `CrashDump=0` → `btpre` → `BinaryPath` 绝对路径；
2. **`Enum\ACPI\QCOM1A6B\0` 的 `ConfigFlags = 1`**（`CONFIGFLAG_DISABLED`）
   ⇒ 启动阶段 PnP 不加载驱动，**boot 一定不卡**；
3. 启动目录放 `aabt.cmd`（字母序在 `woaprobe.cmd` 之前）：
   - 用 `start /b powershell Enable-PnpDevice …` 在**独立进程**里启用设备，
     输出写 `btenable.txt`；
   - `timeout /t 60` 后无论成败继续，`Get-PnpDevice` 的
     `Status/Class/Problem/ProblemDescription` + 服务状态写 `btstate.txt`；
4. 探针随后运行并自动重启 ⇒ 即使驱动内部卡死也能拿到数据，**不再需要长按电源**。

判读：
- `btstate.txt` 里 `Status=OK` ⇒ 驱动起来了（蓝牙大概率可用）；
- `Status=Error` + `Problem=10/43/31` + `ProblemDescription` ⇒ 拿到具体失败原因，
  下一步针对该原因修（例如 PEP 配置、`_CRS` 补 GPIO 中断、PowerResource）。

---

## 35. 声音链路：驱动注入路线（2026-12-12 00:30–01:20）

### 35.1 结论先行

声音一个驱动都没装，而 `pnputil` 装不上，**根因是驱动包 `.cat` 的证书链缺终结根**：

```
leaf  CN=Windows On Andromeda KMCI Codesigning   (94:6C:F5…)
  ← CN=Windows On Andromeda Production PCA 2023   (cat 内自带)
    ← CN=Windows On Andromeda CA                  (cat 内自带 / 镜像 Root 库已有)
      ← CN=Windows On Andromeda Root              ← 本地任何地方都没有
```

- 三个 `.cat` 内嵌的证书（`openssl pkcs7 -print_certs` 确认）只到 CA 为止；Root 是自签的，
  zip / `DriverUpdater.ARM64.exe` / GitHub / UEFI 树 / `SiPolicy.p7b` 里都找不到 ⇒ 无法补信任。
- `pnputil /add-driver` 返回 `0x800B010A` = `CERT_E_CHAINING`（但 `.sys` 本身是 DigiCert 链 + Qualcomm
  时间戳，合法；镜像已 `testsigning on` / `nointegritychecks on`）。
- 加 `TrustedPublisher` 无效；`dism /online` 返回 `50 (ERROR_NOT_SUPPORTED)`。
- 走**微软文档化的离线注入**：WinPE 里 `dism /image:C:\ /add-driver /ForceUnsigned`。

### 35.2 关键证据：原始部署日志（ESP 上）

`/mnt/esp/driver-inject*.log`（建镜像当时留下的）：

```
== Running W:\Windows\System32\dism.exe /Add-Driver ==
错误: 0x80004002  不支持此接口          ← 用镜像自带的 dism 失败
== Running Setup DISM /Add-Driver ==     ← 改用 X:\sources\dism.exe 成功
2026-11-29 04:24:53  Successfully proccessed driver package 'C:\qc8350-drivers\EXTRA\USBFn\...'
```

⇒ **WinPE 离线注入这条路在本机验证过能用**，但必须用 **`X:\sources\dism.exe`**（Setup DISM），
不能用 `C:\Windows\System32\dism.exe`（返回 `0x80004002`）。

### 35.3 SYSTEM 服务环境的能力边界（实测）

| 能力 | 结果 |
|---|---|
| `cmd.exe /c <script>` 作为 boot 服务运行 | 可用（SCM 会记 7009 超时，无害） |
| `echo … >> file` | 可用 |
| `bcdedit /enum` / `/create {GUID}` / `/set` / `/bootsequence` | **全部可用，rc 可信** |
| `bcdedit` / `dism` / `certutil` 的 stdout 重定向到文件 | **0 字节**（无控制台） |
| PowerShell `bcdedit … \| Out-File` | **可用**（PS 用管道给子进程） |
| PS 里写 `{bootmgr}` 参数 | 不加引号会被 PS 当脚本块 ⇒ 必须 `'{bootmgr}'` |

### 35.4 BCD 事实（本机）

- `{bootmgr}` = `{9dea862c-…}`；`{default}`/`{current}` = Windows 11 项，`device partition=C:`、
  `path \Windows\system32\winload.efi`、`testsigning Yes`、`nointegritychecks Yes`、`bootstatuspolicy IgnoreAllFailures`。
- WinRE 项实际是 `{9e1bd661-f006-11ee-9277-c7fe0fbc8e46}`（`winpe Yes`），其 ramdisk 选项是
  `{9e1bd662-…}`；**`ReAgent.xml` 里的 `{2c288a3b-…}` 是过期的，BCD 里原本没有这个项**。
- 我用 `bcdedit /create {GUID}` 建项**成功**（bcdedit 接受显式 GUID），并新建
  `{ae5534e0-a924-466c-b836-758539a3ee3a}`（`{ramdiskoptions}`，含 `ramdisksdidevice partition=C:` +
  `ramdisksdipath \Recovery\WindowsRE\boot.sdi`）。
- 逐字节比对：我建的 WinPE 项与 Windows 自建的 WinRE 项 **device/osdevice 元素同构**
  （父对象 GUID + type=3 + 宽字符路径），`{ramdiskoptions}` 元素集也一致。

> [!IMPORTANT]
> **这台机器的 UEFI 不消费 `{bootmgr}` 的 `bootsequence`。** 证据：把 bootsequence 指向一个新项后引导，
> Windows 照常启动，而引导后 BCD 里 `24000002`（bootsequence）**依然存在**（从未被读取/清除）；
> 总耗时也是普通 Windows 轮的 121–131 s，没有出现引导错误界面。⇒ 只能改 **`{default}` 本身**。

### 35.5 本轮轮次

| round | 内容 | 结果 |
|---|---|---|
| snd1f | 只读诊断 | `bcdedit`/`reagentc`/`dism` 全部 rc=0；输出文件 0 字节 |
| wpe1 | 服务设 `{2c288a3b}` device/osdevice/path + bootsequence | `enum1-rc=0` 但 `dev/osdev/path-rc=1`（项不存在）；`seq-rc=0`；引导后 bootsequence 仍在 ⇒ UEFI 不读 |
| bcd1 | 同上（BCD 先还原干净） | 81 s 回 TWRP、probe 与上轮逐字节相同 ⇒ **登录前卡死**（随机故障） |
| bcd1b | 重跑 | **成功**：`create-rt`/`rt-dev`/`rt-sdi`/`create-pe`/`pe-*` 全 0 |
| bcd2 | 想把 `winpe Yes` 补上 | 无意义（`bcd1.sh` 每轮先还原 BCD，把刚建的项清掉了）— 我的疏忽；此轮又随机卡死 |
| bcd3 | 建项 + `winpe Yes` + `nx OptIn` + bootsequence，一次做完 | 全 0；BCD 里确认 `{2c288a3b}`、`{ae5534e0}` 都在 |
| wpe2 | 直接引导（bootsequence 已指向 WinPE） | 126 s 回 TWRP、无 `re.log` ⇒ 走了 Windows，bootsequence 被无视 |
| bcd4 | 改 **`{default}`** → ramdisk WinPE + `winpe Yes` | 全 0；dump 确认 `device ramdisk=[C:]\woa-re\winpe.wim,{ramdiskoptions}` |
| wpe3 | 引导 | **卡转圈**（WinPE 起来了但没跑到 `re.cmd`；`re.log`/`boot.log` 都没有）→ 用户手动进 TWRP |

### 35.6 下一步（正在做）

1. BCD 已从 `backup/BCD.ESP-20261212-005206.bak` 还原并用 `cmp` 验证**逐字节一致**（`{default}` 回到 Windows）。
2. 重建 WinPE：`startnet.cmd` 改为**不跑 `wpeinit`**（网络初始化是本机最可疑的卡点），并加
   - `start /b cmd /c "ping -n 420 … & wpeutil reboot"` 看门狗；
   - 找到卷后立刻写 `C:\woa-re\boot.log` 的 `START` 标记（用来区分「根本没进 PE」和「进了 PE 卡在某处」）。
   `winpe-re2.wim`（643,128,634 B）已推送到 `C:\woa-re\winpe.wim`。
3. `re.cmd` 改为**先把 `{default}` 还原成 Windows**、再跑 DISM（这样即使 DISM 失败也不会把机器锁在 PE 里）。
4. 若仍卡：说明 WinPE ramdisk 引导本身在此 UEFI 上不成立 ⇒ 退到「TWRP 侧手工离线装驱动」
   （`System32\drivers` + `Services` 键 + `Enum` 实例的 `Service`/`ConfigFlags` + INF 的 AddReg 等价项），
   先只装 IPC0（`QCOM1A0D`）验证 ACPI 依赖链会不会自己长出来。

---

## 36. 声音（ADSP）— ACPI 枚举之谜与 SSDT 方案（2026-12-12 01:30）

### 36.1 结论（先看这里）

1. **WinPE-ramdisk 路线彻底否掉**：`{default}` 改成 ramdisk 后引导，机器照常进 Windows（见 §35.4/35.5）。
2. **手工离线安装 IPC0 成功**（`man1`）：`ACPI\QCOM1A0D\2&daba3ff&0` 由 `cfg=64`（FAILEDINSTALL）变为
   `svc=QCIPC_ROUTER drv={4d36e97d…}\00f0 cfg=0`，`.sys`/`.dll` 均在位，无 219/7000 报错。
3. **但依赖节点一个都没长出来**（`1ADF/1ADC/1A1B/1A1C/1A1E/1AB0/1AC1/1A29` 仍不在 `Enum\ACPI`）
   ⇒ 「`_DEP` 未满足 ⇒ 不建节点」的假设**被推翻**。
4. **真因（现阶段最可能）**：这台设备的 Windows **根本没为 DSDT 里这 40 个 ACPI 节点建 PDO**。
   已排除的解释见 36.2；可用来绕过的事实见 36.3。

### 36.2 已核实的事实（真机注册表 + 离线 hive）

- `Enum\ACPI` 实际只有 **76** 个 `QCOM1Axx` 键；DSDT 里声明了 **116** 个，**40 个从未出现**。
- 缺失清单（DSDT 声明 ∩ 不在 Enum）：`1A06 1A09 1A14 1A15 1A1B 1A1C 1A1E 1A1F 1A25 1A26 1A27 1A29 1A32 1A33
  1A57 1A61 1A63 1A67 1A69 1A6A 1A6B 1A82 1A83 1A87 1A8C 1A93 1A98 1A99 1AB0 1AC1 1AC3 1ACE 1ACF
  1AD4 1AD5 1AD9 1ADA 1ADB 1ADC 1ADF 1AF0`
- **不是 `_STA` 的问题**：反编译文本里 `ADSP(1A1B)/PDSR(1ADF)/TFTP(1ADC)/SCSS(1A1F)/QSM(1A1E)/NSP0(1AB0)`
  的 `_STA` 都是字面 `Return (0x0F)`；`BTH0(1A6B)` 是我们自己改成 `Zero` 的。
- **不是 `_DEP` 的问题**：`SSDD(1A20)`、`SBTD(1AE5)`、`SPSS(1A8D)` 同样带 `_DEP` 且正常枚举；
  反之 `PDSR` 的 3 个依赖（`PEP0/GLNK/IPC0`）全都在。
- **不是作用域/条件的问题**：块栈解析确认 `ADSP/PDSR/TFTP/AMSS/SCSS` 全部直接挂在 `\_SB` 下，不在任何 `If` 里。
- **不是 DSDT 缺内容**：`DSDT.aml`（96824 B，即被编进 UEFI 的那份）里 `QCOM1ADF/QCOM1A1B/QCOM1AC1/QCOM1A29` 各出现 1 次。
- **不是 Enum 键被 PnP 清掉**：Enum 里存在ghost（`ODIN0002\0`、`ODIN0009\0` 已不在当前 SSDT 里却仍留着），
  说明 Enum 键只增不减 ⇒ 「缺失」= 「从未枚举」。
- **不是签名/驱动**：`setupapi.dev.log`（镜像构建时 2024-04-01）里也从没有过 `QCOM1A1B`。

### 36.3 关键突破口：SSDT 发布的设备**能**枚举

- `Enum\ACPI` 里有 `ODIN0001\0 svc=odintouch`、`ODIN0002\0`、`ODIN0009\0` —— 这三个都来自
  `SSDT_TOUCH.aml` / 早期 marker SSDT，**不是 DSDT**，并成功建了 PDO、还绑上了 `odintouch` 驱动。
- ⇒ **SSDT 里 `Device { _HID "QCOM1A1B" … }` 可以绕过 DSDT 的枚举问题**。

### 36.4 本轮（aud1）做了什么

1. 新增 `Silicium-ACPI/Platforms/Xiaomi/odin/SSDT_AUDIO.asl`（编出 130 B AML）：
   ```asl
   Scope (\_SB) { Device (ADSA) {
       Name (_HID, "QCOM1A1B")  Name (_UID, One)  Name (_SUB, "MTP08350")
       Method (_STA) { Return (0x0F) }
       Method (_CRS) { /* 与 \_SB.ADSP._CRS 逐字节相同：0x89 06 00 03 01 06 02 00 00 79 00 (GIC SPI 518) */ }
   } }
   ```
   不加 `_DEP`，`_SUB` 取 `\_SB.PSUB` 的值 `MTP08350`（已核对 DSDT 第 45 行）。
2. `AcpiTables.inf` 增加 `ASL|SSDT_AUDIO.aml`；`./build-uefi.sh RELEASE` → 15 s，
   `FVMAIN.Fv` 里 `QCOM1A1B` 出现 **2 次**（DSDT+SSDT）⇒ 确认编进固件。
3. `out/probe.ps1` 新增三段：`SYSTEM DRIVER STATE (qc*)`、`PNP DEVICE STATE`（`Get-PnpDevice -PresentOnly`
   过滤 QCOM1A/ADSP\/ADCM\/AUCD\ 及所有非 OK 设备）、`KERNEL-PNP EVENTS (219/411/441/7000/7026)`；
   看门狗 150→190 s。
4. 新轮次脚本 `out/aud1.sh`（只还原 BCD + 推探针 + 引导 + 收集，**不动 hive**）。
5. 音频链已核对（来自 INF 的 match 串）：
   ```
   ACPI\QCOM1A1B  → qcsubsys8350   → 自建 ADSP\QCOM1A22
   ADSP\QCOM1A22  → qcadcm8350     → 自建 ADCM\QCOM1AC1
   ADCM\QCOM1AC1  → qcaucd8350     → 自建 AUCD\QCOM1A29
   AUCD\QCOM1A29  → qcaudminiport8350 (MEDIA)
   ACPI\QCOM1A5C  → qcadsprpc8350   （ARPC 节点存在，现在 cfg=64 未绑）
   ACPI\QCOM1A1E/1A1C → qcmpss8350   （QSM/AMSS，可选）
   ```
   ⇒ **整条链只需要 ACPI 侧出现 `QCOM1A1B`**，其余都是上一级驱动建的孩子。

### 36.5 判据（aud1 结果怎么读）

- `Enum\ACPI` 出现 `QCOM1A1B\<inst>` ⇒ SSDT 路线成立 → 下一轮按 man1 手法预置
  `Services\qcsubsys` + 类键 `{4d36e97d…}\01xx` + 该实例的 `Service/Driver/ConfigFlags`，再看 `ADSP\QCOM1A22`。
- 仍不出现 ⇒ 说明枚举过滤发生在更底层（不是 DSDT/SSDT 内容问题），需要换思路
  （例如给 `QCOM1A1B` 用 DSDT 里已存在的 `_ADR`/`_CRS` 组合、或直接给 `ACPI\QCOM1A5C` 装 `qcadsprpc` 先验证驱动加载面）。

---

## 37. ADSP 攻坚（2026-12-12 01:20–01:55）

### 37.1 重大发现（已验证）

| 结论 | 证据 |
|---|---|
| **IPC0 之前失败的真因是缺「传输配置」，不是签名/UAC** | `man1` 只写了 `ProcessorID`/`NumTransports`，设备是 `CM_PROB_FAILED_ADD`；`aud2` 按 INF 的 `[IPC_ROUTER_Reg]` 补齐 5 组 `Parameters\<n>\{Type,Transport,RemoteSM,PortName,MaxIntents,0..3\{Size,Count}}` 后，`QCIPC_ROUTER` 立刻 **Running=True / ExitCode 0** |
| **SSDT 发布的设备能枚举** | `SSDT_AUDIO` 只声明一个 `Device{_HID "QCOM1A1B"}`，`aud1` 就出现了 `Enum\ACPI\QCOM1A1B\1`、设备状态 `CM_PROB_FAILED_INSTALL` |
| **DSDT 里那 40 个节点「从未枚举」** 依旧成立，但**可被 `_DEP` 强行拉起** | `aud4` 里 SSDT 的占位设备把 `\_SB.TFTP`、`\_SB.PDSR`、`\_SB.QSM` 写进 `_DEP` 后，这三个 DSDT 设备**第一次出现在设备列表**（`ACPI\QCOM1ADC` 直接 `OK` 并绑上 `QcTftpKmdf`） |
| **反向代价：带 `_DEP` 的设备自己会被挂起** | `aud4`/`aud5`：SSDT 的 ADSP 节点加了 9 项 `_DEP` 后，`ACPI\QCOM1A1B` **完全消失**；去掉 `_DEP` 又出现 |
| **`qcsubsys` 已能加载，但 `AddDevice` 失败** | `aud2`–`aud5`: `qcsubsys Stopped/1077`，设备 `CM_PROB_FAILED_ADD`，且**没有任何 219/411/441 事件** ⇒ `.sys` 加载成功、`EvtDeviceAdd` 返回错误 |
| **绑到 SSDD 会 bugcheck** | `aud3` 把同一驱动绑到 `ACPI\QCOM1A20`（SSDD）后，50 s 内自动重启、无探针 |

### 37.2 `qcsubsys8350.sys` 的导入表（自己解析 PE 得到）

```
ntoskrnl.exe  : IoGetDeviceObjectPointer, ZwCreateFile, ZwCreateSection, ZwMapViewOfSection,
                ZwQueryDirectoryFile, ZwDeleteFile, IoInvalidateDeviceRelations,
                PoRegisterPowerSettingCallback, ...
ACPI.SYS      : RegisterOpRegionHandler, DeRegisterOpRegionHandler
WDFLDR.SYS    : WdfVersionBind / WdfVersionBindClass      (KMDF)
WppRecorder   : WPP 跟踪
```
⇒ 它**注册 ACPI OpRegion 处理器**、**打开别的设备对象**（PILC/GLINK 之类）、**从磁盘映射镜像文件**。
`AddDevice` 失败最可能发生在「打开依赖设备对象」或「映射镜像」这两步（需要 WPP/ETL 才能确定）。

### 37.3 音频链（INF 的 match 串，已核对）

```
ACPI\QCOM1A1B (ADSP)       → qcsubsys8350    → 自建 ADSP\QCOM1A22
ADSP\QCOM1A22              → qcadcm8350      → 自建 ADCM\QCOM1AC1
ADCM\QCOM1AC1              → qcaucd8350      → 自建 AUCD\QCOM1A29
AUCD\QCOM1A29              → qcaudminiport8350 (MEDIA, 带 ProxyAPO.dll)
ACPI\QCOM1A5C (ARPC)       → qcadsprpc8350   （节点存在，cfg=64 未绑）
ACPI\QCOM1A1E/1A1C         → qcmpss8350
```

### 37.4 轮次表（本段）

| round | 改动 | 结果 |
|---|---|---|
| aud1 | 新固件带 `SSDT_AUDIO`(v1, 无 `_DEP`)，不动 hive | **成功**：`ACPI\QCOM1A1B\1` 出现（258 s，偏慢） |
| aud2 | 绑 `qcsubsys` + 补齐 IPC0 传输参数 | **成功**：IPC0 Running；`1A1B` = `CM_PROB_FAILED_ADD`，`qcsubsys` 未起 |
| aud3 | + `_DEP`(v2) + 把同一驱动绑到 SSDD | **50 s 自动重启**（无探针）⇒ SSDD 绑定会 bugcheck |
| aud4 | v2 + 撤掉 SSDD 绑定 | **成功**；`1A1B` 消失；`1A1DC/1ADF/1A1E` 首次出现；IPC0 Running |
| aud5 | 同 aud4 再引导 | 成功；`1A1B` 仍不在；TFTP/PDSR 仍在 |
| aud6 | v3（去掉 `_DEP`）+ 实例键补 `ClassGUID/DeviceDesc/Mfg/Capabilities/ContainerID` | **177 s 无探针**（登录前卡死） |
| aud7 | 与 aud6 完全相同再引导 | **再次卡死**（USB 完全消失）⇒ 不是随机，是这套改动导致 |

### 37.5 当前阻塞与下一步（下次继续）

1. **卡死点定位**：`aud6/aud7` 的差异只有「实例键补了 `ClassGUID/DeviceDesc/Mfg/Capabilities/ContainerID`」。
   最可能是 PnP 因此在启动阶段真的去「安装/启动」`qcsubsys`，而驱动的 `AddDevice` 路径把机器挂死
   （与当年 BT 驱动「一绑就卡」同型）。⇒ 若继续，应改成**只补 `ClassGUID`**、或干脆不补，改用 WPP/ETL 抓
   `qcsubsys` 的失败码，而不是反复试。
2. **WPP 路线（建议下一轮首选）**：`qcsubsys` 用 `WppRecorder`，可用
   `wpr -start` + 复现 + `wpr -stop` 在开机后抓 ETL；或 `logman`。但需要机器能进桌面（当前会卡）。
3. **更稳的替代**：不要再让 `qcsubsys` 在启动阶段自动启动。把 `Services\qcsubsys` 的 `Start` 改成 3 且
   `Enum` 实例保持 `ConfigFlags=CONFIGFLAG_DISABLED(1)`，开机后用 `Enable-PnpDevice` 手动启动一次，
   这样即使驱动挂死也只影响那一次手动操作（可预期重启），不会毁掉每次启动。
4. **DSDT 之谜的真正解法**（若还要碰）：`_DEP` 能强行拉起 DSDT 设备，说明 acpi.sys 的实例化是**按依赖图**进行的。
   可以做一个「占位设备 + `_DEP={\_SB.ADSP}`」的 SSDT（已写好 `SSDT_AUDIO.asl` v4，115 B，未上机），
   目标是让**真正的 `\_SB.ADSP`（带 ADCM/AUCD 子节点）**出现，而不是我们自己复制的空节点。
   v4 尚未测试。
5. **恢复稳定态**：`/tmp/SYS.now`（aud5 结束时的 hive）是已验证能开机的；固件用 v3（无 `_DEP`，等价 aud1/aud2）。

### 37.6 证据文件

- `logs/aud1..aud7/probe.txt`（aud3/aud6/aud7 缺失 = 未进桌面）
- `/tmp/SYS.now`（aud5 结束时的 SYSTEM hive，可开机基线）
- `out/man2.sh`（手工装 `qcsubsys` + 修 IPC0 参数 + 可选 SSDD 绑定；支持 `BASEHIVE=`、`BIND_SSDD=1`）
- `out/aud1.sh`（只引导+收集，不动 hive）
- `Silicium-ACPI/Platforms/Xiaomi/odin/SSDT_AUDIO.asl`（当前 v4：占位设备 + `_DEP={\_SB.ADSP}`）

### 37.7 机器当前状态（01:55）— **需要一次长按电源**

- `aud7` 超时 340 s，`adb` / `fastboot` **完全没有设备** ⇒ 卡死在登录前，USB 栈也已无响应，
  自动回收手段全部无效（探针没跑到，看门狗没起来）。
- 磁盘上现有的就是「会卡死」的那套配置：hive 里 `Enum\ACPI\QCOM1A1B\1` 带
  `ClassGUID/DeviceDesc/Mfg/Capabilities/ContainerID` + `Service=qcsubsys`。
- 长按电源 → 会自动进 **TWRP**（`boot_a` 是 TWRP，这一点没变），然后执行：
  ```
  out/restore.sh rb1 out/uefi-odin-woa-RELEASE.img 340
  ```
  它做的事：还原 pristine BCD → 用 `/tmp/SYS.now`（aud5 已验证可开机）覆盖 SYSTEM →
  `delkey Enum\ACPI\QCOM1A1B`（去掉会卡死的绑定）→ 引导一次并回收探针，确认恢复。
  `Services\qcsubsys` 与类键 `{4d36e97d…}\0100` 保留（没有绑定就是惰性的）。

---

## 38. GPU（Adreno 660 / qcdxkm8350）— 2026-12-12 02:20–02:45

用户指示：**只要 Adreno 硬件加速**（明确否掉 Mesa 重写 / WARP 兜底）。本轮全部围绕
「把厂商 `qcdxkm8350.sys` 真正启动起来」，共 4 个上机轮次 + 大量离线静态分析。

### 38.1 结论（先看这里）

| 阶段 | 状态 | 证据 |
|---|---|---|
| 驱动文件/服务 | **已修好** | g1 起 `Code 39`（加载失败）消失 |
| KMD 装载 | **成功** | `Service=QCDX` 被 PnP 拉起，`EvtDeviceAdd` 被调用 |
| KMD `AddDevice` | **失败** | `CM_PROB_FAILED_ADD`（Code 31），`ProblemStatus = 0xC0000182` = `STATUS_DEVICE_CONFIGURATION_ERROR` |
| 3D/DX12 | 未达成 | 卡在上一行 |

### 38.2 g1：Code 39 的真因 = 服务指向一个已被删掉的 DriverStore 目录

`Services\QCDX\ImagePath` 一直是
`\SystemRoot\System32\DriverStore\FileRepository\surfaceduo2_dx.inf_arm64_0e3a23bb9db59a5a\qcdxkm8350.sys`，
而该目录在之前的清理里被删了（驱动本体还剩一份在 `System32\drivers\`）。
⇒ 这正是历史记录里的 `0xC000026C` / `Code 39` / `ProblemStatus=0xC0000034`(NAME_NOT_FOUND)。

`out/g1.sh` 做的事（**恢复出厂，而不是发明新配置**）：
1. 重建该 DriverStore 目录，推入 `qcdxkm8350.sys` + `qcdxkmbase*8350.bin`(base/_54/_75) +
   `qcdxkmsuc8350.mbn` + `qcvss8350.mbn` + `odin_a660_zap.mbn` + `SurfaceDuo2_dx.inf` + `.cat`
2. 类键 `{4d36e968}\0000` 的 `AcpiBaseFile`：`_54`（REV_1825 用）→ `qcdxkmbase8350.bin`（REV_000F 用）
3. 真实显示实例 `ACPI\VEN_QCOM&DEV_1A36&SUBSYS_AND08350&REV_000F\0`
   从 `odinKmdod`（KMDOD）改绑 `QCDX` / 类键 `0000`

结果：`Error / CM_PROB_FAILED_ADD`，没有崩溃，121 s 正常回 TWRP。

### 38.3 g2：SSDT 想用 `_DEP` 拉 SMMU（`QCOM1A09`）——没成功，但拿到了新事实

DSDT 里 `Device(GPU0)` 的 `_DEP` 是：
`{ MMU0, MMU1, IMM0, IMM1, PEP0, PMIC, PILC, RPEN, TREE, SCM0 }`，
其中 `MMU0/MMU1`（`_HID QCOM1A09`，APPS SMMU，`_CRS` 起始 0x15000000）
在 g1 探针里 **一个 PDO 都没有**。

于是新写 `Silicium-ACPI/.../odin/SSDT_GPU2.asl`（140 B AML，已确认进 FV：`ODINGPU`/`ODIN00AB` 各 1 处），
发布占位设备 `GPUD{_HID "ODIN00AB", _DEP={\_SB.MMU0,\_SB.MMU1}}`，为此把
`AcpiTables.inf` 里的 `SSDT_AUDIO.aml` 注释掉换成它。

结果：
- `ACPI\ODIN00AB\0` **确实枚举了**（探针 Enum 里可见，`CM_PROB_FAILED_INSTALL`，无驱动）⇒ SSDT 通道正常；
- 但 `QCOM1A09` **仍然 0 个实例** ⇒ `_DEP` 并不能把 DSDT 里的设备拉出 PDO（此前 TFTP/PDSR 那次是别的机制起作用）。
- 另：探针里 `ODIN00AB: 0 instance(s)` 是 PowerShell 计数写法的问题（`-like "ACPI\\$id*"` 转义），
  Enum dump 本身证明设备在。

### 38.4 g3：补齐「厂商安装形态」——仍然失败

- 把 `SurfaceDuo2_dx.inf` 还原成 `C:\Windows\INF\oem42.inf`、`.cat` 也放回 DriverStore 目录
- 实例 `DeviceDesc="Surface Duo 2 Adreno(TM) 660 GPU"`、`Mfg="Surface"`、`Capabilities=0x30`
- 类键加 `VgaCompatible=0`

结果：`FriendlyName` 已变成厂商名字，但 PnP 仍报
`DriverInfPath = display.inf`（设备当初是按 `_CLS` 兼容 ID 用 inbox 的 `display.inf` 装的），
`Problem` 仍是 `FAILED_ADD` / `0xC0000182`。

类键实读（探针新增 dump）：
```
[0000] inf=oem42.inf   desc=Surface Duo 2 Adreno(TM) 660 GPU  base=qcdxkmbase8350.bin
[0001] inf=display.inf desc=Microsoft Basic Display Adapter    base=
[0002] inf=oem42.inf   desc=Odin Display Only Adapter (KMDOD)  base=_54
```

### 38.5 g4：加日志通道——事件里什么都没有

探针新增 `DISPLAY / DXGK EVENTS`、`Microsoft-Windows-DxgKrnl/Operational|Diagnostic`、
`KERNEL-ACPI EVENTS`、`KERNEL-WDF EVENTS`。

结果：**全部为空**（System 里没有 Display/Dxgk 提供者的记录，ACPI/WDF 也没有）⇒
没有可用的系统侧痕迹。副作用：探针变重，本轮 319 s 才回（原来 ~120–140 s）。

### 38.6 静态分析（离线，都是硬结论）

1. `qcdxkm8350.sys` 里**没有** `AcpiBaseFile`、`_DSD`、`_DSM`、`qcom,`、任何 `QCOM1Axx` HID 字符串，
   ASCII 和 UTF-16 都查过 ⇒ 它**不按 HID 找子设备**，也**不读 AcpiBaseFile**
   （所以 38.2 的第 2 步对它其实无效，`.bin` 应该是给 UMD/扩展驱动用的）。
2. 它有的资源名字符串恰好是：`RESOURCE` / `MDP_REGS` / `DP_PHY_REGS` / `GFX_REGS` /
   `GFX_REG_CONT` / `GPU_PDC_REGS` / `GPU_PDC_SEQ_MEM` —— 即读 DSDT 的 `GPU0.RESI` 方法（17 条命名资源）再按序号索引 `_CRS`。
3. 逐条核对 `RESI` 序号 ↔ `_CRS` 描述符，**完全对得上** SM8350 的地址：
   MDP 0x0AE00000、DP_PHY 0x088E0000、GFX 0x03D00000、GPU_CONT 0x03D60000、
   PDC_SEQ 0x0B290000、PDC 0x0B490000、GMU 0x0AA00000，中断 0x73/0x375/0x36E/0x14C/0x14D/0xCE。
   ⇒ **不是「资源对不上」**，这张 ACPI 是照着 lahaina Windows 写的。
4. `0xC0000182` 在驱动里只有一个常量副本（文件偏移 `0x1BE2B1`），**没有任何 `adrp` 指向它**，
   也没有 `movz #0x182,lsl16` ⇒ 它是从一张 **状态映射表** 里取出来返回的，
   不是当场构造；也就是说失败点由某个下层/查表结果决定，静态定位不到。
5. 驱动导入：`ntoskrnl / HAL / ksecdd / WDFLDR`，**没有 Wpp/WppRecorder**，
   只有 `EtwRegister/EtwWrite` ⇒ 想拿内部日志得找到它注册的 ETW GUID（当前没有取得）。

### 38.7 新资产

| 文件 | 说明 |
|---|---|
| `out/g1.sh` | GPU 主线脚本（恢复 DriverStore + 类键 + 绑定 + 推包 + 收数据），`UMD=1` 可加推 UMD |
| `out/g3.sh` | g1 + 还原 `oem42.inf` + 厂商身份 + `VgaCompatible=0` |
| `Silicium-ACPI/.../odin/SSDT_GPU2.asl(.aml)` | 占位设备 `ODIN00AB`，验证过能枚举；`_DEP` 拉不动 SMMU |
| `out/uefi-odin-woa-G2.img` | 含 `SSDT_GPU2`（已去掉 `SSDT_AUDIO`）的固件，g2–g4 用的就是它 |
| `logs/g1..g4/probe.txt` | 四轮真机证据 |

### 38.8 下一步（按信息量排序）

1. **拿到 qcdxkm 自己的失败原因**：它注册了 ETW provider。可行路径是把它的 provider GUID
   从 `.rdata` 里挖出来（`EtwRegister` 的入参），在离线 hive 里建一个
   `Control\WMI\Autologger\<name>`（Start=1、Guid=…、FileName=C:\…\qcdx.etl），
   重启后用 `tracerpt` 转 XML 看事件 ID/参数。**不需要管理员、不需要改 BCD。**
2. 若拿不到 GUID：改用「二分资源」——用 SSDT 已经能发布同名 HID 设备，
   但 `_CRS` 由我们控制；可以先给一个**只有 GFX_REGS+中断**的最小 GPU 设备，
   看 `AddDevice` 的 ProblemStatus 是否变化（变化即证明它真的在校验资源集合）。
3. 已知前置依赖（要一起考虑）：`qcdxkmsuc8350.mbn` / `odin_a660_zap.mbn` 的认证链走
   PIL/SCM（`qcPILC`+`qcscm`+`QcTrEE` 都在跑），但 GPU 的 microcode 通常由 **qcsubsys/ADSP 链**
   加载；ADSP 那条线 `qcsubsys` 仍 `AddDevice` 失败（§37），所以即使 38.x 通了，
   3D 还可能在固件加载处再卡一次。
4. `SSDT_AUDIO.aml` 目前**被注释掉**（为了 g2 的单变量），下次做音频要记得放回。

### 38.9 追加静态发现（g4 之后，离线，全部可复现）

`qcdxkm8350.sys` 的 UTF-16 字符串表里有整套「运行时依赖」名字，逐一核对结果：

| 依赖 | 驱动里的名字 | 本机状态 |
|---|---|---|
| GPU microcode | `qcdxkmsuc8350.mbn` | **在**（`System32\drivers\`，2026-11-30 原始文件） |
| 面板驱动设备 | `\Device\paneldriver`、`ControlSet\Services\paneldriver`、`PanelDriver`、`PanelEdid`、`Miniport\PanelOverride` | **不存在**：hive 里 `paneldriver` 出现 0 次，drivers 目录无 panel* 文件 |
| PEP 回调对象 | `\Callback\PEPLTVRGFXRestrictionCB`、`\Callback\DriverQCSMEMIF`、`\Callback\BrightnessLevel#`、`\Callback\PowerState#`、`\Callback\FootswitchState` | `qcpep8350.sys` 里只有 `DriverQCSMEMIF` 和 `FootswitchState` 两个名字；`PEPLTVRGFXRestrictionCB`/`BrightnessLevel#` **qcpep 里没有** |
| UEFI 显示信息 | `UEFIDisplayInfo` / `sUEFIDisplayInfo` + 导入 `ExGetFirmwareEnvironmentVariable` | 未验证（需要内核侧读 UEFI 变量） |
| 调试/追踪 | `[Qualcomm Display Diagnostic Log Buffer]`、`qcdxkmd_adddevice_mem_fail`、`qcdxkmd_startdevice_failed`、`qcdxkmd_blackscreen`、`QDSS`（`services\qcqdss\Parameters`、`QdssTrace.bin`） | 驱动用 `EtwRegister/EtwWrite`（无 WPP），provider GUID 尚未挖出 |
| 固件标识 | 实例 `Device Parameters` 里已有 `VideoID`/`AOCID`/`FirmwareIdentified` | 说明 dxgkrnl 曾经接触过该设备（KMDOD 时期写的） |

⇒ 下一轮最值得做的两件事（都不需要管理员）：
1. **挖 ETW provider GUID**（`EtwRegister` 的第一个入参在 `.rdata`；找到后写一个 Autologger 键，
   重启后直接 `strings` ETL 就能看到 `qcdxkmd_*` 是哪一个 tag 触发 —— 这是唯一能直接告诉我们
   `AddDevice` 为什么失败的手段）。
2. **补 `paneldriver`**：如果 qcdxkm 在 `CreateDevice` 时就要求 `\Device\paneldriver` 存在，
   缺它正好会得到 `STATUS_DEVICE_CONFIGURATION_ERROR`。要先确认 Duo 2 上它是哪个组件
   （可能在 `SurfaceDuo2_dxext_mtp8350.inf` 里，或在另一个 Qualcomm 包里）。
### 39. g6 结果 + 离线硬结论（2026-12-12 02:45–03:00）

#### 39.1 g6（真机日志）
`logs/g6/probe.txt`、`logs/g6/providers.txt`（162 轮，162 s 回 TWRP，无崩溃）。

- 主设备仍是 `Error / CM_PROB_FAILED_ADD`；**把 `AcpiExtFile`/`AcpiBaseFile` 写到实例键 +
  `Device Parameters` 没有任何变化**（⇒ 失败点不在“读不到这两个值”）。
- 新发现：Enum 里多了一个 **`ACPI\QCOM1A36\1`**（Status=Unknown，FriendlyName 同一串），
  也绑着 `Service=QCDX`。它是 ACPI 用纯 HID 形式产生的第二条实例，暂按“幽灵实例”处理。
- `ACPI\QCOM1AD0\2&DABA3FF&0`（Class=System）也是 `CM_PROB_FAILED_ADD`，
  内核 PnP 219 报 `WUDFRd 加载失败 0xC0000365`。查 DSDT：`1AD0 = \_SB.WLDS`（WLAN 服务节点），
  **与 GPU 无关**，之前怀疑它是“面板代理设备”是错的。
- **SMMU 不是问题**：`VEN_QCOM&DEV_1A09&SUBSYS_MTP08350&REV_0002\0/\1` 两个实例都在，
  `svc=qcsmmu`，类键 `{4d36e97d}\0049/\0050`。⇒ 之前“SMMU 设备没枚举”的假设作废。
- 类键现状（g6 实读）：`[0000] inf=oem42.inf desc=Surface Duo 2 Adreno(TM) 660 GPU base=qcdxkmbase8350.bin`
  `InfSection=QCDX_Inst_Base.NT`；实例 `DriverInfPath=display.inf`、`Service=QCDX`。
- `logman query providers` 全表里**没有**任何 `QCDX/Adreno/qcdisp` 条目
  （= TDH 只列 manifest provider，运行期 `EtwRegister` 的 provider 不会出现）⇒ g6 这条路线本身无效。

#### 39.2 厂商包里到底有没有 paneldriver / qcdispproxy / bridgedriver
把 `drivers/zeta-2611/SurfaceDuo-Drivers-v2611.73-Desktop-Zeta.7z`（892 MB，1560 文件）全表列过：

- `paneldriver.sys` / `qcdispproxy.sys` / `bridgedriver.sys`：**整个包里 0 个**，
  本地 `drivers/zeta`（2404.03 解包）也没有，`win11-work/qc8350-drivers`（BASE_MINIMAL+EXTRA）也没有。
- 包里有的是：`SDPDriver.sys`（=`SurfaceOemPanel`，只匹配 `ACPI\MSHW0160`，Duo 1 的 OEM 面板）、
  `SurfacePanel.inf`（Monitor 类）、`SampleDisplay.sys`（KMDOD 示例）、
  `SurfaceDisplayConfiguratorService.exe/.inf`（用户态服务）。
- 结构上最接近的“第二条 INF”是 `SurfaceDuo2_dxext_mtp8350.inf`（Extension 类），
  它的全部内容是：`AcpiExtFile=%13%\qcdxkmext8350_AND.bin`、`DISPLAY\DisableMDPBLT=1`、
  `DISPLAY\DisableRotator=0`、`DISPLAY\DisableExternal=0`、`Miniport\DISPLAY\Config\PanelCfg1Brightness{Min,Max}Luminance`
  —— **原来我们漏了 `DISPLAY\Disable*` 三个值**，g7 起补上。
- 结论：`paneldriver/qcdispproxy/bridgedriver` 属于**高通 compute（8cx/X Elite）显示栈**，
  Duo 2 这份 Zeta 包里根本没有；没有二进制就无法“补”，这条假设先挂起，
  **不要再花轮次去装它们**。

#### 39.3 两种 INF 都核对过，都没有 `Include=` / `Needs=`
`SurfaceDuo2_dx.inf`（2021，Duo2 用）和 `Drivers/Graphics/DXKM/qcdx8350.inf`（2026-11-22，QC8350 通用）
结构完全一样：`AddService=QCDX`、`ServiceBinary=%13%\qcdxkm8350.sys`、`AddReg=QCDX_SoftwareDeviceSettings,
QCDX_MftRegistration,QCDX_AcpiConfig`、`AddProperty=WDTFSOCDeviceCategory`。
两者对我们的 `REV_000F` 都落到 `QCDX_Inst_Base` → `qcdxkmbase8350.bin`（=我们现在的配置）。
⇒ 换 INF 不会改变行为。

#### 39.4 驱动自己读 UEFI 变量 `UEFIDisplayInfo`（新硬结论，反汇编可复现）
`qcdxkm8350.sys` 0xdc440 处的函数：

```
ldr  x8,[x8,#0x2b0]      ; ExGetFirmwareEnvironmentVariable
mov  x4,#0               ; attributes
mov  x3,sp               ; &size (=0x78 先写进去)
add  x2,sp,#0x28         ; buffer
add  x1,sp,#0x18         ; &VendorGuid  (就地 mov/strb 拼出来的)
add  x0,sp,#8            ; &UNICODE_STRING "UEFIDisplayInfo"
blr  x8
cbnz w0,#fail            ; 失败→打 tag 0x253 后返回
ldr  w1,[sp]; cmp w1,#0x78; b.ne fail   ; 必须正好 0x78 字节
```

- 变量名 UTF-16：`UEFIDisplayInfo`（0x16a4b8 / 0x3c5438）。
- VendorGuid 是就地拼的：Data1 来自文字池 0xdc600(`dea94290` LE)，Data2=0x23dc，Data3=0x4a38，
  Data4=96 FB 7A DE D0 80 51 6A ⇒ **`{9042A9DE-23DC-4A38-96FB-7ADED080516A}` = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID**。
- 成功时它把 buf+0x10/+0x28/+0x30/+0x38/+0x4c 五个 dword 抄进全局（0x271000 段），失败时全 0。
- **唯一调用点** 0xae3e0（显示初始化函数），且该函数失败时只打 tag 0xba 不返回错误
  ⇒ `UEFIDisplayInfo` 缺失**大概率不是** `AddDevice` 的直接返回值来源，但会让面板时序/分辨率全 0，
  仍可能在后面引发配置错误。Mu-Silicium（含 MsGraphicsPkg）**没有任何**写这个变量的代码（grep 0 命中）。
- 影响：这是可补的（Windows 侧 SYSTEM 用 `SetFirmwareEnvironmentVariableEx` 就能写，或改
  `SimpleFbDxe` 在 ExitBootServices 前写），但**先要确认它是不是真卡点**，否则白做。

#### 39.5 ETW provider GUID：静态挖不到，改用“全量候选 Autologger”
- `EtwRegister` 的 IAT 槽 = 0x16c508；全 `.text/PAGE` 都没有 `adrp+ldr` 直呼（导入调用走
  `adrp+add; ldar x9,[x8]; blr x9` 的 retpoline 形式，且大量在 .pdata 之外），
  按“块内追踪 + 分支清空”的严格扫描只归出 2 个 `adrp;ldr;br` 桩（0xbd98 / 0x31470），
  **都不是真调用点**。
- 退而求其次：把驱动里“被代码以地址方式引用”的 GUID 常量全部抓出来（`.rdata/.data` 16 字节窗、
  variant 位合法、8 字节对齐、被 `adrp+add` 或字面池引用）⇒ **162 个候选**（g7 起 + Kernel-PnP = 163）。
- g7 做法：一个 Autologger 会话 `QcdxTrace`，把这 163 个 GUID 全部注册成 provider 子键
  （`Enabled=1`、`EnableLevel=255`、`LoggerName=QcdxTrace`；**故意不写 MatchAnyKeyword**，
  因为该值必须是 REG_QWORD，写错类型会静默过滤掉所有事件；缺省 = 不过滤）。
  会话 schema 完全照抄本机 inbox 的 `EventLog-System` / `WdiContextLog`：
  `Start=1`、`BufferSize=0x20`、`MaximumBuffers=0x20`、`FileMax=3`、
  `LogFileMode=0x1282`（circular+delay-open+add-header）、`MaxFileSize=8`(MB)、
  `FileName=%SystemRoot%\System32\LogFiles\WMI\qcdx.etl`。
- 未注册的 GUID 是 no-op，所以 163 个一起开是安全的；驱动自己的 provider 一旦命中就会写出
  `qcdxkmd_adddevice_mem_fail` / `qcdxkmd_startdevice_failed` / `qcdxkmd_blackscreen` 这些 tag。

#### 39.6 新增/修改文件
- `out/g7.sh`（= g6 + `DISPLAY\Disable*` 三值 + Autologger 163 个 provider + 收 `qcdx.etl`）
- `out/g7-guids.txt`（163 行，候选 GUID）
- `tools/etlscan.py`（在 ETL 里找 ASCII/UTF-16 的 tag 关键字）

#### 39.7 若 g7 的 ETL 是空的 —— 下一批候选（按性价比）
1. `UEFIDisplayInfo` 真机补写（SYSTEM + `SetFirmwareEnvironmentVariableEx`，0x78 字节全 0 先试，
   只要 status 从 0xC0000182 变成别的就说明这条路有效）。
2. 用 `newdev.dll!UpdateDriverForPlugAndPlayDevicesW` 让 PnP **真正按 oem42.inf 装一遍**
   （现在实例是 `DriverInfPath=display.inf`，是我们手改注册表硬绑的；inbox display.inf 的
   `AddReg` 与厂商 INF 不同，理论上可能留了不一致的实例键）。
3. `DISPLAY\DisableMDPBLT/DisableRotator/DisableExternal` 已补，观察是否有变化。

---

### 40. AddDevice 失败点定位（g8 结论 + 静态反汇编，2026-12-12 03:00）

#### 40.1 重要更正：ProblemStatus 是 0xC0000001，不是 0xC0000182
`logs/g8/probe.txt`（真机）：
```
ACPI\VEN_QCOM&DEV_1A36&SUBSYS_AND08350&REV_000F\0
 Status/Problem : Error / CM_PROB_FAILED_ADD
 ProblemStatus 3221225473  = 0xC0000001 = STATUS_UNSUCCESSFUL
 DriverVersion 10.0.26100.1 / Provider Microsoft / DriverInfPath display.inf
 MatchingDeviceId ACPI\CLS_0003&SUBCLS_0000   <-- 只是 compatible id 的残留记录
 Service QCDX
```
之前台账里的 `0xC0000182 STATUS_DEVICE_CONFIGURATION_ERROR` 是错的，作废。
第二条 `ACPI\QCOM1A36\1` 是 `CM_PROB_PHANTOM` 幽灵实例（真机确认），不影响。

#### 40.2 g7/g8 的 ETW 路线彻底失败（结论）
- g8：`logs/g8/qcdx.etl.001` 只有 **131072 B**（一个缓冲区头），`etlscan` 只扫到
  `QcdxTrace`、文件路径、`_RpeClientInitInternal` 一条内核串 —— **没有任何驱动事件**。
- 结论：驱动自己的 trace 不是常规 ETW manifest provider（`0x107b8` 很可能写的是驱动内
  环形缓冲/`EvtLog*` 内存日志），继续挖 GUID 收益为零。**ETW 路线关闭**。
- 驱动里可读到的 QDSS 落盘路径（`\DosDevices\C:\data\users\public\documents\QdssTrace.bin`）
  在当前镜像上不存在，说明 QDSS 输出没被启用。

#### 40.3 DxgkDdiAddDevice 的确切位置与结构（反汇编）
- `DriverEntry` 汇编在 `0x155988`，`WdfVersionBind` 之后调用 `0x131b8`：
  先 `0x156330(DrvObj, RegPath, &DRIVER_INITIALIZATION_DATA)`（内部即 `DxgkInitialize`
  的动态封装：它按 `Version` 0xF003 校验接口版本），再 `WdfDriverCreate`。
- `DRIVER_INITIALIZATION_DATA`（栈上 0x510 字节，Version=0xF003）：
  - `+0x00` Version = 0xF003
  - `+0x08` **DxgkDdiAddDevice  = 0x317a30**  ← 本次失败点
  - `+0x10` DxgkDdiStartDevice = 0x317d10（5 个参数，确认是 StartDevice）
- `DxgkDdiAddDevice`（0x317a30）只做 5 件事：
  1. `ExAllocatePoolWithTag(0x200, 0x4ad8, tag)` 分配 miniport 上下文；
  2. `KeInitializeMutex(ctx+0x4468)`；
  3. `IoRegisterDeviceInterface(PDO, &GUID_DISPLAY_ADAPTER, NULL, &sym)` → **失败被忽略**（返回 0）；
  4. `IoSetDeviceInterfaceState(&sym, TRUE)` → **失败被忽略**；
  5. 依次调用三个初始化步骤，任何一个失败 ⇒ `w19 = 0xC0000001` 返回：
     - `0x2e4a28(ctx, 0)`  → 载入 `AcpiBaseFile`
     - `0x2e4a28(ctx, 1)`  → 载入 `AcpiExtFile`
     - `0x2e5228(ctx)`     → PEP 接口 + 固件 GPMD
  ⇒ 所以 0xC0000001 只可能来自这三个函数之一（AddDevice 自己不会产生别的错误码）。

#### 40.4 步骤 1/2：`0x2e4a28(ctx, phase)` = 载入固件 blob
- phase 0 读注册表值 `AcpiBaseFile`，phase 1 读 `AcpiExtFile`（`ZwQueryValueKey`，REG_SZ）。
- **值不存在（0xC0000034 STATUS_OBJECT_NAME_NOT_FOUND）直接失败**（trace 0x117b）。
- 之后 `IoQueryFullDriverPath(DriverObject)` 取 `.sys` 全路径，再用小工具 `0x2e4998`
  （**从字符串尾部往前找第 N 个 `\`**）截掉文件名得到目录：
  - phase 0 用 N=1（最后一个 `\`）→ 目录；
  - phase 1 用 N=2（倒数第二个 `\`）→ 说明它期望 `AcpiExtFile` 里**带一段相对子路径**，
    与主 INF 里 `AcpiBaseFile = qcdxkmbase8350.bin`（裸名）/ 扩展 INF 里
    `AcpiExtFile = %13%\qcdxkmext8350_AND.bin` 的写法对应。
- 真机注册表（`/tmp/SYS.g9.hive` 离线读，2026-12-12 03:04）：
  - 类键 `{4d36e968}\0000`：`AcpiBaseFile=qcdxkmbase8350.bin`、`AcpiExtFile=C:\Windows\System32\drivers\qcdxkmext8350_AND.bin`
  - 实例 `Device Parameters`：同上两条
  - 实例：`Service=QCDX`、`ServiceOld=qcdxkm8350`、`Driver={4d36e968}\0000`
- 目录里需要的文件**两处都在**（真机 ls 确认）：
  `DriverStore\FileRepository\surfaceduo2_dx.inf_arm64_0e3a23bb9db59a5a\` 和
  `System32\drivers\` 都有 `qcdxkmbase8350.bin`、`qcdxkmbase8350_54/_75.bin`、
  `qcdxkmext8350_AND.bin`、`qcdxkmsuc8350.mbn`、`qcvss8350.mbn`、`odin_a660_zap.mbn`。

#### 40.5 步骤 3：`0x2e5228(ctx)` = 向 Qualcomm PEP 要“显卡电源接口”
反汇编要点（这是本轮最大的发现）：
1. `IoGetDeviceObjectPointer(L"\\Device\\QCOM_PEPDriver", 0x1F01FF, ...)`
   —— 打不开就失败（trace 0x12da）。
2. 构造 `IRP_MJ_PNP / IRP_MN_QUERY_INTERFACE`：
   - `InterfaceType = {09195DAE-6BD7-4A9C-8F3B-C835873D4DAE}`（在 `.rdata` 0x1e3b40）
   - `Size = 0x30`，`Version = 2`
3. 成功后从返回的 INTERFACE 结构里取 `+0x28` 的函数指针并调用（参数：GPMD 表 + 2 个输出 dword）。
4. 调用的入参是**从两个固件 blob 里解析出来的表**：
   头部 `[0]=数据偏移, [4]=魔数 0x80807070, [8]==1, [0xC]=条目数, [0x10]=stride`，
   逐条目比较 4 字节 tag，匹配的 tag 是 **`"GPMD"`**（`.rdata` 0x3c4900，ASCII）。
- 该函数所有失败都折叠成 0xC0000001，所以 AddDevice 才只报 STATUS_UNSUCCESSFUL。
- 已确认 `qcpep8350.sys`（DriverStore: `qcpep.wp8350.inf_arm64_197487082d8e6200`，
  服务 `qcpep` Start=0 Group=Base）**实现了这个 GUID**（文件内 0x1abe18 处有同一 GUID 字节），
  且它确实会创建 `\Device\QCOM_PEPDriver` + `\DosDevices\QCOM_PEPDriver`（UTF-16 串确认）。
  `qcpep` 在 odin 上绑定了 40 个 ACPI 设备（`svc=qcpep`，cfg=0），应属正常加载。

#### 40.6 旁证：base 固件是“芯片版本相关”的
`SurfaceDuo2_dx.inf` 的机型段：
```
REV_1827 -> QCDX_Inst_Base_75 (AcpiBaseFile=qcdxkmbase8350_75.bin)
REV_1825 / REV_1804 -> QCDX_Inst_Base_54 (…_54.bin)
REV_1800/1807/1810/1823/其它 -> QCDX_Inst_Base (qcdxkmbase8350.bin)
```
odin 的 ACPI 暴露 `REV_000F`（Mu-Silicium 的 DSDT 写法），所以落到通用 blob；
如果 PEP 回调校验 GPMD 里的电源域，则“版本不对的 blob”也可能是步骤 3 的失败原因之一。
`qcdxkmbase8350_{54,71,75}.bin` 已在两处目录里，换值只需改注册表。

#### 40.7 本轮新增工具/文件
- `tools/a64.py` / `tools/a64x.py`（按 VA 反汇编 + 自动把 `adrp/add` 解析成内联 UTF-16 串、把 IAT 槽解析成 API 名）
- `tools/imp.py`（导入表 → IAT VA→API 名）
- `tools/ustr.py`
- `kmd/pepprobe/`（`pepprobe.c` + `build.sh`，test-sign → `odinpepprobe.sys`）：
  一次性诊断驱动，独立重放上面三步并写 `C:\Windows\pepprobe.log`
- `out/g9.sh`（g8 + 建 `pepprobe` 服务(Start=3) + 推 `odinpepprobe.sys` + 清日志 + 收日志 +
  `Miniport\PanelOverride\Width/Height=1080/2400` + Autologger `Start=0` 关闭）
- `out/probe.ps1` 新增 `PEPPROBE (kernel one-shot)` 段：`sc start pepprobe` → 读 `pepprobe.log` → 写进 probe.txt

---

## 41. 2026-12-12 03:20–03:40  g12→g16：AddDevice 三步全部复现成功，失败点收缩到 PEP 回调

### 41.1 必须先纠正的两条旧结论（作废）

1. **§40 里「`DxgkDdiAddDevice` = RVA `0x317a30`，它在 `DRIVER_INITIALIZATION_DATA` +0x08」这个定位仍然成立，
   但“`qcdxkm8350.sys` 静态导入 dxgkrnl”是错的。**
   实测导入表（`tools/imp.py`）：`ntoskrnl.exe` 154、`ksecdd.sys` 12、`HAL.dll` 3、**`WDFLDR.SYS` 4
   （`WdfVersionBind/Unbind/BindClass/UnbindClass`）**，**没有 `dxgkrnl.sys`，也没有 delay-import、没有导出表**。
   ⇒ 它是 **KMDF 客户端 + dxgkrnl 的 WDF class extension（CX）** 模型：
   - `DriverEntry`(RVA `0x155950`) → `0x155988` → `WdfVersionBind`(thunk `0x1565d4`) →
     `0x155cb8`/`0x155b70`（`WdfVersionBindClass` 循环，`WDF_CLASS_BIND_INFO.Size=0x28`）→ `0x131b8`（读 `Miniport\*` 配置）
   - `0x1561a0`：**自己 `ZwLoadDriver("DXGKRNL")`**（期望 `0xC000010E` = 已加载）→
     `IoGetDeviceObjectPointer(L"\\Device\\DxgKrnl")`，10×50 ms 重试；失败则 `0x1562c0` 把 dxgkrnl `ZwUnloadDriver` 掉
   - 只有拿到 `\Device\DxgKrnl` 才继续 ⇒ 这也解释了为什么 `.text 0x1585c8` 处有 `\Device\DxgKrnl` 和
     `\Registry\...\Services\DXGKrnl` 两个 UTF-16 串。
2. **「QCDX 服务 Stopped ⇒ DriverEntry 失败」是错的。** 见 41.2。

### 41.2 真机实测（g15 `logs/g15/pepprobe.log`，本探针自己调 `ZwLoadDriver`）

```
lt_qcdx_sys            = 0x00000000   (文件在：\SystemRoot\System32\DriverStore\...\qcdxkm8350.sys, 0x3156C8 B)
lt_dxgkrnl_dev_before  = 0x00000000   (\Device\DxgKrnl 已存在)
lt_load_DXGKRNL        = 0xC000010E   STATUS_IMAGE_ALREADY_LOADED（预期）
lt_load_QCDX           = 0x00000000   ★ DriverEntry 成功
```
⇒ **`qcdxkm8350.sys` 的 DriverEntry 完全正常**（KMDF 初始化 + CX 绑定 + 读 `Miniport` 配置都过了）。
PnP 侧 `QCDX` 显示 `Stopped` 只是因为 **AddDevice 失败后 PnP 把驱动卸载了**，不能拿来当“没加载”的证据。

### 41.3 三步复现结果（g12/g13/g15 一致）

```
IoGetDeviceObjectPointer(\Device\QCOM_PEPDriver) = 0     pep_devobj 每次不同
QI size=0x30 ver=2                                      = 0
  ctx (iface+0x08) = 0
  iface+0x20 = 0x…05E0      iface+0x28 = 0x…0A10     ← 驱动实际调用的是 +0x28
base_dirstore / base_sysdrv = 0   (0x1E09F B)
ext_dirstore  / ext_sysdrv  = 0   (0x28C30 B)
```
GPMD 解析（复刻 `0x2e5228` 的循环）：base `0x34/0x80807070/1/11/0xC` → 1 个 `GPMD`（`+0x160F2`）；
ext 同头 → 1 个 `GPMD`（`+0x20D71`）⇒ `array[0]=2`，`array[1..2]` 指向两个包里 `GPMD` 段。
**g15 崩机原因是我自己的 bug**：调了 `iface+0x20`（`iface.Fn5`）而不是驱动用的 `+0x28`（`iface.Fn6`），
传参不匹配 → bugcheck（无 dump、重启回 TWRP，NTFS 上新建的日志目录项也丢了）。
已在 v5 探针修正为 `iface.Fn6`。

### 41.4 其它确认项

- `Control\DeviceClasses\{dbe4373d-3c81-40cb-ace4-e0e5d05f0c9f}`（= `.rdata 0x1e2f40` 的
  `IoRegisterDeviceInterface` GUID）下**已有** `##?#ACPI#VEN_QCOM&DEV_1A36&SUBSYS_AND08350&REV_000F#0#…`
  和 `##?#ACPI#QCOM1A36#1#…` ⇒ AddDevice 至少跑到过 `IoSetDeviceInterfaceState`，失败点确实在其后的三步内。
- AddDevice 读固件文件名的键是 **`IoOpenDeviceRegistryKey(PDO, 2 /*PLUGPLAY_REGKEY_DRIVER*/, 1, &h)`**
  （`0x30a3f8`，模式 `w3=4`），即实例的 **`Device Parameters`**；实测该键两个值都在
  （`AcpiBaseFile=qcdxkmbase8350.bin`、`AcpiExtFile=C:\Windows\System32\drivers\qcdxkmext8350_AND.bin`）。
  `0x30ace8` 只接受 `REG_SZ(1)` / `REG_MULTI_SZ(7)`；值不存在（`0xC0000034`）立即失败。
- PnP 启动驱动**不经过 SCM**，所以 `System` 日志里永远不会有 `7000 QCDX`；
  g13 抓到的 250 条 SCM/PnP 事件里确实没有 QCDX 记录，此路（事件日志）已彻底关闭。
- `qcdx.etl.001` 仍是 131072 B 空缓冲（ETW 路线维持关闭）。

### 41.5 下一轮（g16）判据

- `g_call_fn28 = 0` ⇒ 三步全过，AddDevice 不可能返回 `0xC0000001`，问题必在 dxgkrnl CX 侧
  （WDDM 版本/`\Device\DxgKrnl` 注册），要转去查 CX 的版本协商。
- `g_call_fn28 = 0xC0000001`（或其它负值）⇒ **PEP 的 Gfx GPMD provision 就是失败点**，
  接着查 qcpep 该回调的入参要求（`+0x28`，RVA 低 16 位 `0x0A10`）和 blob 里 `GPMD` 段内容是否匹配 odin。
- 崩机（无日志）⇒ 该回调在我们的合成上下文（`ctx=NULL`）里不可调用，说明它依赖 PEP 客户端状态，
  需要改成“在 PnP 真实 AddDevice 里观察”而不是自己重放。

## 42. 2026-12-12 03:20–04:05  g17→g22：诊断补丁法收敛失败点——**AddDevice 本体全通**，失败点移到 AddDevice 之后

### 42.1 结论（真机实测，按时间顺序）

| round | 改动 | 真机结果 | 结论 |
|---|---|---|---|
| g17/g18 | v6 探针（`LoadTest` 开/关 A/B） | 日志停在 `t30`，随后硬复位 | **放弃「外部重放 PEP」路线**：合成上下文里调 `iface+0x28` 会让机器硬复位，拿不到返回码 |
| g19 | 给真 `qcdxkm8350.sys` 打 5 处状态码补丁（`diagpatch.py`），`ImagePath` 指向 `qcdxkm8350.diag.sys` | `CM_PROB_UNSIGNED_DRIVER` / `ProblemStatus=0xC0000428`＋CI `3004` | **证明了 PnP 确实按我们改的 `ImagePath` 加载文件**，且 CI 会校验它；只是当时推的是**未签名**的 diag 文件 |
| g20 | 同上，但换成**已用 `odin_cert` 签名**的 diag | `CM_PROB_FAILED_ADD` / `ProblemStatus=0xC0000182`；本会话 CI **无** `3004` | 签名生效，驱动真的跑起来了；`0xC0000182` = `STATUS_DEVICE_CONFIGURATION_ERROR` |
| g21 | 增补丁 **S**：在 `DxgkDdiAddDevice` 的**成功出口**强制返回 `0xFFF0FFFF` | `ProblemStatus=0xFFF0FFFF` | **决定性**：base/ext blob 载入 → PEP QI → `iface+0x28` → GPMD 解析/数组分配**全部成功**，`DxgkDdiAddDevice` 本体无问题 |
| g22 | 去掉 S，改在 `DxgkDdiStartDevice`(`0x317d10`) 入口打标记 `0xFFF4FFFF` | 仍是 `0xC0000182`，**标记未出现** | PnP **从未走到 START**；失败发生在 `EvtDeviceAdd` 内部、且在我们 DDI 返回成功**之后** |

⇒ 现在的问题不是 qcdx 的初始化逻辑，而是 **dxgkrnl（WDDM CX）在 AddDevice 之后自己返回 `0xC0000182`**。

### 42.2 `0xC0000182` 不是两边驱动产生的（静态扫描，已排除）

- `qcdxkm8350.sys`：全文件只有 1 处 `.rdata` 非对齐字节巧合，**无代码物化**。
- `qcpep8350.sys`（从设备 `/Windows/System32/DriverStore/.../qcpep.wp8350.inf_arm64_197487082d8e6200/` 拉回）：**零命中**。
- `dxgkrnl.sys`（4 882 872 B，26100 版）只有 **2 处真正返回**：
  - `0x1c1f00`（函数 `0x1c1da0`，`ldr w0,#0x1c20a0`）
  - `0x31ac14`（函数 `0x31a360`，`ldr w0,#0x31afc8`，唯一调用者 `0x2bc230`，按 GUID 分发的 private-data 路径）
  两者都**不像** AddDevice 路径，故 `0xC0000182` 更可能是 dxgkrnl **从某个子调用传播**来的。

### 42.3 新增/更新的工具

| 工具 | 作用 |
|---|---|
| `tools/diagpatch.py` | 现支持 `--no-s`（去成功出口补丁）、`--startdev`（`DxgkDdiStartDevice` 入口 `mov w0,#tag; ret`）；补丁表 B/E/I/Q/M/**C/O/S/T** |
| `tools/pecode.py` | 通用 ARM64 PE 常量扫描（`movz+movk` 物化点 + 字面量+dump 段表） |
| `tools/pexref.py` | 通用 `adrp/add|ldr` 与 `ldr wN,#literal` 交叉引用 |
| `tools/pedis.py` | 通用 ARM64 PE 指定 VA 反汇编 |
| `tools/pefn.py` | RVA → `.pdata` 函数区间（+ 最近导出名） |
| `tools/statcode.py` | 针对 `qcdxkm8350.sys` 的常量扫描（`pecode.py` 的前身） |

### 42.4 诊断补丁状态码对照（`out/odin-gpu-pkg/qcdxkm8350.diag.sys`）

| 码 | 站点 | 含义 |
|---|---|---|
| `0xFFFEFFFF` | B `0x317bf0` | base blob 载入失败 |
| `0xFFFDFFFF` | E `0x317c18` | ext blob 载入失败 |
| `0xFFFCFFFF` | I `0x2e5354` | `IoBuildSynchronousFsdRequest` 返回 NULL |
| `0xFFFBFFFF` | Q `0x2e5688` | QI 成功但接口被判无效（Size>0x30 或 `+0x28`==NULL） |
| `0xFFFAFFFF` | M `0x2e56e0` | GPMD 数组分配失败 |
| `0xFFF8FFFF` | O `0x2e52e0` | `IoGetDeviceObjectPointer(\Device\QCOM_PEPDriver)` 失败 |
| `0xFFF7FFFF` | C `0x2e55b4` | PEP 接口函数（`iface+0x28`）返回负值 |
| `0xFFF0FFFF` | S `0x317c44` | **AddDevice 本体已走到成功出口** |
| `0xFFF4FFFF` | T `0x317d10` | `DxgkDdiStartDevice` 被调用（g22 未出现） |

### 42.5 运维细节（务必保留）

- **签名**：`osslsigncode sign -certs kmd/pepprobe/odin_cert.pem -key kmd/pepprobe/odin_key.pem -h sha2 -ph -n "odin gpu diag" -in <patch后> -out <signed>`，然后 `verify -CAfile` 必须 `Succeeded`。**g19 的教训：推未签名文件 → `0xC0000428`**。
- **新建文件在硬复位后会丢目录项**：`probe.txt`/`pepprobe.log` 一律在 TWRP 里先 `: > file` 预创建，PowerShell 侧用 `Set-Content -Value ''` 原地截断、`Out-File -Append` 逐行写。
- **`pnputil /restart-device` 在探针里无效**：探针由「公用启动文件夹」以普通用户登录运行，`拒绝访问`（这也是 `sc start pepprobe` 报 5 的原因）。**每轮的真机 attempt 来自开机时 PnP 自动启动显示设备**，能稳定拿到一次 `EvtDeviceAdd`。
- `probe.ps1` 的 `W` 是逐行 `Out-File -Append`，硬复位也能保住已写内容。

### 42.6 g23 方向

1. 抓 `Microsoft-Windows-DxgKrnl-Admin` / `-Operational` 通道（g22 里我写错了名字，用了 `/` 而非 `-`，所以是空的）。
2. 抓 GPU 实例的 **资源**（`Win32_PnPAllocatedResource`、`DEVPKEY_Device_LogConf`）——验证 dxgkrnl 在 AddDevice 里拿到的 MMIO/IRQ 是否合理。
3. 若 dxgkrnl 日志仍无信息，再考虑「全 DDI 入口打同一个标记」的二分：若标记出现 ⇒ EvtDeviceAdd 里确实还调了某个 DDI；若仍是 `0xC0000182` ⇒ dxgkrnl 内部校验失败，需要按它的日志/资源假设逐个排除。

---

## 43. g23–g28：0xC0000182 归因到 dxgkrnl 内部

### 43.1 轮次结果

| round | 改动 | 真机结果 | 结论 |
|---|---|---|---|
| g23 | `probe.ps1` 内联 dxgkrnl 日志段（写法有误） | **Windows 未完成启动**（96 s 回 TWRP；`boots.log` 无新行；`System.evtx` 无新事件） | 该轮无数据；早期启动 flake |
| g24 | 诊断拆到独立子进程 `out/probe2.ps1` | 正常启动 197 s；`DevNodeStatus=0x01802400`（含 `DN_DRIVER_LOADED`）、`InstallState=0`、`LogConf=none`；`DxgKrnl-Admin`/`-Operational` 两通道仍空 | 日志路线无输出 |
| g25 | `tools/dditrap.py` 把 DDI 表 slot 2–39 全改成 `mov w0,#-0xAFFFF; ret` | 仍 `0xC0000182` | AddDevice 之后 dxgkrnl 不调这些 DDI |
| g26 | 扩到 71 个 `pacibsp` 入口（slot 2–106） | 仍 `0xC0000182` | 同上：**EvtDeviceAdd 里不再调用任何 KMD DDI** |
| g27 | `--minimal`（AddDevice 换桩：`*ctx=PDO; return 0`）+ `--startdev` | **Windows 未完成启动**（51 s 回 TWRP；`probe.txt` 0 字节；`boots.log`/`System.evtx` 无新事件）；等待脚本 `task-24161` EXIT=1 | 无数据。但桩仍导致早期启动失败，说明 **AddDevice 返回后确有 dxgkrnl 代码使用这个上下文** |
| g28 | 只做静态分析（无真机） | — | 见下 |

**flake 判据**（务必沿用）：`adb` 在 60 s 内回到 `recovery` + `/mnt/win/Users/Public/woa-diag/probe.txt` 为 0 字节 + `boots.log` 无新行 + `System.evtx` mtime 未变 ⇒ Windows 根本没完成启动，不是探针脚本的问题。

### 43.2 反汇编确认：AddDevice 是**成功**返回的

`DxgkDdiAddDevice`（RVA `0x317a30`–`0x317cf0`，`PAGE` 段）真实控制流：

1. `bl 0x9c28` 分配 0x4ad8 字节上下文 → `x20`；失败返回 `0xC0000017`（`ldr w19,#0x317cfc`）。
2. `*MiniportDeviceContext = x20`（`str x20,[x19]`，`x19`=第二参数）。
3. `0x317b68` 调 **`IoRegisterDeviceInterface`**（GUID 在 `0x1e2f40`，返回 UNICODE_STRING 在 `sp+0x10`）；失败 → **`mov w19,#0` + 日志 + 跳到出口（即返回 STATUS_SUCCESS）**。
4. `0x317ba4` 调 **`IoSetDeviceInterfaceState(name, TRUE)`**；失败同样返回成功。
5. `0x2e4a28(ctx,0)` base blob、`0x2e4a28(ctx,1)` ext blob（B/E 补丁点）。
6. `0x2e5228(ctx)` PEP+GMPD（I/Q/M/C/O 补丁点）。
7. `0x317c38` `tbz w19,#0x1f` → 成功分支 `0x317c44`（`mov w8,#4`，写 `[ctx+0x2e8]=4` 阶段标记）→ `0x317c5c` → `0x317cd8` `mov w0,w19` → `ret`。

⇒ **w19 = 步骤 6 的返回值且 bit31=0**，AddDevice 返回成功。§42 的 S 结论（`0xFFF0FFFF` 出现在 `0x317c44`）成立，且「dxgkrnl 在 AddDevice 返回成功后才失败」这个前提是可靠的。

### 43.3 dxgkrnl 里 `0xC0000182` 只有 **4** 个字面量出口

全镜像扫描 `82 01 00 C0`：

| 字面量 | 所属函数 | 调用链 / 到达方式 |
|---|---|---|
| `0xfacb0` | `0xf95a8` | `0xe36b0`（无直接调用者）→ `0xf7f10` → `0xf8864` → `0xf95a8` |
| `0x1c20a0` | `0x1c1da0` | 无 `bl` 调用者（纯函数指针/回调）；校验一个 `{size≤8, count≤1, 版本对}` 列表 |
| `0x1f10e8` | `0x1f0b98` | **`0x1edb10`(EvtDeviceAdd) → `0x1eef50` → `0x1f9538` → `0x1f9858` → `0x1f0b98`** |
| `0x31afc8` | `0x31a360` | 唯一调用者 `0x2bc230`（按 GUID 分发的 private-data 路径） |

**dxgkrnl 的 EvtDeviceAdd = RVA `0x1edb10`**（0x1ec8 字节，无直接 `bl` 调用者 ⇒ 由 `DriverExtension->AddDevice` 注册）。特征：`IoCreateDevice(DeviceType=0x23 FILE_DEVICE_VIDEO)`（`0x1ee1c8`）+ `IoAttachDeviceToDeviceStack`（`0x1ee274`），并先按设备类别选扩展大小 `{0x1f0,type4}` / `{0xb20,type3}` / `{0x1900,type2}`，写入 `[ext+0x10]/[ext+0x14]`；`type` 必须 ∈{2,3}（`0x1ee2c4`）。

`type==2`（扩展 0x1900，完整适配器）分支在 `0x1eef50` 调 `0x1f9538`；`0x1f0b98` 入口即把 `0xC0000182` 装入 `x21` 当默认失败码，并在下列条件直接返回它：

- `[[[ext+0x18]+0x40]+0x28]+0x1c < 0x6000`（若 `[ext+0x464]` 等于某常量则门槛为 `0x8000`）；
- `[ext+0xa9d]`/`[ext+0xa9c]`/`[ext+0x1e1]`/`[ext+0xa9e]`/`[ext+0x486]` 任一非 0。

成功路径会把一段以 `.` 分隔的字符串切成 **4 段**（形如 `29.0.3360.7700`），逐段 `RtlIntegerToUnicodeString` 后拼装。

> 结论：最可能是这条「完整适配器 + 版本/能力门槛」校验返回了 `0xC0000182`，但它读的是 **dxgkrnl 自己收集的数据**，KMD 侧无法直接改。**尚未证实**是这 4 个出口中的哪一个。

### 43.4 已排除的两个候选

1. **资源缺失**：`probe2` 的 GPU 中断列表 = `115 / 885 / 878 / 332 / 333 / 206`，与 `DSDT.dsl` 中 `_SB.GPU0._CRS`（`ABUF`，`0x89 0x06` 扩展中断 6 条）一一对应 ⇒ MMIO/IRQ 都已分配。
2. **装错驱动**：`Enum\ACPI\VEN_QCOM&DEV_1A36&SUBSYS_AND08350&REV_000F\0` 的 `Driver={4d36e968-...}\0000`，class 键 0000 = `oem42.inf` / `InfSection=QCDX_Inst_Base.NT` / `Service=QCDX` / `DeviceDesc=Surface Duo 2 Adreno(TM) 660 GPU`（来自 INF）。探针报的 `DriverInfPath=display.inf`、`DriverVersion=10.0.26100.1` 是 `Enum\...\Properties` 里的**旧缓存属性**，不是真实绑定；`MatchingDeviceId=ACPI\CLS_0003&SUBCLS_0000` 同源。
   - 另有 `ACPI\QCOM1A36\1` = `CM_PROB_PHANTOM`（旧实例，无害）。

### 43.5 待验证（g28 的四个候选口径）

1. **PEP 之外的静默失败**：AddDevice 的两步 `IoRegisterDeviceInterface` / `IoSetDeviceInterfaceState` 失败时会**返回成功**。把 `0x317b70`、`0x317bb0` 的 `mov w19,#0` 改成不同标记，一次开机即可判定（1 个变量）。
2. **`type` 分支**：若实际走 `type==3`（扩展 0xb20）则不经过 `0x1f0b98`，需换目标函数。
3. **在内存里给 dxgkrnl 打点**：`kmd/pepprobe/build.sh` 已有可用的 ARM64 WDK 26100 + clang + lld-link + osslsigncode 工具链，可以写一个只改 RAM（不改磁盘文件、不重签任何文件）的诊断驱动，把上述 4 个出口的默认失败码分别改成不同标记，一次开机定位。**需用户明确同意**（这是对受保护系统二进制做运行时打点）。
4. **换驱动包**：`29.0.3360.7700`（2021-11，WDDM 3.0 时代）跑在 `26100.4343`（WDDM 3.2）上；若门槛校验读的是版本，换一个 24H2 时代的 8350 包直接解决。

---

## 44. Mesa 路线（llvmpipe ARM64）—— 实测跑通

用户指令：`还是用mesa吧`（2026-12-12 09:12），放弃继续攻 qcdx / dxgkrnl。

### 44.1 结论（真机日志实测）

**Mesa 26.3.2 ARM64 llvmpipe 在 odin / WoA 26100 上完全可用**，WGL 与 EGL 双路径都通，并且能真正光栅化。

m5 原始输出（`logs/m5/mesa-probe.txt`，898 B）：

```
dir: C:\mesa\llvmpipe
--- WGL ---
opengl32.dll: loaded
wgl/gl exports: ctx=1 make=1 getString=1
ChoosePixelFormat: 87
SetPixelFormat: 1
wglCreateContext: 1
wglMakeCurrent: 1
GL_VENDOR: Mesa
GL_RENDERER: llvmpipe (LLVM 23.1.7, 128 bits)
GL_VERSION: 4.6 (Compatibility Profile) Mesa 26.3.2
GLSL: 4.60
GL_MAX_TEXTURE_SIZE: 16384
GL_NUM_EXTENSIONS: 312
--- EGL ---
EGL 1.4  vendor: Mesa Project
  apis: OpenGL OpenGL_ES
pbuffer: 1956bbf30e0
context: current
EGL-GL_RENDERER: llvmpipe (LLVM 23.1.7, 128 bits)
EGL-GL_VERSION: 4.6 (Compatibility Profile) Mesa 26.3.2
EGL-GLSL: 4.60
render: cleared rgba=33,66,99,ff  (want 33,66,99,ff)
glGetError: 0x0
```

关键点：
- **GL 4.6 Compatibility / GLSL 4.60 / 312 扩展**（系统自带 `System32\opengl32.dll` 只有 GDI Generic **1.1**）。
- `glClear` + `glReadPixels` 返回 **精确的 33,66,99,ff**，`glGetError=0` ⇒ 不只是建了 context，是真的跑了 llvmpipe 的 JIT 光栅化。
- WGL 用 `GetDC(0)`（屏幕 DC）+ Mesa 自己的 `wglChoosePixelFormat`/`wglSetPixelFormat` 就够，**不需要建窗口**。这对后续无窗口场景（服务、批处理）很有利。
- 硬件仍是 CPU：`llvmpipe` = LLVM JIT 软件光栅化，**没有任何 GPU 加速**。

### 44.2 资源与来源

| 项 | 内容 |
|---|---|
| 来源 | `github.com/mmozeiko/build-mesa` release **26.3.2**（2026-12-10），llvmpipe / lavapipe 两种 arm64 包 |
| 官方 mesa-dist-win | **不发 ARM64**，所以只能用这份第三方构建 |
| `out/mesa/llvmpipe/` | `opengl32.dll` 55.6 MB、`libEGL.dll` 55.6 MB、`libGLESv2.dll` 144 KB、`libGLESv1_CM.dll` 120 KB，全 `PE32+ AArch64` |
| `out/mesa/lavapipe/` | `vulkan_lvp.dll` 52.9 MB + `lvp_icd.aarch64.json`（**尚未上机**） |
| 依赖 | 只用系统 DLL：`ADVAPI32/GDI32/KERNEL32/SHELL32/USER32/api-ms-win-core-synch-l1-2-0/ntdll/ole32` ⇒ **零分发负担** |
| 设备落点 | `C:\mesa\llvmpipe\`（4 个 DLL + `glprobe.exe` 同目录 ⇒ `LoadLibraryW` 按 exe 目录解析成功） |

### 44.3 探针与工具链（无 ARM64 user-mode import lib 也能编 exe）

本机 `/tmp/wdk` 里**没有** `um/arm64/*.lib`，所以用 `.def` + `lld-link /lib` 自造：

- `kmd/mesa/kernel32.def`：LoadLibraryW / GetProcAddress / GetModuleFileNameW / CreateFileA / WriteFile / CloseHandle / GetLastError / ExitProcess
- `kmd/mesa/user32.def`：GetDC / ReleaseDC
- `kmd/mesa/gdi32.def`：ChoosePixelFormat / SetPixelFormat
- `kmd/mesa/build.sh`：`lld-link /lib /machine:arm64` ×3 → `clang -target aarch64-pc-windows-msvc -ffreestanding -fno-builtin -fno-stack-protector` → `lld-link /entry:main /nodefaultlib`
- 产物 `glprobe.exe` **15872 B**，只依赖 kernel32/user32/gdi32 —— 这就是「不装 CRT 也能跑的最小 WoA exe」模板。

`glprobe2.c` 双路径设计：`WGL`（普通 app 会走的路）+ `EGL pbuffer`（真光栅化验证），每步 `flush()` 追加写 `C:\mesa\mesa-probe.txt` 与 `C:\Users\Public\woa-diag\mesa.txt`。

### 44.4 Mesa Windows 的行为细节（踩过的坑）

1. **`eglGetPlatformDisplayEXT` 不存在** ⇒ `EGL_PLATFORM_SURFACELESS_MESA` 不可用；但 **`eglGetDisplay(0)` 默认 display 可用**（Mesa 的 WGL/GDI 后端）。
2. **`glGetString` 不在 `libEGL.dll` 导出表里**：必须从 `opengl32.dll` 取，或用 `eglGetProcAddress`。m4 报的 `glGetString missing` 是探针 bug，不是 Mesa 缺陷。
3. **`opengl32.dll` 不在 KnownDLLs** ⇒ app-local 覆盖有效（放 exe 同目录即可）。**`System32\opengl32.dll` 属 WRP，不可替换**。
4. Mesa 的 `opengl32.dll` 自带完整 `wgl*` 导出（`wglChoosePixelFormat`/`wglSetPixelFormat`/`wglCreateContext`/`wglMakeCurrent`/`wglGetProcAddress`…），**优先用它的而不是 gdi32 的**，走的就是它自己的 pixel-format 表。
5. `wchar_t` 的 `GetModuleFileNameW` 返回长度包含 NUL，截目录时 `wdir[n]` 才是终止符所在位置。

### 44.5 轮次记录（全部真机实测）

| round | 改动 | 结果 | 判读 |
|---|---|---|---|
| m1 | 只推 Mesa + glprobe | 50 s 回 TWRP，日志 0 B | g27 的 `--minimal` 桩驱动仍在 `Services\QCDX ImagePath` ⇒ Windows 根本没起来 |
| m2 | `ImagePath` 指回 DriverStore、删 diag 桩 | 192 s 正常启动；`libEGL.dll: LOAD FAILED` `0x7E` | `ERROR_MOD_NOT_FOUND`：exe 在 `C:\mesa`、DLL 在 `C:\mesa\llvmpipe` |
| m3 | exe 移到 DLL 旁、修 `ImagePath` 首字符 | 142 s 回来；`mesa-probe.txt` 0 B | 加载成功但探针不 flush，无法定位；且与 GPU 探针/`pnputil` 并发 |
| m4 | 每步 flush、关 GPU 探针、前台跑、60 s 看门狗 | 132 s **自重启回来**；403 B | EGL 1.4 全通；`glGetString missing` = 探针 bug |
| **m5** | `glprobe2.exe`（15872 B，双路径 + 真光栅化） | 142 s 自重启回来；**898 B** | **WGL + EGL 双通，GL 4.6 / GLSL 4.60，`rgba=33,66,99,ff` 精确匹配** |

三个错误码坑（都是脚本/探针笔误，不是 Mesa 或驱动问题）：
- `0x7E` `ERROR_MOD_NOT_FOUND`：`LoadLibraryW` 按 **exe 目录**找依赖。
- `0x7C`/`0xC0000033` `STATUS_OBJECT_NAME_INVALID`：`ImagePath` 首字符写成 `/` 而非 `\`。
- `0xC0000001` `STATUS_UNSUCCESSFUL`：m3 整机约 70 s 后硬复位，`System.evtx` 只有 1074/SlideToShutDown、无 1001 bugcheck。

### 44.6 边界（必须对用户说清）

- **Mesa 没有 WDDM 内核驱动** ⇒ 不产生 DXGI adapter，**不会给 D3D11/D3D12 带来任何加速**，也**不能修复 qcdx**。
- `ROOT\BasicRender`（WARP）本就存在且 `ConfigFlags=0` ⇒ **D3D 软件渲染本来就有**，Mesa 的主要增益是 **OpenGL 4.x**（当前只有 GDI Generic 1.1）。
- 因此 DXVK / vkd3d-on-lavapipe 在多数场景**不会比 WARP 快**（两条都是 CPU，llvmpipe 还要多一层翻译）。

### 44.7 下一步

1. **Vulkan（lavapipe）上机**：推 `vulkan_lvp.dll` + `lvp_icd.aarch64.json` 到 `C:\mesa\lavapipe\`，写 `vkprobe.exe` 直接调 `vk_icdGetInstanceProcAddr`（绕过 loader），报 `vkEnumeratePhysicalDevices` / `VkPhysicalDeviceProperties`。据此决定 DXVK/vkd3d 是否值得做。
2. **接实际应用（真正的交付价值）**：per-app 把 `opengl32.dll` + `libEGL.dll` + `libGLESv2.dll` 复制到目标 exe 同目录。系统级不可行（WRP）。
3. **清理**：恢复 `woaprobe.off` → `woaprobe.cmd`（或明确永久停用）；删 `C:\mesa\glprobe.exe`（旧位置）、`C:\mesa\round.txt`、Startup 里的 `mesaprobe.cmd`；以及 §43 末尾列的历史清理项（`C:\woa-drv`、`C:\woa-re`、`oem36/45.inf`、`oem42.inf` 保留…）。

---

## 45. Mesa 窗口路径打通（m6–m9）

### 45.1 最终状态（真机实测）

**Mesa 26.3.2 ARM64 已经是一个可用的 OpenGL 4.6 运行时**：能在真窗口里绘图、双缓冲上屏、60 秒内上屏 **1877 帧**（640×480，≈31 fps），`rc=0` 正常退出。

m9 原始日志（`logs/m9/gl-demo.txt`）：

```
===== Mesa windowed GL demo =====
dir: C:\mesa\llvmpipe
opengl32.dll: loaded
RegisterClassW: 49460
CreateWindowExW: 0x50032
window ChoosePixelFormat: 87  SetPixelFormat: 1
wglCreateContext: 0x1  wglMakeCurrent: 1
GL_RENDERER: llvmpipe (LLVM 23.1.7, 128 bits)
GL_VERSION: 4.6 (Compatibility Profile) Mesa 26.3.2
gl entry points: begin=7fff69e04f80 rotate=7fff69e08790 readPixels=7fff69e084a0 swapBuffers=7fff69da7490
frames presented: 1877
bg rgb: 0,0,0
non-bg pixels: 275184 / 307200
wrote C:\mesa\gl-demo.ppm
glGetError: 0x0
===== done =====
```

`gl-batch.txt`：`batch-start` / `demo-start` / **`rc=0`**。

读回的帧（PPM → PNG，`odin-mesa-gl-demo.png`）：深蓝底 `#1a1f2e`（= 0.10/0.12/0.18 量化值）+ Gouraud 渐变三角形（红/绿/蓝三顶点插值），右侧与底部黑边是**窗口客户区小于 640×480 外框**导致（标题栏/边框占用），不是渲染错误。占色统计：`1a1f2e` 199920 px、黑 32016 px、其余为三角形渐变。

⇒ **窗口 DC + 双缓冲 + `SwapBuffers` 全通**，真应用路径无遗留问题。

### 45.2 m6：Vulkan（lavapipe）也通

`logs/m6/vk-probe.txt`：

```
vulkan_lvp.dll: loaded
vk_icdGetInstanceProcAddr: 0x7ff8fb0d7cf0
instance apiVersion: 1.4.363
vkCreateInstance: 0            inst=0x216e010b060
physical devices: 1
apiVersion: 1.4.363   driverVersion: 26.3.2
vendorID: 0x10005     deviceID: 0x0     deviceType: 4 (cpu)
deviceName: llvmpipe (LLVM 23.1.7, 128 bits)
queue families: 1     qf[0] flags=0x7 count=2
memory types: 1  heaps: 1  total: 7378 MiB
vkCreateDevice: 0      dev=0x216e0178260
vkGetDeviceQueue: 0x216e0179c58
vkDeviceWaitIdle: 0
```

探针直接调 `vk_icdGetInstanceProcAddr`（**不需要 Vulkan loader**），所以 `C:\mesa\lavapipe\` 这一套是自洽可用的。`vulkan_lvp.dll` 52.9 MB，`lvp_icd.aarch64.json` 仅 142 B（`api_version 1.4.363`，`library_path .\vulkan_lvp.dll`）。

### 45.3 m7/m8 的失败与真因（重要教训）

| round | 现象 | 真因 |
|---|---|---|
| m7 | `gl-demo.txt` 0 B、无 PPM、**无崩溃事件**、180 s 看门狗 `shutdown.exe`（System 1074 @ 00:19:27）救回 | 进程起不来 |
| m8 | 同上，但批处理留下了 `batch-start`/`demo-start`、**没有 `rc=`** ⇒ 进程活着不返回 | 同上 |

**真因：`GetModuleHandleW` 被我写进了 `user32.def`**，于是 exe 的导入表出现 `user32!GetModuleHandleW`。真机 `user32.dll`（1040 个导出）**没有**这个符号（它在 `kernel32.dll`，1685 个导出里）。加载器解析失败 → **弹硬错误框**（控制台程序也一样弹框，不是写 stderr）→ 进程一直存活、一行业务代码都不执行、cmd 卡在等它、WER 也没有 1000 事件。这解释了全部症状。

判定手段（可复用）：把真机 `System32\{user32,kernel32,gdi32}.dll` 拉下来，解析导出表比对导入表 —— 新工具 `tools/implcheck.py`：

```
$ python3 tools/implcheck.py kmd/mesa/gldemo.exe /tmp/sysdll
gdi32.dll: 2 imports, 0 unresolved
kernel32.dll: 11 imports, 0 unresolved
user32.dll: 13 imports, 0 unresolved
OK - every import resolves
```

**以后每个自造 import-lib 的 exe，编译后必须过一遍 `implcheck.py` 再上机。**

附带发现（风险，需持续注意）：m7 那次启动 Windows 做了 NTFS 自愈（System 事件 130/55：修复 `$I30` 索引项 `LOG`/`LOG.old`、`\System Volume Information`），是 TWRP 侧 ntfs-3g 反复读写造成。此后已改成不在 TWRP 里 `chmod`、严格 `sync → umount → fsck -n`。

### 45.4 交付物（主机侧）

| 文件 | 说明 |
|---|---|
| `kmd/mesa/gldemo.c` | 窗口 GL 演示（RegisterClass→CreateWindow→WGL→1677 帧→ReadPixels→PPM），无 CRT |
| `kmd/mesa/vkprobe.c` | 直连 ICD 的 Vulkan 探针（instance→device→queue→mem props） |
| `kmd/mesa/glprobe2.c` | WGL + EGL pbuffer 双路径能力探针 |
| `kmd/mesa/build.sh` / `build-vk.sh` / `build-demo.sh` | `.def` → `lld-link /lib` → `clang -target aarch64-pc-windows-msvc -ffreestanding` → `lld-link /entry:main /nodefaultlib` |
| `kmd/mesa/{kernel32,user32,gdi32}.def` | 自造 import lib 定义（**函数归哪个 DLL 必须核对**） |
| `tools/implcheck.py` | 导入表 vs 真机 DLL 导出表校验（防 m7 那类事故） |
| `tools/glattach.sh` | 把 4 个 Mesa DLL 装进某个应用目录（per-app 生效），支持 `--remove` |
| `out/gl1.sh` / `out/gl2.sh` / `out/vk1.sh` / `out/mesa4.sh` | 各轮上机流水线（推包→改 Startup→`fastboot boot`→等回归→收结果） |

### 45.5 设备当前状态

- `C:\mesa\llvmpipe\`：`opengl32.dll` / `libEGL.dll` / `libGLESv2.dll` / `libGLESv1_CM.dll` + `gldemo.exe`（可手动双击再跑一次，**手动运行不会重启**）+ `glprobe.exe`
- `C:\mesa\lavapipe\`：`vulkan_lvp.dll` + `lvp_icd.aarch64.json` + `vkprobe.exe`
- Startup 目录已清空，只剩 `desktop.ini` 与 **`woaprobe.off`**（GPU 探针保持停用 —— qcdx 路线已放弃，恢复它只会在每次开机多写一堆日志）
- `Services\QCDX ImagePath` 仍指向 DriverStore 原厂驱动；GPU 设备仍 `CM_PROB_FAILED_ADD`（`0xC0000001`），这对 Mesa 无影响

### 45.6 边界（结论）

- Mesa 提供 **OpenGL 4.6 / GLSL 4.60 / GLES / OpenGL ES**（`libGLESv2` 已在）与 **Vulkan 1.4（lavapipe）**，全部是 **CPU（llvmpipe，LLVM 23 JIT）**。
- **没有 WDDM 内核驱动 ⇒ 不产生 DXGI adapter ⇒ D3D11/D3D12 不加速**，也不修复 qcdx。系统里 WARP 本来就在，D3D 软件渲染不缺。
- 真实增益：把 OpenGL 从 `GDI Generic 1.1` 抬到 **4.6**；以及给需要 Vulkan 的软件一个**可用但慢**的实现。
- 性能参考：640×480 三角形 + 每帧 `SwapBuffers` 经 GDI 上屏 ≈ **31 fps**。上屏 blit 本身就可能是瓶颈；纯离屏渲染会更快。

---

## 46. Core Profile + 着色器 + 性能（m10–m11）

### 46.1 结论（真机实测）

**Mesa 在 odin 上不只是能画 fixed-function 三角形，Core Profile 3.3 + GLSL 330 + VAO/VBO 也全部跑通** —— 这就是真应用（浏览器渲染器、Blender、游戏引擎）走的那条路径。

m11 原始日志（`logs/m11/glcore.txt`，1220 B）：

```
bootstrap context: 0x1
bootstrap make current: 1
wglGetProcAddress: 0x7ffa62e77430
wglCreateContextAttribsARB: 0x7ffa62e7e690
core 3.3 context: 0x2
core context is current
GL_VENDOR: Mesa
GL_RENDERER: llvmpipe (LLVM 23.1.7, 128 bits)
GL_VERSION: 4.6 (Core Profile) Mesa 26.3.2
GLSL: 4.60
context profile mask: 0x1  (1=core, 2=compat)
VS compile: 1        FS(gradient) compile: 1     FS(uniform) compile: 1
program(gradient) link: 1                        program(uniform) link: 1
VAO=1 VBO=1
attrib locations: aPos=0 aCol=1
uColor uniform location: 0
TEST3 uniform quad rgba=51,102,153,255  expect 51,102,153,255  PASS
TEST4 gradient at x=256 rgba=191,0,0,255   cpu expects r=191.125  PASS (+-1)
bench 1024x768: 300 frames in 500 ms -> 600.000 fps, 235.930 Mpix total, 471.859 Mpix/s
bench 640x360:  300 frames in 172 ms -> 1744.186 fps, 69.120 Mpix total, 401.860 Mpix/s
glGetError: 0x0
```

`glc-batch.txt`：`batch-start` / `rc=0`。

两项定量校验：
- **uniform 通路**：着色器输出 `vec4(0.2,0.4,0.6,1)`，读回 `51,102,153,255` —— 与 `0.2×255/0.4×255/0.6×255` 逐一精确相符。
- **顶点属性插值**：左侧红→右侧黑的渐变，在 x=256 处读回 `r=191`，CPU 端同一公式算出 `191.125` ⇒ 误差 0.125，落在 ±1 量化内。

视觉证据（`logs/m11/glcore.png`，从 back buffer 读回）：左蓝→右红对角渐变，正是 `putquad(..., b0=1, r1=1)` 设定的颜色；顶部/右侧黑边是**客户区小于 1024×768 外框**（标题栏与边框），不是渲染错误。

### 46.2 性能数字（同一台机器，llvmpipe 多线程，CPU 填充率）

| 分辨率 | 300 帧耗时 | fps | 填充率 |
|---|---|---|---|
| 1024×768 | 500 ms | 600 | **471.9 Mpix/s** |
| 640×360 | 172 ms | 1744 | **401.9 Mpix/s** |

说明与口径：
- 每帧 = `glClear` + 一个全屏 quad + 简单 uniform 片元着色器，**不含** `SwapBuffers` 上屏开销（上屏单独测过：m9 的 640×480 带 GDI 呈现约 **31 fps**）。
- `GetTickCount64` 粒度约 15.6 ms，对 500 ms/172 ms 的总量误差约 3%/9%，所以这两个数字按「量级」看，不要当精确值。
- 由此可推断真应用的性能瓶颈顺序：**先看呈现（GDI blit ≈31 fps 上限）→ 再看分辨率 × 着色器复杂度**。要跑满帧必须避开 `SwapBuffers` 走窗口，或降低分辨率。

### 46.3 m10 崩溃与真因（又一个必须记住的坑）

| round | 现象 | 真因 |
|---|---|---|
| m10 | `rc=-1073741819`（`0xC0000005`），日志停在 `wglCreateContextAttribsARB: 0x…` 之后 | **无 current context 就调用 `wglCreateContextAttribsARB`** ⇒ Mesa 内部 dispatch 表为空 ⇒ 空指针解引用 |
| m11 | `rc=0`，全绿 | 改成标准两段式引导 |

**WGL 扩展函数的正确调用顺序**（真应用和 Mesa 都要求）：

```
wglCreateContext(hdc)            -> 临时兼容上下文
wglMakeCurrent(hdc, tmp)         -> 必须：扩展入口点此时才有效
wglGetProcAddress("wglCreateContextAttribsARB")
wglCreateContextAttribsARB(...)  -> core 3.3 上下文
wglMakeCurrent(hdc, core)        -> 切换
wglDeleteContext(tmp)
```

同理，**所有 GL 2.0+ 函数指针都必须在此之后**通过 `wglGetProcAddress` 取（GL 1.1 那批才在 `opengl32.dll` 导出表里）。

另一个细节：core profile 下不能用 `glBegin`/`glVertex3f`；顶点属性位置由链接器分配，**必须用 `glGetAttribLocation` 查询**，不能假设 0/1（本机实测恰好是 aPos=0、aCol=1，但不能依赖）。

### 46.4 清理（本轮已做，真机确认）

| 项目 | 处理 |
|---|---|
| `C:\woa-re`（613 MB，含 `winpe.wim`） | **已删** |
| `C:\woa-drv`（13 MB，audio/subsys/ipcrouter 等暂存） | **已删** |
| `C:\setup\gpu`、`C:\setup\gpu2`（qcdx 试验包，271 MB） | **已删**（`setup` 从 287 MB → 15 MB） |
| `C:\mesa\*.ppm`、`glc-out.txt`、`round.txt` | **已删**（保留小体积 txt 日志） |
| Startup 里的 `glcore.cmd`、`woaprobe.off` | **已删**（Startup 现在只剩 `desktop.ini`，不会再自动重启） |
| `System32\drivers\odinpepprobe.sys`、`Windows\pepprobe.log` | **已删**（服务 `pepprobe` 本身 `Start=4` 已禁用，键保留无害） |
| `HKLM\...\Run` 的 `woabt/woadrv/woadirty/woaprobe` | 复查：**已不存在**，Run 键只剩 `SecurityHealth` |
| 磁盘 | 25 GB → **24 GB used**，可用 184 GB |

**有意保留**（说明理由，不要再问）：
- `Services\QCDX` + `QCDXTEST`（`Start=3`）与 DriverStore 原厂驱动 —— 设备绑定仍指向它，删了会把 GPU 设备变成未知设备；`QCDXTEST` 是空壳服务，永不启动，留着无害。
- `Services\odinKmdod`（`Start=3`，我们的 KMDOD 显示驱动）—— **可能承担当前显示输出，删了有黑屏风险**，不动。
- `Services\odintouch`（触摸屏）—— 必留。
- Autologger `QCDXKMD`/`QcdxTrace` —— `Start=0`（关闭），不产生负载。
- `System32\drivers\qcdxkm8350.sys`、`qcdxkmbase8350*.bin` 等（约 6.7 MB）—— 我们早期放在这里的副本，实际加载走 DriverStore；体积小，留作回滚参考。
- `Windows\INF\oem4.inf`、`oem40–oem45.inf` —— 驱动包索引，删除会留下 DriverStore 孤儿，**收益极小风险不小**，不动。

### 46.5 设备当前状态

- 设备在 TWRP；Windows 分区已 `umount`，`fsck.ntfs -n` 通过（含 alternate boot sector OK）。
- `C:\mesa\llvmpipe\`：`opengl32.dll`/`libEGL.dll`/`libGLESv2.dll`/`libGLESv1_CM.dll` + `glprobe.exe`/`gldemo.exe`/`glcore.exe`（三个都可手动双击自测，手动运行不会重启）
- `C:\mesa\lavapipe\`：`vulkan_lvp.dll` + `lvp_icd.aarch64.json` + `vkprobe.exe`
- Startup 空；不会有任何自动执行脚本。

### 46.6 Mesa 路线到此已完成的全部验证

| 能力 | 状态 | 证据 |
|---|---|---|
| DLL 加载 / EGL 1.4 初始化 | ✅ | m4 |
| EGL pbuffer 离屏光栅化（像素精确） | ✅ | m5 `33,66,99,ff` |
| WGL 屏幕 DC + 兼容上下文 4.6 | ✅ | m5 |
| 真窗口 + 双缓冲 + SwapBuffers 上屏 | ✅ | m9 1877 帧 / 60 s |
| Vulkan 1.4（lavapipe）instance→device→queue | ✅ | m6 |
| Core Profile 3.3 + GLSL 330 + VAO/VBO | ✅ | m11 |
| uniform 与顶点插值数值正确性 | ✅ | m11 PASS |
| 吞吐量 | ✅ | 472 Mpix/s @1024×768 |
| 系统级替换 `System32\opengl32.dll` | ❌ 不可行（WRP） | — |
| D3D11/D3D12 加速 | ❌ 无 WDDM 内核驱动 | — |

---

## 47. 路线 A（换驱动包）—— 结论：供应链不存在，已排除

用户选择 A（换 WDDM 3.1/3.2 时代的 Adreno 660 驱动包）。实测结论：**拿不到更新的内核驱动，A 无法成立**。

### 47.1 供应链核查（三项独立证据）

1. **最新的社区包内核二进制与 2021 版完全相同**

   | 来源 | `qcdxkm8350.sys` sha256 |
   |---|---|
   | `SurfaceDuo-Drivers-v2404.03-Desktop-Zeta`（我们现用） | `0ae47706882d4504e850d5afc41d12681270d27a25044b13a19c87f575b36e1d` |
   | `SurfaceDuo-Drivers-v2611.73-Desktop-Zeta`（24H2 时代，892 MB） | `0ae47706882d4504e850d5afc41d12681270d27a25044b13a19c87f575b36e1d` |

   两包 INF 的 `DriverVer` 也都是 `11/23/2021, 29.0.3360.7700` ⇒ Qualcomm 从 2021 年起**没有再发布过 SM8350 的 WDDM 内核驱动**。

2. **WOA-Project/Qualcomm-Reference-Drivers 没有 8350 图形包**
   仓库平台目录只有 `7180 / 7280 / 8180 / 8280 / 8380 ...`，无 8350。

3. **Microsoft Update Catalog 查不到**
   `Adreno 660` / `Qualcomm Adreno` / `qcdxkm8350` / `Qualcomm Display ARM64` 全部返回 `We did not find any results`。这类驱动只通过 OEM 定向 WU 分发，不进公共目录。

### 47.2 仍做了一个有意义的 A/B（m12）：替换整个图形负载

2611.73 包里内核 `.sys` 相同，但**其它全变**：

| 文件 | 2404.03 | 2611.73 |
|---|---|---|
| `qcdxkm8350.sys` | 3233480 | **相同** |
| `qcdxkmbase8350.bin`（KMD 固件） | 123039 | **126487** |
| `qcdxkmbase8350_71.bin` | 无 | **新增**（INF 实际引用的就是 `_71`，不是我们一直放的 `_75`） |
| `qcdxkmsuc8350.mbn` | 14264 | 14264 但**内容不同** |
| `qcvss8350.mbn` | 2031604 | **2031460** |
| `qcdx11/12*um8350.dll`（UM D3D11/12） | 8 个 | **全部更新** |
| `qcdx*sd*.dll`、`qcdx*compiler8350.dll`、`qcvidenc*`、`qchdcpumd8350.dll` | — | **全部更新** |

m12 操作：按 INF 的 **32 个规范文件名**重建 `surfaceduo2_dx.inf_arm64_0e3a23bb9db59a5a`（保留 `SurfaceDuo2_dx.inf` / `.cat` / 我们自己的 `odin_a660_zap.mbn`），彻底清掉历次实验留下的污染（见 47.3），然后开机读取 PnP 状态。

**结果（真机，`logs/m12/gpu-code.txt`）**：

```
Status : Error   Problem : CM_PROB_FAILED_ADD
FriendlyName : Surface Duo 2 Adreno(TM) 660 GPU
InstanceId   : ACPI\VEN_QCOM&DEV_1A36&SUBSYS_AND08350&REV_000F\0
```

同机 `Qualcomm(R) System MMU Device`（`1A09`）两个实例均 `Status OK / CM_PROB_NONE`。

⇒ **换成新固件 + 新 UM 后仍是 `CM_PROB_FAILED_ADD`（代码 31）**，与 §43 的判断一致：失败发生在 dxgkrnl 的 `EvtDeviceAdd` 内部，早于任何固件/UM 参与。

### 47.3 顺手修掉的一个独立隐患（DriverStore 污染）

替换前那个目录里有：

- **大小写重复文件**：`qcdxarm64xcompiler8350.DLL`（27051248）与 `qcdxarm64xcompiler8350.dll`（27298688）并存，`qcvidenc*.DLL/.dll` 同样成对；NTFS 上可存储但 Win32 无法可靠区分，**加载器取哪个不确定**
- `qcdxkm8350.sys.orig`（我们的备份）
- 第三个来源的 UM DLL（`qcdx12arm64xum8350.dll` = 12552248，既不是 2404 也不是 2611 包里的）
- 我们手工放的 `qcdxkmbase8350_75.bin`（INF 要的是 `_71`）

现在该目录 = **35 个文件**（32 个 INF 规范文件 + inf + cat + `odin_a660_zap.mbn`），无重复、无 `.orig`。

### 47.4 现在的确定结论

| 判断 | 依据 |
|---|---|
| 代码 31 与驱动包版本无关 | 换全套固件/UM 后不变 |
| 公开渠道无更新的 SM8350 WDDM 内核驱动 | 二进制同 hash + 参考仓库缺失 + WU 目录无结果 |
| 关卡在 dxgkrnl 内部（`0xC0000182`/`0xC0000001`） | §43 的静态定位 + m12 实证 |
| Mesa 路线不受影响 | m4–m11 全部通过，且与设备栈无关 |

### 47.5 剩余可选路径（都需要用户点头，成本已标注）

1. **换 Windows 版本验证门槛假设**（成本最高、直接验证）：在同机装一个 21H2/22H2（22000/22621）的 Windows，用同一套驱动看是否仍 31。需 ARM64 安装镜像（数 GB）+ VHDX 或第二分区；磁盘现有 184 GB 空闲，可行。若旧版本能过 ⇒ 门槛确认是 24H2 引入的，问题变成「选哪个 build」。
2. **运行时打点 dxgkrnl 定位那 4 个出口**（成本中、**只诊断不解决**）：需对受保护系统二进制做运行内存改写，且已明确「不开 dxgkrnl 详细 ETW」。即使定位成功，若确认是版本/能力门槛，仍回到路径 1。
3. **接受现状并转做其它外设**（成本低、立即可得）：音频（`SSDT_AUDIO.aml`）、Wi-Fi、蓝牙。

## 48. DXGKRNL 运行时打点（m13–m19）——两个真凶都是数据问题

### 48.1 工具链（新增，全部可复用）

| 工具 | 作用 |
|---|---|
| `kmd/dxpatch/` | 内核驱动，`ZwQuerySystemInformation(11)` 找到 dxgkrnl，用 **MDL 别名 + `MmProtectMdlSystemAddress` + `MmMapLockedPagesSpecifyCache`** 改写只读 `.text/.rdata` 里的 7 个状态字面量；**只改内存，磁盘 hash 每轮校验** |
| `kmd/devstat/` | 读 `DEVPKEY_Device_ProblemStatus`(pid 12 of `{4340a6c5-…}`) → `C:\mesa\devstat.txt` |
| `kmd/pepprobe/` | 复现 qcdx 的 PEP 前置条件（`\Device\QCOM_PEPDriver` + QUERY_INTERFACE），写 `pepprobe.log` |
| `tools/hivesettype.py` | 写 `0xFFFF00xx` 类型（DEVPROP）的注册表值。`hivexsh` 写不了这类：它的 `hex(N):` 只用于显示，`hex:` 强制 REG_BINARY |
| `out/dx1..dx5.sh` | 轮次脚本（挂载 → 改 hive → Startup cmd → sync/umount/fsck → `fastboot boot` → 收集 → 校验 dxgkrnl hash） |

打点表（`dxpatch`，原值均已核对在位）：
`0x1f10e8→0xC0000F01`(原 0xC0000182)、`0x1f10f8→0xF02`(原 0xC0000225)、`0xfacb0→0xF03`、`0x1c20a0→0xF04`、`0x31afc8→0xF05`、`0x6d7b8→0xF06`、`0x6d828→0xF07`。

### 48.2 m17 真机：PEP 完全健康，两个固件 blob 齐全
`\Device\QCOM_PEPDriver` 打开成功；`QUERY_INTERFACE(size 0x30, ver 2)` 返回 SUCCESS，fn28/fn30 非空；`qcdxkmbase8350.bin`（126487）与 `qcdxkmext8350_AND.bin`（166960）都能读到，头 `0x34 / 0x80807070 / 1`，GPMD 条目存在。
⇒ 之前所有 "PEP 没起来 / 固件缺失" 的猜测全部排除。

### 48.3 真凶 ①：`Services\QCDX\ImagePath` 必须指向 `System32\drivers`
`qcdxkm8350.sys!0x2e4a28`（AddDevice 的固件加载器）用 `IoQueryFullDriverPath` 取**驱动自身路径**，然后：
- index 0（base）：去掉最后一个 `\` 后的文件名，接 `AcpiBaseFile`（裸文件名）；
- index 1（ext）：取驱动路径**倒数第 2 个 `\` 之前**的前缀，接 `AcpiExtFile`（`C:\Windows\System32\drivers\qcdxkmext8350_AND.bin`）**倒数第 2 个 `\` 之后**的尾巴。

设计意图是抗盘符/DriverStore 哈希变化。但我们把 ImagePath 写成了
`\SystemRoot\System32\DriverStore\FileRepository\surfaceduo2_dx.inf_arm64_0e3a23bb9db59a5a\qcdxkm8350.sys`
→ 拼出 `...\FileRepository\drivers\qcdxkmext8350_AND.bin`（不存在）→ ②失败 → `0xC0000001` → code 31。
佐证：m17 里 `ext_dirstore=0xC0000034`（DriverStore 目录确实没有 ext blob）；8280（MateBook E Go）INF 写的是 `ServiceBinary = %13%\qcdxkm8280.sys`（`%13%`=System32\drivers）。
**m18 改成一个变量后：code 31 → 打点值 `0xC0000F01`**（= dxgkrnl RVA `0x1f10e8` 的出口）。

### 48.4 真凶 ②：设备实例缓存的 `DEVPKEY_Device_DriverVersion` 是错的
dxgkrnl `0x1f0b98`（调用点 `0x1f9858`）先读三个设备属性：
`PID 3`(DriverVersion, 0x40 wchar)、`PID 2`(DriverDate)、`PID 14`，GUID 均为 `{a8b865dd-2e3d-4094-ad97-e593a70c75d6}`。
把 `DriverVersion` 按 `.` 切 4 段与 **KMD 文件版本**比对，不等则返回 `0xC0000182` 并断言：
> "A mismatch between the PNP/INF version and the KMD file version on the graphics adapter has been detected. The adapter will fail to start."

设备实例的缓存属性全是**基础显示驱动残留**：
`0003 DriverVersion=10.0.26100.1`、`0004 DriverDesc=Microsoft Basic Display Adapter`、`0005 DriverInfPath=display.inf`、`0006 InfSection=MSBDA`、`0009 Provider=Microsoft`。
而 `qcdxkm8350.sys` 的 FileVersion = `29.0.3360.7700`。
（历史上把 `display.inf / 10.0.26100.1` 判为"干扰项"是错的——它正是本关病因。）
**m19 只改 `0003` → `29.0.3360.7700`：`0xC0000F01` → code 43（`CM_PROB_FAILED_POST_START`），`ProblemStatus=0x00000000`。**

### 48.5 真机旁证（离线解析 `winevt\Logs`，`pyevtx`）
- `Microsoft-Windows-DxgKrnl-Admin` **事件 456**：`Add Device Failed` / `qcdxkmd_adddevice_mem_fail` / `0xC0000001`，m1x 每轮一条；**m18 起消失** ⇒ AddDevice 通过。
- 同日志 **事件 549**：`GraphicsVendorId=1297040209`（= `0x4D4F4351` = ASCII `'QCOM'`，与静态分析里"只对 QCOM 才做检查"吻合）、`Status`、`FailureReason`。
- `Kernel-PnP` 219：`\Driver\QCDX` 在 04-02 00:07 之后不再出现 `0xC000026C`(DRIVER_UNABLE_TO_LOAD) ⇒ 服务加载正常；仍每轮出现 `\Driver\WUDFRd` `0xC0000365`(FAILED_DRIVER_ENTRY)，属外围 UMDF 设备。

### 48.6 当前状态
`code 43` = 驱动起来了、`DxgkDdiStartDevice` 跑了但未通过。`System32\drivers` 下 `qcdxkmsuc8350.mbn`(14264) 与 `qcvss8350.mbn`(2031604) 均在位。
下一步：拿到 StartDevice 的确切失败点（m20 拉长重启延迟，抓 549 的 `Status`/`FailureReason`；必要时再上 qcdx 自己的 WPP——`Autologger\QcdxTrace` 里 148 个 provider 已是 `Enabled=1 / EnableLevel=0xff`，只差 `Start=1`）。

### 48.7 SC8280X（MateBook E Go）参考包结论
`qcdx8280.inf` DriverVer `30.0.4195.6500`，`ACPI\VEN_QCOM&DEV_0636` 按 REV 选 blob（1827→`_75`，1825/1804→`_54`，否则 base），**无 `AcpiExtFile`**；包里有 `qcdxwsaum.img`(153 MB) 等完整 UM 组件。**换 8280 包不能绕过 PEP**（两者都引用 `\Device\QCOM_PEPDriver`），且还要改 INF 硬件 ID + 自带 ext。Adreno 690 vs 660 的固件/SUC 是真实风险。

## 49. m20/m20b 引导回归 + m21 定位到 549 的真身（2026-12-12 深夜）

### 49.1 m20 / m20b：Windows 根本没起来（但不是配置问题）
- 两轮都在 `fastboot boot` 后 ~51 s 回到 TWRP，`SYSTEM` hive / `winevt` / `C:\mesa` 全部无新写入（最后一次写入仍是 m19 结束时的 04-02 00:42）。
- 配置与 m19 **完全一样**，所以不是注册表/驱动变化。**m21（不改任何东西）一次就正常启动**，说明是引导期的偶发/环境问题。
- 唯一相关性：m20/m20b 都在 `fastboot boot` 前刚做过 `mount /mnt/win → push → sync → umount → fsck.ntfs -n`。**教训：umount 后要 `sleep` 让块层落地再 boot；若 boot 在 90 s 内就回来（Windows 没跑），不经卷直接再 `fastboot boot` 一次。**

### 49.2 m21 真机结果（配置不变）
- 时间线：`fastboot boot` 23:42:44 → `adb` 一直不出现（Windows 无 USB  gadget，正常）→ 23:46:03 以 `recovery` 回来，共 199 s。Windows 内 `probe-time 8:44:20`。
- `devstat.txt`：仍是 **code 43（`CM_PROB_FAILED_POST_START`，`0x2B`），`ProblemStatus=0x00000000`**。
- 新 minidump：无（最新仍是 04-01 22:29）；`Windows\MEMORY.DMP` 仍是 04-01 08:46。**说明这两次"重启"都是我们自己 `shutdown /r /f` 造成的，不是蓝屏。**

### 49.3 关键：549 事件的真身 = 每次开机 10 秒处 `STATUS_NO_MEMORY`
把 `System.evtx` 的 `Kernel-Boot 20/247`、`Kernel-Power 41`、热区 125 事件和 `DxgKrnl-Admin` 的 549 对齐后：

| boot | 内核启动 | 549 时间 | 相对 | 记录号 |
|---|---|---|---|---|
| m19 | ~00:39:35 | 00:39:47 | +12 s | 48 |
| m21 | 00:42:22 | 00:42:32 | +10 s | 49 |

⇒ **549 是"设备启动时"就打出来的，不是 devstat 触发的**（上一轮把它误判成 m18 的记录，是因为没对齐 boot 起点）。

- `549` 字段：`VendorId=1297040209`(`'QCOM'`)、**`Status=3221225495 = 0xC0000017 = STATUS_NO_MEMORY`**、`FailureReason=1`。
- `Kernel-Power 41` 的 bugcheck code/参数全 0 = 非蓝屏的强制关机（我们的 `shutdown /r /f`）。
- `Kernel-PnP` 在这两轮**没有任何**针对 `ACPI\VEN_QCOM&DEV_1A36` 的 411/219 ⇒ PnP 认为 start 成功了，是 dxgkrnl 之后才判定失败 —— 这正是 `CM_PROB_FAILED_POST_START`（"后启动失败"）的定义。
- 旁证：IOMMU（`ACPI\QCOM1A8F`，`qciommu`）事件 410 正常启动 ⇒ 不是 SMMU 驱动缺失。

### 49.4 代码推断：0xC0000017 来自 KMD 里的某次分配
- 设备上的 `qcdxkm8350.sys` 是**原版**：md5 `02c77a39df8cbb835d22e85663a1e7e7`，与 Zeta 包、与 `qcdxkm8350.sys.orig` 完全一致（不是我们的 patch 版本）。
- `tools/findstatus.py` 扫了 370560 条指令：`.text` 里**没有** `movz/movk` 组合、也没有字面量池命中 `0xC0000017` ⇒ 驱动自己不构造这个状态码，它是**某个 API 的返回值**（分配类：`ExAllocatePool*` / `MmAllocate*` / `ZwAllocateVirtualMemory` / `DxgkCb*`）被一路传上去的。
- 所以下一步不该继续猜固件，而是先量清楚"系统给了 GPU 什么"：物理内存总量、devnode 被分配到的资源（有没有 memory window）、549 的渲染文本。

### 49.5 新工具
- `tools/hivedump.py`：ctypes + `libhivex`，递归 dump 任意 hive（BCD/SYSTEM 都能读）。修好了两个坑：`hivex_value_value` 是 **4 参数** `(h, val, hive_type*, size_t*)`（少传一个参数会把 type 当成长度指针，字符串被截断成 1~7 字节）；`hivex_value_type` 是 3 参数带 out。现在 `@name [REG_SZ] = 完整字符串` 正常。
- `out/m21watch.sh`（2 秒粒度的 boot 状态时间线）、`out/m21collect.sh`（等 adb → 挂载 → 取证 → 卸载）、`out/dx6.sh`（m22）。

## 50. m22/m23：549 的语义锁定；GPU 资源与内存都正常（2026-12-13 00:00）

### 50.1 真机数据（m23 `C:\mesa\devstat.txt`，全部来自设备）
```
TotalPhysicalMemory = 7737016320 (7.21 GiB)   FreePhysical 5.4 GiB   MaxCapacityEx 8 GiB
Win32_VideoController: Surface Duo 2 Adreno(TM) 660 GPU | status=Error | cfgErr=43 | drv=29.0.3360.7700
devnode: CM_PROB_FAILED_POST_START, ProblemStatus=0x00000000, Service=QCDX, DriverVersion=29.0.3360.7700
IRQ: 0x73 0x375 0x36E 0x14C 0x14D 0xCE
MEM: 0x0AE00000-0x0AEFFFFF (MDSS)   0x088E0000-0x08913FFF
     0x03D00000-0x03D3F00F (GPU)    0x03D60000-0x03D9EFFF (GMU)
     0x03D90000-0x03D98FFF          0x03DE0000-0x03DEFFFF
     0x0B290000-0x0B29FFFF          0x0B490000-0x0B49FFFF
     0x0AA00000-0x0AAFFFFF          0x0C200000-0x0C20FFFE
```
⇒ **内存总量正确、GPU 的资源窗（10 段 MEM + 6 个 IRQ）全部到位**。"ACPI 没给 memory window / 可用内存不足" 这两条假设**排除**。
⇒ 549 在 m22 又出现一次（`00:45:08`，`Status=0xC0000017`），仍在"开机后、探针之前"。

### 50.2 代码推断：`0xC0000017` 不是这两个模块自己构造的
`tools/findstatus2.py`（新写：扫**所有可执行节**，不只是 `.text`——dxgkrnl 的 3 MB 代码都在 `PAGE` 节，原来的 `findstatus.py` 只扫 `.text`，会漏掉绝大部分）：
```
dxgkrnl.sys   .text 164096 + fothk 1024 + PAGE 801536 + INIT 2048 = 968704 条指令   命中 0
qcdxkm8350.sys DxKmdAto 128 + .text 370560 + PAGE 253056 + INIT 1408 = 625152 条   命中 0
```
⇒ 两个模块都**没有** `movz/movk` 组合、也没有字面量池命中 `0xC0000017` ⇒ 这个状态码是**某个被调 API 原样返回**的，再被 dxgkrnl 打进 549、被 PnP 记成 code 43。
结合 §AY 的 Verifier 证据（Special Pool 下 qcdx 初始化路径 `PAGE_FAULT_IN_NONPAGED_AREA`，平时被它自己的 `__C_specific_handler` 吞掉转成返回码），最自然的解释是：**它读到的平台结构形状不对 → 某个长度字段是垃圾值 → 一次超大分配（或 `RtlUnicodeStringToAnsiString` 之类）失败 → `STATUS_NO_MEMORY`**。

### 50.3 从 KMD 里抽出它依赖的"平台数据"清单（静态，305 条 UTF-16 串）
| 类别 | 驱动要的东西 | odin 现状 |
|---|---|---|
| 注册表根 | `HKLM\Software\QCOM\Drivers\DxKMD`、`...\DxShared` | DxShared 里只有我们留下的 `VIDEO\DisableVideo=1`，**没有 Duo 2 那套平台配置树** |
| ACPI 全局名 | `\_SB.GPU_FrequencyKHz`、`\_SB.GPU_BandwidthIB_KBps`、`\_SB.Video_FrequencyKHz`、`\_SB.Video_BandwidthIB_KBps`、`\_SB.Video_ActiveFrameRate`、`\_SB.Video_FrequencyBeforeDCVSAdjust` | odin 的 DSDT 里**没有这些 Name**（DCVS 走 DT，不走 ACPI） |
| 回调对象 | `\Callback\DriverQCSMEMIF`、`\Callback\PEPLTVRGFXRestrictionCB`、`\Callback\FootswitchState`、`\Callback\BrightnessLevel#`、`\Callback\PowerState#` | 无人创建 |
| 设备 | `\Device\QCOM_PEPDriver`、`\Device\RPEN`、`\Device\WindowsTrustedRT`、`\Device\DxgKrnl` | PEP/RPEN 在；TZ 通道待确认 |
| 子驱动 | `Miniport\LoadDriver` → `paneldriver.sys`、`bridgedriver.sys`、`qcdispproxy.sys` | 包里没带，`System32\drivers` 里大概也没有 |
| 面板/亮度 | `Miniport\DISPLAY\Config` → `PanelCfg#BrightnessMinLum / MaxLum`、`Miniport\PanelOverride`(Width/Height/PanelEdid)、`UEFIDisplayInfo` 变量 | ext INF 里那两条 `PanelCfg1Brightness*` **没装**（我们只手工补了 `AcpiExtFile` 和 `DISPLAY\*`） |
| 内存预算 | `Control\GraphicsDrivers\MemoryManager` → `SystemMemoryCommitLimit`、`MinimumSystemMemoryCommitLimit`、`SmallSystemMemorySize` | 未设（WDDM 默认值） |

**这张表就是"平台数据层"的待办清单**：以后每补一项就是一次单变量实验，且都可用现有手段做（注册表 / SSDT 注入 `\_SB.*` / 拷子驱动 / UEFI 变量）。

### 50.4 结论
- `code 43` 的真身是 **`STATUS_NO_MEMORY`**，而"内存不够"是假象（7.21 GiB、5.4 GiB 空闲、资源窗齐全）。
- 因此问题不在资源、不在内存、不在签名/版本（m18/m19 已解决），而在 **KMD 期望的"平台数据结构"不存在或形状不同**——与 §AY 的 Verifier 结论一致。
- 下一步优先级：① 补 `Miniport\DISPLAY\Config` 的 `PanelCfg1Brightness{Min,Max}Lum`（INF 原样，零风险）；② SSDT 注入 `\_SB.GPU_FrequencyKHz` 等 6 个 Name（复用 `out/amlpatch.py` 那条已跑通的链路）；③ `DxShared`/`DxKMD` 平台配置树补全；④ 若都无效，再上 Phase-3 内核打点抓"哪次分配、请求多大"。

### 50.5 顺手把 `UEFIDisplayInfo` 读函数反汇编清楚了（负结果，省得以后再走一遍）
`qcdxkm8350.sys!0xdc440`（VA `0x1400dc440`）：
```
RtlInitUnicodeString(&name, L"UEFIDisplayInfo")
size = 0x78;  memset(buf,0,0x80)          <-- 先把 120 字节缓冲清零
ExGetFirmwareEnvironmentVariable(&name, &{9042a9de-23dc-4a38-96fb-7aded080516a}, buf, &size, 0)
if (ret != 0 || size != 0x78) { trace; return 0; }          <-- 失败只打点，不致命
用作：buf+0x10 -> [0x2710e0+..] ; buf+0x28 -> [0x27110c] ;
      buf+0x30 -> clamp(1..100) -> 亮度 ; buf+0x38 -> [0x27110c+0xd4] ; buf+0x4c -> [0x27110c+0x154]
```
⇒ ① 缓冲区**先清零再调用**，失败时读到的是 0 而不是垃圾 ⇒ "未初始化宽度/高度导致超大分配" 这条假设**排除**。
⇒ ② 这个函数**不读宽高**，只读 5 个字段（其中 `+0x30` 是亮度，与 §AO 的记录一致）。
⇒ ③ 所以 `0xC0000017` 不在这里，要继续往上找。

---

## 51. 选项 1（补平台数据）复核：两条子项都是死路 +

## 51.1 结论（先给结果）
用户选的「1 = 补平台数据」，其中我提过的两条子项经复核**都不能做**，不是"还没做"：

| 子项 | 复核结论 | 证据 |
|---|---|---|
| ① 补 INF 的 `Miniport\DISPLAY\Config\PanelCfg1Brightness{Min,Max}Lum` | **早就有了**（`PanelCfg1BrightnessMinLuminance=1000`、`...MaxLuminance=100000` 已在设备库里），缺的只是驱动内字面量名 `...MinLum/MaxLum`，而没有任何路径把它和 `STATUS_NO_MEMORY` 连起来 | `hiveget.py` 直读 `ControlSet001\Control\Class\{4d36e968…}\0000\Miniport\DISPLAY\Config` |
| ② SSDT 注入 `\_SB.GPU_FrequencyKHz` 等 6 个 ACPI 全局名 | 这些串是 `.rdata` 里**诊断命令表**（`0x16f830` → `{ptr,name}` 数组，配对 `0x1e3cd0`/`0x33d040`/`0x341a10`）的条目，属于 `DcvsSetPerf` / `GetActiveVideoSessionInfo` 一类 diag 接口，**不在 StartDevice 路径上** | §50.3 表 + `poolrefs.py` 反查 |
| 顺手复核的第三项 `Control\GraphicsDrivers\MemoryManager` | 键存在但**空值**，与正常机器一致（`SystemMemoryCommitLimit` 等只是驱动"想读就读"的可选值，缺省由内核算） | `hiveget.py` 同上 |

⇒ 「补平台数据」这条线在**可编辑的注册表/ACPI 面**上已经穷尽。

## 51.2 新仪器（m24）：IAT 槽打点，只动数据不动代码
既然 `0xC0000017` 既不在 `dxgkrnl` 也不在 `qcdx` 的立即数里（§50，全可执行节扫描 0 命中），它就是**某个 API 返回后被原样传出去**的。要回答"哪个调用、要多大"，最省的办法是换掉 qcdx 的**导入表槽**——纯数据写，无需 I-cache 维护，重启即恢复（RAM 启动）。

`kmd/dxpatch/dxh.c`（新文件，编成 `dxpatch.sys` 覆盖旧的字面量 tagger）+ `build_hook.sh`：

* 入口 `DriverEntry` → `PsSetLoadImageNotifyRoutine(Notify)`。**在映像映射时**（导入已解析、`DriverEntry` 尚未跑）就换槽，避免 250 ms 轮询错过 StartDevice。
* `Notify` 只做 MDL 数据写（`IoAllocateMdl`→`MmProbeAndLockPages`→`MmMapLockedPagesSpecifyCache`→`MmProtectMdlSystemAddress`），**不做任何文件/注册表 IO**（装载器锁内）。
* 匹配方式：解析被载入映像的 PE32+ 导入描述符，把 IAT 里**等于 `MmGetSystemRoutineAddress(名字)` 的那一格**换成我们的 C 包装函数——按"解析后的地址"匹配，不依赖名字表索引。
* 包装函数只写全局变量（任何 IRQL 安全），由一个工作线程每 1 s 变化时才落注册表。

### 槽位表（idx：导入 → 记录哪三个参数）
| idx | 导入 | 记录 | 何时记录 |
|---|---|---|---|
| 0 | `MmAddPhysicalMemory` | `a0=range.Base(lo)` `a1=range.Bytes` `a2=status` | 每次都记 |
| 1 | `ExAllocatePool2` | `a0=字节数` `a1=tag` `a2=flags` | 仅返回 NULL |
| 2 | `ExAllocatePoolWithTag` | `a0=字节数` `a1=tag` `a2=pooltype` | 仅 NULL |
| 3 | `ExAllocatePoolWithQuotaTag` | 同上 | 仅 NULL |
| 4 | `MmAllocatePagesForMdlEx` | `a0=total` `a1=cache` `a2=flags` | 仅 NULL |
| 5 | `MmMapIoSpaceEx` | `a0=物理地址` `a1=字节数` `a2=protect` | 仅 NULL |
| 6 | `MmAllocateMdlForIoSpace` | `a0=条目数` | 仅失败 |
| 7 | `IoAllocateMdl` | `a0=length` `a1=va` | 仅 NULL |

8 个都在离线 `out/ntoskrnl.exe` 导出表里核实过存在（`MmAddPhysicalMemory` 是其中最"稀有"的导入，qcdx 也引它，值得单独看）。

### 注册表回读布局（`Services\dxpatch`，主机侧 TWRP 离线读 SYSTEM 库）
```
V=0x24  INS=换掉的槽数  IERR=早退原因(0xB001..0xB005)  STG=阶段
QB/QH= qcdx 基址低/高 32 位   QS=映像大小
每个 idx i:  C<i>=调用次数 F<i>=失败次数 A<i>/B<i>/D<i>=三个参数(低32) H<i>=a0 高32
             L<i>=调用点在 qcdx 内的 RVA   S<i>=最后状态
```
`L<i>` 是关键：它就是 `bl __imp_xxx` 的下一条指令地址，减基址即 qcdx 内的 RVA，可用 `tools/pefn.py` 直接定位到函数，再用 `tools/a64x.py` 反汇编看尺寸表达式。

### 本轮变量纪律
只推一个文件（`System32\drivers\dxpatch.sys`），注册表一个字节不改，启动脚本只做"等 200 s 然后 `shutdown /r`"。若这一轮把机器搞挂，重启即回到旧状态（RAM 启动，磁盘未变）。


### 51.3 m24 第一轮打点结果：0 命中，原因已查明（有价值的一手事实）
真机日志（`logs/m24/`，离线读 `SYSTEM` 库 `Services\dxpatch`）：
```
V=0x24  QB=0xac8b0000 QH=0xfffff803  QS=0x003de000   （= qcdx 已找到，基址/大小都对）
STG=3   INS=0   IERR=0   P0..P7=0   C0..C7=0
```
即：驱动跑起来了、qcdx 定位正确（`QS=0x3de000` 与文件 `SizeOfImage` 完全一致）、PE 解析没早退，但**一个 IAT 槽都没换掉**。

代码推断（已用离线文件核实）：`qcdxkm8350.sys` 的**导入描述符表在 `INIT` 节**里——
```
dd[1] (IMPORT) rva=0x003d9038   sz=0x64
sections: ... INIT va=0x003d9000 vsz=0x151c ch=0x62000020 (含 SCN_MEM_DISCARDABLE)
```
`INIT` 节在 `DriverEntry` 之后被**丢弃**。所以在**线程阶段**再去走导入描述符，读到的是一片已释放/清零的内存，`desc->Name` 立刻为 0 → 循环体一次都不执行 → 0 命中且无错误码。这是 m24 的设计缺陷，不是设备问题。

⇒ 修正：**IAT 槽本身在 `.rdata`（0x16c000~0x1ec2d4），不会被丢弃**，所以改成"按固定 RVA 直接打槽"，彻底不依赖 INIT：
```
idx 0 MmAddPhysicalMemory        IAT RVA 0x16c2d0
idx 1 ExAllocatePool2            0x16c280
idx 2 ExAllocatePoolWithTag      0x16c3c0
idx 3 ExAllocatePoolWithQuotaTag 0x16c4d0
idx 4 MmAllocatePagesForMdlEx    0x16c0b0
idx 5 MmMapIoSpaceEx             0x16c288
idx 6 MmAllocateMdlForIoSpace    0x16c4c0
idx 7 IoAllocateMdl              0x16c300
```
（这些 RVA 由 `out/odin-gpu-pkg/qcdxkm8350.sys` 的 ILT 名字反查得到，设备上的文件 md5 `02c77a39…` 与该文件一致，故 RVA 有效。）
再加一条安全阀：旧值高 16 位必须是 `0xFFFF`（内核地址），否则记 `P<i>=0xE1` 不写。

---

## 52. 参考项目分析：onepluspad-2pro-woa（`erhai` / 8 至尊版 / Adreno 830）
仓库：[zlj857857-alt/onepluspad-2pro-woa](https://github.com/zlj857857-alt/onepluspad-2pro-woa)（只有文档 + 二进制发布物，**无源码**，单 commit）。

### 52.1 它的方案一句话
**不用 Qualcomm 的 `qcdx`，自己写一套图形栈**：自研 WDDM 小端口内核驱动 `qcom_gpu.sys` + 自研 D3D11 用户态驱动 `a830_umd`（内部把 D3D11 翻成 Vulkan），Vulkan 交给 Mesa **Turnip**，OpenGL 走 **Zink**，视频走自研的 Iris VPU35 通道。

### 52.2 分层（文档原文对应）
| 层 | 组件 | 说明 |
|---|---|---|
| 应用 | D3D11 / Vulkan / GL | 走系统标准接口 |
| 用户态驱动 | `a830_umd` | D3D11→Vulkan 翻译，资源/管线管理；有 ARM64EC 路径给 x64 进程 |
| 内核驱动 | `qcom_gpu.sys` | 显存管理、命令调度、显示控制器配置、视频通道 |
| Vulkan | Mesa Turnip 1.4 | 系统级 Vulkan |
| 硬件 | Adreno 830 / Iris VPU35 | — |

### 52.3 从 CHANGELOG 反推的工程量（这几点正是 WDDM 小端口的痛点）
- `DxgkDdiPresent` 的 `Flags.Blt` / `ColorFill`：传统窗口交换链的提交路径，不做就 `STATUS_NOT_SUPPORTED` → **设备被移除**。
- 非自有表面的**显式驻留通知 + 补丁位置列表（patch-location list）**：不补 → DWM 目标表面拿不到段偏移 → 黑屏。
- UMD 侧**分配必须请求驻留**，否则设备移除。
- 关闭应用时的**工作项清理顺序**（先摘句柄再释放锁、超时走正规复位）→ 否则交换链残留拖死显示栈。
- **显卡下电保护**：断电后访问地址转换单元会**整机硬复位**。
- 还补齐了计算着色器、曲面细分、间接绘制、BC 纹理、仅深度、独立混合、查询。

⇒ 这说明"自研 KMD"不是写个 IOCTL 就完事，WDDM 的驻留/补丁位置/段偏移/Present 语义必须逐条对齐，否则表现为黑屏或设备移除。他们也是迭代到 `26.12.4.137` 才把 D3D11 传统交换链补齐的。

### 52.4 对 odin 的可复用性与结论
- **不可直接复用**：Adreno 830（A8xx）与我们的 **A660（A6xx）** 寄存器/固件不同；且对方**闭源**、组件**版本强绑定**（"混用会导致设备无法启动"）。
- **可复用的只有设计范式**：`薄 KMD + Turnip(Zink)`。对我们反而更有利——Mesa 对 **A6xx/A660 的 Turnip 支持成熟**（freedreno 多年），比他们的 A830 更稳。
- **代价**：D3D11 没有自研 UMD 时只能走 WARP（软件），桌面合成能出画面但不加速；真正 3D 要靠 Vulkan/GL 应用。
- 我们已有的底子：`kmd/kmdod`（KMDOD 骨架，可出画面）、`kmd/mesa`（GL/Vulkan 探针）。
- **战略含义**：这个项目的存在证明「绕开 qcdx」是可行路线，但也说明它需要数周到数月的持续投入；继续修 qcdx（正在做的 IAT 打点）仍然是性价比最高的一枪——只要能定位到那一个失败分配。

### 52.5 m26 结果（同一轮真机日志）
打点驱动 v3 修正了 `IMAGE_INFO.ImageSize` 偏移（`SIZE_T`，偏移 24 而不是 20）后，**8 个 IAT 槽第一次真正被换掉**，结果这一轮**卡在开机转圈**（176 s 后回到 TWRP，`C:\mesa\hk.txt` 未生成 ⇒ 从未进桌面），且磁盘上的库仍是 `V=0x25`（上一次的），说明本轮的写入没来得及落盘。
⇒ 结论：**"换 IAT 槽"这个动作本身会把启动搞死**（v2 里同一条代码路径因为尺寸检查早退、从未真正打槽，所以 m25 能正常进桌面——这是一个干净的单变量对照）。
⇒ 下一步 m27 收窄到**只打 1 个槽**（`MmAddPhysicalMemory`，qcdx 最罕见的导入），并在打槽后**立刻 `ZwFlushKey`**，让即使随后卡死也能留下记录。

## 53. 路线切换为「自研驱动」后的头两轮（2026-12-13 00:30–01:10）

### 53.1 DSDT 复核：地址表纠正 + 一条硬约束

`Silicium-ACPI/Platforms/Xiaomi/odin/DSDT.dsl:11044` 的 `\_SB.GPU0._CRS` 是
`Buffer (0xD3)`，逐字节解码（`86 09 00 01` = Memory32Fixed）：

| `RESI` 名 | 基址 | 长度 |
|---|---|---|
| `MDP_REGS` | `0x0AE00000` | `0x200000` |
| `DP_PHY_REGS` | `0x088E0000` | `0x34000` |
| `GFX_REGS` | `0x03D00000` | `0x3F010` |
| `GFX_REG_CONT` | `0x03D60000` | `0x3F000` |
| **`GPU_CC`** | **`0x03D90000`** | `0x9000` |
| `GPU_RSCC` | `0x03DE0000` | `0x10000` |
| `GPU_PDC_SEQ_MEM` | `0x0B290000` | `0x10000` |
| `GPU_PDC_REGS` | `0x0B490000` | `0x10000` |
| **`GMU`** | **`0x0AA00000`** | `0x100000` |

中断 `0x73/0x375/0x36E/0x14C/0x14D/0xCE` + GPIO 中断（`_SB.GIO0` pin `0x79`）。

- **纠正**：`0x03D60000` 不是 GMU（§50 里标错），它是 GPU 控制窗；GMU 在 `0x0AA00000`。
- **硬约束**：`GPU0` 里**没有 `_PS0`/`_PR0`/`_PR3`/`_DSM`/`PowerResource`**，只有
  `_HID/_SUB/_UID/_CLS/_DEP/_CRS/_ROM/RESI` ⇒ **ACPI 与 Windows 都不会给 GPU 上电**，
  devnode 的 "D0" 只是名义上的。CX/GX GDSC、时钟、GMU 全要驱动自己做（Linux 侧同样）。

### 53.2 P1 两次 45 s 崩溃的真凶：不是 MMIO，是「改过的 hive」

| 轮次 | 推到卷上的 hive | 结果 |
|---|---|---|
| p0 / p3 | `backup/SYSTEM.good2-2026-12-11.hive`（原样，未经二次改写） | **正常进桌面**（p3 有 `C:\mesa\p3.txt`，日志新增一段完整启动） |
| p1 ×2 / c1a | 用 `hivexsh -w` **二次改写**过的 hive（+1 个 hbin） | **45–50 s 就回 TWRP**，`odinkmdod.log` 一行都没有 |

三次崩机的共同证据：**卷上的 `SYSTEM` 与推下去的文件 md5 完全相同** ⇒ Windows 从未写过注册表；
`odinkmdod.log` 连文件都没被创建（`OdinTrack` 用 `FILE_WRITE_THROUGH`）⇒ 驱动 `DriverEntry` 从未执行。
45–50 s 正是 winload 之后「内核挂载 SYSTEM hive」的时刻。

⇒ **结论改写**：P1 那次不是"读到塌掉的 GPU 域"（那时探针根本没机会跑），而是
**hivex 二次改写的 hive 在 24H2 上会被拒**。hbin 链本身看起来是合法的
（`hbin` 签名/offset/size 连续、末项是负值空闲单元），所以不是简单的结构损坏，
但现象可复现。**在查清之前，一律不再推改过的 hive。**

⇒ 由此产生一条工程规矩：**探针配置放文件，不放注册表**。现在用
`C:\Windows\mesa\odincfg.txt`（`ladder=N` / `autoreturn=N`），驱动自己解析，
推盘只剩"原样 hive + 驱动 + 配置 + 启动脚本"。

### 53.3 启动文件夹看门狗：能用，但窗口要算准

p3 的 `C:\mesa\p3.txt` 出现（`2024/04/02 9:00:22`）⇒ **自动登录正常、Startup 目录会执行**。
之前判"从不执行"是错的：p0 的 `p0.txt` 缺失是因为那次在登录前就死了。
教训：`waitboot` 的超时必须 ≥ 引导 90 s + 脚本停留时间 + 重启 30 s，p3 就是被我 420 s 砍断的。

### 53.4 新的看门狗：驱动内 AutoReturn

`odinKmdod` 在 `BddDdiStartDevice` 末尾调 `OdinGpuLadder()`，其中先读
`autoreturn=秒`，起系统线程延时后 `KeBugCheckEx(0xDEAD0002)`。
`CrashControl\AutoReboot=1`、`CrashDumpEnabled=0`（good2 里已核实）⇒ 蓝屏即刻自动重启回 TWRP，
不依赖登录、不依赖启动文件夹。

### 53.5 C1 阶梯探针（已编入 KMDOD）

`kmd/wds/video/KMDOD/odin_gpuladder.cxx`，挂在 `BddDdiStartDevice` 末尾（显示已起来之后）：

| 步 | 地址 | 日志 tag |
|---|---|---|
| 0 | MDSS `0x0AE00000` | 已由 `OdinBacklightInit()` 证明，不再重复 |
| 1 | `GPU_CC 0x03D90000` `+0x0/+0x1004/+0x100C/+0x1014` | `GL_CC_HWREV` `GL_CX_GDSCR` `GL_GX_GDSCR` `GL_GX_CLAMP` |
| 2 | `GFX 0x03D00000` `+0x0/+0x4/+0x8`（仅 `ladder=2`） | `GL_GFX_RBBM_*` |

GDSCR（`gpucc-sm8250.c`：CX `0x1004`、GX `0x100C`、`clamp_io_ctrl 0x1014`）：
bit31=`SW_COLLAPSE`、bit[3:0]=`PWR_STAT`（0=塌）。每读一个寄存器落一行，硬复位也留痕。

### 53.6 新增资产

| 文件 | 说明 |
|---|---|
| `kmd/wds/video/KMDOD/odin_gpuladder.cxx` | 阶梯探针 + 文件配置解析 + AutoReturn 线程 |
| `out/c1.sh` | 单轮脚本：原样 hive → 配置 → 驱动 → 启动脚本 → 引导 → 收日志（**不碰注册表**） |
| `out/p3.sh` | 回滚到已知可用配置（已验证成功） |
| `out/a64xref.py` | ARM64 `adrp+add` → 指定 RVA 的代码引用扫描（逆 qcpep/qcrpen 用） |
| `out/evtxsel.py` | evtx 通用筛选（tail / bc / id） |

### 53.7 真凶 ②：`BlTest=2` 的亮度 worker 会把整机挂死（2026-12-13 01:05）

`good2` hive 里 `QCDX\Parameters\BlTest = 2`，这是当年 DSI 调光实验留下的**测试开关**：
`OdinBacklightInit()` 里 `if (g_BlTest == 2) OdinLevelWorkerStart();` —— 起一个线程周期性写 DSI 亮度寄存器。

c1a4 单变量（只把 `BlTest` 从 2 改成 0，通过 `odincfg.txt` 的 `bltest=` 覆盖，不碰注册表）：

| 轮次 | BlTest | 日志末端 | 存活 |
|---|---|---|---|
| p0 | 2（good 二进制） | `BL_SetCount=6…` 后无输出 | ~170 s 后复位 |
| c1a2 / c1a3 | 2 | 停在 `EDID_Hdr`（连 `EDID_Chk` 都没写） | 十几次秒内挂死，~175 s 被复位 |
| **c1a4** | **0** | `EDID_Chk=1` → `PresentFirst=0` → **`HB=1…12`（每 15 s 一拍，共 180 s）** | **活到登录（`c1.txt` 出现），由启动脚本在 243 s 正常重启** |

⇒ 结论：**显示起来之后那个"间歇性 hang + 约 2.5 分钟后硬复位"就是亮度 worker 写 DSI 造成的**。
与 GPU、与探针、与 hive 都无关。`BlTest=2` 必须关掉；关掉后 Present 正常、能登录、能连续活 3 分钟以上。

⇒ 由此产生两条规矩：
1. `good2` 里的 `BlTest=2` 是**测试态**，正常演示/开发要用 `bltest=0`（现由 `odincfg.txt` 控制）。
2. 任何"日志停在某一行之后再无输出"的现象，先怀疑 DSI/MDSS 那条 worker，再怀疑 GPU。

### 53.8 现在的基线（可复现）

`out/c1.sh <round> <ladder> <autoreturn>` 推：原样 `good2` hive + 我们的 KMDOD + `C:\Windows\mesa\odincfg.txt`
（`ladder=` / `autoreturn=` / `bltest=`）+ 可选启动脚本。**全程不写注册表。**
c1a4 已验证：`BL_Ovr=0`、`EDID_Chk=1`、`PresentFirst=0`、`HB` 连续 12 拍。

### 53.9 基线成立：`bltest=0` 连续存活 11 分钟（2026-12-13 01:07–01:19）

`c1a5`：`ladder=0`、`bltest=0`、`autoreturn=660`、启动脚本关闭。

- 第一次 `fastboot boot` 又在 **51 s** 就回 TWRP（§49.1 那个已知偶发；日志一个字都没写）。
  **不碰卷直接再 boot 一次** → 正常。
- 第二次：713 s 后回到 TWRP，**`HB=1…42`（42 拍 × 15 s = 630 s 连续存活）**，最后被我们自己的
  `AutoReturn`（660 s）触发重启。
- 全程 `PresentFirst=0`（首帧成功），无复位、无 hang。

⇒ **结论：`BlTest=0` 下这台机器可以连续稳定跑 10 分钟以上**，这是后面所有 GPU 试验的地基。
⇒ 顺带确认两条工程事实：① `AutoReturn`（驱动内 bugcheck + `AutoReboot`）是可靠的收尾手段；
② 51 s 早退是引导期偶发，判据 `<90 s` 就「不动卷再 boot 一次」，已写进 `out/c1.sh`。

### 53.10 C2 上电代码（已编入，默认不启用）

`odin_gpuladder.cxx` 新增 `OdinGdscOn()`：读 GDSCR → 若 `bit0(SW_COLLAPSE)=1` 则写 `&~1`
（同时清 `CLK_DIS_WAIT` bits12-15）→ 停 1 ms → 回读。梯级含义：

| `ladder` | 动作 |
|---|---|
| 0 | 只装驱动、心跳（基线） |
| 1 | 只读 `GPU_CC`：`HWREV` `CX_GDSCR` `GX_GDSCR` `GX_CLAMP` |
| 2 | 直接读 `GFX 0x03D00000`（**已知会打死机器**，留作反证） |
| 3 | 开 CX 域（`+0x1004`） |
| 4 | 再开 GX 域（`+0x100C`） |
| 5 | 读 `GFX RBBM_HW/ID/ST` |

寄存器语义核对（`drivers/clk/qcom/gdsc.c`）：bit0 = `SW_COLLAPSE`（1=断电请求）、
bit31 = `PWR_ON` 状态、bits 12–23 = `CLK_DIS_WAIT/EN_FEW_WAIT/EN_REST_WAIT`。
（§53.5 里把 bit31 写成 SW_COLLAPSE 是笔误，此处为准。）

---

## 54. 路线 C 第二轮：PEP 被逆向打通，但卡在"没人给 CX 投票"（2026-12-13 02:18–02:47）

### 54.1 先说结论

1. **PEP 的 gfx 接口已经完全摸清并且调用成功**（不是猜的：反汇编 + 真机 `STATUS_SUCCESS`）。
   - 接口只有两个函数：`+0x20`（`Fn5`，注册**单个** device）和 `+0x28`（`Fn6`，注册**一组** device）。
   - `Fn6` 的参数形状：`arr[0]=元素个数`，`arr[1..n]=PVOID`；每个元素必须是 LIF 容器，且其设备段名字必须是 **`"DEVICE"`**，否则被 `qcpep!0x2448D0` 直接判错。
   - **旧方案传 2 个 `GPMD` 块是错的**：`GPMD` 里只有 `METHOD_LIST`（`DM1G` = `G1MD` 的字节倒序）。正确输入是 **13 个 `DEVICE` 块**：`G1MD…G6MD`（base）+ `G0MD, G7MD…GMMD`（ext），每一个都写着 `\_SB.GPU0`。
2. **两个 GDSC 域都能上电、GX 复位能解、GX 时钟能开，但 GPU 寄存器仍然读 0**，因为 CX 侧那几个时钟是**硬件投票型**（`BRANCH_HALT_VOTED`），软件写 bit0 会被硬件丢弃 —— 真正的电源投票在 RPMh/PEP 的电源状态机里，**不在** gfx 接口里。

### 54.2 真机日志（c2a → c2g，全部来自设备）

| 轮次 | 配置 | 关键读数（真机） |
|---|---|---|
| c2a | `ladder=7`，只读 | `PE_Base=0x7C480000`、`PE_Rva5=0x205E0`、`PE_Rva6=0x20A10`、`PE_Qi=0`、`PE_B_Num=1`、`PE_E_Num=1`、`PE_GX_After=0x00222001` |
| c2b | `ladder=8`，两个域上电 | `0x100C`/`0x106C` 都 → `0xF8220000`；`RBBM` 仍 `0/0/0` |
| c2c | `ladder=10`，解钳 + 开 CX 时钟 | `0x1508` 本来就是 `0`；`0x1078` 写前 `0`、写后 **仍 `0`**；`0x107C/0x1088/0x108C` 同样 |
| c2d | `ladder=11` | **半截日志**（停在 `BL_InitOK`，`StartOK` 之前整机复位）→ 台账 §49.1 的偶发早退 |
| c2d2 | 同上，原样重跑 | 跑到 `GL_F_*`：`0x1008` `1`→写 `0`→ **`0`（复位写入生效）**；`0x1078` 仍 `0` |
| c2e | `ladder=12`，GCC 层 | GCC `0x71004`(`gpu_cfg_ahb_clk`) 本来就是 `1`；GCC `0x52000` 的 bit15 投票 **写进去了**（`0xEC1D7F`→`0xEC9D7F`）；`0x1078` 仍 `0` |
| c2f | `ladder=13`，17 个 branch 全扫 | **能 latch**：`0x1064`→`0x1`、`0x802C`→`0x80000001`、`0x8030`→`0x80000001`；**不能**：`0x1058/0x105C/0x1078/0x107C/0x1080/0x1084/0x1088/0x108C/0x1090/0x1094`（读回恒 `0x80000000` 或 `0`） |
| c2g | `ladder=9`，**第一次真调 PEP** | `PC_Count=0x0D`（13 个 device 全部被接受）、**`PC_Call=0x00000000`**、`PC_O0..OC=0`、`PE_GX_After/PE_GX2_After` 仍 `0x00222001`、`PE_GDSHW=0x00005FF4`、`PE_CLAMP=0`、`PE_AHB=0`；机器存活并 `PostArm` 自重启 |

### 54.3 寄存器表纠正（以 `gpucc-sm8350.c` 为准，之前的表有笔误）

| 名称 | 偏移 | 说明 |
|---|---|---|
| `gpu_gx_gdsc` | **`0x100C`** | GX 域；`clamp_io_ctrl = 0x1508`；flags: `CLAMP_IO | AON_RESET` |
| `gpu_cx_gdsc` | **`0x106C`** | CX 域；`gds_hw_ctrl = 0x1540`；`VOTABLE` |
| `GPU_CC_GX_BCR` | `0x1008` | 复位：bit0=1 表示**处于复位**（`qcom_reset_map`：assert=1） |
| `GPU_CC_XO_BCR` / `CX_BCR` / `GFX3D_AON_BCR` | `0x1000` / `0x1068` / `0x10A0` | 本机均为 0（已解除） |
| `gpu_cc_ahb_clk` | `0x1078` | **寄存器接口时钟**，`BRANCH_HALT_DELAY`，读 0、写不进 |
| `gpu_cc_crc_ahb_clk` / `cx_apb` / `cx_snoc_dvm` | `0x107C` / `0x1088` / `0x108C` | `BRANCH_HALT_VOTED`（硬件投票） |
| `gpu_cc_cx_gmu_clk` / `cxo_clk` | `0x1098` / `0x109C` | 本来就是开的（`0x6221` / `0x1`） |
| `gpu_cc_gx_gmu_clk` | `0x1064` | 可开（`0x80000000`→`0x1`） |
| `gpu_cc_mnd1x_0/1_gfx3d_clk` | `0x802C` / `0x8030` | 可开（→`0x80000001`），**GPU 核心时钟** |
| GCC `gcc_gpu_cfg_ahb_clk` | GCC+`0x71004` | 本来就是 `1`；Linux 列为 critical CBCR |
| GCC `gcc_gpu_gpll0_clk_src` | GCC+`0x52000` bit15 | 我们投票成功 |

旧台账里的"CX=0x1004 / GX=0x100C、clamp=0x1014、HWREV=0x0"全部作废：`0x1004` 是
`gpu_cc_cxo_aon_clk`，`0x1010/0x1014` 不是 clamp，`0x0` 是 `gpu_cc_pll0` 而不是 HWREV。

### 54.4 卡点（真正的墙）

`0x1078`（GPU 寄存器接口时钟）属于 **CX 硬件投票组**：软件置 bit0 会被丢弃，读回永远是
`0x80000000`（halt）或 `0`。CX 域是 `VOTABLE` GDSC，说明它的电源由 RPMh 侧投票决定。
PEP 的 gfx 接口**只做注册**（`Fn5`/`Fn6` 都走同一个 builder），不发起电源请求；上电发生在
PEP 的电源状态机里（PSTATE 路径），需要另一条入口。

⇒ 继续在 GPUCC 里手写寄存器已经没有意义，必须拿到"PEP 电源请求"这条路，或者回到厂商
`qcdx`（它本来就会调 PEP），才有希望让 GPU 真正亮起来。

### 54.5 工程改进（本轮新增）

- **`postret`**：探针跑完 10 秒即 bugcheck 自重启（`GL_PostArm` → `AR_Fire`），一轮从 ~8.5 分钟
  压到 **~70–90 秒**（开机到 `StartDevice` 只有约 50 秒）。
- **`RETRY` 环境变量**：已知 51 秒偶发早退时是否自动重试；做危险写寄存器实验时关掉，避免
  同一条危险写被执行两次。
- ⚠️ 教训：**不要在脚本运行中改脚本**。c2a 那次 `c1.sh` 就是被我中途插了 4 行，bash 按字节
  偏移继续读，导致 `syntax error near unexpected token '('`（报的行号比实际多 4），采集段没执行。

### 54.6 新增/变更资产

- `kmd/wds/video/KMDOD/odin_pep.cxx`（新）：`OdinPepProbe()`（只读：基址/RVA/接口）、
  `OdinPepCall()`（13 个 DEVICE 块 → `Fn6`）、`OdinCollectDevices()`（按 `"MD"` 且非 `GPMD` +
  `AeoB` 魔数挑选）。
- `odin_gpuladder.cxx`：`ladder` 7（PEP 只读）、8（双域上电）、9（调 PEP）、10（解钳+开 CX 时钟）、
  11（解 GX 复位）、12（GCC 层）、13（17 个 branch 扫描）；`ODIN_GPUCC_SIZE` 改为 `0x9000`。
- `analysis/dev/qcpep8350.sys`：从设备 `DriverStore\FileRepository\qcpep.wp8350.inf_arm64_197487082d8e6200\`
  拉下来的**真机副本**（2844056 B，md5 `a2d6c414906773681a59f419cedef04a`），与 `drivers/` 下那份不是同一构建。
- 固件 blob 结构（真机同一份）：header `{table_off=0x34, magic=0x80807070, ver=1, count, stride=0x0C}`，
  base 11 项、ext 10 项；`G?MD` 共 13 个。

---

## 55. 回到厂商 qcdx：AddDevice 打通，StartDevice 卡在"GPU 寄存器接口没起来"（2026-12-13 03:00–03:25）

### 55.1 先说结论

1. **`0xC0000182` 的根因找到并修好了**：不是 INF/注册表结构问题，而是设备实例上**缓存的 `DEVPKEY_Device_DriverVersion`**。补上之后 **AddDevice 第一次通过**（真机：`CM_PROB_FAILED_ADD` → `CM_PROB_FAILED_POST_START`，`ProblemStatus` 由 `0xC0000182` 变 `0`，DxgKrnl 456 事件消失）。
2. **PEP 的 device power 路径是通的**：qcdx 执行 StartDevice 的窗口里，`0x1540 gds_hw_ctrl` 的 bit31 从 0 变 1 —— **CX 域真的被拉起来了**（这是本会话最重要的新事实，推翻"没人给 CX 投票"的旧结论）。
3. **但 GPU 的寄存器接口仍然不通**：`0x1078 gpu_cc_ahb_clk` / `0x107C` / `0x1088` / `0x108C` 全部写不进去，RBBM（`0x03D00000`）从 5 s 到 100 s **每个采样点都是 0**。qcdx 因此拿到"全 0 的芯片信息"，最后返回 `STATUS_NO_MEMORY`（549 `Status=0xC0000017`）。
4. **"写早了"这个假设已被真机否掉**：在 CX 确认上电之后（60 s）重试 `0x1178 → 0x1078 → 0x107C/1088/108C`，结果仍是全 0。对照 Linux `gpucc-sm8350.c`：那一组正是 `BRANCH_HALT_VOTED`（硬件投票），`0x1078` 上游标的是 `BRANCH_HALT_DELAY` 但在这颗芯片上表现同样是被投票。
5. **Android 侧对照（TWRP 只读）**：`gpu_model=Adreno660v2`、`gpuclk=315 MHz` → Android 内核能正常读 GPU 寄存器，说明地址映射无误（RBBM `0x03D00000`、GPUCC `0x03D90000` 与 ACPI `_CRS` 一致）；而 `/sys/kernel/debug/clk/clk_summary` 里 `gpu_cc_ahb_clk / cx_apb / snoc_dvm / hub_*` 的 **enable_count 全是 0** ⇒ Android 也不是用软件开这些时钟，**AHB 通路是硬件/固件（GMU）给的**。

### 55.2 真机表一：AddDevice 的差别就是那一条属性

| 项 | g32（旧） | **g33（补属性后）** |
|---|---|---|
| `ProblemCode` | `CM_PROB_FAILED_ADD` | **`CM_PROB_FAILED_POST_START`** |
| `ProblemStatus` | `0xC0000182` | **`0`** |
| `DriverVersion`（设备实例读回） | `10.0.26100.1` | **`29.0.3360.7700`** |
| `DriverInfPath` | display.inf | display.inf（不变） |
| DxgKrnl 456 `Add Device Failed` | 有 | **无** |

补的值：`ControlSet001\Enum\ACPI\VEN_QCOM&DEV_1A36&SUBSYS_AND08350&REV_000F\0\Properties\{a8b865dd-2e3d-4094-ad97-e593a70c75d6}\0003`
= UTF-16 `"29.0.3360.7700"`，类型 `0xFFFF0012`，用 `tools/hivesettype.py` 写（已验证读回）。

### 55.3 真机表二：CX 是在 StartDevice 期间被拉起来的

| 采样 | `0x106C` CX | `0x1540` hw_ctrl | `0x100C` GX | `0x1078` AHB |
|---|---|---|---|---|
| 5 s（写前） | `0xF8222001` | `0x00005FF4`（bit31=0，关） | `0x00222001` | — |
| 5 s（写后） | `0xF8220000` | — | `0xF8220000` | `0` |
| **60 s** | `0xF8220800` | **`0x80001FE0`（bit31=1，开）** | `0xF8220000` | **`0`** |
| **90 s** | 同上 | 同上 | 同上 | **`0`** |

### 55.4 真机表三：CX 上电后重试仍然无效（g36）

| 动作（60 s，CX 已开） | 读回 |
|---|---|---|
| `0x1178 hub_aon` 原值 | `1`（已经是开的） |
| `0x117C hub_clk_src` / `0x11C0 hub_ahb_div` | `0` / `0` |
| 写 `0x1178 |= 1` | `1`（保持） |
| 写 `0x1078 |= 1` | **`0`** |
| 写 `0x107C / 0x1088 / 0x108C |= 1` | **全 `0`** |

Linux `gpucc-sm8350.c` 的 halt_check 对照（代码依据）：

| offset | halt_check | clock |
|---|---|---|
| `0x1078` | `BRANCH_HALT_DELAY` | `gpu_cc_ahb_clk` |
| `0x107C` | **`BRANCH_HALT_VOTED`** | `gpu_cc_crc_ahb_clk` |
| `0x1088` | **`BRANCH_HALT_VOTED`** | `gpu_cc_cx_apb_clk` |
| `0x108C` | **`BRANCH_HALT_VOTED`** | `gpu_cc_cx_snoc_dvm_clk` |
| `0x1064` / `0x802C` / `0x8030` | `BRANCH_HALT` | （能 latch，已验证） |

### 55.5 TWRP 侧（Android）对照，只读不改

```
/sys/class/kgsl/kgsl-3d0/gpu_model   -> Adreno660v2
/sys/class/kgsl/kgsl-3d0/gpuclk      -> 315000000
/sys/kernel/debug/clk/clk_summary    -> gpu_cc_ahb_clk / cx_apb / cx_snoc_dvm /
                                        hub_clk_src / hub_ahb_div / hub_aon / cb
                                        的 prepare/enable 计数全是 0，rate 19.2 MHz
/proc/iomem                          -> 03d00000-03d3ffff : kgsl-3d0
                                        03d90000-03d98fff : ...gpucc cc_base
```
TWRP 的 `/dev/mem` 不可用（`mknod` 后返回 ENXIO，内核关了 `CONFIG_DEVMEM`），所以拿不到寄存器原值，只能拿到"clk 计数=0 但 GPU 能用"这个结构性事实。

### 55.6 两轮无效轮（都是启动阶段就死，不是配置差别）

| 轮 | 现象 | 判断 |
|---|---|---|
| g35 | `probe.txt` 0 字节，primer 日志停在 5 s（12 行） | 早退（同 §49.1）；原配置重跑 g36 正常 |
| g37 | 同上，且 `pepprobe.log` 0 字节 | **疑似 `pepprobe` 设成 `Start=0`（开机注册 13 个 `DEVICE` 块）会打死启动**；`pepprobe` 不要设 `Start=0` |

### 55.7 新增/改动的资产

- `out/g33.sh`：= g32 + `DEVPKEY_Device_DriverVersion` 属性 + 显式推 `qcdxkm8350.diag.sys`。**这是厂商路线的基准脚本**。
- `out/g37.sh`：g33 + `pepprobe Start=0`（**危险，勿再跑**）。
- `kmd/primer/odinprimer.c`：新增 60 s / 90 s 复采（`P_cx_60/P_hw_60/P_gx_60/P_ahb_60` 等）与 60 s 重试（`P_hub_1178_0/1`、`P_ahb_retry`、`P_crc_retry`、`P_apb_retry`、`P_snoc_retry`）；轮询窗 120 s → 100 s，自复位 150 s → 105 s。产物 `out/odinprimer.sys`（8472 B）。
- 日志：`logs/g33`（含 evtx）、`logs/g34`、`logs/g36`、`logs/g35`+`logs/g37`（无效轮）。

### 55.8 下一步（未做，留给下次）

按证据强度排序：

1. **GMU 假设**：AHB 是硬件/固件投票，而唯一会"投票"的是 GMU。设法让 GMU 先跑起来（qcdx 自己会在 StartDevice 里加载 `qcdxkmsuc8350.mbn`，但它死在读芯片信息之前）→ 需要一个最小 GMU 引导器，或者接受"寄存器读不到"并让 qcdx 跳过识别（打点/改二进制，风险高）。
2. **验证 `0x1078` 到底是不是可写的**：在 Android 侧找一个能"关掉 GPU 再开"的入口（kgsl `force_clk_on` / `force_rail_on` / runtime suspend），观察 `clk_summary` 计数变化，确认那条 AHB 的真正投票源。
3. **把 `0xC0000017` 定位到具体分配**：用 Verifier 的 Special Pool + 内核打点（§51.2 的 IAT 槽方案已跑通），抓"哪次分配、请求多大"。
4. 记录：`pepprobe Start=0` 是危险配置；`0xC0000182` = DEVPKEY 缺失；CX 会被 PEP 拉起（这两条以后不用再查）。

---

## 56. g38：**GX 域其实是上电的**（我 §55 的读法错了），卡点收窄到"A/HB 通路 + GMU"（2026-12-13 03:23–03:27）

### 56.1 结论

1. **纠错**：`POLL_CFG_GDSCR` 型 GDSC（`gpu_gx_gdsc`）的状态位不是 bit31，而是 **`GDSC_POWER_UP_COMPLETE = BIT(16)`**（`gdsc.c` 第 32 行）。真机 `0x1010 = 0x00070400` → **bit16 = 1 → GX 核心上电完成**。所以 §55 里"GX 没上电"的说法作废。
2. **复位不是原因**：60 s 时 `0x1008 / 0x1000 / 0x1068 / 0x10A0` **全部为 0**（四个复位都已放开）。我 60 s 前"被按在复位里"的假设**被真机否掉**。
3. **GMU 时钟本来就是开的**：`0x1098 gpu_cc_cx_gmu_clk = 0x6221`（bit0=1，且 bit5/6/13 也置位），从开机起就是这样。
4. 所以现在的精确状态是：**CX 上电 ✔、GX 上电 ✔、四个复位全放开 ✔、GMU 时钟开 ✔、`0x1178 hub_aon`=1 ✔ —— 但 `0x1078`/`0x107C`/`0x1088`/`0x108C` 仍然写不进，RBBM（`0x03D00000`）仍然读到 0。**
5. `gdsc.c` 里还有一条关键注释（代码依据）：*"GX GDSC is a special power domain. Normally, its **disable** sequence is managed by the **GMU firmware**"* —— 即 GX 域的开关由 GMU 管，OS 只负责父电源（CX）。GX 能上电恰恰说明 **CX 电源链路 + GDSC 硬件状态机是好的**，进一步把矛头指向"GPU 内部的寄存器通路没有起来"。

### 56.2 真机读数（g38，60 s）

| 寄存器 | 值 | 解读 |
|---|---|---|
| `0x106C` CX GDSCR | `0xF8220800` | SW_COLLAPSE=0 |
| `0x1540` CX hw_ctrl | `0x80001FE0` | bit31=1 → CX 开 |
| `0x100C` GX GDSCR | `0xF8220000` | 请求位 |
| `0x1010` GX CFG_GDSCR | `0x00070400` | **bit16=1 → GX 上电完成** |
| `0x1008/0x1000/0x1068/0x10A0` | `0/0/0/0` | 四个复位全部放开 |
| `0x1098` CX GMU clk | `0x00006221` | GMU 时钟开 |
| `0x1178` hub_aon | `1` | 开 |
| `0x1078 / 0x107C / 0x1088 / 0x108C` | `0/0/0/0`（写入后仍 0） | 写不进 |

### 56.3 这一轮的可靠性问题

g38 **又是一轮早退**（`probe.txt` 0 字节，primer 只跑到 60 s，90 s 采样没有）。最近 4 轮里 g35 / g37 / g38 都是启动阶段死，g33 / g34 / g36 正常 —— **偶发率现在约 50%**，这让每轮成本翻倍。下次开工第一件事应该是把这台机的早退率压下去（例如把 `CrashDumpEnabled` 打开抓一次 dump，或先测纯 `good2`+`odinKmdod` 的基线成功率）。

### 56.4 下一步（GMU 路线的具体入口）

按"信息量/成本"排序：

1. **确认 GPU 的寄存器通路到底由谁开**：Linux 侧 `gpu_cc_ahb_clk` 是 `BRANCH_HALT_DELAY`，正常是可软件开的；我们这颗上写不进 ⇒ 怀疑 **GPUCC 的 "CX" 侧寄存器需要 GMU 已经把 "CX power-on handshake" 做完**（`0x1540` 的 0x1FE0 低位就是握手状态）。
2. **`qcdx` 自己就会启动 GMU**（`qcdxkmsuc8350.mbn` + `qcvss8350.mbn`），所以 GMU 路线最省力的做法不是自己写引导器，而是**让 qcdx 走到那一步**：它现在死在 `0xC0000017`，需要先定位那次失败分配。
3. 定位手段：`dxpatch` 的**字面量打点版**（m24 真正跑过的那版）对 `qcdx` 也能用；或先验证 IAT 钩子版（`kmd/dxpatch/dxh.c`，从未产出过数据）。
4. 侧路：Android 侧 kgsl 的 `force_clk_on` / `force_rail_on` + `clk_summary` 计数变化，可以反推 AHB 的真正投票源（TWRP 内只读/轻写，不动 Windows 卷）。

---

## 57. 压早退率（g39–g41）：不是我们的写造成的；这台机现在在厂商绑定配置下几乎每轮都挂（2026-12-13 03:34–03:44）

### 57.1 结论

1. **"我们的 primer 写寄存器导致早退"——被真机否掉**。g39 把 `Wr()` 全部编译成空操作（`ODIN_POKES=0`，只读），照样挂（`probe.txt` 0 字节）。
2. **"GX 复位被按住"也不是原因**：g40（同样只读）60 s 读数 `0x1008=1`（复位按着）、`0x1010` bit16=0（GX 未上电）—— 但这恰恰是**没人上电时的正常冷态**，并不是故障。
3. **本次最重要的副产物**：只读版 primer 拿到了**Windows 交给我们时的真实冷态**（以前从未拿到过，因为 primer 一来就上电了）：

| 寄存器（5 s，无人写） | 值 | 含义 |
|---|---|---|
| `0x106C` CX | `0xF8222001` | bit0=1 → **折叠（未上电）** |
| `0x100C` GX | `0x00222001` | bit0=1 → **折叠（未上电）** |
| `0x1008` GX 复位 | `0x00000001` | **复位按着** |
| `0x1064` gx_gmu clk | `0x80000000` | halted |
| `0x802C/0x8030` | `0x80000000` | halted |
| `0x1078` AHB | `0x00000000` | bit31=0 |

4. **但早退率没有压下去，反而更糟**：最近 7 轮（g35、g37、g38、g39、g40、g41 挂；g36 活）**6 挂 1 活**。挂的时间窗集中在 **6–90 s**（g39 连 60 s 采样都没有；g40/g41 有 60 s 但没 90 s）。
5. **卷是干净的**：`fsck.ntfs -n` → `NTFS partition ... was processed successfully`（无错误）。所以不是 NTFS 脏累积。
6. **一个反直觉的相关性**：带"上电写"的 g33/g34/g36 **能活到 logon**；只读（GX 不喂电、复位按着）的 g39/g40 **全挂**。这个相关性目前只有 5 个样本，**不能当结论**，但值得记：GPU 处于"死窗口"时，qcdx 的探测更容易挂总线。

### 57.2 这轮做了什么（代码）

`kmd/primer/odinprimer.c` 现在有两个编译开关（默认值就是结论）：

| 开关 | 默认 | 作用 |
|---|---|---|
| `ODIN_POKES` | `1` | 0 = 所有 `Wr()` 变空操作（只读模式） |
| `ODIN_RETRY` | `0` | 1 = 60 s 时重试 `0x1178/0x1078/0x107C/0x1088/0x108C`（**已验证无效，默认关**） |

### 57.3 下一步：先解决"看不见"

现在最大的问题不是猜测错，而是**挂死时拿不到任何证据**：

- `CrashDumpEnabled=0`（为了让机器自己回 TWRP），所以没有 dump；
- 崩溃瞬间 `System.evtx` 也没落盘（g37 抓过，最新记录还停在 11-29）；
- 屏幕看不到。

**建议下次开工第一件事**：开 `CrashDumpEnabled=1`（小内存转储）+ 确认卷上有 pagefile，跑一轮直到挂死，再从 TWRP 把 `Windows\Minidump\*.dmp` 拉下来。小转储里就有 bugcheck 码和出错模块名，能把"WHEA / 看门狗 / 总线挂死"一次性定性。

配套风险：开了 dump 之后机器**不会自己回 TWRP**（要等 dump 写完再重启），必须保留 `AutoReboot=1` 和看门狗兜底。

---

## 58. g42（开小转储）：**今晚的挂死是"静默硬复位"，不是 bugcheck**（2026-12-13 03:44–03:48）

### 58.1 真机事实

1. **死亡窗口第一次被量出来**：g42 的 primer 日志有 **27 行**（5 s 基础 12 行 + 60 s 10 行 + 90 s 5 行），**没有 `P_return`/`P_done`** ⇒ 机器死在 **90–100 s** 之间。之前几轮"5 秒就没了"的，是死在 6–60 s，同一类事件但更早。
2. **开了小转储，但没有产生任何新 dump**：`MinidumpsCount=5` 只保留最近 5 个；卷上 5 个 dump 的 mtime 全是 **2024-04-01**（=前几次会话），**今晚 0 个**。⇒ 今晚的死法**根本没走到 KeBugCheck**，是**硬复位**。
3. **事件日志 / WHEA 也没有**：`Microsoft-Windows-Kernel-WHEA%4Operational.evtx` mtime = `2024-04-02 01:26`（更早的会话），`...WHEA%4Errors.evtx` mtime = 装机时间；`System.evtx` 最新记录停在 11-29。⇒ 复位前连 WHEA 记录都没落盘。
4. 对照：卷上 5 个历史 dump 的码（台账 § 1093 已记）——`0x133` CLOCK_WATCHDOG_TIMEOUT、`0x50` PAGE_FAULT_IN_NONPAGED_AREA、`0xCE`、`0x14E` PNP_DETECTED_FATAL_ERROR ×2。**这些是"干净的 bugcheck"，跟今晚的静默复位不是同一类。**

### 58.2 推断（依据上面 4 条）

时序上最自然的解释：

```
~5 s     primer 上电（读回 60 s 时 CX/GX 都 on、复位全放开）
~55 s    qcdx StartDevice 返回 0xC0000017（真机 549 事件）
~55-90 s dxgkrnl 的适配器恢复/重置路径去碰同一片"死"寄存器窗口
90-100 s 硬复位（无 bugcheck、无 WHEA、无日志）
```

也解释了为什么**所有厂商绑定轮次 `probe.txt` 都是 0 字节**：适配器起不来时 dxgkrnl 卡着显示栈，**shell 根本没起到登录**，所以 Startup 里的 probe 从来没有机会运行。

### 58.3 结论：这条路暂时无法迭代

在"GPU 寄存器接口不通"这个前提下，厂商 `qcdx` 的每一轮都会在 90–100 s 硬复位，**任何探针都来不及落盘**。要在 qcdx 里继续做实验，必须先解决寄存器接口；而寄存器接口正是路线 C 一直在追的东西。

所以下一步不是"再跑一轮 g43"，而是**先决定 harness**：

| 方案 | 内容 | 代价 |
|---|---|---|
| A（推荐） | 回到路线 C：GPU 由我们自己的驱动持有（**这台机在 KMDOD 下是稳定的**），把 AHB/GMU 这个墙在外面解决，等寄存器通了再把设备交回 qcdx | 中，但可迭代（不再每轮硬复位） |
| B | 继续在 qcdx 里打点，靠"90 s 前的最后一行日志"推断 | 高，每轮 3 分钟且信息极少 |
| C | 想办法阻止 dxgkrnl 的恢复重置（例如让 GPU 实例对 dxgkrnl 不可见、只在需要时手工起 StartDevice） | 未知，风险高 |

### 58.4 新知识点（以后不用再查）

- 小转储需要卷上有 pagefile —— **这台机有**（`PagingFiles="?:\pagefile.sys"`，`ExistingPageFiles=\??\C:\pagefile.sys`），所以"开 dump 抓不到"不是 pagefile 的问题，是**根本没走到 bugcheck**。
- `CrashDumpEnabled=3`（小转储）+ `AutoReboot=1` 可以安全共存：只会在**真 bugcheck** 时多花几秒写 200–800 KB。
- 历史 5 个 dump 的码已在台账里，**不要重复分析**。

---

## 59. 用户账户"损坏"的真相：配置文件被 Windows 反复打回临时配置（2026-12-13 03:5x–04:1x）

### 59.1 现象

- 桌面能进，但**设备管理器打不开**、Startup 脚本不运行、无用户写权限
- 用户描述："用户账户已经损坏，没有用户权限的可能性，设备管理器也打不开，脚本可能就没有运行，所以没有自动关机"

### 59.2 证据链（已核实）

| 证据 | 结果 | 含义 |
|---|---|---|
| `SAM\Domains\Builtin\Aliases\00000220`（Administrators）的 `C` 值 | 含 SID `S-1-5-21-...-1000` 的 28 字节 | **MIX4 仍在管理员组**，不是权限被删 |
| `00000221`（Users） | 同样命中 | 账户组关系正常 |
| 修好的 `SOFTWARE` 推回后重启，再看 `ProfileList` | `...-1000` 消失，重新出现 `...-1000.bak` | **Windows 登录时主动把键改名** → 配置文件加载失败 → 临时配置 |
| `Users\MIX4\NTUSER.DAT` mtime / `NTUSER.DAT.LOG1` | 一直不变 / 从来不存在 | 真实配置目录**从未被加载** |
| `Users\TEMP.DESKTOP-IA947QK` | 停留在 2024-04-02 01:26 | 临时配置目录早已存在，Windows 一直复用它 |

结论：**账户没问题、SAM 没问题，坏的是配置文件本身**（NTUSER.DAT 或目录 ACL）。Windows 的规则是：加载失败 → 把 `-1000` 改名成 `-1000.bak` → 建临时配置。所以只改 `State`/`ProfileImagePath` 是徒劳的，下次登录又被打回。

### 59.3 修复方案（已实施）

不再修旧配置文件，直接让 Windows **新建**一个：

```
ProfileList\S-1-5-21-...-1000
  ProfileImagePath = C:\Users\MIX4.new   (REG_EXPAND_SZ)
  Sid              = 01 05 00 00 00 00 00 05 15 00 00 00 56 f5 cc 8e ab 48 fd c2 7e 77 63 48 e8 03 00 00
  State            = 0
  RefCount         = 0
  FullProfile      = 1
  删除 ...-1000.bak
同时删除 SOFTWARE.LOG1 / SOFTWARE.LOG2（否则日志回放会覆盖这些改动）
```

旧目录 `C:\Users\MIX4` 原样保留（数据、脚本都在），只是不再作为登录配置。

### 59.4 我自己犯的两个错（笔误级，但都破坏了证据）

1. **用 `hivexsh -w` 打开待推送的 hive**——违反本项目铁律。虽然后来用 `tools/hiveset` 从原始 hive 重建（md5 `6eddb37c…`），但那一轮 03:59 的启动因此不可信。
2. **在取证前跑了 `fsck.ntfs`（非 `-n`）**——它 `Going to empty the journal ($LogFile)... OK`，把上一次启动写入的元数据**回滚**了。之后看到的 `bootstat.dat`=01:27、`System.evtx`=01:26 全是旧值，**不能**用来判断"Windows 有没有启动"。

规则补充：取证阶段只允许 `mount.ntfs -o ro` + 只读工具；要改卷先取证完再 `fsck`。

### 59.5 primer 未加载（未解决，待查）

04:04 那轮 `OdinPrimer` 已写入 `ControlSet001\Services\OdinPrimer`（`Type=1`、`Start=1`、`ErrorControl=1`、`ImagePath`=REG_EXPAND_SZ `\SystemRoot\System32\drivers\odinprimer.sys`），`odinprimer.sys` 8472 B 也在位，签名用同一张自签证书（`osslsigncode verify` 摘要匹配）。但：

- `Windows\odinprimer.log` mtime 仍是 01:27（旧 r2 的内容，最后一行是 `P_clk1098_60`）
- 该轮没有新 dump

待查方向：
1. `Select\Current`=1（已确认，不是写错 ControlSet）
2. `Start=1` 在 SMSS 阶段 0/1 加载时 `\SystemRoot` 可能还不可写 → `OpenLog` 失败（只影响日志，不影响 240 s bugcheck）
3. 该轮 good2 SYSTEM 里 `AutoReboot` 可能为 0 → bugcheck 后停在蓝屏，不自动重启（与"需手动关机"吻合）
4. 驱动是否真的被 SCM 加载：需要 `System.evtx` 里 7000/7001 事件（本轮 Windows 在跑，等回 TWRP 再取）

### 59.6 对新配置文件的预期

首次登录会走"Preparing Windows"，30–60 s；桌面是全新的，需要重新放 Startup 脚本。以后自动化脚本应放到 **`C:\ProgramData\Microsoft\Windows\Start Menu\Programs\StartUp`**（All Users），这样不依赖具体配置文件。

---

## 60. 账户/桌面故障的最终结论与修复（2026-12-13 04:1x–04:35）

### 60.1 根因（已验证）

`ProfileList` 里存在 `S-1-5-21-...-1000` 键、但 `C:\Users\MIX4` 目录不存在时，Windows **不会**重建目录，而是：

```
登录 → 读 -1000 → 目标目录缺失/不可用 → 判定"配置文件损坏"
     → 把 -1000 改名为 -1000.bak
     → 创建 C:\Users\TEMP.<COMPUTERNAME>[.00N] 临时配置文件
```

临时配置文件的后果正好对上用户看到的现象：**开始菜单点不开、MMC（设备管理器）报"被管理员禁用/被策略阻止"、Startup 脚本不运行、没有写权限**。

这也解释了为什么之前两次"修 ProfileList"（改回 `C:\Users\MIX4`、`State=0`）都无效——只要目录缺失，下次登录照样被打回 `.bak`。

反证：`SAM\Domains\Builtin\Aliases\00000220`（Administrators）的 `C` 值里**含** `S-1-5-21-...-1000`，`00000221`（Users）同样含——账户权限从未丢失；`HKLM\SOFTWARE\Policies` 下无 MMC/SRP/AppLocker 策略。

### 60.2 有效修复

**把 `ProfileList\<SID>` 整条键删掉**（连 `.bak` 一起），让 Windows 在登录时按"新用户"处理，从 `C:\Users\Default` 建配置：

```
hiveset <SOFTWARE> delkey  Microsoft\Windows NT\CurrentVersion\ProfileList\S-1-5-21-...-1000.bak
（同时保证没有 -1000 键）
```

验证（04:35 读盘）：

```
C:\Users\MIX4            2024-04-02 01:37  （由 Windows 新建）
C:\Users\MIX4\NTUSER.DAT  786432 B  01:38   （全新）
```

用户确认："这次好了"。旧数据在 `C:\Users\MIX4.old`（原 `C:\Users\MIX4` 改名而来）。

> [!IMPORTANT]
> 不要用"改 ProfileImagePath 指向新目录"的办法（试过，`C:\Users\MIX4.new` 从未被创建，那次启动连内核都没走到）。**删键**才是正解。

### 60.3 新增能力：开机期 SYSTEM 执行通道

`HKLM\SYSTEM\CurrentControlSet\Services\OdinFix`：

```
Type        = 0x10 (own process)
Start       = 2    (auto)          ← 测完要改回 4 禁用
ErrorControl= 1
ObjectName  = LocalSystem
ImagePath   = %SystemRoot%\System32\cmd.exe /c C:\odinfix.cmd
```

SCM 对"非服务 exe"照样启动，脚本以 **SYSTEM** 身份运行，不需要登录、不需要用户交互。日志写到 `C:\odinfix.log`（GBK 编码，用 `python3 -c "open(...,'rb').read().decode('gbk')"` 读）。

限制（实测）：`Start=2` 阶段太早，`net.exe` / `reg.exe` / `wevtutil.exe` / `whoami.exe` 全部**无输出**（依赖服务未起），只有 `dir` 这类纯文件系统命令可用。要跑这些工具必须在脚本里先 `ping -n 62 127.0.0.1 >nul` 延迟约 60 s（此时已登录）。

### 60.4 primer 日志为什么不落盘

`Start=1`（SERVICE_SYSTEM_START）时卷还没挂载，`ZwCreateFile(\SystemRoot\odinprimer.log)` 每次失败且不重试 → **驱动在跑（150/240/300 s 准时自动重启），但一行日志都没有**。

修法（已实现）：`P()` 只往内存缓冲（16 KB）追加，每个 2 s 节拍调 `Flush()` 重试落盘；首次成功用 `FILE_OVERWRITE_IF` 截断并写入全部积压内容，之后按 `g_LogWritten` 增量追加。这样即使中途硬复位，已采到的数据也能保住。

### 60.5 取证的纪律（又踩一次）

`fsck.ntfs`（非 `-n`）会 `Going to empty the journal ($LogFile)`，把上次启动的 NTFS 元数据回滚——**会销毁刚写下的文件时间戳证据**。规则：取证阶段只用 `mount.ntfs -o ro`；要写盘前先取证完。

另：本机 Windows 时钟停在 **2024-04-02**（RTC 偏移），文件时间都显示 2024，别当成"没写入"。

---

## §61 05:15 —— 0x74 `BAD_SYSTEM_CONFIG_INFO` 的真凶：SOFTWARE hive 脏且日志被我删了

### 61.1 症状

r12 起每一轮起机都"静默复位"（41/60/66 s 回 TWRP），桌面上一律 `BAD_SYSTEM_CONFIG_INFO (0x74)`。而且：

- 换 `SYSTEM` 的**任意**版本（good2 原文件、hiveset 改过的、04:35 确实进过桌面的 `SYSTEM.r5.hive`）→ 都一样 0x74；
- 推上去的字节经**重新挂载后 md5 复核完全一致**（`ff27d9f0…`），所以不是推送/缓存问题；
- `fsck.ntfs -n` 说卷健康，`hivex` 递归遍历三个 hive 结构全部正常（keys/values 计数只差预期的那一个键）。

即：文件是好的、卷是好的、只有 Windows 认为它不是好的。

### 61.2 根因

`HKLM\SYSTEM\...\config\SOFTWARE` 的 base block：**`seq1=3833 / seq2=3832`（不相等）**，而 `SOFTWARE.LOG1/LOG2` **不存在**（只有它没有日志；DEFAULT/SAM/SECURITY/DRIVERS/COMPONENTS 的 LOG1/LOG2 都在）。

`seq1 != seq2` 是 NTFS 事务日志机制里"hive 有未提交事务、必须回放 `SOFTWARE.LOG`"的标记。日志被我**在 r12 删掉了**（当时的理由是"避免旧日志回放覆盖我们的修改"，只该删 SYSTEM 的，软件 hive 不该动）。于是每次启动：脏 SOFTWARE + 缺失日志 → 回放失败 → 内核在装载配置阶段直接 0x74，**与 SYSTEM 内容无关，也与 primer 驱动无关**。

这条错误把后面 5 轮（r12–r15）全部解释成了一件"驱动/注册表编辑器有问题"的假象，白烧了约 20 分钟。

### 61.3 修法（已验证进桌面）

不要试图"恢复日志"（日志已删，内容不可再生），而是**让 hive 自己变成干净 hive**：

```bash
# 拉下来 → 用 hivex 做一次"无改动提交"，它会重写 base block（seq1=seq2，校验和重算）
cp /tmp/SOFTWARE.dirty.hive /tmp/SOFTWARE.clean.hive
./tools/hiveset /tmp/SOFTWARE.clean.hive set-dword 'Microsoft\Windows NT\CurrentVersion' InstallDate 1795911009
# 校验：seq=3834/3834 相等、checksum OK、大小不变（74186752）
adb push /tmp/SOFTWARE.clean.hive /mnt/win/Windows/System32/config/SOFTWARE
```

代价：01:51 之后仍在日志里、未落盘的那部分改动丢失（观测上无影响，桌面正常、配置文件正常）。

r16（05:14，`SOFTWARE.clean` + `SYSTEM.r5`）→ **用户确认"进桌面了"**。这也顺带证明 `SYSTEM.r5.hive` 与 `hiveset` 的编辑流程都没问题。

### 61.4 纪律（新增）

1. **只删你要改的那个 hive 的 `.LOG1/.LOG2`，绝不碰其他 hive 的日志**；删之前先读 base block 的 `seq1/seq2`，不相等就别删。
2. 推 hive 前例行检查：`seq1 == seq2`、checksum、`0x1000 + length == filesize`。
3. 出现 0x74 时先查**所有** hive 的 seq 与 LOG 存在性，而不是只盯着刚改过的那个。

### 61.5 下一步（架构改正）

primer 改成**按需启动**（`Start=3`），由 Startup 文件夹里的 `odboot.cmd` 在桌面就绪后 `sc start`，即"用户态当手、内核态干活"：文件系统与调度器都正常，日志能落盘、`KeDelayExecutionThread` 能真睡。驱动采完样自己 bugcheck 回 TWRP，保持无人值守。

### 61.6 日志通道终于打通（r20，05:32）

关键发现：**`Start=0` 的驱动在开机第 2 秒就进 DriverEntry**（日志里 `P_upentry=0x2`），`P_start` 在 7 秒——所以之前所有"驱动跑了但没日志"的轮次，其实是在卷挂载之前就把活干完了。

三处修正后，`C:\Windows\odinprimer.log` 第一次成功落盘（664 B，28 行）：

1. `Start=1 → Start=0`（只有 BOOT_START 在这台机器上真的会被加载；`Start=1`、以及用户态 `sc start` 都不行）；
2. `KeDelayExecutionThread → KeStallExecutionProcessor` 忙等（不依赖调度器），`P_waitms` 证明延时真睡满；
3. 采样缓冲每 2 秒 `Flush()` 一次，卷一挂上就增量落盘。

r20 原始数据（`ODIN_POKES=0`，纯读）：

```
P_upentry=0x00000002   P_start=0x00000001   P_upstart=0x00000007
P_cx_before=0xF8222001  P_cx_after=0xF8222001     <- CX 域第 7 秒已上电(bit31=1)
P_gx_before=0x00222001  P_gx_after=0x00222001
P_bcr_before=0x00000001 P_bcr_after=0x00000001    <- 0x1008 bit0=1：GX 一直保持复位
P_clk_1064=0x80000000 P_clk_802C=0x80000000 P_clk_8030=0x80000000
P_clk_1078=0x00000000                              <- RBBM 的 AHB 分支是关的
P_cx_60=0x00222001  P_hw_60=0x00005FF4  P_gx_60=0x00222001
P_ahb_60=0x00000000 P_bcr1008_60=0x00000001  P_cfgGX_60=0x00088400
P_clk1098_60=0x80006221
```

结论：60 秒时 GX 仍在复位、AHB 分支仍关 → RBBM 读 0 是必然的，不是总线问题。

### 61.7 `sc start` 在这台机器上不可用（r17/r18）

`StartService 失败 487: 试图访问无效的地址`，**连 3.8 KB 的最小空驱动 `odintiny.sys` 也是 487**。所以不是镜像大小/重定位/签名（boot 期同一镜像能加载），而是 `NtLoadDriver` 这条路径本身在这台机器上不通（`pepprobe.c` 里早有同样的注释）。**不要再把"用户态动态加载"当方案。**

### 61.8 dead-man 定时器（新增基础设施）

`Startup\oddead.cmd`：`ping -n 100` 后 `shutdown /r /t 20 /f`。R19/R21 证明它能在驱动不工作时把机器送回 TWRP。**任何会进桌面的轮次都应该带上它**，这样"无人值守"不再依赖驱动是否加载成功。

### 61.9 r21：寄存器写生效了，RBBM 仍不应答 —— 卡点在 AHB 硬件投票

05:33 起机，`Start=0`、`POKES=1`（写 `0x106C/0x100C/0x1008/0x1064/0x802C/0x8030/0x1078/0x1170/0x1204`）、单次 RBBM 读（beat 40）、`RETURN_SECS=120`。**167 秒回到 TWRP，日志完整**。

> 笔误更正：本轮我在 2 分 40 秒时误判为"挂死"、让你断电。实际只是这轮比预期多花了 ~40 秒（写寄存器后的启动路径更慢），设备自己回来了。教训：**在 `waitboot` 超时之前不要下"卡死"结论**。

写后 vs 写前：

| 寄存器 | r20 纯读 | r21 写后 | 判读 |
|---|---|---|---|
| `0x1008` GX 复位 | `0x1` | **`0x0`**（60/90 s 都保持） | 复位真的解开了 |
| `0x106C` CX 域 | `0xF8222001` | `0xF8220000` | force-on 位被清，域仍上电 |
| `0x100C` GX 域 | `0x00222001` | `0xF8220000` | bit31=1，GX 报上电 |
| `0x1064` | `0x80000000` | **`0x00000001`** | 分支开起来了 |
| `0x802C/0x8030` | `0x80000000` | `0x80000001` | bit31(halt) 仍在 |
| `0x1078` AHB | `0` | **`0`** | 写不进去（HALT_VOTED） |
| `0x1540` | `0x5FF4` | `0x80001FE0` | 状态切换 |
| RBBM `0x0/0x4` | `0` | **`0`** | 仍不应答 |

结论（代码推断）：**电源与复位已经不是障碍，唯一障碍是 `gpu_cc_ahb_clk` 的硬件投票**。它是 HALT_VOTED，软件写无效，投票来自 GMU/固件侧；GMU 没启动，RBBM 就永远读 0。

这也统一解释了历史上"电源/复位全对但 RBBM=0"的所有轮次：不是总线坏，也不是我们序列写错，而是**缺 GMU**。寄存器级抄写走不到这一步，必须让 vendor 的 `qcpep8350`/`qcdx` 把 GMU 启起来，我们的驱动只做"观察者"。

### 61.10 收工状态（05:37）与恢复命令

盘上状态：

| 项 | 状态 |
|---|---|
| `SOFTWARE` | 已修好（`seq` 相等、`LOG1/LOG2` 存在），配置/桌面正常 |
| `SYSTEM` | `ControlSet001\Services\OdinPrimer` 存在但 **`Start=4`（不自动加载）**；`OdinFix Start=4`；`CrashDumpEnabled=0`、`AutoReboot=1` |
| 驱动文件 | `System32\drivers\odinprimer.sys` = **只读版**（`POKES=0 POLL=0 RBBM_BEAT=40 RETURN=120`，md5 `4e63e397…`），即使被误设 `Start=0` 也不会写寄存器 |
| Startup | 空（`oddead.cmd` 已移到 `C:\oddead.cmd`，需要时拷回去即可） |
| 卷 | 未挂载（`UNMOUNTED`） |

新一轮的最小步骤（一轮 ~2.5 分钟，全程无人值守）：

```bash
# 1) 起一轮：primer 开机加载 + 只读采样 + 120 s 自己 bugcheck 回 TWRP
cd <repo>
#    改 Start=0（hiveset，注意先读一遍 seq 必须相等）
#    推 SYSTEM + 驱动，umount，fastboot boot out/uefi-odin-woa-G2.img
#    回到 TWRP 后：adb pull /mnt/win/Windows/odinprimer.log
```

**观察到的 hive 正常态**（供以后核对）：Windows 跑过之后 `SOFTWARE/DEFAULT/SECURITY` 通常是 `seq=N/N-1`（脏）**但 `LOG1/LOG2` 都在**——这是正常的；0x74 只发生在"脏 + 日志被删"的组合。

---

## 62. 2026-12-13 05:40–05:43  r22：厂商栈自己上电 → **20 秒内 SOC 子系统失效蓝屏**

### 62.1 这轮的唯一变量

r21 的结论是"我们自己写寄存器能把 GX 复位解开、两个域都报上电，但 RBBM 仍然读 0，所以缺的是 GMU 的硬件投票"。
r22 因此把**我们的写全部关掉**，把设备重新绑回厂商 KMD，只当观察者：

| 项 | r21 | r22 |
|---|---|---|
| 设备绑定 | `odinKmdod`（我们的 KMDOD） | **`QCDX`**（`{4d36e968…}\0000`，vendor 类键） |
| `Services\QCDX\ImagePath` | — | `\SystemRoot\System32\drivers\qcdxkm8350.diag.sys`（`Start=3`） |
| `AcpiBaseFile` / `AcpiExtFile` | — | `qcdxkmbase8350.bin` / `C:\Windows\System32\drivers\qcdxkmext8350_AND.bin` |
| 我们的寄存器写 | `ODIN_POKES=1` | **`ODIN_POKES=0`（全部 no-op）** |
| 我们的读 | 1 次 RBBM（85 s） | RBBM 20/30/40/60/90 s（实际未跑到） |
| `OdinPrimer` | `Start=0` | `Start=0` |
| `CrashDumpEnabled` | 0 | 0 |

脚本：`out/r22.sh`（= g33 的绑定步骤去掉 ETW/探针/BCD 还原 + 我们的观察者）。

### 62.2 真机日志（05:40:38 `fastboot boot` → 05:41:28 回 TWRP，**50 s**）

`logs/r22/odinprimer.log`（435 B，20 行，最后一次 flush 之后的样本全部丢失）：

```
P_upentry=0x2        P_start=0x1        P_upstart=0x7      P_map=0x1
P_cx_before=0xF8222001   P_cx_after=0xF8222001
P_gx_before=0x00222001   P_gx_after=0x00222001
P_bcr_before=0x1         P_bcr_after=0x1
P_clk_1064=0x80000000  P_clk_802C=0x80000000  P_clk_8030=0x80000000  P_clk_1078=0
P_cb_1170_b=0x1  P_hub_1204_b=0x1  P_cb_1170_a=0x1  P_hub_1204_a=0x1
```

- 之后**没有任何 `P_beat`**：r22 的采样点是 beat 10（20 s），说明机器在 **2 s < t < 20 s** 之间就没了。
- 我们这轮**一次写都没有**（`ODIN_POKES=0` 把 `Wr()` 编译成空操作），所以不是我们打挂的。
- 用户在 05:41:16 看到蓝屏，标题含 **"SOC"**。

### 62.3 结论（真机事实 + 代码推断分开写）

**事实**：不写任何寄存器的前提下，只要把显示设备绑到厂商 `QCDX`，Windows 在启动 20 秒内蓝屏、约 50 s 回到 TWRP。r21（同样的读、同样是 `Start=0` 的 primer，但绑定我们的 KMDOD、由我们写寄存器）活到了 150 s 并自己返回。

**推断**：屏幕上的码几乎必然是 `SOC_SUBSYSTEM_FAILURE (0xEA)`，这是高通 `qcpep8350`/子系统框架在"投票上电后握手超时"时主动 `KeBugCheckEx` 的路径。也就是说：

1. 厂商栈**确实去给 GPU 上电了**（这与 r21 我们看到 CX/GX 域能报上电一致）；
2. GPU 侧**没有应答**这次握手（RBBM 全程 0），PEP 判定子系统失效 → 0xEA；
3. 这比历史上"90–100 s 硬复位"的信息量大得多：**不是我们不会点寄存器，而是 GPU 的应答链条（GMU/固件）在厂商路径里也断着**。

### 62.4 r23 计划（已备好，未执行成功）

- primer 增加 `P_beat`（每 2 s 一行心跳）→ 把死亡时刻精确到 2 s；
- RBBM 采样点改为 beat 6/8/9/10/15/20/30/45（12/16/18/20/30/40/60/90 s），用 `P_rb06hw … P_rb45hw` 区分；
- 打开 `CrashDumpEnabled=3`：这次崩溃发生在 ~20 s，卷已经挂上（日志能 flush 就是证据），**小转储这次有地方可写**（r12 时代的 Phase-1 bugcheck 写不出 dump 是因为那时卷还没起来）；
- 拿到 `crash.dmp` 后用 `out/dmp.py` 读 bugcheck code + 4 个参数 + 栈里的模块。
- 脚本：`out/r23.sh`，驱动 md5 `3744f7ea028488ff0a93c0444c5b8ffe`（10560 B，签名 `Succeeded`）。

### 62.5 运维事故（本轮）

r23 第一次启动用了 `out/r23.sh 2>&1 | tee logs/r23/run.out`，而 `logs/r23` 还不存在 → `tee` 立刻失败、SIGPIPE 把脚本打死；紧接着 05:42:36 手机**从 USB 上整个消失**（adb/fastboot/USB 树都没有），r23 未能执行，磁盘未做任何改动（`.hive` 只在本地生成）。

**教训**：脚本里 `mkdir -p` 在脚本内部，`tee` 的目标目录必须由调用方先建；长管道不要包住会改盘的脚本。

### 62.6 当前盘上状态（r22 留下的）

| 项 | 状态 |
|---|---|
| `SYSTEM` | 设备绑 `QCDX`；`QCDX` = `qcdxkm8350.diag.sys`；`OdinPrimer Start=0`；`CrashDumpEnabled=0`；`AutoReboot=1` |
| `System32\drivers\odinprimer.sys` | r22 版（`POKES=0 POLL=0 RBBM_BEAT=1 RETURN=150`，md5 `e749de55…`） |
| 重启行为 | 现在手动进 Windows 会在 ~20 s 蓝屏并自动重启（属预期，不用管） |

---

## 63. 2026-12-13 05:48–05:52  r23b：厂商绑定下 `\Driver\QCDX` **从未加载**，RBBM 90 秒全程 0（**修正 §62 的归因**）

### 63.1 这一轮为什么先跑“脏卷修复”

r23 的第一次尝试（05:42）在 `tee` 目标目录不存在时被 SIGPIPE 打断，但脚本本身**继续跑完了**：挂 rw（当时卷还干净）→ 推 hive + 驱动 → 开机 → ~20 s 崩 → 05:44:09 回 TWRP。第二次尝试（05:44:11）卷已脏，`mount.ntfs` 只能 ro，**push 全部失败**（`Read-only file system`），却仍然开了机 —— 这是白跑，也是“进桌面”那次的真实配置来源。

`out/r23b.sh` 的修正（以后所有轮次都沿用）：

1. 先尝试直接 `mount.ntfs`；只有挂不上 rw 才 `fsck.ntfs` 清脏标记再挂；
2. 挂载后**断言 `rw`**，不是 rw 就中止、不开机；
3. 推完驱动用 `md5` 对比本地与盘上，**不一致就中止**。

### 63.2 真机日志（05:48:1x 开机 → 05:51:4x 回 TWRP，197 s，**无蓝屏**）

`logs/r23/odinprimer.log`（2514 B，心跳 + 7 次 RBBM 采样）：

| 采样 | 时间 | `0x0000` | `0x0004` | `\Driver\QCDX` | `\Driver\qcpep` |
|---|---|---|---|---|---|
| beat 6 | 12 s | 0 | 0 | `0xC0000034` | `0xC0000024` |
| beat 8 | 16 s | 0 | 0 | `0xC0000034` | `0xC0000024` |
| beat 9 | 18 s | 0 | 0 | `0xC0000034` | `0xC0000024` |
| beat 10 | 20 s | 0 | 0 | `0xC0000034` | `0xC0000024` |
| beat 15 | 30 s | 0 | 0 | `0xC0000034` | `0xC0000024` |
| beat 20 | 40 s | 0 | 0 | `0xC0000034` | `0xC0000024` |
| beat 30 | 60 s | 0 | 0 | `0xC0000034` | `0xC0000024` |
| beat 45 | 90 s | 0 | 0 | `0xC0000034` | `0xC0000024` |

- `P_beat=1…50` 全齐 → 整轮跑到 240 s？不，跑到 beat 50（100 s）后由 150 s 收尾（本轮 `RETURN_SECS=150`），**没有蓝屏、没有转储**（`Minidump` 里最新仍是旧的 `0xDEAD0002/90 s`）。
- `0xC0000034` = `STATUS_OBJECT_NAME_NOT_FOUND`：**`\Driver\QCDX` 在 12–90 s 之间任何时刻都不存在**。
- `0xC0000024` = `STATUS_OBJECT_TYPE_MISMATCH`：`\Driver\qcpep` 这个探查写法命中了一个非 driver 类型对象，只能说明 qcpep 侧有东西在，**不能**当作“qcpep 已加载”的证据（笔误风险，已在下面记）。

### 63.3 撤回 §62.3 的归因（笔误）

§62 写的是“r22 的 0xEA 是厂商 qcdx 的 AddDevice 把机器打挂”。r23b 证明：**同样的绑定下 qcdx 根本没加载**（至少 12 s 之后没有 driver object），而这一轮完全没崩。所以：

- r22 的 0xEA **不能**再归给 qcdx 的 AddDevice；
- 它更像一次**间歇性**的 PEP/子系统上电握手失败：同一份盘上配置，r22 崩、05:44 那次进桌面、r23b 跑满 150 s。

### 63.4 新的核心问题

不是“谁上电”，而是：**为什么厂商 KMD 在这台机器上每轮都加载不起来？** 两种可能，必须用 Windows 侧证据区分：

1. 镜像被拒（签名/目录/版本）→ 服务加载失败，设备进 Code 39/52；
2. dxgkrnl 在 AddDevice 之后仍返回 `0xC0000182` → 设备 Code 31，驱动随即卸载（这正好解释“12 s 起查不到 driver object”，历史 §42/43 就是这个结论）。

### 63.5 r24：把问题交给 Windows 自己回答

- 盘上 hive 直接用 r23b 那份（厂商绑定 + `CrashDumpEnabled=3` + `OdinPrimer Start=0`）；
- primer 换成**纯心跳**版（`ODIN_RBBM_BEAT=0`、`RETURN_SECS=240`、md5 `e44007ed…`），不再碰 GPU 寄存器；
- 登录时跑 `probe.ps1`/`probe2.ps1`，写 `C:\woa-diag\probe.txt`：设备 Problem/ProblemStatus、`Kernel-PnP` 里 1A36 的失败 status、`QCDX` 服务状态、`diag.sys` 的 `Get-AuthenticodeSignature`、dxgkrnl 两个通道；
- `out/r24.sh`，等待上限 400 s。

**注意**：`woaprobe.cmd` 这一轮被放进了 Startup，下一轮必须显式删掉，否则每次登录都会跑探针。

---

## 64. 2026-12-13 05:52–05:58  物证：厂商 KMD **确实加载**；两处笔误修正

### 64.1 这一轮的意外收获：小转储真的能写

r24 打开 `CrashDumpEnabled=3` 后，150 s 那次 bugcheck（`0xDEAD0002`，P1=150）**写出了小转储** `C:\Windows\Minidump\040224-12015-01.dmp`（997024 B）。说明崩溃点（≥150 s）时卷与分页文件都可用，转储通道成立 —— 这条以后要写进所有 crash 类轮次。

### 64.2 转储里的模块表（真机物证）

`out/dmp.py` 解析 `logs/r24/crash.dmp`，已加载模块中：

| 模块 | 大小 | 结论 |
|---|---|---|
| `qcdxkm8350.diag.sys` | 3960K | **厂商 KMD 在内核里驻留** |
| `qcpep8350.sys` | 2860K | PEP 已加载 |
| `odinprimer.sys` | 40K | 我们的观察者 |
| `dxgkrnl.sys` | 4796K | 正常 |

### 64.3 笔误 1：`\Driver\QCDX` 查不到 ≠ 驱动没加载

r23b 的 `P_drv_qcdx=0xC0000034` 被我读成“厂商驱动从未加载”，**错**。物证是它就在内核模块表里。
更可能的解释：**驱动的对象名不是服务名 `QCDX`**（历史 `ServiceOld=qcdxkm8350`，PnP 很可能按 INF 的服务名加载），或者我的 `ObReferenceObjectByName` 参数/类型判断有问题（`\Driver\qcpep` 返回 `0xC0000024`「类型不匹配」也提示这个探查本身不可靠）。

⇒ **以后不要再把 `\Driver\<svc>` 查不到当作“没加载”的证据**；要证明加载，用转储模块表或 `Win32_SystemDriver`。

### 64.4 笔误 2：§62.3 / §63.3 的归因反复

- §62.3：说 0xEA 是 qcdx 的 AddDevice 打挂 → 证据不足。
- §63.3：因为“查不到 driver object”就反过来说“不是 qcdx” → 现在这条也不成立，因为查不到是我的探针问题。
- **当前立场（证据不足，不下结论）**：r22 的 0xEA 由厂商绑定/厂商驱动**参与**（r21 同样的观察者、不绑厂商时 150 s 内无崩溃），但具体在 AddDevice、PEP 上电还是 dxgkrnl 启动阶段，**尚未证明**。

### 64.5 探针为什么 0 字节

`woaprobe.cmd` 被放到 `C:\Users\MIX4\...\Startup`，但这台机器 `C:\Users` 下有 `MIX4`、`woa`、`TEMP…` 多个配置，实际登录用户不一定是 `MIX4`。⇒ 探针必须放 **`C:\ProgramData\Microsoft\Windows\Start Menu\Programs\Startup`（All Users）**。

### 64.6 r25：把设备状态问清楚

- 同样的厂商绑定（`qcdxkm8350.diag.sys`、`AcpiBase/Ext`、DriverVersion 属性都不动）；
- primer：纯心跳，`RETURN_SECS=300`，md5 `5f4fe850…`；
- 探针：`out/r25probe.ps1` + `out/r25probe.cmd` → ProgramData Startup，逐行写 `C:\woa-diag\r25.txt`，完成后写 `r25.done`：
  - `Get-PnpDevice -Class Display`（Status/Problem/ProblemDescription）
  - 该 devnode 的 `DEVPKEY_Device_ProblemStatus` / `DriverVersion` / `DriverDesc` / `Service` / `DriverInfPath` / `ConfigFlags`
  - `Win32_SystemDriver` 里 `qcdx|qcpep|odin` 的 `State/Status/StartMode/PathName`
  - `sc query/qc QCDX`、`sc query qcpep`
  - `Get-AuthenticodeSignature` 对 `qcdxkm8350.diag.sys`
  - `Kernel-PnP` 里含 `1A36` 的事件（带 status）
  - `DxgKrnl-Admin` 最近 20 条、`pnputil /enum-devices /class Display`
- 脚本 `out/r25.sh`，等待上限 400 s。

**要回答的问题**：设备到底有没有 Start 成功？`Problem` 是 31（驱动无法启动）/ 39 / 52，`ProblemStatus` 是不是 `0xC0000182`？`QCDX` 服务的 `State` 是 Running 还是 Stopped？

---

## 65. 2026-12-13 05:58–06:11  r26：`odinlab` 脚本实验室跑通；固件找到；GMU 路线的真实卡点

### 65.1 新工具 `odinlab.sys`（这一轮的真正产出）

`kmd/lab/odinlab.c` + `kmd/lab/build_lab.sh` → `out/odinlab` 签名驱动（11576 B，md5 `c4856240…`）。

- boot-start（`Start=0`），从 `C:\woa-diag\lab.txt` 读脚本，逐条执行；
- **每条命令前先落盘**（`> cmd`），执行后立即 flush → 硬复位后仍能看出是**哪一行**打挂的；
- 默认只允许两个窗口：RBBM `0x03D00000`、GPUCC `0x03D90000`；其它窗口必须 `allow <hexbase>` 显式解锁；
- 命令：`allow/r/w/s/poll/l`；
- 150 s 兜底 `KeBugCheckEx(0xDEAD0003)`。

`out/r26.sh` 把服务 `OdinLab` 写进 hive 并推脚本，一轮 3 分钟跑完 12 条命令 / 约 320 个寄存器读数。

### 65.2 真机结果（uptime 4–7 s，脚本完整跑完）

`logs/r26/lab.out`（14815 B）：

| 寄存器 | 值 | 说明 |
|---|---|---|
| `0x1010` | `0x00088400` | GX GDSCR 配置（`CFG_GDSCR` 域） |
| `0x100C` | `0x00222001` | GX GDSC：bit0=1（SW collapse，未上电），bit31=0 |
| `0x106C` | `0x00222001` | CX 侧同上 |
| `0x1054` | `0x80004221` | 分支（halt 位已清） |
| `0x1064/0x1068` | `0x80000000 / 0x0` | gx_gmu 分支仍 halt |
| `0x1078` | `0x00000000` | AHB：halt 位 0（=未起） |
| `0x1098/0x109C` | `0x80006221 / 0x80000001` | 另一组分支，状态与 0x1054 类似 |
| `0x158C` | `0x003C0011` | 唯一非 0 的高位寄存器 |
| `w 0x1078=1` → `poll` | **TIMEOUT，回读 `0x0`** | AHB 写不进去（HALT_VOTED），同轮内写→轮询→回读三证据 |
| RBBM `0x0..0xC` | 全 `0x0` | 写前写后一致 |

⇒ 结论不变但更硬：**软件路径无法让 RBBM 应答，AHB 由硬件投票控制**。

### 65.3 GMU 固件（关键收获）

`vendor_a`（Android，erofs）已挂载并取出，存于 `fw/`：

| 文件 | 大小 | md5 |
|---|---|---|
| `a660_gmu.bin` | 55256 | `179caf2e…` |
| `a660_zap.elf` | 14264 | `9fc4818e…`（**与包里的 `odin_a660_zap.mbn` 不同**，注意） |
| `a660_sqe.fw` | 40496 | `08b7662c…` |

厂商 Windows 包里**没有** GMU 微码（`qcdxkmbase8350.bin` 只是 `ENGINES/MMUINFO/SMMU/THERMAL_DOMAINS` 配置表），所以这是唯一来源，必须留着。

### 65.4 「自己启 GMU」的可行性评估（诚实版）

需要的链条：GPUCC 时钟（gmu_clk/gmu_ts_clk/ahb）→ CX/GX 上电 → GMU 内存（GPU SMMU/MMU 的 `GraphicsGmuPT`）→ 载入 `a660_gmu.bin` → 释放 CM3 复位 → HFI 握手。

两个硬卡点：

1. **AHB 是 HALT_VOTED**（65.2 实测）。这类时钟只有 **RPMh/AOP 硬件投票**能给，软件写无效。Windows 侧没有 AOP 驱动，唯一代理是 **qcpep**（r25 证明它在 RUNNING）。
2. **GMU 内存要走 GPU SMMU**（`qcdxkmbase8350.bin` 明写 `ArmSmmuV2`/`GraphicsGmuPT`），从零实现工作量很大。

⇒ **下一步不是写 GMU 驱动，而是先拿到「电」**：让我们自己的驱动调用 qcpep 的 PEP 接口替 GPU 投票（qcdx 在 `DxgkDdiAddDevice` 里就是调 `iface+0x28`）。这一票成功 → `0x1078`/RBBM 才可能应答 → 也就达成了最初的目标「我们的驱动能读 GPU 寄存器」。

### 65.5 r25 的结论并入（同一晚，设备侧证据）

- 设备 `Code 43 CM_PROB_FAILED_POST_START`；`DxgkDdiStartDevice` 被调用并返回 `0xC000009A`（4 次重试）；
- 真驱动节点是 `display.inf` + 扩展 `oem43.inf`（`oem42.inf` 只挂在幽灵节点 `ACPI\QCOM1A36\1` 上）；
- 签名检查 `Get-AuthenticodeSignature` 对 diag 驱动报 `UnknownError`（未观察到基本约束扩展）—— 但驱动确实加载了，说明 CI 接受它，这条不必再追。

### 65.6 收工状态（06:11）

| 项 | 状态 |
|---|---|
| `SYSTEM` | `OdinPrimer/OdinLab/OdinFix` 全部 **`Start=4`**；`CrashDumpEnabled=0`；`AutoReboot=1`；seq `3016/3016` 干净 |
| GPU 绑定 | 仍是厂商 `QCDX`（`qcdxkm8350.diag.sys`）→ 手动进 Windows 会看到 Code 43 的设备，但**不会蓝屏、不会自重启** |
| `ProgramData\...\Startup` | 已清空（`r25probe.cmd` 已删） |
| 卷 | **UNMOUNTED** |
| 本地产出 | `fw/a660_*`、`kmd/lab/`、`out/odinlab.signed.sys`、`out/lab.txt`、`out/r26.sh`、`logs/r26/lab.out` |

恢复命令（下一轮）：

```bash
cd <repo>
# 改 lab.txt 后：
out/r26.sh          # 自动 fsck → 推 hive/驱动/脚本 → 开机 → 150 s 自回 → 拉 lab.out
```

## §67 战略转折：上游同 SoC 的完整方案（2026-12-13 06:36）

用户提供了 `agcarbajo/Port-Windows-11-Galaxy-Z-Fold3`（Galaxy Z Fold3 = SM8350 + Adreno 660，与本机同 SoC）。

**结论：它做的正是我们缺的那一半——自带 WDDM 2.0 miniport 直接启 GMU，不依赖把 qcdx 跑起来。**

### 真机/离线证据
- 三个固件 sha256 与本机逐一相同（`gen_kmd_firmware.py` 的硬编码校验直接通过）：
  - `a660_gmu.bin` 6bb9360a…94e2b
  - `a660_sqe.fw` f911a4ba…6204bb
  - `qcdxkmbase8350.bin` 13ede4df…c9189
- 上游 INF 的硬件 ID 是 `ACPI\QCOM1A36`，与本机 GPU 节点完全一致。
- **本机 clang/lld 一次编译通过**：9 个编译单元 0 error；只需去掉 `libcntpr` 顺序问题、按上游顺序链接 `ntoskrnl+hal+displib+bufferoverflowfastfailk+libcntpr+cng`。
  - 产物 `kmd/q2qa660/out/Q2qA660Pnp.sys` 511,488 B；测试签名后 `out/Q2qA660Pnp.signed.sys` 517,760 B，md5 `32642fb1…`。
- 它在 UEFI 侧用 `Q2qL3cVoteDxe`/`Q2qL13cVoteDxe` 做时钟/L3C 投票——**这正是我们 `0x1078` 永远为 0 的另一半答案**（HALT_VOTED 的票只能来自 UEFI/RPMh）。
- 它要求 `qcpep` 使用打了 3 条指令补丁的 LMH 版（否则 0x133 DPC watchdog），并且 `qcppx` 必须禁用（0x9F）。

### 本轮踩到的坑（笔误）
- r27 用 `NtShutdownSystem` 做「干净关机」→ 在 uptime 4 s 阻塞死锁，机子卡在转圈。**已回退为确定性 bugcheck**。
- r28 读 `0x03D90000` → SoC 硬复位（GPUCC 只有 ≥ `+0x1000` 安全），已把窗口下限改成 `0x03D91000`。
- r30–r32 日志停在 `> s` / `s-enter` 之后：**不是驱动崩，是机子在 5–15 s 之间整体卡住**（死手 150 s 仍能执行，说明内核活着），与绑定 QCDX 时 qcdx StartDevice 失败的时间点吻合。
- 提速成果：`fsck.ntfs -d`（清脏位）+ 挂载 = **0.20 s**，取代原来 60 s 的完整 fsck；单轮从 283 s 降到 ~51 s。

### 下一步（夜间自动）
1. 装上自编译 miniport，绑定 `ACPI\QCOM1A36`，60 s 看门狗，回收 `System32\LogFiles\Q2qGpu` 日志。
2. 按日志逐条修：ZAP 需要 `a660_zap.elf` + `approval.bin`（后者上游未发布；先看缺它时驱动是否仍能启 GMU）。
3. UMD（Mesa freedreno/turnip/zink）尚未发布，是拿到 D3D/Vulkan 的最后一块。

## §68 夜间自动轮 r33–r36：40 秒自杀是我自己造成的（2026-12-13 06:56）

### 真机日志

| 轮次 | 配置 | 结果 |
|---|---|---|
| r33 | `OdinProbe`（**Start=1**）指向 `Q2qA660Pnp.sys`；GPU 节点 `ConfigFlags=1` 禁用；早期诊断改成"非易失 + `ZwFlushKey`" | lab 只写到 `s-enter`；96 s 自回。**完整 15 MB hive**：`Parameters\EarlyAttempts=0`、无 `EarlyDiag` 键、`LogFiles\Q2qGpu` 空。 |
| r34 | GPU 节点改回 PnP 绑定（Start=3），新增 `OdinReport` 服务（SCM 直接跑 `powershell.exe -File probe2.ps1`） | 同样只到 `s-enter`；**51 s** 就回来（比 r33 更快）。hive 拉取被我写成 `cp` 后立刻 `pull`，只拿到 1.5 MB 截断文件（笔误）。 |
| r35 | 早期诊断改成**文件版**（`\SystemRoot\woa-diag\q2q-early.log`，`FILE_WRITE_THROUGH`），**删掉全部 `ZwFlushKey`**，`CrashDumpEnabled=3` | **lab 跑满**：`s-done` → `t=0x41`(65 s) → `diag` → `bye`，机子不再 40 s 自杀。但仍然：**没有 `q2q-early.log`**、`EarlyAttempts=0`、无 journal、无 `probe.txt`、无新 minidump。 |

### 结论（真机）

1. **r33/r34 的"40 秒自杀"是我自己造成的**：在 `DriverEntry`（boot-start 上下文）里对 SYSTEM hive 做 `ZwFlushKey`，把加载线程卡住，随后看门狗 bugcheck。r35 去掉 flush 后 65 s 全程健康。**这是我上一轮的笔误，已修掉。**
2. **miniport 的 `DriverEntry` 从来没执行过**：
   - PnP 路径（Start=3，节点绑定我们）→ 无日志；
   - SCM 路径（Start=1，`OdinProbe` 指向同一文件）→ 无日志；
   - 而 `de_enter` 是 `DriverEntry` 的第一行，写文件不依赖注册表/日志目录。
   → 说明卡在**镜像加载**阶段，不是我们的驱动代码。
3. 用户态"服务跑 PowerShell"这条路**暂时无效**：r34/r35 都没有 `C:\woa-diag\probe.txt`。要么 SCM 没走到，要么 PowerShell 作为服务被 1053 杀掉。
4. 本机历史上的 5 个 minidump（已拉回 `logs/dumps/`）bugcheck 码：`0x133`（DPC watchdog）、`0x14E`×2、`0xCE`、`0x50` —— 这个平台的卡死基本都是**看门狗**型，不是硬复位。这也解释了之前"转圈"却不掉电的现象。

### 代码推断

- **我们镜像的真实 import 表**（新写的 `/tmp/imp2.py`，带参数）：`ntoskrnl.exe 91` + `HAL.dll 3` + `cng.sys 3`，**没有 dxgkrnl**。
  - 之前 `tools/imp.py` 里 `P='out/odin-gpu-pkg/qcdxkm8350.sys'` 是**硬编码**，过去几轮我误把厂商 qcdx 的 import 表当成了我们的（笔误，已改用 `/tmp/imp2.py`）。
  - `DxgkInitialize` 是 **displib.lib 里的静态实现**（0x4a148）：它先按 `DXGKDDI_INTERFACE_VERSION` 校验（0x2005 = WDDM 2.0 在白名单里），然后运行时解析真正的入口再 `blr x15` 调用——所以不需要 import dxgkrnl。
- `CNG`/`KSecDD` 都是 `Start=0`（随内核早期加载），`dxgkrnl` 在 `Video Init` 组；因此"导入的模块还没加载"不是失败原因。
- PE 结构：`.data` 虚拟 2.2 MB / 原始 2.5 KB（BSS 大块），固件数组在 `.rdata`（195 KB）；`DllCharacteristics=0x81E0`（DYNAMICBASE|NX|INTEGRITYCHECK），`.reloc` 仅 376 B。`odinlab.sys` 同样带 INTEGRITYCHECK 且能加载，所以**不是 INTEGRITYCHECK 的问题**。

### 本轮新增工具

- `kmd/min/odinmin.c` + `build_min.sh`：**4840 字节**的极简探针驱动，只 import ntoskrnl，`DriverEntry` 写 3 个非易失值到 `Services\OdinMin\Diag` 后返回成功。
  - r36 用它同时测三件事：`OdinMin`（Start=1，SCM 启动时加载）、`OdinMin2`（Start=4，lab 在 35 s 时 `ZwLoadDriver` 加载）、miniport 依旧不参与（节点禁用）。
  - 判定：odinmin 有日志 → 加载器/签名/工具链都正常，问题只在 miniport 镜像本身；odinmin 也无日志 → 这台机器的"新镜像加载"整体不可用（那就是完全不同的方向）。
- `out/lab36.txt`、`out/r36.sh`。

### 下一步
1. 读 r36：`Services\OdinMin\Diag` 是否有 `enter/done`，以及 `loadmin` 的 `ZwLoadDriver` 返回码。
2. 若 odinmin 能加载而 miniport 不能 → 逐项比对两个 PE（`PAGE` 段名、`.pdata`、BSS 大小、`displib` 的 PAC 指令 `pacibsp`），必要时把 miniport 精简成"空壳 DriverEntry"逐步加回去。
3. 用户态报告改走 `BootExecute`（SMSS 早期原生 exe）或直接做一个 ARM64 小 exe 注册成服务，避免 PowerShell。

---

## §69 r41/r42：把"镜像加载失败"这个结论彻底推翻（重大笔误更正）

### 结论（真机日志）

**我们的驱动镜像从一开始就能加载，`DriverEntry` 一直在执行。之前 8 轮"没有日志 ⇒ 没加载"的判断是错的。**

证据（r42，`logs/r42/lab.out`）—— odinlab 新增的 `drv` 命令直接查对象管理器：

```
> drvlab   drv st=0x00000000 start=0xFFFFF803_C1C70000 size=0xF000    (对照，一直能跑)
> drvmn    drv st=0x00000000 start=0xFFFFF803_C3360000 size=0x4000    (OdinMin 4.8 KB)
> drvlt    drv st=0x00000000 start=0xFFFFF803_C2780000 size=0x1D000   (我们的 miniport 镜像 100 KB)
> drvreal  drv st=0xC0000034                                          (Q2qA660Pnp 服务 Start=4，本来就没加载)
```

`st=0` + 有 `DriverStart`/`DriverSize` ⇒ 镜像已被映射、`DriverObject` 已注册、`DriverEntry` 返回了成功（失败会被回滚删除对象）。

### 根因（代码推断 + 已验证）

- `Start=0` 的 `DriverEntry` 运行在 **NTFS 还没挂载** 的阶段。`ZwCreateFile(L"\\SystemRoot\\woa-diag\\q2q-early.log")` 在那里**静默失败**（返回码被丢掉），所以 `q2q-early.log` 从来没出现过。
- `odinlab` 能写，是因为它在**系统线程里 t≈3-4 s** 才写文件；`OdinMin` 的注册表 `ZwFlushKey` 同理也落在那个死区里。
- 我因此把"没有日志"读成"没有加载"，连带把 `0xC0000018` 的运行时 `ZwLoadDriver` 结果也当成了全局结论。**这是本夜最大的一次误判，记为笔误。**
- 附带更正：`Q2qLoadTest` 只有 99,840 B 是因为 `ODIN_LOADTEST` 提前 return，导致所有 `DxgkDdi*` 回调被编译器当死代码删掉；不是源码缺文件。真正的完整镜像是 **512,512 B**，与之前那版 518,272 B 同源。

### 修复

`q2q_gmu_cold_pnp.c.inc`：
- `q2q_early_note()` 改成**只写内存环形缓冲**（128 行 × 72 B），不再碰文件系统。
- 新增 `q2q_note_thread()`：`DriverEntry` 第一行 `q2q_note_start()` 起系统线程，每 2 s 把缓冲追加落盘（第一次在 t≈4 s，正好在 NTFS 挂好之后），跑 30 分钟。
- 好处：即使 `DxgkInitialize` 或 `StartDevice` 卡死，之前所有 note 也已经落盘。

### 已验证的副产品

- **用户态服务可用**：r40 `svcmarker.txt` = `ok`；r41 `wd.cmd` 写出 `wd.log` 且 `shutdown /r /t 100 /f` 返回 `rc=0`。⇒ 以后有不依赖内核的自动返回手段。
- 目前唯一的"回 TWRP"手段仍然可靠：odinlab 的 dead-man（Group `Boot Bus Extender` Tag 1，最早加载）。

### 下一步（顺序）

1. r43：完整 512 KB miniport 以 `Start=0` 装载（devnode 仍 `ConfigFlags=1` 关闭），只跑 `DriverEntry` + `DxgkInitialize`，看 note 链与新加的 `drvreal`。
2. r44：放开 devnode（`ConfigFlags=0`）⇒ `AddDevice`/`StartDevice` ⇒ 真正碰 GPU（PEP/GMU/时钟）。这是第一次让驱动碰硬件，风险点是 `GPUCC` 与 TCM。
3. 后续才是 GMU 固件、zap approve、显示路径、Mesa 用户态。

---

## §70 r43–r47：`DxgkInitialize` 成功；"秒死"是自己人打自己人

### 结论（真机日志）

1. **r47：我们的 miniport 已经是这台机器上合法的 WDDM 小端口驱动。**
   `logs/r47/journal/entry.jsonl` 只有一行，但正好是我们要的：
   ```
   {"stage":"dxgk_initialize_late","ntstatus":0,"gpu_work_possible":true}
   ```
   `ntstatus=0` = `DxgkInitialize` 成功。同一轮 lab 在 4 s / 19 s / 31 s 三次查 `\Driver\Q2qA660Pnp` 都是 `st=0`（驱动全程驻留），系统健康，31 s 按剧本 bugcheck 回 TWRP（72 s 到 recovery）。
2. **r43/r45 的"进入 Windows 后 5–15 s 就重启"不是硬件问题，是我自己的日志线程。**
   r45 的 minidump：`bugcheck=0xCE DRIVER_UNLOADED_WITHOUT_CANCELLING_PENDING_OPERATIONS`，`param1=0xFFFFF803_33A95868` 正好落在 r45 那轮驱动被映射的地址区间 `0xFFFFF803_33A90000`。即：驱动被 PnP 停掉/卸载时，我在 `DriverEntry` 里起的 note 线程还在跑 → 蓝屏。**笔误，已修**（`unload()` 里先 `Q2qStopping=1` 再 `KeWaitForSingleObject` 最多 3 s）。
3. **真正的加载顺序问题（r46 证明）：** 以前在 `DriverEntry` 里直接 `DxgkInitialize`，那时 dxgkrnl（`Start=1`）还没起来 → 注册失败 → `DriverEntry` 返回失败 → 驱动被卸载。r46 的 journal 只有 `dxgk_ddi_unload` 一行，lab 在 22 s 查对象已变成 `0xC0000034`（对象不存在），完美对上。
4. 修法（r47 起采用）：`DriverEntry` 立即返回成功，把 `DxgkInitialize` 推迟到系统线程 t≈11 s（dxgkrnl 就绪后），失败重试 4 次（11/21/41/71 s）。同一个线程每 1 s 把 note 缓冲落盘。

### 副产物：早期日志为什么一直写不出来

- `q2q_early_note` 现在只写内存环形缓冲，落盘由线程做；但 `C:\woa-diag\q2q-early.log` 仍然写不出来。
- 原因：**`C:\woa-diag` 目录是 adb/TWRP 建的，内核无法在该目录里创建新文件**；而 `\System32\LogFiles\Q2qGpu`（我们脚本 mkdir 的）可以建文件 —— r47 的 journal 就是证据。
- 修法：轮次脚本里预先 `: > /mnt/win/woa-diag/q2q-early.log` + `chmod 666`，驱动端用现有文件的追加路径即可（r48 起）。

### 阶段状态

| 环节 | 状态 |
|---|---|
| 镜像能被加载（Start=0） | ✅ 已验证（`\Driver\...` 对象存在） |
| `DxgkInitialize` 注册成功 | ✅ r47 ntstatus=0 |
| 驱动驻留、不卸载 | ✅ r47 全程 st=0 |
| PnP `AddDevice`/`StartDevice` 被调用 | ❓ r48 用 note 链确认 |
| 碰 GPU 硬件（PEP/GDSC/时钟/TCM/GMU） | ⏳ 用 `Parameters\Stage` 阶梯逐级放开 |

- `Stage` 含义：0 = 立即返回；1 = +`DxgkDdiGetDeviceInformation`+资源翻译；2 = +`exercise_pep_and_mmio`（PEP 打开、GDSC/时钟读取）；3 = +完整 GMU 启动（默认）。

### 下一步
1. r48：Stage=0 + 预建日志 → 拿到完整 note 链，确认 PnP 是否真的走到 `AddDevice`/`StartDevice`。
2. 若 PnP 不来（devnode 还是 Code 39 状态）：让用户态看门狗在 t≈20 s 执行 `pnputil /restart-device "ACPI\VEN_QCOM&DEV_1A36&SUBSYS_AND08350&REV_000F\0"`，强制 PnP 重新走一遍。
3. Stage=1 → 2 → 3 逐级放开，每级只允许新碰一小块硬件，任何一级挂掉都能定位到具体那一行。

---

## §71 r48–r52：PnP 从来就没启动过这个设备节点（Code 39 的真因）

### 结论（真机日志）

1. **r50：注册成功，但 PnP 没有调用 `AddDevice`。**
   `logs/r50/journal/entry.jsonl` 按时间顺序：
   ```
   dxgk_initialize_late ntstatus=0          <- t≈12.4 s 注册成功
   de_enter / gate_* / journal(0xC000003A) / trace / de_deferred
   dxgk_late ntstatus=0 / journal_dir 0 / journal_late
   ```
   注意：**完全没有 `add_enter` / `st_enter`**。同时 `logs/r50/SYSTEM` 里
   `Services\Q2qA660Pnp\Enum` 这个 PnP 绑定成功后必然出现的子键**不存在**
   （`odinKmdod`、`QCDX` 也都没有，说明它们现在也没被绑定）。
   ⇒ PnP 根本没走到"启动这个 devnode"这一步。
2. **r50：注册成功之后整机开始"生病"。** lab 的 2 s 睡眠实际耗时 15 s
   （uptime 4 s → 19 s），再下一个 2 s 睡眠又花 12 s，t≈31 s 完全冻死，
   最后由 OdinLab 看门狗 0xDEAD0003 收回。
   r49（同一形状、旧镜像）同样在 t≈5–9 s 就失去响应，`s 15000` 从未返回。
3. **r51：`Start=1` 是真的不加载，不是误判。** `Start=1` 时 lab 在 4 s / 19 s / 31 s
   三次查 `\Driver\Q2qA660Pnp` 全是 `0xC0000034`，整轮 43 s **完全健康**
   （全部睡眠都准时）。⇒ SCM 在启动阶段就是不肯加载这个镜像；
   而"整机生病"只在"注册进 dxgkrnl 且注册成功"之后出现。
4. **r52 起换绑定方式（关键发现）。** 在 `SYS.idle.hive` 里查到这台机器历史上
   **成功绑过自定义显示驱动**：
   ```
   设备实例: Service=odinKmdod  Driver=Class\{4d36e968-...}\0002  ConfigFlags=0
   Class\0002: InfPath=oem42.inf  InfSection=QCDX_Inst_Base.NT  DriverDesc=Odin Display Only Adapter (KMDOD)
   Services\odinKmdod: Start=3 (按需)  Type=1  ErrorControl=1  无 Group/Tag
   ```
   `Start=3` = 由 PnP 在设备启动时 `NtLoadDriver`：**那时 dxgkrnl 一定已经就绪**，
   `DriverEntry` 里可以同步 `DxgkInitialize`，注册发生在 dxgkrnl 去找 miniport
   **之前**。这正好补上 r50 的时序漏洞（r50 是 12.4 s 才注册，PnP 早就试过了）。

### 代码推断（未经真机验证）

- WDDM 小端口是"库"：`DxgkInitialize` 把 DDI 表挂到 dxgkrnl 的驱动列表里，
  dxgkrnl 在 devnode 启动（`AddDevice`）时按 devnode 的 `Service` 名去匹配。
  r50 的顺序是「PnP 先试 → 我们 12 s 后才注册」⇒ 必然 Code 39，且不会被重试。
- 因此 Code 39 不是"镜像坏了/签名不对"，而是**注册时序**问题。
  `Start=3` + `DriverEntry` 内同步 `DxgkInitialize` 是正确的形状。

### 本轮改动

- `q2q_gmu_cold_pnp.c.inc`：`DriverEntry` 现在**先同步尝试** `DxgkInitialize`；
  成功则置 `Q2qInitDone`，失败仍由线程在 11/21/41/71 s 重试（保留 `Start=0` 兜底）。
  新镜像 md5 `38c9e770a1a313eb8a5066457c076f4e`。
- `out/rr.sh`：参数化 `STARTO`（Start 值）、`DRVKEY`（Class\000X）、`SYSIMG`；
  `Start=3` 时自动删掉 Group/Tag、`ErrorControl=1`。
- r52 配置：`Start=3` + `Driver=Class\0002` + `Service=Q2qA660Pnp` + `Stage=0`。

### 阶段状态

| 环节 | 状态 |
|---|---|
| 镜像能被加载（Start=0） | ✅ |
| `DxgkInitialize` 注册成功 | ✅ r47/r50 ntstatus=0 |
| PnP 调用 `AddDevice` | ❓ r52 首次用「按需绑定」验证 |
| 碰 GPU 硬件（PEP/GDSC/TCM/GMU） | ⏳ `Parameters\Stage` 阶梯 |

## §72 r53–r64：`0xC0000018` 的真因 = `TERMINAL_SERVER_AWARE`（本轮最大进展）

### 结论（真机日志）

1. **运行期加载失败的根因找到了**：clang/lld 默认给镜像加
   `IMAGE_DLLCHARACTERISTICS_TERMINAL_SERVER_AWARE (0x8000)`，Windows 在
   **运行期**（`NtLoadDriver`）映射这种"支持多会话"的内核镜像时返回
   `STATUS_CONFLICTING_ADDRESSES = 0xC0000018`。启动期（Start=0）加载不受影响，
   所以之前一直被误判为"PE 结构 / 重定位 / 版本号"问题。
2. **单变量验证（r64，同一 boot）**：

   | 服务 | 镜像 | DllCharacteristics | `ZwLoadDriver` |
   |---|---|---|---|
   | `OdinMinD` | minidrv `/tsaware:no` | `0x01e0` | **`0x0`** ✅ |
   | `OdinLab2` | 厂商 qcdxkm | `0x4160` | `0x0` ✅（对照） |
   | （r63）6 个变体 | minidrv 各版本 + 我们的真实驱动 | 均含 `0x8000` | 全部 `0xC0000018` ❌ |

   r63 矩阵已排除：OS/子系统版本 10.0（QM2/QM4）、`/highentropyva:no`（QM3）、
   无 `/dynamicbase`（QM6）——**都不是原因**，唯一致命差异是 `0x8000`。
3. **修复落地**：`kmd/q2qa660/build_clang.sh` 的 `lld-link` 增加 `/tsaware:no`，
   重建后 `DllCharacteristics = 0x01e0`，新镜像 md5 `014b64f085eeccc69c27d7ac24c6915a`。
4. 副产品排错：`0xC0000018` ≠ `0xC000010E`（已加载）≠ `0xC0000034`（服务键/镜像不存在）。
   r64 的 `loaddrv = 0xC0000034` 是**我的笔误**：`r64.sh` 忘了在空闲 hive 里
   `mkdir Services\Q2qA660Pnp`。

### 为什么之前所有线索都指向错方向

| 观察 | 当时的解释 | 真实原因 |
|---|---|---|
| 启动期能加载、运行期 `0xC0000018` | "镜像 PE 不合法" | 启动期不做会话空间冲突检查 |
| 1 KB 最小驱动同样失败 | "驱动代码问题" | 与代码无关，是链接器默认位 |
| 厂商镜像 3.2 MB 能加载 | "MSVC 链接器才行" | MSVC `/DRIVER` 不加 `/TSAWARE` |
| 改 `/base`、OS 版本、熵、dynamicbase 全无效 | 疑为签名/reloc | 全部无关 |

### 现在的状态

| 环节 | 状态 |
|---|---|
| 镜像启动期加载（Start=0） | ✅ |
| 镜像**运行期**加载（`NtLoadDriver`） | ✅ r64 修复 |
| `DxgkInitialize` 注册 dxgkrnl | ✅ ntstatus=0 |
| PnP 启动 devnode → `AddDevice` | ⏳ r65 验证中（`Start=3` + `Driver=Class\0002`） |
| 碰硬件（PEP/GDSC/TCM/GMU） | ⏳ `Parameters\Stage` 阶梯，前置条件已清 |

### 绑定细节（本轮查清，写进脚本）

- 空闲基线 hive 里 GPU devnode 实际是：`Service=QCDX`（Surface Duo 2 驱动）、
  `Driver={4d36e968…}\0000`、`ServiceOld=qcdxkm8350`。
- `Class\{4d36e968}\0002` 是"Odin Display Only Adapter (KMDOD)"手工条目，
  **原来没有 `Service` 值**。之前只改 devnode 实例的 `Service`/`Driver`，
  PnP 可能从类键回退到旧服务 ⇒ 现在 `rr.sh` 同时写类键 `Service=Q2qA660Pnp`。
- 厂商 `QCDX` 服务 `ImagePath=qcdxkm8350.diag.sys`、`Start=3`、`ErrorControl=0`。

## §73 r65：**PnP 终于把 GPU 设备节点交给了我们**（AddDevice 首次被调用）

### 结论（真机日志 r65，`Start=3` + `Driver=Class\0002` + 类键 `Service=Q2qA660Pnp`）

日志顺序（`entry.jsonl`，时间=开机毫秒）：

```
dxgk_inline_pre / de_enter / gate_* / journal_dir 0 / journal 0 / trace 0
dxgk_inline_post / dxgk_inline = 0   @ 8821 ms
de_deferred
pnp_exact_gpu_hardware_id = 0
pnp_owned_context_created = 0
add_enter                            @ 8821 ms   <-- 历史第一次
```

`odinlab` 的 `drvreal`（查 `\Driver\Q2qA660Pnp` 对象）也第一次给出：

```
drv st=0x0 start=0xFFFFF800_4D400000 size=0x2A7000
```

⇒ 镜像被**运行期加载并重定位到内核空间**（0xFFFFF800_4D400000，不是 PE 里的
0x140000000），PnP 完成了 start 流程里的加载 + `AddDevice`。**Code 39 的加载
失败环节已经彻底打通。**

### 但还没到 `StartDevice`

日志到 `add_enter` 就停了：没有 `st_enter`。lab 心跳在 17 s 还活着，
18.8 s（唯一一次 note flush）写盘，之后机器在 ~20 s 左右失联。
所以现在的问题是：**AddDevice 返回成功后，START_DEVICE 没有到达 dxgkrnl**，
或者到达得太晚（PnP 延迟启动），而机器在那之前就死了。

### 下一轮（r66）的改法

- note 线程：`Journal` 已打开（PnP 加载时卷已挂载）就**每秒 flush + 写一行 `tick`**，
  这样机器死前最后一行就是死亡现场。
- 给 DDI 加进入点：`qcr`/`qcr_done`（QueryChildRelations）、`qcs`、`qdd`、
  `qai`（前 12 次 QueryAdapterInfo，带 Type）。
- 目的：区分「PnP 没发 START」和「dxgkrnl 里卡在某个 DDI」。

## §74 r66–r68：诊断通道换成「易失性注册表」，lab 精简重建

### 真机日志（r65–r67）

| 轮 | 配置 | 结果 |
|---|---|---|
| r65 | Start=3, Stage=0, 有 journal | `add_enter` @8.8 s；`drv st=0 start=0xFFFFF800_4D400000`；**无 `st_enter`**；~20 s 失联 |
| r66 | 同上 + 每秒 tick + DDI 进入点 | 机器 ~13 s 复位；`Q2qGpu` 目录空（journal 文件未落盘） |
| r67 | 同上，`NoJournal=1`（驱动完全不碰文件系统），notes 写易失键 `EarlyDiag` | 10 s 驱动加载；lab `diag` 能打开 `EarlyDiag`（说明键已创建）；枚举未及输出机器即复位 |

⇒ 结论：**不是「驱动写盘」导致复位**（r67 完全不写盘也一样复位）。复位发生在
驱动被 PnP 加载后 2–10 s，且 `StartDevice` 从未到达。下一步必须靠「不依赖文件系统、
由 lab 直接读」的通道拿到 `add_enter` 之后的 note 序列。

### 改动

- 驱动：`q2q_early_note` 现在把整条 note 轨迹**追加到一个文本 blob**，用
  `ZwSetValueKey` 写进易失键
  `HKLM\SYSTEM\CurrentControlSet\Services\Q2qA660Pnp\EarlyDiag` 的值 `log`
  （内存操作，无 hive flush、无磁盘 I/O）。
- 驱动：`Parameters\NoJournal=1` 时 `open_journal` 直接返回失败，驱动完全不碰文件系统。
- 驱动：note 线程在无 journal 时每秒写一条 `tick=<秒>`，这样「最后一条 note」就是死亡现场。
- lab：新增 `diag` 直接读该 `log` 值并原样打到 `lab.out`（`lab.out` 本身在本机可靠持久化）。

> [!WARNING]
> 我在改 lab 源码时**笔误**：用 Python 做区间替换时把 `kmd/lab/odinlab.c` 的
> 大部分实现删掉了（该文件不在 git 里）。已按接口重建精简版：脚本执行、`l`/`t`/`s`/
> `diag`/`drvreal`/`loaddrv`/`loadd`/`bye`、`ODIN_RETURN_SECS` 看门狗（`ZwShutdownSystem`
> 动态解析）——够当前阶段用，但寄存器探针类命令（`w`/`rd`/`allow`/`cp`/`loadb/c/e/min`）
> 暂时没有了。

### ⚠️ r69 之后手机状态（需要你醒来后确认）

r69（GPU 驱动 `Start=4`、devnode 禁用，只测新 lab）**没有自己回来**：主机侧
`adb`/`fastboot` 都看不到设备，USB 树里也没有任何手机设备 ⇒ 机器硬挂（不是重启循环）。
我这边没有软件手段能复位它。

**手工恢复**：长按电源 15 s 强制关机 → 再 `音量+ + 电源` 进 TWRP（recovery）。进去后
告诉我一声，我继续。

根因（已修）：我重建的精简 lab 里 `ObReferenceObjectByName` 的 `ObjectType` 参数写成了
`*IoDriverObjectType`（应为 `IoDriverObjectType`），`drvreal` 一执行就用野指针调
ObpLookupObjectName ⇒ 硬挂。r68 的 lab.out 为空也是这个（外加第一版 `Flush()` 把脚本
缓冲当输出缓冲清掉了）。

已修并重建：lab md5 `8ec48b5b7cea4f6291df5078b44a8bdd`；另外 `bye` 改为**立即**有序重启
（原来要等 150 s 看门狗），每轮省 2 分钟。

### 手机回来后的两步（已备好）

1. `r70`：lab 单独自检（GPU 驱动禁用，脚本只有 `l`/`t`/`diag`/`bye`）——确认
   `lab.out` 写入与 `diag` 读取都正常。
2. `r71`：`Start=3` + `DRVKEY=0002` + `CFG=0` + `NoJournal=1`，lab 每秒 `diag`，
   抓 `add_enter` 之后最后一条 note（预期能直接看到是 `st_enter` 还是更早的那一步）。

---

## §75 停机点：手机在 r69 后硬挂，需要一次手动重启

### 状态（2026-12-13 08:27 本地时间，持续轮询 20 分钟）

| 检查 | 结果 |
|---|---|
| `adb devices` | 空 |
| `fastboot devices` | 空 |
| macOS USB 树 | 只有主机/hub/外设，**没有手机** |

⇒ 机器不是重启循环，是**硬挂（USB 也不通）**。软件侧无法复位，必须手动：
**长按电源 15 s 强制关机 → 按住「音量+」再按电源 → TWRP**。

### 我这边已经做好的准备（手机一回来就能跑）

1. `out/resume.sh`：一条命令继续（`Start=3` + `Class\0002`）。
2. 诊断不再依赖 lab：驱动把整条 note 轨迹写进**非易失**注册表值
   `Services\Q2qA660Pnp\EarlyDiag\log`，并在 note 线程里**每秒 `ZwFlushKey`**。
   复位后 `rr.sh` 会自动 `python3 tools/diagext.py logs/<round>/SYSTEM` 打印出来。
3. `Parameters\NoJournal=1`：驱动完全不碰文件系统（r67 证明「写盘」不是复位原因）。
4. lab 只保留心跳与看门狗（`l`/`t`/`s`/`bye`），不再做任何指针操作（r69 的硬挂
   是我重建 lab 时 `ObReferenceObjectByName` 传错 `ObjectType` 造成，已修）。
5. `LBOFF=4` 可整轮禁用 lab。

### 下一步实验（r71，一条命令）

```
./out/resume.sh r71
```

预期：驱动在 ~9 s 被 PnP 加载、`add_enter` 之后写下的最后一条 note 会留在 hive 里，
即使机器 2–10 s 后复位也能读出来。看它停在
`add_enter` / `st_enter` / `qcr` / `qai` 哪一档，就能确定复位点。

### 本轮真正的进展（不含未验证内容）

- `0xC0000018` 根因 = `TERMINAL_SERVER_AWARE`，`/tsaware:no` 已修（r64 单变量验证）。
- PnP **第一次**加载了我们的镜像并调用 `AddDevice`（r65，`drv st=0 start=0xFFFFF800_4D400000`）。
- 现在的唯一阻塞点：`AddDevice` 之后 `StartDevice` 不到达，机器 2–10 s 复位；
  诊断通道已改为「不依赖 lab、不依赖文件系统、复位后仍可离线读取」。

## §76 等设备期间的自查：把 `ZwFlushKey` 从我自己的诊断路径里去掉

### 发现（代码 + 历史日志对照）

我在 r71 的构建里让 note 线程**每秒 `ZwFlushKey`**，想让它"复位后仍可离线读"。
但这条路径在本项目里有明确前科：**r33/r34 用 `ZwFlushKey` 时把引导线程死锁，
机器 ~40 s 蓝屏且一条 note 都没落盘**（`q2q_gmu_cold_pnp.c.inc` 里的原始注释就写着这件事）。

同时看时间线，三者高度吻合「note 线程开始做注册表/文件 I/O 的时刻 = 机器死亡时刻」：

| 轮 | 何时开始 I/O | 死亡时间 |
|---|---|---|
| r65（有 journal） | note 线程 k≥10（≈18.8 s） | ≈20 s |
| r66（有 journal，每秒 flush） | k=1（≈9.8 s） | ≈13 s |
| r67（无 journal，每秒写易失键） | k=1（≈9.8 s） | ≈10–11 s |

**注意**：这只是相关性，不能算结论。这台机器本身也有与驱动无关的早期自复位
（r61：什么都没加载，9 s 就死了），所以「10 s 死」可能是机器自身不稳定造成的。
真正的判别要靠 r71 的轨迹——如果最后一条 note 是 `tick=1`，那就是 note 线程的 I/O；
如果停在 `add_enter`，说明 PnP 之后什么都没跑就死了。

### 改动（已构建，md5 `4061e4f2…`）

- 删除 note 路径里**所有** `ZwFlushKey`（现在只剩注释里的历史说明）。
- 保留：非易失 `Services\Q2qA660Pnp\EarlyDiag\log` 单值 blob（一次 `ZwSetValueKey`，
  内存操作），note 线程每秒追加一条 `tick=<秒>`。
- 保留：`Parameters\NoJournal=1` 时驱动完全不碰文件系统。
- lab 侧只读这一个值并写 `lab.out`（`lab.out` 是本项目唯一被证明在各种崩溃后都留得住的通道）。

### r71 的判读表

| 轨迹最后一条 | 含义 | 下一步 |
|---|---|---|
| `add_enter` | AddDevice 之后 PnP 没再调我们，机器死 | 怀疑 dxgkrnl 在 StartDevice 前的初始化；改用 Stage 阶梯 + 记录 `qcr`/`qai` |
| `tick=1..3` | 我们的 note 线程 I/O 触发复位 | 通道换原始扇区写入或直接放弃驱动侧日志，只靠 lab |
| `st_enter`/`st_stage` | StartDevice 到了，是 Stage 逻辑里的硬件访问 | 按 Stage 0→1→2→3 逐级推进 |
| `qcr`/`qai` | PnP 走了查询路径 | 检查 child relations / adapter info 的返回值 |

---

## §79 r72–r90：推翻两条旧结论，拿到第一组 GPU 硬件读数（2026-12-13 12:35–13:22）

### 结论（先看这三条）

1. **杀死机器的是「让 PnP 启动这个显示设备」+ `DxgkInitialize`，不是我们的日志。** 单变量 A/B：
   r77（我们绑定、驱动完全不写日志）~10 s 就复位；r78（出厂 QCDX 驱动、我们 `Start=4`）稳定 78 s；
   r79（绑定我们但镜像**不调** `DxgkInitialize`）不复位、只是永远转圈。
2. **08:08 重建的那版 lab（md5 `8ec48b5b`）从来没成功写过 `lab.out`** —— 它把 r68/r69/r72/r73 全部
   误判成「机器没跑起来」。06:55 的旧 lab（md5 `19838341`，20 KB）一直是好的，已被设回默认。
3. **第一次读到 GPU 电源控制器的真值**：CX 域活着、GX 域断电（详见下面的寄存器表）。

### 真机日志（逐轮）

| 轮 | 配置 | 结果 |
|---|---|---|
| r72 | GPU 节点 `ConfigFlags=1`（禁用） | 不复位、永远转圈（无显示适配器）；`lab.out` 0 字节 |
| r73 | `Start=3` + `Class\0002`，新 lab | 46 s 回；`lab.out` 0 字节 |
| r76 | 同上，**换回旧 lab** | 旧 lab 跑起来了：`diag` 打不开 `EarlyDiag`（旧 lab 只认单字母值名），46 s 回 |
| r77 | `Start=3`、`Diag=0`（驱动不写任何日志） | lab 从 3 s 跑到约 10 s 断 ⇒ **照样复位** |
| **r78** | **`BIND=0`（保持出厂 `Service=QCDX`）、我们 `Start=4`** | **稳定 78 s**，71 次 1 s 延时全部准时，最后 `0xA` 蓝屏 |
| r79 | 绑定我们，镜像 `ODIN_LOADTEST`（不调 `DxgkInitialize`） | 无复位、无返回（240 s），一直转圈 |
| r80 | `BIND=0` + 我们 `Start=0`（boot-start） | `lab.out` 正常 75 s，但**我们的驱动一个字都没写** |
| r81 | 同上 + journal 打开 | 同上；journal 也没生成（我传的 `JournalFolder` 是目录不是文件，笔误） |
| r82/r83 | 同上 + `FileLog=1` + 预建 `q2q-notes.txt` | `q2q-notes.txt` 仍为空 |
| r84 | 同上，镜像改用 `-ph`（页哈希）重签 | 仍为空 ⇒ **不是签名问题** |
| r85 | `Start=4`，lab 在 t≈10 s `loaddrv` | **`ZwLoadDriver(svc) = 0x0`**（加载成功）；文件仍为空 |
| r86 | 加「无参数、无注册表依赖」的 raw 面包屑 | **`q2q-raw.txt` 出现 `de_first` / `de_path_ok`，t=12192 ms** ⇒ 通道打通 |
| r87 | notes 改走 raw 通道 + `Probe=1` | **拿到 6 个 GPU_CC 寄存器**（下表） |
| r88 | 用正确寄存器名复读 | 数值与 r87 一字不差 |
| r89 | `Probe=3`（想清 `SW_COLLAPSE`） | 无效：探测函数只在 `Probe==1` 时触发（笔误） |
| r90 | 同上（门控已修） | 8 s 就复位，驱动根本没加载（自发早复位，见下） |

### GPU_CC 第一组真值（r87/r88，窗口 `0x03D91000` = GPU_CC + 0x1000）

| 偏移 | 值 | 寄存器（downstream `gpucc` 表） | 含义 |
|---|---|---|---|
| `+0x1000` | `0x00000000` | — | 未命名 |
| `+0x1004` | `0x00000000` | `GPU_CX_GDSCR` | `SW_COLLAPSE=0` ⇒ **CX 域未折叠（有电）** |
| `+0x1008` | `0x00000001` | `GPU_CC_GDSC_HW_CTRL` | 硬件控制位 =1 |
| `+0x100C` | `0x00222001` | `GPU_GX_GDSCR` | `bit0 SW_COLLAPSE=1` ⇒ **GX 域断电** |
| `+0x1010` | `0x00088400` | 等待计数 | — |
| `+0x1014` | `0x0002027A` | `clamp_io_ctrl` | IO 钳位配置 |

⇒ 这解释了历史现象：**GX 断电时读 `0x03D00000`（GPU 核心）就是总线错误 → SoC 硬复位**（r28/r29）。

### 诊断通道：现在只剩一条，但它是可靠的

- 可用：驱动 → `C:\woa-diag\q2q-raw.txt`（`FILE_WRITE_THROUGH` + 每行 flush，`DriverEntry` 第一行就写，
  不依赖注册表、不依赖参数、不依赖 dxgkrnl）；`rr.sh` 每轮预建文件、回来时自动 pull 并打印。
- 不可用（本机实测）：非易失注册表 blob（hive 不落盘，§77）、journal（`JournalFolder` 语义我写错了）、
  `Parameters\FileLog` 这条路（`q2q_param_ulong` 在此上下文读到的不是 1，原因待查）。

### 架构决定（route C 落地）

```
lab（boot-start, 旧版）
  └ t≈10 s  ZwLoadDriver(\Registry\...\Services\Q2qA660Pnp)
        └ 我们的驱动（Start=4，不进 PnP、不接管 devnode）
              ├ DriverEntry：raw 面包屑 + DxgkInitialize（运行期注册 dxgkrnl，安全）
              └ 系统线程：t+20 s 读/写 GPU_CC（白名单窗口）
显示仍由出厂 QCDX 驱动提供 ⇒ 整机稳定 45–80 s，可反复做实验
```

### 还没解决的两个环境问题

1. **~8 s 的自发早复位**（r61、r90）：一轮里 lab 连第一个 8 s 延时都没睡完就复位，与驱动无关。
2. **~45–80 s 的固定死亡**（`bugcheck 0xDEAD0003`, `p1=0x42`）：每轮都有 minidump，原以为是 lab 的
   死手，但 r78 里 lab 活到 78 s、死手设的 150 s 还没到。**待查**（下一步用 minidump 里的模块名定位）。


---

## §78 r72：**把 GPU devnode 禁用会让机子卡在启动**（控制组方案作废）

### 真机日志（2026-12-13 12:36–12:41）

| 项 | 结果 |
|---|---|
| 配置 | `ConfigFlags=1`（GPU devnode 禁用）+ `Services\Q2qA660Pnp Start=4` + lab 正常（`Start=0`, 150 s 死手） |
| 12:36 | `fastboot boot` `OKAY`，之后 USB 全程零枚举（`ioreg` 手机设备数 = 8，即没有手机） |
| 12:40 | `waitboot.sh` 240 s 超时，**`lab.out` 一个字节都没有** |
| 12:41 | 你手动关机（机器一直没自复位，也没走 lab 的 150 s 死手） |

### 结论（真机）

1. **这台机器不能在「没有任何显示适配器绑定」的状态下开机**：把 GPU devnode 禁用后，它卡在
   启动阶段就再也不动（既不复位、也不蓝屏、lab 的启动线程也没跑到能写 `lab.out` 的时刻）。
2. 因此 r72 这个「无驱动控制组」**不是无效，而是不可用**：每试一次就要你手动关一次机。
   它的唯一价值是顺带证明了一件事：**这个卡死与我们的驱动无关**（那轮驱动根本没加载，`Start=4`）。
3. 后续铁律：**永远不再设 `ConfigFlags=1`**，每轮都绑定我们（`ConfigFlags=0`）。

### 附带的自我修正（笔误）

- `out/next.sh` 会用模板重新生成 lab 脚本，把 r72 专用的「只打时间戳」版覆盖成了 PnP 版（每秒 `diag`）。
  已改为**只在脚本不存在时生成**。
- `next.sh` 里 r72 已删除；现在的链是 r73（`Stage=0`）→ r74（`Stage=1`，需 `st_enter`）→
  r75（`Stage=2`，需 `st_stop1`）。


---

## §77 等设备期间第二个自查：**拉回来的 hive 里根本没有这次开机的任何状态**（推翻 §75/§76 的诊断通道）

### 结论（离线核对，可复现）

把 r65 / r66 / r67 三轮拉回来的 `SYSTEM`（各 15 MB，共 38,011 个键）逐个读键时间戳，取最新的 15 个：

| hive | 最新键时间戳 | 该时间戳对应的键 |
|---|---|---|
| `logs/r65/SYSTEM` | **2026-12-08 17:15** | `ControlSet001\Control\Nsi\{eb004a00…}\30` |
| `logs/r66/SYSTEM` | **2026-12-08 17:15** | 同上 |
| `logs/r67/SYSTEM` | **2026-12-08 17:15** | 同上 |

而 r65/r66/r67 是 **2026-12-13 07:57 / 07:59 / 08:01** 开机的。也就是说：
**这三轮里 Windows 一个键都没写进磁盘上的 hive。**

旁证（同一份 hive）：

- GPU 节点 `…\VEN_QCOM&DEV_1A36&SUBSYS_AND08350&REV_000F` 的键时间戳 = `2026-12-07 20:06`
  （那是我在 TWRP 里手工改 hive 的时间），`\0` / `LogConf` / `Device Parameters` = `2024-04-02`
  （镜像出厂时间）。
- `LogConf\BootConfig`、`LogConf\BasicConfigVector` 确实存在，但时间戳是 2024 —— **是历史遗留，
  不是这几轮写的**，不能当作「这几轮资源分配成功」的证据。
- `Services\Q2qA660Pnp\EarlyDiag` 在这三份 hive 里**都不存在**（驱动每轮都建过这个键）。
- `Services\Q2qA660Pnp\Enum`（PnP 绑定成功后必然出现）也不存在 —— 但**因为整份 hive 都没落盘，
  它的缺失同样不能证明任何事**（§71 里我把「Enum 不存在」当成「PnP 没启动设备」的证据，这条推理现在失效）。

### 含义（这条改变了自动流程的设计）

1. **「复位后读 registry」这条路整体作废**：机器在 10–25 s 被硬复位，Windows 的 hive 懒刷新
   （~5 s 周期，且首刷通常更晚）来不及执行，磁盘上的 hive 永远停在开机前的样子。
   §75 第 2 条和 §76（非易失 `EarlyDiag\log` + 每秒 `ZwSetValueKey`，`tools/diagext.py` 离线读）
   **是我判断错了，记为笔误**。`diagext.py` 从此只有一个用途：读 lab 在同一 boot 内导出的快照。
2. **唯一被反复证明活过硬复位的通道是 `C:\woa-diag\lab.out`**：odinlab 用 `FILE_WRITE_THROUGH`
   + 每行 `ZwFlushBuffersFile`，r65/r66/r67 的 lab.out 最后一行都正好是死亡现场（`s-enter`）。
   所以：**驱动写内存里的 note blob → lab 每秒读一次并写 lab.out**，这是唯一可靠链路。
3. 顺带解释了 r68「lab.out 空」为什么不能当结论 —— 那是 lab 自己的 `Flush()` 把脚本缓冲清掉的
   第一版 bug，不是通道问题。

### r69 硬挂的另一种解释（比 lab 野指针更可能）

r69 是我重建的精简 lab 第一次上机，脚本只有 `l/t/s/diag/drvreal/bye`。其中 `drvreal` 在 r68 已经在
同一个 lab 里跑过（`ObReferenceObjectByName` 的 `ObjectType` 已改成 `IoDriverObjectType`）。
如果真是野指针，r68 就应该挂，而不是「返回 46 s 但 lab.out 空」。

更简单的解释：**电池耗尽 / 整机断电**。08:07 → 11:32（3 小时 25 分）主机侧 `adb`/`fastboot`/USB 树
全程为空，且不是重启循环。整夜几十轮 Windows RAM 启动 + 满负荷跑 lab，手机一直没插充电器。

⇒ 恢复步骤里要加一条：**先插上充电器**（充 10 分钟再长按电源 15 s → 音量+ + 电源进 TWRP）。
这条不影响任何技术结论，但会影响「为什么它一直不回来」。

### 新的自动流程（已落地，不依赖我在线）

| 文件 | 作用 |
|---|---|
| `out/labtemplate.txt` | lab 脚本模板（`@@TAG@@` / `@@POLLS@@`） |
| `out/genlab.sh` | 由模板生成 `out/lab<tag>.txt`（默认 90 次 `s 1000` + `diag`） |
| `out/labr72.txt` | 控制组脚本：`t` + 140 s 分段时间戳 + `bye` |
| `out/labr73.txt` | PnP 组脚本：`t` 之后 **每 1 s 一次 `diag`**，共 90 s |
| `out/next.sh` | 状态机：r72 控制 → r73（Stage=0）→ r74（Stage=1，**仅当** r73 出现 `st_enter`）→ r75（Stage=2，**仅当** r74 出现 `st_stop1`）；每轮最多 2 次，跑完打印判读表 |
| `out/resume.sh` | 现在只是 `next.sh` 的薄包装（老的 r71 命令作废） |
| cron（15 min） | 调用 `out/next.sh`；没设备就只回一行 |

自动链的两个门控用 `grep -E '(^|[^a-z_])<marker>='` 判定 lab.out 里是否出现过某条 note，
不会误触发；已用伪造的 lab.out 验过。

### r72 / r73 的判读表

| 轮 | 观察 | 含义 | 下一步 |
|---|---|---|---|
| r72 | 走到 130 s 的 `t` 与 `bye` | **无驱动时整机稳定** ⇒ 之前的复位都是驱动/设备启动引起 | 直接进 r73 |
| r72 | 120 s 前就没了 | 存在**与驱动无关的自发复位**（或电池） | 先把电池/供电排除，再谈任何时间相关性 |
| r73 | 最后一条 `add_enter` | AddDevice 之后 PnP 没再调我们 | 怀疑 dxgkrnl 在 START 前的初始化；下一步用 `DxgkDdiQueryChildRelations`/`QueryAdapterInfo` 打点确认 dxgkrnl 是否活着 |
| r73 | 最后一条 `st_enter` / `st_*` | **StartDevice 到了**，进 Stage 阶梯（0→1→2→3） | 每级一轮，只看新增的那一步 |
| r73 | 全是 `diag no key 0xC0000034` | 驱动没被加载（绑定回退） | 查 `Service` 绑定与 `Start`，回到 r65 的配置 |
| r73 | 有 blob 但截断在半条 note | 死在 note 写入瞬间 | 说明是 note 的注册表写入本身触发，换 tick=0 再验一次 |


---

# §80 路线修正：不是"写驱动"，是"把官方栈点亮"（2026-12-13 13:30）

## 一、结论先行

1. **镜像里早就有完整的官方 GPU 栈，而且和 MIX 4 完全同代**：Surface Duo 2 = SM8350 + Adreno 660，
   `QCDX` 服务 → `qcdxkm8350.sys`（`oem42.inf` = `SurfaceDuo2_dx.inf`，29.0.3360.7700），
   `qcpep` 服务 → `qcpep8350.sys`（Start=0、Base 组、boot-start），
   GPU devnode `ACPI\QCOM1A36`（`_SUB=AND08350`、`ConfigFlags=0`、`Service=QCDX`）。
   ACPI 侧 `Device(GPU0)` 的 `_DEP` = MMU0/1、IMM0/1、**PEP0**、PMIC、PILC、**RPEN**、TREE、SCM0，依赖链是完整的。
   ⇒ 我们不需要再造一个 KMD 去"驱动 GPU"；只需要让**这个**栈真的 start。
2. **为什么它 start 不了（统一解释）**：Fold3 的 Q2qA660 源码里明确写着
   *"No CPU write of RBBM_SECVID_TRUST_CNTL, of the TSB base/size/cntl or of any GDSCR"*
   （`q2q_a660_gpu_cp_wddm136port_h4r6cv2.c:179`）——它**假设 GPU 电源域已经上电**，
   因为 Fold3 的 UEFI 会把 MDP/双屏点亮，GX 自然是开的。
   odin 的 UEFI 不点 MDP，GX 是 collapse 的（`GPU_GX_GDSCR=0x00222001`）⇒ **任何显示驱动第一次碰 GPU 寄存器
   就是总线错误 = 整机复位**。r72~r90 那些 8~10 s 复位（不管绑的是 qcdx 还是我们的 miniport）全部由这一条解释。
3. **r92 真机证明可以从 Windows 侧把 GX 点亮**：清 `GPU_GX_GDSCR` 的 `SW_COLLAPSE`(bit0) 后
   `0x00222001 → 0xF8222000`（bit31 `PWR_ON`=1），**而且没有复位**。
   随后 `RBBM_GPU_ID` 读回 `0x00000000` ⇒ 还差 AHB/NOC 时钟（CBCR），不是电源问题。
4. **`0xDEAD0003` 之谜结束**：`bye` 就是 `KeBugCheckEx(0xDEAD0003,0x42,…)`。
   r94 的 `lab.out` 直接打出 `=== reboot now (bugcheck 0xDEAD0003 B) uptime_s=0x31`。
   它不是硬件不稳，是我们自己的 lab 刹车。
5. **用户态 OdinReport 通道只能跑 cmd 内建命令**：r94 的报告里 `dir` 有输出、`wmic` 报"不是内部或外部命令"，
   而 `pnputil` / `sc` / `reg` / `powershell` / `wevtutil` 全部**零字节输出**（不是报错，就是什么都没有）。
   ⇒ PnP 状态改用「内核 raw log + 离线解析 `System.evtx`」，不再指望服务里的 exe。

## 二、真机日志（不是推断）

r94（`BIND=0` 全厂态 + `Service\QCDX` 指回**原版** `qcdxkm8350.sys`），13:29 返回：

```
=== odinlab start, uptime_s=0x00000003
> t     t uptime_s=0x00000003
> s     s-enter 0x0000AFC8 / s-done
> t     t uptime_s=0x00000031      (49 s)
> bye
=== reboot now (bugcheck 0xDEAD0003 B) uptime_s=0x00000031
```

`wd.log`（新的诊断版 wd.cmd）证明 cmd 能跑、exe 不能跑：

```
=== rep start 周二 2024/04/02 14:49:57.39
--- pnp-display                  <- pnputil：零输出
--- sc                           <- sc queryex QCDX / qcpep：零输出
--- ps-display                   <- powershell：零输出
--- video-ctrl
'wmic' 不是内部或外部命令          <- 只有这个有字
--- drivers
  QCDXADB.sys        3,233,480   2026/12/13 07:46     <- 我们自己命名的调试副本
  qcdxkm8350.diag.sys 3,252,712  2026/12/12 04:30     <- 被 patch 过的那份
  qcdxkm8350.sys     3,233,480   2026/12/07 23:18     <- 原版（= .orig，md5 02c77a39…）
  qcdxkmsuc8350.mbn     14,264   2026/11/30 13:06     <- SD2 原版 zap（md5 89c97f4c…）
=== rep done 周二 2024/04/02 14:50:04.67
```

> 记一笔自己的笔误：r94 我本想"把 QCDX 指回原版 KMD"当作唯一变量，但 `bye` 在 49 s 就把机器重启了，
> 而 PnP 侧的关键证据要 cmd 的 exe 才拿得到——两头都不成立，r94 只拿到"lab 能跑、exe 不能跑"这一个结论。

## 三、代码推断（明确标注）

- `qcdxkm8350.diag.sys`（patch 版，12-12）才是当前 `Service\QCDX` 实际加载的镜像；原版是 `qcdxkm8350.sys`。
  r94 已把 ImagePath 指回原版，但本轮没看出差别（因为根本没有把 GPU 拉起来）。
- `qcdxkmsuc8350.mbn` 是 **zap shader**（14 KB，和 SD2 原版同尺寸），不是 GMU 固件；
  odin 的 `a660_zap.mbn`（md5 `8988c28e…`）还没有换上。这是后面 GMU 起不来时的候选变量。
- `RBBM_GPU_ID=0` 最可能的原因是 `gcc_gpu_cfg_ahb_clk`（GCC 0x100000 区的 CBCR）没开，
  所以 AHB 读回全 0；下一步要么让驱动自己开，要么我们再补一发 CBCR。
- 谁先把 GPU 寄存器碰醒，谁就决定成败：**顺序必须是「GX 上电 → 时钟 → 任何 RBBM 访问」**。

## 四、这一轮改了什么

新增 `Parameters\GxOn`（默认 0，单变量开关）。`=1` 时在 **DriverEntry 最前面**（`DxgkInitialize` 之前、
更在 `DxgkDdiStartDevice` 之前）把 `GPU_GX_GDSCR` 的 `SW_COLLAPSE` 清掉，并把 pre/post 值写进
`C:\woa-diag\q2q-raw.txt`（`gx_pre=` / `gx_post=`）。

- 新镜像 `out/Q2qA660Pnp.signed.sys` = md5 **`df292103cb8f584e5713c0ae6215b6ba`**（clang/lld，`/tsaware:no`，sha2 page-hash 签名）
- 上一版留在 `out/Q2qA660Pnp.signed.prev.sys`

## 五、r95 正在跑（13:30 起）

`BIND=1`（devnode 第一次绑回我们的 miniport）+ `Start=3` + `GxOn=1` + `PROBE=0` + lab = `t / s 60000 / t / bye`。
这是**第一次让 GX 在 adapter start 之前就上电**的尝试。判读表：

| 观察 | 含义 | 下一步 |
|---|---|---|
| 8~10 s 就回来，`q2q-raw.txt` 只有 `de_first`/`gx_pre`/`gx_post` | GX 上电了但 StartDevice 仍然踩死 SoC | 下一步补 GPU AHB/NOC 时钟（GCC CBCR），再来一次 |
| raw log 出现 `dxgk_inline=0` + `add_*`/`st_enter`/`qcr` | **StartDevice 进去了** | 开始看 GMU 固件阶段（zap/PIL、TCM load、HFI） |
| 60 s 到点自己回来，raw log 一路到 `de_deferred` 但没有 `st_*` | PnP 没把设备交给我们 | 查 `_DEP`/PEP 顺序与 `ConfigFlags` |
| 完全没有 `q2q-raw.txt` | `Start=3` 下 DriverEntry 没跑 | 回到 `Start=0` 自加载，用 lab 的 `loaddrv` |

---

# §81 GX 上电成功、StartDevice 首次越过资源校验（r95–r98）

## 一、结论先行

1. **r95 是转折点**：把 GX 上电放到 `DriverEntry`（`DxgkInitialize` 之前）后，PnP **第一次**把设备交到
   `DxgkDdiStartDevice`，没有在 adapter start 前复位：
   `gx_pre=00222001 → gx_post=F8222000`（bit31 PWR_ON=1），随后 `add_enter` → `st_enter`。
2. **之前所有 "StartDevice 复位" 里，有很大一部分根本不是复位，是启动失败**：
   r96 证明 `pnp_resources()` 返回 `0xC0000182`（STATUS_DEVICE_CONFIGURATION_ERROR）——
   那段代码把 Fold3 的 DSDT 布局写死了：`partial->Count` 必须正好 11，Gfx 必须是
   `0x03D00000/0x40000`、GPU_CC `0x03D90000/0x9000` 分别在第 2/3/8/9 个描述符上。
   odin 的 `\_SB.GPU0._CRS` 是 **17 个描述符**、Gfx 长度 `0x3F010` ⇒ 永远不可能匹配。
3. **r97 把这条修掉后，StartDevice 真的一路跑进了 PEP**：
   `res_ndesc=0x11`、`res_flags=0x1F`（GFX/CONT/GPU_CC/RSC/IRQ 全部找到）、`st_resources=00000000`，
   紧接着 `pep_mmio=C00000A3`（STATUS_DEVICE_NOT_READY）。
4. `C00000A3` 不是"打不开 PEP"：打开/查询接口的失败会返回别的码（`validate_pep_provider` 失败是
   `C0000001`）。所以 **PEP 打开了、v2 接口拿到了、G1MD F0 回调被 PEP 拒绝（或电源门没通过）**。
   这也说明我们镜像里的 `qcpep8350.sys`（Surface Duo 2 版）**能通过那段逐字节比对的 Fold3 锚点校验**
   —— 两边就是同一份 Qualcomm kona PEP 构建。

## 二、真机日志

| 轮 | 配置 | 关键输出 |
|---|---|---|
| r95 | `BIND=1` `Start=3` `GxOn=1` `Stage=0` | `gx_pre=00222001` `gx_post=F8222000`(t=8.4s) `dxgk_inline=0` `add_enter` `st_enter`(t=21.5s) `st_stage=0` `st_stop0` `qai=00000001` → 约 52 s 后整机复位 |
| r96 | 同上但 `Stage=2` | `st_devinfo=0` `st_resources=C0000182`(t=8.5s) → `StartDevice` 直接失败，~40 s 复位 |
| r97 | 修好资源匹配，`GxOn=0` `Stage=2` | `res_ndesc=11(0x11)` `res_flags=0000001F` `res_gfxlen=0003F010` `res_cclen=00009000` `st_resources=0` `pep_mmio=C00000A3` → ~46 s 复位 |
| r98 | 加 `q2q_rawval`（所有 trace_val 落盘） | `q2q-raw.txt` **0 字节**，`lab.out` 停在 `s-enter`，hive 提示 `dirty -> fsck -d` ⇒ 本机载入失败/卷脏，**判为无效轮** |

> 笔误记录：r98 我本想"加完观测再跑同一配置"，但那一轮连 `de_first` 都没有，说明镜像根本没跑起来；
> 与 r98 同批的 NTFS 脏卷（`Ntfs id=55/130` 在事件日志里反复出现）很可能是原因，不能拿它当结论。

## 三、代码推断（标注）

- **~40–50 s 复位的最可能原因**：我们这次 start 失败后，PnP 会回退到同一 devnode 的下一个排名驱动
  = 工厂 `QCDX`，它在 GX 仍然 collapse 的状态下去读 GPU 寄存器 → 总线错误 → 整机复位。
  这解释了为什么 r95–r97 都是 "start 失败后 ~35 s 死"，而 r94（`BIND=0`，没换驱动）活到 49 s。
  r99 用 `QCDXOFF=1`（把 `Services\QCDX` 的 Start 改成 4）验证这条。
- `q2q_probe_cc()` 读的 `GPU_CC+0x1004` 当 CX GDSCR 是**错的**：SM8250 的 `gpu_cx_gdsc.gdscr = 0x106c`，
  `gpu_gx_gdsc.gdscr = 0x100c`（`drivers/clk/qcom/gpucc-sm8250.c`）。
  Fold3 驱动的 `live_power()` 用的正是 `0x106c`(CX)、`0x1078`(gpu_cc_ahb_clk)、`0x1098`(cx_gmu_clk)。
- `live_power()` 要求：**CX PWR_ON=1、ahb 在跑、cx_gmu 在跑**，否则 `STATUS_DEVICE_NOT_READY`。
  我们在 r87/r88 读到的 `0x1004=0x00000000` 只是"错误寄存器上的 0"，不能当作 CX 关着的证据。

## 四、新增代码（已构建）

`q2q_cx_on()`（`Parameters\CxOn=1` 才执行，单变量），完全按 SM8250 时钟驱动的寄存器做：

| 地址 | 位 | 含义 |
|---|---|---|
| GCC `0x71004` | bit0 | `gcc_gpu_cfg_ahb_clk`（bit31 = CLK_OFF） |
| GPU_CC `0x1078` | bit0 | `gpu_cc_ahb_clk` |
| GPU_CC `0x1088` | bit0 | `gpu_cc_cx_apb_clk` |
| GPU_CC `0x108c` | bit0 | `gpu_cc_cx_snoc_dvm_clk` |
| GPU_CC `0x1098` | bit0 | `gpu_cc_cx_gmu_clk` |
| GPU_CC `0x106c` | bit0/bit31 | `gpu_cx_gdsc`：清 SW_COLLAPSE，轮询 PWR_ON（+0x1540 = gds_hw_ctrl） |

每一步的前后值都写进 `C:\woa-diag\q2q-raw.txt`（`cx_gcc_ahb_pre/post`、`cx_clk_pre/post`、
`cx_gdscr_pre/post`、`cx_ahb_final`、`cx_gmu_final`）。

- 镜像：`out/Q2qA660Pnp.signed.sys` = md5 **`041cdd263b60a9cffa0a70f737b79b6c`**
- 同时给 `trace_val()` 加了 raw 镜像（`名字=S<status> V<hi>_<lo>`），journal 打不开（C0000022）时也能看到全部数值。

## 五、下一步判读

| r99（`QCDXOFF=1`） | 含义 |
|---|---|
| 活满 120 s 才被 `bye` 结束 | **确认 QCDX 回退是 ~45 s 复位的元凶**，以后每轮都带 `QCDXOFF=1` |
| 仍然 ~45 s 死 | 不是回退；要怀疑卷/驱动载入或 dxgkrnl 超时 |

| r100（`CxOn=1` `Stage=2`） | 含义 |
|---|---|
| `cx_gdscr_post` bit31=1 且 `cx_ahb_final`/`cx_gmu_final` bit31=0 | CX 域起来了 ⇒ `live_power()` 通过 ⇒ 进 `cold_start`（GMU 固件/TCM） |
| `cx_clk_post` 仍然 bit31=1（halt 不掉） | 说明 RCG 父时钟（GPLL0/gpu_cc_pll）没配，需要先配 RCG；退回 UEFI 侧做 |

---

# §82 r99–r105：CX 域第一次真正上电，以及三个新事实（2026-12-13 13:2x–13:5x）

## 82.1 一个我自己造的 bug（笔误），也是 r101 冻结的直接原因

`q2q_cx_on()` 把 GPU_CC 映射成 `0x03D91000 / 0x1000`，但读写用的偏移写成了 `0x106c/0x1078/0x1088/0x108c/0x1098/0x1540`——
即实际访问 `0x03D9206C..0x03D92540`，**全部落在 0x1000 映射之外**，属于野地址访问。

- r101 的 raw 正好停在 `cx_gcc_ahb_post t=8786` 之后，下一句就是第一次越界读 ⇒ 整机冻结，与日志完全吻合。
- 修法：GPU_CC 按 ACPI `_CRS` 的**完整窗口 `0x03D90000/0x9000`** 映射，偏移用绝对地址；`0x1000` 以下的页一律不碰。
  （这同时纠正了"`0x03D90000` 会硬复位 SoC"的旧结论：真正的 miniport 资源匹配器本来就按 `0x03D90000` 认窗口。）

## 82.2 r104：**CX 域 + GX 域第一次同时在 Windows 里上电**（真机日志）

配置：`GXON=1 CXON=1 CXSTEP=4 QCDXOFF=1 STARTO=3 Stage=2`，驱动 md5 `3345d7ed`…（当时），日志在
[logs/r104/q2q-raw.txt](file://<repo>/logs/r104/q2q-raw.txt)。

| 时刻 | 记录 | 含义 |
|---|---|---|
| t=8555 | `gx_pre=00222001` → `gx_post=F8222000` | GX GDSCR `0x100C`：清 SW_COLLAPSE，PWR_ON=1 |
| t=8573 | `cx1_pre/post=V1` | GCC `0x71004` `gcc_gpu_cfg_ahb_clk` 本来就在跑 |
| t=8576 | `cx2_1004=0`、`cx2_1008=1`、`cx2_100c=F8222000` | CXO_AON 已在跑；GX 读回与上面一致（同一窗口自检通过） |
| t=8576 | `cx2_106c_pre=00222001` | **CX GDSCR 之前是塌陷的**（bit0=1, bit31=0） |
| t=8576 | `cx2_1540=0x5FF4` | `gds_hw_ctrl` |
| t=8586 | `cx3_106c_post=F8222000` | **写 0x106C 清 SW_COLLAPSE 成功，CX 域 PWR_ON=1** |
| t=8586 | `cx4_1078/1088/108c=0`、`cx4_1098=0x6221` | AHBC/APB/SNOC_DVM/GMU 四路 CBCR 全部 bit31=0（时钟在跑） |
| t=8588 | `cx4_100c_final=106c_final=F8222000` | GX、CX 都保持上电 |
| t=8606 | `dxgk_inline=0`、`add_enter`、`pnp_owned_context_created` | `DxgkInitialize` 成功、AddDevice 成功 |
| t=13759 | `tick=5`，之后无输出；lab.out 也停在 `uptime_s=0x0E` | **约 14 秒整机冻结** |

结论：**CX 不是"只能靠 UEFI"——Windows 直接写 GDSCR 就能把它点亮**。这是本轮之前所有分析都没有拿到过的状态。

## 82.3 r103：原厂 QCDX 路线暂时判死（真机日志 + 离线 dump）

`BIND=0` + 原厂 `qcdxkm8350.sys` + `PrimerOnly=1`（只上电、不注册 dxgkrnl）。

- minidump `logs/r103/minidump/040224-12703-01.dmp`：`bugcheck 0x0A`，解出来是
  读地址 `0xffffffff80000298`、IRQL `2`、出错指令 `0xfffff8033005b1a8`（ntoskrnl 内，≈ base+0x5B1A8）。
- **模块表里没有 `qcdxkm8350.sys`**，只有 `BasicDisplay.sys` / `BasicRender.sys` ⇒ 原厂驱动**根本没起来**。
- 该轮 `q2q-raw.txt` 为空：`PrimerOnly` 服务在 `Boot Bus Extender` 组（约 2 秒）就跑，NTFS 还没挂上，日志全丢。
  已加 `PrimeDelayMs` 参数修掉这个盲区。
- 离线看 `qcdxkmbase8350.bin` 的字符串，可以看到厂商驱动自己要的资源名：
  `\_SB.GPU0`、`gpu_cc_cx_gdsc`、`gpu_cc_cx_gmu_clk`、`gpu_cc_hub_cx_int_clk`、`gpu_cc_cxo_clk`、
  `gcc_gpu_memnoc_gfx_clk`、`gcc_ddrss_gpu_axi_clk`、**`/arc/client/rail_mmcx`**、`GRAPHICS_POWER_STATES/CX_HS_MGMT`。
  ⇒ 厂商栈的 GPU 上电是它自己经 ARC/RPMh 投票 `rail_mmcx` + 开上述时钟；它加载不了，就没有任何东西替我们投票。

## 82.4 两条新的硬事实

1. **NTFS 卷已经真的有损坏**：`Ntfs id=55` 报"主文件表(MFT)包含损坏的文件记录（坏的 FRS）"，
   点名 `\Users\TEMP.DESKTOP-IA947QK.003\...\OneDrive\...\libGLESv2.dll`。r98 空日志、r102 丢早期日志行都和它有关。
   TWRP 只有 `fsck.ntfs`(ntfsfix)，**修不了 MFT**；只有 Windows 自己的 autochk 能修。
   我一直在 rr.sh 里用 `fsck -d` 清脏位，等于**阻止 Windows 自修复**——这是设计错误，要改成"定期让 Windows 自己 chkdsk"。
2. **System.evtx 已经不再写新事件**：最新记录停在 02:04（那次 autochk 还在 `开始修复/结束修复`），
   之后所有启动都没有事件落盘 ⇒ 以后不能再把 EVTX 当证据源，只能靠 raw 文件 + minidump + lab.out。

## 82.5 冻结时间的规律（真机）

| 轮次 | 是否上电 | 结果 |
|---|---|---|
| r99 | 无 | 活到 46 s（`bye`），从未 `st_enter` |
| r100 | 无 | 10.8 s 冻结（无 dump） |
| r101 | GX | 8.79 s 冻结（CX 越界读） |
| r102 | GX+CX（越界） | 7.4 s 冻结（早期日志丢失） |
| r103 | GX（2 s，日志丢失）+ 原厂 QCDX 未加载 | 0x0A bugcheck，约 38 s，有 dump |
| r104 | GX+CX 正常 | 8.6 s 全流程成功，**14.0 s 冻结** |

r104 的 8.6 s→14.0 s 正好 ~5.4 s，和 PDC watchdog（`0x14E`，r92 见过）的量级一致：
**适配器已经交给 dxgkrnl，但 GPU 的电源依赖（PDC→PEP）永远不完成**，5 秒后整机被看门狗打死。
r104 里 `StartDevice` 一次都没被调用（`st_enter` 缺席）⇒ 卡点在 dxgkrnl 进我们 DDI **之前**，属于 ACPI/PEP/PDC 层。

---

# 83. r106–r108：把"冻结"定位到 `DxgkInitialize` 之后、我们 DDI 之前（真机）

## 83.1 三轮结果

| 轮次 | 配置 | 真机结果 |
|---|---|---|
| r106 | = r104 + `RebootAtSec=60`（GX+CX 上电，绑我们的驱动） | 复现 r104：`dxgk_inline=0`、`add_enter`、`pnp_owned_context_created` 之后**一条 `tick` 都没有**；整机 ~9 s 冻结，`lab.out` 的 `s 5000` 也没回来 |
| r107 | `GXON=0 CXON=0`（**完全不上电**） | 同样是 9–14 s 整机冻结，形状与 r104 完全一致 ⇒ **冻结与 GPU 上电无关**（此前"PDC watchdog 因为 GPU 电源依赖不完成"的推断作废，是我的笔误） |
| r108 | `BIND=1 PRIMER=1`（绑我们的驱动，但**不调 `DxgkInitialize`**） | **活到 45 s**：`tick=1..0x25`（t=45 221 ms）连续不断，lab 也一路 `s/t` 正常 ⇒ 不注册 dxgkrnl 就完全不死 |

r107 的 `lab.out` 停在 `s-enter 0x00001388`（进 5 s sleep 没返回），r108 的同样脚本一路跑到 `t uptime_s=0x2C`。
⇒ **"冻结"是全机级（连 lab 的独立线程一起死），不是我们日志线程被 I/O 卡住。**

## 83.2 结论：冻结点在 dxgkrnl 内部，不在 ACPI/PEP

- 只有 `DxgkInitialize` + `add_device` 成功之后才会死；r108 证明"驱动在、设备在、上电也在，但不注册 dxgkrnl"完全安全。
- r104/r106/r107 的 notes（每秒 flush 一次，累积 dump）在 `pnp_owned_context_created` 之后**再没有任何条**：
  `st_enter`(StartDevice)、`qai`(QueryAdapterInfo)、`qcr`(ChildRelations) 都没进来
  ⇒ 死在 dxgkrnl 拿到 adapter 之后、回调我们任何 DDI 之前的那段内部初始化里。
- **重要对照**：r95（同样 `BIND=1 Start=3 GxOn=1`，`Stage=0`）日志里 `add_enter` 之后 **13 秒**才出现
  `st_enter`(t=21.5 s)，之后 `st_stage=0 st_stop0 qai=1`，整机又活了 ~52 s。
  ⇒ dxgkrnl 从 AddDevice 到 StartDevice **正常就要 10 s 以上**（这段里它在做 adapter 建立/PnP 电源转换），
  r104–r107 是在这 13 秒窗口里被打死的，而 r95 侥幸走完了。
  ⇒ 现在要找的不是"为什么 StartDevice 不来"，而是"这 13 秒窗口里谁把整机弄死"。
- 两种可能，下一步用"便宜、安全"的轮次区分：
  1. 这段里 dxgkrnl 触发的 ACPI/PEP 电源转换（qcpep 在 GPU 未按它预期上电时乱碰寄存器）；→ r107（完全不上电）也死，但上电状态不完整也可能满足"乱碰"条件，仍需实测。
  2. 这段里的**磁盘 I/O**（dxgkrnl 建立 adapter 会做分页/内存分配）撞上真的损坏的 NTFS 卷 → 自死锁。→ 见 83.3，这条现在优先级最高，因为卷**确实**坏了，而且 r95 与 r104 的差别正好是"随机/时序"。

## 83.3 新硬事实：卷现在连 TWRP 都挂不上 rw

今天第一次尝试不跑 `fsck -d` 直接挂载：

```
mount.ntfs /dev/block/by-name/win /mnt/win        -> 不是 rw
mount.ntfs -o force ...                           -> 仍然不是 rw
```

⇒ 卷**带着脏位**，ntfs-3g 拒绝读写挂载。也就是说：
- 前 100 多轮里 rr.sh 每次先 `fsck.ntfs -d`（= ntfsfix，只清脏位、**不修 MFT**）才让我们能 push；
- 这个动作等于**每次都把 Windows 的自修复机会抹掉**，所以 `Ntfs id=55`（MFT 坏 FRS）从 r98 一直带到现在；
- 现在改成：`fsck -d` 只用于"为了能写"，同时用 **`Session Manager\BootExecute = autocheck autochk /p \??\C:`** 强制开机自检＋修复（`/p` 不看脏位），
  `AutoChkTimeout=0` 去掉 8 秒倒计时；本轮不给任何 GPU 驱动（Q2q、QCDX、OdinLab 全部 `Start=4`），
  由 `OdinReport` 服务跑 `fix.cmd`（`fsutil dirty/repair query`、只读 `chkdsk C:`、dump `Ntfs`/`disk` 事件）然后 `shutdown /r` 回 TWRP。

## 83.4 原厂 QCDX 路线的真实状态（离线，hive + 签名）

之前"QCDX 从来没被加载"的解释找到了，而且和 ACPI 无关：

| 项 | 值 |
|---|---|
| `/tmp/SYS.idle.hive` 里 `Services\QCDX` | `Start=3`（demand）、`ImagePath=\SystemRoot\System32\drivers\qcdxkm8350.diag.sys`、`Tag=2`、`Group=` 空 |
| GPU 设备节点 `Enum\ACPI\VEN_QCOM&DEV_1A36&SUBSYS_AND08350&REV_000F\0` | `Service=QCDX`、`ServiceOld=qcdxkm8350`、`ConfigFlags=0`、`Driver={4d36e968…}\0000` |
| 驱动键 `Class\{4d36e968…}\0000` | `InfPath=oem42.inf`、`AcpiBaseFile=qcdxkm8350.bin`、`AcpiExtFile=…\qcdxkmext8350_AND.bin`、`InstalledDisplayDrivers=qcdx11/12arm64xum8350`、`EvtLogMask/Flags=0xFFFFFFFFFFFFFFFF` |
| `qcdxkm8350.sys`（原厂） | 签名链 `CN=Windows OEM Root 2017 (TEST ONLY), O=Microsoft Partner` ⇒ **测试签名根，本机大概率不认** |
| `qcdxkm8350.diag.sys`（Dec 12 04:30 那份） | 被我们**用 `Odin Test Signing` 证书重签过**（和自研 miniport 同一张证书）⇒ **这份是能加载的那份** |

⇒ r103 走的是 `QCDXPATH=pristine`（TEST ONLY 根）那份，本来就不该加载成功，minidump 里没有它不能说明 ACPI 有问题。
**真正没试过的组合是：diag 那份 QCDX（能加载）+ 我们先用 primer 把 CX/GX 点亮，再让 QCDX 拿设备节点。**
这正是 Fold3/SD2 参考项目的形态（UEFI 把 GPU 留在上电状态，厂商 KMD 接手）。

## 83.5 下一步（按顺序，一晚内可完成）

1. **r109（进行中）**：`autochk /p` 修卷 + 只读取证，全程无 GPU 驱动，风险≈0。
2. **r110**：`STARTO=0 PRIMER=1 GXON=1 CXON=1 CXSTEP=5 REBOOTAT=0`（我们的驱动只当 boot-start primer，不碰 dxgkrnl）
   ＋ `BIND=0`（设备节点留给 QCDX）＋ `QCDX Start=3` ＋ diag 那份 `qcdxkm8350.diag.sys`。
   判读：`wd.log` 的 `pnputil /enum-devices /problem` 里 GPU 的 Problem code；若变成 0 且出现新的 display 设备 ⇒ 原厂栈起来了。
   风险：QCDX 若在 GMU 固件段把 SoC 弄死，整机不返回（lab 的 `bye` 也救不了），手机要等用户手动断电。
3. 若 r110 还是 Code 31 ⇒ 从 QCDX 的 `AcpiExtFile`/`AcpiBaseFile` 反查它要求的 ACPI `_DSM`，再对 DSDT 动刀（UEFI 可改，`iasl` 已就位）。
4. r109 修好卷之后再重跑一次 r104 配置：如果 14 s 冻结消失 ⇒ 冻结是磁盘 I/O 引起，整条自研 miniport 路线都能继续推进。

---

# 84. r109–r112：厂商 KMD 也会撞同一堵墙（真机）

## 84.1 r109（强制 autochk /p 修卷）—— 失败，但学到东西

配置：Q2q/QCDX/OdinLab 全 `Start=4`，`Session Manager\BootExecute = autocheck autochk /p \??\C:`，`AutoChkTimeout=0`，
`OdinReport → fix.cmd`（`fsutil dirty/repair query` + 只读 `chkdsk C:`）。

真机：76 s 就回到 TWRP，但
- `fix.log` **一个字节都没写**（mtime 还是 12-02 的旧文件），`SYSTEM` hive 也没被 Windows 写过；
- 没有新 minidump，没有 `LogFiles\Chkdsk`；
- 回来后再挂载，卷**仍然是 ro（脏位还在）**。

⇒ 强制 `autochk /p` 的这次启动根本没走到 session 0 服务就自己重启了（大概 autochk 在这个坏 MFT 上失败→自动重启）。
**这条先搁置**：`fsck -d` 只清脏位不修 MFT 的问题还在，但不能靠 `autochk /p` 硬来；下次要么用 `chkdsk /f` 从另一台机器/离线挂载修，要么接受它。

## 84.2 r110（厂商 QCDX + primer 上电）—— 活了 35 s

`STARTO=0 PRIMER=1 PRIMEDELAY=2500 GXON=1 CXON=1 CXSTEP=5 BIND=0`（设备节点 Service=QCDX）
＋ `Services\QCDX Start=3`，ImagePath 指向**我们重签过的** `qcdxkm8350.diag.sys`。

真机：`tick` 一路到 t=35 175 ms，lab 走到 `bye` 正常返回，**没有冻结**。
但 `wd.log` 一个字节都没有（`OdinReport` 的 `cmd.exe /c wd.cmd` 在 35 s 内没跑起来），`q2q-notes.txt` 空（`FileLog=0`），
所以"QCDX 到底加载没有"没有直接证据。

## 84.3 r111（同配置 + 模块普查）—— 11 s 冻结，和自研 miniport 一模一样

给 primer 加了 `ModDumpAt`：`ZwQuerySystemInformation(SystemModuleInformation)` 把当前已加载模块逐个写进
`q2q-raw.txt`（`name=S<size> V<base> t=...`）。r111 设 `ModDumpAt=12`。

真机：
- `tick=1..6`，最后 t=10 953 ms；
- lab `s 8000` 在 6 s 进入、**永不返回**；
- 设备节点这一轮**从未经过我们的 `DxgkInitialize`**（我们是 boot-start primer，只上电）。

⇒ **厂商 KMD 这条路也会在 9–14 s 被同一堵墙打死**，而且它跟我们自己的 miniport 毫无关系。
结论升级（这次是真机对照）：**9–14 s 的整机冻结不是"我们的 miniport 写错了"，而是这台机器上"任何 WDDM 适配器被建起来"都会撞的平台级墙。**
r110/r111 同配置一个活 35 s、一个 11 s 死 ⇒ 这个墙是**竞态**（谁先谁后决定死活），和 r95（活）↔ r104（死）的规律一致。

## 84.4 一个很有用的发现：diag 版 QCDX 是带"失败步编号"的

`tools/diagpatch.py` 早就把 `qcdxkm8350.sys` 的 AddDevice 每一个失败分支改成了**不同的负数 NTSTATUS**，
PnP 会把它暴露成设备的 `DEVPKEY_Device_ProblemStatus`：

| ProblemStatus | 含义 |
|---|---|
| `0xFFFEFFFF` | AcpiBaseFile 加载（0x2e4a28 phase 0）失败 |
| `0xFFFDFFFF` | AcpiExtFile 加载（phase 1）失败 |
| `0xFFFCFFFF` | PEP 步：`IoBuildSynchronousFsdRequest` 返回 NULL |
| `0xFFFBFFFF` | PEP 步：QI 成功但接口被拒（Size>0x30 / +0x28==NULL） |
| `0xFFFAFFFF` | PEP 步：GPMD 数组分配失败 |
| `0xFFF8FFFF` | `IoGetDeviceObjectPointer(\Device\QCOM_PEPDriver)` 失败 |
| `0xFFF7FFFF` | PEP 接口函数（iface+0x28）返回错误 |
| `0xFFF0FFFF` | AddDevice 主体跑完了（被人为改成失败） |

⇒ 只要能在 Windows 里读到这个属性，就知道厂商 KMD 卡在哪一步，不用猜 ACPI。
（`out/qcdx.cmd` 就是为此写的：`Get-PnpDeviceProperty -KeyName DEVPKEY_Device_ProblemStatus`。）

## 84.5 r112（进行中）

r111 的同一配置 ＋ `ModDumpAt=5`（**从 5 s 起每秒 dump 一次模块表**，到冻结前一共 ~10 次），
＋ `OdinReport → qcdx.cmd`（只打印 ProblemStatus / ProblemCode / qcpep / QCDX 服务状态）。
判读：
- census 里出现 `qcdxkm8350.diag.sys` ⇒ 厂商 KMD 确实加载了，冻结发生在它建 adapter 的阶段；
- 没有它 ⇒ 服务根本没加载，得先解决"为什么 load 失败"（分发签名/导入/Start 组）；
- 若这轮活下来，`wd.log` 会直接给出 ProblemStatus 编号，直接对上 84.4 的表。

---

# 85. 冻结的真身：`bugcheck 0xCA`（PnP 致命错误）＋ 坏卷上写转储 = 永久卡死

## 85.1 r112：模块普查成功，但给的是"晚一拍"的答案

primer 加了 `ModDumpAt`（`ZwQuerySystemInformation(SystemModuleInformation)` 逐模块写 `q2q-raw.txt`，
`name=S<size> V<base>`），从 5 s 起每秒一帧：

```
t=9907  mod_count=135  dxgkrnl.sys S4AF000  odinlab.sys  Q2qA660Pnp.sys  qcpep8350.sys  BasicDisplay.sys
t=11015 mod_count=135  （同上）
```

**9.9 s / 11 s 两帧里都没有 `qcdxkm8350.*`**，所以肉眼看像是"厂商驱动根本没加载"。

## 85.2 但同一轮的 minidump 里有它，而且 bugcheck 不是"死机"

`logs/r112/minidump/040224-24609-01.dmp` 按 `DUMP_HEADER64` 正确解析：

| 字段 | 值 |
|---|---|
| MachineImageType | `0xAA64`（ARM64），8 核 |
| **BugCheckCode** | **`0x000000CA`** = `PNP_DETECTED_FATAL_ERROR` |
| P1 | `0xA` = **"Incorrect notify callback behavior"** |
| P2 | `0xffff978278905380` = 出问题的 **DRIVER_OBJECT** |
| P3 | `0` = 回调返回后的 IRQL |
| P4 | `0xfffc` = 回调返回后的 **APC disable count**（负了 4） |

dump 里 UTF-16 模块名同时出现 `qcdxkm…`、`Q2qA660`、`odinlab`、`dxgkrnl`、`BasicDisplay`。

⇒ **之前的"整机冻结"其实是 0xCA bugcheck**：系统要写内核转储，而 NTFS 卷是坏的（§83.3），
写转储卡死在磁盘上 ⇒ 看上去就是"整机不动、lab 也不动、永不返回"。这解释了 r104/r106/r107/r111 全部"冻结"现象。
（此前把它当"硬件 NoC 挂死"或"PDC 看门狗"都是错的，这是我的笔误。）

## 85.3 r113：两个探针把"厂商驱动到底加载没有"钉死

primer 新增 `ImgLoadAt`：用 `MmGetSystemRoutineAddress` 取 `MmLoadSystemImage`（不执行 DriverEntry，
只做映射+重定位+导入解析，零副作用），分别试三个镜像。真机：

```
t=12779  img_qcdx_diag = C000010E   <- STATUS_IMAGE_ALREADY_LOADED
t=12882  img_qcdx_orig = 00000000   <- 原厂 qcdxkm8350.sys 也能正常映射
（img_odinlab 那一条再也没写出来 —— 12.9 s 之后整机就没了）
```

结论：
1. **`qcdxkm8350.diag.sys` 在 12.8 s 之前就已经被 PnP 加载进内存了**（否则不会返回 ALREADY_LOADED）。
   r112 的普查帧停在 11 s，只是没赶上加载点。**"QCDX 加载不了"这个判断作废。**
2. **签名不是问题**：原厂 `qcdxkm8350.sys`（Microsoft `Windows OEM Root 2017 (TEST ONLY)`）在这里
   `MmLoadSystemImage` 直接成功 ⇒ 本机测试签名放行，之前"TEST ONLY 根不被认"的推断也是错的。
3. 12.9 s 之后整机消失，与 0xCA 的时间点吻合 ⇒ **QCDX 加载成功之后，在"设备启动/dxgkrnl 建 adapter"阶段触发 0xCA。**

## 85.4 这只 bug 是"某个驱动的 PnP 通知回调把 APC 计数弄坏了"

`P1=0xA` 的语义是：某个驱动注册了 PnP 通知（`IoRegisterPlugPlayNotification` 一类），
回调返回时 **IRQL/APC disable count 与进入时不一致**（这里多了 4 次"离开临界区"），系统直接 bugcheck。

- 我们自己的 KMD **完全不用** `KeEnterCriticalRegion/KeLeaveCriticalRegion/KeEnterGuardedRegion`
  （全仓库 grep 为空）⇒ 基本可以排除是自研 miniport 直接干的。
- 两条自研/厂商路径**都在同一阶段死**（自研 FDO + `DxgkInitialize`：r104/r106/r107/r114 ；
  厂商 QCDX 作 FDO：r112/r113），而不建 adapter 的那轮（r108，PrimerOnly）活到 45 s
  ⇒ 共同点就是 **dxgkrnl 开始接管设备**。
- 目前的首要嫌疑是 **dxgkrnl 自己的显示设备到达通知回调**在这台机器上不配对（因为我们的 ACPI/PnP 形状和它预期的不一样），
  其次是厂商栈里的某个通知注册者。

## 85.5 立刻做的一件事：把"卡死"变回"自动重启"

rr.sh 新增 `DUMPMODE`（`CrashControl\CrashDumpEnabled`，默认 3）。探索轮用 `DUMPMODE=0`：
bugcheck 时不写转储 ⇒ `AutoReboot=1` 立刻重启回 TWRP，**每一轮都能自己回来**（不再需要人肉断电）。
r114 = 自研 KMD + `Stage=0` + `DUMPMODE=0`，用来验证这一点。

## 85.6 下一步的候选（按性价比）

1. **确认 0xCA 的可复现性**（r114）：若 13 s 左右自动重启回 TWRP，则"卡死"这一章彻底翻篇，后面可以高频迭代。
2. **找出 0xCA 的 DRIVER_OBJECT 属于谁**：dump 里 P2 指向驱动对象，里面 `DriverStart` 落在某个镜像范围；
   可以把 dump 的模块基址表和 P2 附近的 `DRIVER_OBJECT` 结构对上（离线做，不占机时）。
   知道是谁之后才谈得上绕开。
3. **绕开触发点**（如果确认是 dxgkrnl 的通知回调）：
   - 设备节点不放在 `ACPI\VEN_QCOM&DEV_1A36` 上，而是**另建一个无 `_DEP`、无 `MON0` 子节点的 SSDT 设备**（`_CRS` 照抄 17 条描述符），
     让 dxgkrnl 面对一个"干净"的显示设备；
   - 或者砍掉 GPU0 `_DEP` 里的 `PEP0`（等长 AML 改名 `PEP0`→`GIO0`，`out/amlpatch.py` 已有字节补丁框架），
     看通知链是否还断。
4. 卷的修复仍待办（`autochk /p` 会把启动搞崩，见 §84.1），但它已经不再阻塞迭代（`DUMPMODE=0` 绕开了写转储）。

---

# 86. r114–r115：把"卡死"变成可迭代，并开始切 ACPI/PnP 形状

## 86.1 r114：`DUMPMODE=0` 成功把崩溃变回自动重启（运维层面的关键解锁）

配置：自研 KMD 作 FDO（`BIND=1`、`Start=3`）+ `Stage=0` + `GXON=1 CXON=1 CXSTEP=5` + `CrashDumpEnabled=0`。

真机：`gx_pre→gx_post(F8222000)`、`cx2_100c=F8222000` 之后日志停在 t=8.7 s，lab 停在 12 s，
**但手机在 ~14:25:14 自己回到了 TWRP**（≈ bugcheck 后 27 s）。

⇒ 确认两件事：
1. 崩溃点在 `DriverEntry` 里上电完成之后、进入 dxgkrnl 建 adapter 的窗口（r104 同款）；
2. **关掉内核转储后，bugcheck 会立刻重启回恢复模式**，不再需要人肉断电。
   **以后所有探索轮统一 `DUMPMODE=0`**（要取证时才单独开一轮）。

注意：`q2q_rawval` 是 `ZwWriteFile` 但**不 `ZwFlushBuffersFile`**，bugcheck 不会刷缓存，
所以崩溃前最后几秒的日志会丢（r114 就是因此停在 8.7 s，真实死亡时间 ~12 s）。

## 86.2 一条新的、很重的线索：这是 **Windows 26100（24H2/25H2）**

`DUMP_HEADER64.MajorVersion=15, MinorVersion=26100`。而 Fold3 参考项目跑的是 22000/22621 那一代，
SD2 的厂商栈（`qcdxkm8350.sys`，DriverVer 2021-11-23，WDDM 2.x）也是为那一代做的。

24H2 的 dxgkrnl 是 WDDM 3.2，对 miniport 的 PoFx/电源组件、`DxgkDdiQueryAdapterInfo` 新 caps
有一批新要求；`PNP_DETECTED_FATAL_ERROR / P1=0xA`（通知回调把 APC disable count 弄坏）这种断言失败，
最典型的成因就是"老驱动 + 新内核的断言"。

⇒ 三条路线，按性价比排：
1. **把设备挪到一个"干净"的 devnode**（无 PEP 依赖、无 MON0 子节点、无 `_DEP`），让 dxgkrnl 面对的 PnP 形状最简单；
2. ACPI 打补丁（`_DEP` 里 `PEP0`→`GIO0` 等长改名，`out/amlpatch.py` 已有字节补丁框架），再 `build-uefi.sh` 重编 UEFI；
3. 换 Windows 镜像到 22621/22000（工作量大：重装 + 重建全部 hive/驱动，但和参考项目完全对齐）。

## 86.3 r115（进行中）：把我们的 miniport 绑到 `ODIN00AB`（GPUD）

`SSDT_GPU2.asl` 里的占位设备 `GPUD`（`_HID ODIN00AB`）已经在 `Enum\ACPI\ODIN00AB\0` 里枚举出来了
（`ConfigFlags=0x40000000`，没有 Service），它的 `_DEP` **只有 MMU0/MMU1，没有 PEP0/PMIC/PILC/SCP**。

r115 = `DEVPATH='ControlSet001\Enum\ACPI\ODIN00AB\0' BIND=1 STARTO=3 Stage=0 GXON=0 CXON=0 DUMPMODE=0`。

判读：
- 若这轮**活到 lab 的 38 s `bye`**、并且 `q2q-raw.txt` 里出现 `add_enter`+`st_enter`+`st_stage=0`+`st_stop0`
  ⇒ **墙是 GPU0 那个 ACPI 形状（PEP/PMIC 依赖链）触发的**，不是 dxgkrnl 本身；
  下一轮就把 `_CRS` 的 17 条描述符加进 GPUD（或直接给 GPU0 砍 `_DEP`），一路推到 `Stage=3`。
- 若仍然 ~12 s 死 ⇒ 与 ACPI 依赖无关，是"任何 ACPI 显示设备 + dxgkrnl 3.2"的组合，
  直接转 86.2 的第 3 条（换镜像）或做 root-enumerated 设备（`Enum\ROOT\...` 离线建节点）。

## 86.4 已确认可以复用的工具

| 工具 | 用途 |
|---|---|
| `DUMPMODE=0` (rr.sh) | bugcheck → 自动重启回 TWRP，无人值守 |
| `MODDUMP=<k>` (primer) | 从第 k 秒起每秒把已加载模块表写进 `q2q-raw.txt` |
| `IMGLOAD=<k>` (primer) | `MmLoadSystemImage` 探针，返回镜像能不能映射的精确 NTSTATUS（零副作用） |
| `out/qcdx.cmd` | 读 `DEVPKEY_Device_ProblemStatus`（diag 版 QCDX 的失败步编号，见 §84.4）；**必须是 CRLF 换行**，否则 cmd 只跑第一行 |
| `tools/diagpatch.py` | 生成带"失败步编号"的 `qcdxkm8350.diag.sys` |
| `out/amlpatch.py` | DSDT.aml 字节补丁（等长替换，`Return(Zero)`→`Return(Ones)` 等） |
| `build-uefi.sh [RELEASE]` | BootShim + odinPkg + 打包 `out/uefi-odin-woa-<TARGET>.img`（一条命令全流程） |

## 87. 2026-12-13 下午：`DxgkInitialize` 在 26100 上是**成功**的 —— 墙在 `AddDevice` 里的 I/O

### 87.1 r116 —— 不是 I/O，也不是门控；是 DriverEntry 自己卡住

r116 = `STARTO=3 BIND=1 PRIMER=0 GXON=1 CXON=1 CXSTEP=5 NOJRN=1 TICK=0 DUMPMODE=0`。

`q2q-raw.txt` 全文只有 17 行，最后一行是 `cx2_100c t=8786`（8.786 s），**整个 CX 上电序列停在
第 4 步之后**。而 lab 在 `t uptime_s=0xC`（12 s）仍正常应答，直到第二个 `s 8000` 才不再返回。

⇒ 「文件 I/O 拖死系统」的假设被排除（这轮已经关掉 journal 和 tick），真正发生的是：
**DriverEntry 在 `q2q_cx_on()` 里停住不返回**，而 `Start=3` 的 DriverEntry 是在 PnP 的启动 IRP 里跑的，
启动 IRP 永不完成 ⇒ PnP 只能 bugcheck。r114 的日志也停在同一行（`cx2_100c t=8725`），可以互证。

### 87.2 r117 —— 决定性的半步：`DxgkInitialize` 成功

这轮把 MMIO 全部关掉（`GXON=0 CXON=0`），只留 `DxgkInitialize`，并给源码加了三个落盘标记：

```
trace=00000000 t=8145
dxgk_inline_pre=... t=8146
dxgk_call=00000000 t=8146
dxgk_ret=S00000000 V00000000_00000000 t=8146     <-- DxgkInitialize 返回成功
dxgk_inline=00000000 t=8146
de_deferred=00000000 t=8146
de_exit=00000000 t=8146                          <-- DriverEntry 正常返回
add_enter=00000000 t=8154                        <-- dxgkrnl 回调我们的 DxgkDdiAddDevice
```

**这是本项目第一次在 Windows 26100 / WDDM 3.2 上把 miniport 注册进 dxgkrnl 并拿到 AddDevice 回调。**
之前"26100 和老 WDDM 2.0 miniport 不兼容 ⇒ 必然 0xCA"的判断（§86.2）**是错的，我记一笔笔误**。

然后系统在 `add_enter` 之后 ~2~4 s 死机（lab 的 `s 8000` 从 4 s 起就再没回 `s-done`）。

### 87.3 r118 —— 不是 `IoGetDeviceProperty`

`add_device` 的第一件事是 `scoped_pdo()`（两次 `IoGetDeviceProperty` 读 ACPI HardwareID）。
r118 加了 `Parameters\SkipHwId=1` 直接跳过它：**仍然停在 `add_enter` 之后再无任何一行**。
⇒ PDO 属性查询无罪。

### 87.4 嫌疑收敛到"PnP 回调里做 I/O"

`add_enter` 这一行正是 `q2q_early_note()` → `q2q_rawlog()`（`ZwCreateFile`+`ZwWriteFile`+`ZwFlushBuffersFile`+`ZwClose`）
写进 `C:\woa-diag\q2q-raw.txt` 的。它写成功了，紧接着的下一行（无论是 `q2q_diag_value` 的
`ZwSetValueKey`，还是我加的 `add_hwid_skipped`）**一行都留不下来**。

机制上非常吻合 0xCA / P1=0xA 的定义（"a driver failed to preserve IRQL or APC disable count across
a PnP notification callback"）：`AddDevice` 是在 dxgkrnl 的 PnP 通知/启动路径里被调用的，
在这里做同步文件 I/O 会走进文件系统栈、进而可能要发 PnP IRP，自己把自己锁死；
PnP 管理器回来时发现 APC/IRQL 状态被破坏，直接 bugcheck。

于是 r119 改成纪律性的做法，并把日志通道也换掉：

1. 新增全局 `Q2qInPnp`：`add_device` / `start_device` 用 wrapper 包住，进入置 1、返回清 0；
2. `Q2qInPnp` 为 1 时，`q2q_early_note` **不写文件**，`q2q_diag_value` **不写注册表**，只进内存环形缓冲；
3. `q2q_note_flush()` 也从"只在 journal 打开时才刷"改成**每秒由 init 线程无条件回放**，
   没有 journal 就直接用 `q2q_rawval` 写 raw 文件 —— 这样 PnP 回调里的每一步都会晚 1 秒出现在日志里；
4. `start_device` / `add_device` 本体拆成 `*_body`，wrapper 里补 `add_exit` / `st_exit` 标记。

r119 = `STARTO=3 BIND=1 GXON=0 CXON=0 SKIPHWID=0 TICK=1 DUMPMODE=0`（相对 r118 只改了一件事：
PnP 回调里不再有任何 I/O）。判读标准：

- 活到 44 s 且日志里出现 `add_exit` + `st_enter` + `st_stage` + `st_stop0`/`st_exit`
  ⇒ **找到真正的墙并已越过**，`StartDevice` 首次在 26100 上被调用；下一步把上电从 DriverEntry 挪到线程，重开 `GXON/CXON`。
- 仍死在 `add_enter` 之后 ⇒ I/O 无罪，嫌疑转向 dxgkrnl 在 AddDevice 返回后的动作（TDR/组件注册），
  那时再上 root-enumerated devnode 和转储取证。

## 88. r119–r124：把「9 秒死」的变量逐个砍掉

### 88.1 先记一条方法论上的坑（我自己的笔误）

r119 的 `q2q-raw.txt` 是 **0 字节**，我一度以为"驱动没加载"。实际上这轮之后才发现：
`q2q_early_note()` 在 PASSIVE_LEVEL 会顺手写一行 raw，而 **PnP 回调里的第一次写就发生在 `add_device` 入口**
（`add_enter`）。所以"最后一行是 add_enter"不等于"AddDevice 有问题"，只等于"写到这里就停了"。

### 88.2 r120 = 对照组：**没有显示驱动时，机器能活 147 秒**

`STARTO=4`（禁用我们的服务）+ `BIND=0` + `QCDXOFF=1` + 开机跑 `chkdsk C: /scan`：

```
> t   t uptime_s=0x00000024   (36 s)
> t   t uptime_s=0x00000042   (66 s)
> t   t uptime_s=0x00000061   (97 s)
> t   t uptime_s=0x0000007F   (127 s)
> t   t uptime_s=0x00000093   (147 s)
> bye   bye
=== done uptime_s=0x00000093
```

**147 秒，正常 bye，正常回 TWRP。** 这条对照把范围钉死了：崩溃只在"我们的 .sys 被当成显示驱动的函数驱动"时发生，
跟 NTFS、跟 lab、跟 UEFI、跟电池都无关。

（顺带：`chk.log` 只有三条 echo 标记，`fsutil`/`chkdsk` 一行输出都没有 —— 说明 OdinReport 这个
`cmd.exe /c` 服务在启动早期跑起来了，但 `chkdsk` 自己没产出。这条线索先挂起，现在不靠它。）

### 88.3 r121 / r122 / r123 / r124：死亡时间恒定在 ~8.5 s，与写盘量无关

| 轮 | 配置差异 | 最后一行 | 时间 |
|---|---|---|---|
| r121 | 干净 fsck 后重跑 r119 | `gate_count`（flush 回放） | 7.659 s |
| r122 | 日志加 ESP 通道（失败，见 88.4） | `gate_count`（同上） | 8.842 s |
| r123 | PnP 回调内完全禁 I/O | `gate_count` | 8.392 s |
| r124 | **`Quiet=1`：只剩 14 行标记** | `dxgk_call` | 8.502 s |

四轮日志量从 18 行降到 14 行，死亡点始终在 **8.4–8.9 s**，lab 的 `s 8000`（4 s 起睡 8 s，应当 12 s 回）
**一次都没回来**。⇒ **不是"写到第 N 行崩"，是"到点崩"**。刷盘/写盘这条线可以收起来了（§87.4 的推断作废）。

r124 的完整 14 行：

```
de_first=... t=8453
de_path_ok=... t=8479
driver_entry_pnp_gpu_bo_active=... t=8484
dxgk_inline_pre=... t=8486
de_enter=S00000000 V00000000_00002120 t=8486     <- 以下都是 init 线程回放
gate_open / gate_params / gate_count / gate_set / gate
journal_dir / journal / trace
dxgk_call=00000000 t=8502                        <- 进入 DxgkInitialize
```

r117 里 `dxgk_call` 与 `dxgk_ret` 是同一毫秒返回的，所以 r124 缺 `dxgk_ret` 更可能是"死在 8.5 s 之后、
这段写没落盘"，而不是"卡在 DxgkInitialize 里"。两种解释都指向同一件事：
**DxgkInitialize 之后 1–3 秒内，dxgkrnl 开始驱动这个 ACPI 显示设备，机器就没了。**

### 88.4 失败的尝试：把日志写进 ESP（FAT32）—— Windows 默认不挂载 ESP

`esp` = `/dev/block/sda34`，FAT32，508 MB / 480 MB 可用，TWRP 直接可读写。我让驱动先探测
`\??\GLOBALROOT\Device\HarddiskVolume1..12\woa-diag\espok.txt`，命中就写 ESP。
结果 `esp-raw.txt` **0 字节**，驱动回落到 NTFS：**Windows 根本没给 ESP 分配卷号**
（ESP 只在需要时挂载，通常没有 `\Device\HarddiskVolumeN`）。

如果以后还要一条不依赖 NTFS 的通道，可行做法有两条：给 ESP 在离线注册表里写死盘符
（`\DosDevices\Y:` = 磁盘签名+偏移），或直接对 `\Device\HarddiskN\PartitionM` 做裸扇区写。
**现在不做**——88.3 已经把"写盘导致崩溃"排除掉了。

### 88.5 r125（正在跑）：root 枚举的 devnode

既然 ACPI 的 GPU0（r116）和 GPUD/ODIN00AB（r115）都死，下一个变量就是**父设备本身**：
离线在 hive 里建 `Enum\ROOT\Q2qGpu\0000`（`ClassGUID={4d36e968…}`、`HardwareID=ROOT\Q2qGpu`、
`Service=Q2qA660Pnp`、`Driver={…}\0001`）+ 对应的 `Control\Class\{…}\0001`，
同时把 GPU0/GPUD 两个 ACPI 节点的 `Service`/`Driver` 删掉，保证只有一个适配器启动。
我们的 KMD 是按物理地址自己映射 MMIO 的，所以不需要 ACPI 资源；`SkipHwId=1` 跳过硬件 ID 校验。

判读：
- 活到 44 s 且出现 `add_exit`/`st_enter` ⇒ **ACPI/PEP 通知链就是 0xCA 的来源**，之后沿 Stage 阶梯往上推；
- 仍然 ~9 s 死 ⇒ 与父设备无关，是 `dxgkrnl 3.2 + 非标准 miniport` 的组合，转"换 22621 镜像"或换 dxgkrnl。

## 89. 0xCA 的凶手有了第一个硬证据：`qcpep8350.sys`

### 89.1 从转储里把 P2 解出来

`logs/r112/minidump/040224-24609-01.dmp` 是唯一一份 0xCA 转储。它的 triage 段里有一张
「{虚拟地址, 文件偏移, 长度}」描述符表，P2（`0xffff978278905380`）在表里配了 **0x150 字节**，
正好是 `_DRIVER_OBJECT` 的大小。按 x64 布局解析：

```
Type=4  Size=0x150            <- 确认是 DRIVER_OBJECT
DeviceObject  = 0xffff97827f202de0
Flags         = 0x41a
DriverStart   = 0xfffff800d6870000
DriverSize    = 0x2cb000       <-- 关键
DriverSection = 0xffff978277678690
MajorFunction[0..3] 全部相同   <- PnP/IRP 分发被接管
```

拿 `DriverSize=0x2cb000` 去比对 r112 自己的模块普查（170 个模块，`name=S<size> V<base>`）：

```
qcpep8350.sys   size=0x2cb000   base=0xfffff803b8e90000   <- 全系统唯一匹配
```

⇒ **P2 就是 Qualcomm PEP（电源引擎插件）驱动 `qcpep8350.sys` 的 DRIVER_OBJECT。**
0xCA / P1=0xA（"某个 PnP 通知回调返回时把 IRQL 或 APC disable count 改了"）+ P4=`0xfffc`
（APC 计数成了 -4），指向的就是 **PEP 的 PnP 通知回调**。

这条证据同时解释了一个一直想不通的现象：**我们自己的 KMD 和厂商 QCDX 撞的是同一堵墙** ——
因为崩的不是显卡驱动，而是 GPU 电源通知链上的 PEP。

注意口径：`DriverStart` 与普查里的 base 不一致（不同一次引导），所以这是**按镜像尺寸唯一匹配**的结论，
不是地址相等证明；PEP 的名字/路径 buffer 不在小转储里，读不到。

### 89.2 r125 = 另一个方向的对照：ACPI-free 的 root 节点，机器活满 50 秒

`ROOTDEV=1`：离线建 `Enum\ROOT\Q2qGpu\0000` + `Control\Class\{4d36e968…}\0001`，
同时把 GPU0 / GPUD 两个 ACPI 节点的 `Service`/`Driver` 清空，只留一个适配器。

```
> t  0x04 → 0x0C → 0x15 → 0x1F → 0x29 → 0x32   (4/12/21/31/41/50 s)
> bye  bye
=== done uptime_s=0x00000032
```

**50 秒全程正常，OdinReport 也跑完了。** 但两个冷水：

1. `q2q-raw.txt` **0 字节** ⇒ DriverEntry 根本没跑，root 节点没被启动；
2. r125 的 `wd.log` 里有 `dir C:\Windows\System32\drivers` 的真实输出，里面
   **没有 `Q2qA660Pnp.sys`、也没有 `odinlab.sys`** —— 只有 9 个 qcdx 文件。

第 2 点非常重：TWRP 侧 push 后 md5 校验是通过的，但**Windows 启动后那个文件不在**。
最合理的解释是 **NTFS 的 `$LogFile` 重放**：我们从一个"上次崩溃留下的脏卷"上写文件，
Windows 挂载时重放它自己的日志，把元数据（甚至 `SYSTEM` 这个 hive 文件）退回到崩溃前的状态。
这能同时解释 r119 的 0 字节日志、r125 的空日志，以及"同一份配置有时跑得起、有时跑不起"。

⇒ 以后每轮都必须先确认 `Q2qA660Pnp.sys` 与 `SYSTEM` 在**Windows 眼里**存在，否则整轮作废。
可行的确认办法：让 odinlab 在启动时 `dir` 一次驱动目录（它已经在跑），或者让 `wd.cmd` 把
`dir` 写进 `wd.log`（r125 已经证明这条能出数据）。

root 节点没启动的原因也很清楚：只有一个 `Service`/`Driver` 值不够，PnP 认为设备"未安装"（缺 INF）。
要让它真正加载，得补一份 `q2qgpu.inf`（放 `C:\Windows\INF`，class key 里写 `InfPath`/`InfSection`）。

### 89.3 r126（正在跑）：把 PEP 关掉，看 GPU0 还能不能启动

`PEPOFF=1` → `ControlSet001\Services\qcpep` `Start=4`，其余同 r124（GPU0 绑定、`Stage=0`、不碰 MMIO）。

- 活到 44 s 且出现 `add_exit`/`st_enter` ⇒ **PEP 的回调就是 0xCA 的来源**，这条路继续往下走；
- 完全没日志（设备没启动）⇒ PEP 是 GPU0 `_DEP` 的必需项，关掉它 ACPI 就不让设备启动；
  那就得改成"修 PEP"或"走 root 节点 + INF"。

## §90 r128：回到"项目原版驱动"，终于撞到真正的墙 —— ACPI `_CRS` 资源数量（2026-12-13 15:00）

### 90.1 为什么先做这件事

用户问"为什么不能直接用项目里的驱动"。把 `agcarbajo/Port-Windows-11-Galaxy-Z-Fold3` clone 下来逐文件比对：

| 比较项 | 结果 |
|---|---|
| `drivers/src/q2qa660` 文件数 | 87 |
| 我们 `kmd/q2qa660` 与它**逐字节相同**的文件 | 85 / 87 |
| 仅有的 3 个差异 | `q2q_gmu_cold_pnp.c.inc`（15 KB → 48 KB）、`q2q_gmu_cold_pnp.inc`（22 KB → 26 KB）、`q2q_gmu_timed_log.inc` |

结论：我们跑的就是这个项目的驱动，但被我这几轮的调试代码改得面目全非（加包装函数、`InPnp` 抑制、
`DriverEntry` 里连写十几个注册表值 + `ZwFlushKey`）。上游注释里明确写过"早期 `DriverEntry` 里的
注册表 flush 会让 GPU 晚 35 秒才起来，所以改成内存缓冲 + 系统线程事后写"——我等于把它改回去了。

r128 = **把这三个文件恢复成仓库原版**，重新编译签名（`out/Q2qA660Pnp.signed.sys`，md5 `607c06cf`），
配置 `STARTO=3 BIND=1 QCDXOFF=1 DUMPMODE=0 REBOOTAT=60`。

### 90.2 真机日志（logs/r128）

`journal/entry.jsonl` 只有 8 行，但信息量比之前几十轮都大：

```
driver_entry_pnp_gpu_bo_active      0
dxgk_initialize                     0
pnp_exact_gpu_hardware_id           0        <- 硬件 ID = ACPI\QCOM1A36，匹配
pnp_owned_context_created           0
pnp_get_device_information          0        <- 第一次进到 StartDevice 里
pnp_translated_resources_verified   -1073741438   (= 0xC0000182)
pnp_context_removed                 0
dxgk_ddi_unload                     0
```

- **`add_device` 首次全程通过**（以前 `SKIPHWID` 就是为了绕这一关）。
- `StartDevice` 也进去了，`DxgkCbGetDeviceInformation` 成功。
- 死在资源校验，`0xC0000182` = `STATUS_DEVICE_CONFIGURATION_ERROR`。
- `lab.out` 活到 `t=0x22`(34 s)，死在第 4 个 `s 10000` 中间（34–44 s），没有 `bye`。
- 我的 `labr128.txt` 里用了 `v` 和 `drvreal` 两个命令，这版 lab 不认识（`ERR unknown command`）——
  笔误，浪费两条命令，没影响结论。

### 90.3 0xC0000182 的原因（代码 + 我们 DSDT 的事实）

`pnp_resources()` 的硬条件：

```c
if (partial->Count != 11) return STATUS_DEVICE_CONFIGURATION_ERROR;
...
if (ordinal == 2 && Memory && Start == 0x03D00000 && Length == 0x40000) ...
if (ordinal == 3 && Memory && Start == 0x03D60000 && Length == 0x3F000) ...
if (ordinal == 4 && Interrupt) ...
if (ordinal == 8 && Memory && Start == 0x03D90000 && Length == 0x9000) ...
if (ordinal == 9 && Memory && Start == 0x03DE0000 && Length == 0x10000) ...
```

把 `DSDT.aml` 里 `\_SB.GPU0._CRS` 的 0xD3 字节缓冲解出来，**实际是 16 个描述符**：

```
0  mem 0x0AE00000/0x200000   1  mem 0x088E0000/0x34000
2  int 0x73                  3  int 0x375        4  int 0x36E
5  mem 0x03D00000/0x3F010    6  mem 0x03D60000/0x3F000
7  int 0x14C                 8  int 0x14D
9  mem 0x0B290000/0x10000   10  mem 0x0B490000/0x10000
11 mem 0x03D90000/0x9000    12  mem 0x03DE0000/0x10000
13 mem 0x0C200000/0xFFFF    14  mem 0x0AA00000/0x100000
15 int 0xCE (带 resource source \_SB.GIO0)
```

16 ≠ 11 ⇒ 函数在循环**之前**就返回，所以 journal 里一条 `translated_resource` 都没有。

Fold3 的 `_CRS` 是 8 内存 + 3 中断 = 11，并且顺序刚好满足 2/3/4/8/9：

```
0  mem 0x0AE00000/0x84000    1  int 0x73
2  mem 0x03D00000/0x40000    3  mem 0x03D60000/0x3F000
4  int 0x14C                 5  int 0x14D
6  mem 0x0B290000/0x10000    7  mem 0x0B490000/0x10000
8  mem 0x03D90000/0x9000     9  mem 0x03DE0000/0x10000
10 mem 0x0C200000/0xFFFF
```

### 90.4 修法

`ABUF` 在 AML 里是固定 0xD3 字节，所以**等长改写 + 重算 DSDT 校验和**（不改表长，不动 FV 尺寸）：

```
python3 tools/dsdt_gpu_crs.py .../Silicium-ACPI/Platforms/Xiaomi/odin/DSDT.aml --patch
# GPU0 _CRS buffer at file offset 0xb6b0
# patched: 11 descriptors, checksum 0x9d
```

回读验证：11 个描述符，顺序与期望完全一致，EndTag 在 123 字节处，后面 86 字节补 0。
备份：`DSDT.aml.pre_crs11`。`RESI` 方法（19 项）**没动**；`_DEP` 也没动（DSDT 的 GPU0 自带
MMU0/MMU1/IMM0/IMM1/PEP0/PMIC/PILC/RPEN/TREE/SCM0 十项）。

→ r129 = 同一份原版驱动 + 新的 `_CRS`，只改这一个变量。

### 90.5 顺带发现：PEP 带着 Fold3 项目标记过的"坏"指令

`drivers/tools/make_pep_lmh.py` 说：Lahaina/Kona 的 PEP 给 LMH 中断掩码（GSIV 62/63）写错值，
会造成中断风暴 → `DPC_WATCHDOG_VIOLATION (0x133)`；它改三条 `mov` 立即数。

逐字节核对我们的 `qcpep8350.sys`（sha256 `ca1a2b19…`）：**三个位置和它"改之前"的值一模一样**

| RVA | 我们 | Fold3 改成 |
|---|---|---|
| 0x71C24 | `0x52b00008` | `0x52a80008` |
| 0x71C38 | `0x52800028` | `0x52b00008` |
| 0x71C40 | `0x52800108` | `0x52800088` |

已按同一补丁生成并签名 `out/qcpep8350-lmh.sys`（md5 `adc7d111`），工具 `tools/pep_lmh.py`（可复用，
会校验三条指令、清 Authenticode/checksum 后由 osslsigncode 重签）。等 `_CRS` 这关过了再上（一次一变量）。

### 90.6 订正（两处笔误）

1. **§89 的"r125 走 root 节点活 50 s ⇒ 绕过了 0xCA"是错的**：那几个 round 里驱动根本没加载。
2. 之前"TWRP 推的 `.sys` Windows 看不到 / NTFS 日志回放吞文件"整条结论也来自同一个误读：
   `wd.cmd` 里写的是 `dir C:\Windows\System32\drivers\qcdx*`，**通配符只列 qcdx 文件**，
   我却把它当成完整目录列表。实际 TWRP 侧 md5 与盘上文件一直是对的，`q2qgpu.inf` 也在。
   这一条把好几轮（r119/r125/r127）的分析带偏了。

## §91 r129：`_CRS` 改成 11 项后，资源校验 + PEP 全部通过，卡在"GPU 电源域没上电"（2026-12-13 15:02）

### 91.1 配置

`STARTO=3 BIND=1 QCDXOFF=1 DUMPMODE=0`，镜像 `out/uefi-odin-woa-RELEASE.img`（DSDT 已按 §90 改），
驱动 = 仓库原版（md5 `607c06cf`）。只改了 `_CRS` 这一个变量。

### 91.2 真机日志（logs/r129/journal/entry.jsonl，摘录）

```
dxgk_initialize                    0
pnp_exact_gpu_hardware_id          0
pnp_owned_context_created          0
pnp_get_device_information         0
translated_resource  ordinal 0  type=Mem  start=0x0AE00000 len=0x84000
                    ordinal 1  type=Int  vector 0x920
                    ordinal 2  type=Mem  start=0x03D00000 len=0x40000   <- GFX
                    ordinal 3  type=Mem  start=0x03D60000 len=0x3F000   <- CONT
                    ordinal 4  type=Int  vector 0x820                   <- GFX irq
                    ordinal 5  type=Int  vector 0xB21                   <- LPAC irq
                    ordinal 6  type=Mem  start=0x0B290000 len=0x10000
                    ordinal 7  type=Mem  start=0x0B490000 len=0x10000
                    ordinal 8  type=Mem  start=0x03D90000 len=0x9000    <- GPUCC
                    ordinal 9  type=Mem  start=0x03DE0000 len=0x10000   <- RSC
                    ordinal 10 type=Mem  start=0x0C200000 len=0xFFFF
pnp_translated_resources_verified  0            <- §90 的修法成立
open_pep_provider                  0
query_pep_interface_v2             0 (size 48)
pep_provider_original_anchors      0
pep_g1md_f0_callback               0
map_owned_gpucc_mmio               0 (0x9000)
gpucc_cx_gdsc                      0x00222001
gpucc_gx_gdsc                      0x00222001
gpucc_ahb_clk                      0x00000000
gpucc_cx_gmu_clk                   0x80000421
gpucc_cx_apb_clk                   0x80000000
gpucc_cx_snoc_dvm_clk              0x80000000
owned_power_gate_rejected_without_clock_writes  0xC00000A3 (STATUS_DEVICE_NOT_READY)
unmap_owned_mmio_complete          0
pnp_owned_gmu_hfi_query_complete   0xC00000A3
pnp_context_removed / dxgk_ddi_unload
```

- **第一次真正和 PEP 通了话**：`\Device\QCOM_PEPDriver` 打开、QUERY_INTERFACE v2 拿到 48 字节接口、
  三处代码锚点校验通过、G1MD F0 回调返回 0。
- PEP 二进制确实是驱动期望的那一版：`SizeOfImage=0x2CB000`、`e_lfanew=0x110`、机器码 `0xAA64`，
  且 RVA `0x45290/0x205e0/0x20a10` 三个锚点逐字节匹配（`tools/pep_lmh.py` 的补丁不碰它们）。
- 机器活到 `t=0x2C`(44 s) 之后结束；这是 `wd.cmd` 里 `shutdown /r /t 45 /f` 的计划重启，
  不是崩溃（前几轮把这个当成"8.5 s/35 s 神秘死亡"，也是误读）。

### 91.3 卡点：`live_power()` 只检查、不上电

`q2q_timed_cold_start.c.inc`：

```c
static BOOLEAN live_power(VOID)
{
    cx  = rd(RunGpucc + 0x106c);
    ahb = rd(RunGpucc + 0x1078);
    gmu = rd(RunGpucc + 0x1098);
    if ((cx & 0x80000000) && !(ahb & 0x80000000) && !(gmu & 0x80000000)) return TRUE;
    RunUnsafe = TRUE;          /* 单向闩锁，之后所有硬件操作都拒绝 */
    return FALSE;
}
```

寄存器语义（本仓库 `OdinClocks.h` 里的引用值：GDSC bit0=SW_COLLAPSE、bit1=HW_CONTROL、bit31=PWR_ON；
分支 bit31=CLK_OFF）：

| 需求 | 我们读到 | 结论 |
|---|---|---|
| CX_GDSC bit31=1 | `0x00222001`（bit0=1, bit31=0） | **CX 域是塌陷/断电状态** |
| GMU 分支 bit31=0 | `0x80000421` | **GMU 时钟停着** |
| AHB 分支 bit31=0 | `0x00000000` | 已开 |

也就是说：**Fold3 的固件在 Windows 启动前就把 GPU CX 域和 GMU 时钟留在开启状态，odin 的 UEFI 没有。**
驱动本身不负责上电（`reset_power_gate()` 也只是再检查一次 `live_power()`），所以它在 odin 上永远走不过这一关。

### 91.4 r130 的做法

在 `exercise_pep_and_mmio()` 映射完 GPUCC 之后、读那 6 个寄存器之前，加一段 odin 专用前置
（`q2q_gmu_cold_pnp.inc`，35 行，已标注 "odin r130"）：

1. 若 `CX_GDSC` 的 bit1(HW_CONTROL)=0 且 bit31=0：写 `value & ~1`（清 SW_COLLAPSE），轮询 bit31 变 1（≤500 µs）；
2. 对 `0x1078/0x1098/0x1088/0x108C` 四个分支：若有 bit31(CLK_OFF)，清掉并轮询归零；
3. 再走原有读取与 `live_power()` 判断。

若这一关过，接下来就是仓库自己的 `cold_start()`：`cold_initial_*` 九个寄存器必须等于
`{0,0,0,0,0,0,15,0x4052,0}`，然后是 GMU 固件 TCM 装载、HFI 表、`q2q_gmu_start_once()`——
这条路径在 Fold3 上是被验证过的，只要把 odin 的前置状态凑对。

驱动 md5：`cb06a1bc`。镜像不变（`_CRS` 仍是 11 项），仍只改这一个变量。

## §92 r132：GPU 真的被点亮了 —— GMU 固件启动、HFI 全流程、CP 预检 21 项全过（2026-12-13 15:09）

### 92.1 做了什么

r130 第一次尝试在驱动里给 GPUCC 上电，**SoC 立刻硬复位**（journal 一条都没写出来）。
r131 加了"每个寄存器写之前先落盘"的踏步日志，但 journal 这个通道本身不稳（只写到第 1 个资源就断）。
r132 给 odin 专用步骤加了一条独立通道 `odin_raw()`：每行 `ZwCreateFile(FILE_WRITE_THROUGH)` + 写 + `ZwClose`，
不走项目的 journal。虽然这条 `q2q-raw.txt` 最后仍是 0 字节（`\SystemRoot` 在 StartDevice 时机还不可写），
但 journal 这次完整落盘了 346 行——问题出在通道，不是硬件。

### 92.2 真机日志里的关键事实（logs/r132/journal/entry.jsonl）

**电源前置（我们自己的 35 行）全部成功：**

```
odin_step_branch            0x1078 (AHB)   已开
odin_step_branch_ungated    0x1088 APB     等待 1 µs
odin_step_branch_ungated    0x108C SNOC    等待 1 µs
odin_step_branch_ungated    0x1098 GMU     等待 1 µs
odin_step_cx_gdsc_read      0x00222001      (bit0=SW_COLLAPSE, bit31=0)
odin_step_cx_gdsc_write     0x00222000
odin_step_cx_gdsc_powered   spin=1          -> bit31 在 1 µs 内置起
gpucc_cx_gdsc               0xF8220000      ✓ 上电
gpucc_gx_gdsc               0xF8224000      ✓
gpucc_cx_gmu_clk            0x00006221      ✓ CLK_OFF 清掉
gpucc_cx_apb_clk            0x00000000      ✓
gpucc_cx_snoc_dvm_clk       0x00000000      ✓
```

**然后项目自己的 `cold_start()` 一路通过**：

| 阶段 | 结果 |
|---|---|
| `cold_initial_*` 九个寄存器 | `0,0,0,0,0,0,15,0x4052,0`，与期望完全一致 → `cold_exact_initial_state_verified` |
| SMMU msm 拥有者 | open / power hold / 8 children / publish / activate 全 0 |
| GMU 固件 TCM 装载 | `cold_tcm_load_retained_result = 0`，stage verified，core 0x30000008 |
| 寄存器配置 | `cold_register_config_completed = 0` |
| CM3 释放 | `cold_cm3_release_attempted` / `reset_write_issued` |
| **GMU 固件启动** | `cold_fresh_fw_init_verified = 1`，`fw_init_result = 256`，**20.3 ms** |
| HFI 版本查询 | 往返验证 1，固件版本 **0x30000008 (3.0.8)**，HFI 0x20010000 |
| HFI perf / bw 表 | 分别注册 opcode 4 / 3，往返验证 1 |
| HFI core start | opcode 14，往返验证 1 |
| HFI 低功耗投票 | low_gx / low_bw / postvote 全部往返验证 1 |
| GPU OOB（GX 上电） | `gpu_oob_fresh_ack_raw=0x80000001`，`gpu_oob_gx_on_with_request_held=1` |
| SMMU CB0 | 创建/激活/域验证 1，NC 读写契约 0x161，CPU 内容保持 |
| SQE / CP 缓冲 | SQE stage 40492 B、CP ring/result/reglist 三块 IOVA 分配成功 |
| CP 预检 | 21 项全部读出（rbbm 1、irq 0、fault 0、gx halt ack、gbif halt ack=3 …） |

**这是第一次在 odin 上把 Adreno 660 的 GMU 真正跑起来并完成 HFI 握手。**

### 92.3 最后的堵点：ZAP/PIL 的三个文件

```
gpucc_cx_gdsc_before_zap_load_raw   0xF8220000
gpucc_gx_gdsc_before_zap_load_raw   0xF8224000
zap_native_open_status              0xC0000034   STATUS_OBJECT_NAME_NOT_FOUND
zap_original_provider_hash_verified 0xC0000034   (期望 442592 字节)
```

`load_auth_zap_retained()` 需要三样东西，缺一不可：

| 文件 | 期望 | 我们有的 | 处理 |
|---|---|---|---|
| `PilProviderPath` = `\SystemRoot\System32\drivers\qcpil.sys` | 442592 字节，SHA `0890962a…`，且**已加载**的 `\Device\PIL` 的 `DriverSize` 必须是 `0x71000` | 系统里是另一版 436864 字节，`drivers\` 下干脆没有 | 用 Samsung BSP 同版本 `qcpil.sys`（442592，SHA 完全匹配）+ 同目录 `.cat`，同时放进 DriverStore 和 `drivers\` |
| `a660_zap.elf` | 14264 字节，SHA `b7140f90…` | odin 原厂 14264 字节，SHA `1930c266…` | 重绑到 odin 自己的（PIL 只认设备能验的签名，哈希只是驱动的自检） |
| `approval.bin` | 40 字节 | 不存在 | = `"Q2QZAPOK" + sha256(a660_zap.elf)`，现算 |

说明：`approval.bin` 只是"声明这个 ZAP 已获授权"的自证文件（40 字节 = 8 字节魔数 + 32 字节固件哈希），
驱动校验它的 SHA 后还会通过 `\??\PIL` 发 `0x9c41241c`（`PilGfxSuc`，PasId 13）让 PIL 去验签加载。
真正的签名校验在 PIL/安全固件里，不在我们的哈希里。

`ACPI\QCOM1AE0`（`qcPILC`）在我们镜像里是存在的，所以 `\Device\PIL` 可打开。

r133 = 换 qcpil（同版本、带 cat）+ 放 ZAP 载荷 + 按 odin 文件重绑两条哈希，其余不变。
驱动 md5 `dee91e20`。

## §93 r133：WDDM 全链路在 odin 上跑通 —— StartDevice 返回 0，桌面帧被我们自己拷进 1080×2400 面板缓冲（2026-12-13 15:14）

### 93.1 结论（先说结果）

r133 是本项目第一次在 odin 上让 **WDDM 端到端成立**：ZAP/PIL 验签加载成功 → GPU 保持在电 → `DxgkDdiStartDevice` 返回 `STATUS_SUCCESS`（`wddm_start_device_result = 0`）→ 显示子设备启动 → 25 次 adapter 查询、3 次创建设备、2 个上下文、58 次提交、**58 次 present、58 次 fence 全部完成**，随后按 `wd.cmd` 的计划重启，**没有 bugcheck**。

但要说清楚它**还不是 GPU 渲染**：这一回合没有用户态驱动（UMD），dxgkrnl 只能走 miniport 的 **CPU 拷贝 present** 路径 —— GPU 侧 blt 被驱动自己拒了 4 次（`0xC00000BB`），每一帧由 CPU 把 1080×2400×4 的画面拷进面板 framebuffer（`wddm16_scanout_copy` 记到 **bo=0x10E0 / pitch=4320 / width=1080 / height=2400**，共 6 次全帧拷贝）。所以这一回合证明的是「**KMD + 显示通路成立**」，不是「Adreno 在渲染桌面」。

### 93.2 真机日志：ZAP / PIL 这一段（r132 缺的就是这些）

| 阶段 | 值 | 含义 |
|---|---|---|
| `zap_native_open_status` | 1 | `\SystemRoot\System32\drivers\qcpil.sys` 打开成功 |
| `zap_native_file_size_api` | **442592** | 与 BSP `qcpil.sys` 字节数一致 |
| `zap_original_provider_hash_verified` | **442592** | provider SHA 自检通过（`0890962a…`） |
| `zap_measured_firmware_hash_verified` | **19** | `a660_zap.elf` 14264 字节，SHA 与重绑后的常量一致 |
| `zap_current_authorization_file_verified` | **40** | `approval.bin` = `"Q2QZAPOK" + sha256(zap)` 校验通过 |
| `zap_native_load_auth_attempted_pas` | **13** | `PilGfxSuc`，PasId 13 |
| `zap_native_load_auth_completed` | **8** | IOCTL `0x9c41241c` 返回成功 |
| `zap_native_auth_reset_completed` | 0 | 授权会话复位成功 |
| `zap_post_auth_hfi_roundtrip_result` | **9** | ZAP 之后 HFI 仍能往返 |
| `zap_post_auth_cb0_active` / `zap_post_auth_gpu_keepalive` | 1 / 1 | CB0 活着、GPU 保活 |
| `gpucc_cx_gdsc_after_zap_auth_reset_raw` | 0xF8220000 | CX 域仍在电（bit31=1） |

### 93.3 真机日志：WDDM 启动与显示

| 阶段 | 值 |
|---|---|
| `pnp_owned_gmu_hfi_query_complete` | **0** |
| `wddm_start_device_result` | **0** |
| `wddm_started_uptime_ms` | 27846（Windows 启动后 27.8 s 才轮到显示设备启动） |
| `wddm16_acquire_post_width_height` | 1080×2400 |
| `wddm16_acquire_post_pitch_format` | pitch 4320 |
| `wddm56_dsi_probe_first_pass_blocks` / `text_bytes` | 255 / 37994（面板 DSI 初始化序列被读出来解析） |
| `wddm57_dsi_cmd_file_written` | 2856 字节 DSI 命令 |
| `wddm65_cover_probe_first_pass_blocks` / `text_bytes` | 31 / 16369（副屏/后盖屏） |
| `wddm16_display_start_result` | 0x1_00000001（**sources=1, children=1**，显示子设备起来了） |
| `wddm75_dcvs_started` | 5 |

调用计数（logger 在 31.3 s 时汇总）：

| 计数 | 值 |
|---|---|
| `wddm_count_query_adapter_info` | 25 |
| `wddm_count_create_device` / `create_context` | 3 / 2 |
| `wddm_count_create_allocation` / `standard_allocation` | 2 / 4 |
| `wddm_count_open_allocation` / `describe_allocation` | 2 / 3 |
| `wddm_count_submit_command` | **58** |
| `wddm_count_present` | **58** |
| `wddm_count_dpc` | **129** |
| `wddm_count_fence_completed` | **58** |
| `wddm_fence_submitted_completed` | 0x3A_0000003A（**提交 58 / 完成 58**） |

### 93.4 真机日志：present 走的是哪条路

```
wddm26_present_nonflip             ×20     非 flip present（DWM 的常规路径）
wddm26_present_nonflip_dma         ×20
wddm41_gpu_blt_shape_refused_...   ×4  0xC00000BB  GPU blt 对这批格式/形状不支持 → 拒绝
wddm10_blt_done                    ×40  成功（CPU 拷贝完成）
wddm16_scanout_copy                ×6   bo=0x10E0 pitch=4320 1080×2400 全帧拷进面板缓冲
wddm69_scan_vig0_addr_stride       0xEA60_00000000_10E0  VIG0 扫描点写入（stride 0xEA60）
wddm69_scan_preconditions_failed   ×1  0xC00000BB  直扫（direct scanout）前置条件不满足 → 退回拷贝
```

也就是说：**面板上显示的画面是 CPU 拷进 framebuffer 的**，GPipe 侧真正画图的那一步还没发生。

### 93.5 代码推断（不是日志）

- `q2q_umd_gate_file()`（`q2q_wddm_render_core.inc`）只查 `\??\C:\topaz\umd.enable` 这个开关文件，日志里 `wddm19_umd_gate_file = 0xC000003A` 是"文件不存在"，**不影响加载**；dxgkrnl 真正需要的 UMD 是 INF 里注册的 `UserModeDriverName`（`q2qa660umd*.dll`），这个文件现在系统里没有，所以 DWM 只能用 miniport 的 CPU 路径。
- `wddm58_query_interface_other` 24 次 `0xC00000BB`、`wddm_ddi_query_adapter_info` 21 次 `0xC00000BB` 都是 dxgkrnl 在探"这个 adapter 支持不支持某功能"，返回不支持是预期行为，不是故障。
- `wddm79_cover_brightness_level_value_sent = 0xC0000001`、`wddm125_fold_ldo8_before_after = 0xC0000185` 是副屏/折叠屏（Fold3 专属硬件）相关，odin 上没有对应器件，属预期失败。

### 93.6 为什么只有 6 秒的 GPU 活着

`wddm_started_uptime_ms = 27846`，最后一帧日志在 31.3 s，而 `wd.cmd` 的 `shutdown /r /t 45` 在 34 s 左右生效 —— **观察窗口只有 ~6 秒**。这不是崩，是我们自己安排的关机时间太早（r129–r133 的 lab 脚本都是 15 s + 15 s 两段）。

**r134 = 唯一变量：把 lab 脚本拉长到 120 s（`out/labr134.txt`，6×20 s），`RebootAtSec=200`，其余与 r133 完全相同**，用来回答两个问题：
1. GPU 在 100 s 尺度上是否稳（有没有 0x133/0xDEAD/掉电）；
2. present 计数是否持续增长到几千（真的在持续刷新，而不是启动时抖一下）。

### 93.7 现在离"GPU 加速"还差什么（一句话）

**只差用户态驱动（Mesa freedreno UMD / turnip Vulkan ICD）**。项目里 `gpu/mesa` 只有源码 + 补丁（`q2q-mesa.patch`，针对 upstream `62f1e49a`），README 明确写了"built driver package is not published yet"。没有这三个 ARM64X DLL，就没有 D3D10/11 UMD、没有 Vulkan ICD，也就没有任务管理器里的 GPU 0。下一步就是在能出 Windows ARM64 二进制的环境里把这套 Mesa 编出来（clang-cl + Windows SDK + ARM64EC），编完按 `q2qa660gpu.inf` 装进去 —— 那时才谈得上 Vulkan。

## §94 r134/r135：把观察窗从 6 秒拉到 113 秒 —— GPU 一直在，present 一路涨到 88/88 后自己空闲（2026-12-13 15:20）

### 94.1 结论

r133 只有 6 秒不是因为不稳，是因为 `wd.cmd` 自己写的 `shutdown /r /t 45`。把这条改成 300 s（r135）之后：

| 回合 | 观察窗 | present | fence | DPC | 结局 |
|---|---|---|---|---|---|
| r133 | 27.8 → 31 s | 58 | **58 / 58** | 129 | 34 s 按计划重启 |
| r134 | 28.5 → 41.6 s | **193** | **193 / 193** | 439 | 41.6 s 后 `wd.cmd` 的 45 s 关机生效（非崩溃） |
| r135 | 27.8 → 113.1 s | **88** | **88 / 88** | 739 | 125 s lab `bye`，干净自返回，无 bugcheck |

**r135 是真机日志里最长的一次连续在线**：Windows 启动 27.8 s 显示设备起来，之后一直活到 113 s 日志结束、125 s 主动重启，中间没有一次 fault / 掉电 / 0x133。

### 94.2 r135 的完整曲线（真机日志，logger 每约 2~10 s 汇总一次）

```
uptime 29.0 s   present   9   fence   9/9    dpc  30
uptime 31.3 s   present  32   fence  32/32   dpc  82
uptime 34.8 s   present  32   fence  32/32   dpc 198   control_interrupt 242
uptime 42.1 s   present  36   fence  36/36   dpc 267   control_interrupt 372
uptime 50.8 s   present  46   fence  45/46   dpc 366   control_interrupt 546
uptime 61.3 s   present  64   fence  64/64   dpc 499   control_interrupt 774
uptime 71.9 s   present  84   fence  84/84   dpc 723   control_interrupt 1018
uptime 82.1 s   present  88   fence  88/88   dpc 737   control_interrupt 1038
uptime 92.5 s   present  88   dpc 739   ← 桌面静止，DWM 不再提交
uptime 113.1 s  present  88   dpc 739
```

两个要点：
1. **present 全部 fence 回来**（88/88；中间那一次 45/46 是 logger 在 fence 回来之前抓的快照，下一拍就补齐了），说明提交 → GMU/CP → 中断 → DPC 完成这条链是通的、可重复的。
2. **桌面静止后 present 归零**（82 s 之后不再增长），GPU 侧没有任何超时/告警。这不是"卡死"，是 DWM 没东西要画 —— 反过来说明每次 present 都是由真实桌面内容触发的。

`wddm_count_query_adapter_info` 从 7 一路涨到 1143，是 Windows 侧（DWM/telemetry/DCVS）在按 ~100 ms 周期查询 adapter，全部正常返回。

### 94.3 显示侧（真机日志）

```
wddm16_acquire_post_width_height        1080 × 2400
wddm16_acquire_post_pitch_format        pitch 4320（= 1080 × 4）
wddm56_dsi_probe_first_pass_blocks      255 块 / 37994 字节  面板 DSI 初始化序列解析成功
wddm57_dsi_cmd_file_written             2856 字节 DSI 命令
wddm65_cover_probe_first_pass_blocks    31 块 / 16369 字节（副屏/后盖屏，Fold3 专属）
wddm16_display_start_result             0x1_00000001  sources=1, children=1
wddm16_scanout_copy                     6 次全帧拷贝 bo=0x10E0 pitch=4320 1080×2400
```

### 94.4 仍然不是 GPU 渲染（必须说清楚）

- `wddm19_umd_gate_file = 0xC000003A`：`C:\topaz\umd.enable` 不存在（这只是项目自己的开关文件，不影响加载）。
- 显示类键 `UserModeDriverName` 仍然是 **Surface Duo 2 的 `qcdx11arm64xum8350.dll`**（我从 r133 的 SYSTEM hive 里读出来的），而我们的 INF 声明的是 `q2qa660umd.dll` —— 这个 DLL 从来没被编译出来过。
- 所以 present 走的是 `wddm26_present_nonflip` → `wddm41_gpu_blt_shape_refused_...`（`0xC00000BB`，GPU blt 拒绝）→ `wddm10_blt_done`（CPU 拷贝）→ `wddm16_scanout_copy`（CPU 把 1080×2400 全帧拷进面板缓冲）。

一句话：**面板上的画面是 CPU 拷进去的，Adreno 没有参与画图。**

### 94.5 顺带修掉的坑（工具，不是驱动）

`out/wd.cmd` 第 27 行 `shutdown /r /t 45 /f` 是所有"回合只活 30~45 秒"的真正原因（r129 起一直误判成"崩溃窗口"）。已改成 `/t 300`，lab 时序由 `out/labrNNN.txt` 控制。

### 94.6 下一步（r136）

编了一个 3 KB 的 ARM64 `q2qa660umd.dll` 桩（`umd_stub/umd_stub.c`，导出 `OpenAdapter10_2` / `PresentMetadata`，`DllMain` 里往 `C:\Users\Public\q2qumd.txt` 追加一行"谁加载了我"，然后返回 `E_FAIL` 让桌面继续走 CPU 路径）。r136 同时做三件事，只为回答一个问题 —— **dxgkrnl 到底会不会按我们指定的名字去加载 UMD**：

1. 桩放进 `C:\Windows\System32\q2qa660umd.dll`；
2. `C:\topaz\umd.enable` 建出来（让项目的 gate 打开）；
3. 显示类键 `UserModeDriverName` 改成 `"" | C:\Windows\System32\q2qa660umd.dll ×3`（与 Duo2 同形状，已离线验证写入正确）。

如果 `q2qumd.txt` 出现，说明用户态通路是我们能控制的 —— Mesa 编出来直接放进去就行；如果没出现，说明还得改 INF/DriverStore 安装方式，那是另一条路。

## §95 r136–r138：UMD 加载路径实验（结论：这条路先放下，Vulkan 不需要它）+ Mesa 交叉编译开跑（2026-12-13 15:30）

### 95.1 目的

在编 Mesa 之前，先用一个 3 KB 的 ARM64 DLL 桩回答一个问题：**dxgkrnl 会不会按显示类键 `UserModeDriverName` 去加载我们指定的 DLL？** 如果会，Mesa 编出来直接塞进 System32 就能用；如果不会，安装方式得另想。

做法（`out/rr.sh` 新增 `UMDSTUB=1`）：桩放 `C:\Windows\System32\q2qa660umd.dll`；建 `C:\topaz\umd.enable`（项目自己的 gate 文件）；把类键 `UserModeDriverName` 写成 `"" | C:\Windows\System32\q2qa660umd.dll ×3`（与 Surface Duo 2 同形状，离线验证过写入正确）；桩的 `DllMain` 往 `C:\Users\Public\q2qumd.txt` 和 `C:\Windows\Temp\q2qumd.txt` 追加"谁加载了我"，`OpenAdapter10_2` 返回 `E_FAIL`（不改桌面行为）。

### 95.2 真机结果（三次）

| 回合 | StartDevice | 显示子设备 | present | 结局 |
|---|---|---|---|---|
| r136 | 0（27.965 s） | 0x1_00000001 | **0** | **28.733 s 适配器被停、驱动卸载**（`wddm_stop_uptime_ms` / `dxgk_ddi_unload`） |
| r137 | 没走到 | — | 0 | 在 `cp_exec_ib_dword` 中途 **SoC 硬复位**（第二次 bring-up 崩） |
| r138 | 0（28.544 s） | 0x1_00000001 | **0** | **29.298 s 适配器被停、驱动卸载**，lab `bye` 正常返回 |

三次都**没有**出现标记文件（`C:\Users\Public` 和 `C:\Windows\Temp` 都没有）。

期间修掉了桩自己的两个真 bug（都是我的笔误/疏漏）：
1. `CreateFileW` 不接受 NT 风格 `\??\C:\...` 路径（那是 `NtCreateFile` 的语法）→ 改成 `C:\Users\Public\q2qumd.txt`；
2. 链接出来的 DLL **有 `DYNAMIC_BASE` 却没有 `.reloc` 段**，这种镜像在随机基址下根本映射不了（加载器直接拒绝）→ 加一个导出的数据指针强制产生重定位，`.reloc` 出现（DIR64 @0x3000）。

### 95.3 怎么解读（代码推断，不是日志）

- r135（无 UMDSTUB）适配器一直活到 113 s；r136/r138（有 UMDSTUB）**StartDevice 成功 750 ms 后就被停掉**，present 一次都没有。这个"启动后立刻被停"的形状，最合理的解释是 dxgkrnl 在适配器初始化阶段拒绝了我们指定的 UMD，然后让 PnP 重启设备。
- r137 的硬复位是"第二次 StartDevice"造成的：我们的冷启动路径会重新写 GPUCC / 释放 CM3 / 跑 CP 预检，而 GPU 这时已经在电、GMU 已经在跑 —— 在"热"GPU 上重放"冷"上电序列，SoC 直接复位。这与 r130 的现象同类。
- 标记文件一直不出现，说明**要么 dxgkrnl 没按这个键加载**，要么加载它的进程/时机与我们设想不同。不管哪种，继续在 D3D UMD 这条线上试代价是每回合一到两次硬复位。

### 95.4 决定：先不做 D3D UMD，直接做 Vulkan ICD

关键事实：**Vulkan 的 ICD 不经过 dxgkrnl 的 UMD 加载器**。ICD 是 Vulkan loader 按 JSON 清单 `LoadLibrary` 起来的普通用户态 DLL，它通过 `DxgkDdiEscape`（`DeviceIoControl`）跟我们的 KMD 说话。所以：

- 不需要 `UserModeDriverName`、不需要 dxgkrnl 认可、不需要适配器重启；
- 编出 `q2qa660vk.dll`（turnip）→ 注册 `VulkanDriverName` / `HKLM\SOFTWARE\Khronos\Vulkan\Drivers` → 跑 `vulkaninfo`，这才是"GPU 加速真的成立"的判据。

`UMDSTUB` 保持默认 0，不再跑桩回合。

### 95.5 Mesa 交叉编译：环境已就绪（可复现）

目标：upstream Mesa `62f1e49a`（24.3.0-devel）+ `q2q-mesa.patch`，**只编 turnip（ARM64）**。

已完成：
| 项 | 位置/状态 |
|---|---|
| Mesa 源码（浅取该 commit） | `/tmp/mesa`，`62f1e49 (grafted)`，308 MB |
| `q2q-mesa.patch` | **apply 成功**，73 个文件变更（含 `src/freedreno/drm/wddm/*`、`tu_knl_wddm.cc`） |
| Windows SDK/CRT（aarch64） | `/tmp/winsdk-arm64`，858 MB，`sdk/lib/um/aarch64` 467 个 `.lib`（`WS2_32.Lib`/`Gdi32.Lib`/`d3d10.lib`/`dxgi.lib` 都在） |
| 交叉文件 | `mesa-build/cross-arm64-mac.ini`（clang-cl + lld-link + llvm-lib + llvm-rc，`--target=aarch64-pc-windows-msvc`，`/libpath` 与 `LIB` 双保险） |
| 编译器包装 | `mesa-build/bin/clang-cl`（Python 包装：把 `/Users/...` 这类绝对路径改写成相对路径，否则 clang-cl 会把路径当成 `/U` 选项） |
| Python 依赖 | `mesa-build/venv`（mako 1.3.12 / pyyaml / packaging） |

踩掉的坑（写下来免得重来）：
1. `lld-link` 直接驱动时**必须显式** `/subsystem:console`，否则 `subsystem must be defined`；
2. clang-cl 在无 MSVC 安装的机器上不会自动加 CRT 默认库 → 交叉文件里显式加 `libcmt.lib libvcruntime.lib libucrt.lib`；
3. 编译器文件名必须是 `clang-cl`（用包装脚本放在 PATH 最前），否则 meson 用 GCC 语法探测链接器，报 `Unable to detect linker`；
4. `xwin` 默认只拉 `x86_64`，aarch64 要显式 `--arch aarch64`（第一次 splat 白拉了一次）；
5. 可选依赖 `libarchive/libxml2/expat` 只是 freedreno 解码工具用的，wrap 已挪走，避免 meson 去交叉编译 libarchive 拖死配置。

配置命令（原样可复跑）：
```bash
cd mesa-build
PATH="$PWD/bin:$PWD/venv/bin:/opt/homebrew/opt/llvm/bin:/opt/homebrew/opt/bison/bin:$PATH" \
LIB="/tmp/winsdk-arm64/crt/lib/aarch64:/tmp/winsdk-arm64/sdk/lib/um/aarch64:/tmp/winsdk-arm64/sdk/lib/ucrt/aarch64" \
meson setup build-vk /tmp/mesa --cross-file cross-arm64-mac.ini --buildtype=release -Ddebug=true \
  -Dplatforms=windows -Db_vscrt=mt -Dzlib:default_library=static -Dllvm=disabled -Dzstd=disabled \
  -Dshader-cache=disabled -Dgles1=disabled -Dgles2=disabled -Dbuild-tests=false \
  -Dgallium-drivers=freedreno -Dvulkan-drivers=freedreno -Dgallium-d3d10umd=false \
  -Dshared-glapi=enabled -Dopengl=false
```

下一步就是 `ninja -C build-vk src/freedreno/vulkan/vulkan_freedreno.dll`，用 `llvm-objdump -p` 验 `coff-arm64` + `vk_icdNegotiateLoaderICDInterfaceVersion` / `vk_icdGetInstanceProcAddr` 导出，再决定怎么给 Windows 侧提供 `vulkan-1.dll`（ARM64）。

---

## 96. turnip 的 Vulkan ICD 编出来了（ARM64），并且第一次装上真机

### 96.1 结论先说

- **`vulkan_freedreno.dll` 交叉编译成功**：`coff-arm64`，8,135,168 B，md5 `8f1f6b2a…`。导出只有三个，正是 Khronos 规定的 ICD 入口：
  - `vk_icdNegotiateLoaderICDInterfaceVersion`（@0xb1014）
  - `vk_icdGetInstanceProcAddr`（@0x44014）
  - `vk_icdGetPhysicalDeviceProcAddr`（@0xb103c）
- 导入只有 `GDI32.dll`（`D3DKMTEnumAdapters2 / QueryAdapterInfo / CloseAdapter / CreateDevice / Escape` + 几个 GDI blit）、`KERNEL32.dll`、`USER32.dll`、`api-ms-win-core-synch-l1-2-0.dll`（`WaitOnAddress/WakeByAddress`）。没有 dxgi/dwmapi 静态依赖。
- **不需要任何 dxgkrnl UMD 机制**：`tu_knl_wddm.cc` 自己在 `D3DKMTEnumAdapters2` 里挑适配器，判据是 `KMTQAITYPE_UMDRIVERPRIVATE` 的 `answer[0] == TOPAZGPU_ESC_MAGIC` —— 正是我们 KMD 已经实现的东西。所以 ICD 与 `UserModeDriverName`、dxgkrnl 的 UMD 加载器、适配器重启**全部无关**。
- 探针 `q2qvkprobe.exe`（ARM64、无 CRT、7,168 B、md5 `f6f89d0f…`，只导入 KERNEL32）也编好了：`LoadLibrary("vulkan-1.dll")` → `vkCreateInstance` → `vkEnumeratePhysicalDevices` → `vkGetPhysicalDeviceProperties`，**每走一步都落盘一次** `C:\woa-diag\vkprobe.txt`，这样即使后面崩了也留得下证据。

### 96.2 编译上真正卡住的两处（都不是 Mesa 的错）

1. `src/freedreno/common/freedreno_rd_output.h` **无条件** `#include <zlib.h>`，而 `-Dzlib=disabled` 时 meson 的 zlib wrap 会去编 `win32/zlib1.rc`，那个 `.rc` 需要 `winver.h`（我们的 SDK include 集合里没有 SDK 的 `winres` 根），于是先报 `'winver.h' file not found`。
   - 解法：**不用 meson 的 zlib**。直接用 subproject 里自带的 `zlib-1.3.1` 源码（`zconf.h`/`zlib.h` 都是随源码发布的，不用生成）手工编 15 个 `.c` 成 `mesa-build/zlib-obj/zlib.lib`（142 KB），再用 `-imsvc /tmp/mesa/subprojects/zlib-1.3.1` 把头文件塞进所有编译单元。
2. **meson 会缓存 cross file**：`meson setup --reconfigure` 不会重新读 cross file 里的 `c_link_args`，所以往 cross file 里加 `zlib.lib` 完全无效。而且 meson 是**直接调用 `lld-link`**（cross file 里 `c_ld = 'lld-link'`，用 PATH 里的裸名字），根本不经过我们的 `clang-cl` 包装。
   - 解法：在 `mesa-build/bin/lld-link` 放一个包装脚本（PATH 最前），凡是出现 `/OUT:` 或 `/DLL` 就在命令行尾部追加 `/libpath:…/zlib-obj zlib.lib`。这样不用重配、不用重编 600 个目标。

### 96.3 装到 Windows 侧的方式（宿主侧不需要改 SOFTWARE hive）

ICD 要能被标准 `vulkan-1.dll` 找到。设备上 `C:\Windows\System32\vulkan-1.dll` **本来就有**（2,403,288 B，2025-06-07，`coff-arm64x`，是 Khronos loader），所以只缺"告诉 loader 用哪个 ICD"。

`HKLM\SOFTWARE\Khronos\Vulkan\Drivers` 在 **SOFTWARE hive** 里，而我们每轮只推 SYSTEM hive（SYSTEM 只有 15 MB，SOFTWARE 上百 MB，推一次太贵）。所以改用 **系统级环境变量**：

```
HKLM\SYSTEM\ControlSet001\Control\Session Manager\Environment
  VK_DRIVER_FILES  = C:\Windows\System32\q2qa660vk_arm64.json
  VK_ICD_FILENAMES = (同上，老名字，双保险)
  VK_LOADER_DEBUG  = error,warn,driver
  TOPAZ_ESCLOG     = 1
```

离线写 SYSTEM hive 的这条路**已在真机拉回来的 hive 上验证过**（`tools/hiveset set-sz` 写入 → `tools/hiveget.py` 读回，`[1] C:\Windows\System32\q2qa660vk_arm64.json`）。注意 `rr.sh` 里的路径是 `"$cs\\\\Control\\\\…"`（脚本里 4 个反斜杠 → 实际 2 个），hiveset 会把它规范化，实测能正确落到 `ControlSet001\Control\Session Manager\Environment`。

清单 `q2qa660vk_arm64.json`：
```json
{"file_format_version":"1.0.0","ICD":{"library_path":".\\q2qa660vk_arm64.dll","api_version":"1.1.0","library_arch":"64","is_portability_driver":false}}
```

### 96.4 r139：第一次真机回合，被我自己漏掉的参数毁掉（笔误）

真机日志：
- 回合在 **86 s** 就回到 recovery（lab 表本来排到 180 s）。
- `lab.out` 只到 `s-enter 0x00007530`（=30000 ms 的 sleep 中途就断了）。
- `journal/entry.jsonl` **只有一行**：`{"stage":"dxgk_ddi_unload","ntstatus":0,"value":0,"gpu_work_possible":true}`。
- `wd.log` 只有 106 B（一行 `=== rep start`），`minidump` 空。

原因不是崩：我这次**忘了传 `REBOOTAT`**，它默认 60 s（`rr.sh:75 ${REBOOTAT:-60}`）。也就是说 —— 驱动自己在 uptime 60 s 时干净重启了机器，恰好落在 GPU 起来（~28 s）之后、探针（~95 s）之前，于是什么都没采到。r135 能跑到 113 s 就是因为当时传了 `REBOOTAT=400`。

- 这不是回归，也不是新问题；`Parameters` 里除 `RebootAtSec` 外与 r135 逐项一致（`Diag=1 / Stage=0 / ImgLoadAt=0 / Quiet=0`）。
- 同时确认 journal 只留 1 行这个现象**只出现在"驱动主动重启"的情况**：驱动在 unload 时才落盘，进程/机器被它自己重启时前面的行还在缓存里。以后看到"journal 只有一行 unload"，先怀疑`RebootAtSec`。

### 96.5 r140：同样的配置 + `REBOOTAT=400`（进行中）

lab 180 s，探针在 boot 后 ~95 s 跑（`wd.cmd` 里 `ping -n 96` 等 GPU 起来再执行，不必抢服务启动时间）。判据：
- 有 `vkCreateInstance result=0x0` 且 `vkEnumeratePhysicalDevices count>=1` → ICD 被 loader 装载并认到了 Adreno 适配器；
- `deviceName` 出现 `Adreno (TM) 660` / turnip 字样 → 才算**真的 GPU 路径成立**；
- 只有 `count=0` → ICD 装载成功但 `D3DKMTEnumAdapters2` 里没有我们的 magic，要看 KMD 的 `UMDRIVERPRIVATE` 应答。

---

## 97. r139–r143：先把我自己的三个坑填掉，再谈 ICD

### 97.1 结论

1. **turnip ICD 编出来了，也装进真机了**，但**到 r143 为止还没有一次真正跑到 `vkCreateInstance`**。所以：**不能说 GPU 加速成立**。
2. 中间三回合（r139/r140/r143）的"GPU 没起来 / 提前崩"里，有两次是**我漏参数**，不是驱动退化。
3. 现在暴露出一个**新的、真实的**问题：GPU 起来之后，桌面路径上会出现 `DPC_WATCHDOG_VIOLATION (0x133)`，而且**间歇**（r135 活 113 s、r141 活 120 s、r142 死在 44 s、r143 死在 30 s），与探针无关（崩溃时探针进程还没起来，dump 里搜不到 `vkprobe/vulkan` 字样）。

### 97.2 回合账本（全部真机）

| 回合 | 配置 | 真机结果 |
|---|---|---|
| r139 | VK=1，但**漏 `REBOOTAT`**（默认 60 s）、`STARTO=0` | 驱动在 uptime 60 s 自己干净重启；journal 只有 1 行 77 B |
| r140 | 同上 + `REBOOTAT=400`，仍 `STARTO=0` | lab 表跑到 153 s 被自己的 `bye` 打死；**GPU 依然没起来**（journal 77 B） |
| r141 | `STARTO=3`（demand start） | **GPU 正常起来**：journal 2 672 行，presents/fences 持续；lab `bye` 在 120 s 干净返回 |
| r142 | + 探针加 `FILE_FLAG_WRITE_THROUGH` | GPU 起来（28.6 s），**43.8 s 时 `0x133` DPC watchdog 崩**，探针 A 还没到点；`vkprobe.txt` 仍无 |
| r143 | 探针 A 提前到 ~29 s，`0x133` | **~30 s 就崩**（journal 只到 29.8 s），`wd.log` 都没落盘；dump 仍是 `0x133 (1, 0x1e00, 0xfffff802586073a8, 0)` |

### 97.3 我的三个坑（都是笔误/漏参数，逐条记下来）

1. **漏 `REBOOTAT`**：`rr.sh` 默认 60 s（`RebootAtSec="${REBOOTAT:-60}"`）。驱动会在 60 s 主动重启，看起来像"回合提前结束"。r133–r138 能跑长是因为当时传了 `REBOOTAT=400`。
2. **`STARTO` 传 0 而不是 3**：`rr.sh` 的第 5 个参数。`STARTO=3` 时脚本会删掉服务的 `Group/Tag`（demand start，`dxgkrnl` 已经起来后由 PnP 拉起驱动）；传 0 会写成 boot-start + `Group=Video Init` + `Tag=900`，**设备反而不启动**。真机证据：r139/r140 的 `Services\Q2qA660Pnp` 是 `Start=0/Group=Video Init/Tag=900`，而 r133–r138 全是 `Start=3/Group=''/Tag=''`；对应 journal 77 B vs 250 KB。
3. **`rr.sh` 第 78 行有个字面 `\r` 笔误**（`>/dev/null\r`），导致 `SkipHwId` 这条从未写成功，每回合都报 `/dev/null\r: Operation not permitted`。已修（全文件现在只有 LF，`bash -n` 通过）。

### 97.4 证据为什么会"凭空消失"（这一条以后每次都要记住）

lab 的 `bye` 实现是 `KeBugCheckEx(0xDEAD0003)`，`0x133` 也是 bugcheck。**bugcheck 不会 flush NTFS 写缓存**，所以：
- `wd.log` 里 `>>` 追加的行、`lab.out` 的后半段、`vkprobe.txt`（早期版本）全部丢失，只剩"文件创建时的那一页"。
- 这也解释了 r141：lab 明明走到 `bye`（120 s），`lab.out` 却停在第 2 个 `s-enter`。

修法：探针写文件改成 `FILE_FLAG_WRITE_THROUGH (0x80000000)` + `FlushFileBuffers`，并在每次状态推进后都落盘一次（`LoadLibrary` / 取导出 / `vkCreateInstance` / 枚举设备 / 每个设备属性之后各 flush 一次），这样即使后面崩了也留得下最后一步。

### 97.5 `0x133` 是什么、以及为什么它不是探针

```
0x133 DPC_WATCHDOG_VIOLATION
P1 = 1        -> 单个 DPC 运行超时
P2 = 0x1e00   -> 超时阈值（tick）
P3 = 0xfffff802586073a8 -> 超时那支 DPC 例程的地址
```
- dump 里搜 `vkprobe` / `vulkan` / `q2qa660vk` / `vulkan-1` **全部为 0**，崩溃时探针进程还没起来。
- r143 连 `wd.log` 都没写出来（`OdinReport` 服务本身也不稳），所以"探针提前到 29 s"根本没机会执行。
- 因此这是**桌面 present 路径**上的问题：我们的 KMD 在 `wddm16_scanout_copy`（整帧 1080×2400 CPU 拷贝）等路径上偶尔超过 watchdog 阈值。r135 88 次 present / 113 s 没事，r142 34 次 / 44 s 就崩 —— 和桌面忙不忙强相关。

> 这一条是后面必须解决的**稳定性**问题，但它不是 Vulkan 的前置条件：ICD 只需要"设备已启动 + 一次短窗口"。

### 97.6 r144 的做法：把探针塞进"启动项"，跑完立刻重启

既然服务路径不可靠、崩溃时间点又飘（30–44 s），就同时上两条腿：

1. `wd.cmd`（`OdinReport` 服务）里第一个探针提前到 **~13 s**（早于 GPU 启动）：能拿到 `LoadLibrary(vulkan-1.dll)` / 导出地址 / `vkCreateInstance` 的结果，即使那时适配器还没起来（`count=0` 也是有价值的结论）。
2. 用户 **Startup 文件夹**里放一个一次性 `zzvk.cmd`（第一行 `del "%~f0"` 自删，等 12 s → 跑探针 → `shutdown /r /t 2 /f` 立刻重启），在 shell 起来、显示 miniport 已启动之后跑真正的路径，然后把机器立刻带走，**不给 watchdog 留时间**。
3. 探针第二次运行会自动写 `vkprobe2.txt`（检测到 `vkprobe.txt` 已存在就换名），两个文件都 write-through，harvest 两个都拉。

## §98 r144–r147：整机冻结的真凶锁定到探针，且"chkdsk"是我的误判（2026-12-14 00:15）

### 98.1 结论

1. **r144–r147 这四轮全部以"整机冻结"收场，不是崩溃、不是 chkdsk、不是 `0x133`。** 判据：`lab.out` 每一轮都停在开机后第一次 `s 30000` 的 `s-enter 0x7530` 之后（没有 `s-done`），lab 的 `bye` 从来没机会执行 → 机器在 **boot 后 3–33 s** 内就完全不响应了；两轮都是超时 `NO RETURN`，靠手动长按电源才回到 recovery。
2. **冻结时刻每次都压在探针执行点上**（r142 44 s、r143 30 s、r146 服务一起来、r147 门闸之后）。用户态进程挂掉不会让整机不响应，所以这是**内核侧死锁**（mutex/自旋锁被永久持有，或 DPC/ISR 里死循环）。
3. **`扫描并修复驱动器 (C:)` 是我判错**（笔误级错误）：那是冻结瞬间的画面，不是 chkdsk 在工作。r147 已经用 `BootExecute = autocheck autochk /k:C *` 跳过 C: 的自动检查，结果一模一样 → **彻底排除 autochk**。
4. **仍不能说 GPU 加速成立**：Vulkan ICD 一次都没跑到 `vkCreateInstance` 成功。

### 98.2 回合账本（全部真机）

| 回合 | 新增变量 | 真机结果 |
|---|---|---|
| r144 | 探针 A 提前到 ~13 s + 用户 Startup 一次性任务 | lab 跑到 94 s（`0xDEAD0003 B`）；`wd.log` 停在 `vkprobe A start`；**无任何 vkprobe 文件**；桌面弹出 `RuntimeBroker.exe` 读 `0x10` 崩溃框 |
| r145 | 探针延到 46 s 后 clean shutdown | lab 表完整跑到 `bye`（uptime 95 s）；`wd.log` 只有 44 B 的 `=== rep start`（连 `--- probe` 都没写）→ **探针时刻正好等于 lab 的 bye**，探针根本没执行 |
| r146 | `UMDCLEAR=1` + 补齐 patch 的 ICD + 探针在服务启动时立刻跑 | **整机冻结**，lab 停在第一个 `s-enter`；journal 只剩 4 行（`driver_entry_pnp_gpu_bo_active` / `dxgk_initialize` / `pnp_exact_gpu_hardware_id` / `pnp_owned_context_created`）；无 `wd.log`、无探针文件；240 s `NO RETURN` |
| r147 | 再加 `BootExecute` 跳过 C: 的 autochk | 与 r146 完全一致（lab 停在第一个 `s-enter`、`NO RETURN`）；recovery 里没有 `ntfsfix`，`-d` 清脏位没执行成功 |

### 98.3 照片里那个 `RuntimeBroker.exe` 崩溃的根因（真机 hive 证据）

把 recovery 里的 `SYSTEM` 只读挂载读出来，显示适配器类键 `…\Class\{4d36e968…}\0000` 里是 **Surface Duo 2 的驱动实例**：

```
DriverDesc      = Surface Duo 2 Adreno(TM) 660 GPU
InfPath         = oem42.inf
UserModeDriverName   -> DriverStore\surfaceduo2_dx.inf_arm64_0e3a23bb9db59a5a\qcdx11arm64xum8350.dll
UserModeDriverNameWow-> qcdx11x86um8350.dll
InstalledDisplayDrivers = qcdx11arm64xum8350|qcdx11arm64xum8350|qcdx12arm64xum8350
Service         = Q2qA660Pnp        <- 只有服务名被我们改过，UMD 名字一直没动
```

`qcdx11arm64xum8350.dll` 是高通给 Duo 2 的 ARM64X UMD，它按 Qualcomm 的私有 WDDM 契约向 KMD 要数据，我们的 miniport 从不填那些结构 → 它读到 `0x0000000000000010` 就崩，正好是照片里的地址。**代码推断**：这个外来 UMD 每轮都在被 dxgkrnl 加载，也是 present 路径不稳定的嫌疑之一。r146 起 `UMDCLEAR=1` 把这些值从类键删掉。

### 98.4 参考项目里我之前漏掉的东西（都是实打实的差异）

1. **仓库里没有任何预编译 DLL**（`find -iname '*.dll'` = 0），`guides/English/gpu-en.md` 第一句就是 *"The built driver package is not published yet"* —— 用户态三件套必须自己编。所以"直接用项目里的驱动"只能做到 KMD 那一半（我们已经在跑），用户态得照 `gpu/mesa/README.md` 编。
2. **4 个 patch 我只打了 1 个**。补齐了 `q2q-turnip-kmd-limits.patch`（>512 command buffer / >4096 buffer 的 submit 拆成多个）和 `q2q-turnip-a660-buffer-count.patch`（A660 buffer descriptor 上限 2^27，超出要 clamp 而不是回绕）。重编后 ICD = `207b23526713be218599376c999011e2`，8,136,704 B。
3. **它的 INF 给了一套完整注册表契约**（我们从来没用过）：
   ```
   UserModeDriverName     = q2qa660umd.dll          (ARM64X forwarder)
   UserModeDriverNameWow  = q2qa660umd_x86.dll
   VulkanDriverName       = %11%\q2qa660vk.json      <- 适配器级 Vulkan 注册
   VulkanDriverNameWow    = %10%\SysWOW64\q2qa660vk_x86.json
   OpenGLDriverName       = q2qa660gl.dll
   TOPAZ_SYNCMAP=5 / TOPAZ_UPDFLUSH=2 (Session Manager\Environment)
   C:\topaz\umd.enable    <- 门闸文件（真机上已存在，0 字节）
   ```
   它的 `gpu/mesa/README.md` 还有运行时默认值 `TOPAZ_NOMARKER=1`（每次 GPU submit 前不打 scheduler marker）、`TOPAZ_RENAME=1`、`TOPAZ_RTVALID=1`。**`NOMARKER=1` 很关键**：KMD 的 marker 路径（`q2q_mk_submit_done`）在 escape 内部完成，属于"自己等自己"的高危路径。

### 98.5 r148 的做法：把探针拆成 4 个阶段，靠"哪个文件活下来"定位冻结点

冻结会连 NTFS 写缓存一起带走，所以只靠一个报告文件无法定位。改成：

- 探针接一个命令行数字（0–3），**每个阶段写自己的文件** `C:\woa-diag\vkprobe_s<N>.txt`（另有 `Users\Public`、`Windows\temp` 两个回退目录），`FILE_FLAG_WRITE_THROUGH` + `FlushFileBuffers`，每推进一行就落盘；还额外打印 `uptime_ms`（`GetTickCount64`），这样能知道探针到底在开机后第几毫秒跑的。
  - stage 0：`LoadLibraryA(vulkan-1.dll)` + 取导出 + 实例扩展数
  - stage 1：+ `vkCreateInstance`（loader → ICD → `D3DKMTEnumAdapters2`）
  - stage 2：+ `vkEnumeratePhysicalDevices`
  - stage 3：+ 逐设备 `vkGetPhysicalDeviceProperties` + `vkDestroyInstance`
- `wd.cmd` **用 4 个独立进程**依次跑 0/1/2/3，中间隔 5 s，每步前先 `echo --- stageN`；带 90 s 看门狗 `shutdown`，正常结束则 clean shutdown（clean 才会 flush）。
- 判读规则：**最后存在的 `vkprobe_s<N>.txt` + 缺失的 `s<N+1>`** 就是冻结点。
  - 如果 s0 就没了 → 冻结在 loader / ICD 的 `DllMain` / 适配器枚举之前，与 KMD escape 无关；
  - 如果 s1 在、s2 没了 → 冻结在 `vkCreateInstance`（`D3DKMTEnumAdapters2` + `QueryAdapterInfo(UMDRIVERPRIVATE)`）；
  - 如果 s2 在、s3 没了 → 冻结在 `GEM_NEW`/`GEM_INFO`（第一次真正动显存）。

> 若确认冻结发生在 KMD escape 内部，下一步就是给 `q2q_wddm_msm_umd.inc` 里那几处 `KeWaitForSingleObject(&Q2qEngineLock, …, FALSE, NULL)` 换成带超时的等待（现在是无界），并把 `TOPAZ_NOMARKER=1` 写进 `Session Manager\Environment` 再试。

## §99 r148–r155：我之前的"整机冻结"判断是错的 —— 证据链本身坏了（2026-12-14 00:50）

### 99.1 结论（先说最重要的）

1. **系统没有"冻结"。** r153（我们的 KMD 绑定、`VK=1`、用户会话里还挂了启动项）lab 表**完整跑完 151 s 并干净 `bye` 返回**。r154 跑到 155 s 才由 lab 自己的超时 bugcheck 返回。所以 §98 里"r146–r151 每次都在 15–35 s 整机冻结"的判断，是**我误读了缓存丢失**（见 99.2）。
2. **r146/r147 是真的挂了**：`UMDCLEAR=1`（把 `UserModeDriverName` 从显示类键删空）两次都 `NO RETURN`；r148–r155 把 `UMDCLEAR` 关掉后**每次都正常返回**。→ 删除 UMD 名字这条路不能用，这是真机结论。
3. **真正卡住我们的是"用户态进程起不来"，不是 Vulkan。** r148–r155 八轮里，`q2qvkprobe.exe` **一个字节都没落盘过**（3 个目录 × 6 个文件名 × 8 轮，全空）。r150 的对照证明：服务本身能跑，**第一个**子进程 `hostname.exe` 返回 `rc=0`，但同一个 `cmd` 里**第二个**子进程（`ping`）永远不返回、之后的命令再也没执行。
4. **所以仍然不能说 GPU 加速成立** —— turnip ICD 还从没执行到 `vkCreateInstance`。

### 99.2 缓存丢失规则（对 §97.4 的修正，以后必须按这个来）

`bye` = `KeBugCheckEx`，缓存不 flush。实测：同一份 `lab.out`，丢掉的尾部长度完全随机 —— r145 一字节没丢（连 `=== reboot now` 那行都在），r152 丢 ~40 s，r151 丢 ~130 s，r155 丢 ~76 s。**结论：任何"文件停在第几行"都不能单独当作冻结证据**，只有下面两条是硬证据：

- 回合是否在超时内自己返回（`waitboot.sh` 的 `returned after Ns` / `NO RETURN`）；
- KMD 的 `entry.jsonl`（r141 曾完整落盘 235,837 B / 2 672 行）。

⚠️ 但 `entry.jsonl` 也不总可信：r154（活了 155 s）和 r155 里它只有 **96 B**，r141 却有 235 KB。这个差异我还没解释，是下一阶段要解决的第一件事（见 99.5）。

### 99.3 回合账本（全部真机）

| 回合 | 变量 | 结果 |
|---|---|---|
| r148 | `UMDCLEAR` 关、staged 探针、服务门闸 | 返回；`wd.log` 到 `--- stage0`；无探针文件 |
| r149 | + `hostname` tick + 四个阶段 | 返回；`wd.log` 到 `--- wait20`；**无 tick0** |
| r150 | **完全无 Vulkan**，只跑 `hostname`/`whoami` | 返回；`tick0 rc 0` 成功，`tick1` 从未执行 |
| r151 | 无服务、无探针，lab 每 5 s 心跳 | 返回；`lab.out` 到 14 s + 1 行 |
| r152 | **我们的 KMD 不绑定 + 工厂 QCDX 关** | 返回；`lab.out` 到 85 s |
| r153 | `VK=1` + **用户会话启动项**跑探针 | 返回；`lab.out` **完整 151 s**；但启动项**没被执行**（`zzvk.cmd` 仍在，`u_tick0.txt` 不存在）→ 这批 RAM-boot 会话里没有 shell/登录 |
| r154 | 单进程 stage9（内部 Sleep 20 s 再走 0–3） | 返回（155 s）；`wd.log` 只有 `=== rep start`；无 `vkprobe_s9.txt` |
| r155 | 纯 exe 自检 stage4（只建文件+写+flush） | 返回；**服务根本没跑**（连 `wd.log` 都没有） |

### 99.4 我的三个误判（都记下来，别再犯）

1. **把缓存丢失当成冻结**（r146–r151）：最典型的是 r151，`lab.out` 停在 14 s，我据此断言"内核心跳 15 s 就死"。r152/r153 证明同样的 truncation 在完全健康的回合也会出现。
2. **把"扫描并修复 C:"当成 chkdsk**：那是 DWM 停止刷新后的静态画面。r147 用 `BootExecute=autocheck autochk /k:C *` 跳过 autochk 后结果一模一样。
3. **以为"探针跑了但里面卡住"**：其实探针**从未创建过任何文件**。stage4 自检就是为这条设计的（只建文件，不碰 Vulkan）。

### 99.5 下一阶段（按顺序，每条都要一次真机验证）

1. **先解决"我们的 exe 能不能跑"**：r155 连服务都没启动，需要先把服务可靠性钉住（`sc queryex` 写进 `wd.log` 的第一行；`go.txt` 是否存在也写进去）。然后 stage4 自检必须产出 `vkprobe_s4.txt`。
2. **换成不依赖服务的启动方式**：`HKLM\...\Run`、`RunOnce`、计划任务（`Schedule\TaskCache` 手写），或者在 KMD 里用 `PsCreateSystemThread` + `ZwCreateUserProcess` 直接起进程（参考 `q2qload` 已有实现）。
3. **解释 `entry.jsonl` 96 B vs 235 KB**：这是唯一可靠的通道，必须先让它稳定。查 `q2q_wddm_portpaths_w16port.inc` 里 journal 的打开方式（是否 `FILE_NO_INTERMEDIATE_BUFFERING`）、以及 `Journal` 句柄在哪个阶段创建。
4. **`0x133`（r142/r143）**：present 路径的 DPC 超时，独立问题，等 Vulkan 通了再处理。
5. **RuntimeBroker 崩溃**：不要删 `UserModeDriverName`（会挂死），改成指向我们自己的 UMD（`q2qa660umd.dll`，需要先编出 D3D10 UMD）。

## §100 r156–r159：探针第一次真正跑起来（以及我那个"收割门闸"把 8 轮证据全丢了）（2026-12-14 01:0x）

### 100.1 结论

1. **`q2qvkprobe.exe` 在我们的机器上确实能跑**（r156，真机）。它把 `LoadLibraryA("vulkan-1.dll")`、三个入口、4 个 instance 扩展都拿到了，`vkCreateInstance` 才返回 `VK_ERROR_INCOMPATIBLE_DRIVER`——因为那一轮 `VK=0`，**根本没告诉 loader 我们的 ICD 在哪**。这是我们第一次拿到"loader 在工作、只缺 ICD"的硬证据。
2. **r148–r155 那 8 轮的"我们的 exe 什么都写不出来"是我的 bug，不是真机现象**：`rr.sh` 的 `vkprobe_*` 收割循环被错写在 `if [ "${VK:-0}" = 1 ]` 里面，而这些轮次全是 `VK=0`。文件在机器上，我从来没去拿。见 100.2。
3. **r157/r158 两轮（`VK=1` + 服务直接跑 stage 9）一个字节都没落盘**，包括我新加的无条件 `vk_alive.txt`。所以问题不是 Vulkan，而是**进程根本没起来**（或起来就死）。r159 改为用 `cmd.exe /c wd.cmd` 当外壳，先用 cmd 内建命令写面包屑（不产生子进程），再放**一个**子进程 = 探针。见 100.5。
4. **仍然不能说 GPU 加速成立。** 到现在为止：KMD 绑定 + 桌面 + present 都真机验证过；Vulkan loader 可加载、可枚举扩展；**turnip ICD 一次都没被 loader 接受过**，`vkCreateInstance` 从未成功，dxgkrnl/D3D 完全没有。

### 100.2 我的笔误：收割门闸把 8 轮证据全丢了

`out/rr.sh` 里拉取 `vkprobe*.txt` 的循环写成了：

```bash
if [ "${VK:-0}" = 1 ]; then
  for vk in vkprobe.txt vkprobe2.txt ... ; do adb pull ... ; done
fi
```

而 r148–r155 全部是 `VK=0`（那时 `VK=1` 只用来推 ICD）。结果：探针文件在 `C:\woa-diag\` 里躺着，我每轮只看到"没文件"，于是连续 8 轮得出**完全错误**的结论："我们的 exe 在用户态跑不起来"。这是本阶段最贵的一个错误，代价约 8 轮 × 4 分钟 + 一晚的判断偏差。

修法（已生效）：改成 `if true; then`，并且在 r157 把 `vkprobe_s0..s3 / s4 / s9 / vk_alive.txt` 全部纳入，同时增加"推送后立刻回读设备 md5/大小"的打印（r158 起，日志里能看到 `local=893af96d… dev=893af96d… size=11264`）。

### 100.3 r156 的真机日志（原文，`C:\woa-diag\vkprobe_s4.txt`，435 B）

```
q2qvkprobe staged build 2026-12-13 stage=4
uptime_ms=17515
LoadLibraryA(vulkan-1.dll) = 0x7ff8d26d0000
vkCreateInstance           = 0x7ff8d2714b10
vkEnumeratePhysicalDevices = 0x7ff8d27176f0
vkGetPhysicalDeviceProperties = 0x7ff8d2718ff0
vkEnumerateInstanceExtensionProperties result=0 count=4
before vkCreateInstance
vkCreateInstance result=0xfffffff7
FAILED: vkCreateInstance
```

读法：

- `0x7ff8d26d0000` 这类地址说明 `vulkan-1.dll` 真的被映射进进程了（这是系统自带的 ARM64X loader）；
- `result=0 count=4` 说明 loader 自己至少能报出 4 个 instance 扩展（`VK_KHR_surface`、`VK_KHR_win32_surface` 一类），即 loader 本身健康；
- `0xfffffff7` = `(VkResult)-9` = `VK_ERROR_INCOMPATIBLE_DRIVER`：**loader 没有任何可用的 ICD**。r156 是 `VK=0`，`VK_DRIVER_FILES`/`VK_ICD_FILENAMES` 都没写，符合预期。

⚠️ 一个必须自己打的问号：r156 时 `rm -f vkprobe*.txt` 那行也在 `VK=1` 门闸里，所以 r156 开跑前**没有清空**这些文件，而 r156 的收割（当时还有门闸 bug）也没拉它。于是"这个 s4 是不是更早的轮次留下的旧文件"必须排除。排除依据：文件里的构建串是 `build 2026-12-13 stage=4`，而 **stage 4 是 r155 才加进源码的**（源码注释 `/* r155: stage 4 = pure self-test */`），r155 本身因为 `go.txt` 门闸没跑起来（连 `wd.log` 都没有），r155 与 r156 之间没有别的回合。所以它只能是 r156 写的。r157 起门闸改到 `VK=1` 之外，文件被清掉，之后两轮为空也不能再拿它说事。

### 100.4 r157/r158：两轮空手，而且这次连"活着的标记"都没有

| 回合 | 变量 | 结果（真机） |
|---|---|---|
| r157 | `VK=1`，`REPORT=2`，`ImagePath = C:\woa-diag\q2qvkprobe.exe 9` | 返回；`vkprobe_s9.txt` 无；`wd.log` 无（这一轮本来就不该有，见下）；`journal` 目录空 |
| r158 | 同上 + 探针换成带无条件 `vk_alive.txt` 标记的新构建（11,264 B，md5 `893af96d…`，**设备 md5 已核对一致**） | 返回 57 s；`vk_alive.txt` 无；`vkprobe_s9.txt` 无；`journal` 目录空 |

两个容易误读的点，先钉住：

1. **这两轮"没有 `wd.log`"是设计使然，不是故障**：`REPORTCMD` 指到了 exe 本身，`ImagePath` 里没有 `cmd.exe`，所以 `wd.cmd` 永远不会被执行，`wd.log` 自然不存在。别把它当证据。
2. **`journal` 目录 64 B = 空目录**（不是"journal 只有 96 字节"——那个 96 是目录 inode 大小，我前面已经错过一次）。r157/r158 的 KMD 一行都没落盘。但 r156 同一套 KMD、同一个 `Parameters\JournalFolder`（两轮 SYSTEM hive 里都是 `\SystemRoot\System32\LogFiles\Q2qGpu`）却落了 1 867 行 / 248 KB。**同配置不同结果**，目前只能归到 §99.2 的缓存丢失（整文件未 flush），这条要继续查，但不能当成"KMD 没绑上"的证据。

于是只剩一个干净的问题：**为什么 `vk_alive.txt` 没出现？** 它写在 `main` 的第一条语句之前的分支里（源码行 238，`CreateFileW(C:\woa-diag\vk_alive.txt, CREATE_ALWAYS)`），只要进程进了 `main` 就必然尝试落盘。它没出现 ⇒ 进程没进 `main`。

两种可能（代码推断，未验证）：

- **SCM 根本没启动这个服务**（ImagePath 指向 exe、带参数、`Type=16`、`Start=2`；r156 能跑说明这套形式本身可行，但那轮设备上躺的是 08:46 的旧构建，10 752 B）；
- **新构建（11 264 B，加了 `GetCommandLineA`/`GetTickCount64` 导入）在装载阶段就死了**。导入表我看过，只有 10 个 KERNEL32 符号，`AddressOfEntryPoint=0x1000`、`Subsystem=CUI`、`SizeOfImage=0x8000`，形式上没问题——但"形式没问题"和"能跑"是两件事。

### 100.5 r159 的设计：用 cmd 的内建命令当面包屑，只留一个子进程

r150 已经证明：`cmd.exe` 能跑**一个**子进程，第二个永远不返回。所以这轮把 `wd.cmd` 改成：

```bat
@echo off
echo === rep start %DATE% %TIME% > C:\woa-diag\wd.log
ver >> C:\woa-diag\wd.log
echo cwd=%CD% >> C:\woa-diag\wd.log
set VK >> C:\woa-diag\wd.log
set TOPAZ >> C:\woa-diag\wd.log
dir C:\woa-diag >> C:\woa-diag\wd.log
echo --- launching probe stage 9 >> C:\woa-diag\wd.log
C:\woa-diag\q2qvkprobe.exe 9
echo --- probe rc %ERRORLEVEL% %TIME% >> C:\woa-diag\wd.log
exit /b 0
```

要点：

- `ver` / `set` / `dir` / `echo` **全是 cmd 内建**，不产生子进程，所以不会踩 r150 的坑；
- `set VK` 直接把 `VK_DRIVER_FILES / VK_ICD_FILENAMES / VK_LOADER_DEBUG` 打出来——这解决了一个长期悬案：**环境变量到底有没有传到用户态进程**。以前只是"我在 hive 里写了"，现在是"进程里读到了"；
- `dir C:\woa-diag` 会顺手告诉我们 exe 在不在、大小多少、以及 `vk_alive.txt` 在这一刻存在与否；
- 唯一的子进程是 stage 9 的探针（内部 `Sleep 20000` 后走 0→3），lab 表这轮拉到 ~75 s 再 `bye`，给它 20 s 静默 + 40 s 干活。

这样一轮能同时回答四件事：cmd 起没起 / 环境变量到没到 / 探针 exe 有没有被执行 / ICD 被接受后停在哪一步。

## §101 真凶抓到了：不是 GPU，是 C: 的 NTFS 被我自己弄坏了（2026-12-14 01:15）

### 101.1 结论（先看这段）

1. **今晚 r157–r166 十轮全部在开机 8–14 秒整机死**，与配置**完全无关**：KMD 绑定/不绑定、`Start=3`/`Start=4`、报告服务开/关、`VK=1`/`VK=0`、卷干净/脏 —— 卡死点一模一样。没有 minidump、没有 BSOD，约 45 秒后手机自己回到 recovery（硬件/固件看门狗干的）。
2. **真凶是 C: 的 NTFS 结构损坏。** Windows 自己的 `System.evtx` 在死前最后几条事件是：`Ntfs 55`（"The file system structure on the disk is corrupt and unusable. Please run the chkdsk utility."，level=2 错误）×3、`Ntfs 130`（卷结构已修复，level=3）×4、`SCM 7026`（有 boot-start 驱动加载失败），**之后一条事件都没有** —— Windows 在 12–14 秒进入 NTFS 自愈路径，然后整机就没了。
3. **这个损坏是我自己造的**，两条都记在这里：
   - `rr.sh` 每轮把 `BootExecute` 写成 `autocheck autochk /k:C *`，也就是**跳过 C: 唯一的修复机会**（我当初这么写是为了躲开 "Scanning and repairing drive"，而那个画面后来被证明是冻结的 DWM，不是 chkdsk）；
   - 每轮挂载时遇到脏卷就调 `fsck.ntfs -d`，它的实际动作是 **`Emptying the journal ($LogFile)`** —— 把 Windows 还没落盘的元数据更新直接丢掉。二十多轮下来，卷的元数据就真的烂了。
4. 所以 §100 里"探针跑不起来"的结论需要修正：探针跑不起来**不是**因为服务或 SCM，而是**机器在探针有机会运行之前（SCM 约 17 秒才启动服务，而机器 8–14 秒就死）就已经死了**。

### 101.2 证据链（全部真机）

**(a) ntfs-3g 拒绝读写挂载**

```
The disk contains an unclean file system (0, 0).
Metadata kept in Windows cache, refused to mount.
Falling back to read-only mount because the NTFS partition is in an unsafe state.
Please resume and shutdown Windows fully (no hibernation or fast restarting.)
```

**(b) Windows 事件日志的最后 12 条**（`C:\Windows\System32\winevt\Logs\System.evtx`，用 `python-evtx` 直接读；机器 RTC 是错的，只能看相对顺序）

| 时间 | 事件 | 级别 | 含义 |
|---|---|---|---|
| 02:04:10.558 | SCM 7026 | 4 | 有 boot-start / system-start 驱动加载失败 |
| 02:04:10.644 | WLAN-AutoConfig 4000 | 4 | 无线上电/连接 |
| 02:04:11.912 | Winlogon 7001 | 4 | 登录通知 |
| 02:04:12.024 | **Ntfs 130** | **3** | 卷结构"已修复"（自愈动作） |
| 02:04:12.500 / .590 | **Ntfs 55** | **2** | **文件系统结构损坏，需要 chkdsk** |
| 02:04:12.679 / .682 | **Ntfs 130** | **3** | 又一次自愈 |
| 02:04:13.283 | **Ntfs 130** | **3** | 又一次自愈 |
| 02:04:13.940 | **Ntfs 55** | **2** | 又报损坏 |
| 02:04:14.855 | WlanLogger 1500 | 4 | **最后一条** |

**(c) 手动 `fsck.ntfs -d` 的输出**（这就是每轮 rr.sh 在后台干的事）

```
Mounting volume... The disk contains an unclean file system (0, 0).
Metadata kept in Windows cache, refused to mount.  FAILED
Attempting to correct errors...
Processing $MFT and $MFTMirr... OK
Setting required flags on partition... OK
Going to empty the journal ($LogFile)... OK      <-- 关键：直接丢掉未落盘的元数据
NTFS partition /dev/block/by-name/wim was processed successfully.
```

**(d) 一个必须记住的时间戳坑**：`adb push` **保留 Mac 源文件的 mtime**，所以 `C:\woa-diag\` 里那些 `2026-12-13 09:0x` 是**我的 Mac 时间**，不是设备时间；而 Windows 自己写的文件（`pagefile.sys`、`System.evtx`、`lab.out`）显示 `2024-04-02 07:0x` —— 因为机器的 RTC 是错的（Linux 侧显示 `Wed Dec 2 20:46 GMT 2026`）。**所以不能用 `ls -l` 判断 Windows 侧事件的先后。**

### 101.3 回合账本 r157–r167（全部真机）

| 回合 | 配置 | 结果 |
|---|---|---|
| r157 | `VK=1`, 服务 `ImagePath=q2qvkprobe.exe 9` | 死；无 s9、无 journal |
| r158 | 同上 + 探针加 `vk_alive.txt` 无条件标记 | 死；连 `vk_alive.txt` 都没有 → 进程**没进 main** |
| r159 | `cmd /c wd.cmd` + cmd 内建面包屑 | 死；无 `wd.log` |
| r160 | 同上 + `CrashDumpEnabled=3` | 死；**Minidump 空**（不是 bugcheck），lab 停在 `s-enter 0x4E20` |
| r161 | 探针改 stage 3（不睡 20 秒）+ lab 2 秒心跳 | **死点锁定：4/6/8/10 秒干净，10 秒后 2 秒内死** |
| r162 | 唯一变量 `REPORT=0`（不挂服务） | **同样 8–10 秒死** → 服务无关 |
| r163 | 唯一变量 `STARTO=4`（KMD 完全不启动） | **同样死** → KMD start 路径无关 |
| r164 | 最小配置 `BIND=0 VK=0 REPORT=0` | **同样死** → 与我们的配置全部无关 |
| r165 | 清完卷（`fsck.ntfs -d`）+ VK=1 + stage 3 | **同样 10–12 秒死** → 不只是脏位问题 |
| r166 | 无 lab、无服务、只留 KMD（`REBOOTAT=90` 看门狗） | 45 秒回 recovery（90 秒看门狗没机会触发）→ lab 也无关 |
| r167 | `BootExecute=autocheck autochk /p \??\C:` 修复启动 | 见下方（修卷） |

### 101.4 我要改的三个笔误

1. **"没有 `wd.log` 说明服务没跑"** —— r157/r158 的 `REPORTCMD` 直接指向 exe，`wd.cmd` 根本不会被执行，所以没有 `wd.log` 是**设计使然**，不是证据。
2. **把 `returned after 57s` 当成"正常返回"** —— 那是"8–14 秒死 + 固件复位后 45 秒回到 recovery"。判据必须是 lab 心跳 / 事件日志，**回合总时长不是判据**。
3. **§100.2 说"收割门闸害了 8 轮"** —— 这条要打折：那 8 轮里探针**也未必真的跑过**（很可能同样死在 10 秒）。r156 的 `vkprobe_s4.txt`（uptime 17 515 ms）仍然是**唯一确凿**的一次"我们的 exe 在真机上跑起来了"的证据，因为它比 10 秒晚、比死点早。

### 101.5 修复路径（按顺序）

1. **r167**：`BootExecute = autocheck autochk /p \??\C:` —— 强制 autochk 在启动早期（smss 阶段，约 2–3 秒，**早于 10 秒死点**）对 C: 做一次真正的 chkdsk 修复。这是唯一能赶在死点前跑的修复通道。
2. 如果 autochk 也挂：退一步用 `fsutil dirty set C:`（但服务 17 秒才起，可能赶不上死点）——或者从 Linux 侧直接改 `$Volume` 的 dirty 标志。
3. **修好之后必须改掉两个习惯**：
   - 不再用 `fsck.ntfs -d` 清日志（它会丢元数据），只允许它清脏位；
   - 每轮结束让 lab 走 `bye`（ordered shutdown，NTFS 干净），不要再靠硬复位 + 看门狗；
   - `BootExecute` 恢复成默认 `autocheck autochk *`，别再 `/k:C`。
4. 卷干净、机器能活过 20 秒之后，再回到 §100 的计划：服务直跑 `q2qvkprobe.exe 3`，读 `vk_alive.txt` + `vkprobe_s3.txt` 的最后一行，确认 turnip ICD 是否被 loader 接受。

## §102 真凶是两个 bugcheck，不再是"谜之挂死"：从 `pagefile.sys` 里把蓝屏码挖出来（2026-12-14 01:40）

### 102.1 结论（先说结果）

1. **8–10 秒的不是"挂死"，是内核 bugcheck。** r171 只改 `AutoReboot=0`（`CrashDumpEnabled=0`），机器在 90 秒内**完全没有复位**；而 r169/r170 同样的配置把 `AutoReboot=1` 打开，就是"约 12 秒复位、46 秒回到 recovery"。只有 bugcheck + AutoReboot 能解释这个差别。
2. **抓到码的通道找到了（这是本节最有价值的产出）**：`C:\pagefile.sys` 的第 0 页在崩溃瞬间会被写入一个 `DUMP_HEADER64`（`'PAGE'`/`'DU64'`，BugCheckCode 在 0x38，参数在 0x40..0x58）。它**不依赖下一次 Windows 启动**去做打包转换 —— 而我们的"下一次启动"永远是 Linux recovery，所以 `C:\Windows\Minidump` 永远是空的。从现在起每轮都能从 Linux 侧 `dd` 出来读码。
3. **第一个真凶：`0xC0000218 STATUS_CANNOT_LOAD_REGISTRY_FILE`**（r169/r170/r172，ARM64 `0xAA64`、8 核、param1 指向描述"是哪个 hive"的 UNICODE_STRING）。Windows 在开机 8–10 秒加载注册表 hive 时自己蓝屏。
4. **修 hive 有效**：r172 先修 `DEFAULT`+`SECURITY`（无效，码不变）；r173 再修 **`DRIVERS`**+**`BBI`** → **蓝屏码变成 `0x0000014E`**，说明"注册表这关过了"。
5. **第二个真凶：`0x0000014E SOC_CRITICAL_DEVICE_REMOVED`**（param1 `0x4014`、param2 `0x58A0`，两轮完全一致 = 确定性同一个设备）。r174 用 `CFG=1` 把 GPU 显示 devnode 整个禁用 → **还是 `0x14E`**，所以不是显示设备。
6. **r175（`LBOFF=4`，完全不加载 odinlab）→ 码又变回 `0xC0000218`**。所以两条病**并存**：只要有人（lab 驱动每 2 秒写 `lab.out`）在 4–8 秒对 C: 做 I/O，就先触发 `0x14E`；没有 I/O 时才轮到 hive 加载失败。

### 102.2 真机日志（证据表）

`pagefile.sys` 第 0 页解出来的头（每轮都用 `python3 tools/dumpcode.py <前 16 KB>`）：

| 轮次 | 配置差异 | bugcheck | param1 | param2 |
|---|---|---|---|---|
| r169 | `CFG=1`（显示 devnode 禁用） | `0xC0000218` | `0xFFFFD408B21B5890` | 0 |
| r170 | + `DedicatedDumpFile` | （容器 0 字节，minidump 模式不写专用容器） | — | — |
| r172 | `DEFAULT`/`SECURITY` 修干净 | `0xC0000218` | `0xFFFF808CB6875990` | 0 |
| r173 | + `DRIVERS`/`BBI` 修干净 | **`0x0000014E`** | `0x4014` | `0x58A0` |
| r174 | r173 + `CFG=1` | `0x0000014E` | `0x4014` | `0x58A0` |
| r175 | r173 + `LBOFF=4`（无 lab） | **`0xC0000218`** | `0xFFFF80857D710650` | 0 |

`C:\Windows\System32\config\` 各 hive 的 base block 审计（`Sequence1/Sequence2` + 校验和 XOR 前 0x1FC 字节）：

| hive | 修复前 | 状态 | 处理 |
|---|---|---|---|
| `DEFAULT` | `0x1f6/0x1f5` | 脏 | r172 用 hivex 整体重写（`0x1f7/0x1f7`） |
| `SECURITY` | `0x225/0x224` | 脏 | 同上（`0x226/0x226`） |
| `DRIVERS` | `0xd6/0xd5` | 脏 | r173 只改序列号 + 重算校验和（正文不动） |
| `BBI` | `0x19/0x18` | 脏 | 同上 |
| `SYSTEM`/`SOFTWARE`/`SAM`/`ELAM`/`COMPONENTS` | 一致 | 干净 | 未动 |

`C:\Users\*\NTUSER.DAT`：`Default`、`MIX4` 干净；`TEMP.DESKTOP-IA947QK`（含 `.004/.005`）目录里**根本没有 NTUSER.DAT**（`TEMP.DESKTOP-IA947QK/NTUSER.DAT` 是 0 字节，md5 `d41d8cd9…` = 空文件）；`TEMP`/`woa`/`MIX4.brok`/`MIX4.old` 是脏的（但那几个 profile 现在没人用）。

`SOFTWARE\…\ProfileList`：`S-…-1000` → `C:\Users\MIX4`，`State=0`（r168 的修法生效了）；但 `S-…-1001` → `C:\Users\TEMP.DESKTOP-IA947QK.005`、`State=0x4b24`（临时 profile 标志）—— **第二个账号的 profile 还指着空目录**。

### 102.3 工具与 rr.sh 的改动（都已 `bash -n` 过）

- `tools/hiveseq.py`（新）：把 `Sequence2 := Sequence1` 并重算 base block 校验和，**hive 正文一个字节都不动**。这是脏 hive 的最小修复，等价于"掉电丢了最后几条事务"。比 hivex 整体重写安全得多。
- `tools/hivecommit.py`（新）：libhivex 打开+提交，整块重写（用于 `DEFAULT`/`SECURITY` 这种小 hive）。
- `out/rr.sh` 新开关：
  - `PAGEZERO=1`（默认）：boot 前把 `pagefile.sys` 前 4 KB 清零，保证读到的头属于**本轮**；
  - 收割里 `--- pagefile dump header` 自动解码头（**有 bug：此时 ro 挂载常常还没就绪，拉到 0 字节，要手工 `dd`**，见 102.4）；
  - `DEDUMP=1` + `DEDUMPPATH` / `DUMPSIZE`：`DedicatedDumpFile` + `IgnorePagefileSize`（结论：minidump 模式不往专用容器写，0 字节）；
  - `AUTOREBOOT=0`：把蓝屏停在屏上（用来确认"是不是 bugcheck"）；
  - `BOOTLOG=1`：写 `BootLog=1`（**无效**，见 102.4）。

### 102.4 我的笔误

1. **`ntbtlog.txt` 是陈旧的**：r172 和 r174 拉下来的文件 md5 完全相同（`cfe63789…`），说明 `BootLog=1` 并没有让它每次重写。所以"boot 日志最后一行是 `volmgr.sys`，说明死在 boot 驱动阶段"这个推断**不成立**，作废。
2. **"没有 Minidump 就不是 bugcheck"** —— 完全错。minidump 是**下一次 Windows 启动**时从 pagefile 打包出来的；我们的下一次启动是 Linux recovery，所以永远不会有 minidump。这条错误推断让我在 §98–§101 里绕了很久。
3. 收割里 `adb pull` 的 `pagefile_head.bin` 反复是 0 字节：收割段的 `mount.ntfs -o ro` 与 `dd` 之间没有等待/校验，失败就被 `2>/dev/null` 吞掉。手工执行同样的 `dd` 就正常。

### 102.5 现在的状态与下一步

- 卷上：hive 已全部干净；`DRIVERS`/`BBI`/`DEFAULT`/`SECURITY` 的陈旧 `.LOG1/2`、`TxR` 已删。
- 机器：只要有人对 C: 做 I/O（lab 每 2 秒写一次），4–8 秒必 `0x14E`；不做 I/O 则 8–10 秒 `0xC0000218`。
- 这两个病都指向同一个更底的怀疑：**C: 这块 NTFS 卷本身已经坏了**（读 hive 失败 → `0xC0000218`；写 `lab.out` 让存储栈倒掉 → `0x14E` 关键设备被移除）。下一步就是让 **`autocheck autochk /p \??\C:`** 在 smss 阶段（早于 8 秒死点）跑一次真正的 chkdsk，这是唯一能在死点之前动手的修复通道。

## §103 r180–r181：把「hive 坏了」这条路彻底排除 —— 坏的是卷的 $MFT，不是注册表文件（2026-12-14 02:0x）

### 103.1 结论（先说结果）

1. **所有注册表 hive 文件都是完好的。** 把 C: 上能找到的每一个 hive 全部拉到 Mac，用 libhivex 整棵树走了一遍（`tools/hivewalk.py`），没有一个走不通：

   | hive | 键数 | 值数 | base block |
   |---|---|---|---|
   | `config\SYSTEM` | 258 750 | 416 026 | `0xa95/0xa95` clean ckOK |
   | `config\SOFTWARE` | — | — | `0x7f2/0x7f2` clean ckOK |
   | `config\SAM` | 87 | 107 | `0x130/0x130` clean ckOK |
   | `config\SECURITY` | 109 | 118 | `0x226/0x226` clean ckOK |
   | `config\DEFAULT` | 800 | 2 609 | `0x1f7/0x1f7` clean ckOK |
   | `config\DRIVERS` | 5 068 | 7 787 | `0xd6/0xd6` clean ckOK |
   | `config\BBI` | 165 | 1 120 | `0x19/0x19` clean ckOK |
   | `config\ELAM` | 2 | 1 | `0x3/0x3` clean ckOK |
   | `config\COMPONENTS` | 74 052 | 201 407 | `0x8a/0x8a` clean ckOK |
   | `config\systemprofile\NTUSER.DAT` | 800 | 2 609 | clean ckOK |
   | `ServiceProfiles\LocalService\NTUSER.DAT` | 614 | 936 | `0x19a/0x19a` clean ckOK |
   | `ServiceProfiles\NetworkService\NTUSER.DAT` | 617 | 972 | `0x1d3/0x1d3` clean ckOK |
   | `Users\MIX4\NTUSER.DAT` | 559 | 931 | clean ckOK |
   | `Users\woa\NTUSER.DAT` | 2 673 | 4 014 | clean ckOK |
   | ESP `\EFI\Microsoft\Boot\BCD` | 131 | 101 | `0x241/0x241` clean ckOK |

2. **卷的 `$MFT` 有真损坏（这一节的新证据，比 §102 硬）。** `C:\Users\TEMP.DESKTOP-IA947QK.004` 下一批文件在 Linux 侧直接 **I/O error**，`rm -rf` 连删三遍都删不掉（记录还在）。`fsck.ntfs -d` 只能清脏位/清日志，**没有修 MFT 记录的能力**。根目录里 `found.000`~`found.004` 五个目录就是 Windows 自己 chkdsk 的战利品（`found.003/00000000-TEMP.DESKTOP-IA947QK.002`、`found.002/dir0005.chk/.../UsrClass.dat` 等）—— 说明**chkdsk 已经在这块卷上删过文件了**，`config\systemprofile\NTUSER.DAT` 最早缺失（§102）极可能就是被它扔进 `found.*` 的。
3. **r181 把「目录索引坏了」这条也排除了。** 做法：`config` 里每个 hive 都 `cp → rm → mv`（强制 NTFS 重新插入目录项），`SYSTEM` 直接删掉让 rr.sh 新建（`adb push` 是原地截断，索引项不变，之前 12 轮等于没换钥匙）。结果 **还是 `0xC0000218`**，param1 `0xFFFF968C7A1BE9D0`，param2/3/4 = 0。
4. **内核转储这条路也封了**：r180 用 `CrashDumpEnabled=2` + `DedicatedDumpFile` + `IgnorePagefileSize=1`，`dedump.sys` **0 字节**，而且 pagefile 里的 `DUMP_HEADER64` 也没了（未忽略 pagefile 时才写）。所以拿不到「到底是哪个 hive」，只能靠排除法。

### 103.2 顺手修掉的两个真问题（不修也开不了机）

1. **`ProfileList` 指向不存在的目录**：`S-1-5-21-…-1000`（MIX4 账号）→ `C:\Users\TEMP.DESKTOP-IA947QK.003`（**这个目录不存在**），真 profile `C:\Users\MIX4` 被降级成 `.bak`（`State=0x8100`）。`S-1-5-21-…-1001` → `…\.005`（临时 profile，`State=0x4b24`），真 profile `C:\Users\woa` 也被降级。
   已改：`…-1000 → C:\Users\MIX4`、`…-1001 → C:\Users\woa`，`State=0`，两个 `.bak` 删掉（`/tmp/SOFTWARE.r180.hive`）。
   这正是「**absent**」型 hive 加载失败的形状，和 `0xC0000218` 的文档描述一字不差（"It is corrupt, absent, or not writable"），值得记下来 —— 但它不是本轮的真凶（改完仍蓝屏，因为那两轮没有登录发生）。
2. **`SOC_CRITICAL_DEVICE_REMOVED` 与 hive 失败并存**（§102）：只要在 4–8 秒对 C: 有写 I/O 就先 `0x14E`，所以本轮起 lab 一律 `LBOFF=4`（不写盘）来单独观察 hive 这一路。

### 103.3 新工具

- `tools/hiveaudit.py`：只看 base block（sig/seq/校验和/root cell），可以从 64 KB 的部分读取里判。
- `tools/hiveroot.py`：打印 hive 根键名（结论：libhivex 对**所有** hive 都报 `ROOT`，所以「根键名不对」这条假设不成立）。
- `tools/dumpva.py`：从 `DUMP_HEADER64` 的 `CR3` 出发走页表，把任意内核 VA 解成字节/UNICODE_STRING（本轮的转储没落地，暂时用不上，留着）。
- `out/audit_hives.sh`、`out/backup_cpio.sh`：一次审计全部 hive / 整盘备份。

### 103.4 笔误

1. **`adb shell` 会吃掉 while 循环的 stdin**：批量 `dd` 各 hive 的脚本只跑了第一个文件，因为 `adb shell` 把 heredoc 剩下的行读走了。加 `< /dev/null` 才对。
2. **toybox `tar` 在这块卷上会崩**：`tar -cf /dev/null Windows` → `SIGABRT`（rc=134），`Windows/System32`、`WinSxS`、`DriverStore`、`ProgramData` 全部 `SIGSEGV`（rc=139）；而 `Windows/appcompat`、`woa-diag` 正常。所以**备份不能用 tar**，改用 `find | cpio -o | gzip`（cpio 正常）。
3. `mount.ntfs -o acl` 这个 build 不支持（`'acl' is an unsupported option`），`getfattr` 虽然列在 `/system/bin` 但实际 `inaccessible or not found` —— 想验证 Windows 安全描述符这条路走不通，别再试。

### 103.5 现在的做法（正在执行）

因为「文件内容全对、卷的元数据有真损坏、所有 hive 级修复都无效」这三件事同时成立，唯一还能同时满足「保留 20 多天的 GPU 成果」和「换一块干净的文件系统」的路是：**整盘搬出 → `mkfs.ntfs` → 搬回**。

1. `find … | cpio -o | gzip -1` 流式备份到 Mac（`backup/odin-c.cpio.gz`，29 GB → 约 12 GB）；
2. `mkfs.ntfs`（设备上自带 `mkfs.ntfs`，208 GB，4K 扇区/4K 簇，与原卷一致）；
3. `gzip -dc | cpio -idm` 回灌；
4. 直接开机（`LBOFF=4`、`DUMPMODE=3`、`PAGEZERO=1`），**判据：pagefile 头保持全 0 = 这一轮没有 bugcheck**。

已知代价：cpio 不保留 NTFS 的 Windows ACL（回灌后文件走「继承」默认 ACL，SYSTEM 仍在 Everyone 里，开机不受影响，但 SFC/更新会抱怨）、不保留硬链接（WinSxS 会变胖）。这两条都可以进桌面后用 `icacls` / `dism` 慢慢收。

---

## §104 结论：`0xC0000218` 的真凶是 NTFS 元数据，换一块干净卷就好了（r182 通关）

**一句话**：`0xC0000218` 从头到尾都不是注册表、不是驱动、不是 ACPI —— 是那块卷的 `$MFT`/`$I30` 元数据坏了。`mkfs.ntfs` + 整盘 cpio 回灌之后，**r182 第一次在 4–8 秒窗口内没有任何 bugcheck**，Windows 正常启动、我们的 miniport 与 lab 驱动都跑起来了。

### 104.1 真机日志（这一轮的全部判据）

```
== boot out/uefi-odin-woa-RELEASE.img
   [182] adb=recovery after 76s (fastboot kicks: 0)
   returned after 82s
   hive pulled (15265792 B)
```

`lab.out`（C:\woa-diag\lab.out，`LBOFF=0` 所以 lab 在工作）：

```
=== odinlab start, uptime_s=0x00000004
  window 0x00000000_0x03D00000 0x00001000
  window 0x00000000_0x03D91000 0x00001000
> t   t uptime_s=0x00000004
> s   s-enter 0x00003A98  s-done
> t   t uptime_s=0x00000013     (19 s)
> s   s-enter 0x00002EE0  s-done
> t   t uptime_s=0x0000001F     (31 s)
> s   s-enter 0x00002EE0  s-done
> t   t uptime_s=0x0000002B     (43 s)
> bye
=== done uptime_s=0x0000002B
=== reboot now (bugcheck 0xDEAD0003 B) uptime_s=0x0000002B
```

`ntbtlog.txt`（5346 行，UTF-16）里这些**全部 LOADED**：

| 驱动 | 出现次数 | 含义 |
|---|---|---|
| `dxgkrnl.sys` | 168 | 显示内核子系统的 DDI 路径在跑 |
| `Q2qA660Pnp.sys` | 25 | **我们自己的 miniport** |
| `odinlab.sys` | 30 | lab 通道 |
| `win32k.sys` | 29 | 窗口/图形子系统起来了 |
| `basicdisplay.inf_arm64_*` / `basicrender.inf_arm64_*` | 29 | 当前 `UserModeDriverName` 仍是原厂 UMD 之外的回退路径 |

`journal`（`\SystemRoot\System32\LogFiles\Q2qGpu\*.json`，由 `odinlab` 落盘）：

```
{"stage":"wddm_ddi_query_adapter_info","ntstatus":0,"value":120586240,"gpu_work_possible":true}
{"stage":"wddm20_umd_private_query_process","ntstatus":0,...}
{"stage":"wddm_ddi_control_interrupt","ntstatus":0,"value":4294967299,...}
{"stage":"wddm_count_fence_completed","ntstatus":0,"value":254,...}
{"stage":"wddm_fence_submitted_completed","ntstatus":0,"value":1090921693438,...}
{"stage":"wddm_logger_uptime_ms","ntstatus":0,"value":27246,...}
{"stage":"wddm129_dcvs_win_cap_level_hotmax_busy",...}
{"stage":"wddm129_dcvs_win_loops_per_level","ntstatus":0,"value":128,...}
```

`ntstatus=0` 的一批 DDI 里包含 `control_interrupt`（翻转/中断）和 `fence_submitted_completed`（真正有提交并被完成计数），并且 `gpu_work_possible:true`。注意 `query_adapter_info` 也有 `ntstatus=-1073741637`（`0xC000009B`，`STATUS_NOT_SUPPORTED` 形状）的行 —— 那是 dxgkrnl 在探测我们没实现的版本号，属正常。

`pagefile`/`dedump` 都是 0 字节，`minidump` 空目录：**除了 lab 自己 `bye` 触发的 `0xDEAD0003 B`，这一轮没有任何 bugcheck**。

### 104.2 回灌是怎么做成的（以及踩的坑）

1. 备份：`find … | cpio -o | gzip -1` → `backup/odin-c.cpio.gz`，**11 702 347 487 B**，`gzip -t` OK。
2. 卷：`mkfs.ntfs -f -s 4096 -c 4096 -L Windows /dev/block/by-name/win` → 208 GB，5 秒完成，71 MB 占用。
3. 回灌过程中发现归档里有 **10 个 FIFO 条目**，全都是 `$MFT` 坏掉的那批文件（`CryptnetUrlCache/Content/*`、`SystemCertificates/My/AppContainerUserCertRead`），`mode=0o10777`、`size=0` —— 这正是 ntfs-3g 对坏记录的翻译结果。toybox `cpio -id` 会卡在 `fifo_open()` 里**永久阻塞**（实测 `/proc/737/stack` = `fifo_open+0x180`，`/proc/diskstats` 10 秒零写入）。
4. `tools/cpiofix.py`（新工具）流式重写 newc：把这 10 条降级成 0 字节普通文件 `0100644`，其它字节原样透传（1 MB 块）。
5. `python3 tools/cpiofix.py backup/odin-c.cpio.gz - | adb shell 'gzip -dc | cpio -id'`，1459 秒灌完，**25.32 GB / 165 582 条**，速率稳定 17–20 MB/s。

回灌后校验（`out/verify_restore.sh`）：9 个 hive 全在（SYSTEM 15 261 696 / SOFTWARE 74 186 752 / SAM 65 536 / SECURITY 32 768 / DEFAULT 524 288 / DRIVERS 1 572 864 / BBI 524 288 / ELAM 32 768 / COMPONENTS 34 865 152），`winload.efi`、`ntoskrnl.exe`、`dxgkrnl.sys`、`Q2qA660Pnp.sys`、`odinlab.sys`、`explorer.exe`、四个 NTUSER.DAT 全在，`WinSxS` 15 669 项，`Users/{Default,MIX4,Public,woa}` 齐，**没有任何残留 FIFO/设备节点**。

### 104.3 代码推断（这一轮证明了什么、没证明什么）

- **证明了**：`0xC0000218` 的触发条件与「卷的元数据」强相关。同一份 hive 内容、同样的驱动、同样的 `boot` 镜像，只在换掉文件系统之后就不再蓝屏 —— 前面 §103 里 13 轮 hive 层修复全部无效，与这个结论自洽。
- **没证明**：桌面/用户会话。lab 时间线 43 秒就 `bye` 了，`ntbtlog` 末尾是 `srv2.sys`（会话/文件服务阶段），说明启动走得比 43 秒更远，但**没有证据表明 `explorer.exe` 已经起**。下一次要把时间线拉到 150–200 秒才能谈「进桌面」。
- **仍然成立的老账**：`UserModeDriverName` 还指向 Surface Duo 2 的 `qcdx11arm64xum8350.dll`（`basicdisplay/basicrender` 同时 LOADED 说明 UMD 侧没接管），所以 RuntimeBroker 那个 `0x10` 崩溃还会出现；Vulkan ICD 依旧没被接受过。

### 104.4 笔误

1. `tools/cpiofix.py` 第一版 `TYPES` 字典写错了：`0o10` 和 `0o8` 在 Python 里不撞键，但 `T  = {0o1,0o2,0o4,0o6,0o8,0o10,0o12}` 我按**八进制数字**写进了整数键，实际存的键是 8/10/12，`(mode>>12)&0xF` 取出来的是 1/2/4/6/8/10/12 —— 结果 `REG(8)` 被当成 `LNK(10)` 的隔壁，统计表把 13 万常规文件标成 `LNK`。已改成纯整数键。
2. 同一脚本输出模式漏读 `pad_dat`（数据段 4 字节填充），流错位 2 字节，toybox `cpio` 立刻 `bad header` 退出（`cpio_rc=1`），我第一次以为归档坏了。用 400 MB 切片做「过滤 → 再扫描」往返校验才定位到。
3. 校验脚本里 `DriverStore` 判成 `MISSING DIR` 是我的路径写错：它在 `Windows/System32/DriverStore`，不在卷根。
4. `umount /mnt/win` 报 `Device or resource busy`，是因为我之前那几个 `adb shell` 的 `cwd` 还停在 `/mnt/win`（`verify_restore.sh` 的 `cd`）。`kill -9` 掉那几个 shell 就干净了。**以后跑 rr.sh 之前必须先用 `readlink /proc/*/cwd` 查一遍**，否则 `umount` 失败会让 rr.sh 走到 `fsck.ntfs -d` 那条路（那条命令就是当年毁掉 `$LogFile` 的元凶）。

### 104.5 下一步

1. **r183**：把 lab 时间线拉到 ~180 秒、`REBOOTAT=200`、`timeout=260`，确认「长时间稳定 + 桌面出现」；顺带把回灌进去的 `SOFTWARE` 里那段 `ProfileList`（仍指向 `C:\Users\TEMP.DESKTOP-IA947QK.003`）换成 `/tmp/SOFTWARE.r180.hive` 的修好版本，否则登录会掉进临时 profile。
2. 桌面确认后再上 Vulkan：`VK=1 REPORT=2 REPORTCMD='C:\woa-diag\q2qvkprobe.exe 3'`。
3. 收尾：`icacls` 重做 ACL、`dism /online /cleanup-image /restorehealth` 修 WinSxS 硬链接；`rr.sh` 的 `fsck.ntfs -d` 应该用 `FSCKD=1` 显式开关挡掉。
4. `backup/odin-c.cpio.gz` 现在可以降级为「历史备份」—— 但先等 r183 确认稳定再说，别删。

---

## §105 r183–r186：`0xC0000218` 已消失，新的死点是 ~12 秒的 bugcheck —— 而且 r182 的 GPU 路径是真跑通的

### 105.1 四轮真机日志（全部同一镜像、同一 `boot`、同一 hive 基线）

| 轮 | 变量 | 结果 |
|---|---|---|
| r182 | 默认（回灌后**第一次**开机） | `adb=recovery after 76s`，`lab.out` 写到 **43 s** 后自己 `bye` |
| r183 | lab 步长改 30 s（自写脚本 290 B） | `adb=recovery after 45s`，`lab.out` 停在 `uptime_s=3` 的 `s-enter 0x7530` |
| r184 | 同上 + `QCDXOFF=1` | `adb=recovery after 46s`，停在 `uptime_s=4` 的 `s-enter 0x3A98` |
| r185 | **完全照抄 r182**（默认 122 B 脚本） | `adb=recovery after 46s`，仍停在 `s-enter 0x3A98` |
| r186 | `AUTOREBOOT=0`（蓝屏不自动重启） | **`TIMEOUT after 110s / NO RETURN`** |

**r186 是这一组里最重要的一轮**：`AUTOREBOOT=1` 时每轮 45–46 秒自动回到 recovery，`AUTOREBOOT=0` 时 110 秒都不回来 —— 说明这**是真正的 bugcheck（蓝屏后停住）**，不是 SoC 硬复位。硬复位的话 `AUTOREBOOT` 这个参数根本不影响结果。

同时确认：`ntbtlog.txt` 在 r182/r183/r184/r185 四轮里 **md5 完全相同**（`bd9ff5b9…`，5346 行）—— 它从 r182 之后就没再被重写过，别拿它判断后续轮次的加载情况。

### 105.2 r182 的 journal 全量分析（2607 条，这是目前最硬的成果）

```
  684  cp_exec_ib_dword            512  gpu_ifr_attempt_qword
  256  cp_exec_pixel_raw            41  wddm_ddi_query_adapter_info
   40  wddm10_present_dst_rect      40  wddm10_blt_done
   40  wddm26_submit_fence_dma_private
   20  wddm26_present_nonflip       20  wddm26_present_nonflip_dma
   12  wddm_ddi_present             12  wddm_ddi_submit_command
   12  wddm_count_fence_completed
    6  wddm16_set_vidpn_source_address   6  wddm16_scanout_copy
```

关键值：

| stage | ntstatus | value | 含义 |
|---|---|---|---|
| `dxgk_initialize` | 0 | — | miniport 初始化成功 |
| `wddm_start_device_result` | **0** | 0 | **StartDevice 成功** |
| `wddm_started_uptime_ms` | 0 | **13 915** | 设备在 13.9 秒起来 |
| `cp_exec_fault_raw` | 0 | **0** | CP 无 fault |
| `cp_exec_irq_first_raw` | 0 | 0 | 中断没被误触发 |
| `wddm16_commit_vidpn` | 0 | — | 显示模式提交成功 |
| `wddm69_scan_direct_flips_fallbacks` | 0 | **0** | 直翻**零回退** |
| `wddm124_flip_sample_lit_black` | 0 | **0** | **翻页内容不是黑的** = 屏幕上真有画面 |
| `wddm_started_uptime_ms` 之后 | — | — | DWM 提交了 20 次 non-flip present、40 次 blt |

配套的固件/电源链也在：`zap_native_open_status` / `zap_native_file_read_api` / `cng_hash` / `cng_close`（ZAP 签名固件加载）、`hfi_query_response_dword` / `postcore` / `postvote` / `perf` / `bw` / `lowgx`（GMU HFI 通）、`gpucc_cx_gdsc` / `gx_gdsc` / `ahb_clk`（GDSC/时钟）、`cold_qualify_rscc_*`（RSCC 冷启动资格化）。

**所以 r182 不是「活着」，是「GPU 真的在出图」。** 这也把老结论「不知道 GPU 有没有工作」推翻了一半：miniport + CP + scanout + DWM present 这条链是通的，剩下的只是 UMD/Vulkan 那一层（`wddm20_umd_private_query_process` 只有 10 条，UMD 侧几乎没动）。

### 105.3 为什么一个转储都拿不到

`C:\pagefile.sys` **不存在**。不是「转储通道坏」，是分页文件根本没建起来 —— 而 bugcheck 在 ~12 秒，比建 pagefile（通常 5–10 秒之后才开始）还早不了多少，加上 `PAGEZERO=1` 每轮先写一个 4 KB 的假 pagefile 再被 Windows 丢掉，`dedump.sys` / `minidump` / `pagefile_head.bin` 全 0 就是这么来的。真想拿转储，得在 hive 里显式写 `Memory Management\PagingFiles = "C:\pagefile.sys 4096 4096"` 并让 Windows 自己建；但 crash 这么早，成功率不高。

### 105.4 排除掉的假设（都是我前面提过的，收回）

1. ~~「我手写的 290 B lab 脚本溢出驱动缓冲区」~~ —— r185 用 122 B 默认脚本同样 12 秒死。查 `kmd/lab/odinlab.c`，`g_Script[16384]`，不存在 256 B 的小缓冲区（看到的 `script bytes=0x7A/0x122` 就是文件长度本身）。
2. ~~「原厂 QCDX 回退把 SoC 拉复位」~~ —— r184 `QCDXOFF=1` 关掉 QCDX 照样 12 秒死。

### 105.5 现在最可能的位置

`wddm_started_uptime_ms = 13 915` —— 设备是 **13.9 秒**起来的，而 r183/184/185 都在 **~12 秒**死，`journal` 目录**空**（我们的驱动一条都没写进去）。也就是死在 **StartDevice 即将完成之前**，或者在 `dxgk_initialize` → `start_device` 之间那一段（ZAP 固件读盘、GDSC 上电、PEP 回调）。r182 能过，说明这段是**非确定性**的（竞态或固件/文件状态相关）。

下一步二分：**r187 = `STARTO=4` + `QCDXOFF=1`**（我们的服务 `Start=4` 禁用、原厂 QCDX 也禁用），lab 用默认脚本。活过 43 秒 ⇒ 凶手是我们的 miniport；照样 12 秒死 ⇒ 与我们驱动无关。

### 105.6 顺手记下的两笔账

1. **`rr.sh` 每轮都在跑 `fsck.ntfs -d`**（日志里 `dirty -> fsck -d`）—— 它会**清空 `$LogFile`**，正是当年毁卷的机制。因为现在每轮都以 bugcheck 结束、卷必然 dirty，这条命令每轮都会触发。必须加 `FSCKD=1` 显式开关。
2. 笔误：`logs/r183/journal/`、`logs/r184/journal/` 里的 `entry.jsonl` 我一开始读成「空目录 = 没写」，其实是 **rr.sh 的 harvest 在卷还没挂上时就去拷了**（`cp` 静默失败），需要看 `-- journal` 段落里的 `No such file or directory` 才能区分「没生成」和「没拷到」。

### 105.7 当前机器状态

r186 之后手机停在蓝屏，**adb 和 fastboot 都看不到设备**（蓝屏不枚举 USB）。需要手动：**长按电源 10 秒关机 → 音量加 + 电源进 recovery**。在这之前任何一轮都发不起来。

---

## 106. 病根确认：文件系统状态，不是驱动（r187–r196）

### 106.1 结论

**「12 秒必死」与 GPU 驱动、lab 驱动、pagefile 全部无关，是卷的 NTFS 元数据状态。**
把 208 GB 卷 `mkfs.ntfs` 重做 + 从 `backup/odin-c.cpio.gz` 完整回灌之后，**同样的 hive、同样的 `boot` 镜像、同样的 `STARTO=3` 配置，连续两轮开机成功且 GPU 链路全通**（r193 / r195）。这是 r182 之后第一次稳定复现。

### 106.2 排掉的变量（逐轮单一变量）

| 轮次 | 唯一变量 | 结果 |
|---|---|---|
| r187 | —（读 pagefile） | `0x74` **BAD_SYSTEM_CONFIG_INFO**，`P4=0xC0000102` = STATUS_FILE_CORRUPT_ERROR |
| r188 | 修复注册表索引 + 补回 DRIVERS/ELAM | `0x14E`，`P1=0x4014 P2=0x58A0` |
| r189 | `PAGEZERO=0` | **照样 12 秒 `0x14E`，参数一字不差** ⇒ pagefile 清零无关 |
| r190 | 补回 10 个 config 缺件（36 项） | 照样死（`adb=recovery after 55s`） |
| r191 | `LBOFF=4`（完全不加载 odinlab） | **照样 `0x14E` 同参数** ⇒ 与 lab 无关 |
| r192 | `pagefile.sys` 改名拿走 | 照样死 ⇒ 与分页文件无关 |
| **r193** | **`mkfs.ntfs` + 全量回灌（`cpio_rc=0`）** | **活到 `uptime_s=0x2D`(45 s)，`journal` 237 220 B，87 s 自回** |
| r194 | 不回灌、不修（直测脏卷危害） | **`config` 索引当场又坏（0 项）**，`rr.sh` 拦下未写入 |
| **r195** | 加自动修复 `fixcfg.sh` | **36 项，活到 `uptime_s=0x2B`(43 s)，`journal` 236 792 B，82 s 自回** |

`0x14E SOC_CRITICAL_DEVICE_REMOVED` 的 `P1` 是「被摘除设备的 4 字符打包码」，`P2=0x58A0`。本机历史上（含原始安装期）就出现过 `0x133`/`0x14E`×2/`0xCE`/`0x50`，**r163 完全不启动我们的服务也照样 `0x14E`**。所以它从来不是我们驱动造成的，而是「卷已经坏了」时 Windows 起设备栈的必然结果。

### 106.3 真正的机制：一次脏崩溃 + 一次 `fsck.ntfs` = 目录索引毁掉

r194 给出了干净证据：r193 以实验驱动的**故意蓝屏**（`0xDEAD0003`）结束 ⇒ 卷 dirty ⇒ 下一轮 `mount.ntfs` 拒绝读写 ⇒ `rr.sh` 跑 `fsck.ntfs -d`（= ntfsfix，**重置/清空 `$LogFile`**）⇒ 挂上读写 ⇒ **`config` 目录立刻列不出任何条目**。

症状三件套（每次一模一样）：
1. `ls /mnt/win/Windows/System32/config` → `total 0` / 0 项；
2. **按名字直接访问仍然正常**（`ls config/SYSTEM`、`cat`、`dd` 都能读到数据）；
3. 往该目录里 `mv`/创建**新**条目报 `I/O error`（`$I30` 索引分配器已坏）。

`System32` 本身是好的（4439 项），坏的只有最近被写入的那个目录的索引。所以**不是"文件丢了"，是"目录索引丢了"**——这也解释了为什么补回文件（r190）没有用：补进去的动作本身要靠那个坏索引。

### 106.4 修复自动化

- `tools/cpiolist.py`（新）：不解压直接列 newc 归档里的文件名，用于和卷上 `find` 结果做全量比对。
- 全量比对结果：归档 133 487 个普通文件，卷上缺 **438** 个 —— 其中 **0 个 `.sys`、0 个在 `drivers/` 下**，绝大多数是 `SleepStudy`/`rescache`/`LocalService` 缓存。所以「文件缺失」这条线索彻底排除。
- `cfgstage/`（148 MB）：从归档里抽出的完整 `Windows/System32/config`（39 项，359 条归档条目含子目录）。
- `out/fixcfg.sh`（新）：`mv config config.broken` → `mkdir config` → 按名字把幸存项搬回 → 再从 `cfgstage/` 逐项 `adb push` 补齐 → 校验项数。
- `out/rr.sh`：挂载后先数 `config` 项数，`< 20` 就自动调 `fixcfg.sh`，修完仍 `< 30` 才中止。**所以"崩溃→脏→索引坏"这个循环现在能自愈，不再需要人工介入。**

### 106.5 我的笔误（本轮）

1. **「`PAGEZERO=1` 清零 pagefile 头触发了 `0x14E`」** —— r189 关掉 `PAGEZERO`、r192 直接把 `pagefile.sys` 改名拿走，两轮都照样 12 秒死。收回。
2. **「卷上缺文件是原因」** —— 438 个缺件里没有一个驱动文件。收回。
3. **「把 `fsck.ntfs` 从 `rr.sh` 里彻底拿掉」** —— 改完才发现这个 build 的 `mount.ntfs`（ntfs-3g 2022.5.17）**没有 `force` 也没有 `recover` 选项**，脏卷除了 `fsck.ntfs` 根本没有别的路能挂成读写。我又改回来了，改成「照用 `fsck.ntfs`，但挂载后验索引、坏了先修」。这是我改错了。
4. 早先说「`0x14E` 是注册表修好之后才露出来的」—— 表述不准，它是**一直存在**，只是先前被 `0x74` 抢在前面。

### 106.6 现状

- 机器在 recovery（`ODIN_SERIAL_PLACEHOLDER`）。
- 卷：`mkfs.ntfs -f -s 4096 -c 4096` 后全量回灌，`SOFTWARE` 用的是**归档原始版**（不是 r180 修补版），与 r182/r193/r195 能开机时一致。
- `pagefile.sys` 已不存在（r192 改名成 `pagefile.old`，之后被重格式化掉了），Windows 会自己重建。
- GPU 侧：r193/r195 的 `journal`（各约 237 KB）里 `dxgk_initialize`、`wddm_start_device_result nt=0`、`wddm16_commit_vidpn nt=0`、ZAP 固件、GMU HFI、GDSC 全在，**和 r182 同级**。
- 还没解决的：① 每轮以故意蓝屏结束，所以每轮都要靠 `fixcfg.sh` 自愈，长期不干净；② Vulkan/UMD 那一层仍然没有跑通过一次 `vkCreateInstance`。

---

## 107. Vulkan 用户态正面突破，以及「同一配置时活时死」的排查（r197–r211）

### 107.1 一句话

r204 第一次让**探针进程真的跑起来了**，拿到了 `vkEnumerateInstanceExtensionProperties` 成功（`count=4`）但 `vkCreateInstance = 0xfffffff7`（`VK_ERROR_INCOMPATIBLE_DRIVER`）——**Vulkan 加载器一个 ICD 都没接受**。之后 r205–r211 全部早死，逐条排除了 Khronos 注册表键、lab 脚本、探针 ICD 自检三个嫌疑，剩下的结论只有一条：**这台机器「能不能活过 45 秒」本身是随机的**，而探针被 `OdinReport` 拉起的时间点固定在 ~40.7 s，两者撞在一起就永远拿不到输出。

### 107.2 失败谱（每轮只改一个变量）

| 轮次 | 改动 | 结果 |
|---|---|---|
| r197 | 首次 `REPORT=2` 拉探针 | `0x133`，`P1=1 P2=0x500 P3/P4=…73a8`，~10–19 s 死（卷上有转储） |
| r198 | `REPORT=2` + `echo hello>svc.txt` | 同样 `0x133`，`svc.txt` 没生成 ⇒ 与 Vulkan 无关，服务通道本身早死 |
| r199 | 只推 VK 文件、`REPORT=0` | `0xC0000218`；查得卷上 `SOFTWARE` `seq 0x7f3/0x7f2` 脏、`SOFTWARE.LOG2` = 0 B；`SYSTEM` `0xc00/0xc00` 干净 |
| r200 | `SOFTIMG=cfgstage/SOFTWARE`（干净 SOFTWARE） | **活 150 s**，被 deadman 重启 ⇒ 推干净 hive 有效 |
| r201 | `Run` 键通道跑探针 | journal 222 KB、32×`blt_done`、20×`present`、6×`umd_private_query`，但**无 `vk_alive.txt`** ⇒ 没有登录就没有 `Run` |
| r202 | 补 `AutoAdminLogon` 的 `DefaultPassword` | 满 209 s（`uptime_s=0xD1`）仍无 `vk_alive.txt`，`Users/MIX4/NTUSER.DAT` 的 mtime 还是 `2026-11-29 00:10` |
| r203 | 服务直接跑探针 | `TIMEOUT after 240s / NO RETURN`，靠用户长按电源 |
| **r204** | `REPORT=2` + `REPORTCMD=…q2qvkprobe.exe 3` + 干净 SOFTWARE | **成功**：`vk_alive.txt` = `uptime_ms=40750`，`vkprobe_s3.txt` 有完整输出，journal 254 KB，活 94 s |

### 107.3 r204 的原文（当前最高水位）

`logs/r204/vk_woa-diag_vk_alive.txt`：

```
cmdline=C:\woa-diag\q2qvkprobe.exe 3
stage=3
uptime_ms=40750
```

`logs/r204/vk_woa-diag_vkprobe_s3.txt`：

```
LoadLibraryA(vulkan-1.dll)   = 0x578c0000 hi=0x00007ff9
vkCreateInstance             = 0x57904b10
vkEnumeratePhysicalDevices   = 0x579076f0
vkGetPhysicalDeviceProperties= 0x57908ff0
vkEnumerateInstanceExtensionProperties result=0x00000000 count=4
before vkCreateInstance
vkCreateInstance result=0xfffffff7
FAILED: vkCreateInstance
```

读法：`vulkan-1.dll`（系统自带 ARM64X 加载器）能加载、四个导出齐全、**实例扩展能枚举到 4 个**（`VK_KHR_surface`/`VK_KHR_win32_surface` 一类，说明加载器自己是健康的），但一进 `vkCreateInstance` 就返回 `(VkResult)-9`，即**它没有找到任何可用的 ICD manifest**。也就是说，此前长期以为的「turnip 起不来」其实是**加载器根本没看见 turnip**。

### 107.4 「Khronos 注册表键」假设：r205/r206 提，r207 否决

- 代码推断（当时）：Windows 的 Vulkan 加载器不扫 `System32` 下的 `*.json`，只认 `VK_DRIVER_FILES` 环境变量或 `HKLM\SOFTWARE\Khronos\Vulkan\Drivers`（值名 = manifest 全路径，REG_DWORD 0）。
- 于是造了 `/tmp/SW.vk.hive` = `/tmp/SW.logon.hive` + `Khronos\Vulkan\Drivers\C:\Windows\System32\q2qa660vk_arm64.json = 0`，`hiveget` 验证存在。
- r205、r206（同一配置跑两遍）：都在 ~46 s 掉回 recovery，`lab.out` 停在 `s-enter 0x00003A98`，journal 空，**没有任何 `vk_*` 文件**。
- **r207 用回 r204 那套干净 `/tmp/SW.logon.hive`（没有 Khronos 键），照样 ~45 s 死，`lab.out` 与 r206 逐字节相同。**
  ⇒ **Khronos 键不是原因。收回这个假设。**

### 107.5 「lab 脚本害的」假设：r208 否决

- r205–r207 的 lab 脚本是 rr.sh 的默认时间线：`l / v / t / drvreal / s 15000 / t after-15s / s 12000 / s 12000 / bye`，其中 `v` 和 `drvreal` 在这个 `odinlab.sys` 里都是 `ERR unknown command`，`s-enter` 之后连 `s-done` 都没打出来。看起来像「睡死」。
- r208 用**完全相同的默认脚本**，却全部走完：
  ```
  s-done  t uptime_s=0x13   (19 s)
  s-done  t uptime_s=0x1F   (31 s)
  s-done  t uptime_s=0x2B   (43 s)
  bye → reboot now (bugcheck 0xDEAD0003 B) uptime_s=0x2B
  ```
  journal 45 条真实数据：`wddm_count_present=74`、`wddm_count_submit_command=74`、`wddm_count_fence_completed=74`、`wddm_logger_uptime_ms=35120`、`wddm124_flip_sample_lit_black=0`、`wddm69_scan_direct_flips_fallbacks=0`、`wddm16_display_copy_microseconds_total=260936`、`wddm_count_query_adapter_info=890`。
  ⇒ **脚本不是原因。收回。**
- 附带一个我自己的操作错误：脚本文件我写成了 `out/lab208.txt`，而 `rr.sh` 读的是 `out/lab$R.txt` = `out/lab**r**208.txt`，所以 r208 用的是默认时间线。这个巧合反而成了干净的对照。

### 107.6 关键时序：探针永远只有 ~5 秒窗口

- `OdinReport` 是 `Type=0x10`、`Start=2` 的服务（`out/rr.sh` L213–L219），它的 `ImagePath` 必须等 **Win32 会话管理器起来**后才执行 ⇒ 实测固定在 `uptime_ms ≈ 40 750`（r204 的 `vk_alive.txt` 是唯一硬证据）。
- 而 r208 的 lab `bye` 在 43 s，r205/206/207/210/211 都在 45–46 s 死。
- 所以 r209/r210/r211 都把 `out/labrNNN.txt` 的时间线拉到 ~105 s（`s 45000 → s 30000 → s 30000 → bye`），只为给探针留出 60 秒。

### 107.7 探针改造（`vkprobe/vkprobe.c`）

1. **r207**：在 `LoadLibraryA("vulkan-1.dll")` 之前自己设 `SetEnvironmentVariableA("VK_DRIVER_FILES", C:\Windows\System32\q2qa660vk_arm64.json)` 和 `VK_ICD_FILENAMES`，再用 `GetEnvironmentVariableA` 读回，落盘成 `env VK_DRIVER_FILES set=1 icdfilenames=1 readlen=…`——这样「环境变量到底有没有生效」不再靠推断。
2. **r211**：把 r205 加的 ICD 自检（单独 `LoadLibraryA(ICD dll)` + `vk_icdNegotiateLoaderICDInterfaceVersion`）改成 `if (g_stage >= 5)` 才执行，stage 3 不再碰它。
3. 当前产物 md5 `922a0d3582b8ea14d820ad7045c1279b`（12 800 B，只 import `KERNEL32.dll`）。

### 107.8 逐条排除表（同一现象「~45 s 死、journal 空、无 vk 文件」）

| 假设 | 实验 | 结论 |
|---|---|---|
| Khronos 注册表键有害 | r207 用不含该键的 `SW.logon.hive` | 否决（照样死） |
| lab 脚本 `s 15000`/未知命令 | r208 用同一脚本 | 否决（走完全程） |
| 探针的 ICD 自检拖死内核 | r211 stage 3（自检已惰性化） | **仍然死** ⇒ 否决 |
| 卷坏 / 注册表脏 | r207–r211 每轮 `mount` 后 `config entries=43/44`，`hive seq clean=True` | 不是 |
| 启动随机性 | r207 vs r208 参数完全相同，一个 15 s 死、一个 43 s 正常收尾 | **唯一站得住的解释** |

补充测量：失败轮回 recovery 的时刻分别是 45/46/46/45/46/166 s，而成功轮 r204 活 94 s、r208 活 43 s（自杀）；目前存活率约 2/8。recovery 下读到的温度：`cpu-0-*` 46–48 °C、`cpu-1-*` 约 46 °C（`/sys/class/thermal/*_step`），属于偏热但不至降频，**热不是直接判据，但连续二十几轮冷启动后整机确实在 45 °C 以上**，下一轮开始前会先让它凉几分钟。

### 107.9 我的笔误（本节）

1. **「`s 15000` 脚本导致早死」** —— r208 用同一脚本走完全程。收回。
2. **「Khronos 注册表键破坏了启动」** —— r207 去掉该键照样死。收回。
3. **「探针的 ICD 自检是凶手」** —— r211 关掉自检照样 45 s 死。收回（且 4/4 的相关性当时看着很强，是我拿相关性当因果）。
4. **`out/lab208.txt`** 写错文件名，导致 r208 实际没换脚本（意外成了对照实验）。

### 107.10 新增/变更的工具与文件

- `vkprobe/vkprobe.c`：`VKJSON_PATH` 宏；`SetEnvironmentVariableA`/`GetEnvironmentVariableA` 声明与读回日志；ICD 自检改为 `g_stage >= 5`。
- `out/labrNNN.txt`：每轮可指定的 lab 时间线（rr.sh L30 只在**文件不存在**时才生成默认脚本，文件名是 `out/lab$R.txt`）。
- `out/q2qa660vk_arm64.dll` / `.json`：VK=1 时推到 `System32`；json 内 `library_path=".\\q2qa660vk_arm64.dll"`、`library_arch="64"`、`api_version="1.1.0"`。已核过导出：`vk_icdGetInstanceProcAddr`、`vk_icdGetPhysicalDeviceProcAddr`、`vk_icdNegotiateLoaderICDInterfaceVersion`。

### 107.11 现状与下一步

- 现状：`vkCreateInstance = 0xfffffff7`，**没有 Vulkan 设备**。KMD 侧（`Q2qA660Pnp.sys`）是好的：`wddm_start_device_result nt=0`、`present`/`submit_command`/`fence_completed` 计数都在涨、`flip_sample_lit_black=0`。
- 下一步：
  1. 先做一次**不带探针**的对照（r212：`REPORT=0`，时间线 105 s）——如果它也 ~45 s 死，说明死与探针无关，就是随机性；只有这条排掉，重试才有意义。
  2. 拿到一次活过 100 s 的启动后，看 `env VK_DRIVER_FILES set=1 readlen=…` 和 `vkCreateInstance result=`。
  3. 若仍 `0xfffffff7`：把 manifest 改名成默认扫描名、或改用 `HKLM\SOFTWARE\Khronos\Vulkan\Drivers`（需配合干净 SOFTWARE 一起推，避免再走一次脏 hive）。
  4. 若返回 `0`：立刻进 stage 9（单进程全流程），取 `vkEnumeratePhysicalDevices` 数量与 `deviceName`/`vendorID`（期望 `0x5143`）/`deviceID`。

---

## 108. 追到根：11 秒的 PMIC 硬复位落在高通电源栈，而整机行为在今晚 21:45 之后系统性变差（r212–r222）

### 108.1 精确死亡时刻（第一次量准）

`out/labrNNN.txt` 把 lab 时间线改成 `t` 每 2 秒打一次 uptime 后，硬复位不再是"~12 秒左右"这种猜测，而是有确切数字（`lab.out` 每行都 flush，硬掐之后最后一条 `t` 就是死亡秒）：

| 轮次 | `SYSTEM` 基线 | PEP(qcpep) | 最后一条 `t` | 死亡窗口 |
|---|---|---|---|---|
| r216 | idle | 开 | `0x0A` (10 s) | 10–12 s |
| r217 | **裸基线**（两个显示节点 Service/Driver 清空 + `CFG=1` + `QCDX` 禁用 + `REPORT=4`） | 开 | `0x0A` (10 s) | 10–12 s |
| r218 | 裸基线 + `qcpep`/`qcsyscache` 禁用 | 关 | `0x14` (20 s) | 20–22 s |
| r219 | r218 + 电池栈禁用（`qcbattminiclass`/`CmBatt`/`qcbam`） | 关 | `0x14` (20 s) | 20–22 s |
| r220 | idle + 只关 `qcsyscache` | 开 | `0x0C` (12 s) | 12–14 s |
| r221 | idle + `EnableProcessorManagement=0` | 开 | `0x0A` (10 s) | 10–12 s |
| r222 | **r208 的完全复刻**（什么都和 21:40 那轮一样） | 开 | `0x0A` (10 s) | 10–12 s |

### 108.2 读法

1. **11 秒那一下是 `qcpep`（Qualcomm PEP）造成的**：关掉它，死点立刻退到 21 秒（r218/r219）；只关 `qcsyscache`（LLCC）或不关（r220/r221），还是 11 秒。
2. **与 GPU 驱动、探针、卷、注册表键、分页文件全部无关**：r217 的裸基线（无显示驱动、无探针）照样 11 秒死。
3. **`qcpep\Parameters` 的开关救不了**：`EnableProcessorManagement=0`（r221）和默认没区别，说明这个 ARC 轨投票发生在 **PEP 设备启动**里，不是靠这几个参数控制。
4. **r222 是关键对照**：它与 21:40 成功活到 43 秒的 r208 **配置完全相同**，现在却在 10–12 秒死。⇒ **不是配置，是机器/环境条件在 21:45 之后变了。**

### 108.3 最像的解释：供电（电池电压瞬跌 → UVLO/brownout 硬复位）

证据链：

- `bootinfo.pureason = 0x80001 / 0x80011`，`0x80000` 位 = **PMIC hard reset**（不是 warm reset）。硬复位 ⇒ Windows 没有任何机会写转储/日志，`journal`、`q2q-raw.txt`、`dedump.sys` 全是 0 字节，与观测一致；
- 死亡点恰好是 **PEP 第一次做 CPU 电源/频率投票**的时刻（PnP 启动 PEP 设备，~10–12 s）；把 PEP 关掉，机器立刻能多活 10 秒；
- 本机 UEFI 侧早就有同一个坑：`uefi/OdinClockDiagDxe/OdinClockDiagDxe.c` 注释写「MIN_SVS/LOW_SVS 的 ARC 轨投票导致**立即 SoC brownout 冻结**，把活动 `0x0003xxxx` 投票钳到 ≥6 才不 brownout」。那次修的是 UEFI 的 `ClockDxe`，Windows 一接管 RPMh 就没人钳了；
- 今晚的行为随**时间**单调变差：21:30 活 94 s（r204）、21:40 活 43 s（r208），21:45 之后连续 11 轮全在 11 秒左右被掐。手机从 20:00 起一直在 Mac 的 USB 口上（5 V/0.5 A 量级）反复冷启动，**没接过充电器**；
- 负载越低越能活（PEP 关 → 21 秒），负载越高越早死（PEP 开 → 11 秒），符合电压瞬跌而不是软件逻辑。

### 108.4 因此下一步（需要一次外部动作）

1. **把手机接到充电器上充 20–30 分钟**（不是 Mac 的 USB 口），让 VBAT 回到安全区；
2. 然后再跑一轮 r208 复刻（r222 的配置）。若又能活到 43 s 以上 ⇒ 供电假设成立，后面所有实验必须在"电量充足 + 充电器供电"的前提下做；
3. 若充电后仍然 11 秒死 ⇒ 供电假设推翻，转去做真正的修法：把 UEFI 那个 ARC 电压地板钳位搬进 Windows（在 `Q2qA660Pnp` 或一个独立小驱动里对 RPMh 投票做钳位），这是唯一能覆盖 PEP 的路径。

### 108.5 顺带确认的两件事

- `Service\QCDX` 的 `ImagePath` 是 `qcdxkm8350.diag.sys`（我们自己的诊断版）、`Start=3`；GPU 有两个设备节点（`…SUBSYS_AND08350&REV_000F\0` 和 `QCOM1A36\1`），`rr.sh` 的 `BIND`/`CFG` 只处理前者 —— r215 的「`CFG=1` 已禁用 GPU」因此不成立，结论作废（已在 108.2 重新界定）。
- 卷上的 `Windows/System32/config` 现在是 41 项（`cfgstage` 有 39 项基线，另加 `SYSTEM~2.LOG`、`.blf` 等），比 r207 的 44 项略降，但没有缺 `.sys`、没有缺 hive 本体；`SYSTEM`/`SOFTWARE` hive 序列号每轮都是 clean。

## §109 r223–r230：11 秒之谜结案（`0xC0000218`），以及一条间歇性 15 秒死路

### 109.1 `0xC0000218` 是脏 hive，不是供电、不是 GPU

r224 第一次让用户看到蓝屏，码尾 `218` = `0xC0000218` STATUS_CANNOT_LOAD_REGISTRY_FILE，且**没有文件名**。`tools/hivecheck.py` 在 r224 的卷上直接命中：

```
SECURITY 551/550 DIRTY      SECURITY.LOG1 16 KB pending
DEFAULT  504/503 DIRTY      DEFAULT.LOG1 172 KB pending
其余 8 个配置 hive 全部 clean
```

`$SEQ` 主/次不一致 + 有 `.LOG1` 未回放 ⇒ 下次启动回放失败 ⇒ `0xC0000218` ⇒ 蓝屏 ⇒ 回 recovery。这解释了 r205–r226 全部 10–12 秒死亡，也解释了为什么「关 qcpep 能多活 10 秒」（只是把 hive 加载推迟）。**§108 的供电假设正式作废**（r223 充 14 分钟无效，r225 只修 hive 就活了 79 秒）。

### 109.2 修法与自动化

- `tools/hivefix.py`：`od -An -tu4 -j4 -N8` 读设备上的 `$SEQ`，主≠次就把 `cfgstage/<hive>` 推回去并删掉 `.LOG1/.LOG2`；
- 已挂进 `out/rr.sh`（`echo "== push"` 之前），每轮开机前自动跑，输出形如 `SECURITY: 551/550 -> DIRTY, re-staged, seq now 550/550`。

### 109.3 r225（第一次真正跑通 Vulkan 探针）

修完 hive 后 79 秒自返回，`journal` 40 行，KMD 健康：`present=125 submit_command=125 fence_completed=125 query_adapter_info=1878`。
探针：`vkEnumerateInstanceExtensionProperties=0 count=4`（只有 loader 自带），`vkCreateInstance=0xfffffff7` VK_ERROR_INCOMPATIBLE_DRIVER。

### 109.4 r228 / r230：与探针无关的间歇性死亡（重要，别再追错方向）

| 轮次 | 配置 | 结果 |
|---|---|---|
| r227 | `REPORT=2` + `cmd.exe /c wd.cmd`，lab 39 s | 活到 43 s 自返回，`wd.log` 首次抓到（540 B） |
| r228 | 同上，lab 98 s | 死在 52 s 前，`lab.out` 无 `s-done`，`wd.log` 一个字节都没有 |
| r229 | **只改 `REPORT=0`**，lab 98 s | **活到 103 s**，`logger_uptime_ms=87553`，KMD 全程健康 |
| r230 | `REPORT=2` + 直拉探针 stage 5 | 死在 ~15–17 s，连 `vk_alive.txt` 都没有 |

- r229 证明：不碰报表服务，`/tmp/SW.vk.hive` 本身能让机器稳跑 103 s；
- r230 证明：死点在 41.7 秒的探针**之前**，那串 `wddm20_umd_private_query_process` ↔ `wddm_ddi_query_adapter_info`（`0xC00000BB` NOT_SUPPORTED ×4 后转 0）在 r225/r227/r229 都是 **96/30** 的固定量，r230 只有 **39/14** 就被切断 ⇒ 断在厂商 UMD 私有查询循环里；
- r227 活、r228 死、配置完全相同 ⇒ **是间歇性崩溃**，唯一稳定的关联是「厂商 UMD 被进程拉起后，有概率在 15 秒左右把机器带走」。这条线仍未解，但已与 Vulkan loader 无关。

## §110 **突破：Vulkan ICD 真的通了**（r231，真机）

### 110.1 真机日志原文（`logs/r231/vk_woa-diag_vkprobe_s3.txt`）

```
q2qvkprobe staged build 2026-12-13 stage=3
uptime_ms=39140
env VK_DRIVER_FILES set=1 icdfilenames=1 readlen=40 val=C:\Windows\System32\q2qa660vk_arm64.json
LoadLibraryA(vulkan-1.dll) = 0x5ea50000
vkEnumerateInstanceExtensionProperties result=0x00000000 count=15
before vkCreateInstance
vkCreateInstance result=0x00000000
before vkEnumeratePhysicalDevices
vkEnumeratePhysicalDevices result=0x00000000 count=1
--- device 0 ---
  deviceName   = Turnip Adreno (TM) 660
  apiVersion   = 0x00403124      (1.3.292)
  driverVersion= 0x06002063      (mesa 24.2.99)
  vendorID     = 0x00005143      (QC)
  deviceID     = 0x06060001      (A660)
  deviceType   = 1               (integrated)
```

lab 同时活到 94 s（`0x5E`）自返回，同轮 KMD：`present/submit/fence = 9/9/9`，`logger_uptime_ms=74641`。

### 110.2 为什么以前一直是 `0xfffffff7`：loader 在提权进程里**故意忽略环境变量**

r231 新增的早期 stderr 重定向（探针在加载 `vulkan-1.dll` 之前把进程 stdout/stderr 指向 `C:\woa-diag\vkdbg.log`）抓到了 loader 自己的原话：

```
INFO:  Vulkan Loader Version 1.3.301
INFO:  Loader is running with elevated permissions. Environment variable VK_DRIVER_FILES will be ignored
INFO:  Loader is running with elevated permissions. Environment variable VK_ICD_FILENAMES will be ignored
INFO | DRIVER: Located json file "C:\Windows\System32\q2qa660vk_arm64.json" from registry "HKEY_LOCAL_MACHINE\SOFTWARE\Khronos\Vulkan\Drivers"
INFO | DRIVER: Driver ... is not recognized as a known driver. It will be assumed to be active
DEBUG | DRIVER: Searching for ICD drivers named .\q2qa660vk_arm64.dll
```

`OdinReport` 以 LocalSystem 运行 = 提权 ⇒ **`VK_DRIVER_FILES`/`VK_ICD_FILENAMES` 自始至终被 loader 丢弃**，r225 的 `0xfffffff7` 不是因为 ICD 坏了，而是 loader 根本没有 ICD 清单。真正起作用的是 `SOFTWARE\Khronos\Vulkan\Drivers` 里那条 `C:\Windows\System32\q2qa660vk_arm64.json = 0`（`/tmp/SW.vk.hive` 已含）。这条弯路值得记住：**在 SYSTEM 服务里验证 Vulkan，环境变量全部无效，只能走注册表键。**

### 110.3 现在的诚实状态

- 已达成：`vkCreateInstance` 返回 0；枚举到 1 个真实设备（Turnip Adreno 660，QC vendor ID）；loader 认了我们的 ICD；KMD 的 adapter-info/提交/栅栏路径在 r229 已连续工作 100 s 量级。
- 未达成：**还没有 `vkCreateDevice` + 队列提交 + 回读**，所以「GPU 真的算了一块像素」尚未被真机证明；D3D/DWM 仍然不是走我们这条路（桌面依旧黑屏）；厂商 UMD（`qcdx11arm64xumd8350.dll`）那条 15 秒间歇性崩溃仍在。
- 下一步：探针加 stage 6（`vkCreateDevice` → 一个 `vkCmdFillBuffer`/`vkCmdCopyBuffer` → fence 等待 → 回读校验），同轮用 journal 看 `submit_command`/`fence_completed` 是否跟着涨；然后再回到 D3D/DWM 与显示输出。

## §111 更正 §108：确实存在第二种 12 秒死 —— PMIC 硬复位（r232–r236）

### 111.1 观测（全部真机）

| 轮次 | 唯一变量 | lab 结果 | journal | dedump | 复位时刻 |
|---|---|---|---|---|---|
| r231 | 直拉探针 stage 3 | 活到 94 s，`bye` | 9 次 uptime，74641 ms | — | 无 |
| r232 | 探针 stage 6 | 停在 `s 48000` | **空** | 0 B | ~12 s |
| r233 | 同 r232 | 停在 `s 48000` | **空** | 0 B | ~12 s |
| r234 | **REPORT=0**（探针全关） | 停在 `s 48000` | **空** | 0 B | ~12 s（`adb=recovery after 45s`）|
| r235 | r234 + `DEDUMP=1 DUMPSIZE=64` | 停在 `s 48000` | **空** | **仍 0 B** | ~12 s |
| r236 | r235 + `STARTO=4 QCDXOFF=1`（GPU 全部关掉） | 停在 `s 48000` | **空** | 0 B | ~12 s |

`hivecheck.py`（r234 卷上，10 个配置 hive）：`SYSTEM 3072/3072`、`SOFTWARE 2039/2039`、`SECURITY 550/550`、`DEFAULT 503/503`、`SAM 307/307`、`COMPONENTS 138/138`、`DRIVERS 214/214`、`ELAM 3/3`、`BBI 25/25`、`BCD-Template 5/5` —— **全部 ok**，没有脏回放。

### 111.2 判据：这不是 bugcheck，是硬复位

- bugcheck 必然至少留下三者之一：`dedump.sys`（`DEDUMP=1` 时崩溃路径直接流式写头）、`pagefile.sys` 头、或 KMD journal；
- r235 三者**全灭**，且 `lab.out` 在 48 s 内核睡眠中间被截断 ⇒ 内核没有机会执行任何代码；
- `bootinfo.pureason=0x80001`（`0x80000` = PMIC hard reset 位）、`pdreason=0x2`。

### 111.3 因此今晚有两种 12 秒死因，必须分开谈

1. **脏 `SECURITY`/`DEFAULT` → `0xC0000218`**：已由 `tools/hivefix.py` 消除，10 个 hive 现已全部 clean。§109 的结论仍然成立。
2. **PMIC 硬复位**：r232–r236 连续 5 轮，**与探针、与 GPU（`Q2qA660Pnp`/`QCDX` 全关）、与环境变量无关**。§108 的供电/电压瞬跌假设被我作废得太快 —— r225–r231 的 8 轮成功只证明「脏 hive 那条死因没了」，那段时间恰好没撞上硬复位。

### 111.4 为什么「同一配置时好时坏」

死亡点固定在开机后 ~12 秒 = PEP 第一次做 CPU/RPMh 电压-频率投票的窗口。若 VBAT 余量不足或 SoC 温度偏高（今晚从 20:00 起已连续冷启动 40+ 次，全程只挂在 Mac 的 USB 口取电），该窗口的电流阶跃就会把 VBAT 压到 UVLO 以下 ⇒ PMIC 硬复位。**负载越低越能活**在这条模型下成立（§108 的 r218/r219：关 `qcpep`/`qcsyscache` 后从 11 s 退到 21 s）。

### 111.5 结论与下一步

- 现在做配置实验没有意义：任何配置都可能在 12 秒被硬复位吞掉。**先把电和温度恢复**（接真正的充电器 20–30 分钟，不要用 Mac 的 USB 口；期间手机可以留在 recovery 不动）。
- 恢复后立刻复刻 r231（唯一已知能活到 94 s 的配置）验证「能活」；能活再继续 stage 6。
- 若充满电、降温后仍然 12 秒硬复位 ⇒ 电压假设也要打折，转去改我们自己的 UEFI/KMD：把 `OdinClockDiagDxe` 里那条「活动 `0x0003xxxx` 投票钳到 ≥6」的地板搬到 Windows 侧（KMD 里对 RPMh 投票做钳位），这是唯一能覆盖 PEP 的路径。

### 111.6 顺带记录（不当作本轮死因）

`Windows/System32/config` 里有三个 `-?????????`（无法 stat）的条目：`SYSTEM.LOG2`、`SOFTWARE.LOG2`、`SECURITY.LOG2`，mtime 12:27，**早于今晚上所有成功轮次**（r225–r231 均在 21:51 之后），所以不是死因；但属于卷上的目录索引损伤，等稳定之后要清掉。

## §112 r232–r245：早期复位与所有 Windows 配置无关（真机，逐项排除）

### 112.1 结果总表（全部真机，`adb=recovery after Ns` 换算复位时刻 = N − 33）

| 轮次 | 配置 | 复位时刻 |
|---|---|---|
| r232 | 探针 stage 6 | ~12 s |
| r233 | 同 r232 | ~12 s |
| r234 | **探针全关**（REPORT=0） | ~12 s |
| r235 | + `DEDUMP=1` | ~12 s（`dedump.sys` 仍 0 B） |
| r236 | + `Q2qA660Pnp Start=4`、`QCDX Start=4`（GPU 全关） | ~12 s |
| r237 | 1 秒刻度 lab | **11 s**（精确） |
| r238 | + `PEPOFF=1`（qcpep 关） | 17 s |
| r239 | + `PlatformAoAcOverride=0`（本已是 0，无效改动） | 20 s（用户看到 **`0x74` BAD_SYSTEM_CONFIG_INFO**） |
| r240 | 删除残留 hive 日志后 | 20 s |
| r241 | 用 `cfgstage/` 重建整个 `config` 目录 | **8 s（更差）→ 已回滚** |
| r242 | **原版 hive + VK=0 + 探针关 + BIND=0**（近乎原版） | 13 s |
| r243 | r242 + GPU 全关 | 13 s |
| r244 | r243 + 平台电源栈 10 个服务全关（qcpep/qcsyscache/qcpmic*/qcspmi/BattC/qcppx/qcADC） | 23 s |
| r245 | r243 + **全部 37 个 qc*/Qc*/QCDX/Q2qA660Pnp 服务** `Start=4` | 17 s |

### 112.2 结论

1. **不是配置问题**：连「`cfgstage/` 原版 SYSTEM+SOFTWARE、不加载任何 qc 驱动、不加载我们的 GPU 驱动、不放探针」都会在 8–23 秒被复位。
2. **不是脏 hive**：`hivecheck` 10 个 hive 全 `ok`；`SECURITY`/`DEFAULT` 与 `cfgstage` **字节完全相同**；重建 config 反而更差 ⇒ hive 内容无关。
3. **不是 bugcheck**：`dedump.sys`（`DEDUMP=1` 直写通道）、`pagefile` 头、KMD journal 三者全 0 字节；`lab.out` 在内核睡眠中间被截断。只有 r239 那次出过真蓝屏（`0x74`），其余都是硬复位。
4. **不是温度**：实测 CPU 44–46 °C、GPU 41 °C。
5. 同一镜像、同一 hive 在 21:51–22:54 之间能连跑 79/103/94 秒（r225/r229/r231），23:20 之后 **0/12** 成功。

### 112.3 因此剩下的变量只有「固件/硬件状态」

同一份软件在 1 小时前活着、现在 100% 死，唯一没被重置过的是 SoC/PMIC/TrustZone 的**锁存状态**（整晚只做 `fastboot boot` 与硬复位，从未真正断电）。下一步是一次真正的断电重启（长按电源 15 秒），再跑同一配置验证。

### 112.4 顺带修正与工具

- `VK_LOADER_DEBUG` 走 stderr，而服务进程没有 stderr ⇒ 探针改为**加载 `vulkan-1.dll` 之前**把进程 stdout/stderr 指向 `C:\woa-diag\vkdbg.log`；同时 rr.sh 现在每轮**删除全部探针产物**（`vkdbg.log`、`vk_alive.txt`、`vkprobe_s0..s9.txt`）——r232 我就是被上一轮留下的旧 `vkdbg.log` 骗过一次（笔误级）。
- rr.sh 新增 `SVCOFF="服务名 …"` 通用开关（任意服务批量 `Start=4`），以及 `NOAOA=1`（`PlatformAoAcOverride=0`）。
- `config.dmg`（原目录）与 `config.newbad`（cfgstage 重建版）都留在 `System32\` 下，前者是当前生效的目录。

## §113 重装 26300.9457：QEMU 全流程打通（真机截图 + QEMU 日志）

### 113.1 为什么会走到重装

r232–r254 的 8–23 秒复位最终定性为「脏卷 → `fsck.ntfs -d` 清空 `$LogFile` → hive 更新丢失 → `0xC0000102`」（见 §112 与摘要）。用户决定**全盘重来，数据不要，Windows 重装**，并选定**方案 C：用最新镜像**。

**版本事实（确认）**
- 原系统：24H2 `26100.4349`，`BuildLabEx 26100.1.ge_release.240331-1435`
- 用户下载的 ISO：`Windows11_ChinaOnly_arm64_professional_zh-cn_26300_9457.iso`，8.1 GB，Edition `ProfessionalCountrySpecific`，zh-CN，单 index，151 222 文件 / 29.0 GB
- QEMU 装好后的桌面水印：**「测试模式 / Windows 11 专业中文版 / Build 26100.ge_release.240331-1435」** —— `BuildLabEx` 基线的 26100 是 24H2/25H2 系列的**基线分支号**，`26200`/`26300` 都是它的 enablement 增量，所以水印显示 26100 属正常，不能据此判定「装成了 24H2」。

### 113.2 关键坑 1：这张 ISO 的 WinPE(26100) 装不了它的 install.wim(26300)

真机（QEMU 屏幕，DISM 原文）：
```
部署映像服务和管理工具
版本: 10.0.26100.8972
错误: 0x80004002
不支持此接口        ← E_NOINTERFACE
```
四条命令**全部**同码：`/Get-Drivers`、`/Add-Driver`（单 INF）、`/Add-Driver /Recurse`、`/Apply-Unattend`。盘符本身正确（`ESP=C: WIN=E: DRV=C:\qc8350-drivers UNATT=C:\unattend.xml`），且 `/Get-Drivers` 连 scratch 和盘符都不需要 ⇒ **不是路径、不是驱动、不是权限**，而是 boot.wim 的 DISM 无法对 26300 的离线映像建立服务会话。

结论：**ISO 内部 boot.wim 与 install.wim 版本不一致**（微软这张 China-Only 镜像自带的问题）。凡「WinPE + DISM 离线注入」的方案在这张镜像上全线不可用。

**绕开**：改用**运行时**手段
- `xcopy` 把 40 个 INF 整棵搬进目标盘
- 放 `Windows\Setup\Scripts\SetupComplete.cmd`，由 Windows 自己在 OOBE 收尾时执行 `pnputil`
- `unattend.xml` 同时放 `Panther\` 与 `System32\Sysprep\`（这两条不经过 DISM）

### 113.3 关键坑 2：pass 2 掉 EFI Shell = NVRAM 残留

`BdsDxe: starting Boot0004 "EFI Internal Shell"`，前三个启动项连 `loading` 都不打印。原因：pass 2 复用了 pass 1 写过的 `efivars.fd`，里面 `Boot0001` 指向已被删除的 `WINPE0` 盘。

**修法**：pass 2 用**全新** `efivars2.fd` + 目标盘 `bootindex=1`，BDS 重新枚举后自己建项：
```
BdsDxe: starting Boot0001 "UEFI QEMU NVMe Ctrl ODIN2 1" ...
BdsDxe: starting Boot0003 "Windows Boot Manager" from HD(1,GPT,15AC4F7E-...)/\EFI\Microsoft\Boot\bootmgfw.efi
```
（`Boot0003` 是 Windows 自己回写的，说明 bootmgr 真的跑起来了。）

### 113.4 关键坑 3：驱动签名弹框会卡死无人值守

三次 pass 2 之后，屏幕停在：
```
Windows 安全中心
Windows 无法验证此驱动程序软件的发布者
  不安装此驱动程序软件(N)
  始终安装此驱动程序软件(I)
```
手机上没有任何输入设备 ⇒ 这个框等于永久阻塞。

签名链实查（`openssl pkcs7`）：
- 40 个 `.cat` 全部由**自建 PKI** 签：`Windows On Andromeda Root` → `CA` → `Production PCA 2023` → `KMCI Codesigning (gustave.monce@outlook.com)`
- 而 `.sys` 本身是**真 Qualcomm / DigiCert** 签名（`CN=QUALCOMM Inc.`，DigiCert Trusted G4）
- 仓库里只有 leaf/CA/PCA 三张（`out/cer/woa_0..2.cer`），**根证书不存在于任何 .cat**，无法建立完整信任链 ⇒ 该弹框无法靠导证书消除

**最终做法**：`pnputil` 改为**只入库不安装**（`/add-driver /subdirs`，不带 `/install`）+ `/scan-devices`。入库不弹 UI。结果：**无弹框，直接进桌面**。

### 113.5 关键坑 4：`pnputil` 拒绝遍历 `C:\Windows` 子树

`install.log`（GB18030）原文：
```
正在跳过遍历内部系统目录的操作: C:\Windows\INF
正在跳过遍历内部系统目录的操作: C:\Windows\security
正在跳过遍历内部系统目录的操作: C:\Windows\System32
正在跳过遍历内部系统目录的操作: C:\Windows\SysWOW64
正在跳过遍历内部系统目录的操作: C:\Windows\WinSxS
驱动程序包总数:  0
已添加驱动程序包数: 0
PNPUTIL_RC=0
SCAN_RC=0
```
**`RC=0` 但一个包都没加** —— 因为我把驱动树放在了 `C:\Windows\OdinDrivers`。改成 `C:\OdinDrivers` 后重跑。（教训：`pnputil` 的返回码不能当成功判据，必须看「已添加驱动程序包数」。）

### 113.6 部署路线：为什么不是 dd

手机端实测：
```
/sys/block/sda/queue/logical_block_size = 4096
/sys/block/sda/queue/physical_block_size = 4096
```
QEMU 盘的 NTFS（7z 读出的卷头）：
```
OEM = NTFS     BytesPerSector = 0x0200 (512)   SectorsPerCluster = 8   Cluster = 4096
```
⇒ **512 字节扇区的 NTFS 卷直接 dd 到 4K 逻辑扇区的分区上，Windows 认不出卷（`0x7B`）**。

因此：**让手机自己 `mkfs.ntfs`（4096 扇区），再用 `tar` 灌文件树**。
代价（必须记账）：ACL / 安全描述符 / 部分 reparse point 丢失；WOF 压缩文件（CompactOS）无法还原。功能可用性优先。

### 113.7 7z 抽树的已知损失

`7z x` 结果：`155 325` 个文件、`17 GB`（install.wim 报 29.0 GB，其中 12.57 GB 是硬链接 ⇒ 唯一数据 16.5 GB，说明 **硬链接被正确重建**）。
`rc=2`，`59` 个 `Sub items Errors`，全部是同一类：
```
ERROR: Incorrect reparse stream : ...:WofCompressedData
```
即 **WOF 压缩（CompactOS）文件**。逐条核对：**没有一个落在 `System32`、`.sys`、`.dll`**（受害文件是 `Windows/Logs/CBS/container.etl`、`WindowsApps/Microsoft.WidgetsPlatformRuntime` 的清单、OneDrive 的 html/svg）。影响面小，但要记着。
另有 `WARNING = There are lost files`（卷不干净，因为我两次 kill 掉 QEMU）。

### 113.8 成功判据（本轮已达成）

真机证据（QEMU 截屏 `win25-work/p2/02.png`，可重新生成）：
- 桌面 + 任务栏 + 搜索框 + Edge + 回收站
- 右下角时钟 `18:07 2026/12/13`
- 右下角水印 **「测试模式 Windows 11 专业中文版」** ⇒ `testsigning on` 生效
- **无 OOBE 卡页、无驱动签名弹框** ⇒ `unattend.xml` 的 `SkipMachineOOBE/SkipUserOOBE` + `AutoLogon` 全部生效
- 树内 `Users/MIX4/NTUSER.DAT` 存在 ⇒ OOBE 真的建了账号

### 113.9 新增/修改的工具

| 文件 | 作用 |
|---|---|
| `build-win25-qemu.sh` | 7 步流水线：stage 驱动 → 取 boot.wim 造 WinPE → 生成 startnet/setupcomplete → split swm → 造 FAT32 盘 → QEMU pass1 铺盘 → pass2 首启（**全新 NVRAM** + 20 s 一帧 + `system_powerdown` 干净关机） |
| `tools/diag2.sh` | 把 DISM 输出打到虚拟屏幕、每 10 s 抓帧，用来定位 `0x80004002`（不依赖盘符/日志回写） |
| `tools/pass2-verify.sh` | 单独重跑首启并稳定截屏（`nc -w2` 写绝对路径） |
| `tools/extract_qemu_vol.py` | 解析 512 B 扇区 GPT，按偏移 dd 出 NTFS 卷（`Basic data partition off=537 919 488 size=51.00 GB`） |
| `tools/deploy_tree.sh` | 手机部署：umount → 备份 ESP → `mkfs.ntfs`(4096) → rw 挂载 → `tar` 灌树 → 校验 → umount（**ESP 不动**） |
| `tools/ppm2png.py` | QEMU PPM → PNG |

### 113.10 尚未做

1. `mkfs.ntfs` + `tar` 部署到手机（**不可逆**，需用户明示同意）
2. 用 `hivexsh` 读新 SOFTWARE 的 `CurrentBuild/UBR` 做最终版本复核
3. 部署后：装 GPU 定制层（`ROOT\Q2qGpu`、`Q2qA660Pnp`、Turnip ICD、Khronos 注册键）、`odinlab.sys`、探针
4. 重建 `BASEIMG`/`SOFTIMG`（否则 `rr.sh` 会推 24H2 的旧 hive，把新系统毁掉）
5. 改掉「每轮 bugcheck 收尾」→ `shutdown /r /t N`（否则脏卷→`fsck -d` 的环会复发）

---

## §114 版本复核 / 显示缓存清理 / ESP-BCD 预检（2026-12-14 02:2x）

### 114.1 版本最终复核（真机证据：新系统 SOFTWARE hive）

离线读 `/tmp/qemu25/Windows/System32/config/SOFTWARE`：

| 值 | 内容 |
|---|---|
| `CurrentBuild` | `26300` |
| `UBR` | `0x24f1` = **9457** |
| `DisplayVersion` | `26H2` |
| `ProductName` | `Windows 10 Pro China Only`（微软遗留字符串，勿误判） |
| `BuildLabEx` | `26100.1.arm64fre.ge_release.240331-1435` |

⇒ **确认 26300.9457 / 26H2，是当前最新分支**。桌面水印上的 `Build 26100.ge_release` 只是基线标签，26200/26300 都是 26100 的 enablement 增量。

### 114.2 显示分辨率缓存已清（用户本轮要求）

`tools/clear_display_cache.sh` 对 `ControlSet001\Control\GraphicsDrivers` 执行 `hiveset delkey`。事后用 `hivexsh` 独立复核 `ls` 输出：

```
AdditionalModeLists
BlockList
DCI
MonitorDataStore      <- 保留（0 子键，纯别名表）
UseNewKey
```

`Configuration`、`Connectivity`、`ScaleFactors` **均已不存在**（`cd Configuration` → `subkey 'Configuration' not found`）。这一步保证新系统在手机上首次枚举显示设备时不会拿 QEMU 虚拟屏的分辨率/EDID 缓存去匹配真实 DSI 面板。

### 114.3 ESP/BCD 预检（只读，真机证据）

把手机 ESP 整块拉下来：`dd if=/dev/block/by-name/esp` → 512 MiB，md5 `f439739b9c8cb62462d4c94846806a66`。
ESP 是 **FAT32 但 `Bytes/sector = 4096`** ⇒ macOS 挂不上（`hdiutil: 无可装载的文件系统`），改用 `7z l` / `7z x` 读，`hivexsh` 读 BCD。结论：

- `{bootmgr}` 的 device = `106068cb-7207-3b4d-8b0a-9d4ef99180b5` → 正是 **esp 分区 GPT GUID** `cb686010-0772-4d3b-8b0a-9d4ef99180b5` ✓
- `{default}` = `{fed11cd5-eb68-11f1-8c8f-b386aeadab92}`，名称 `Windows 11`，`path = \Windows\system32\winload.efi` ✓
- 该条目的 device 指向 GPT 分区 GUID `d88c9f5e-095f-4b54-914b-c539c1b7b126`（磁盘 GUID `403d613c-2aec-7366-1d88-4a298d672cf4`）
- 从手机 `/dev/block/sda` 解析 GPT（4096 LBA）：`part 35 'win' guid d88c9f5e-095f-4b54-914b-c539c1b7b126, LBA 7292928..61844474, 208.10 GiB` ⇒ **完全对上** ✓
- `part 34 'esp' guid cb686010-...` ✓

⇒ `mkfs.ntfs` 只重写文件系统、不动 GPT ⇒ **BCD 里按分区 GUID 的寻址在重装后依然有效**，不需要 `bcdboot` 重做。

### 114.4 现有 win 分区扇区尺寸（真机证据）

`dd` 出 sda35 的 NTFS 引导扇区：`OEM=NTFS`、`BytesPerSector=4096`、`SectorsPerCluster=1`（簇 4096）、`TotalSectors=54 551 546`（× 4096 = 208 GiB）。
⇒ 手机上的 `mkfs.ntfs`（mkntfs v2022.5.17）按设备逻辑扇区自动选 4096，与旧卷一致，**不会退化成 512**。这条是 §113.6「必须让手机自己 mkfs」的直接依据，现已有实测背书。

### 114.5 新的已知风险：ESP 上的 bootmgfw 是旧的

| 位置 | 文件 | 大小 | 日期 |
|---|---|---|---|
| 手机 ESP | `\EFI\Microsoft\Boot\bootmgfw.efi` | 2 647 480 | 2025-06-07 |
| 新系统树 | `Windows\Boot\EFI\bootmgfw.efi` | 3 120 648 | 2026-09-14 |

旧 bootmgr 加载新 `winload.efi`（3 190 032 B，26300）**通常可行但非保证**；失败表现为 `0xc0000001` 或无输出。
按「每轮只改一个变量」原则：**第一轮不动 ESP**，若卡在 bootmgr 阶段再把 `bootmgfw.efi` + `boot.stl` 刷进 ESP（ESP 已有整块备份，可完全回滚）。

### 114.6 待办（更新 §113.10）

- [x] 版本复核 → 26300.9457 / 26H2
- [x] 清显示分辨率缓存
- [x] ESP/BCD 预检（只读）
- [ ] `mkfs.ntfs` + `tar` 灌树到手机（**不可逆，等用户「可以」**）
- [ ] 手机首启验证
- [ ] 补驱动入库（`pnputil /add-driver C:\OdinDrivers /subdirs`，看「已添加驱动程序包数」应为 40）
- [ ] 重打 GPU 定制层 / 重建 `BASEIMG`/`SOFTIMG`

---

## §115 部署到手机 win 分区（2026-12-14 02:24–03:20，已完成 + 已校验）

### 115.1 执行过程（真机日志）

| 时间 | 事件 |
|---|---|
| 02:24:05 | `tools/deploy_tree.sh` 启动；preflight `tree=17G / 154 846 files / AppleDouble 0` |
| 02:24:0x | `umount /mnt/win` → `WIN_UNMOUNTED` |
| 02:24:0x | **`mkfs.ntfs -Q -F -L Windows /dev/block/by-name/win`** → `Cluster size has been automatically set to 4096 bytes.` / `mkntfs completed successfully` |
| 02:24:2x | 新卷引导扇区复核：`od -j11 -N2` → `0 16`（LE `0x1000` = **4096**）✓ |
| 02:24:3x | `mount.ntfs` rw → `RW_OK`，开始 `tar` 灌包 |
| 02:25–02:26 | 前 2 分钟只落 2 233 文件 / 1 494 MB |
| **02:26:2x** | **发现 `tar: can't link ... -> '././@LongHardLink': No such file or directory`，累计 5 506 次** ⇒ 停 |
| 02:36:2x | 换 GNU tar 重来 |

### 115.2 失败原因：bsdtar 的私有长名硬链接约定

macOS `/usr/bin/tar` 是 **bsdtar**。遇到硬链接目标路径超过 100 字节时，它不写字面目标名，而是写一个占位符 `././@LongHardLink`，把真名放到**紧随其后的扩展头**里（libarchive 私有扩展）。
手机上的 **toybox tar** 不认这个扩展头 ⇒ 它老老实实去 `link()` 一个叫 `././@LongHardLink` 的文件 ⇒ `ENOENT`。

受害范围：**全部落在 `Windows\WinSxS\Manifests`**（那儿的清单文件名本来就 100+ 字符，而且 WinSxS 里大量文件互为硬链接）。`System32`、`.sys`、`.dll` 一个都没受影响 —— 但 WinSxS 缺 5 506 个清单会直接毁掉组件服务（CBS）/ 更新能力，不能将就。

**修复**：装 GNU tar（`brew install gnu-tar` → `/opt/homebrew/bin/gtar 1.35`），并用
```
gtar --format=gnu --hard-dereference --numeric-owner --exclude='._*' --exclude='.DS_Store'
```
`--hard-dereference` 是关键取舍：**每个路径都带自己的数据**，彻底不依赖解包端的链接语义（GNU 的 `././@LongLink` + `L`/`K` 头本来也是标准，但 toybox 对 `K`（长链接名）的支持不可靠）。代价：传输量从 17 GB 涨到 29.5 GB，多花 20 分钟；收益：**树可证明完整**。

### 115.3 灌包结果（真机日志，03:18 校验）

```
local  : 154 846 files,  17G
device : 154 846 files, 29496 MB
ntoskrnl.exe md5  local 8da49a4382c9195aac44b9d6bd6e9f60
                  device 8da49a4382c9195aac44b9d6bd6e9f60   ← 完全一致
Windows/WinSxS/Manifests : 31 006 项
```

关键文件（设备端 `ls -l`）：
```
736     Windows/Setup/Scripts/SetupComplete.cmd
76808192 Windows/System32/config/SOFTWARE
 8650752 Windows/System32/config/SYSTEM      (18:21，已含显示缓存清理)
11582496 Windows/System32/ntoskrnl.exe
 3190032 Windows/System32/winload.efi
```
唯一失败项：`./Documents and Settings`（Windows 遗留 junction，绝对路径，跨 FUSE 无法重建；**Windows 启动不需要它**）。

`sync` + `umount` → `UNMOUNTED`；再以 **ro** 重新挂载、`find -type f` 重数 = **154 846** ✓（即落盘后重新打开文件系统依然完整）。

### 115.4 两个已知残留（无害，记档）

1. **卷根的 `[SYSTEM]` 目录（424 MB）**：7z 把 NTFS 元文件 `$AttrDef`/`$Bitmap`/`$LogFile`/`$BadClus`… 暴露成一个叫 `[SYSTEM]` 的目录，我把它当普通目录一起灌进卷里了。Windows 不看这个路径，纯占空间，后面可 `rm -rf` 回收。
2. `DumpStack.log.tmp`、`$Recycle.Bin`、`System Volume Information` 都是从 QEMU 系统树带过来的，Windows 会自己重建/忽略。

### 115.5 我的操作失误（本轮两次）

1. **`pkill -f "chown -R 0:0 /mnt/win"` 把自己的 adb 通道打死了** ⇒ `deploy_tree.sh` 收到 143 提前退出（当时已过 `[4/5]` 校验，只差 `umount`）。手工补 `sync` + `umount` 完成。
2. 紧接着 `pkill -9 -f "chown -R"` 又匹配到**我自己那条 shell 命令行**（命令里含该字符串）⇒ 自杀，rc=137。改用 `pkill -9 -x chown`（精确匹配进程名）才成功。

教训：`pkill -f` 的模式会匹配到发起者自己；杀进程用 `-x` 精确名，或先 `ps` 拿 PID。

另外：`chown -R 0:0 /mnt/win` 本身就是**无效操作** —— `mount.ntfs` 挂了 `user_id=0,group_id=0`，所有文件本来就显示 `root root`。这一步只是白白 stat 15 万文件。下一步把它从脚本里删掉。

### 115.6 引导可行性预检（重要，真机 + 旧 hive 证据）

**好消息：BCD 不需要重做。** `mkfs.ntfs` 只重写文件系统、不动 GPT，而 BCD 用**分区 GUID** 寻址：
- `{default}`.device = `d88c9f5e-095f-4b54-914b-c539c1b7b126`
- 手机 GPT part 35 `'win'` 的 GUID = `d88c9f5e-095f-4b54-914b-c539c1b7b126` ✓
- `path = \Windows\system32\winload.efi`，该文件在卷上 ✓

**风险：QEMU 装的系统没有 UFS 存储设备的 devnode。** 新 `SYSTEM` hive 里：
- `Services\storufs` 存在，`Start=0`（boot-start）、`ImagePath=System32\drivers\storufs.sys` ✓
- `System32\drivers\storufs.sys` + `DriverStore\FileRepository\storufs.inf_arm64_716a7b5d640d6f22` 都在 ✓（Win11 内置 UFS 驱动）
- `storufs.inf` 匹配 `ACPI\QCOM24A5`（Qualcomm UFS 主机控制器）以及通用 `ACPI\CC_010901`
- **但 `Enum\ACPI\QCOM24A5` 不存在**（QEMU 里是 SCSI/NVMe），`CriticalDeviceDatabase` 也不存在

对照旧（24H2，在手机上真跑起来过的）hive `/tmp/SYSTEM.now.hive`：
- `Enum\ACPI\QCOM24A5\0` **存在**：`Service=storufs`、`ClassGUID={4d36e97b-…}`、`Driver={4d36e97b-…}\0002`、`HardwareID=ACPI\VEN_QCOM&DEV_24A5&SUBSYS_MTP08350 / ACPI\QCOM24A5 / *QCOM24A5`
- **旧 hive 里同样没有 `CriticalDeviceDatabase`** ⇒ 这个机制在 26300 上不靠 CDDB，不是我们漏了什么
- 本机 UFS 的 ACPI HID 确认是 **`QCOM24A5`**（不是猜测）

判断：现代 Windows 在一次「换硬件首启」时应当能在引导早期由 `acpi.sys` 重新枚举并绑定 `storufs`（`Start=0` 的驱动由 `winload` 预加载，不依赖 DriverStore 会话）。**但这是代码推断，未在本机验证过**。

**若首启 `0x7B INACCESSIBLE_BOOT_DEVICE`，第 2 轮方案（已备好、不再现查）**：离线把旧 hive 的 `Enum\ACPI\QCOM24A5`（含 `\0` 的全部值）+ `Control\Class\{4d36e97b-e325-11ce-bfc1-08002be10318}\0002` 克隆进新 hive（`hivexregedit --export` / `--merge`），让内核不查 DriverStore 也能建 devnode。

### 115.7 部署后待办

- [ ] 手机首启验证（**下一步**）
- [ ] 删掉卷根 `[SYSTEM]`（回收 424 MB）
- [ ] `pnputil /add-driver C:\OdinDrivers /subdirs`（看「已添加驱动程序包数」应为 40）
- [ ] 重打 GPU 定制层 + 重建 `BASEIMG`/`SOFTIMG`

---

## §116 首启进桌面（里程碑）/ 无驱动 / 脏卷踩坑 0x24 / 重灌（2026-12-14 03:22–）

### 116.1 里程碑：移植成功，手机首启直接进桌面（真机，用户目视确认）

点火 03:22:09 → 03:22:17 fastboot 消失 → 用户确认**到桌面了**。

这是本轮最重要的结论：**QEMU 装好、OOBE 完成的 26300.9457 树，用 `mkfs.ntfs`+`tar` 搬到手机 UFS 上，能直接启动到桌面。**

它同时回答了 §115.6 里那个悬着的风险 —— 「QEMU 装的系统没有 UFS devnode，会不会 `0x7B`」：
**不会。** 首启后的 SYSTEM hive 里出现了 `Enum\ACPI\QCOM24A5`（`hivexsh` 读 `/tmp/SYSTEM.odinstage.hive` 实测），
即 Windows 在引导早期自己重新枚举 ACPI、把内置 `storufs` 绑到了 UFS 主机控制器上。
⇒ 那次「没有 devnode 就起不来」的担心不成立，**不需要离线克隆 Enum 条目**。

### 116.2 但是：一个驱动都没有，USB 也没枚举

用户观察「什么驱动都没有」。host 侧核实（`ioreg -p IOUSB`）：USB 树上只有 hub 和一个 Philips 接收器，
**没有小米/高通设备** ⇒ 没有 adb。
与 §113 的结论一致：40 个平台 INF 在 SetupComplete 里 `pnputil` 返回「已添加 0 个包 / RC=5」，
所以 DriverStore 里只有 Windows 内置驱动 + 我们自己塞的 `C:\OdinDrivers` 目录。

⇒ 无法从 host 侧驱动它，只能**离线注入一个开机自动运行的服务**。

### 116.3 OdinStage：离线注入的开机服务（已实现并预注入进树）

`payload/OdinStage.cmd` + `HKLM\SYSTEM\CurrentControlSet\Services\OdinStage`：

| 值 | 内容 |
|---|---|
| `Type` | `0x10`（own-process service） |
| `Start` | `2`（boot 时自动） |
| `ErrorControl` | `1`（失败不会 bugcheck） |
| `ImagePath` | `%SystemRoot%\System32\cmd.exe /c C:\OdinStage.cmd` |
| `ObjectName` | `LocalSystem` |

脚本做四件事并以 `shutdown /r /f /t 45` 收尾（**干净重启**，避免脏卷）：
1. `pnputil /enum-drivers` 前后计数
2. `pnputil /add-driver C:\OdinDrivers\*.inf /subdirs` —— **只入库不绑设备**
3. `pnputil /enum-devices /problem`、`/connected /ids`、`/class Display`、`driverquery` 全量落盘
4. `bcdedit /set testsigning on` —— 40 个 `.cat` 是自建 PKI 签的，不开测试签名下一轮装不上
5. 把自身 `Start` 改成 `4`（一次性）

日志：`C:\OdinStage.log` + `C:\Odin{Problem,Devices,Display,DriverQuery,Drivers.before/after}.txt`。

> 注：这轮我故意打包三件事（新服务 / 驱动入库 / 开测试签名），理由：入库是惰性的、测试签名只是放宽校验，
> 两者都不可能改变引导行为。真正会绑设备的 `pnputil /scan-devices` 留到下一轮单独做。

### 116.4 踩坑：`fsck.ntfs -d` 把卷搞坏 → bugcheck 0x24 NTFS_FILE_SYSTEM

用户长按电源硬关机后，卷带脏标志，`ntfs-3g` 拒绝 rw：

```
The disk contains an unclean file system (0, 0).
Metadata kept in Windows cache, refused to mount.
Falling back to read-only mount because the NTFS partition is in an unsafe state.
```

`mount.ntfs -o force` 对这个版本**无效**（仍回落到 ro）。设备上没有 `ntfsfix`，但**有 `fsck.ntfs`**（ntfs-3g 包里的 ntfsfix，
`-d` = clear dirty，`-n` = 干跑）。

- `fsck.ntfs -n` 干跑很干净：`$MFT and $MFTMirr completed successfully`、备份引导扇区 OK、卷 3.1
- 于是跑了 `fsck.ntfs -d`，输出里有一行关键：
  ```
  Going to empty the journal ($LogFile)... OK
  ```
- 之后 rw 挂载成功、注入成功（SYSTEM hive md5 一致）、干净 umount
- **点火后立刻 bugcheck 0x24（NTFS_FILE_SYSTEM）**，手机自动重启回 recovery

⇒ **ntfsfix 清空 `$LogFile` 之后，Windows 的 NTFS 判断卷元数据不一致，直接 0x24。**
这正是账本早前记过的「脏卷 → `fsck -d` 清 journal → 引导失败」那条环，这次以 0x24 的形式复现。

**结论（新规则）**：
1. **绝不**在这块卷上跑 `fsck.ntfs -d` / `ntfsfix`。脏了就重灌（`tools/reflash.sh`，30 min，可证明干净）。
2. 让 Windows 自己干净关机：所有注入脚本都用 `shutdown /r /f /t N` 收尾，不要硬断电。
3. 如果已经脏了又必须写文件，只能走「重灌」这一条路（`mkfs` 会重置一切，脏标志自然消失）。

### 116.5 重灌方案：payload 预注入到本地树

不再「重灌完再想办法往里写」，而是把 payload 打进 `/tmp/qemu25`：

```
cp /tmp/SYSTEM.odinstage.hive  /tmp/qemu25/Windows/System32/config/SYSTEM
rm  /tmp/qemu25/Windows/System32/config/SYSTEM.LOG1  SYSTEM.LOG2   # QEMU 的旧日志会污染新 hive
cp  payload/OdinStage.cmd      /tmp/qemu25/OdinStage.cmd
```

选的 hive 是**首启之后**从手机拉下来的那份 —— 它已经含 `Enum\ACPI\QCOM24A5` 等真实 devnode，
比 QEMU 原始 hive 更贴近这台机器。树内文件数因此从 154 846 变成 **154 845**（−2 个 LOG，+1 个 OdinStage.cmd）。

`tools/reflash.sh`（新）：umount → `mkfs.ntfs` → rw 挂载 → GNU tar `--hard-dereference` 灌树 → 校验 md5 → umount。
全程不碰 ntfsfix。

### 116.6 教训汇总（本轮）

| 教训 | 内容 |
|---|---|
| `pkill -f` 会打到自己 | 用 `-x` 精确匹配进程名，或先 `ps` 拿 PID |
| `chown -R` 在 `mount.ntfs`（user_id=0）上毫无意义 | 直接删掉这一步，省 20 分钟 |
| bsdtar 的 `@LongHardLink` | 必须用 GNU tar + `--hard-dereference` |
| `ntfsfix -d` 的 `empty the journal` | **致命**，见 116.4 |
| 硬断电 = 脏卷 = 无法 rw 挂载 | 一切注入脚本必须以 `shutdown /r` 收尾 |

---

## §117 无人值守架构（用户要求：后续不看着手机）

用户明确要求：「灌了之后，记得设置定时脚本关机，方便跑自动化脚本，因为后续我不会帮你看着」。

只加一个 `shutdown` 定时器不够 —— 需要覆盖「卡死」和「脏卷」两种情况。最终设计如下。

### 117.1 为什么不用服务（重要）

第一版用的是 `Services\OdinStage`（`Start=2`）。**这个方案有一个致命缺陷**：
`ImagePath = cmd.exe /c C:\OdinStage.cmd` 的进程**不会调用 `StartServiceCtrlDispatcher`**，
SCM 等 ~30 s 收不到上报就判服务启动失败并**终止该进程**。几十秒就把我们的脚本杀了，
根本跑不完 `pnputil`。

（这条在第一次注入时就埋下了，只是那轮先在 NTFS 上 0x24 挂了，没机会暴露。）

**改用 `Winlogon\Userinit`**：
```
HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon\Userinit
  = C:\Windows\system32\userinit.exe,C:\Windows\System32\cmd.exe /c C:\OdinStage.cmd
```
`userinit` 由 winlogon 以 **SYSTEM** 身份启动，没有 SCM 那 30 秒限制。原值 `...userinit.exe,`（带尾逗号）保留在前。

### 117.2 队列 + 信箱（让「换 payload」不需要碰卷）

`C:\OdinStage.cmd`（SYSTEM，每次登录跑一次）的契约：

1. **把 ESP 信箱里的 payload 收进来**：`mountvol S: /s` 挂系统分区（ESP）到 `S:`，
   `copy S:\OdinQueue\*.cmd C:\OdinQueue\` 然后删掉源文件
2. 按文件名顺序 `call` 执行 `C:\OdinQueue\*.cmd`，跑完 `move` 到 `C:\OdinQueue\done\`
3. **无条件 `shutdown /r /f /t 20`** —— `boot_a` 是 TWRP，重启自动落到 recovery，adb 可用
4. 并行 `start /b` 一个 `OdinWatchdog.cmd`

**为什么用 ESP 当信箱**：ESP 是 FAT32，**永远没有脏标志、永远可写**。
NTFS 卷一旦因为 bugcheck 变脏，`ntfs-3g` 就拒绝 rw 挂载（见 §116.4），
这时候主机没法往 `C:\OdinQueue\` 放东西；但 ESP 照写不误。信箱就是脏卷时的旁路。

### 117.3 看门狗（防卡死）

`C:\OdinWatchdog.cmd`：
```
set MIN=15                       (可由 C:\OdinWatchdog.min 覆盖)
ping -n MIN*60 127.0.0.1 >nul    (不用 timeout：无控制台的进程没有 stdin，timeout 会拒跑)
shutdown /r /f /t 0
```
主脚本正常跑完会先重启，看门狗就随之消失；只有 payload 卡住（弹框、驱动装死、死循环）时它才生效。
⇒ **任何一轮最多 15 分钟就会回到 recovery**，不需要人。

### 117.4 顺手堵掉「蓝屏卡在 collecting 0%」

历史问题：`CrashDumpEnabled=3` 时蓝屏写转储卡在 `0%`，机器永不重启，自动化就断了。

- 离线预置：`ControlSet001\Control\Session Manager\CrashControl`
  `CrashDumpEnabled = 0`（完全不写转储）、`AutoReboot = 1`
- 每次开机 `OdinStage.cmd` 再 `reg add` 一遍（幂等，防止被系统改回）

⇒ 蓝屏 = 立刻硬重启 = 落回 recovery = 自动化继续。

### 117.5 主机侧：`tools/round.sh`

| 子命令 | 作用 |
|---|---|
| `round.sh state` | 手机在哪（recovery / fastboot / none） |
| `round.sh push <a.cmd ...>` | 把 payload 塞进 ESP 信箱 `S:\OdinQueue`（挂 vfat → push → sync → umount） |
| `round.sh fire` | `adb reboot bootloader` → `fastboot set_active a` → `fastboot boot UEFI` → **轮询等它自己回 recovery**（默认 1500 s） |
| `round.sh pull` | 挂 win（先 rw，失败退 ro）→ 拉 `OdinStage.log` 等 8 个文件到 `out/rounds/<stamp>/` |
| `round.sh run <a.cmd ...>` | push + fire + pull 一条龙 |

一轮完整闭环 = `round.sh run payload/queue/00X-xxx.cmd`，全程无人。

### 117.6 本轮写入树的最终状态

| 路径 | 内容 |
|---|---|
| `C:\OdinStage.cmd` | 队列 + 信箱 + 无条件重启 |
| `C:\OdinWatchdog.cmd` | 15 分钟兜底重启 |
| `C:\OdinWatchdog.min` | `15` |
| `C:\OdinQueue\001-stage-drivers.cmd` | 第一轮 payload：入库 40 个 INF + 开 testsigning + 落诊断 |
| `SYSTEM` hive | 删掉 `Services\OdinStage`；新建 `CrashControl`（0 / 1） |
| `SOFTWARE` hive | `Winlogon\Userinit` 挂上 `OdinStage.cmd` |

两个 hive 的 `*.LOG1`/`*.LOG2` 都删了（QEMU 的旧日志会污染被替换的 hive）。树内文件数回到 **154 846**。

---

## §118 签名链：从「权限」到「根证书缺失」到「我们自己的 PKI」

这一节覆盖 `04:12` → `04:49` 的六轮。结论先写：**40 个 INF 全部入库成功（oem1..oem40），但没有一个设备因此变好**。原因不在驱动，在 ACPI 资源冲突。

### 118.1 第一轮（`04:12:15`）真机：Userinit 拿不到提权

```
whoami → desktop-1libsvh\mix4
pnputil /add-driver → 无法添加驱动程序包: 拒绝访问。   (40/40)
BCDEDIT_TS_RC=1
```

`Winlogon\Userinit` 由 winlogon 拉起，但**以登录用户令牌运行**；`EnableLUA=1` + `ConsentPromptBehaviorAdmin=5` 时只有过滤令牌（中等完整性）⇒ 一切写操作 denied。

### 118.2 第二轮（`04:13:33`）真机：提权已解决，卡在签名弹框

```
Mandatory Label\High Mandatory Level      ← 完整令牌
BUILTIN\Administrators  已启用
ELEVATION=YES
BCDEDIT_TS_RC=0
PNPUTIL 卡在第 1 个 INF: BASE_MINIMAL\SOC\ACPI\qcabd.inf
```

`EnableLUA=0` 生效。但 `bcdedit /set testsigning on` 只写 BCD、**同一次开机内不生效**，自签 `.cat` 触发「Windows 无法验证这个驱动程序软件的发布者」，而 MIX4 没有触控 ⇒ 无人可点。

**并且这不是「等弹框」**：整机在签名校验失败后约 1 秒**硬冻结**，15 分钟内看门狗一行日志都没写（全文 `WATCHDOG` 计数 = 0）。用户在 `04:37:15` 长按电源。

### 118.3 决定性证据：`setupapi.dev.log`

卷上直接读（`mount.ntfs -o ro`，不碰脏标记）：

```
>>> [Driver Install - C:\OdinDrivers\BASE_MINIMAL\SOC\ACPI\qcabd.inf]
     sig: Driver package catalog is valid.
     sig: {_VERIFY_FILE_SIGNATURE} Key = qcabd.inf
!    sig: Error 0x800b0109: chain terminated in a root certificate which is not trusted
!    sig: Error 0x800b010a: chain could not be built to a trusted root authority
```

`certs/woa-ca.cer` 的 subject 是 `CN=Windows On Andromeda CA`，issuer 才是 `CN=Windows On Andromeda Root`——**它是中间证书，不是根**。上一轮把它当根装进 Root 存储，`CERT_ROOT_RC=0` 只是「添加成功」，链根本到不了顶。那张自签根**不在我们持有的任何地方**：369 个 `.cat` 全扫，每张只带 叶子 / PCA2023 / CA 三张。

### 118.4 第四轮 = 反面教材：`certutil -verify` 返回 0 但链是坏的

闸门写成 `certutil -verify ... ; if errorlevel 1 skip`，结果它**打印了 `CERT_E_CHAINING` 却 `exit 0`**，闸门放行，白烧一轮 + 一次硬重置。改成文本判定：

```
findstr /i /c:"0x800b" /c:"Missing Issuer" C:\OdinChain.txt >nul
if not errorlevel 1 goto chain_bad
```

同轮还撞上第二堵墙：证书 `NotBefore = 2026/12/14 04:39`（主机当前时间），而**手机 RTC 慢约 10 小时**（它认为 `2026/12/13 18:23`）⇒ 链引擎判 `CERT_TRUST_IS_NOT_TIME_VALID` / `0x800b0101 CERT_E_EXPIRED`。闸门这次按设计拦住，`pnputil` 一次没被调用，所以没有冻结。代价是一轮 77 秒的空跑。

### 118.5 我们的 PKI（`tools/make_pki.sh`）

- `Odin Bringup Root CA`（自签，CA:TRUE，`2020-01-01 → 2045-01-01`）
- `Odin Bringup Code Signing`（CA:FALSE，EKU = `codeSigning` + `1.3.6.1.4.1.311.61.1.1` 内核模式）
- 用 `openssl ca -startdate 200101000000Z -enddate 450101000000Z` **故意回签 2020 年**，绕开手机 RTC 偏差
- 用 `osslsigncode 2.16 sign -certs pki/chain.pem -key pki/leaf.key` **只替换 40 个 `.cat` 的签名块**
- **CTL 一字节不动**：40/40 与原文件逐字节比对通过（member 哈希继续有效，INF/SYS 不用碰）
- 本地 `osslsigncode verify -CAfile pki/root.pem` 40/40 通过

### 118.6 第五轮（`04:41:58`）真机：入库成功

```
Root "受信任的根证书颁发机构" 证书 "Odin Bringup Root CA" 添加到存储。  CERT_ROOT_RC=0
TrustedPublisher 证书 "Odin Bringup Code Signing" 添加到存储。          CERT_LEAF_RC=0
CHAIN_GATE=OK
已成功添加驱动程序程序包。  发布名称: oem40.inf
RC=0 QcXhciFilter8350.inf
003R END @ 18:25:29.95   （入库 49 秒，无弹框、无冻结）
```

`DriverStore`：**12 行 → 41 个包**（原有 `oem0.inf` 打印机 + `oem1..oem40`）。往返 122 秒，干净重启。

### 118.7 第六轮（`04:44:34`）真机：`pnputil /scan-devices` 扫了，但设备一个没变好

```
testsigning  Yes
baseline problem devices: 313 行 / 34 个设备
pnputil /scan-devices → 扫描完成  SCAN_RC=0
settle 20 s
after problem devices: 313 行 / 34 个设备（**md5 与 before 完全一致**）
```

`setupapi.dev.log` 显示扫描**确实尝试装**了 7 个设备（`ACPI\QCOM1A0C` = `qcgpio8350` 甚至配好了 `Start Type = 0` 服务 `qcgpio`），但结局：

| 设备 | 驱动 | 结局 |
|---|---|---|
| `ACPI\QCOM1A0A\d` / `\f` | `qckmbam8350`（BAM/DMA 总线） | **12 CM_PROB_NORMAL_CONFLICT**，状态 `0xC0000018` = `STATUS_CONFLICTING_ADDRESSES` |
| `ACPI\QCOM1AC2` | — | 12 同样资源冲突 |
| `ACPI\QCOM1A11` | `qcadc8350` | 51 `CM_PROB_WAITING_ON_DEPENDENCY` |
| `ACPI\QCOM1A96` | `qcppx8350`（PCIe PEP 插件） | 51 依赖 `ACPI\QCOM1A0C` |
| `ACPI\QCOM1A2D` | — | 10 `CM_PROB_FAILED_START` |
| `ACPI\QCOM1AE0` | — | 31 `CM_PROB_FAILED_ADD` |

另外 27 个 `ACPI\QCOM*` 是 28 `CM_PROB_FAILED_INSTALL`（状态 `0xC0000490`），它们的 HID **在 40 个 INF 里没有对应项**：本机 DSDT 暴露的 30 个 QCOM HID 中，只有 5 个（1A0A/1A11/1A2D/1AC2/1AE0）被我们的 INF 覆盖。

### 118.8 结论与判断

1. **「驱动需要权限」这一层彻底通关了**：提权 → 信任 → 入库，三步都有真机 `RC=0` 证据。
2. **平台栈起不来不是驱动问题，是 ACPI 资源分配**。`STATUS_CONFLICTING_ADDRESSES` 意味着两个 devnode 抢同一段 MMIO/IRQ，这只能改 ACPI 表（WoA UEFI 里的 DSDT/SSDT），改 INF 改不动。
3. **GPU 路线的依赖顺序被这条卡住**：`qcpil`（PIL，加载 a660 固件）依赖 SCM/TREE/PMIC/SPMI，而 SPMI/PMIC 子树正在冲突链上。

### 118.9 本轮新增的主机侧资产

| 文件 | 作用 |
|---|---|
| `pki/` | 我们的根 + 叶子 + `chain.pem`（`*_key.pem` 权限 0600） |
| `tools/make_pki.sh` | 一键重建 PKI + 重签 40 个 `.cat`（回签 2020，CTL 不动） |
| `out/cats/` | 重签后的 40 个 `.cat`（`out/cats-orig/` 是原始签名备份） |
| `payload/queue/003-trust-and-stage.cmd` | 装根 → 文本闸门 → 刷 40 个 cat → 逐个 INF 入库 |
| `payload/queue/004-scan-bind.cmd` | `taskkill` 掉 `CrossDeviceResume` → 扫描 → 前后设备快照 |

### 118.10 待办（按依赖排序）

1. 从 `setupapi.dev.log` 的 `LogConf` 段把冲突的 MMIO/IRQ 区间抓出来，判断是否能**一处 ACPI 修正解锁整棵 SPMI/PMIC/GPIO 子树**（仓库已有 `tools/dsdt_gpu_crs.py`）
2. 27 个问题 28 的设备缺 INF——先列出 HID 与已知 zeta 包对照，确定哪些是真需要的
3. `CrossDeviceResume` 那个点不掉的框：每轮 `taskkill`（已加进 004），或改名 `.exe` 永久停
4. 重打 GPU 定制层（`Q2qGpu` 根枚举手创 devnode + `odinlab.sys` + Turnip ICD）
5. 重建 `BASEIMG`/`SOFTIMG`（否则 `rr.sh` 仍推 24H2 旧 hive）

### 118.11 本轮踩过的坑（都记下来，别再犯）

| 坑 | 教训 |
|---|---|
| `fsck.ntfs -d` 清空 `$LogFile` → `0x24 NTFS_FILE_SYSTEM` | **永不在这块卷上清脏**；脏了让 Windows 自己重放日志 |
| `certutil -verify` 报错但 `exit 0` | 闸门永远不要只看返回码 |
| 把中间 CA 当根装进 Root 存储 | 装之前必须 `openssl verify -CAfile` 或看 `subject != issuer` |
| 用主机「现在」签证书 | 设备 RTC 落后 10 小时 ⇒ `CERT_E_EXPIRED`；一律回签 2020 |
| 拿 `pnputil` 的输出行数当结果 | 只看 `DriverStore` 包总数（`发布名称:` 计数） |
| `pkill -f "chown -R"` | 匹配到自己，自杀；用 `pkill -9 -x chown` |

---

## §119 ACPI 依赖链：从「设备不出现」到「GPU 驱动绑上」

时间：2026-12-14 04:58–05:18（主机），对应设备本地时间 18:2x–18:3x。
本轮起点是用户截图上那个 `CrossDeviceResume.exe 参数错误` 弹框；终点是 `ACPI\VEN_QCOM&DEV_1A36&SUBSYS_AND08350` 出现并绑上厂商 WDDM 驱动。

### 119.1 弹框本身（顺手解决）

弹框是 `C:\Windows\SystemApps\MicrosoftWindows.Client.CBS_cw5n1h2txyewy\CrossDeviceResume.exe` 报「参数错误」。它**在 Winlogon\Userinit 之后才由 shell 拉起**，所以 004/005/006 里那句一次性 `taskkill` 永远抓不到它。
处置：`payload/queue/007` 写一个 `C:\OdinQuiet.cmd` 轮询脚本（每 2 秒 `taskkill /f /im CrossDeviceResume.exe`，共 200 次），并 `schtasks /create /tn OdinQuiet /sc onlogon /ru SYSTEM /rl HIGHEST` 注册为登录任务。真机 `SCHTASKS_RC=0`。

### 119.2 决定性观测：`Enum\ACPI` 才是设备存在与否的权威

不再靠 `pnputil` 猜。TWRP 下只读挂载 C:，取 `Windows/System32/config/SYSTEM`，用 `hivexsh` 走 `ControlSet001\Enum\ACPI`：

- 当时存在的 ACPI 设备：**53 个**（含 `QCOM1A0C/1A88/1A8F/05DE/1AE4/1ADD/1AE1/1A96` 等）
- 缺的：**81 个**，其中包括 `QCOM1A17`(PEP0)、`QCOM1A09`(MMU0/1)、`QCOM05DD`(SCM0)、`QCOM1A36`(GPU0)、`QCOM1A10`(I2C)、`QCOM1A84`(GLNK)、`QCOM1A0D`(IPC0)

同时把 `Windows/System32/winevt/Logs/*.evtx` 拉到主机，用 `python-evtx` 全量搜索 `1A17|1A36|1A09|05DD`：**命中 0 次**。也就是说这些设备**没有被 ACPI 枚举器拒绝过**，而是**从未被创建**——这不是驱动问题，是 ACPI 侧。

### 119.3 依赖链能用数据说清

把运行中固件的 DSDT（`HKLM\HARDWARE\ACPI` 导出 → `iasl -d`，96,824 B）解析成「设备 → `_HID` / `_DEP`」表，再和 `Enum\ACPI` 对照：

- **53 个已存在设备，其 `_DEP` 目标 100% 都存在**（反向检查零例外）
- **81 个缺失设备里，59 个至少有一个 `_DEP` 目标也缺失**
- 递归收敛到同一个根：`MMU0/MMU1/SCM0 → PEP0 → IPCC`；`GPU0 → MMU0,MMU1,IMM0,IMM1,PEP0,PMIC,PILC,RPEN,TREE,SCM0`
- 而 **IPCC = `QCOM1AC2`**，真机状态 `12 CM_PROB_NORMAL_CONFLICT` / 状态 `0xC0000018`（`STATUS_CONFLICTING_ADDRESSES`），事件日志 411 + 1065 @10:26:17 佐证
- 判据：一个设备**依赖没启动**，它的 PDO 就不会被创建（不是「创建了但 Code 51」），这也解释了为什么事件日志里连一条相关记录都没有

### 119.4 修法：不重编译，直接改 AML 4 个字节

原打算改 `DSDT.dsl` 再 `iasl` 编译，走不通：这个 `.dsl` 是**反编译产物**，没有 `External()` 声明，`iasl` 直接报 **201 个 `Object does not exist`**（前向引用），不产 AML。

改用**二进制原地改名**：把 `Name (_DEP, ...)` 的对象名从 `_DEP` 改成 `ZDEP`。
ACPI 名字定长 4 字节，长度不变，只需重算表头校验和（第 9 字节，全表求和 ≡ 0 mod 256）。

工具：`tools/deprename.py`（列全部 `_DEP`、按包内字符串匹配、改名、修校验和）。
实测 patch 只动 **2 个字节**（`Z` + 校验和），`iasl -d` 回读确认 `Name (ZDEP, Package (One) { \_SB.IPCC })`，其余 96,822 字节逐字节相同。

两轮各改一处：
1. **PEP0** 的 `_DEP { \_SB.IPCC }` → `ZDEP`（AML offset `0x26F5`）
2. **GPU0** 的 `_DEP { 10 项 }` → `ZDEP`（offset `0xB631`）

> 注意 `PEP0` 用的是 `VarPackageOp (0x13)` 而不是 `PackageOp (0x12)`，第一版解析器漏了它，是我判断错误的直接原因。

### 119.5 真机结果（两轮，均有日志）

第 10 轮（只改 PEP0）：

| 设备 | 结果 |
|---|---|
| `ACPI\QCOM1A17` PEP0 | **已启动 / CM_PROB_NONE**（从不存在到正常） |
| `ACPI\QCOM05DD` SCM0 | **已启动**（oem27.inf） |
| `ACPI\QCOM1A09` ×2 MMU | **终于出现**，但 `31 CM_PROB_FAILED_ADD` / `0xC0000001`（oem23.inf） |
| `ACPI\QCOM1A36` GPU0 | 仍不存在（它的 `_DEP` 里有 MMU） |
| `ACPI\QCOM1AC2` IPCC | 仍 `12` / `0xC0000018`（符合预判） |

第 11 轮（再改 GPU0）：

- `ACPI\VEN_QCOM&DEV_1A36&SUBSYS_AND08350&REV_000F\0` **出现**，类 Display，**已启动**，绑定 `display.inf`（Microsoft 基本显示适配器）
- 第 12 轮装厂商包：`SurfaceDuo2_dx.inf` → **oem41.inf**、`SurfaceDuo2_dxext_mtp8350.inf` → **oem42.inf**，两个 `.cat` 用我们的 PKI 重签（原件在 `out/gpucats-orig/`）
- 装完设备描述变成 **Surface Duo 2 Adreno(TM) 660 GPU**，制造商 Surface，但 `EvtDeviceAdd` 返回 `0xC0000001` → `31 CM_PROB_FAILED_ADD`

### 119.6 新的、更下游的阻塞点

对两个 KMD 做 UTF-16 字符串扫描（`\Device\` 命名对象）：

| 驱动 | 打开的对象 |
|---|---|
| `qcpep8350.sys` | **`\Device\IPCC`**、`\Device\QCOM_PEPDriver` |
| `qcdxkm8350.sys` | `\Device\QCOM_PEPDriver`、`\Device\RPEN`、`\Device\qcdispproxy`、`\Device\panel driver` |

真机对应关系：

- `qcpep` 服务 **RUNNING**（`Start=0` 引导启动），但一批 PMIC/TSENS/ADC 设备（`1A46/1A47/1A58/1A59/1A5A/1A91/1ABF/1AC0/1AC4/1AC5/1AC6/1AD6/1AD7`）绑到 `oem19.inf` 后全部 `31 / 0xC0000034`（`OBJECT_NAME_NOT_FOUND`）
- `0xC0000034` 的原因就是它要的 **`\Device\IPCC` 不存在**——IPCC 因为资源冲突起不来
- 所以：**IPCC 冲突是整条链最底下的那块石头**；不解决它，PEP 无法工作，GPU KMD 拿不到 `\Device\QCOM_PEPDriver`，`AddDevice` 必然失败

### 119.7 冲突定位的进展与下一步

- DSDT 里 IPCC 的 `_CRS` 只有 4 个中断：**261 / 262 / 263 / 900**（AML offset `0xED28`，4 个 8 字节 `0x89` 描述符 + `79 00` 结束）
- 全表静态扫描这 4 个号**各出现 1 次**，没有第二个静态声明者 ⇒ 抢资源的设备 `_CRS` 是运行时计算的（BAM/UART/I2C 一类），静态反编译看不出来
- 已禁用 `QCOM1A0A\d`、`\f` 两个 BAM 实例（它们自己也 `0xC0000018`），IPCC 冲突**依旧** ⇒ 抢的人不是它们
- 下一轮（`012-arbiter.cmd`）直接问分配器：`Get-CimInstance Win32_PnPAllocatedResource`，把每个已分配资源映射到持有它的设备，`Antecedent` 的对象路径里带 `IRQNumber=261` 这类明文，可以指名道姓

### 119.8 本轮踩的坑（新增）

| 坑 | 教训 |
|---|---|
| `iasl` 编译反编译出来的 `.dsl` | 必然 201 个前向引用错误；要么补 `External`，要么直接改 AML 二进制 |
| `_DEP` 有 `Package (0x12)` 和 `VarPackage (0x13)` 两种编码 | 解析 AML 时两种都要认，否则「PEP0 没有 _DEP」这种假结论 |
| 往 `S:\` 写探针结果 | **不可靠**：`S:\OdinBootMark.txt`、`S:\OdinEnumAcpi.txt` 一个都没落盘（`mountvol S: /s` 返回 1「目录不是空的」）。落盘可靠的是 `C:\` 上的文件（重定向结束即关闭即 flush） |
| 读 `C:\OdinStage.log` 的尾部 | 父进程 `call ... >> log` 一直持有句柄，机器硬重启时最后 20–40 秒的行全丢。**结论不要靠它，靠脚本自己写出的文件** |
| `adb push <目录> /mnt/esp/` | TWRP 下报 `remote secure_mkdirs failed: Operation not permitted`；改成主机 `tar cf` → push 单文件 → 设备上 `tar -xf` |
| 直接 `hivexsh` 打开刚掉电的 hive | 报 `bad checksum`/`hivexsh: failed`；先看表头 `seq1(0x04) != seq2(0x08)` 就是脏。只读分析可复制后把 seq2 改成 seq1（**只动副本，绝不写设备**） |
| 用时间戳跨轮次比较 | 设备 RTC 每次上电都不一样（同一晚出现过 18:2x 和 10:3x 两套本地时间），跨 boot 的 mtime 不可比 |

### 119.9 本轮新增资产

| 文件 | 作用 |
|---|---|
| `tools/deprename.py` | 列/改 AML 里的 `_DEP` 对象名 + 修 ACPI 表校验和 |
| `payload/queue/007-quiet-and-probe.cmd` | 永久压制 CrossDeviceResume + 首个 GPU 集群探针 |
| `payload/queue/008/009/010/011/012` | ESP 落盘探针 / GPU0 依赖 / 装 GPU 包 / 状态探针 / 分配器探针 |
| `out/gpucats-orig/` | `surfaceduo2_dx.cat`、`surfaceduo2_dxext_mtp8350.cat` 的厂商原件 |
| `out/uefi-odin-woa-DEBUG.img` | 含两处 `ZDEP` 的固件（`AcpiTables` FFS 里 `SEC2.2.raw` 96,828 B，`ZDEP` 计数 2） |
| ESP `odingpu.tar` | 130 MB 厂商 GPU 包（tar 单文件，绕开 adb 建目录失败） |

### 119.10 下一步（按依赖顺序）

1. 用 `Win32_PnPAllocatedResource` 指名抢占 `261/262/263/900` 的设备
2. 解掉 IPCC 冲突（改 ACPI 让 IPCC 只留不冲突的中断，或让抢占方让位），目标是 `QCOM1AC2` 变「已启动」
3. IPCC 起来后复测：`qcpep` 的那批设备是否从 `0xC0000034` 转好；`1A09`/`1A36` 的 `0xC0000001` 是否消失
4. 只有走到 `vkCreateInstance=0` 且枚举到真实 Adreno 660，才可以对外说「GPU 通了」

---

## 120. 第 14 轮：分配器探针（2026-12-14 05:18）

### 120.1 真机结果

- `012-arbiter.cmd` 自己报告 `rc=0`，18:38:54 → 18:39:17，机器正常重启回 TWRP，`out/rounds/20261214-051805/`
- **`Get-CimInstance Win32_PnPAllocatedResource` 在 SYSTEM 登录上下文里没产出任何文件**：`C:\OdinArb.txt` 不存在（`findstr: 无法打开`，日志里两次「系统找不到指定的路径。」）。WMI 这条路在无人值守的 SYSTEM 会话里不可靠
- 只拿到 `C:\OdinResmap.reg`（364,634 B，`HKLM\HARDWARE\RESOURCEMAP`）。它是裸 `CM_RESOURCE_LIST` 十六进制，键名是 `\Device\00000010.Raw` 这类**对象名**，无法反查设备实例 ⇒ 不能用来指名抢占方

## 121. 第 15 轮：`pnputil` 拿到答案，且**否掉**「被抢」假设（05:20）

### 121.1 换工具

`pnputil /enum-devices /resources` 是原生 exe、不依赖 WMI，按 devnode 打印仲裁器**实际分配**的资源。

### 121.2 真机结果（`out/rounds/20261214-052033/OdinArb2.txt`，163,699 B，309 个 devnode）

- **`ACPI\QCOM1AC2\0`（IPCC）是全表唯一列出 261/262/263/900 的设备**：`0x105 / 0x106 / 0x107 / 0x384` —— 也就是说这四项是**它自己被拒的申请**，不是别人持有
- 全 309 个 devnode 里没有任何第二个设备持有这四个号
- **新增事实**：GPU `1A36` 已拿到 IRQ **115**，MMU `1A09\0` 拿到 **129**，`1A09\1` 拿到 **712** ⇒ 这两个设备的**资源仲裁是成功的**，`0xC0000001` 卡在驱动 `AddDevice`，与资源无关
- 别的设备能拿到的 GSIV 跨度极大且都成功：`297 / 513 / 538 / 614 / 712 / 839 / 844 / 1025 / 1030 / 1038-1042` ⇒ 不是「高号段不可用」

### 121.3 AML 全表中断扫描（主机侧）

自写扫描器（按 `0x89` + 2 字节长度 + flags + count 解析）扫 `DSDT.aml`：**199 条 Extended Interrupt 描述符、192 个不同 GSIV**，重复的只有 `240×4`、`165/162/170/167×2`；`261/262/263/900` **各 1 次**。

⇒ 「静态声明重复」和「别人持有」两条路都断了。IPCC 没有人抢，仍然 `CM_PROB_NORMAL_CONFLICT`，只能是**它自己的 `_CRS` 里那 4 个数 HAL 不认**（`STATUS_CONFLICTING_ADDRESSES` 是仲裁器对不可路由请求的通用回法）。

## 122. 第 16 轮：**清空 IPCC `_CRS` ⇒ IPCC 启动**（05:24，今晚最大的单点突破）

### 122.1 改动（1 处 2 字节）

`DSDT.aml` offset `0xED28` 写 `79 00`（EndTag 顶到缓冲首字节）⇒ `_CRS` 申请 **零资源**。校验和 `0xF2`，全表求和 mod 256 = 0。

IPCC `_CRS` 的 AML 结构（真机字节，之前只知道有 4 个中断）：

```
0xED28  89 06 00 01 01 | 05 01 00 00      GSIV 261
0xED31  89 06 00 01 01 | 06 01 00 00      GSIV 262
0xED3A  89 06 00 01 01 | 07 01 00 00      GSIV 263
0xED43  89 06 00 01 01 | 84 03 00 00      GSIV 900 (0x384)
0xED4C  79 00                            EndTag
```

每条 **9 字节**：`89` + `06 00`（长度）+ `01`（flags）+ `01`（count）+ 4 字节 LE GSIV。buffer 声明长度 `0x26` = 38 = 4×9+2，自洽。

### 122.2 真机结果

```
实例 ID:  ACPI\QCOM1AC2\0
状态:     已启动                      ← 上一轮是 问题 / 12 / 0xC0000018
SERVICE_NAME: qcipcc   STATE: 4 RUNNING   START_TYPE: 0 BOOT_START
ACPI\QCOM1AC2\0 | OK | CM_PROB_NONE
```

⇒ **结论：那 4 条中断描述符本身就是冲突源**，把 `_CRS` 交白卷，设备立刻 `CM_PROB_NONE`。之前「运行时计算的 `_CRS` 抢占」的假设**是错的**（我当时判断错误），`BAM` 也不是凶手。

### 122.3 但下游还没动

| 设备 | 状态 |
|---|---|
| `1AC4 / 1AC5 / 1A46`（`oem19.inf`） | 仍 `31 / 0xC0000034` |
| `1A09\0`（SMMU） | 仍 `31 / 0xC0000001` |
| `1A36\0`（GPU） | 仍 `31 / 0xC0000001` |

说明 `\Device\IPCC` **仍未出现**。合理推断：`qcipcc` 是在中断接上（`EvtDevicePrepareHardware`/DMA）之后才建那个命名对象；零中断只能让设备「启动」，不能让它「工作」。

### 122.4 新增工具与坑

| 项 | 说明 |
|---|---|
| `tools/amlpatch.py` | 定长二进制改 AML + 自动重算表头校验和（字节 9）；`--show` 可 hexdump 任意段 |
| 坑：`--set 0xED28=79:00` | `bytes.fromhex` 不认 `:`，要先替换成空格（已修） |
| 坑：`pnputil /enum-devices /resources` 的续行 | 一个设备多个 IRQ 时只有第一行带「IRQ 资源:」标签，后续行只是缩进数字；按行 grep 会漏掉 262/263/900 |
| `Win32_PnPAllocatedResource` | SYSTEM 无人值守上下文里不可用，别再用它当唯一数据源 |

### 122.5 快照对照表（跨轮 diff 用）

| 轮 | `1AC2` | `1A09\0` | `1A36\0` |
|---|---|---|---|
| 15（原 DSDT） | 12 / 0xC0000018 | 31 / 0xC0000001 | 31 / 0xC0000001 |
| 16（`_CRS` 全空） | **已启动** | 31 / 0xC0000001 | 31 / 0xC0000001 |
| 17（只丢 900） | 进行中 | | |


## 123. 第 17 轮：只丢 GSIV 900 ⇒ IPCC 带 3 个中断启动（05:27）

### 123.1 改动

`0xED28` 恢复 `89 06`，`0xED43`（第 4 条 / GSIV 900）写 `79 00`。校验和 `0xF2`。

### 123.2 真机结果

```
ACPI\QCOM1AC2\0  状态: 已启动
IRQ 资源: 0x105 (261) / 0x106 (262) / 0x107 (263)
qcipcc  STATE: RUNNING
```

⇒ **900 是唯一有毒的那条**，261/262/263 可以正常申请。IPCC 从"永远起不来"变成"带三个真中断跑着"。

下游未动：`1AC4/1AC5/1A46` 仍 `31 / 0xC0000034`，`1A09\0`/`1A36\0` 仍 `31 / 0xC0000001`。

## 124. 第 18 轮：对象存在性 + 服务状态（05:29）

### 124.1 `\Device\` 命名对象（用户态试探，PowerShell `FileStream` 报错语义）

| 对象 | 结果 | 判定 |
|---|---|---|
| `\Device\IPCC` | "要求 FileStream 打开一个不是文件的设备" | **存在**（路径解析成功，只是不是文件） |
| `\Device\RPEN` | 同上 | **存在** |
| `\Device\QCOM_PEPDriver` | "未能找到文件" | **不存在** |
| `\Device\qcdispproxy` | 同上 | **不存在** |

### 124.2 服务

| 服务 | Start | Group | Tag | State |
|---|---|---|---|---|
| `qcipcc` | 0 BOOT_START | Filter | 2 | RUNNING |
| `qcpep` | 0 BOOT_START | Base | 0x14 | RUNNING |

`ServiceGroupOrder` 里 `Filter` 在 `Base` **之前** ⇒ 加载顺序本身不是问题。

### 124.3 关键发现：失败的 `qcpep` 设备**全是 ThermalZone**

把 `OdinProb5.txt` 全量解析后，`oem19.inf`（= `qcpep8350.sys`）的 13 个实例：

```
1A91/1AD6/1AD7/1A46/1A47/1A58(\0,\1)/1A59/1A5A/1ABF/1AC0/1AC4/1AC5/1AC6  → 31 / 0xC0000034
1AC8/1AC9/1ACA/1ACB                                                        → 51 (WAITING_ON_DEPENDENCY)
```

而 `ACPI\QCOM1A17`（PEP0）**不在问题列表里**。DSDT 侧确认：这些 HID 全部是 `ThermalZone (TZ0…TZ20)`，`_DEP` 指向 `\_SB.PEP0`。

DSDT 里**一条 `_TMP` 都没有**——我一度判断这是根因，**判断错误**：`Xiaomi/venus`（同 SM8350 的小米 11）DSDT 里这段逐字相同，`\_SB.TZ7`、`Name(TTSP,0x32)`、`_TSP` 全一样，也没有 `_TMP`。厂商原样，不是缺陷。

## 125. 驱动二进制分析（主机侧，纠正了两条旧结论）

### 125.1 `qcpep8350.sys` 导入表

- **没有** `IoCreateDevice` / `IoGetDeviceObjectPointer` / 任何 `Pep*` DDI
- 有 `PoFxRegisterPluginEx`、`PoRegisterPowerSettingCallback`、`IoRegisterPlugPlayNotification`、`ZwOpenKey`、`ZwQueryValueKey`、`MmMapIoSpaceEx`

⇒ `qcpep` 是 **PoFx 插件**，不是设备对象的创建者。

### 125.2 全代码段字符串引用扫描（`tools/aref.py`，自写；ADRP+ADD/ADRP+LDR 解析 + `.pdata` 函数边界）

| 驱动 | 字符串 | 代码引用 |
|---|---|---|
| qcpep | `\Device\IPCC` | **0 处（死字符串）** |
| qcpep | `\Device\QCOM_PEPDriver` @`0x277FFC`、`\DosDevices\QCOM_PEPDriver` @`0x278050` | 1 处（拷贝 UNICODE_STRING 模板的函数 `0x277FB0`） |
| qcdxkm | `\Device\DxgKrnl` @`0x156210` | ✓ |
| qcdxkm | `\Device\RPEN` @`0x8788C` | ✓ |
| qcdxkm | `\Device\qcdispproxy` @`0xBB79C` | ✓ |
| qcdxkm | `\Device\bridgedriver` @`0x384478` | ✓ |
| qcdxkm | `\Device\panel driver` | 0 处（死字符串） |
| qcdxkm | `\Device\QCOM_PEPDriver` @`0x2E5294`、`0x33FF5C` | ✓ **2 处** |

⇒ **两条旧结论作废**：
1. "`qcpep` 去开 `\Device\IPCC`" —— 错，那是死字符串（上一轮据此推的因果链不成立）
2. "`qcpep` 创建 `\Device\QCOM_PEPDriver`" —— 它没导入 `IoCreateDevice`，但它是 KMDF，可用 `WdfDeviceInitAssignName` + `WdfDeviceCreate`，所以仍然可能；不过**当前它根本没有绑定到 PEP0**（见 §126），所以无论哪种都没被执行到。

### 125.3 `qcpep` 读的注册表键

`IoOpenDriverRegistryKey`（`MmGetSystemRoutineAddress` 动态解析）+ 子键：
`\Parameters`、`\Parameters\DirectedPState`、`\Parameters\PARKSEL`、`\Parameters\PPPTest`、`\Parameters\CPU_CLUSTER_`、`\Registry\Machine\SYSTEM\CurrentControlSet\Control\LKMDTel`

真机 `ControlSet001\Services\qcpep`：`Start=0`、`Group=Base`、`Tag=0x14`，`Parameters` 下已有 `CPU_CLUSTER_1 / DirectedPState / PARKSEL / SDC1 / SDC2 / Wdf`。

## 126. **根因：PEP0 没有绑定驱动**（05:35，本轮最硬的证据）

### 126.1 注册表（`ControlSet001\Enum\ACPI\QCOM1A17\2&daba3ff&0`）

```
Capabilities, ConfigFlags=0, ContainerID, HardwareID, CompatibleIDs
（没有 Service，没有 Driver，没有 DeviceDesc，没有 ClassGUID）
```

对照 `1AC4\0` 与 `1AC8\0`：都有 `Service="qcpep"`、`Driver="{4d36e97d-...}\0069/0070"`、`DeviceDesc`、`Mfg`。

⇒ **PEP0 是一台"已启动 + NULL 驱动"的裸设备**。`pnputil` 里它显示 `状态: 已启动`、`设备描述: 未知`、`制造商名称: 未知`，正是这个含义（不是"驱动正常"）。我之前把"不在问题列表里"读成"PEP0 是好的"，**判断错误**。

### 126.2 `setupapi.dev.log`（18:33:13 → 18:33:20）

```
[Device Install (Hardware initiated) - ACPI\QCOM1A17\2&daba3ff&0]
  Install needed due to device needing additional installation
  {Select Drivers}  Driver INF - oem19.inf  Configuration - ACPI\QCOM1A17  Rank 00FF0001
                    Extension   - oem34.inf (qcpepextension8350)  Rank 00FF2000
  Device Status: 0x0180000a
  {Configure Driver: Qualcomm(R) System Manager Power Engine Plug-in Device}
      Section Name = Pep_Device.NT
      {Add Service: qcpep} Start=0 Group=Base ... exit(0x00000000)
      {Configure Driver Configuration: Pep_Device.NT} Service Name = qcpep, Config Flags = 0
  Driver configuration complete.                    <-- 全部成功
  Install Device: Configuring device completed.
  Install Device: Removing device 'ACPI\QCOM1A17\2&DABA3FF&0' and sub-tree.
  Install Device: Restarting device.
```

**配置成功 → 删掉整个 devnode 子树 → 重启设备 → 新 devnode 里 `Service`/`Driver` 没有写回去。**

### 126.3 为什么这台设备是链条中心

`1AC8/1AC9/1ACA/1ACB`（PMIC 温度告警）的 `dvi` 依赖列表第一项就是 `ACPI\QCOM1A17\2&daba3ff&0`，所以它们停在 `0x33`。

`qcdxkm8350.sys` 有 **2 处真实代码引用** `\Device\QCOM_PEPDriver`，该对象不存在 ⇒ GPU KMD `AddDevice` 返回 `0xC0000001`。

⇒ 工作假设（已升级为主假设）：**PEP0 绑定驱动 → 创建 `\Device\QCOM_PEPDriver` → GPU/SMMU 的 `0xC0000001` 才有可能消失**。

### 126.4 本轮新增工具

| 工具 | 作用 |
|---|---|
| `tools/aref.py` | ARM64 PE 里按字符串找代码引用（ADRP+ADD/LDR），并按 `.pdata` 给出函数边界与反汇编 |
| `tools/amlpatch.py` | AML 定长二进制改写 + 自动重算校验和 |

坑：`.pdata` 的 ARM64 编码是 `FunctionLength = (UnwindData>>2) & 0x7FF`（单位 4 字节），直接 `>>2` 会把 RegF/RegI/FrameSize 算进长度，函数边界全错。

## 127. 第 19 轮：强制重装 PEP0 的驱动（05:35 点火）

`payload/queue/017-pepbind.cmd`：`pnputil /scan-devices` → 探一次；`pnputil /add-driver <qcpep.wp8350.inf> /install` → 探一次；`pnputil /restart-device ACPI\QCOM1A17\...` → 探一次。每次探针都读 `Service`/`Driver`/devnode 状态/`\Device\QCOM_PEPDriver` 是否存在/`1AC8` 状态。

## 128. 运维故障：`pnputil /scan-devices` 会跑死这台机器（两次复现）

- 05:35 那轮（`017-pepbind.cmd`）与 05:38 那轮，**都是在 `pnputil /scan-devices` 之后的下一个探针处整机挂死/重启**。
- 没有 crash dump：`C:\Windows\Minidump` 不存在，`LiveKernelReports` 只有一个空 `WATCHDOG` 目录。
- 两次都是同一个位置 ⇒ 判定为**禁用操作**，以后任何 payload 都不准再调用它。
- 副作用确认：`OdinProbe6.txt` 只有 97 B；`OdinProb6.txt` / `OdinProbe7.txt` / `OdinProb7.txt` 全部不存在 ⇒ 死在 scan 之后的第一次文件写入上。

### 128.1 队列缺陷（为什么「每轮必死」）

旧 `C:\OdinStage.cmd` 的循环是：

```
for %%F in ("C:\OdinQueue\*.cmd") do call "%%F"
move /y C:\OdinQueue\*.cmd done\
```

`move` 在循环**之后**。payload 把机器跑死 → 永远到不了 `move` → `C:\OdinQueue` 里 005…018 每轮全部重跑 → 每次必然死在 017。

真机证据（05:38 那轮日志）：`S:\OdinQueue\018-drop-ext.cmd` 已被复制进来，实际执行的却是 `RUN 017-pepbind.cmd` ⇒ **`018-drop-ext.cmd` 从未执行过**。

### 128.2 Stage v3

`payload/OdinStage3.cmd`（= 主机上已改好的 `OdinStage.cmd` + 开头 `taskkill CrossDeviceResume`，日志改 `C:\OdinStage3.log`）：

1. 顶部 `taskkill /f /im CrossDeviceResume.exe`；
2. `mountvol S: /s` → `rd /s /q C:\OdinRun` → 把 `S:\OdinQueue\*.cmd` 收进 `C:\OdinRun`；
3. 只跑 `C:\OdinRun`，每个 boot 恰好一轮，不管上一轮怎么死的；
4. 结尾 `shutdown /r /f /t 20`；watchdog 并行，超时 8 min（`C:\OdinWatchdog.min`）。

`C:\OdinStage.cmd` 原文件保留作回退，`Userinit` 只在 `C:\OdinStage3.cmd` 落盘成功后才改。

## 129. 第 20 轮（`000-fixstage.cmd`，05:42 点火）

**为什么不叫 019**：旧 stage v1 的通配符在循环开始时就展开了，新脚本必须**排在最前面**才能抢在 004/010/017/018 之前执行；它进去第一件事就是把 `C:\OdinQueue\*.cmd` 里除自己以外的全删掉，于是后面每个 `call` 立刻失败而不是跑死机器。

内容顺序（刻意）：先修 harness，再做实验——实验崩了也不会再回到「每轮必死」。

1. **CrossDeviceResume 彻底停掉**（用户反复看到的就是它）：
   - `taskkill`；
   - `ren CrossDeviceResume.exe CrossDeviceResume.exe.disabled`（失败则 `takeown` + `icacls /grant *S-1-5-18:F` 后重试）；
   - 重建 `C:\OdinQuiet.cmd` 轮询器 + `schtasks /tn OdinQuiet /sc onlogon /ru SYSTEM /rl HIGHEST`；
   - Stage v3 每个 boot 还会再 `taskkill` 一次。
2. **清雷**：`C:\OdinQueue` 里除 `000-fixstage.cmd` 全删。
3. **装 Stage v3** → 改 `Userinit` → 回读。
4. **实验**：`pnputil /delete-driver oem34.inf /uninstall /force`（扩展包 `qcpepextension8350`，它要求的 `SWC\VID_QCOM&PID_1A19&SID_0001` 在 43 个 `oem*.inf` 里没有任何一个声明）→ `pnputil /add-driver <qcpep.wp8350.inf> /install` → `reg query ...\Enum\ACPI\QCOM1A17\2&daba3ff&0`（`Service`/`Driver` 分开查，避开 cmd 吞 `&`）→ `\Device\QCOM_PEPDriver` 存在性 → `pnputil /enum-devices /problem` 落 `C:\OdinProb019.txt`。

主机侧已同步：`payload/OdinStage3.cmd`、`payload/OdinWatchdog.cmd` 已推到 `S:\OdinFiles\`（3,273 B / 998 B）。

## 130. 05:42 那轮的真实结果：**碰 PEP0 的 PnP 安装 = 硬复位**

第一次点火 90 s 就回到 recovery，我先怀疑「没启动」，但磁盘上的证据说明它确实启动了、并且**死在 PEP0 的驱动安装里**：

| 证据 | 值 | 含义 |
|---|---|---|
| `S:\OdinQueue` | **空** | 有 stage 跑过，把邮箱收走了 |
| `C:\OdinFix019.txt` | 77 B，只有 `fixstage …` + `---- 0. quiet …` 两行 | 后面所有 `>>` 追加**全丢** |
| `C:\OdinProb019.txt` | 不存在 | 没走到最后 |
| `C:\OdinStage3.log` | 不存在 | stage v3 一次都没跑过 |
| `Windows\INF\oem34.inf` | **还在**（1606 B） | `delete-driver` 没生效 |
| `Windows\System32\config\SOFTWARE` → `Winlogon\Userinit` | 仍是 `C:\OdinStage.cmd` | 第 2 步的 `reg add` 也丢了 |
| `setupapi.dev.log` | 18:45:46.96 → 18:45:47.008 | 见下 |

`setupapi.dev.log` 这一段（解码后）：

```
[Device Install (Hardware initiated) - ACPI\QCOM1A17\2&daba3ff&0]
  Configuration: oem19.inf:ACPI\QCOM1A17,*      <- qcpep
  Configuration: oem34.inf:ACPI\QCOM1A17,*      <- qcpepextension
  {Configure Driver Configuration: DevExtension_Install.NT}
      No associated service.
      {Add Component: PPM_SoftwareComponent}
          Component Ids = SWC\VID_QCOM&PID_1A19&SID_0001
          {Add Component: exit(0x00000000)}
      Configure Flags = 0
  Driver configuration complete.     18:45:46.976
  Install Device: Configuring device. 18:45:46.98
  Configuration: oem19.inf:ACPI\QCOM1A17,*
  Configuration: oem34.inf:ACPI\QCOM1A17,*
  Install Device: Configuring device completed. 18:45:47.004
  Device Status: 0x0180000a
  Install Device: Removing device 'ACPI\QCOM1A17\2&DABA3FF&0' and sub-tree. 18:45:47.008
```

⇒ 又是「装好 → 立即拆掉整棵子树」这一步把机器打死，和 `pnputil /scan-devices` 同一类死法。

**关键推论（本轮主结论）**：**任何在运行期对 PEP0 做的 PnP 重配置都会硬复位这台机器**，而且复位前的所有写入都丢（hive 没 flush）。所以：
1. 不能再用 `pnputil /add-driver /install`、`/delete-driver`、`/restart-device`、`/scan-devices` 去动 `1A17`；
2. 要改绑定，只能**写注册表**（`Enum\ACPI\QCOM1A17\2&daba3ff&0\Service`），让 PnP 在**下一次开机枚举**时自己套上，然后**干净重启**（`shutdown /r`）把 hive flush 掉；
3. 每轮把进度同时写一份到 `S:\OdinT.txt`（FAT32，脏 NTFS 也不影响），否则又会像这轮一样只能靠 `setupapi.dev.log` 倒推。

### 130.1 顺带否定 / 确认

- `Win32_PnPAllocatedResource`、`pnputil /scan-devices` 之外，`/delete-driver /uninstall /force` 也是**未执行**（`oem34.inf` 还在）——不是失败，是死在它前后。
- `OdinDrv019a.txt`（256 KB）内容是垃圾（里面出现 `tzres.dll,-571/-572`）⇒ 那 256 KB 是**上一次该簇里的旧数据**，本次 `pnputil /enum-drivers` 的输出一个字节都没落盘。
- 这轮 `OdinStage.log` **没有任何新的 boot 行**，但 payload 确实跑了 ⇒ 说明**这轮用的是一个不写 `OdinStage.log` 的 stage**（`OdinStage3.cmd` 写 `OdinStage3.log`，也不存在）⇒ 更可能是 `OdinStage.log` 本身的追加也丢了。**结论：在这台机器上，「日志没写」不能当成「没执行」。**（这是我今天第二次在这个坑上判断错误，已记入手册。）

### 130.2 `qcpep.wp8350.inf` 到底会给 PEP0 写什么（主机侧取证）

`[Pep_Device.NT.HW]` → `AddReg = PEPACL, PEP_Common_Resource_Reg, PEP_MTP_Specific_Resource_Reg`，共 **15 个值 / 约 11.6 KB 二进制**：

| 子键 | 值 | 大小 |
|---|---|---|
| `SystemLibResources` | `LVDD` / `LPDC` / `LDCV` | 479 / 1513 / 220 |
| `Resources` | `VRDL` / `NSTC` / `DSGP` / `DMPP` / `UDDN` / `GBDL` / `CCGP` / `HLCB` / `CSRL` / `SRDL` | 115 / **3492** / 179 / 98 / 137 / **3929** / 332 / 39 / 604 / 755 |
| `Resources` | `ResourceList` = `"VRDL","NSTC","DSGP","DMPP","GBDL","UDDN","CCGP","HLCB","SRDL","CSRL"` | REG_SZ |
| 根 | `Security` / `ExemptPStateSlpmBlockingComponents` | REG_SZ |

内容就是 PEP 的静态资源表：`INTERRUPT_CONFIG`、`/arc/client/rail_cx`、`ACPI\VEN_QCOM&DEV_1A5D…`、`\_SB.SYSM.CLUS.CPU0…`、`GCC_USB3_PRIM_PHY_PIPE_CLK` 之类。

因为不能走 PnP，我把它**按 INF 原样转成 `payload/pep0.reg`**（76 KB UTF-16，`tools/inf2reg.py` 生成，`Security` 跳过——那是键 ACL，不是值），需要时用 `reg import` 直接落到 devnode 键上。这等价于 PnP 的 `[Pep_Device.NT.HW]`，但**不触发任何 PnP 重配置**。

### 130.3 万一 PEP0 绑定后开不了机：退路

驱动在 boot 阶段加载，早于 Winlogon。若 `qcpep` 在启动阶段又把机器打死，payload 不会跑，只能靠固件侧救：

`DSDT.aml` 里 PEP0 的 `_HID`/`_CID` 是 8 字符 `QCOM1A17`，`tools/amlpatch.py` 可在 `boot` 分区镜像上**等长**改名为 `QCOM1A18` ⇒ 下次开机这台设备不再枚举成 PEP0，`qcpep` 不会加载，Winlogon 正常跑起来，payload 就能把 `Service` 值删掉。这条路只碰 `boot` 分区，符合边界。

## 131. 第 21 轮：机器**挂死**（不是 bugcheck），需要手动断电

- 05:45:22 `fastboot boot`，05:45:29 交给内核，之后 **7 分钟没有任何 adb / fastboot / USB 枚举**（`ioreg` 里连 USB 设备都没有），`round.sh fire` 在 420 s 超时返回 `state=none`。
- 与今天前三次「90 s 就回来」的硬复位**不同**：这次连复位都没发生 ⇒ 判定为**内核挂死 / 关机卡住**，不是 bugcheck。
- 本轮 payload 唯一「新」动作就是 `reg add …\Enum\ACPI\QCOM1A17\…\Service`。**结论（工作假设）：对 PEP0 的 devnode 键做运行期写入，PnP 会立刻尝试重配，效果和 `pnputil` 一样毒。**
- 这也意味着：`Service` 这条路必须先让设备**不再枚举**才能安全地改。

### 131.1 已经做好的抢救固件

| 文件 | DSDT md5 | 用途 |
|---|---|---|
| `out/uefi-odin-woa-DEBUG.img` | `71f45fe7…`（原样，含 IPCC 只留 261/262/263） | 正常轮次 |
| `out/uefi-odin-woa-HIDEPEP.img` | `5668f676…`（`_HID` 在 DSDT `0xDD3` 改成 `QCOM1A18`） | **抢救轮**：PEP0 不再枚举 ⇒ `qcpep` 不可能加载 ⇒ 可以安全地 `reg delete Service` |

两份镜像 md5 不同（`8c4715…` vs `5a3327…`），DSDT 备份 `DSDT.aml.pre_hide_pep`。

### 131.2 抢救轮 payload：`payload/queue/round022-unbind.cmd`

`reg delete Service / ConfigFlags / Driver` → 回读 → `pnputil /enum-devices /deviceid "ACPI\QCOM1A18"`（确认改名生效）→ 检查 `\Device\QCOM_PEPDriver` → `fc /b` 校验 `C:\OdinStage3.cmd`（坏了就用 ESP 覆盖，绝不把 `Userinit` 留在坏脚本上）→ 结果同时写 `C:\OdinUnbind.txt` 和 `S:\OdinUnbind.txt` → `shutdown /r /f /t 5`。

**当前阻塞**：机器卡死，USB 全无，只能手动长按电源键断电再开机。

### 131.3 重新解释这三次「必死」

把三次死亡放在一起看：

| 轮次 | 触发动作 | 结果 |
|---|---|---|
| 017 / 05:38 | `pnputil /scan-devices` | bugcheck 式重启（90 s 回 recovery），无 dump |
| 019 / 05:42 | `pnputil /add-driver /install` | 同上，且全部未 flush 的写丢失 |
| 021 / 05:45 | 只写 `Enum\…\Service` | **挂死**，连复位都没有 |

三次共同点不是「PnP 重配」这个动作本身，而是**`qcpep8350.sys` 的初始化**：无论走 INF 安装还是只改 `Service`，Windows 都会去启动这个服务；它一 `DriverEntry` 就把机器拖死。`setupapi.dev.log` 里那句 `Add Component: PPM_SoftwareComponent … No associated service` 也说明它缺了 PEP 的 PPM 软件组件（`SWC\VID_QCOM&PID_1A19&SID_0001`，全机没有任何 INF 声明）。

⇒ **`qcpep` 大概率不是能救 GPU 的那块拼图。** 更可能的方向是：GPU 侧真正需要的是「有一个能创建 `\Device\QCOM_PEPDriver` 并应答 `qcdxkm` 那几个 IOCTL 的对象」，不必是 Qualcomm 原版 PEP —— 自写一个签名过的 stub 驱动（`pki/` 的根已被这台 Windows 信任）可能比继续喂 `qcpep` 更省事。这条留作 PEP 路线彻底失败后的主方案。

## 132. 机器恢复（21:37，用户物理重启后进 recovery）→ 第 22 轮抢救

- 21:37 `adb devices` = `ODIN_SERIAL_PLACEHOLDER recovery`。
- 已推 `S:\OdinQueue\000-fixstage.cmd`（= `round022-unbind.cmd`，2,996 B）和 `S:\OdinFiles\pep0.reg`（76,594 B，带 UTF-16 BOM）。
- 21:37 点火 `out/uefi-odin-woa-HIDEPEP.img`（`_HID`=`QCOM1A18`），`BOOT_TIMEOUT=600`。
- 目的：PEP0 不枚举 ⇒ `qcpep` 不会加载 ⇒ 安全 `reg delete Service/ConfigFlags/Driver`，回读、查 `QCOM1A18`/`QCOM1A17`/`\Device\QCOM_PEPDriver`/`qcpep` 服务，顺带 `fc /b` 修 `C:\OdinStage3.cmd`（如有需要）。

## 133. 第 22 轮真机取证：彻底破案与当前死锁（2026-12-15 01:27）

### 133.1 结论（真机证据）

第 22 轮（21:37，HIDEPEP 镜像）**没有崩溃、也没有触发任何脚本**；真正卡住无人值守链条的是一个「全零脚本 + 只读卷」死锁：

| 观测对象 | 真机结果 | 含义 |
|---|---|---|
| `SOFTWARE` → `Winlogon\Userinit` | `C:\Windows\system32\userinit.exe,C:\Windows\System32\cmd.exe /c C:\OdinStage3.cmd` | 已指向 Stage v3（第 19 轮写入、`SOFTWARE.LOG1` 重放后生效） |
| `C:\OdinStage3.cmd`（inode `193746`，3,273 B） | **3,273 字节全为 `0x00`**（MFT 常驻 `$DATA` 实读确认） | 第 19 轮硬复位前 MFT 项落盘但内容未 flush |
| `C:\OdinQuiet.cmd`（167 B） | **全为 `0x00`** | 同上 |
| `C:\OdinStage.log` 尾部 `18:45:19.99 / 438` | 实为第 19 轮旧日志（`C:\OdinQueue\000-fixstage.cmd` 第 86 行 `find /c /v "" < C:\OdinDrv019a.txt` 输出 `438`） | 第 22 轮**没有**运行过 `OdinStage.cmd` |
| `SYSTEM` → `ControlSet001\Enum\ACPI\QCOM1A18\2&daba3ff&0` | **已存在** | **HIDEPEP 固件生效**，Windows 正常开机进了桌面 |
| `SYSTEM` → `ControlSet001\Enum\ACPI\QCOM1A17\2&daba3ff&0` | **无 `Service` / `Driver` 值**（仅 `Capabilities/ConfigFlags=0/ContainerID/HardwareID/CompatibleIDs`） | 第 21 轮的 `reg add Service` 未落盘，PEP0 节点本身是干净的 |
| `C:\hiberfil.sys`（3,078,631,424 B，mtime `10:50`） | 前 64 字节全 `0x00` | Windows 进桌面后无脚本执行，约 5–7 分钟后非干净退出 |
| `mount.ntfs /dev/block/by-name/win /mnt/win` | `The disk contains an unclean file system (0, 0). Metadata kept in Windows cache, refused to mount.` → 自动回退 `ro` | `$LogFile` 为 Windows 11 v2.0（`ver 0 2`, `current_lsn=0x21613e9f`），`ntfs-3g 2022.5.17` 拒绝 rw 挂载 |

### 133.2 为什么形成死锁

- Windows 开机后唯一被执行的入口 `Winlogon\Userinit` 指向全零的 `C:\OdinStage3.cmd`（计划任务 `OdinQuiet` 也指向全零的 `C:\OdinQuiet.cmd`，Startup 目录为空）⇒ 进桌面后不会拉取 `S:\OdinQueue`，也不会调用 `shutdown /r`；
- 没有干净 `shutdown /r` ⇒ Windows 不会清空 NTFS `$LogFile` ⇒ 回到 TWRP 后 `mount.ntfs` 只能只读挂载 ⇒ 无法把正常的 `OdinStage3.cmd` 写回 `C:\`；
- 此前已立下硬约束「绝不私自对 Windows 卷跑 `fsck.ntfs -d` / `ntfsfix`」，因此**暂停点火，等待用户确认解锁方式**（A：允许清脏标记后从 TWRP 写回 `C:\OdinStage3.cmd` 立即恢复全自动；或 B：接 USB 键盘进一次 Windows 手动执行 `C:\OdinStage.cmd` 或干净重启）。

## 134. 第 23–27 轮：解锁卷、关休眠、证实 `qcpep` 启动期仍毒、触控与 Wi-Fi 全恢复（2026-12-15 01:31–01:55）

| 轮次 | 固件 | 动作 | 结果（真机日志） |
|---|---|---|---|
| **023** | `DEBUG` | 方案 A `fsck.ntfs -d` 解锁 + 写回含 `powercfg /h off` 的 `OdinStage3.cmd` + 纯基线探针 | **1m53s 全绿**；`HibernateEnabled=0`、`hiberfil.sys` 已删、`CrossDeviceResume` 禁用（`XDR_DISABLED`）、NTFS 卷恢复直挂 `rw`；确认 `qcpep` 服务已 `RUNNING` 但 `PEP0` 未绑且缺 `Device Parameters` 资源表 |
| **024** | `HIDEPEP` | 修正 `pep0.reg` 落到 `Device Parameters` + `REG_MULTI_SZ` 编码，离线绑定 `Service=qcpep` | 绑定全部成功写入（`OdinR024.txt`）；但脚本第 37 行管道两边同时 `>> "%PRG%"`（笔误）引发文件占用阻塞，超时后用户强制重启 |
| **025** | `DEBUG` | 首次正常固件开机验证启动期 `PEP0` 绑 `qcpep` | **1m30s 卡转圈** → 彻底证实原版 `qcpep8350.sys` 只要真正绑在 `ACPI\QCOM1A17` 上，无论运行期还是启动期都卡死；**放弃原版 `qcpep` 绑定路线** |
| **026** | `HIDEPEP` | 解绑 `PEP0` 的 `Service`/`ClassGUID` + 装回触控 `odintouch`（证书 + `.sys` + 服务 + `ACPI\ODIN0001\0`） | **1m25s 全绿**；PEP0 解绑确认、`odintouch` 注册成功 |
| **027** | `DEBUG` | 正常固件验证触控 + 重签 3 个 QCA6490 Wi-Fi `.cat` 后静默安装（`SleepMgr` + `Core` + `ExtLahaina`） | **2m26s 全绿**；**触控 `odintouch` `RUNNING`/`已启动`**；**Wi-Fi `PCI\VEN_17CB&DEV_1103`（`oem43.inf`）与 `ACPI\QCOM1AD0`（`oem34.inf`）均 `已启动`**，`netsh wlan show interfaces` 出现 WLAN + WLAN 3（硬件开/软件开） |

### 下一步主线（GPU）

- 原版 `qcpep` 路线终结，转入 §131.3 备选方案：离线分析 `qcdxkm8350.sys` 与 `qcsmmu8350.sys`（均报 `0xC0000001`）对 `\Device\QCOM_PEPDriver` 的具体接口需求，构造自签名极简 `\Device\QCOM_PEPDriver` stub 驱动，再测 `1A09`/`1A36` → Display → Vulkan ICD 真实 Adreno 660。

## 135. 第 28–31 轮重大突破：`odinpep` stub + `GPUCRS2` 让 Adreno 660 GPU 首次越过 `AddDevice` 与资源仲裁进入 `StartDevice`（2026-12-15 02:01–02:18）

| 轮次 | 固件 | 改动 | 真机结果 |
|---|---|---|---|
| **028** | `DEBUG` | 自编译签名 [odinpep.signed.sys](file://<repo>/kmd/odinpep/odinpep.signed.sys)（13 KB，独立创建 `\Device\QCOM_PEPDriver`，不绑 PEP0，内置 32 KB 内存日志 + IOCTL `0x80002000`），先 `DEMAND_START` 测试后升 `BOOT_START` | **2m12s 全绿**；`odinpep` `RUNNING`，升级 `BOOT_START` 成功 |
| **029** | `DEBUG` | 首次 `odinpep` `BOOT_START` 开机 | **2m04s 全绿**；`QCDX` **首次 `RUNNING`**；GPU0（`1A36`）越过 `31 CM_PROB_FAILED_ADD / 0xC0000001`，推进到 **`12 CM_PROB_NORMAL_CONFLICT / 0xC0000018`** |
| **030** | `GPUCRS` | 修 `DSDT` 内 `GPU0._CRS[6]` `0x03D60000` 长度 `0x3F000 → 0x30000` 消除与 `[11]` GPUCC `0x03D90000` 自重叠；修 PS 路径读出内核日志 | **2m24s 全绿**；内核日志确认 `qcdxkm` 打开 `\Device\QCOM_PEPDriver` → `QI {09195DAE-...} sz=0x30 ver=02` → `CB +28` 成功；GPU0 仍报 `12 / 0xC0000018` |
| **031** | `GPUCRS2` | 查明全机 `已启动` 设备 GIC SPI 上限 ≤ 624；将 `GPU0._CRS[3,4]` 高位 DP 中断 `885 / 878` 原地替换为空闲低位 `340 / 341`（保持 17 项序号不变） | **4m25s 全绿**；**`12 CM_PROB_NORMAL_CONFLICT` 彻底消失**，全部 6 IRQ + 10 MEM 分配成功！GPU0 推进到 **`43 (0x2B) [CM_PROB_FAILED_POST_START]`**（真正进入 `DxgkDdiStartDevice`） |

## 136. 第 32 轮起：SysCache 调用链定位、QTRC 检查点二分（R132–R139，2026-12-15 20:40–21:47）

### 136.1 关键定位（静态 + 真机）

- **R131 干净的原因**：同时打了 qcdx `0x1402ed620`（跳过 qcsyscache 调用并强制错误）与 `0x14033105c`（直接跳 `0x140330cac` 错误出口，跳过 GPU 初始化后半段）。
- **R132（首个 nosyscache 试验）**：基线 `chipid660.unsigned.sys` + VA `0x140334930`（qcdx 的 SysCache 包装函数入口，raw `0x26c530`）改为 `mov w0,#0; ret`；`0x140330a30` 正常继续 → **崩溃**（首跑 81 s 回 recovery；开 dump 后 66 s），无 `OdinR132`、NTFS 脏只读、无新 dump/事件日志。
- **qcdx `0x140334930`**：SysCache 包装层；内部按 `[ctx+0x84]` 位状态调用 `ctx+0x248`（`0x1402ed480`，内部锁定 `ctx+0x4a70` 并调用 qcsyscache 接口 `[iface+0x30]/[iface+0x38]`）。
- **qcsyscache 侧**：设备文件 MD5 `c2696263b367c1c446cca4c98eecaac6` 与本地 `/tmp/sys2/qcsyscache8350.sys` 一致。接口由 `0x140004908` 发布（GUID `{1643d540-05dc-46a9-ac5c-fcb5900e0ad8}`，`+0x30=0x14000c0c0@bool1`、`+0x38=0x14000c1d0@bool0`）；两个 wrapper 均进 `0x140006f20(Context, id, bool)`：等待 `ctx+0x5d0` KMUTEX → 在 `ctx+0x54+i*0x28`（35 项）查找 id → `0x1400079d0` 按通道调用 `0x140008958`，读取 `[ctx+0x670]`（`MmMapIoSpaceEx(phys 0x9200000, size 0x400000, prot 0x204)` 映射的 LLCC 基址）加 `.rdata` 通道偏移 `0x14001d8b0[ch*4]` 做 MMIO 访问；初始化 `0x140003800` 检查 `[ctx+0x5d8]==0xA1B2C3D4`、`[ctx+8]==0x1A2B3C4D`。
- **QTRC 日志机制**：qcdx wrapper `0x1400107b8/0x140010800/0x140010848` → `0x140010668`，mode 0 使用全局 `qcdx_base+0x213e00`（环指针）、`+0x213e2c`（容量）、`+0x213e30`（mask）；OdinPEP v14 的 `StubFn_28` 在首次 qcdx ICB 回调时把三者重定向到其 `g_QcdxRing` 并置 mask 全 1。条目布局 0x28 字节：`+0x00` ts（`0x140009d68` 返回值）、`+0x08` seq、`+0x0c` LR low32、`+0x10` orig w1、`+0x14` orig w2、`+0x18` orig w3、`+0x1c` orig w4、`+0x20` orig w5、`+0x24` orig w0（tag）。OdinPEP IOCTL 输出为 `QTRC a0=(seq<<32)|tag a1=w1 a2=LR_RVA a3=(w2<<32)|w3`。
- **Crash dump 已开启**：SYSTEM hive `ControlSet001\Control\CrashControl`：`CrashDumpEnabled=3`、`AutoReboot=1`、`AlwaysKeepMemoryDump=1`（`/tmp/SYS.r132.dump` 已推设备并校验 MD5）。R132/R138 崩溃后仍无新 Minidump/MEMORY.DMP，倾向 SError/硬复位或转储栈不可用。

### 136.2 真机轮次（均使用 `GPUCRS3` 镜像，均含 raw `0x26c530` SysCache entry 补丁）

| 轮次 | 构建/补丁（VA 及含义） | 真机结果 |
|---|---|---|
| **R132** | `qcdxkm8350-nosyscache`：VA `0x140334930` → `mov w0,#0; ret` | **崩溃**（~66–81 s 回 recovery），无日志/转储 |
| **R133** | 基线 + SysCache entry 补丁 + VA `0x140331080`（`mov w8,#4`）→ cave `0x1403d70a0`：记 tag `0x2301`（w1=w0、w2=w19），强制 `w19=0xC0000001` → `b 0x140331338` | **干净**（144 s）。`QTRC a0=...0000006200002301 a1=0x1` → `blr x20`（`0x14033c3b0(ctx,7,1)`）**返回 1 且无崩溃** |
| **R136** | 上方基础上把 VA `0x140331100`（`mov w19,w0`，raw `0x268d00`）改 `b 0x1403d70a0`，cave 记 tag `0x2303`（w1=w0，w2/w3=0）后强制错误出口 | **干净**（145 s）。`QTRC a0=...0000006200002303 a1=0x0 a2=0x3D70B4 a3=0` → `ctx+0x1a0` 回调 `0x1403310fc(x0=[ctx+0x88], x1="DCVS", x2="Enable", x3=sp)` **返回 w0=0 且无崩溃**；`ConfigManagerErrorCode=43` |
| **R138（误）** | 用基线直接打 cave `0x1403d70a0`（tag `0x2305`，读 `[sp]`），**漏了 raw `0x26c530` SysCache 补丁** | **崩溃**（~72 s），等价于放开真实 qcsyscache → 验证 qcsyscache 路径本身仍会崩 |
| **R138（修正）** | 加回 raw `0x26c530` 补丁 + 同一 cave（`mov w9,w0; ldr w10,[sp]; w1=w9; w2=w10; tag 0x2305; 强制错误出口`） | **仍崩溃**（65 s 回 recovery，NTFS 只读，无 `OdinR138`）。与 R136 仅差 cave 内的 `ldr w10,[sp]`/寄存器与 tag，原因待查；待 R139 验证 |
| **R139** | `qcdxkm8350-spafterload`：保留 `0x140331100/104/108` 原指令（w0=0 时原 `ldr w9,[sp]`），改 VA `0x14033110C`（原 `cbnz w9,#0x14033111c`）→ cave，记 tag `0x2306`（w1=w9 即 `[sp]`）后强制错误出口 | **待上机/维修中**（21:45:47 点火 HIDEPEP 修复，预计 21:47:40 recovery 后部署） |

- **`0x140330a30` 后续路径（待逐点验证）**：`0x1403310fc` 后若 w0=0 读 `[sp]`（DCVS Enable 输出）；若 `[sp]==1` 扫描 `x22+0x350` 计数与 `x22+0x358` 起步长 0x48 的项（`[+8]==1` 选中）→ `0x140331198` 调 `ctx+0x1b8(engine,[x24],&sp+4)` → 按 `[sp+4]` 次数 `0x140331230` 调 `ctx+0x1c0(engine,[x24],idx,sp+0xcf0)` → `0x140331268` 调 IAT `0x14016c000`（`HAL!KeQueryPerformanceCounter`）；若 `[sp]==1` 再调 `0x140331290 bl 0x140336758(ctx,w20,sp+0xd58)` 与 `0x1403312ac bl 0x140337010(ctx)`，成功置 `ctx+0x84|=0x20`。`0x140336758` 通过 `ctx+0x1a0` 查询多个 DCVS 参数；`0x140337010` 调 `PsCreateSystemThread`（start `0x140018820`）等。
- **Cave 位置**：VA `0x1403d70a0` = raw `0x30eca0`（PAGE 节尾部 slack，前有 "count %d" 字符串止于 raw `0x30ec98`）。签发命令：
  `rm -f out/*.signed.sys; /opt/homebrew/bin/osslsigncode sign -certs pki/chain.pem -key pki/leaf.key -h sha256 -n "odin bringup" -in X.unsigned.sys -out X.signed.sys`。
- **修复 sequence**：崩溃后 NTFS `ro`；TWRP 挂 esp rw 删 `/mnt/esp/OdinQueue/*.cmd`、sync、umount，`adb reboot bootloader; sleep 4; fastboot set_active a; fastboot boot out/uefi-odin-woa-HIDEPEP.img`，约 111–115 s 回 recovery 后 NTFS 恢复 rw；再推驱动与命令并 `fastboot boot out/uefi-odin-woa-GPUCRS3.img`。干净轮次 boot→recovery ~144–145 s，崩溃轮次 ~65–81 s。

### 136.3 检查点结果（R139–R142，2026-12-15 21:49–22:01）

| 轮次 | 补丁/检查点 | 结果 |
|---|---|---|
| **R139** | `qcdxkm8350-spafterload`：保留 `0x331100-108` 原指令，VA `0x14033110C` → cave 记 tag `0x2306`（w1=w9=[sp]），强制错误退出 | **干净**（153 s）。`QTRC a0=...0000006200002306 a1=1` → `[sp]=1`（`DCVS/Enable` 已启用），确认进入扫描/回调分支 |
| **R140** | `qcdxkm8350-post1b8`：VA `0x14033119C`（`mov w19,w0`）→ cave 记 tag `0x2307`（w1=w0、w2=[sp+4]、w3=w20），强制错误退出 | **干净**（146 s）。`a1=0`（`ctx+0x1b8` 回调返回 0）、`a3=0x0000000900000002` → `[sp+4]=9`、`w20=2`（扫描到 2 个匹配项）；说明扫描与 `ctx+0x1b8` 均无崩溃 |
| **R141** | `qcdxkm8350-post1c0loop`：VA `0x14033126C`（`ldr w8,[sp]`，位于 `ctx+0x1c0` 9 次循环和 HAL `KeQueryPerformanceCounter` 之后）→ cave 记 tag `0x2308` | **崩溃**（75 s 回 recovery，NTFS 只读，无 `OdinR141`）→ 崩溃位于 R140 检查点之后、`0x33126C` 之前：`ctx+0x1c0` 循环调用（或循环内 HAL 调用，可能极小） |
| **R142** | `qcdxkm8350-pre1c0`：VA `0x140331214`（`ldr x8,[x25,#0x588]`，紧接 `ldr x19,[x21,#0x1c0]` 之后）→ cave 记 tag `0x2309`（w1=x19 low32，w2=x19>>32），强制错误退出 | **干净**（153 s）。`a1=0x39B5FAF0`，高32 `0xFFFFF801` → `ctx+0x1c0 = 0xFFFFF80139B5FAF0`。同轮 QCDX_TRACE_ARMED base=`0xFFFFF80139870000`（核实运行时基址）⇒ 回调 RVA **`0x2EFAF0`**（不是 `0x2ED480`） |

- **`0x1402EFAF0` 分析**：函数签名 `(x0=[ctx+0x88], x1=[x24], w2=w23, x3=sp+0xcf0)`；先 `bl 0x1400056b0` 取内部 context，再 `bl 0x140008AD8(ctx, [x24], &sp+0x14, &sp+0x18)` 解析/校验表索引（0x8AD8 读 `[ctx+0x4344]` 计数、`[ctx+0x4348]` 表指针、条目步长 0x188、`[entry+0xf0]` 子表，魔数 `w1&0xff000000 == 0x7f000000`），返回非 0 后 `bl 0x140306538(ctx, w1=idx, w2=subidx, w3=w23, x4=sp+0xcf0)` 拷贝表项到输出；否则返回错误。

### 136.4 检查点结果（R143–R147，2026-12-15 22:02–22:18）

| 轮次 | 补丁/检查点 | 结果 |
|---|---|---|
| **R143** | `qcdxkm8350-post8ad8`：在共享函数 `0x1402EFAF0` 内 VA `0x1402EFB78`（`0x8AD8` 返回后）打 cave tag `0x230A` 记 w0/[sp+0x14]/[sp+0x18] 并强制返回错误 | **干净**（146 s）。`a1=1`, `a3=0x0000000100000003`（idx=1, subidx=3）；但 seq=0x42（早于外层循环的 0x62），提示拦截的是更早的调用者 |
| **R144** | `qcdxkm8350-post306538`：在 `0x1402EFBB0`（`0x306538` 返回后）打 cave tag `0x230B` 记 w0/w22 | **干净**（143 s）。`a1=0`, `a3_hi=8`（w22=8，非外层循环初值 0），证实 `0x2EFAF0` 存在更早调用者，需在外层调用点原地探针 |
| **R145** | `qcdxkm8350-skploop`：跳过循环（VA `0x14033120C` → `b 0x14033125C`）+ VA `0x14033126C` cave tag `0x230C` | **崩溃**（64 s 回 recovery，NTFS 只读，无 `OdinR145`）。跳过循环后 R140 与 cave 之间仅剩 `0x14033125c..0x140331268` 的 HAL IAT 调用（`KeQueryPerformanceCounter`） |
| **R146** | `qcdxkm8350-haliatskip`：跳过循环 + VA `0x140331264`（`blr x8` 之前）打 cave tag `0x230D` 记录 `x8 = [qcdx_base+0x16c000]` | **干净**（136 s）。`QTRC ...230D` 读得 `x8 = 0xFFFFF80068204F10`（正常 `ntoskrnl`/`HAL!KeQueryPerformanceCounter` 指针；同轮 `qcdx_base = 0xFFFFF8006AE60000`） |
| **R147** | `qcdxkm8350-nophal`：跳过循环 + **`0x140331268 blr x8` → `nop`** + 恢复 `0x14033126C` cave tag `0x230E` | **干净**（131 s）。`QTRC ...230E` 正常输出（`x8 = 0xFFFFF8013FA04F10`）。**单变量证实 `0x140331268 blr x8` 导致了 R145 崩溃** |
| **R148** | `qcdxkm8350-loopnophal`：恢复原始循环 + `0x140331268` → `mrs x0, cntvct_el0`（`40e03bd5`）+ `0x14033126C` cave tag `0x230F` | **干净**（136 s）。`QTRC ...230F` 读得 `w22 = 0x1017DF80`（270 MHz，Adreno 660 最低频点）、`w23 = 9`（全部 9 档频点循环正常）、`cntvct_el0 = 0x3D37F8FD` |
| **R149** | `qcdxkm8350-nophalfull`：仅保留 SysCache 旁路 + `0x140331268 → mrs x0, cntvct_el0`，撤除全部提前中止 cave，放行完整 `StartDevice` | **崩溃**（55 s 回 recovery，NTFS 只读，无 `OdinR149`） |
| **R150** | `qcdxkm8350-post337010`：同上 + `0x1403312B8`（`0x140336758` 与 `0x140337010` 之后、`0x140330a30` 返回前）打 cave tag `0x2310` 提前中止 | **崩溃**（55 s 回 recovery，NTFS 只读，无 `OdinR150`）⇒ **精准锁定崩溃在 `0x140336758` / `0x140337010`（可选 DCVS 初始化/线程）** |
| **R151** | `qcdxkm8350-nodcvsfull`：SysCache 旁路 + `cntvct_el0` + `0x140331280 → b #0x1403312b8`（等价 `DCVS/Enable=0`），无提前中止 | **崩溃**（60 s 回 recovery，NTFS 只读） |
| **R152** | `qcdxkm8350-postengloop`：R151 补丁 + `0x140320F44`（外层引擎循环之后）cave tag `0x2311` | **崩溃**（60 s 回 recovery，NTFS 只读） |
| **R153** | `qcdxkm8350-posteng0`：R151 补丁 + `0x140320F34`（首个引擎 `0x140330a30` 返回后、进入引擎 1 之前）cave tag `0x2312` | **干净**（121 s）。`QTRC ...2312 a1=0 a3=0x0000000500000000` ⇒ **引擎 0（Adreno 660 3D 引擎 `0x140330a30`）返回 `STATUS_SUCCESS (0)`**；总引擎数 `5`，R152 崩溃在引擎 1–4 |
| **R154** | `qcdxkm8350-eng0only`：R151 补丁 + `0x140320F40 (b.lo) → nop`（仅初始化引擎 0 后结束引擎循环），无提前中止 | **崩溃**（61 s 回 recovery，NTFS 只读） |
| **R155** | `qcdxkm8350-post2f5370`：R154 补丁 + `0x140318A8C`（`0x140320470/322e78/323150/2f5370` 之后）cave tag `0x2313` | **干净**（141 s）。`QTRC ...2313 a1=0` ⇒ 四段初始化全部成功 |
| **R156** | `qcdxkm8350-post321460`：R154 补丁 + `0x140318C14`（`0x14032dfd0/3211c8/321460` 之后）cave tag `0x2314` | **干净**（130 s）。`QTRC ...2314 a1=0 a3=0x0000000100000001`（`VidPnSources=1`, `Children=1`） |
| **R157** | `qcdxkm8350-endstart`：R154 补丁 + `0x140318ED4`（`DxgkDdiStartDevice` 末尾所有实质调用之后）cave tag `0x2315` | **干净**（136 s）。`QTRC ...2315 a1=0` ⇒ **整个 `DxgkDdiStartDevice` 100% 跑通、无崩溃** |
| **R158–R160** | 放行 `DxgkDdiStartDevice` 返回 `0`，分别拦截 `QueryAdapterInfo` / `QueryChildRelations`（含屏蔽 `ISR` + `StopDevice`） | 均在 61–65 s 崩溃 |
| **R161** | `qcdxkm8350-no15a10`：在干净的 R157 基础上仅 `nop` `0x140317f68`（失败回收函数 `0x140015a10`） | **干净**（126 s）⇒ 排除后台线程/定时器未回收，**证实崩溃在 `StartDevice` 返回 `0` 后 `dxgkrnl` 调用的早期 WDDM DDI 回调** |
| **R162** | 屏蔽 8 个旧 WDDM 1.x 回调并拦截 `QueryChildRelations`（未拦截 `QueryAdapterInfo` 与 WDDM 2.x 回调） | **崩溃**（65 s） |
| **R163** | 补齐 WDDM 2.x 电源/中断/停止回调桩（`StopDeviceAndReleasePostDisplayOwnership`、`ControlInterrupt2/3`、`SetPowerComponentFState`、`PowerRuntimeControlRequest`、`SetPowerPState`、`CalibrateGpuClock`）+ 拦截 `QueryAdapterInfo`（tag `0x231B`） | **干净**（141 s）！`QTRC ...231B` 首次打印两次 `QueryAdapterInfo`（`Type=0x1D`, `Type=0x22`）⇒ **`DxgkDdiStartDevice` 真正成功返回 `0` 并安全进入 `dxgkrnl` 后续查询阶段** |

- **R164（进行中）**：保留 R163 的电源/中断/停止回调桩，**解除 `DxgkDdiQueryAdapterInfo` 与 `DxgkDdiQueryChildRelations` 拦截**，放行完整适配器启动与枚举。

---

## §137 最终突破：PIL 注册表修复 → 真实 Adreno 660 Vulkan 枚举成功（`Q2QCRS11` + PIL 注册表修复，2026-12-17 00:51–00:54 真机）

> 说明：§136 之后至本文档尾部间隔的多轮（q2q 诊断驱动构建、Q2QCRS 系列启动镜像迭代、DSDT 修正到 11 描述符、Vulkan 探针 `q2qvkprobe.exe` 与 Turnip ICD 部署等）未逐轮归档；此处直接记录最终成功回合及其根因/修复。下文中除标注推断外，均为真机日志观测事实。

### 137.1 上轮阻断根因（真机 + 反汇编 + setupapi）
- `qcpil.sys`（442592 B，md5 `570dafa66306b42aacc76f73ea9d90e8`，SizeOfImage `0x71000`）`EvtDriverDeviceAdd`（RVA `0x46d30`）：
  - `0x47810` 调 `0x55158` → `0x536c8` 打开设备硬件键（`PLUGPLAY_REGKEY_DEVICE`，对应 `Enum\...\Instance\Device Parameters`）；
  - `0x47890` 调 `0x55070` → `0x537c0` 打开子键 `SubsystemLoad`；返回 NULL 时在 `0x478b8` 直接设 `0xC0000001 (STATUS_UNSUCCESSFUL)` → `AddDevice` 失败 → 未创建 `\Device\PIL` / `\??\PIL`。
- 真机 `setupapi.dev.log`：`ACPI\QCOM1AE0\2&DABA3FF&0` 安装报 `Device not started: Device has problem: 0x1f (CM_PROB_FAILED_ADD), problem status: 0xc0000001`。
- 根因：新装 Win26300 的 `SurfaceDuo2_pilext8350.inf` 只匹配 `ACPI\VEN_QCOM&DEV_1AE0&SUBSYS_AND08350`，而本机 DSDT `_SUB = MTP08350`（`Name (PSUB, "MTP08350")`），硬件 ID 为 `SUBSYS_MTP08350`，extension INF 从未匹配应用 → 设备键下缺少 `Device Parameters\SubsystemLoad` / `PILConfig` / `PGCM` / `IMEM` 等子树。旧可工作回合 `logs/r133/SYSTEM` 中该子树完整存在（15 节点、33 值，核对逐字节一致）。

### 137.2 修复（离线写 SYSTEM hive）
- 从 `logs/r133/SYSTEM` 提取完整 `Device Parameters` 子树写入当前设备 `SYSTEM` hive：
  - `ControlSet001\Enum\ACPI\QCOM1AE0\2&daba3ff&0\Device Parameters\...`
  - `IMEM`: BaseAddress=0x146bf000, Offset=0x94c；`PGCM`: BaseAddress=0x85200000, Size=0x19e00000；`PILConfig`: HypProtectionEnabled=1, DoNotReturnMemoryToHLOS=1
  - `SubsystemLoad`: `GFXSUC` IsOverridden=1, MemoryAddress=0x8e71a000, MemoryReservation=0x5000, MemoryAlignment=0x1000（另含 `ADSP/CDSP/DHMS/IPA/MODEM/SLPI/SPSS/VENUS` 共 9 项）；`WDF`: IdleInWorkingState=1
  - 同时 `ControlSet001\Services\Q2qA660Pnp\Parameters\EarlyAttempts=0`
- 推送的 SYSTEM hive md5 = `538a5ddaa0c5d0ddcef59bef0aba448c`（12,652,544 B），删除 `SYSTEM.LOG1/2`。
- 脚本：`/private/tmp/apply_pilfix.sh`、`/private/tmp/push_pilfix.sh`、`/private/tmp/pull_pilfix.sh`；启动脚本 `/private/tmp/q2q_round.sh pilfix out/uefi-odin-woa-Q2QCRS11.img`。

### 137.3 真机结果（同一次启动回合，`out/q2q_pilfix/entry.jsonl`，2966 行）
- 00:51:16 `fastboot boot out/uefi-odin-woa-Q2QCRS11.img`（md5 `0984d51ad2e9cdd4d8816b5cbd5e6e99`）→ 00:53:57 回 recovery（144 s，干净回合，无崩溃）。
- `entry.jsonl` 关键链路：
  - L353 `zap_original_pil_open ntstatus=0 value=0`
  - L355 `zap_original_pil_loaded_code_verified ntstatus=0 value=0`
  - L359–362 `zap_native_load_auth_attempted_pas value=13` → `load_auth_completed value=8` → `output_opaque value=2389811200`（`0x8e71a000`，与 `GFXSUC\MemoryAddress` 一致）
  - L367–371 `zap_native_auth_reset_attempted_ioctl value=2621514768` → `zap_original_auth_and_reset_result ntstatus=0 value=1`
  - L395 `zap_post_auth_hfi_roundtrip_result ntstatus=0 value=9`；`hfi_postzap_firmware_error value=0`、`hfi_postzap_fresh_roundtrip_verified value=1`
  - L2047 `pnp_owned_gmu_hfi_query_complete ntstatus=0 value=0`
  - L2048 `wddm_start_device_result ntstatus=0 value=0`；L2061 `wddm_started_uptime_ms value=25071`
  - L2077 `wddm16_display_start_result ntstatus=0 value=4294967297`（0x100000001）；`wddm_count_fence_completed`=83
  - 86 条负 ntstatus 均为预期可选探针（如 `wddm58_query_interface_other` 0xC0000022、`wddm19_umd_gate_file` 0xC000003A、诊断文件写入失败等），未阻断启动。

### 137.4 Vulkan 探针真机输出（`out/vkpayload/`，同轮设备时间 3:02:08–3:02:37）
- `status.txt`：`HKLM\SOFTWARE\Khronos\Vulkan\Drivers` 存在 `C:\Windows\System32\q2qa660vk_arm64.json = 0x0`（`reg_rc=0`）；`Win32_VideoController`：Name `Surface Duo 2 Adreno(TM) 660 GPU`，**Status `OK`**，**ConfigManagerErrorCode `0`**，DriverVersion `29.0.3360.7700`。
- `vkprobe_s0.txt`：`vkEnumerateInstanceExtensionProperties result=0x00000000 count=15`
- `vkprobe_s1.txt` / `s2.txt`：`vkCreateInstance result=0x00000000`；`vkEnumeratePhysicalDevices result=0x00000000 count=1`
- `vkprobe_s3.txt`：
  - `deviceName = Turnip Adreno (TM) 660`
  - `apiVersion = 0x00403124`（Vulkan 1.4.292）
  - `driverVersion = 0x06002063`
  - `vendorID = 0x00005143`（Qualcomm）、`deviceID = 0x06060001`、`deviceType = 1`（integrated GPU）
- `vkrun.log`：Vulkan loader 读取注册表 manifest，加载 Turnip ICD 并返回物理设备属性。
- 文件 md5 核对：`out/q2qvkprobe.exe` = `ea33462ec5e8dc25cc26e4e853515f7e`；`out/q2qa660vk_arm64.dll` = `207b23526713be218599376c999011e2`；`out/q2qa660vk_arm64.json` = `9b189f73f16a0b71dde2e0dc6e103603`，均与预期一致。

### 137.5 结论
成功标准全部在同一启动回合内满足：`vkCreateInstance==0`、`vkEnumeratePhysicalDevices==0` 且 `count>=1`、设备名 `Turnip Adreno (TM) 660`、同轮 GPU `Status OK` / `ConfigManagerErrorCode 0`。**Adreno 660 在 MIX 4 WoA 上的真实 Vulkan 通路首次由真机日志证实可用。**


## 138. Stay 回合准备与「自动回 recovery」排查（2026-12-17 01:04–01:20）

### 138.1 已做修改
- 备份 `backup/SYSTEM.pre-stay-20261217-010438.hive`、`backup/OdinStage3.cmd.pre-stay-20261217-010438`（另 `/mnt/win/OdinStage3.cmd.orig`）。
- `/mnt/win/OdinStage3.cmd` 改为 stay 版（`out/OdinStage3_stay.cmd`，md5 `3ad7bf54e9b40c09c3b8961d9f527d12`）：禁用 watchdog、去掉结尾 reboot/shutdown，只 `exit /b 0`。
- 启动钩子确认：`SOFTWARE` hive `Microsoft\Windows NT\CurrentVersion\Winlogon\Userinit` = `C:\Windows\system32\userinit.exe,C:\Windows\System32\cmd.exe /c C:\OdinStage3.cmd`；`Run`/`RunOnce` 无 Odin 项。
- 计划任务仅 `\OdinQuiet`（登录触发，SYSTEM，运行 `C:\OdinQuiet.cmd`，只做 taskkill 循环，不含关机）；无 OdinStage/关机任务。

### 138.2 旧 stay 回合 1074 事件与结论
- 旧 stay 回合（boot 日志 3:04:42，`OdinStage3.log` 记录 `RUN 000-vkpayload.cmd @ 3:04:43`）在 19:04:58Z 出现 `User32` 1074：`winlogon.exe` 发起 `关闭电源`，原因码 `0x500ff`（major System / minor 0xff）。约 118s 后回 recovery。
- 旧回合的 `C:\OdinRun\000-vkpayload.cmd` 为残留 Vulkan 探针 payload（`out/vkpayload.cmd`），本身无 shutdown/reboot；其 `q2qvkprobe.exe` 分 3 阶段运行。**1074 的 winlogon 关机根因尚未定位**（可能是残留 payload 异常 / 系统策略 / 物理电源键事件等），不做臆断。
- 因此 Round C 结束后、最终启动前已清空 `/mnt/esp/OdinQueue/*.cmd` 与旧输出，且最终 stay 启动只放一个**绝不关机**的心跳 payload，用 ESP 上的时间戳文件验证是否能长期停留。

## 139. Mesa D3D10/11 UMD（freedreno）接入与 Round A/B 真机结果

### 139.1 本地构建 UMD（Round A/B）
- 源：`topaz-woa` 仓库 `mesa-overlay`（Mesa freedreno + d3d10umd + WDDM winsys）；本地用 Homebrew clang 23.1.4 + lld-link 交叉构建得到 `out/q2qa660umd.dll`（md5 `0c3fd45a71aa00c2ef1af9a08d9a75e2`，8,439,296 B）。
- UMD 开关（源码实测）：`C:\topaz\umd.enable` 存在或环境变量 `TOPAZGPU_ENABLE` 非空时启用；`C:\topaz\umd.dwmonly` 存在则仅允许 `dwm.exe`；日志开关 `C:\ProgramData\topaz\umd.log.enable`（stderr 写 `umd-<pid>.log`）。
- **Round A**（`out/umdtest/roundA/`，无 `umd.enable`，仅 `TOPAZGPU_ENABLE=1` 的 d3dtest）：`copy/clear/tri` 全过（pixel `ff4080ff`）；`entry.jsonl` 中 `wddm19_umd_gate_file ntstatus=0xC000003A`；DWM 等进程 OpenAdapter 被拒（Header-only UMD logs）。
- **Round B**（`out/umdtest/roundB/`，`umd.enable` + `umd.log.enable` + 修改 SYSTEM hive）：
  - `wddm19_umd_gate_file ntstatus=0`；DWM pid 1660 `umd-1660.log`（471 KB，6079 行）含 3 次 `1080x2400` primary 创建、`DXGI SetDisplayMode`、`DXGI Present #1...`、3 次 `RotateResourceIdentities`、大量 `ResourceCopyRegion`。
  - KMD 计数：`wddm_count_present=742`、`wddm_count_escape=28717`、`msm submits > 8192`，`hangs=0/timeouts=0/scan_direct_flips_fallbacks=0`；scanout pool adopt/reclaim 计数全 0。
  - 截图 `out/umdtest/roundB/out/DWM2/shot1.png`（1080x2400）：桌面/任务栏/弹窗圆角与阴影可见 ⇒ **DWM 硬件合成生效**。
  - **但崩溃**：d3dtest `clear` 在 `D3D11CreateDevice` 崩 `0xC0000374`（`ntdll.dll+0x112c78`）；`out/umdtest/roundB/out/ReportQueue/` 中新报告 `ShellHost.exe`/`Explorer.EXE`/`Windows Terminal`/`d3dtest.exe` 均加载 `q2qa660umd.dll` 并崩溃（`c0000374` 或 `combase+0xf6024 c0000005`）；payload 在第二张截图处卡住，150s 看门狗重启。
  - 注：ReportQueue 中 15 条更早的 `dwm.exe` `dwmcore.dll 889800b4` 崩溃是 UMD 启用前旧回合报告（不含 `q2qa660umd.dll`）。

### 139.2 官方 CI UMD 对照
- 下载 topaz-woa GitHub Actions 最新 artifact（nightly.link `topazgpu-umd-arm64.zip`）→ `out/umdtest/topazci/src/gallium/targets/d3d10umd/topazgpu_d3d10.dll`（md5 `a41f0b9f204d9d32ecce7df5285a53f4`，8,439,808 B；VS2022 clang 19 + MSVC 14.44 link；pdb `cbb487816226cf9956ac5f1bae52ab73`）。
- 源码对比：artifact commit `0cab1dc` 与本地仓库 HEAD `bfe5c15` 的 `mesa-overlay` 与 `.github/workflows/mesa.yml` **无 diff**；差异在工具链（官方 clang 19 + link.exe vs 本地 clang 23 + lld-link，SizeOfCode 差 ~10 KB、初始数据差 ~179 KB、文件差 512 B）。

## 140. Round C（官方 CI UMD）稳定性验证与最终 stay 部署

### 140.1 Round C 真机结果（`out/umdtest/roundC/out/C/`）
- 部署官方 DLL 为 `C:\Windows\System32\q2qa660umd.dll`（`a41f...`）、`umd.enable`、`umd.log.enable`；SYSTEM hive 基于最新拉取修改（`EarlyAttempts=0`、`RebootAtSec=0`、`UserModeDriverName=4×q2qa660umd.dll`、`InstalledDisplayDrivers=q2qa660umd`）；清空 WER ReportQueue；boot 01:36:07 → 回 recovery 01:38:50（163 s，payload 正常收尾）。
- `status.txt`：`copy1..3_rc=0`、`clear1..3_rc=0`、`tri1..3_rc=0`（**9/9 全过**）；`gdi` 三次均 `1080x2400 ok=1 rc=0`；dwm.exe pid 1620 与 explorer.exe pid 5724 全程存活；`wer.txt` 为空（本轮 **0 崩溃**）。
- `umd-*.log`：DWM pid 1620 共 4840 行；`entry.jsonl` 321,951 B。
- 截图 `shot1.png`/`shot2.png`/`shot3.png`（1080x2400）已查看：桌面、任务栏、自绘测试窗口（`testwin.exe`）圆角/阴影清晰正常，无空白 XAML/崩溃。
- **结论**：官方 CI UMD + q2q KMD + `umd.enable` 在真机稳定；此前崩溃来自本地交叉构建产物（工具链/链接差异），最终采用官方 CI DLL。

### 140.2 最终 stay 配置（2026-12-17 01:41）
- 设备：官方 UMD `a41f0b9f204d9d32ecce7df5285a53f4`；`C:\topaz\umd.enable` 存在；无 `umd.dwmonly`；删除 `umd.log.enable`、`umd.env` 与全部 `umd-*.log`（避免长期日志 IO）；清空 WER ReportQueue。
- 当前 SYSTEM hive 重新从设备拉取 → 设置 `Q2qA660Pnp\Parameters\EarlyAttempts=0`、`RebootAtSec=0`（md5 `69c9025a96b1ee5c3526655d558fef7f`），删除 `SYSTEM.LOG1/2` 后推送并再次删除 LOG；推送后设备端 md5 一致。
- `OdinStage3.cmd` md5 `3ad7bf54e9b40c09c3b8961d9f527d12`（stay 版，无 watchdog / 无结尾重启）。
- ESP `OdinQueue` 仅放 `000-heartbeat.cmd`（`out/umdtest/roundD/000-heartbeat.cmd`）：每 ~30 s 向 `S:\HB\heartbeat.txt` 追加时间戳，共 40 次（~20 分钟），**不含任何 shutdown/reboot**，结束后自动退出；用于验证设备不会自动回 recovery。
- 01:41:22 `sync; umount /mnt/win /mnt/esp` → `adb reboot bootloader` → `fastboot set_active a` → `fastboot boot out/uefi-odin-woa-Q2QCRS11.img` 成功（BOOT_SENT 01:41:28）。
- 01:41:32–01:46:33 主机每 10 s 轮询 `adb devices` 共 5 分钟：设备**未回到 recovery**（旧 stay 回合约 118 s 即回）。设备正运行 Windows（Windows 阶段不暴露 adb/无 MTP，USB 列表无手机项属预期）。

- 最终 stay 验证（用户手动正常关机后回收）：心跳 `out/umdtest/roundD/out/heartbeat.txt` 共 18 个 tick（约 9 分钟，tick 1 @ 3:13:22 → tick 18 @ 1:51:07，设备时钟曾回跳），`OdinStage3.log` 显示 `RUN 000-heartbeat.cmd @ 3:13:21.75` 且未到 `end`（40 tick 未跑完即被用户关机）；WER ReportQueue 0；`entry.jsonl` 中 `wddm19_umd_gate_file ntstatus=0`。⇒ stay 模式稳定运行 9+ 分钟，无自动重启/崩溃。

## 141. 下一阶段：D3D 特性覆盖与 Vulkan 实际 GPU 工作验证（Round E，决定 2026-12-17 01:54）

### 141.1 已确认的限制
- Mesa `d3d10umd`（frontend `Device.cpp`/`Adapter.cpp`）只实现 D3D10/10.1 DDI（`D3D10_1_DDI_INTERFACE_VERSION`），最高特性级别 `10_1`；`d3dtest` 只验证了 clear/copy/tri。
- 项目已有 Turnip Vulkan ICD（`C:\Windows\System32\q2qa660vk_arm64.dll` + `.json`，§137 已验证 instance/物理设备枚举），`vkprobe/vkprobe.c` 已包含 stage 6（create device → GEM buffer → `vkCmdFillBuffer 0xCAFEBABE` → fence wait → map 回读），但之前只跑到 stage 3。

### 141.2 新增工具与 Round E payload
- 新写并编译 `diagtools/d3dprobe.cpp` → `out/d3dprobe.exe`（md5 `ddc393fd8f067f0cf0fd6cec45b838a7`，146,432 B，ARM64）：每个子测试独立进程（隔离崩溃），覆盖：
  `adapter`（可请求的最高 FL、单独请求 11_0 的 hr、D3D10_X_HARDWARE_OPTIONS）、`format`（17 种格式 CheckFormatSupport 矩阵）、`tex`（2×2 纹理 SRV/Point sampler 采样四角回读）、`cbu`/`cbmap`（常量缓冲 UpdateSubresource / Map WRITE_DISCARD 二次更新）、`vb`（InputLayout + VB + IB + DrawIndexed）、`depth`（D24S8 + LESS 深度测试三连绘制）、`blend`（50% 红 SRC_ALPHA/INV_SRC_ALPHA 混合黑底）、`msaa`（CheckMultisampleQualityLevels + 4x clear + ResolveSubresource）、`mrt`（2 个 RTV + SV_Target0/1）、`cs`（cs_4_0 StructuredBuffer→RWStructuredBuffer 计算回读 3,5,7,9）。
- 重新构建 `vkprobe/q2qvkprobe.exe`（md5 `84eddb22976f273609c00b4d2d27349d`，21,504 B，含 stage 6）。
- Round E 部署：官方 UMD（`a41f...`）保持；临时启用 `umd.log.enable` 捕获 UMD 日志；SYSTEM 基于最新拉取（13,369,344 B）设 `EarlyAttempts=0`/`RebootAtSec=0`（md5 `d5eff6c612eceb756a9eb8d73c45f6ea`）；清 WER；ESP `OdinQueue\000-d3dprobe.cmd`（md5 `336f8ce81c82306dbebba2f2e8d9d784`）：等 dwm+explorer → 依次跑 11 个 d3dprobe 测试 → `q2qvkprobe 6` → 收集 UMD 日志/WER 列表/进程状态 → `shutdown /r /f /t 5`，240s 看门狗。
- 01:54:20 `fastboot boot out/uefi-odin-woa-Q2QCRS11.img` 启动 Round E。

## 142. Round H1–H6：DWM 0xC00000FD 修复与本地构建稳定性调查（2026-12-17 02:00–03:02）

### 142.1 探测矩阵与合规基线
- `diagtools/d3dprobe6.cpp` → `out/d3dprobe6.exe`（157,184 B，md5 见 `out/umdtest/roundH6/`）在 Round H 扩展了命令：`adapter/format/uv/uvbad/uvfix/texfix/tex/tex2/texload/texload2/texlv/texpos/cbu/cbmap/vb/depth/blend/msaa/mrt/cs/disasm` 等。
- 合规矩阵（CI 官方 DLL 与 H4/H5 上均验证）：除 `uvbad`（意图不通过，rc=1）和 `cs`（d3d10umd 无 compute，rc=1）外，其余 18 项全部 rc=0 PASS；`d3dtest` copy/clear/tri 全部 rc=0。
- `d3dprobe6`/`d3dtest` 覆盖已验证：常量缓冲 update/map、VB+IB DrawIndexed、D24S8 深度测试、alpha blend、MRT(2 RTV)、纹理采样 / SampleLevel / Load / 变体 shader。

### 142.2 DWM `0xC00000FD` 根因与修复（Round H5 真机验证）
- 根因：诊断日志（`umd.log.enable`+`umd.tgsi`）开启时，`Shader_tgsi_translate`/`Shader_xlate` 的巨大栈帧 + TGSI dump 日志触发 DWM 栈溢出（历史 WER 12 条 AppCrash_dwm 全部 `c00000fd`）。
- 修复（源码 `/private/tmp/mesa/src/gallium/frontends/d3d10umd/`）：
  1. `ShaderTGSI.c`：`Shader_xlate` 栈上大对象改为 `MALLOC/FREE` 堆分配。
  2. `topaz_wddm.cpp`：`TopazWddmLogInit` 改用 `INIT_ONCE`/`InitOnceExecuteOnce` 修日志 header 重复竞态。
- Round H5 实测（日志 + TGSI 全开，LocalDumps 生效，153 s 回 recovery）：**0 个新 `AppCrash_dwm`**，`C:\woa-diag\dumps` 无 dwm dump，`dwm.exe`/`explorer.exe` 全程存活；修复有效。H5 新增 WER 仅 `AppCrash_d3dprobe6.exe` ×3。

### 142.3 本地 lld 静态构建随机崩溃（H1–H6）
- 现象：本地 clang-cl 19.1.7（及 23.1.4）+ lld-link + `/MT` 静态 CRT 构建的 DLL，在 probe6/d3dtest 上 ~2–8% 进程随机崩：`0xC0000374`（HEAP_CORRUPTION）或退出期 `0xC0000005`；CI 官方 DLL（VS clang19 + MSVC link.exe，md5 `a41f0b9f204d9d32ecce7df5285a53f4`）稳定。
- Round H5（日志开）：38 进程 3 崩（d3dprobe6 `uv`/`texload` = `0xC0000374`，`msaa` 打印 `rc=0` 后在静态 CRT `_execute_onexit_table` 解码指针 AV）。3 份 dump 在 `out/umdtest/roundH5/dumps/`。
- Round H6（关日志，5×12 probe6 + 5×3 d3dtest，240 s 看门狗，144 s 回 recovery）：75 测试 2 崩（`p1_blend`、`p3_uv` 均 `0xC0000374`；d3dtest 15/15 PASS；dwm/explorer 存活；无新 dwm 崩溃）。新 dump 在 `out/umdtest/roundH6/dumps/`，符号化栈显示 `p1_blend` 崩溃线程 tid 8360 为 freedreno ir3 异步编译 worker：`thread_start`←`compile_variant`(`ir3_shader.c:217`)←`nir_algebraic_impl`(`nir_search.c:901`)←`nir_instr_worklist_create`←`_malloc_base`←ntdll `RtlAllocateHeap` 报堆损坏；`p3_uv` 主线程在 d3d11 路径 ucrtbase malloc 报堆损坏（与 H5 一致）。⇒ 与日志无关。
- 已排除：`/merge:.tls=.rdata`（H4 仍崩）、关日志（H6 仍崩）、仅 `InitOnce`（只修日志竞态）。
- **根因发现（2026-12-17 03:05）**：对比构建产物发现本地 lld 链接命令把 `libcmt.lib libvcruntime.lib libucrt.lib` 排在 Mesa 静态库**之前**，导致 `thrd_create/mtx_*/cnd_*/call_once` 被解析为 `libvcruntime.lib(threads.obj)`（MSVC C11 threads，带 TLS callback `tssTlsCallback`、`.tls` 布局仅 0x800f、TLS callbacks 表非空），Mesa 自己的 `threads_win32.c` 从未被链接进去（`.tls` 中缺 `impl_current_thread`）。CI 官方 DLL 反汇编证实其 TLS 布局 0x8020、访问 `impl_current_thread` offset 0x8010、TLS callbacks 为空，即使用 Mesa `threads_win32.c`。
- 修复：修改 `mesa-build/bin19/lld-link` wrapper，把 `libcmt.lib/libvcruntime.lib/libucrt.lib` 移到所有 Mesa 库之后；重链后新 DLL `.tls`=0x8020、TLS callbacks 为空、`x18,#0x58` 访问点 5 处与 CI 一致（md5 `b9b292a8c3473b0973865c72dd7f1909`，8,362,496 B，含 H5 DWM 修复 + BC7 patch）。

### 142.4 BC6H/BC7 格式支持与新探针（待真机验证）
- `Format.cpp` 增加 BC6H_TYPELESS/UF16/SF16 → `BPTC_RGB_UFLOAT/FLOAT`；BC7_TYPELESS/UNORM → `BPTC_RGBA_UNORM`；BC7_UNORM_SRGB → `BPTC_SRGA`(sRGB 宏)；`FormatDeTranslate` 反向映射同步（备份 `/private/tmp/Format.cpp.bak`）。确认 freedreno fd6 格式表已有 4 种 BPTC 格式（`src/freedreno/fdl/fd6_format_table.c:328-331`）。
- `diagtools/d3dprobe7.cpp` → `out/d3dprobe7.exe`：新增 `fmt2`（打印 BC6H/BC7/BC4/BC5/SNORM CheckFormatSupport）与 `bc7`（4×4 BC7_UNORM mode6 纯白块，sampler 采样四角期望 `0xffffffff`）。`bc7` 的 SHADER_SAMPLE 检查位曾误写 0x80（TEXTURECUBE），已改为 0x200 并重编（新 md5 `c917ef3b4e7ef9d29cae0411907830d8`）；Round H7 先部署的是旧版 `26a57a780f515ae056335b3d903376d5`（其 fmt2 仍可读出真实 support 位）。

### 142.5 Round H7（进行中，03:06:43 BOOT_SENT）
- 部署：新 DLL `b9b292a8...` → `C:\Windows\System32\q2qa660umd.dll`（已核对 md5），`d3dprobe7.exe`（旧 guard 版）→ `C:\woa-diag\`，日志关闭，本地 `\topaz\umd.enable` 保留，LocalDumps 保留。
- payload `out/umdtest/roundH7/000-h7.cmd`（300 s 看门狗，结尾 `shutdown /r /f /t 5`）：等 dwm+explorer 后就绪 → 首轮 `adapter/format/fmt2/bc7` → 5 轮 ×21 个 probe7 命令（含 `uv/uvbad/uvfix/texfix/texload/texload2/texlv/texpos/tex/tex2/mrt/depth/blend/cbu/cbmap/vb/msaa/bc7/format/fmt2/cs`）+ 5×(copy/clear/tri) d3dtest → 收集 tasklist/WER/dumps → 自动重启回 recovery。
- 目标：验证新链接 DLL 在多轮多进程下的稳定性（对比 H6 的 2/75 崩溃），并读取 `fmt2`/`bc7` 真机结果。

## 143. Round H8（MSAA 首版）失败诊断与 H8iso1 隔离验证（2026-12-17 03:06–03:32）

### 143.1 H8 失败现象
- H8 DLL（`out/umdtest/roundH8/topazgpu_d3d10.dll`，md5 `b229b20bde57eb4d8da803756b5008fc`，8,363,520 B；5 处源码改动：`State.h SUPPORT_MSAA 1`、`Device.cpp` MSAA caps/quality、`Resource.cpp ResolveSubResource`、`Rasterizer.cpp multisample`、`OutputMerger.cpp nr_samples`）真机启动后：probe8 全 28 项 `D3D11CreateDevice: hr=887a0020 fl=0` rc=1；d3dtest 3 项同样失败（输出 `EXCEPTION e06d7363 at KERNELBASE.dll+0x124464`，栈在 `d3d11.dll` 内，即 runtime 内部 C++ 异常 → `DXGI_ERROR_DRIVER_INTERNAL_ERROR`）；DWM 生成 3 个 dump（`dwm.exe.{1572,4828,6360}.dmp`）+ 3 条新 WER `AppCrash_dwm.exe_...`（`0x889800b4` @ `dwmcore.dll+0x27bde4`，dump 模块列表无 `q2qa660umd.dll`，有 d3d11/Warp）。
- KMD 日志（`/private/tmp/q2q_entry_h8.jsonl`）对比 H7（`q2q_entry_h7.jsonl`）：record ~2512 前完全一致；首个分歧在 DWM 的 UMD 设备创建——H8 中 create_device 后分配 h1..h14/~16 个 gem 随即全部 gem_close + `msm_release_owner` + `ddi_destroy_device`，反复重试（最终 `wddm_count_create_device=107/destroy=104`）；KMD 全程运行（uptime 80s），且 H8 有 1 次 preempt（H7 为 0）。
- SYSTEM hive 检查（`SYSTEM.postH8`）：`Q2qA660Pnp` Type=1 Start=3、`UserModeDriverName`×3、`EarlyAttempts=1` 等全部正常 → 排除 hive 损坏。

### 143.2 H8iso1 隔离验证（只换回 H7 DLL，hive 不动）
- 部署（`/private/tmp/deploy_iso1.sh`）：System32 UMD 换回 H7 稳定版 `b9b292a8c3473b0973865c72dd7f1909`，SYSTEM hive 与日志开关均不动；payload `out/umdtest/roundH8iso1/000-iso1.cmd`（300 s watchdog，`adapter/format/msaa` + `d3dtest tri`）。
- 结果（`out/umdtest/roundH8iso1/out/`）：BOOT 03:29:56 → recovery 03:31:45（t=99s）；`status.txt` `adapter/format/msaa/d3dtest_tri` 全 rc=0；`adapter` `fl=a000`、`CreateDevice(11_0) hr=887a0004`、`format` 17 格式正常；`msaa`（H7 SUPPORT_MSAA=0）`q=0` 并 SKIP/PASS；`d3dtest tri` glReadPixels `pixel[0,0]=ff4080ff`；dwm PID 1524、explorer PID 5280 存活；dumps 空；WER diff 为空（0 新增）。
- **结论**：当前 SYSTEM hive 与启动流程完全正常；H8 失败是 **H8 新 UMD 改动**本身引起（非 hive/非链接/非环境）。分析最可能为 H8 `CheckFormatSupport`/`CheckMultisampleQualityLevels` 返回不一致的 MSAA 组合（例如 BC1 等非 RT 格式被置 `MULTISAMPLE_LOAD` 而无 `MULTISAMPLE_RENDERTARGET`；深度格式 quality(4)=1 但 caps 无 MSAA_RT），在 `D3D11CreateDevice` 期间被 runtime 校验拒绝。

### 143.3 设备状态（H8iso1 拉取后）
- recovery，ADB `ODIN_SERIAL_PLACEHOLDER`；`/mnt/win`、`/mnt/esp` 挂载中；System32 UMD = H7 `b9b292a8...`；SYSTEM on-disk md5 `ad2c6396513b8f46f02352ac09c5265a`（`EarlyAttempts=2`，**下次启动前必须重置 0**，RebootAtSec=0）；`C:\woa-diag\dumps` 空；WER ReportArchive 30 条基线（含 H8 3 条 dwm）；`S:\H8iso1` 留存。

## 144. Round H9（MSAA caps 一致化修复 + UMD 调用日志 + probe8 全量矩阵，进行中）

- 源码改动（`/private/tmp/mesa/src/gallium/frontends/d3d10umd/Device.cpp`）：
  - `CheckFormatSupport` 重写：先算 `rt/ds/st`；`msaa_rt = rt && is_format_supported(...,4,4,RENDER_TARGET)`，`msaa_ds = ds && is_format_supported(...,4,4,DEPTH_STENCIL)`；`MULTISAMPLE_RENDERTARGET` 在 `msaa_rt || msaa_ds` 时设置（深度格式不再被 RT-only 分支困住）；`MULTISAMPLE_LOAD` 仅在 `st && (msaa_rt||msaa_ds) && 4x sampler` 时设置（消除非 MSAA 格式非法置位）。
  - `CheckMultisampleQualityLevels` 重写：`SampleCount==1 → q=1`；2/4 且与上面同一谓词成立 → q=1；其余 0；输出统一日志。
  - 新增 `TopazWddmLogf` 追踪：`CreateDevice ifc=...` / `CreateDevice ok` / `DestroyDevice` / `CFS fmt=%d caps=%08x (rt/ds/st)` / `CMQL fmt=%d sc=%u q=%u`。
- 构建：`out/umdtest/roundH9/topazgpu_d3d10.dll` md5 `d8fb68f071f3f9530e00d9db4a989549`（8,364,032 B）；payload `out/umdtest/roundH9/000-h9.cmd` md5 `006629ebdb1319db8ea7027adf705e17`（4874 B，CRLF，300s watchdog，probe8 全 25 命令 + d3dtest copy/clear/tri + 收集 `C:\ProgramData\topaz\umd-*.log` 到 `S:\H9\logs`）。
- 部署（`/private/tmp/deploy_h9.sh`，03:35:15 BOOT_SENT）：离线重置最新 SYSTEM `EarlyAttempts=0/RebootAtSec=0`（host 改后 md5 `3398d7bd8726c372d1493cd808eb558a`，删 SYSTEM.LOG1/2）；推送 H9 DLL、probe8、payload；**开启** `C:\ProgramData\topaz\umd.log.enable` 以便抓取 DWM/探针 UMD 调用日志；清除旧 umd-*.log / dump / WER queue；UMD_ENABLE_OK、LOG_ON_OK 核对通过后 `umount` → bootloader → `fastboot set_active a` → `fastboot boot out/uefi-odin-woa-Q2QCRS11.img`。
- 待回 recovery 后拉取结果并更新本节。

### 144.4 H9 真机结果与根因（2026-12-17 03:37–03:44）
- H9 真机（DLL `d8fb68f071f3f9530e00d9db4a989549`，日志开）：probe8 全 28 项 `D3D11CreateDevice hr=887a0020` 仍失败，d3dtest 同样；DWM 重试并崩溃。UMD 日志（`out/umdtest/roundH9/out/logs/umd-*.log`）显示：`CFS fmt=1 caps=00000000`、`CMQL fmt=1 sc=2/4 q=0`，而同族 fmt=2 (`R32G32B32A32_FLOAT`) `caps=0000001f q=1`。
- **根因（逆向 d3d11.dll `0x180040100–0x180040530`）**：设备创建时 runtime 遍历格式族（表 `0x3b7180`，116 族）校验 MSAA 一致性：
  - 父格式 CFS 仅以 `caps & 0x8`(MSAA_RT) 查族 flags bit10（`0x3b7180 + idx*0x28 + 0x18`）；父 CMQL `sc=2..31` 存入 `parentQuality[sc]`；
  - 遍历同族 siblings（`entry+8`，跳过父）：非视图格式（viewclass 表 `0x3b42f0` 为 -1）若 `caps&8 != 0` 直接报错；有视图的 sibling `caps&8` 必须与父一致；`caps&8 != 0` 的 sibling CMQL 必须等于 `parentQuality[sc]`，否则 "MSAA quality for parent != child"；`caps&8 == 0` 的 sibling CMQL 必须全 0，否则 "MSAA quality reported to be 0"。
  - FL10_0 viewclass：89/66/67/68/69/21/22/46/47/typeless/BC 为 -1（非视图），其余为 -2（视图）。
- 结论：H9 给 typeless 父格式报 `MSAA_RT=0, q=0` 而 typed 子格式报 `MSAA_RT=1, q=1`，被上述校验拒绝 → 设备创建失败。H10 需按格式族统一 MSAA 报告。

## 145. Round H10（跨格式族 MSAA 一致化修复，2026-12-17 03:44–03:47）— 真机大成功

### 145.1 改动
- `/private/tmp/mesa/src/gallium/frontends/d3d10umd/Device.cpp`：
  - 新增 `MsaaFormatTranslate(DXGI_FORMAT, BOOL *out_excluded)`：将每个 DXGI 格式族的全部成员（typeless/typed/sRGB）映射到同一规范 `pipe_format`，确保同族 `MsaaFormatSupported` 结果与 quality 完全一致；
  - 排除非视图/不可作 MSAA 格式（`*out_excluded=TRUE` → NONE、`caps&8=0`、CMQL sc>=2=0）：21/22 R32_FLOAT_X8X24/X32_TYPELESS_G8X24、89 R10G10B10_XR_BIAS_A2_UNORM、46/47 R24_UNORM_X8/X24_TYPELESS_G8、66 R1_UNORM、67 R9G9B9E5_SHAREDEXP、68/69 R8G8_B8G8/G8R8_G8B8、70..84 BC1–BC5、94..99 BC6H/BC7；
  - 新增 `MsaaFormatSupported(screen, Format, bind)`；`CheckFormatSupport` 的 msaa_rt/msaa_ds 与 `CheckMultisampleQualityLevels`（sc=2/4）共用同一谓词；`MULTISAMPLE_LOAD` 仅在 `!excluded && (msaa_rt||msaa_ds) && 4x sampler view` 时置位。
  - 格式族规范映射：R32G32B32A32_*→`R32G32B32A32_FLOAT`；R32G32B32→`R32G32B32_FLOAT`；R16G16B16A16→`..._FLOAT`；R32G32→`R32G32_FLOAT`；19/20(R32G8X24)→`Z32_FLOAT_S8X24_UINT`；23-25→`R10G10B10A2_UNORM`；27-32→`R8G8B8A8_UNORM`；33-38→`R16G16_FLOAT`；39-43→`R32_FLOAT`；44/45→`Z24_UNORM_S8_UINT`；48-52→`R8G8_UNORM`；53-59→`R16_UNORM`；60-64→`R8_UNORM`；87/90/91→`B8G8R8A8_UNORM`；88/92/93→`B8G8R8X8_UNORM`；其余走 `FormatTranslate`。
- 构建：`out/umdtest/roundH10/topazgpu_d3d10.dll` md5 **`1f8a3b91877ad5e7d5848c73931f1543`**（8,364,544 B）。payload `out/umdtest/roundH10/000-h10.cmd` md5 `63f49b6da270175b310f69ab268c149c`（4919 B，CRLF，300 s watchdog，probe8 25 命令 + d3dtest copy/clear/tri，收集 `umd-*.log` 到 `S:\H10\logs`）。脚本 `/private/tmp/deploy_h10.sh`、`/private/tmp/pull_h10.sh`（pull 改用 `/dev/block/by-name/{esp,win}`，本轮块设备名从 sda* 变为 sdb*）。

### 145.2 真机结果（`out/umdtest/roundH10/out/`）
- BOOT 03:44:40 → recovery 03:47:30（t=159 s 正常全程）；**0 新 WER**，**0 crash dump**，dwm.exe PID 1504 存活、explorer.exe PID 5244 存活，D3D11CreateDevice 成功。
- `status.txt`：**25/29 PASS**（rc=0）：`adapter/format/fmt2/tex/mrt/depth/blend/cbu/cbmap/vb/cube/mip/array/srgb/stencil/blend2/inst/query/floatrt/subres/msaa/msaa2?` 中除下列 4 项外全部 rc=0；d3dtest copy/clear/tri 全 rc=0。
- UMD 日志验证：fmt=1 caps=`00000008`、CMQL 2x/4x=1；fmt=2 caps=`0000001f`、q=1；设备创建成功。
- **`msaa` PASS**：quality 2x/4x q=1、8x q=0；CreateTexture2D MSAA 4x hr=0；clear+resolve `ff4080ff` PASS。
- **`msaa2` 除 1 子项外 PASS**：RGBA8 1x/2x/4x q=1/8x=0；RGBA16F 4x q=1；D24S8 2x/4x q=1；support RGBA8=`017ef3f3` D24S8=`003310b0` MSAA_RT=`00200000` MSAA_LOAD=`00400000`；4x clear+resolve `ff4080ff` PASS；2x `ff00ff00` PASS；4x 边缘 x9=`ff0000ff` PASS、x11=`ff000000` PASS；4x D24S8 创建 hr=0、深度 z0.5 red PASS / z0.8 rejected PASS。唯一 FAIL：`edge.x10` got=`0xff000080` expect=`0x800000ff` tol12 —— **驱动输出正确**（黑底 alpha=1 上红色 50% 覆盖 → R=128, A=255），probe8 期望值把 R/A 写反，属 probe 期望 bug，H11 改 probe。

### 145.3 剩余 4 个失败项（H11 目标）
1. `genmip` rc=1：4x4 MipLevels=3 RT|SRV 创建 hr=0，RTV/SRV ok；mip0 绘红后 `GenerateMips(srv)`，采样 lod1 got `00000000` expect `ff0000ff` FAIL。疑点：`GenMips`→`util_gen_mipmap`→`pipe->blit` 同资源 mip0→mip1 路径或 SRV `first_level/last_level` / 缺少 flush。
2. `raster` rc=1：scissor out black / in green PASS；cull `fccw0=ff000000 fccw1=ff000000`（期望一红一黑）FAIL。测试用 `vsTri` 局部数组 `float2 v[3]` 经 indexable temp 相对寻址，疑 `ShaderTGSI.c` indexable temp/相对索引翻译出错导致几何无效，或 front_ccw 映射。
3. `shader2` rc=1：ddx>0 PASS、loop PASS、discard/clip 全 PASS；仅 `branchCb` FAIL：`if (z > 0.25) return color; return green;` z=0.5 期望红却得绿（走了 else 分支）。疑 PS 常量缓冲 c1.x 读取或 IF/ELSE/ENDIF 翻译（ShaderTGSI.c ELSE/ENDIF 走通用 ureg_insn 未发 label token）。
4. `msaa2.edge.x10`：probe 期望 bug（见上），驱动数学正确。

### 145.4 设备状态（H10 拉取后）
- recovery，ADB `ODIN_SERIAL_PLACEHOLDER`；`/mnt/esp`、`/mnt/win` 已用 `by-name` 挂载；System32 UMD = H10 `1f8a3b91...`；SYSTEM on-disk md5 `74c64a31fb321dd3c5ec3e5bbe05c3ca`（**下轮部署前必须重置 EarlyAttempts=0/RebootAtSec=0**）；WER 基线 `31` 条（`/private/tmp/wer_archive_before_H10.txt`）；dumps 空；`C:\ProgramData\topaz\umd.log.enable` 仍开启；`S:\H10` 留存；OdinQueue 有 `000-h10.cmd` 残留（部署前清）。

## 146. Round H11（4 项失败全修 + probe8 全量回归，2026-12-17 03:57–03:59）— 真机全绿

### 146.1 改动（源码备份 `/private/tmp/*.h10`）
- `diagtools/d3dprobe8.cpp`：
  - `TestGenMip` 补 `td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;`（此前缺该标志，D3D11 runtime 不调用驱动 GenMips，mip1 保持 0）；
  - `msaa2.edge.x10` 期望 `0x800000ffu` → `0xff000080u`（黑底 alpha=1 上 50% 红覆盖，R=128/A=255）。
- `/private/tmp/mesa/src/gallium/frontends/d3d10umd/ShaderTGSI.c`：
  - `DCL_INDEXABLE_TEMP` 改用 `ureg_DECL_array_temporary(ureg, count, false)` 声明真实 TGSI 临时数组，并用 `ureg_dst_array_register(TGSI_FILE_TEMPORARY, arr.Index + i, arr.ArrayID)` 填充 `sx->temps[]`；`tgsi_to_nir` 因此创建 NIR array var，`UARL` 相对索引生效（修 `raster` cull 退化三角形）。
- `/private/tmp/mesa/src/gallium/auxiliary/nir/tgsi_to_nir.c`：
  - 新增 `ttn_emit_output_stores`（原 `ttn_add_output_stores`）；嵌套（非顶层）`RET` 先立即输出 store 到 output 变量，再 `nir_jump(b, nir_jump_return)` 并置 `has_nested_returns`；解析结束后若 `has_nested_returns` 调用 `nir_lower_returns(shader)`（修 `shader2.branchCb` 提前 return 被后续输出覆盖）；
  - ADDRESS 寄存器由单个 `addr_reg` 扩展为 `addr_regs[]` 数组（按声明索引存/取），避免多相对操作数复用时索引冲突。
- `/private/tmp/mesa/src/gallium/frontends/d3d10umd/Shader.cpp`：`GenMips` 增日志 `GenMips tex=WxH lvN fmt=F view lv a..b layer c..d` 与 `GenMips ret=%d`（仅在 `umd.log.enable` 时输出）。

### 146.2 构建与部署
- UMD：`out/umdtest/roundH11/topazgpu_d3d10.dll` md5 **`029b45633e519f1cd784162fb9dd5462`**（8,367,616 B）。
- probe8：`out/d3dprobe8.exe` md5 **`bf608b041979952ed955d026c8f76d03`**（193,536 B）。
- payload：`out/umdtest/roundH11/000-h11.cmd` md5 `c0cfb7fe7ebb0158aec12c456b181e06`（4,938 B，CRLF，300 s watchdog，先跑 4 个原失败项，再跑其余 probe8 与 d3dtest copy/clear/tri，收集日志到 `S:\H11\logs`）。
- 部署（`/private/tmp/deploy_h11.sh`）：最新 SYSTEM 离线重置 `EarlyAttempts=0/RebootAtSec=0`（host md5 `061d85696c70c1ca33e8f30952625126`）、删 SYSTEM.LOG1/2、push 核对 md5、清 dumps/WER queue/old logs、touch umd.log.enable、`sync; umount`；BOOT 03:57:25 → recovery 03:59:56（t=151 s）。

### 146.3 真机结果（`out/umdtest/roundH11/out/`）
- **`status.txt`：28/28 全部 rc=0**（probe8 25 项：genmip/raster/shader2/msaa2/adapter/format/fmt2/tex/mrt/depth/blend/cbu/cbmap/vb/cube/mip/array/srgb/stencil/blend2/inst/query/floatrt/subres/msaa；d3dtest copy/clear/tri 全 rc=0）。
- **0 新 WER**（ReportArchive 与 before 基线 diff 为空）、**0 crash dump**（`C:\woa-diag\dumps` 空）、`dwm.exe` PID 1492 存活、`explorer.exe` PID 5368 存活。
- 关键输出：
  - `genmip`：`CreateTexture2D(genmip) hr=0`，`genmip.lod1(red): got=ff0000ff expect=ff0000ff -> PASS`；UMD 日志 `GenMips tex=4x4 lv2 fmt=53 view lv 0..2 layer 0..0` / `GenMips ret=1`（确认驱动 util_gen_mipmap 执行成功）。
  - `raster`：scissor out black PASS / in green PASS；`raster.cull.fccw0=ff000000 fccw1=ff0000ff -> PASS`。
  - `shader2`：ddx/loop/branchCb(red PASS)/discard/clip 全 PASS。
  - `msaa2`：`edge x9=ff0000ff x10=ff000080 x11=ff000000`，三项 PASS；D24S8 4x 深度测试 PASS；rc=0。
- 日志扫描 `logs/umd-*.log` 未见 `nested RET`/`unknown TGSI`/`unsupported`/assert 文本。

### 146.4 设备状态（H11 拉取后）
- recovery，ADB `ODIN_SERIAL_PLACEHOLDER`；`/mnt/esp`、`/mnt/win` 已挂载；System32 UMD = H11 `029b4563...`；SYSTEM on-disk md5 `db8e5bbcbb49d9902af2b2ea4b797a1e`（**下轮部署前必须基于最新拉取重置 EarlyAttempts=0/RebootAtSec=0**）；`C:\ProgramData\topaz\umd.log.enable` 仍开启；`S:\H11` 留存；OdinQueue 有 `000-h11.cmd` 残留。
- 下一步（H12）：全量探针（含未跑过的 probe8 命令）+ ≥100 进程压测验证稳定性 → 关闭诊断日志/清 dumps/WER queue/恢复 `OdinStage3_stay.cmd` → 正常开机驻留验证；之后转入音频 round。

## 147. Round H12（剩余 probe8 命令 + 120 进程压测 + GPU 收尾清理，2026-12-17 04:01–04:03）— GPU D3D10 收尾完成

### 147.1 payload
- `out/umdtest/roundH12/000-h12.cmd` md5 `6b2eb29abc221f1ff4091cef87fa0a09`（3,796 B，CRLF，600 s watchdog）：
  1. 补跑 probe8 剩余命令：`uv/uvfix/texfix/tex2/texload/texload2/texlv/texpos/disasm/uvbad/bc7/cs`；
  2. 收集该阶段 `umd-*.log` 到 `S:\H12\logs`，删除 `C:\ProgramData\topaz\umd.log.enable`（日志关闭生效）；
  3. 压测 120 进程：`60×d3dtest tri` + `40×d3dprobe8 msaa2` + `20×d3dprobe8 shader2`（输出丢弃，失败计数写入 status）；
  4. 收集 tasklist/WER/dumps，`shutdown /r /f /t 5`。
- 部署（`/private/tmp/deploy_h12.sh`）：基于最新 SYSTEM 重置 `EarlyAttempts=0/RebootAtSec=0`（host md5 `663fc79719e4e31ea4f631f5e9228874`）；BOOT 04:01:07 → recovery 04:03:38（t=141 s）。

### 147.2 真机结果（`out/umdtest/roundH12/out/`）
- 补充 probe8：`uv/uvfix/texfix/tex2/texload/texload2/texlv/texpos/disasm` 全 **rc=0（PASS）**；`uvbad`、`bc7`、`cs` rc=1 属已定性预期（`BC7_UNORM CheckFormatSupport hr=80004005`、`CreateComputeShader(cs_4_0) hr=80070057`、uvbad 为 probe7 旧 UV 未修复路径）。
- **压测 120/120 全部 rc=0**（`status.txt` 无任何 `stress_*_fail` 记录，`stress_done` 04:02:56）；dwm PID 1528、explorer PID 5288 存活；**0 新 WER**（Archive 31 条 baseline diff 空）、**0 dump**、日志无 Exception/TGSI 异常。
- `topaz_end.txt` 确认 `umd.log.enable` 已由 payload 删除，压测期间无新日志文件产生。

### 147.3 GPU 收尾清理（recovery 完成）
- 删除 `C:\ProgramData\topaz\umd-*.log/umd.log.enable/umd.env/umd.tgsi`（目录现为空）、清空 `C:\woa-diag\dumps` 与 WER ReportQueue、删除 `C:\OdinRun\000-h12.cmd` 与 `S:\OdinQueue\*.cmd`；`C:\topaz\umd.enable` 保留（UMD_ENABLE_OK）。
- `C:\OdinStage3.cmd` md5 `3ad7bf54e9b40c09c3b8961d9f527d12` 与 `out/OdinStage3_stay.cmd` 一致（stay 模式已驻留，ESP OdinQueue 空 → 正常开机驻留 Windows）。
- 最终 SYSTEM hive 重新拉取重置 `EarlyAttempts=0/RebootAtSec=0` 并校验（host/设备 md5 `03f4456fd4c7fc2c14e7634009b54648`，LOG1/2 已删）；System32 UMD = H11 `029b4563...`；probe8 = `bf608b04...`。
- **GPU D3D10 阶段结论**：全部 probe8 合规命令 + d3dtest 全绿，补测命令与 120 进程压测 0 崩溃；诊断日志已关闭清理；GPU 收尾完成。下一步按用户优先级进入音频（ADSP/ADCM/AUCD/AUD miniport）。

## 148. Round AUD8（SSDT_AUDIO v4 `_DEP={\_SB.ADSP}` 真机探针，2026-12-17 04:04–04:09）— 音频起步，v4 方案无效

### 148.1 前期音频现状确认（AUD8 前）
- `System32\drivers` 无任何 qcadcm/qcaucd/qcaudminiport/qcsubsys/qcadsprpc 文件，DriverStore 也无对应包；SYSTEM 无 qcsubsys/qcadcm/qcaucd/QCAUD/qcadsprpc/qcadsprpcd/QCIPC_ROUTER 服务与 `Enum\ACPI\QCOM1A1B`；已有基础 qc 驱动：qcPILC/qcPILFC/qcscm/QcTrEE/qcGLINK/qcGPI/qcgpio/qci2c_i/qciommu/qcipcc/qcpep/qcsmmu/QcSOCPartition/qcwlan8550 等。
- 驱动包已解出在 `out/drv-snd3/`（audio/audio2/audio3/audio4/subsys/ipcrouter/ext_codec/ext_acdb/ext_mini，含全部 INF/SYS/DLL/XML/APO）；INF 绑定链：`ACPI\QCOM1A1B → qcsubsys8350 → ADSP\QCOM1A22 → qcadcm8350 → ADCM\QCOM1AC1 → qcaucd8350 → AUCD\QCOM1A29 → qcaudminiport8350`；旁路 `ACPI\QCOM1A5C → qcadsprpc8350`、`ACPI\QCOM1A82 → qcadsprpcd8350`、`ACPI\QCOM1A0D → QCIPC_ROUTER`。
- 历史结论：aud1 用 SSDT 直接发布 `Device(ADSA){ _HID "QCOM1A1B", _UID One, _SUB "MTP08350", _STA 0x0F, _CRS{同DSDT ADSP} }` 成功枚举 `ACPI\QCOM1A1B\1`（CM_PROB_FAILED_INSTALL）；aud2 手动装 qcsubsys 后变 CM_PROB_FAILED_ADD；aud4/aud5 带 `_DEP` 的 SSDT 设备自身挂起；aud6/aud7 大批量补 Enum 实例键导致登录前卡死。

### 148.2 构建与部署（AUD8）
- `AcpiTables.inf` 取消注释 `ASL|SSDT_AUDIO.aml`（保留 SSDT_GPU2.aml；旧版备份 `/private/tmp/AcpiTables.inf.gpuFinal`）；SSDT_AUDIO v4 为占位 `Device(ADSD){_HID "ODIN00AA", _DEP={\_SB.ADSP}, _STA 0x0F}`。
- `./build-uefi.sh DEBUG` BUILD_RC=0；FVMAIN.Fv 确认 `ODINAUD=1, ODIN00AA=1`；产物 `out/umdtest/roundAUD8/uefi-odin-woa-AUD8.img` md5 `4eb7fed3162308481a54a37fac6735f3`（1,904,640 B）。
- 探针：`out/umdtest/roundAUD8/aud8_probe.ps1` md5 `aa60c9ba5ff0d18f63e58bed4c5e5efb`（只读收集 PnP/Enum/Services/文件/Sound 到 `S:\AUD8\state.txt`）；payload `out/umdtest/roundAUD8/000-aud8.cmd` md5 `0ddf649e595944066e39f120b230acac`（300 s watchdog，等 dwm/explorer，跑 ps1，`shutdown /r /f /t 5`）。
- 部署 `/private/tmp/deploy_aud8.sh`：基于最新 SYSTEM 重置 `EarlyAttempts=0/RebootAtSec=0`、删 LOG1/2；BOOT 04:05:17 → recovery 04:09:37（t=261 s，比 GPU 的 ~141 s 慢）。

### 148.3 真机结果（`out/umdtest/roundAUD8/out/`）
- `status.txt`：ready、`AUD8_PROBE_LINES=112`、probe rc=0；dwm 1556 / explorer 5312 存活；**0 新 WER**；dumps 空；`umd.log.enable` 仍 OFF；System32 UMD 仍 H11 `029b4563...`；`C:\ProgramData\topaz` 仍空（GPU 功能未回归）。
- **结论：SSDT_AUDIO v4 未生效** — Enum 中 `QCOM1A1B/QCOM1A1C/QCOM1A1E/QCOM1A82/QCOM1A22/QCOM1AC1/QCOM1A29` 全部 absent；PnP 连占位 `ODIN00AA` 也未出现（只有 GPU2 的 `ACPI\ODIN00AB\0` prob=28）；`ACPI\QCOM1A5C\2&DABA3FF&0` 存在但 prob=28 无驱动。v4 的占位设备被 `_DEP={\_SB.ADSP}` 自挂起且未拉起 DSDT ADSP，与 aud4/aud5 同型，废弃该方案。

### 148.4 设备状态与下一步
- recovery，ADB `ODIN_SERIAL_PLACEHOLDER`；`/mnt/win`、`/mnt/esp` 已挂载；SYSTEM on-disk md5 `936c298830a509c669423b1911b8d3cb`（**下次启动前必须重新拉取重置 EarlyAttempts/RebootAtSec=0 并删 LOG**）；`S:\AUD8` 留证；OdinQueue 空；`/private/tmp/SYSTEM.aud8base` 为 GPU 收尾基线备份。
- 下一步 **AUD9**：SSDT_AUDIO v5 回到 aud1 验证过的直接发布 `Scope(\_SB){ Device(ADSA){ _HID "QCOM1A1B", _UID One, _SUB "MTP08350", _STA 0x0F, _CRS{0x89,0x06,0x00,0x03,0x01,0x06,0x02,0x00,0x00,0x79,0x00} } }`（无 `_DEP`、不改 hive/驱动，单变量只读探针）；枚举确认后再分步安装 qcsubsys/qcadcm/qcaucd/qcaudminiport/qcadsprpc/QCIPC_ROUTER 驱动链。

## 149. Round AUD9（SSDT_AUDIO v5 直接发布 QCOM1A1B，2026-12-17 04:11–04:16）— 音频 ACPI 节点枚举成功

### 149.1 构建与部署
- `SSDT_AUDIO.asl` 改为 v5（旧 v4 备份 `/private/tmp/SSDT_AUDIO.v4.asl/.aml`）：`Scope(\_SB){ Device(ADSA){ _HID "QCOM1A1B", _UID One, _SUB "MTP08350", _STA 0x0F, _CRS Buffer(0x0B){0x89,0x06,0x00,0x03,0x01,0x06,0x02,0x00,0x00,0x79,0x00} } }`，无 `_DEP`（与 DSDT `\_SB.ADSP` 的 `_CRS` 逐字节一致，`_SUB` 取 `\_SB.PSUB="MTP08350"`）。`iasl -ve` 编译 130 B，0 Errors/Warnings。
- `AcpiTables.inf` 维持启用 `SSDT_AUDIO.aml` + `SSDT_GPU2.aml`；`./build-uefi.sh DEBUG` BUILD_RC=0；FVMAIN.Fv 确认 `ODINAUD=1`、`ADSA`/`QCOM1A1B` 存在、无 `ODIN00AA`；产物 `out/umdtest/roundAUD9/uefi-odin-woa-AUD9.img` md5 `18112c994fe8d7fff966c42bfc86c2e3`（1,904,640 B）。
- 探针 `out/umdtest/roundAUD9/aud9_probe.ps1` md5 `0c02fbcf11bb36890821962953130627`；payload `out/umdtest/roundAUD9/000-aud9.cmd` md5 `f346b6801a6e7a68ee70cdb3596f0a47`（300 s watchdog，只读，不改 hive/驱动）。
- 部署 `/private/tmp/deploy_aud9.sh`：最新 SYSTEM 重置 `EarlyAttempts=0/RebootAtSec=0`（host md5 `cb8b826b642bb58d3b1220daeeaa241c`）；BOOT 04:11:46 → recovery 04:16:01（t=252 s，与 aud1/aud8 的 ~258 s 同量级）。

### 149.2 真机结果（`out/umdtest/roundAUD9/out/`）
- `status.txt`：ready、`AUD9_PROBE_LINES=115`、probe rc=0；dwm 1608 / explorer 5424 存活；**0 新 WER**、dumps 空、`umd.log.enable` OFF；System32 UMD 仍 H11 `029b4563...`。
- **`ACPI\QCOM1A1B\1` 枚举成功**（prob=28 CM_PROB_FAILED_INSTALL，无驱动）：
  - `Enum\ACPI\QCOM1A1B\1`：`Service=`、`Driver=`、`ConfigFlags=64`、`Class=`；HWID `ACPI\VEN_QCOM&DEV_1A1B&SUBSYS_MTP08350, ACPI\QCOM1A1B, *QCOM1A1B`。
  - `ACPI\QCOM1A5C\2&DABA3FF&0`（ARPC）也在（prob=28，无驱动）。
- `ADSP\QCOM1A22 / ADCM\QCOM1AC1 / AUCD\QCOM1A29 / QCOM1A82 / QCOM1A1C / QCOM1A1E` 均 absent（预期，需驱动链逐级创建）；Services 无 qcsubsys/qcadcm/qcaucd/QCAUD/qcadsprpc/QCIPC_ROUTER；Sound/MEDIA 设备为空。结论：v5 路线成立（aud1 复现），ACPI 侧就绪。

### 149.3 下一步 AUD10（已生成并部署）
- 离线装 `qcsubsys`（`out/drv-snd3/subsys/qcsubsys8350.sys` → `System32\drivers`）：Service `qcsubsys`（Type=1/Start=3/ErrorControl=1）+ INF `SUBSYSINST` 参数（`Parameters\DIAG\FreeReservedMemory=1`、`SCSSRestartEnabled=1`、`ADSPRestartEnabled=1`、`CdspRestartEnabled=1`、`SpssRestartEnabled=0`）+ **KMDF 绑定 `Parameters\Wdf\{KmdfLibraryVersion="1.33", WdfMajorVersion=1, WdfMinorVersion=0x21}`**（参考实机 qci2c_i；此前 man2 缺此键） + 类键 `{4d36e97d…}\0100`（DriverDesc/InfPath/InfSection/MatchingDeviceId 等）+ 绑定 `Enum\ACPI\QCOM1A1B\1`（Service/Driver，**ConfigFlags=1 DISABLED** 防止启动期自动启动，按历史 §37.5 建议）。
- payload `out/umdtest/roundAUD10/000-aud10.cmd` md5 `a7a0ef57bf2e62695b9331070b7d1a7d`（200 s watchdog）：桌面就绪后先 pre 探针，再 `Enable-PnpDevice -InstanceId 'ACPI\QCOM1A1B\1' -Confirm:$false` 观察 7 s，采集 qcsubsys 服务/设备状态、ADSP/ADCM/AUCD 子设备、Kernel-PnP/SCM 事件与 `Services\qcsubsys` 注册表，写 `S:\AUD10\post.txt` 后 `shutdown /r /f /t 5`。若驱动挂死由 watchdog 兜底回 recovery（`fastboot boot` 仅临时引导，普通重启回 TWRP recovery，可离线改回 hive）。
- `aud10_probe.ps1` md5 `ad94ab005327ba8de267961d48bd0a04`；`aud10_enable.ps1` md5 `b604e41f7ca592c351759ca6f81b6459`；部署脚本 `/private/tmp/deploy_aud10.sh`（含 `/private/tmp/aud10_mkhive.sh` 离线改 hive）。

## 150. Round AUD10（qcsubsys 首步安装 + KMDF Wdf 键 + 运行时手动启用，2026-12-17 04:16–04:21）— 驱动加载面打通，AddDevice 仍失败（prob 31）

### 150.1 构建与部署
- 复用 AUD9 固件（SSDT v5）。离线改 hive `/private/tmp/aud10_mkhive.sh`（host md5 `e41b321ddfbc33238fd13cbb41929d27`）：
  - `System32\drivers\qcsubsys8350.sys`（md5 `e63b9f1fef827d61733bba41553ceb2d`）。
  - Service `qcsubsys`：Type=1/Start=3/ErrorControl=1，ImagePath `\SystemRoot\System32\drivers\qcsubsys8350.sys`，`Owners=qcsubsys8350.inf`；INF `SUBSYSINST` 参数（`Parameters\DIAG\FreeReservedMemory=1`、`SCSSRestartEnabled=1`、`ADSPRestartEnabled=1`、`CdspRestartEnabled=1`、`SpssRestartEnabled=0`）；**`Parameters\Wdf\{KmdfLibraryVersion="1.33", WdfMajorVersion=1, WdfMinorVersion=0x21}`**（实机模板取自 `Services\qci2c_i\Parameters\Wdf`；此前 man2 缺此键）。
  - 类键 `{4d36e97d…}\0100`（DriverDesc/ProviderName/DriverDate/DriverVersion/InfPath/InfSection/MatchingDeviceId）。
  - 绑定 `Enum\ACPI\QCOM1A1B\1`：Service=qcsubsys、Driver=`{4d36e97d…}\0100`、**ConfigFlags=1（DISABLED）**，避免启动期自动启动（历史 §37.5 建议）。
- payload `000-aud10.cmd` md5 `a7a0ef57bf2e62695b9331070b7d1a7d`（200 s watchdog）：桌面就绪→pre 探针→`Enable-PnpDevice -InstanceId 'ACPI\QCOM1A1B\1' -Confirm:$false`→观察 7 s→采集状态/事件/注册表→`shutdown /r /f /t 5`。BOOT 04:16:30 → recovery 04:21:09（t=279 s）。

### 150.2 真机结果（`out/umdtest/roundAUD10/out/`）
- `pre.txt`：启动后设备 `ACPI\QCOM1A1B\1` **prob=22（CM_PROB_DISABLED）**，符合 ConfigFlags=1；`qcsubsys` 服务存在 Stopped；无新设备。
- `post.txt`：`Enable-PnpDevice` 2.5 s 返回 OK；**3 s 后设备 prob=31（CM_PROB_FAILED_ADD）**，qcsubsys 服务 Stopped；`ConfigFlags` 已持久化为 0；`Enum\ACPI\QCOM1A22`、`Enum\ADSP` 仍未出现；dwm 1552 / explorer 5352 存活；**0 新 WER / 0 dump**；系统未卡死（aud6/aud7 卡登录未复现）。
- 关键进展：**KMDF 绑定生效** — 驱动被 PnP 正确加载并进入 EvtDeviceAdd；注册表出现驱动自建的 `Services\qcsubsys\SharedState\WppRecorder_TraceGuid={8601dcb7-ca1a-48b7-91b4-e113b7d2a655}` 与 `Services\qcsubsys\Enum\{Count=1,NextInstance=1,0=ACPI\QCOM1A1B\1}`，说明 WdfVersionBind/DriverEntry 成功（不再是 aud2 缺 Wdf 键时的加载失败）。无 219 加载失败事件 ⇒ EvtDeviceAdd 返回失败。
- **失败根因线索（两处缺失）**：
  1. `qcsubsys8350.sys` 的 UTF-16 字符串含 QMI/QCCI over IPC router（`ipc_router_core_open_with_options`、`IPCR_INTERFACE wait timed out`、`ipc_router_core_find_all_servers`）和 RPE（`_openRpenIoTarget`），以及 `\Device\PIL`、`\Device\RPEN`；当前系统**未安装 QCIPC_ROUTER**（IPC0 `ACPI\QCOM1A0D` prob=28）。
  2. 字符串含 `ImagePath`、`AdspLicensePath`、`AmssSwImagePath`、`BinaryPath`、`Interfaces`、`PathMappingKeyName`、`SubsysUefiLoadedImageAction`、`UefiLoadedImageTZProcID`、`Resources\BinaryPath` —— 对应驱动包扩展 `out/drv-snd2/ext_adsp/SurfaceDuo2_ext_adsp8350.inf` 的 HKR 配置（ADSP\ImagePath=`%13%\qcadsp8350.mbn`、RPEC/Interfaces GUID、MANU、Mappings、Resources\BinaryPath=`%13%\RADS.bin`、ADSP_PDInfo、ADSP_Children[Desktop\0=SLM1, Desktop\1=ADCM/QCOM1A22]、HashMapping_ADSP），以及固件 `qcadsp8350.mbn`(15 MB)、`RADS.bin`、`ADSP\` 目录 76 文件 148 MB；当前设备均不存在（System32 只有 GPU 的 qcdxkmsuc/qcvss .mbn）。
  - 实机注册表规律核实：普通 `[DDInstall]` 的 HKR → 驱动键 `Control\Class\{...}\<nn>`（如 qcsmmu 0051 的 `Resources\SMMU`）；`[DDInstall.HW]` 的 HKR → 设备实例硬件键，扩展 INF 的 `.HW` 值实测落在 `Enum\...\inst\Device Parameters\...`（qciommuext8350 的 `ExtInfApplied` 实证，见 QCOM1A8F\0/1）。

### 150.3 下一步 AUD11（已部署）
- 安装 **QCIPC_ROUTER**（`qcipcrouter8350.sys` + `qsocketipcrum.dll`）：Service `QCIPC_ROUTER`（Type=1/Start=3/ErrorControl=1）+ `Parameters\{ProcessorID=1, NumTransports=5, 0..4 五组 SMEM/IPCRTR/RemoteSS=mpss,lpass,dsps,cdsp,wpss/Options=0/MaxIntents=4/0..3{Size:Count}=0x80:16,0x200:8,0x480:5,0x2080:1}` + `Parameters\Wdf\{KmdfLibraryVersion=1.33, WdfMajorVersion=1, WdfMinorVersion=0x21}` + 类键 `{4d36e97d…}\00f0` + 绑定 `Enum\ACPI\QCOM1A0D\2&daba3ff&0`（**ConfigFlags=1 DISABLED**）。
- AUD10 的 qcsubsys 绑定保留并将实例 `ConfigFlags` 重置为 1（启动期不抢跑）；payload `out/umdtest/roundAUD11/000-aud11.cmd` md5 `325cd8a4802e3dba6a664d8374d7e568`（220 s watchdog）：桌面后先 `Enable-PnpDevice` IPC0 → 4 s → 写 `S:\AUD11\step1_ipc.txt`（含状态/事件/子设备）→ 再 `Enable-PnpDevice` qcsubsys → 8 s → 写 `S:\AUD11\step2_sub.txt` → 重启。
- `aud11_probe.ps1` md5 `60b12fc4a379c64564a4d896948b267f`；`aud11_enable.ps1` md5 `c1456a0c4113c72e519d18bdd601e915`；部署 `/private/tmp/deploy_aud11.sh`（含 `/private/tmp/aud11_mkhive.sh`）。
- 预期：step1 显示 IPC0 Running；step2 若 qcsubsys 仍 prob=31 则证明还需 ext_adsp HKR 配置+固件（AUD12 安装 ext_adsp 配置与文件，必要时把 SSDT `_SUB` 改为 `AND08350` 以匹配扩展 HWID `SUBSYS_AND08350`）。

## 151. Round AUD11（QCIPC_ROUTER 安装 + 按序启用 IPC0→qcsubsys，2026-12-17 04:23–04:28）— IPC0 打通，qcsubsys 仍 AddDevice 失败

### 151.1 构建与部署
- 基于 AUD10 后的 SYSTEM（host 端离线改 hive `/private/tmp/aud11_mkhive.sh`，md5 `a4ba23d2e721238c3f609acb0c83999f`）：
  - 安装 IPC router：`System32\drivers\qcipcrouter8350.sys`、`System32\qsocketipcrum.dll`；Service `QCIPC_ROUTER`（Type=1/Start=3/ErrorControl=1、ImagePath、Owners）+ `Parameters\{ProcessorID=1, NumTransports=5, 0..4 SMEM/IPCRTR/RemoteSS=mpss,lpass,dsps,cdsp,wpss/Opts=0/MaxIntents=4/0..3 Size:Count}` + `Parameters\Wdf\{KmdfLibraryVersion=1.33, WdfMajorVersion=1, WdfMinorVersion=0x21}`；类键 `{4d36e97d…}\00f0`；绑定 `Enum\ACPI\QCOM1A0D\2&daba3ff&0`（Service=QCIPC_ROUTER、Driver=`{…}\00f0`、**ConfigFlags=1 DISABLED**）。
  - AUD10 的 qcsubsys 绑定保留并将实例 `ConfigFlags` 重置回 1（启动期不启动）。
- payload `000-aud11.cmd` md5 `325cd8a4802e3dba6a664d8374d7e568`（220 s watchdog）：桌面后 step1 `Enable-PnpDevice` IPC0 → 4 s 写 `step1_ipc.txt` → step2 `Enable-PnpDevice` qcsubsys → 8 s 写 `step2_sub.txt` → 重启。BOOT 04:23:20 → recovery 04:28:03（t=282 s）。

### 151.2 真机结果（`out/umdtest/roundAUD11/out/`）
- `pre.txt`：启动后 `ACPI\QCOM1A0D` prob=22、`QCOM1A1B` prob=22（均按 ConfigFlags=1 禁用）；`QCIPC_ROUTER` 服务 Start=3、`qcsubsys` Start=3；无新设备；系统正常。
- `step1_ipc.txt`：
  - `Enable-PnpDevice` IPC0 4.5 s OK；**`ACPI\QCOM1A0D\2&daba3ff&0` status=OK prob=0；`QCIPC_ROUTER` 服务 status=Running**；无 219/7000 错误（仅一次 7045 TFTP 服务安装提示）。
  - 结论：**IPC Router（WDF+5 传输表）离线安装方法成立**，与历史 aud2 一致（当时靠 PnP 安装，此次纯离线 hive + 手动 Enable 成功）。
- `step2_sub.txt`：
  - `Enable-PnpDevice` qcsubsys 2.0 s OK；**`ACPI\QCOM1A1B\1` 仍 prob=31（CM_PROB_FAILED_ADD）**、`qcsubsys` Stopped；`ADSP\QCOM1A22` 等子设备仍无；dwm/explorer 存活；**0 新 WER/0 dump**。
  - 结论：IPC0 Running 仍不足以让 qcsubsys 通过 EvtDeviceAdd ⇒ 下一步验证缺失的 ext_adsp HKR 配置 + ADSP 固件（AUD12）。

### 151.3 下一步 AUD12（已部署）
- 在最新 SYSTEM 上：保持 IPC0/qcsubsys 实例启动期 ConfigFlags=1；用 `/private/tmp/apply_ext_adsp.py` 解析 `out/drv-snd2/ext_adsp/SurfaceDuo2_ext_adsp8350.inf` 的 194 条 HKR 配置（`SUBSYSReg`、`SUBSYSReg_common`、`SUBSYSReg_ADSP_HW`、`ADSP_PDInfo`、`ADSP_Children`、`HashMapping_ADSP` 152 条；另 `PIL_Reg_common/PIL_Reg_MSM` → `SubsystemLoad\ADSP` MemoryAlignment=0x100000 / MemoryReservation=0x2100000）同时写入**驱动键 `ControlSet\Class\{4d36e97d…}\0100`** 与**硬件键 `Enum\ACPI\QCOM1A1B\1\Device Parameters`**（PIL 值写 0036 与 QCOM1AE0 实例），`%13%` 展开为 `C:\Windows\System32\drivers`；`Interfaces` MULTI_SZ = PIL_TZ/FASTRPC/GLINK GUID，`ADSP\ImagePath=C:\Windows\System32\drivers\qcadsp8350.mbn`、`Resources\BinaryPath=C:\Windows\System32\drivers\RADS.bin`、`Desktop\0=SLM1(QCOM1A0F)`、`Desktop\1=ADCM(QCOM1A22)`。
  - 推送文件：`qcadsp8350.mbn`(15 MB)、`RADS.bin`、`adspr.jsn/adspua.jsn/battmgr.jsn` → `System32\drivers\`（`ADSP\` 76 文件 148 MB 暂缓到下一轮再推送）。
- payload `out/umdtest/roundAUD12/000-aud12.cmd` md5 `0ab656952c35804a0aff89dae9ec7bce`（220 s watchdog，复用 AUD11 的 step1/step2 探针逻辑）；`aud12_probe.ps1` md5 `ca51fe13e4c522e8997afd5f1757bd3c`；`aud12_enable.ps1` md5 `7eed7112a38e1771cc75d8ee37dce7c0`；部署 `/private/tmp/deploy_aud12.sh`。
- 若 AUD12 仍 prob=31：下一轮 AUD13 安装 `qcadsprpc`（ARPC `ACPI\QCOM1A5C`，含 `ARPCReg_8350` HKR 配置 + libadsprpc.dll 等）提供 FASTRPC 设备接口，再试 qcsubsys；并考虑 WPP ETL 抓失败码。

## 152. Round AUD12（ext_adsp HKR 配置 + ADSP 固件，2026-12-17 04:28–04:35）— 仍 prob=31

### 152.1 构建与部署
- 首轮部署后 payload 中 `aud11_probe.ps1/aud11_enable.ps1` 文件名未替换（`replace('AUD11','AUD12')` 未覆盖小写），导致 04:28:28 引导仅 111 s 就空跑重启（探针 rc=-196608，系统完好）；已修正为 `aud12_*.ps1`（`000-aud12.cmd` md5 `4085d7493811b40a65f36b34b1267626`）并重新部署（BOOT 04:30:46 → recovery 04:35:38，t=291 s）。
- 离线 hive（`/private/tmp/aud12_mkhive.sh` + `/private/tmp/apply_ext_adsp.py`，host md5 `32ec17db3a8e0e146700e66d6abb1fca`）：保留 AUD10/11 的 qcsubsys、QCIPC_ROUTER 安装并把两者实例 `ConfigFlags=1`（启动期禁用）；应用 `SurfaceDuo2_ext_adsp8350.inf` 全部 194 条 HKR 配置（`SUBSYSReg` 9、`SUBSYSReg_common` 3、`SUBSYSReg_ADSP_HW` 1、`ADSP_PDInfo` 11、`ADSP_Children` 16、`HashMapping_ADSP` 152；另 `PIL_Reg_common`/`PIL_Reg_MSM` 2 条写 `SubsystemLoad\ADSP`），同时写入驱动键 `Control\Class\{4d36e97d…}\0100` 与硬件键 `Enum\ACPI\QCOM1A1B\1\Device Parameters`（PIL 值写 0036 与 QCOM1AE0 实例）；`%13%`→`C:\Windows\System32\drivers`。
- 推送文件：`System32\drivers\qcadsp8350.mbn`(15,211,516 B)、`RADS.bin`、`adspr.jsn/adspua.jsn/battmgr.jsn`；复用 AUD9 固件（SSDT v5）。
- 校验：`hiveset` 读回 `ADSP\ImagePath=C:\Windows\System32\drivers\qcadsp8350.mbn`、`Resources\BinaryPath=C:\Windows\System32\drivers\RADS.bin`、`Desktop\1\_HID=QCOM1A22`、`Interfaces={PIL_TZ}|{FASTRPC}|{GLINK}` 均正确；系统在带此配置与固件时可正常引导（无卡死）。

### 152.2 真机结果（`out/umdtest/roundAUD12/out/`）
- `pre.txt`：`ACPI\QCOM1A0D`/`QCOM1A1B` prob=22（ConfigFlags=1）；**新出现 `Enum\ACPI\QCOM1A1E\2&daba3ff&0`（ConfigFlags=64，无驱动）**；`QCOM1A5C` 仍 cfg=64；无 ADSP 子设备。
- `step1_ipc.txt`：IPC0 Enable OK 4.5 s → `QCOM1A0D status=OK prob=0`、`QCIPC_ROUTER Running`。
- `step2_sub.txt`：qcsubsys Enable OK 2.2 s → **`ACPI\QCOM1A1B\1` 仍 prob=31（FAILED_ADD）**、`qcsubsys Stopped`、无 `ADSP\QCOM1A22`；dwm/explorer 存活、0 新 WER/0 dump。
- 结论：IPC0 Running + ext_adsp 配置/固件齐备仍不能通过 EvtDeviceAdd ⇒ 还缺依赖（重点怀疑 `Interfaces` 中的 **FASTRPC 设备接口** `{E022FF1A-…}`，由 `qcadsprpc`（ACPI\QCOM1A5C）提供；以及 `\Device\PIL`/`\Device\RPEN` 接口对象）。字符串复核 `qcsubsys8350.sys` 含 `\Device\PIL`、`\Device\RPEN`、`\Device\IPC`、`\Device\QSM`、`\Device\SUBSYS_ADSP`、`WaitForVolStartupAppComplete`、`PDInfo`、`Mappings`、`Desktop` 等。

### 152.3 下一步 AUD13（已部署）
- 安装 `qcadsprpc`（ARPC `ACPI\QCOM1A5C`）：`qcadsprpc8350.sys` → `System32\drivers`，`libadsprpc.dll/libcdsprpc.dll/libsdsprpc.dll` → `System32` + `System32\drivers`；Service `qcadsprpc`（Type=1/Start=3/ErrorControl=1、Owners）+ `Parameters\Wdf\{KmdfLibraryVersion=1.33, WdfMajorVersion=1, WdfMinorVersion=0x21}`；类键 `{4d36e97d…}\00e0`；绑定 `Enum\ACPI\QCOM1A5C\2&daba3ff&0`（Service=qcadsprpc、Driver=`{…}\00e0`、ConfigFlags=1 DISABLED）。
- `/private/tmp/apply_qcadsprpc.py`：解析 `qcadsprpc8350.inf` 的 `[ARPCReg_8350]` 23 条 HKR（`ARPC\SMMU` 9 条二进制、`ARPC\RHM`、`ARPC\DBG`、`ARPC\CNTRL`、`ARPC\INFO`、`ARPC\Security` 3 条等）+ `DeviceCharacteristics=0x100`，写入驱动键 `00e0`、实例 `QCOM1A5C\2&daba3ff&0` 与实例 `Device Parameters` 三处；`%REG_BINARY%` 用临时文件 `hiveset set-bin`。
- payload `000-aud13.cmd` md5 `a07b8a11fca8102db1ff9ce33580bee9`（220 s watchdog）：桌面后启用 IPC0 → 4 s 写 `step1_ipc.txt` → **新增 step1b 启用 ARPC `ACPI\QCOM1A5C\2&daba3ff&0`** → 4 s 写 `step1b_arpc.txt`（含 qcadsprpc 服务与 Snapshot）→ step2 启用 qcsubsys → 8 s 写 `step2_sub.txt`。`aud13_probe.ps1` md5 `66fe214123318adfca584240fd19698c`；`aud13_enable.ps1` md5 `bdd1ffb4060a1f76fe52ad655c2876f1`；部署 `/private/tmp/deploy_aud13.sh`（含 `/private/tmp/aud13_mkhive.sh`）。

## 153. Round AUD13（qcadsprpc 安装+启用，2026-12-17 04:36–04:41）— ARPC OK，qcsubsys 仍 prob=31；静态反汇编定位根因：DeviceDesc 缺失

### 153.1 部署与真机结果（`out/umdtest/roundAUD13/out/`）
- 部署 `/private/tmp/deploy_aud13.sh`（宿主 SYSTEM md5 `04adf7cf255508d742087602d73f6d9c`）；BOOT 04:36:20 → recovery 04:41:27（t=306 s，正常）。
- `step1_ipc.txt`：Enable IPC0 OK 4.2 s → `ACPI\QCOM1A0D status=OK prob=0`、`QCIPC_ROUTER Running`。
- `step1b_arpc.txt`：Enable ARPC `ACPI\QCOM1A5C` OK 1.9 s → **`qcadsprpc Running`**（ARPC 驱动加载成功）。
- `step2_sub.txt`：Enable qcsubsys OK 2.4 s → **`ACPI\QCOM1A1B\1` 仍 prob=31（FAILED_ADD）**、`qcsubsys Stopped`、无 ADSP 子设备；唯一相关事件是 `Kernel-PnP 219 qcpmgpio 加载失败 0xC000038E`（无关）；dwm 1568 / explorer 5332 存活、0 新 WER/0 dump。
- 脚本小 bug：`aud13_enable.ps1` 中 `$s1 += Snapshot` 让 ArrayList 变成定长数组，后续 `Line` 抛“集合大小固定”异常，导致 `step2_sub.txt` 末尾 REG KEYS 段丢失（不影响前面状态采集；AUD14 已改用 `foreach` 逐行 Add）。

### 153.2 离线分析（拉取 DriverStore + capstone 反汇编 qcsubsys8350.sys）
- 从设备拉取 `qcpil.inf_arm64_ab16e3f70e43b4bb`、`qcrpen.inf_arm64_c2d9c988975d8a18`、`qcglink8350.inf_arm64_fc5f5981ea465dd5`、`qcpilfilterext`、`qctftpkmdf.inf_arm64_ca6288554d8afa11`、`qcsocpartition` 到 `/private/tmp/ds_aud13/`；并拉最新 SYSTEM 到 `/private/tmp/SYSTEM.aud13post`。
- 依赖设备其实都已在位：`Enum\ACPI\QCOM1ADC\2&daba3ff&0`（QcTftpKmdf）、`QCOM1AE0`（qcPILC，`\Device\PIL`）、`QCOM1AE1`（QCRPEN，`\Device\RPEN`）、`QCOM1A84\0`（qcGLINK）均 `ConfigFlags=0`、绑定正确，且不在非 OK 设备列表 ⇒ 系统启动时均在运行。`qcsubsys` 的 ADSP 配置（`ADSP\ImagePath/RPEC/Interfaces/MANU`、`PDInfo`、`Desktop`、`Mappings`、`Resources`）已在驱动键 `Class\{4d36e97d…}\0100` 与 `Enum\...\1\Device Parameters` 中（`hivexsh` 核实类型/值正确）。
- 反汇编（capstone）定位：`DriverEntry` RVA `0x51c30` → `WdfDriverCreate`（表 `0x14006b000+0xbb98` 偏移 `0x3a0`=index 116）配置 `WDF_DRIVER_CONFIG` 中 `EvtDriverDeviceAdd` = **RVA `0xb33f0`**（源码 `EvtDeviceAdd`）。
- `EvtDeviceAdd` 第一段（`0xb34b0` 起）：
  1. 调 **WdfFunctions[127] = `WdfFdoInitAllocAndQueryProperty`**（参数：Globals, DeviceInit, DeviceProperty=0 = `DevicePropertyDeviceDescription`, PoolType=1, Attrs=0, &WDFMEMORY）→ 0xb34e8；
  2. 调 **WdfFunctions[194] = `WdfMemoryGetBuffer`**（Globals, memory, 0）取设备描述字符串（0xb35fc）；
  3. `RtlInitUnicodeString` + `RtlCompareUnicodeString(..., TRUE)` 与 `.data` 表 `0x68e80` 的 8 条子系统名比对（`"Qualcomm(R) Audio DSP Subsystem Device"` → handler `0xadbe0` ADSP；另 Modem/CDSP/SLSSP/SCSS 等）；
  4. **若无匹配 → 返回 dword `[0xb38c0]` = `0xC0000225`（STATUS_NOT_FOUND）**（0xb37c0），即 CM_PROB_FAILED_ADD。
- 根因：我们手工创建的 `Enum\ACPI\QCOM1A1B\1` 实例键**没有 `DeviceDesc` 值**（正常 PnP 安装时 base INF 会写入 `DeviceDesc="@qcsubsys8350.inf,%ADSP.DeviceDesc%;Qualcomm(R) Audio DSP Subsystem Device"`），所以 `WdfFdoInitAllocAndQueryProperty(DevicePropertyDeviceDescription)` 返回空/不匹配，EvtDeviceAdd 在进入 ADSP handler 前就返回 `0xC0000225` → prob=31；这也解释了为何 AUD11/12/13 逐步补齐 IPC/ARPC/ext_adsp/固件都无变化（还没走到 handler）。扩展 INF 语义核实：`qciommuext8350.inf` 的 `.HW` HKR 实测落在 `Enum\...\inst\Device Parameters\Parameters\...`（AUD13 前 hive 复核），与 apply_ext_adsp 写入位置一致。

### 153.3 下一步 AUD14（已部署）
- 宿主 hive `/private/tmp/aud14_mkhive.sh`：基于 AUD13 post SYSTEM，重置 `Q2qA660Pnp\Parameters\EarlyAttempts/RebootAtSec=0`；IPC0/ARPC/qcsubsys 实例 `ConfigFlags=1`；给 `Enum\ACPI\QCOM1A1B\1` 新增 `DeviceDesc` 与 `FriendlyName`（均 REG_SZ = `"Qualcomm(R) Audio DSP Subsystem Device"`）。
- 新版 payload `out/umdtest/roundAUD14/000-aud14.cmd` md5 `1ab8e22486ad12f101675d0ca8932a64`（220 s watchdog）；`aud14_probe.ps1` md5 `ffbd46fbcd2dc4e0bea56381c41cb590`；`aud14_enable.ps1` md5 `2421d3860f935659988836999aceb2b8`（修复 ArrayList `+=` bug，新增 ProblemStatus/DeviceDesc/FriendlyName 属性、CreateFile 设备对象测试 `\\.\PIL/RPEN/GLINK/IPC/QSM`、cfgmgmr32 设备接口枚举 `PIL_TZ/FASTRPC/GLINK/RPEC`、System 事件与 Kernel-PnP/Configuration 日志、setupapi.dev.log 尾部，以及失败时 step3 运行时写 DeviceDesc 重试）；部署 `/private/tmp/deploy_aud14.sh`。BOOT 04:48:20 左右。

---

### §154 AUD14 真机结果（2026-12-17 04:48:45 → 04:53:51 recovery，t=306s）
- **结果：qcsubsys 的 DeviceDesc 修复尚未真正被执行测试**。Payload 运行到 pre 探针（`pre.txt` 04:49:56 开始，04:51:48 结束，耗时 ~112s）后，`aud14_enable.ps1` 启动仅 ~93s 即被 220s watchdog 杀掉并重启（`status.txt` 无 `enable rc=`/`done`；无 `step1_ipc.txt/step1b_arpc.txt/step2_sub.txt/step3_retry.txt`）。
  - **原因**：`Get-PnpDeviceProperty` 在该 ARM 机上每次约 2–3s；AUD14 `Snapshot` 对 7 个设备 × 4 属性（+DevInfo 的 Get-PnpDevice）≈ 90s，pre 探针同样 112s，把 220s watch 耗尽。非驱动挂死（dwm/explorer 存活、0 新 WER、0 dump）。
  - **设备状态（pre.txt，04:49:56 启动后、未 Enable 前）**：`ACPI\QCOM1A0D`/`QCOM1A5C`/`QCOM1A1B` 均 `prob=22`（ConfigFlags=1 禁用，符合离线预设）、服务均 Stopped；`QCOM1A1B\1` 的 `DeviceDesc`/`FriendlyName` 已为 `"Qualcomm(R) Audio DSP Subsystem Device"`（注册表写入生效）；`QCOM1AE0`(qcPILC)/`QCOM1AE1`(QCRPEN)/`QCOM1A84`(qcGLINK) 均 OK/Running 且 `\\.\PIL`/`\\.\RPEN`/`\\.\QcSOCPartitionDevice` 可开；接口 PIL_TZ/FASTRPC/GLINK 各 1 个，RPEC 0 个；`QCOM1ADC` 状态 Unknown（QcTftpKmdf Stopped，已知无关）。
- **AUD15 修复（已部署，task-56302，BOOT 约 04:56）**：
  - 新 `out/umdtest/roundAUD15/aud15_enable.ps1` md5 `11dd9c1a925faa99ab3fcbf86c6b5803`：**弃用慢速 `Get-PnpDeviceProperty`/`Get-PnpDevice`**，改用原生 cfgmgr32 P/Invoke（`CM_Locate_DevNodeW` + `CM_Get_DevNode_Status` + `CM_Get_DevNode_Registry_PropertyW` 读 DeviceDesc/Service/Driver/ConfigFlags/FriendlyName/ClassGuid/Mfg）+ 注册表直读；仅 step2 末尾对 QCOM1A1B 调一次 `Get-PnpDeviceProperty DEVPKEY_Device_ProblemStatus` 取 NTSTATUS；每步立即 Set-Content 落盘（step1/step1b/step2/step3）；增加 Enum\ADSP/ADCM/AUCD 与 ACPI\QCOM1A22/1AC1/1A29/1A82 枚举检查。去掉 pre 探针。
  - `000-aud15.cmd` md5 `08d8bcc0b7835d9379277bd885ac25fe`，watchdog 延长至 300s（`ping -n 300`）。Hive 沿用 AUD14 逻辑（重置 EarlyAttempts/RebootAtSec=0，三实例 ConfigFlags=1，QCOM1A1B\1 写 DeviceDesc/FriendlyName，重跑 ext_adsp/qcadsprpc）。

---

### §155 AUD15 真机结果（2026-12-17 04:55:47 BOOT → 04:57:45 recovery，t=120s；系统异常复位）
- **现象**：`S:\AUD15\status.txt` 只有 `start 4:54:17 / ready 4:54:19`，无 `enable rc=`、无任何 step 文件；NTFS 变脏（recovery 下 `mount.ntfs` 只能只读挂载 `The disk contains an unclean file system ... refused to mount`）；无新 minidump（`CrashControl\CrashDumpEnabled=0`，OdinStage3 每轮强制写入 0）、无新 WER、无 MEMORY.DMP。
- **取证**：
  - 拉取 `System.evtx` 解析：时间同步 20:56:52 UTC（=本地 04:56:52）后日志正常，最后一条事件 20:57:01.87（DistributedCOM 10010 背景噪声），之后无任何事件；~20:57:0x–2x 系统挂死或直接复位（43s 后 recovery adb 上线）。
  - 只读拉取落盘 SYSTEM hive（md5 `5c5d32b0985b2f8ff7f330ab0d2edd39`）：三实例 ConfigFlags 仍是 1（运行期写入尚未刷入主 hive），但 `SYSTEM.LOG1` 事务日志解析到：**`QCOM1A0D` 实例页 `ConfigFlags=0`**、**`QCOM1A5C` 实例页 `ConfigFlags=0`**（分别位于 log 偏移 ~5895076 / ~6165236），证明 **IPC_ROUTER 与 ARPC(qcadsprpc) 均已成功 Enable 并写入注册表**；`QCOM1A1B` 未见对应页/ConfigFlags 变更（仍是 1，未完成 Enable）。
  - 结论：AUD15 脚本按序执行 IPC → ARPC 成功（`step1/step1b` 文件是因 ESP FAT 目录项缓存未落盘而丢失），**STEP2 `Enable-PnpDevice ACPI\QCOM1A1B\1` 时系统在数秒内挂死/复位** —— 即补上 `DeviceDesc` 后 qcsubsys 确实越过了 EvtDeviceAdd 的 `0xC0000225` 门禁，**进入了 ADSP handler 0xadbe0 并触发严重内核问题**（此前 AUD10–13 从未真正进入 handler）。
  - 附带确认：OdinStage3 启动会删 `S:\OdinQueue\*.cmd` 到 `C:\OdinRun` 并 `call`，stay-mode 不会自动重启；本次能自动回 recovery 是因 `CrashControl\AutoReboot=1`（或硬件 WDT）。
- **AUD16（已部署，task-56358，ESP-only，不动只读 NTFS）**：
  - 因 NTFS 脏只读，本轮仅写 ESP：`out/umdtest/roundAUD16/aud16_enable.ps1` md5 `e4a4fc5bb73c1c231e73f365aff83459`（在 AUD15 基础上：`Log`/`WriteFlush` 每行用 `FileStream.Flush(true)` 强制落盘到 `S:\AUD16\trace.txt`/各 step 文件；在 S2 Add-Type 后先打基线快照；在 Enable qcsubsys 前运行期写 `CrashControl\CrashDumpEnabled=7` 争取 minidump；记录每个阶段 `S0..S10` 标记）、`000-aud16.cmd` md5 `37f2fb5f47d364b9a3652aa1f5842ab1`（240s watchdog）。设备下次启动 Windows 会重放 NTFS 日志并恢复可写（预期 IPC/ARPC 保持已启用=ConfigFlags 0）。

---

### §156 AUD16 真机结果（2026-12-17 05:00:36 BOOT → 05:02:43 recovery，t=129s）
- **Trace（`S:\AUD16\trace.txt`，逐行 FlushFileBuffers 落盘成功）**：
  - `04:54:37.199 S0 script start` → `.841 S2 Add-Type OK`（0.45s）→ `04:54:44.906 B prob IPC=0 ARPC=0 SUB=22 R=0`（NTFS 日志重放后 **IPC/ARPC 开机即已启用 prob=0**，qcsubsys 仍禁用=22，RPEN prob=0）。
  - `S3a before Enable IPC` → `Enable OK 5.0s` → step1 写入成功（04:54:55）。快照确认：IPC/ARPC/ADC/PIL/RPEN/GLINK 等全部 prob=0，服务 QCIPC_ROUTER/qcadsprpc/QcTftpKmdf/qcPILC/QCRPEN/qcGLINK/QcSOCPartition/qcscm/qcsecapp 全 Running；`\\.\IPC/PIL/RPEN/QcSOCPartitionDevice` 可开（`\\.\GLINK/SUBSYS_ADSP/QSM` ERR2）；接口 PIL_TZ/FASTRPC/GLINK 各 1，RPEC `{99CA9C16…}`=0；`Enum\ADSP/ADCM/AUCD` 均不存在。
  - `S5a before Enable ARPC` → `Enable OK 2.2s` → step1b 写入成功（04:55:02）。
  - `S7a CrashDumpEnabled=7 OK` → **`04:55:02.308 S7b before Enable qcsubsys`** → 之后无任何日志，系统窗口内无响应/复位；`step2_sub.txt` 不存在。
- **结论（确证）**：系统故障精确发生在 `Enable-PnpDevice ACPI\QCOM1A1B\1`（qcsubsys `EvtDeviceAdd` → ADSP handler `0xadbe0` 执行期间），在数秒内导致系统挂死/自动复位；此前 IPC、ARPC、PIL、RPEN、GLINK、IPC 设备对象与接口均已就绪。`step1/step1b` 因 AUD16 的 `NV.Prop` 首调 `CR_BUFFER_SMALL(26)` 未处理而显示 `<cr=26>`（仅探针显示 bug，后续修）。
- **AUD17（已部署，task-56415，ESP-only）**：不启用 qcsubsys 的极简干净启动轮（`out/umdtest/roundAUD17/aud17_check.ps1` md5 `c57d0cccfac8b495955a04c326361d3c`、`000-aud17.cmd` md5 `42363fa21f4bf77b2a3d3f2e2331a3f1`）：检查 `C:\Windows\Minidump`/`MEMORY.DMP`/`LiveKernelReports`，若存在新 minidump 则拷贝到 `S:\AUD17\last.dmp` 并记录 512B 头 hex，随后正常 `shutdown /r /f /t 5` 使 NTFS 卷恢复干净可写。目的：①确认运行期 `CrashDumpEnabled=7` 是否在本次崩溃生效；②恢复 offline RW 部署能力以便修改 `OdinStage3.cmd`（目前每轮强制把 CrashDumpEnabled 改回 0）和后续 hive 配置。

---

### §157 AUD17 真机结果（2026-12-17 05:03:20 BOOT → 05:05:21 recovery，t=121s；正常 clean shutdown）

- **部署**：ESP-only 极简干净启动轮（不启用 qcsubsys），payload `out/umdtest/roundAUD17/aud17_check.ps1` md5 `c57d0cccfac8b495955a04c326361d3c`、`000-aud17.cmd` md5 `42363fa21f4bf77b2a3d3f2e2331a3f1`。
- **结果（`S:\AUD17\trace.txt`、`status.txt`，已拉到 `out/umdtest/roundAUD17/out/`）**：
  - `Minidump count=1`，仅有旧文件 `121326-26093-01.dmp`（size=476719，time=2026-12-13 22:02:40；头 0x38 BugCheckCode=0x124 WHEA，旧）→ 已拷贝为 `S:\AUD17\last.dmp`。`MEMORY.DMP absent`；`LiveKernelReports` 仅 12-13 旧 WATCHDOG 551MB。
  - **结论**：AUD16 崩溃（Enable qcsubsys 时系统挂死/复位）**未生成新 dump**。运行期写 `CrashDumpEnabled=7` 对当次已启动内核不生效，或事故是 hang+WDT 而非 bugcheck；`CrashControl` 读回 `CrashDumpEnabled=0`（OdinStage3 每轮强制写 0）、`AutoReboot=1`、`MinidumpsCount=5`、`Overwrite=1`、`AlwaysKeepMemoryDump=1`。
  - `REG QCOM1A1B ConfigFlags=1 DeviceDesc=Qualcomm(R) Audio DSP Subsystem Device` 保持正确；`ENUM ADSP/ADCM/AUCD exists=False`。
  - 正常关机后 **NTFS 恢复可写**（recovery 下 `mount.ntfs /dev/block/by-name/win /mnt/win` → fuseblk rw，touch RW_OK）；拉取干净 post hive `/private/tmp/SYSTEM.aud17post` md5 `9df3bb9b8b1c50883198363a2ba5004c`：`QCOM1A0D`/`QCOM1A5C` ConfigFlags=0（开机自动启用成功），`QCOM1A1B\1` cfg=1 + DeviceDesc/FriendlyName 正确；`Q2qA660Pnp\Parameters` `EarlyAttempts=2`（需重置）、`RebootAtSec=0`；`C:\pagefile.sys` ~1.9GB 存在。
  - 用修正后的 hivex 读法核实 ADSP 配置齐备：`Device Parameters\ADSP` = `ImagePath=C:\Windows\System32\drivers\qcadsp8350.mbn`、`RPEC=[{99CA9C16-4E1E-4970-B49E-2CA56753588B}]`、`Interfaces=[{E2EB84C1…}, {E022FF1A…}, {F9D15453…}]`、`MANU=113118127`、`IgnoreWdogEnabled=1`、`SubsysUefiLoadedImageAction=2`、`UefiLoadedImageTZProcID=31`；`Resources\BinaryPath=C:\Windows\System32\drivers\RADS.bin`；`Services\qcsubsys\Parameters` = `ADSPRestartEnabled=1, SCSSRestartEnabled=1, CdspRestartEnabled=1, SpssRestartEnabled=0`；`Desktop` 子键含 SLM1(QCOM1A0F)/ADCM(QCOM1A22)。
- **AUD18 设计（基于 AUD17 干净 RW 状态）**：① 备份并修改设备 `C:\OdinStage3.cmd` 第 33 行 `CrashDumpEnabled` 0→**3**（small minidump，boot-time 生效）；② 离线 hive（aud17post 为底）：重置 EarlyAttempts/RebootAtSec=0、删 SYSTEM.LOG1/2、在 `Class\{4d36e97d…}\0100`、`Enum\ACPI\QCOM1A1B\1\Device Parameters`、`Services\qcsubsys\Parameters` 三处写 `IsBugCheckEnabled=0`（对应驱动 `[ctx+0x460]`，`.text 0x3444-0x3468` 读取，试图让 handler 失败时不触发 `KeBugCheckEx(0x14B)` 而返回错误码/存活）；③ 修复 ps1 的 `NV.Prop` 首调 `CR_BUFFER_SMALL(26)` 与基线 `Snap` 定义顺序；④ 删除旧 12-13 minidump（已备份到 ESP）以便识别新 dump；⑤ 脚本只对 prob≠0 的 IPC/ARPC 调 Enable，随后 Enable qcsubsys，落盘 step2/ProblemStatus/Events。

---

### §158 AUD18 真机结果（2026-12-17 05:07:58 BOOT → 05:09:35 recovery，t=99s；仍崩于 Enable qcsubsys）

- **部署** `/private/tmp/deploy_aud18.sh`：
  - 离线 SYSTEM（基于 aud17post，md5 `31ad5c5a538723cf7d24dfca403b3ecc`）：`Q2qA660Pnp\Parameters` EarlyAttempts=0/RebootAtSec=0；`CrashControl\CrashDumpEnabled=3`（small dump，boot-time 生效）、AutoReboot=1；`IsBugCheckEnabled=0` 写入 5 处（类驱动键 `0100`、`0100\ADSP`、`Enum\...\QCOM1A1B\1\Device Parameters`、其 `\ADSP`、`Services\qcsubsys\Parameters`）——hivex 正确解析确认全部为 REG_DWORD 0；`QCOM1A0D/QCOM1A5C` ConfigFlags=0，`QCOM1A1B` cfg=1 + DeviceDesc 正确。
  - 备份并修改 `C:\OdinStage3.cmd`：`CrashDumpEnabled /d 0` → `/d 3`（md5 `065f62c5db29ff9ef0e1c3608e15a45c`，备份 `OdinStage3.cmd.bak_aud18`）；删除旧 12-13 minidump（已存 ESP `S:\AUD17\last.dmp`）。
  - 脚本 `aud18_enable.ps1` md5 `c7a018623924f541915ebc7e6fd53eeb`（修 `NV.Prop`：实际 `CM_Get_DevNode_Registry_PropertyW` 空缓冲返回 `CR_BUFFER_SMALL` 是 **37** 不是 26，本次仍显示 `<cr=37>`；基线 Snap 已定义顺序正确；IPC/ARPC prob=0 时跳过 Enable；trace 每行 flush）；`000-aud18.cmd` md5 `456352bf073bce6319b4287b55e83853`（200s watchdog）。
- **结果（`S:\AUD18\trace.txt`、`step1_ipc.txt`、`step1b_arpc.txt`）**：
  - 基线快照首次完整可读：IPC/ARPC/ADC/PIL/RPEN/GLINK prob=0、服务 Running；`QCOM1A1B` prob=22 cfg=1 DeviceDesc 正确；`\\.\PIL/RPEN/IPC/QcSOCPartitionDevice` OK；接口 PIL_TZ/FASTRPC/GLINK 各 1；**RPEC `{99CA9C16}` = 0**；Enum ADSP/ADCM/AUCD absent。
  - `05:09:12.779 S7 step2 begin` → `05:09:12.783 S7b before Enable qcsubsys` → **再无日志，无 step2_sub.txt**；总耗时 t=99s 远小于 200s watchdog → 系统在 Enable qcsubsys 时再次挂死/自动复位（与 AUD16 相同）。NTFS 再次变脏（recovery 挂载只读）。
  - **结论**：`IsBugCheckEnabled=0` 未阻止崩溃（要么未读到该键/不是走该开关，要么崩溃为 handler 内其他致命错误/硬件 WDT）。因本次启动前 SYSTEM 已设 `CrashDumpEnabled=3`、`C:\pagefile.sys` 1.9GB mtime 更新到 21:05（崩溃时刻）、但 `C:\Windows\Minidump` 当前为空 → 小转储应在 kernel 写入 pagefile 后由**下一次 Windows 启动的 smss.exe** 提取到 Minidump。
- **AUD19（已部署引导，task-56599，ESP-only 极简干净启动轮，BOOT 05:10:05）**：不启用任何设备，仅等待桌面后检查 `CrashControl` 值、pagefile、`C:\Windows\Minidump`、`MEMORY.DMP`、LiveKernelReports，把最新 `.dmp` 拷到 `S:\AUD19\new.dmp`（含 Flush + 512B 头 hex），随后正常 `shutdown /r /f /t 5` 恢复 NTFS 可写。脚本 `aud19_check.ps1` md5 `261318a515`、`000-aud19.cmd` md5 `9e2d4437abad39482224d8a28f97c40a`。之后解析 DUMP_HEADER64 的 `BugCheckCode`（offset 0x38）与 P1–P4（0x40–0x58），重点看 0x14B 的 P4（对应状态机 `0xc257c` 调用 `0xac6c0` 返回的负 NTSTATUS `w21`，该值经 `0xc27a0 csel` 触发 `0x43` → 写 `ctx+0x4a8` → `0xbde18` → `KeBugCheckEx(0x14B)`）。

---

### §159 AUD19 异常（2026-12-17 05:10:05 / 重试 05:11:51 均 ~60–69s 即回 recovery，未进 Windows 登录）→ 定位根因：QCOM1A1B ConfigFlags 已被 AUD18 改成 0（开机自动启动 qcsubsys 崩溃循环）；FIX20 用 BCD Safe Mode 恢复

- **现象**：AUD19 干净启动轮两次（05:10:05→05:11:03 t=58s；05:11:51→05:12:57 t=69s）都未运行任何 payload：`S:\AUD19` 只有 `aud19_check.ps1`，无 `status.txt`/`trace.txt`，`S:\OdinQueue\000-aud19.cmd` 未被取走，`C:\OdinStage3.log` 无新 boot 行；NTFS 仍脏（fan 只读）。Windows 在到达登录前即复位回到 recovery。
- **根因（拉取只读 NTFS 上的 SYSTEM hive `/private/tmp/SYSTEM.aud19state` 对比 aud18）**：
  - **`Enum\ACPI\QCOM1A1B\1\ConfigFlags` 由 1 变成了 0**（`SYSTEM.LOG2` 从 20KB 变为 24MB，seq 11180→11196）：AUD18 的 `Enable-PnpDevice` 在调用 EvtDeviceAdd 前已把 ConfigFlags=0 写入并被 Windows 落盘/日志重放；代码崩在 handler 后值仍保留。于是之后每次 Windows 开机 PnP 自动启动 qcsubsys → 同一 handler 崩溃（before logon）→ AutoReboot → 回 recovery，形成崩溃循环。NTFS 因崩溃始终脏，recovery 无法离线改 hive（死锁）。
  - `Q2qA660Pnp\Parameters\EarlyAttempts=2`（AUD18 boot 后未重置），后续也需重置为 0。
  - `CrashDumpEnabled=3`、`AutoReboot=1`、`IsBugCheckEnabled=0`（5 处）仍在；`C:\pagefile.sys` 1.9GB mtime 21:05（崩溃），但 `C:\Windows\Minidump` 空（smss 从未有机会提取）。
- **绕行方案 FIX20（BCD 安全模式 + Userinit payload）**：
  - ESP 可写：拉取 `/mnt/esp/EFI/Microsoft/Boot/BCD`（28672B，hivex 读出 Windows Boot Manager `{9dea862c…}` → Windows 11 loader `{fed11cd5-eb68-11f1-8c8f-b386aeadab92}`）备份到 `S:\AUD19\BCD.orig`；用 hivex（需 `HIVE_OPEN_WRITE=4|UNSAFE=8`，新 API `hivex_node_set_value(h,node,const hive_set_value*,flags)`，`hive_set_value{char* key; hive_type t; size_t len; char* value;}`）在 `Objects\{fed11cd5…}\Elements` 下新增 `25000080`（BcdOSLoaderInteger_SafeBoot）`Element`=REG_BINARY `0100000000000000`（Minimal safe mode），生成 `/private/tmp/BCD.safe` md5 `eea6fa37e0591b0fa8dadae5ddf00b44`（32768B，seq 1724/1724 干净）并推回 ESP。安全模式下 PnP 不启动 catalog 外 Start=3 的 qcsubsys，应能越过崩溃循环进入 Winlogon；Winlogon\Userinit 仍会跑 `C:\OdinStage3.cmd` → 从 ESP 取 payload。
  - ESP `S:\OdinQueue\000-fix20.cmd`（md5 `a0628d82da9fe1767dd8bf4e64981d5a`，150s watchdog）：在安全模式下 `mountvol S:`，`reg add` 把 `QCOM1A1B\1 ConfigFlags=1`、`Q2qA660Pnp\Parameters EarlyAttempts=0/RebootAtSec=0`，把 `C:\Windows\Minidump\*.dmp`（若 smss 已提取 pagefile 转储）拷到 `S:\FIX20\`，落盘 `status.txt`，随后正常 `shutdown /r /f /t 5`（清脏卷恢复 RW）。
  - 已部署并 boot（BOOT_SENT 05:14:50，task-56706）。成功后：① 用 ESP 备份 `S:\AUD19\BCD.orig` 还原 BCD（解除 safe mode）；② 恢复 recovery RW 后基于干净 SYSTEM 重置计数并重新部署（下次 Enable qcsubsys 试验前先把 ConfigFlags 置 1，崩溃后不再出现自启循环；重要教训：Enable 失败崩溃会把 ConfigFlags=0 落盘，需在 payload 崩溃前不可能回滚——所以后续测试 qcsubsys 前必须确认有办法自动回滚，例如由 BCD safe mode/ESP 兜底）。

- **FIX20 结果（05:14:50 BOOT → 05:16:xx recovery）**：BCD.safe（`25000080`=1 实为 **Network Safe Mode**）未生效，payload 未运行、NTFS 仍脏；**FIX21（05:23:08 BOOT → 05:24:15 recovery t=69s）**：`BCD.min`（`25000080`=0 Minimal safe mode，md5 `899fdd3308503c723005729f8114546a`）同样未运行 payload（`S:\FIX20` 不存在、queue `000-fix20.cmd` 未取、`OdinStage3.log` 无新 boot 行）。

---

### §160 FIX21 失败根因 + pagefile 小转储完整解析（2026-12-17 05:25–05:32）— 崩溃是 BugCheck **0xA**：`KeWaitForSingleObject` 收到 NULL（由 `qcsubsys8350.sys+0x4a624` 调用），非 0x14B；安全模式无效因为 System 设备类在 SafeBoot\Minimal 白名单内；改用**原生 NTFS 块级原位补丁**恢复

- **安全模式为何无效**：`SYSTEM.aud19state` 的 `ControlSet001\Control\SafeBoot\Minimal` 子键里包含设备类 GUID `{4D36E97D-E325-11CE-BFC1-08002BE10318}`（System class）；`ACPI\QCOM1A1B\1` 的 `Driver={4d36e97d-…}\0100` 正在该类下，所以即使 Minimal Safe Mode，PnP 仍会启动 qcsubsys → 同样崩溃。`SafeBoot\Option` 键不存在。结论：BCD safeboot 路线死路，无需再试。
- **pagefile 小转储解析（`/private/tmp/pf_head1.bin`、`/private/tmp/ntkrnlmp.pdb` 10,194,944B 与 MS symbol server 一致、`/private/tmp/pdbparse_min.py`、`/private/tmp/tpi_parse.py`）**：
  - PDB 陷阱：S_PUB32 的 Offset 是 **section-relative**，需加 `.text` 段 VA `0x200000`（`KeWaitForSingleObject` RVA `0x258700`、`wcsrchr` `0x458600`、`wcstombs` `0x458900` 与导出表吻合）。
  - `_DUMP_HEADER64`: `PAGEDU64`，Build 26100，DTB `0x9f080000`，**NT 基址 `0xfffff80170200000`**（KDBG @`0xeda8`→`KDBG+8` KernBase），Machine AA64，CPUs 8，**`BugCheck=0xA`，P1=0, P2=2, P3=0, P4=`0xfffff8017045892c` = `KeWaitForSingleObject+0x22c`**。KdDebuggerDataBlock `0xfffff80170e00f00`；PsLoadedModuleList `0xfffff80170f6ac50`。
  - `0x348` `_CONTEXT`：Cpsr `0x144`，Sp=`0xffff9f84c0a473b0`（此处是 RtlCaptureContext 的 SP 不是 bugcheck 时的 SP），Pc=`KeBugCheck2+0x32c`。`0xf00` `EXCEPTION_RECORD64` `0x80000003` breakpoint @KeBugCheck2+0x32c。
  - `_TRIAGE_DUMP64` @`0x2000`：SizeOfDump `0x39000`（+后为旧 pagefile 残余）、ValidOffset `0x38ffc`、ContextOffset `0x348`、ExceptionOffset `0xf00`、DriverListOffset `0xfc30`、**DriverCount=143**（entry stride `0x90`，+0x38 DllBase、+0x48 SizeOfImage；已解析 `/private/tmp/mods.json`）。关键：`ntoskrnl` base `0xfffff80170200000` size `0x124a000`；`hal` `0xfffff80171800000`；`Wdf01000.sys` base `0xfffff8016a420000` size `0xd7000`；`qcsubsys8350.sys` base `0xfffff80172bf0000` size `0xf8000`；`Q2qA660Pnp.sys` base `0xfffff80172260000`；`qcwlan8350.sys` base `0xfffff80172d10000`。
  - 栈 VA↔file 映射：`va = 0xffff9f84c0a473b0 + (file_off - 0xd148)`；FP 链 `[fp]=next_fp, [fp+8]=LR`。
  - **Trap frame**（VA `0xffff9f84c0a47b80`，"KTrp"）：Spsr `0x80001144`，Esr `0x96000006`（Data abort EL0? translation fault L2 read），FaultAddress 0，**Sp `0xffff9f84c0a47ef0`**，X0 `0xfffff80167410980`，X10=`qcsubsys+0x6bf70`，X15=`Wdf01000+0x22260`，X18=`0xfffff80167410000`（KPCR），**Lr `KeWaitForSingleObject+0x1bc`**，**Pc `KeWaitForSingleObject+0x22c`**。
  - `KeWaitForSingleObject` 反汇编：prologue 保存 `x19,x20` (`x20=x0` Object)；`+0x22c`: `add x10,x20,#8; ldr x9,[x10,#8]; ldr x8,[x9]` → `x9 = [Object+0x10] = NULL` 读 NULL 触发 0xA（IRQL=2）。即传入了一个**未初始化/半销毁的同步对象**（Object+0x10 为 NULL）。
  - **完整 FP 调用栈（去重）**：`qcsubsys+0x4a624`（KeWaitForSingleObject 直接调用者）→ `+0x4a7b4` → `+0x4a9c8` → `+0x17288` → `+0x88f80` → `+0xb00ac` → `+0xde3b4` → `+0x2a8d0` → `+0x2935c` → `+0xdb968` → `Wdf01000+0x8a59c → 0x62cec → 0x98758 → 0x67348 → 0x8b838 → 0x3e850 → 0x3e4e8 → 0x9414c → 0x44ba0 → 0x4470c → 0x3cd00 → 0x8819c → 0x3d060 → 0x8a0c0 → 0x46e40 → 0x98428` → `ntoskrnl+0x24b3e8 → +0x376690 → +0x2f13b4 → +0x62dcd4`（顶层 next_fp=0）。说明崩溃发生在 PnP/WDF 调起 qcsubsys 设备 add/prepare 链中（在到达 Winlogon 前）。
- **恢复死锁与破局方案**：NTFS `/dev/block/sda35` 被 Windows 崩溃留脏（ntfs-3g 拒 RW），但已确认：
  - `SYSTEM` 当前在设备上 md5 `3af45c29b53cfae8e1a3c89e9c1ed5fc`（24,772,608B）与 `/private/tmp/SYSTEM.aud19state` 一致；**`SYSTEM.LOG1/LOG2` 均 0 字节**，SYSTEM `regf` seq `11196/11196` 干净（无需日志重放，原位字节修改安全）。
  - 用 `/private/tmp/regf_locate.py` 解析 regf：目标值均为 **inline REG_DWORD（数据在 vk+8）**：`Enum\ACPI\QCOM1A1B\1\ConfigFlags` @文件偏移 `0x15ca20c` = 0（改 1）；`Services\Q2qA660Pnp\Parameters\EarlyAttempts` @`0x1798084` = 2（改 0）；`RebootAtSec` @`0x1798204` 已 0。保持 GPU 验证时的 `Diag=1 Tick=1 Stage=3` 不动。
  - **原生 NTFS 块级原位写方案**：`/dev/block/sda35` 是 4Kn NTFS（`bytes/sector=4096`, `spc=1`, cluster=4096, `mft_lcn=4`, `record_size=4096`, MFT size `854,589,440B`, `$MFT` runs `[(vcn 0, 65547, lcn 4), (vcn 65547, 143093, lcn 69648)]`）；已写 `/private/tmp/ntfs_raw.py` 拉取 `/private/tmp/mft.bin` 扫描 MFT 定位 `\Windows\System32\config\SYSTEM` 的 `$DATA` 簇链，然后只重写含目标 dword 的 4096B 簇（文件大小/簇分布/MFT/元数据不变，不经 ntfs-3g，无需 fsck）。写后 unmount/remount ro 校验 SYSTEM md5。
  - **恢复后的自动闭环**：设备 `C:\OdinStage3.cmd` 为 stay 版，Userinit 启动后会取走 ESP `S:\OdinQueue\000-fix20.cmd`（`reg add` 重复置 ConfigFlags=1/EarlyAttempts=0/RebootAtSec=0、拷 Minidump、`shutdown /r /f /t 5`）→ 干净重启回 recovery，NTFS 恢复 RW。之后还原原 BCD（ESP `S:\AUD19\BCD.orig` / host `/private/tmp/BCD.aud19`）并清理。

---

### §161 恢复成功：原生 NTFS 块级原位补丁解除崩溃循环（2026-12-17 05:32–05:36）

- **方案**：ntfs-3g 拒写脏卷（`Metadata kept in Windows cache, refused to mount`），但已确认 SYSTEM hive `regf` seq 干净且 `SYSTEM.LOG1/2` 均 0B。故直接用 **MFT 解析 + 原始块 dd** 原位改写 SYSTEM 文件中的 inline DWORD 单元（文件大小/簇分配/MFT/元数据零改动，不运行 fsck）：
  - `/private/tmp/ntfs_raw.py` 拉取 `$MFT`（854,589,440B，runs `(vcn0,65547,lcn4)+(vcn65547,143093,lcn69648)`，4Kn NTFS cluster=4096、record=4096）→ `/private/tmp/mft.bin`；扫描定位 `\Windows\System32\config\SYSTEM` MFT record **10236**（父 chain: root 5 → Windows 28107 → System32 173931 → config 177596 → SYSTEM 10236；LOG1=3088, LOG2=3094 均 0B）。
  - SYSTEM `$DATA` runs: `(vcn 0, 3125, lcn 7028436)` + `(vcn 3125, 2923, lcn 7056745)`，共 6048 簇。按簇重建 md5 与设备读出的 SYSTEM（`3af45c29…`）完全一致。
  - 需要改的 dword 均落在簇内：`ConfigFlags@0x15ca20c` → vcn 5578 → lcn **7059198** offset 0x20c（0→1）；`EarlyAttempts@0x1798084` → vcn 6040 → lcn **7059660** offset 0x84（2→0）；`RebootAtSec` 已 0。生成 `/private/tmp/c_5578.bin`、`c_6040.bin`（及完整 `/private/tmp/SYSTEM.rawfix` md5 `bb2e4ff0bf10d2e81722a5e9dec3bd5b`）。
  - umount `/mnt/win` → `dd if=/tmp/c_*.bin of=/dev/block/sda35 bs=4096 seek=<lcn> count=1 conv=notrunc` + sync → 读回簇 md5 校验一致 → 只读挂载回读 SYSTEM md5 `bb2e4ff0…` 一致，regf 解析确认 `ConfigFlags=1, EarlyAttempts=0, RebootAtSec=0`。
- **BCD 还原**：把 `/private/tmp/BCD.aud19`（md5 `ab7d02a821410acc1e7166dfbf58a509`，与 ESP `S:\AUD19\BCD.orig` 一致）写回 `EFI/Microsoft/Boot/BCD` 覆盖 `BCD.min`（safeboot minimal）；解除安全模式。ESP 队列保留 `000-fix20.cmd`。
- **真机结果**：05:32:33 `fastboot boot uefi-odin-woa-AUD9.img` → **05:34:16 recovery（t=105s）**。Windows 正常启动越过 qcsubsys（ConfigFlags=1 禁用状态），Winlogon\\Userinit 的 `C:\OdinStage3.cmd`（stay 版）取走并运行 `S:\OdinQueue\000-fix20.cmd`（日志：`boot 5:06:09.17`，Windows RTC 比 host 慢约 27 分钟；`RUN 000-fix20.cmd @ 5:06:09.48`）：`reg add` 再次确认 `ConfigFlags=0x1`、`EarlyAttempts=0x0`、`RebootAtSec=0x0`（`S:\FIX20\status.txt`，`sessionname=Console username=MIX4`）；`C:\Windows\Minidump` 为空（无新 dump 提取）；随后 `shutdown /r /f /t 5` 干净重启回 recovery。
- **恢复后状态**：`mount.ntfs /dev/block/sda35 /mnt/win` → **rw 挂载成功，RW_OK**（脏标志已被 Windows 干净重启清除）；`S:\OdinQueue` 已空；设备 SYSTEM 现 md5 `8a2c99cf3034b6d0d01aaa7aecc6bd5a`（`/private/tmp/SYSTEM.recovered`），`ConfigFlags=1, EarlyAttempts=0, RebootAtSec=0`；ESP BCD 由 Windows 启动更新为 md5 `d0f25533fb2e6d616cd73c2c827d1e0e`（正常，无 safeboot）。
- **教训/后续测试兜底**：任何后续 Enable qcsubsys（会落盘 ConfigFlags=0）若崩溃，可复用本块级恢复流程（脚本化：拉 SYSTEM→regf 定位偏移→读 MFT record 10236 得 runs→写目标簇→校验→还原 BCD），无需再等 Windows 自己恢复。
- **qcsubsys 崩溃根因（离线 RE 进展）**：`0x4a624` 位于 fn `0x4a540`（全局回调表分派器）：循环调用 `0x6bd70` 表内条目（count @`0x6c390`），前后用全局 **KMUTEX @`0x6bf68`** 加解锁（`KeWaitForSingleObject` @`0x4a620` / `KeReleaseMutex` @`0x4a718`）。该 mutex 仅由延迟初始化函数 **`0x47638`** 初始化（它初始化 `0x6bd38` 与 `0x6bf68` 两个 mutex 并置 flag @`0x6c394`=1）；`0x47638` 唯一调用者是 fn `0x4aaf0`（注册节点到 `0x6c120` 链表、置 `[0x6c398]`、调 `0x4df18`/`0x49450`），而 `0x4aaf0` 只在 PAGED 段 fn `0xa6bf0` 的 `0xa6d38` 被调用。崩溃调用链 `nt/WDF → 0xdb830 (EvtDeviceAdd 类回调) → 0x292c0 → 0x2a840 → 0xde3b0 → 0xb00a8 → 0x88b08 → 0x171b0 (0x17284: bl 0x4a978) → 0x4a978 → 0x4a760 → 0x4a540 → KeWaitForSingleObject(mutex 0x6bf68)` 在 `0x47638` 之前进入 `0x4a540` → 全零 BSS 对象被当作 Event（WaitListHead=NULL）→ `0xA`。修复思路：二进制补丁在 `0x4a540` 首次加锁前调用 `0x47638`（lazy init，有 flag 幂等）以避开 NULL 解引用。


---

### §162 AUD20 真机结果：mutex 补丁生效，BugCheck 0xA 消除；新阻塞 = 驱动签名 0xC0000428（2026-12-17 05:39–05:42）

- **补丁（`out/drv-snd4/subsys/qcsubsys8350.sys`，md5 `f3de3a80b3bfccf572f23b177f4d1b60`）**：由 `/private/tmp/patch_qcsubsys_mutex.py` 生成，基于原版（md5 `e63b9f1fef827d61733bba41553ceb2d`）：
  - `RVA 0x4a600`（原 `adrp x8,#0x6b000`）改为 `b 0x57300`（编码 `0x14003340`）；
  - code cave @ `0x57300`（`.text` 末页零填充，vsize 0x562ec 内，已映射可执行）：`bl 0x47638`（幂等 lazy-init 两个全局 KMUTEX）→ `adrp x8,#0x6b000; add x0,x8,#0xf68` → `adrp x8,#0x58000; ldr x8,[x8,#0x340]`（KeWaitForSingleObject）→ `b 0x4a610`。反汇编核对指令与目标全部正确；仅改 22 字节（0x4a600 4B + cave 24B 中非零变 22B）。
- **AUD20 部署/真机（05:39:35 BOOT → 05:42:15 recovery，t=162s；正常 clean shutdown，无 bugcheck）**：
  - 部署前 SYSTEM md5 `8a2c99cf…`，ConfigFlags=1 / EarlyAttempts=0 / RebootAtSec=0；驱动推送后 md5 `f3de3a80…`；payload `out/umdtest/roundAUD20/{000-aud20.cmd md5 dd192c82…, aud20_enable.ps1 md5 9af3a541…}`。
  - **Enabling qcsubsys 不再崩溃**：`S7b before Enable` 05:40:57.670 → `S7c after` 05:41:04.411（6.6s 返回）→ 系统存活、脚本执行到结尾并干净 shutdown。`dwm.exe`(1648)/`explorer.exe`(5804) 全程存活；`C:\Windows\Minidump` 空。
  - **新失败点**：`Enable-PnpDevice ACPI\QCOM1A1B\1` 返回成功但 `probNow=52`、`PROBSTATUS=3221226536 = 0xC0000428`；事件日志 `Microsoft-Windows-Kernel-PnP id=219 驱动程序\Driver\qcsubsys加载失败。Device：ACPI\QCOM1A1B\1 状态：0xC0000428`（重试一次同样）。`0xC0000428` = `STATUS_INVALID_IMAGE_HASH`：二进制被改后原 Qualcomm 内嵌 Authenticode 签名失效，被代码完整性拒绝（原版驱动能过签名并进入 EvtDeviceAdd；改后即使 mutex 补丁正确也未加载）。
  - **旁证**：BCD（`/private/tmp/BCD.aud20`）中 Win11 加载器对象 `{fed11cd5…}` 的 `16000048=1`（nointegritychecks）、`16000049=1`（testsigning）、`16000060=1`；SOFTWARE hive 中 `TrustedPublisher` 已含 Odin leaf `078A495D…`、`Root` 已含 Odin Root `9FF1CC48…`（pki/leaf.cer / root.cer 对应）→ 测试签名链信任已就绪；Q2q GPU 驱动 `Q2qA660Pnp.signed.sys` 实为未签名（security dir 指向 EOF 外）也能加载（nointegritychecks）。因此对补丁后驱动 **剥离旧签名并改用 pki/chain.pem + pki/leaf.key 重签（osslsigncode -h sha256）** 即可通过校验。
  - 脚本末尾已执行 `Disable-PnpDevice` + 写回 `ConfigFlags=1`（`step5_final.txt`: reg ConfigFlags=1, prob=22），SYSTEM 正常落盘 md5 `42fed47e…`、NTFS 干净可写（AUD21 预检 RW_OK）。
- **AUD21 部署（05:43:55 BOOT，进行中）**：剥签 + 重签后的驱动 `out/drv-snd5/subsys/qcsubsys8350.sys`（998,352B，md5 `3c4a6f4149d799823b3ab5a7c539d432`，`osslsigncode verify -CAfile pki/root.pem` → `Succeeded`，signer `CN=Odin Bringup Code Signing`，secdir 0xf2e00 size 0xdd0=file end，补丁字节保留）；payload `out/umdtest/roundAUD21/{000-aud21.cmd,aud21_enable.ps1}`。注意：部署前 SYSTEM 中 `Q2qA660Pnp\Parameters\EarlyAttempts=1`（AUD20 启动被 GPU KMD 自增）未重置，若 GPU KMD 触发 ≥2 阈值可能 ~60s 异常重启；若如此下轮用 `/private/tmp/recover_rawfix.py`（自动 raw NTFS 写回 ConfigFlags=1 + EarlyAttempts/RebootAtSec=0）恢复后再测。


---

### §163 AUD21 真机结果：qcsubsys 重签通过代码完整性，BugCheck 0xA 彻底解决（2026-12-17 05:43–05:46）

- **部署**：重签版 `out/drv-snd5/subsys/qcsubsys8350.sys`（998,352B，md5 `3c4a6f4149d799823b3ab5a7c539d432`，补丁 `RVA 0x4a600 → b 0x57300` + cave 6 指令 lazy init mutex 保留，剥旧签名后 `osslsigncode sign -certs pki/chain.pem -key pki/leaf.key -h sha256 -n "odin bringup"`，verify Succeeded）→ 设备 `System32\drivers\qcsubsys8350.sys` md5 一致。SYSTEM 预置 `ConfigFlags=1`（ACPI\QCOM1A1B\1）、`EarlyAttempts=1`（未重置，boot 后变 2 但未触发异常重启）、`RebootAtSec=0`。
- **真机（05:43:55 BOOT → 05:46:14 recovery，t=141s，正常 clean shutdown，无 Minidump）**：
  - `Enable-PnpDevice ACPI\QCOM1A1B\1` **3.3s 返回 probNow=0**；`SVC qcsubsys: Running`；`OPEN \\.\SUBSYS_ADSP = OK`（AUD20 之前为 ERR2）；dwm(1664)/explorer(5368) 存活。
  - **结论：重签 → 代码完整性通过，0xC0000428 修复；qcsubsys EvtDeviceAdd 正常执行，0xA 崩溃根因彻底解决。**
  - 但 `ENUM ADSP/ADCM/AUCD absent`、`ACPI\QCOM1A22/1AC1/1A29/1A82 absent`、`OPEN \\.\GLINK = ERR2`、`\\.\QSM = ERR2`、`IF {99CA9C16-…}(GLINK)=0`、`IF RPEC 无`、服务 `qcadcm/qcaucd/qcaudminiport/qcaudminiport_Base ABSENT`；PnP 仅 `ACPI\QCOM1A1B\1 prob=0`。
  - Step5 `Disable-PnpDevice` 报"不支持"（System 类设备）；改 `Set-ItemProperty ConfigFlags=1` OK（运行时 reg=1 但 prob 仍 0），关机后 SYSTEM md5 `3d61d588…`，ConfigFlags=1 已落盘。

---

### §164 AUD22 真机结果：ADSP 固件加载被 TZ/PIL 拒绝 `0xFFCFFFBB` → 设备 Code 43；换用 odin 自身 ADSP 固件（AUD23）

- **AUD22 第一次启动（05:48:46 BOOT → 05:50:38 recovery，t=112s）**：payload `000-aud22.cmd` 笔误引用了不存在的 `aud22_enable.ps1`（实际文件 `aud22_probe.ps1`），脚本立即失败并关机；仅证明 hiveset 改后 SYSTEM（24,784,896B）可正常启动、NTFS 干净。
- **AUD22 修正版（05:50:55 BOOT → 05:54:42 recovery，t=228s）**：修正 cmd 引用并重新部署（SYSTEM 经 hiveset 再改 24,797,184B，md5 `ebb51518…`，ConfigFlags=1 / EarlyAttempts=0 / RebootAtSec=0）。PS 探针 `aud22_probe.ps1`（md5 `f1e90e2f…`）实际运行：
  - `S3 baseline prob=22` → `Enable-PnpDevice` **6.5s 返回 prob=0**，`SVC qcsubsys=Running`，`OPEN SUBSYS_ADSP=OK`，`IF_GLINK=0:`。
  - **关键：t=0..20s 状态正常（prob=0 / SUBSYS=OK / qcsubsys Running），t=24s（05:52:46）突然变为 `prob=43`（CM_PROB_FAILED_POST_START）、`SUBSYS_ADSP=ERR2`、`qcsubsys=Stopped`**；此后 76s 保持 43，`ENUM ADSP/ADCM/AUCD=False`、`GLINK/QSM ERR2`，`qcadsprpc/QCRPEN/qcGLINK=Running`。
  - step_monitor/step_events/step_logfiles 三文件未写到 ESP（trace 中 S6/S7/S8 有记录但 WriteFlush 静默 catch；已改为同时写 `C:\aud23` 并 cmd 末尾 copy 回 S:，AUD23 验证）。
- **根因定位（磁盘取证）**：
  - `C:\Windows\LiveKernelReports\QCSS_ADSP` 于 21:52:43 UTC 创建；WER ReportQueue 出现 `QCSS_ADSP-20261217-0552.dmp`（3MB，LkmdTel live kernel dump；AUD21 也有一份 05:45 的）。
  - dump 内明文日志：**`[HLOS] Emitted DEVICE_EVENT_LOAD_IMAGE_ERROR from DEVICE_STATE_LOAD_IMAGE. (status: 0xFFCFFFBB)`**（该字符串位于 `qcsubsys8350.sys` RVA 0x52aa0 / 0x5c300 / 0x5b830）。→ qcsubsys 的 ADSP 状态机在 LOAD_IMAGE 阶段调用 PIL 加载 ADSP 镜像失败，返回 `0xFFCFFFBB`（TZ/PIL 固件校验/元数据拒绝类错误），随后设备被标记 Code 43 并停驱动。
  - dump 模块列表含 `qcpil.sys`, `qcsubsys8350.sys`, `qcadsprpc8350.sys`, `qcglink8350.sys`, `QCPILFilter.sys`, `watchdog.sys`。
  - 设备 `System32\drivers\qcpil.sys` md5 `570dafa6…` = 本地 `out/qcpil.sys`（ELF parser/PIL，服务 `qcPILC` Running，`\\.\PIL=OK`，`QCOM1AE0\2&daba3ff&0` 实例，`SubsystemLoad\ADSP` IsOverridden=1/MemoryAddress=2249195520/Alignment=1MB/Reservation=0x2100000）。
  - **部署的 `qcadsp8350.mbn`（md5 `ef55d6f8…`，15,211,516B）来自 Surface Duo 2 包，与 Xiaomi MIX 4（odin）TZ 不匹配 → 0xFFCFFFBB。**
- **修复准备（odin 原厂固件）**：从设备 recovery 挂载 `/dev/block/sde10`（dsp_a，ext4）见 `/firmware/image/`（`/dev/block/sde5` modem_a vfat 已挂 /firmware）含 odin 原厂 ADSP 分片：`adsp.mdt`(8,780B, ELF32 header + 27 phdrs, 与 Surface mbn 头一致) + `adsp.b00..b25`（b00=0x394 头/phdr 表；b01..b25 与 ph1..ph25 的 filesz 逐一相等；`mdt = b00+b01`）。按 phdr 的 `p_offset` 将 bXX 填入合并成单文件 ELF：`out/odin-fw/qcadsp8350.mbn`（21,016,576B，md5 `377cb07618ad8ccd379f93d2fba2a81a`，27 段无重叠，末段 ph26 filesz=0）；同时把 odin `battmgr.jsn`（md5 `0d755b18…`）替换 Surface 版；`adspr.jsn`/`adspua.jsn` 与设备原厂一致。
- **AUD23 部署（05:58 前后 BOOT，进行中）**：推 odin 合并镜像到 `System32\drivers\qcadsp8350.mbn`、odin `battmgr.jsn`，清理旧 QCSS_ADSP/WER 队列，SYSTEM 重置 EarlyAttempts=0/RebootAtSec=0/ConfigFlags=1；payload `out/umdtest/roundAUD23/{aud23_probe.ps1 md5 e1af8d90…, 000-aud23.cmd md5 bf1616bc…}`，监控 80s（20×4s）prob / ENUM / OPEN(SUBSYS/GLINK/QSM/PIL) / IF(GLINK/GLINK2/PIL/FASTRPC) / services，并输出到 C:\aud23 与 S:\AUD23。验证 ADSP LOAD_IMAGE 是否通过、ADSP/ADCM 子设备与 GLINK 接口是否出现。

---

### §165 AUD23 真机结果：odin 原厂合并固件通过 TZ 校验（`0xFFCFFFBB` 消失），qcpil 报 `0xE0148203`；根因指向 MemoryReservation 33MB < odin 实际 57MB（准备 AUD24）

- **部署（05:57:51 BOOT → 06:01:17 recovery，t=207s）**：推 odin 合并 `out/odin-fw/qcadsp8350.mbn`（21,016,576B，md5 `377cb07618ad8ccd379f93d2fba2a81a`）与 odin `battmgr.jsn`（md5 `0d755b18…`）；SYSTEM hiveset 后 24,809,472B（EarlyAttempts=0/RebootAtSec=0/ConfigFlags=1），md5 `9845eae8…`；清旧 QCSS/WER 队列；payload `out/umdtest/roundAUD23/aud23_probe.ps1`（e1af8d90…）+ `000-aud23.cmd`（bf1616bc…）。本轮验证了 C:\audXX + cmd 末尾 copy 回 S: 方案，7 个结果文件全部落在 ESP `S:\AUD23`。
- **真机结果**：
  - `Enable-PnpDevice` 3.3s → prob=0；t=0..20s 保持 prob=0 / `\\.\SUBSYS_ADSP=OK` / qcsubsys Running / `\\.\PIL=OK` / `IF_GLINK` 空。
  - **t=24s 再次 prob=43（CM_PROB_FAILED_POST_START）、SUBSYS=ERR2、qcsubsys Stopped**（与 AUD22 同一时刻模式，驱动内部 ~24s 超时/流程失败）；ENUM ADSP/ADCM/AUCD 始终 False。
  - 新 WER live dump `ReportQueue\Kernel_15d_...\QCSS_ADSP-20261217-0559.dmp`（3MB，已拉 `/private/tmp/QCSS_ADSP-20261217-0559.dmp`）：明文日志 **`[HLOS] Emitted DEVICE_EVENT_LOAD_IMAGE_ERROR from DEVICE_STATE_LOAD_IMAGE. (status: 0xE0148203)`**。状态码由 `0xFFCFFFBB` 变为 `0xE0148203` → 换 odin 固件后 TZ/PIL 校验已过，但卡在 qcpil 后续加载。
- **qcpil 代码定位（`out/qcpil.sys` md5 `570dafa6…`）**：
  - `0xE0148203` literal 位于 `0x361a4`（邻接 `0x361a0=0xC000000D`、`0x361a8=0xE0148209`）；唯一引用 `0x35db4: ldr w21, #0x361a4`，函数 `0x35b..` 调用 `bl 0x335d8` 后 `cmn w0,#2 / cmp w0,#1 / cmp w0,#2 / cmp w0,#5`，返回值不在 {-2,1,2,5} 时落默认 `0xE0148203`。`0x335d8` 遍历 phdr 表（count `[x27+0x3c]`），调用 `0x32d60`，检查 `[x0+0x18]` bit27（`0x08000000` LOAD segment 标志）并映射/写入 segment，返回 w24。字符串含 `<-- HASH Segment`、`DYNAMIC Segment`、`LOAD Segment`、`NULL Segment`、`UNKNOWN Segment`、`HashTable`。
- **内存配置取证（设备树 + 注册表）**：
  - odin device tree `/sys/firmware/devicetree/base/reserved-memory/pil_adsp_region@86100000/reg`：base **0x86100000**、size **0x03900000（57MB = 59,768,832）**；pil_cdsp 30MB、pil_slpi 47MB。
  - SYSTEM hive 当前 ADSP override（SYSTEM hive `ControlSet001\Enum\ACPI\QCOM1AE0\2&daba3ff&0\Device Parameters\SubsystemLoad\ADSP`）：IsOverridden=1、MemoryAddress=2249195520（=0x86100000 正确）、MemoryAlignment=1048576、**MemoryReservation=34603008（0x2100000 = 33MB，来自 Surface ext_adsp INF，小于 odin 实际 57MB）**；`ControlSet001\Control\Class\{4d36e97d-…}\0036\SubsystemLoad\ADSP` 同样 MemoryReservation=33MB。
- **AUD24 准备（未部署）**：`out/umdtest/roundAUD24/aud24_probe.ps1`（md5 `2fc5dab5ad46db6c5b815ef86f886d2b`，16×4s=64s 监控，省略慢/报错的 WinEvent 步骤）、`000-aud24.cmd`（md5 `1300a428dba1593234b05ddafb9b2365`）；计划用 hiveset 将上述两处 MemoryReservation 改为 **59768832**（0x03900000），同时重置 EarlyAttempts/RebootAtSec/ConfigFlags，保留 odin 固件与 qcsubsys 重签版，验证 `0xE0148203` 是否消失、ADSP/ADCM 子设备与 GLINK/QSM/PIL/FASTRPC 接口是否出现。

---

### §166 AUD24 真机结果：`MemoryReservation` 33MB→57MB 修复 `0xE0148203`，ADSP 镜像加载与 TZ 鉴权通过；当前卡在 `DEVICE_STATE_WAIT_FOR_SMP2P_BOTH` 等 ADSP SMP2P（ERR_HDL_RDY + PWR_CLK_RDY）超时；AUD25 部署 ext_adsp 资源文件验证

- **AUD24 部署（06:03:32 BOOT → 06:06:40 recovery，t=189s）**：SYSTEM 两处 `ADSP\MemoryReservation` 改为 59,768,832（0x03900000，与 odin device tree `pil_adsp_region@86100000` = 57MB 及 odin ELF 段 p_paddr 总跨度 0x87300000..0x8ac00000=0x3900000 精确一致）；其余保持 odin `qcadsp8350.mbn`（377cb076…）、odin `battmgr.jsn`（0d755b18…）、重签 `qcsubsys8350.sys`（3c4a6f41…）；SYSTEM md5 `41c80641…`；payload `out/umdtest/roundAUD24/{aud24_probe.ps1 2fc5dab5…, 000-aud24.cmd 1300a428…}`。AUD24 结果文件 7 个全部落盘。
- **真机结果**：
  - `Enable-PnpDevice` 3.47s → prob=0；t=0..16s prob=0 / `\\.\SUBSYS_ADSP=OK` / qcsubsys Running / PIL=OK；**t=18–20s 仍转 prob=43、SUBSYS=ERR2、qcsubsys Stopped**（时间与 AUD22/23 相同）。
  - 新 WER live dump `QCSS_ADSP-20261217-0605.dmp`（3MB，已拉 `/private/tmp/QCSS_ADSP-20261217-0605.dmp`）：明文日志变为 **`[HLOS] Emitted DEVICE_EVENT_EXTERNAL_STATE_TIMER_EXPIRY from DEVICE_STATE_WAIT_FOR_SMP2P_BOTH`** —— `DEVICE_EVENT_LOAD_IMAGE_ERROR` / `0xE0148203` 完全消失，证明 **MemoryReservation 修复生效：odin 固件已通过 TZ 校验并成功加载、释放复位**。
- **qcsubsys 状态机解码（`out/drv-snd5/subsys/qcsubsys8350.sys`，状态名/事件名表在 .rdata 0x59d60 起 {id,pad,ptr}，转移表在 .data 0x69550 起三元组 {state,event,next}）**：
  - 正常启动路径：`ENTRY(0x10000) → LOAD_FTD_PATH_MAPPINGS → REQUEST_P0 → SYSMON_BEFORE_POWERUP → LOAD_IMAGE → RPE_IN_RESET → START_SMP2P_THREAD → AUTH_IMAGE → (RELEASED_FROM_RESET) → WAIT_FOR_SMP2P_BOTH(0x20001) → EXIT`。
  - `WAIT_FOR_SMP2P_BOTH` 需同时收到两个事件：`0x10 DEVICE_EVENT_SMP2P_ERR_HDL_RDY`（→ GOT_ERR_HDL_RDY）与 `0x11 DEVICE_EVENT_SMP2P_PWR_CLK_RDY`（→ GOT_PWR_CLK_RDY），两事件齐 → `DEVICE_STATE_EXIT`；缺任一则 20s 后 `EXTERNAL_STATE_TIMER_EXPIRY` → 设备 Code 43 并停 qcsubsys。
  - SMP2P 读取代码：`Smp2pRead` @ `.text 0x20410`，轮询共享内存回调返回 32bit 数据 `w6`，日志 `Smp2pRead returned Ack='%s', ErrFatal='%s' (data: 0x%x)`（bit0=Ack，bit3=ErrFatal；`(data & 9)!=0` 时返回 1）；SMP2P 监控线程字符串在 `.text 0x1bca4`。ADSP 未置起两 bit。
- **对 odin/Surface 固件对比**：两份 ELF 头/phdr 结构相同（ELF32, 27 phdrs）；Surface p_paddr 跨度 0x87300000..0x89400000 = 0x2100000 恰为原 MemoryReservation 33MB；odin 跨度 0x87300000..0x8ac00000 = 0x3900000 = 57MB。合并 ELF 26 个段与 odin `adsp.b00..b25` 逐字节校验 26/26 匹配，`adsp.mdt = b00+b01`（8780B）复核一致。**排除镜像合并错误**。
- **注册表核查（SYSTEM.aud24post）**：qcsubsys 设备参数 `ACPI\QCOM1A1B\1\Device Parameters` 已含 ADSP ImagePath / RPEC / Interfaces（3 个 GUID：PIL_TZ、FASTRPC、GLINK）/ MANU / IgnoreWdogEnabled / UefiLoadedImageTZProcID=0x1f / SpuAriFuseWorkAroundEnabled / ADSP Children(SLM1 QCOM1A0F, ADCM QCOM1A22) / PDInfo(audio_pd, charger_pd) / Resources BinaryPath=RADS.bin / Mappings\FASTRPC\Default 76 个哈希子键（Local/Remote 齐全）；qcpil 设备 `ACPI\QCOM1AE0\2&daba3ff&0\Device Parameters\SubsystemLoad\ADSP` 已持久化 MemoryReservation=59768832。但 **`C:\Windows\System32\drivers\ADSP` 目录尚不存在**（ext_adsp 的 76 个 .so/.bin 未部署），CDSP/SDSP 目录与 qdsp6m.qdb/cdspr.jsn/modemr.jsn/slpir.jsn/slpius.jsn/RAMS 等亦未部署；PDSR 设备 `ACPI\QCOM1ADF\2&daba3ff&0` 已枚举但无 `qcpdsr` 服务。
- **AUD25 部署（进行中）**：推 `/private/tmp/aud25res.tar`（188MB：`out/drv-snd2/ext_adsp/{ADSP(76 文件 148MB), CDSP(34 文件 33MB), SDSP(1.4MB)}` + `qdsp6m.qdb, cdspr.jsn, modemr.jsn, slpir.jsn, slpius.jsn, RAMS/RCDS/RSCS/RSPU.bin`）解开到 `System32\drivers\`；payload `out/umdtest/roundAUD25/{aud25_probe.ps1, 000-aud25.cmd}`（64s 监控）。目的：验证 ADSP 启动是否因缺少共享库/资源文件而未能置起 SMP2P ERR_HDL_RDY/PWR_CLK_RDY。

---

### §167 AUD25 真机结果：ext_adsp 资源 188MB 已部署，仍卡 `WAIT_FOR_SMP2P_BOTH`（~20s 超时）；排除“缺资源文件”假说

- **部署（06:11:54 BOOT → 06:14:55 recovery，t=183s）**：解包 `/private/tmp/aud25res.tar`（188MB，`out/drv-snd2/ext_adsp/{ADSP 76 文件 148MB, CDSP 34 文件 33MB, SDSP 7 文件 1.4MB}` + `qdsp6m.qdb` + `cdspr.jsn/modemr.jsn/slpir.jsn/slpius.jsn` + `RAMS/RCDS/RSCS/RSPU.bin`）到 `C:\Windows\System32\drivers\`（未覆盖 RADS.bin/adspr.jsn/adspua.jsn/battmgr.jsn/qcadsp8350.mbn；设备校验 ADSP=76、CDSP=34、SDSP=7、qdsp6m.qdb 5,744,359B md5 `c312ba23…`、ADSP\bm2n15.bin md5 `2ce8163c…`）。SYSTEM 重置后 md5 `c94407ebb73313deebd4cb735fadbcf5`（24,842,240B，MemoryReservation 仍 59768832）；payload `out/umdtest/roundAUD25/{aud25_probe.ps1, 000-aud25.cmd md5 de03bf96…}`。
- **真机结果**：Enable 3.32s → prob=0；t=0..16s prob=0 / `\\.\SUBSYS_ADSP=OK` / qcsubsys Running；t=20s 起 prob=43 / SUBSYS=ERR2 / qcsubsys Stopped；ENUM ADSP/ADCM/AUCD 始终 False；dwm/explorer 存活、正常关机。新 QCSS dump `/private/tmp/QCSS_ADSP-20261217-0607.dmp`（3,145,728B）仍为 **`[HLOS] Emitted DEVICE_EVENT_EXTERNAL_STATE_TIMER_EXPIRY from DEVICE_STATE_WAIT_FOR_SMP2P_BOTH`**。拉取 System.evtx（19,992,576B，41806 条）近段无 QCOM1A1B/ADSP 相关事件。
- **结论**：ext_adsp 共享库/资源文件齐全并不能让 ADSP 置起 SMP2P ERR_HDL_RDY/PWR_CLK_RDY → 不是资源缺失问题。回到 ADSP 固件字符串线索：`servreg_qdi_notifier_user.c`、`servreg_notif_worker_task(): received ack from root`、`ERR RDY SMP2P bit set successfully` —— ADSP 内 servreg 模块需通过 QMI/Service Registry 从 AP 侧 “root”（PDSR）收到 ack 后才置 ERR RDY SMP2P 位；AP 侧对应驱动即 `qcpdsr.sys`（设备 `ACPI\QCOM1ADF`，此前未安装）。

---

### §168 AUD26 真机结果：离线安装 `qcpdsr`（PDSR）后设备 `ACPI\QCOM1ADF` prob=31（FAILED_ADD）、服务 Stopped；SMP2P 仍超时；定位到 EvtDeviceAdd 依赖 `\Device\IPC`

- **准备**：
  - 确认 `out/drv-snd3/subsys/qcpdsr.sys`（302,208B，md5 `b41e79dc19325e0d03422b4ac975f42f`，Qualcomm/DigiCert 签名，PE checksum 0x51490）与 `qcpdsr.inf`（UTF-16LE：Class=SYSTEM/{4d36e97d-…}，匹配 `ACPI\QCOM1ADF`，Service `qcpdsr` Type=1 Start=3 LoadOrderGroup=Extended Base，KMDF 1.33，IFR `WppRecorder_UseTimeStamp=1`）。
  - `out/drv-snd2/ext_adsp/SurfaceDuo2_ext_adsp8350.inf` 的 PDSR 扩展段：`PDToSubsysDeviceMapping\audio|charger` 的 `SubsysDevice`=`\Device\SUBSYS_ADSP`；`JSON_PathMapping` 的 `json\battmgr|adspua|adspr|slpir|slpius` 的 `path`=`%13%\*.jsn`。
  - 以设备 recovery 中的 SYSTEM（md5 `b0cda1c16fe116d3812ed3a40d7fe61d`）为底制作 `/private/tmp/SYSTEM.aud26`（md5 `873aa027152558aba8fb193410193448`，25,141,248B）：`ControlSet001\Services\qcpdsr`（Type=1,Start=3,ErrorControl=1,ImagePath=`\SystemRoot\System32\drivers\qcpdsr.sys`,DisplayName=`Qualcomm(R) Protection Domain Service Registry Device`,LoadOrderGroup=`Extended Base`, Parameters\WppRecorder_UseTimeStamp=1, Parameters\Wdf:{KmdfLibraryVersion=1.33,WdfMajorVersion=1,WdfMinorVersion=33}）；驱动类 `Control\Class\{4d36e97d-…}\0101`（DriverDesc/ProviderName=Qualcomm Incorporated/DriverDate=8-11-2023/DriverVersion=1.0.3820.3000/InfPath=qcpdsr.inf/InfSection=PDSR_Device.NT/MatchingDeviceId=`ACPI\QCOM1ADF`/DeviceCharacteristics=0x100）；类键、设备实例键、`Device Parameters` 三处均写入 PDSRReg_common + 5 条 JSON 路径；`Enum\ACPI\QCOM1ADF\2&daba3ff&0`：ConfigFlags=0、Service=`qcpdsr`、Driver=`{4d36e97d-…}\0101`、DeviceCharacteristics=0x100。推 `qcpdsr.sys` 至设备 `System32\drivers\qcpdsr.sys`（校验 md5 b41e79dc…）。
  - payload `out/umdtest/roundAUD26/{aud26_probe.ps1 md5 ce3e35ef403cf48646c4444ef8a98a83, 000-aud26.cmd md5 57c7f2f95e1f0aeaeac9ac0be8bea155}`：SVC 列表新增 `qcpdsr`，每次监控输出 `ADF prob/dev`（含 desc/svc/drv/cfgFlags）。
- **真机结果（06:18:25 BOOT → 06:21:39 recovery，t=195s）**：
  - S3 baseline：`ACPI\QCOM1A1B\1 prob=22`；**`ACPI\QCOM1ADF\2&daba3ff&0 status=0x01802400 prob=31 svc=qcpdsr drv={...}\0101 cfgFlags=0`**（prob 31 = CM_PROB_FAILED_ADD，设备 AddDevice/EvtDeviceAdd 失败；`qcpdsr=Stopped` 全程如此，boot 时即失败）。
  - Enable qcsubsys 3.69s → prob=0；t=0..16s prob=0 / `\\.\SUBSYS_ADSP=OK` / qcsubsys Running；t=20s 起 prob=43 / SUBSYS=ERR2 / qcsubsys Stopped；ENUM ADSP/ADCM/AUCD 始终 False；dwm 1672 / explorer 5372 存活、正常关机。
  - 新 QCSS dump `/private/tmp/QCSS_ADSP.aud26.dmp`（3,145,728B）仍为 `[HLOS] Emitted DEVICE_EVENT_EXTERNAL_STATE_TIMER_EXPIRY from DEVICE_STATE_WAIT_FOR_SMP2P_BOTH`。拉取 System.evtx（19,992,576B）仅见旧时间（21:41 UTC）的 qcsubsys/PnP 219 记录，无 qcpdsr/QCOM1ADF 事件。
  - 核查 SYSTEM.aud26post：qcpdsr 键新增 `SharedState` 子键（WDF 已绑定/加载过），`Enum\ACPI\QCOM1A0D\2&daba3ff&0` Service=`QCIPC_ROUTER` Driver=`{…}\00f0` ConfigFlags=0（IPC Router 设备节点存在）；`Services\QCIPC_ROUTER` 为 legacy 服务 ImagePath=`\SystemRoot\System32\drivers\qcipcrouter8350.sys` Start=3。
- **逆向分析（qcpdsr.sys）**：仅导入 ntoskrnl/HAL；UTF-16 字符串含 `\Device\IPC`(RVA 0x1a910)、`\Device\PDSR`、`\DosDevices\PDSR`、`PDSR started/crashed`、`PDToSubsysDeviceMapping`、`SubsysDevice`、`JSON`、`Path`；EvtDeviceAdd（.text 0x163c0）：初始化 `\Device\IPC` 名称 → `IoRegisterPlugPlayNotification`（EventCategoryDeviceInterfaceChange=2）注册 IPC router 设备接口通知（失败日志 `xport_open: IoRegisterPlugPlayNotification failed`）→ `WdfIoTargetCreate`（失败日志 `WdfIoTargetCreate failed`）→ 等待 `IPCR_INTERFACE`（超时日志 `wait timed out(%d ms)`）。qcipcrouter8350.sys 同样含 `\Device\IPC`。
- **推断**：qcpdsr 在早期 ACPI 设备启动阶段执行 EvtDeviceAdd 时 IPC Router（`\Device\IPC` / 设备接口）尚未就绪 → AddDevice 失败留下 prob=31/Stopped，PnP 不重试，导致 PDSR 未提供 servreg 响应。**AUD27 计划**：开机后在探针中查询 `QCIPC_ROUTER`/`QCOM1A0D` 状态，并对 `ACPI\QCOM1ADF\2&daba3ff&0` 执行 `Restart-PnpDevice`（必要时 Disable/Enable）重试 qcpdsr；若 prob→0/qcpdsr Running，再 Enable qcsubsys 验证 SMP2P 握手是否通过。
---

### §169 AUD27 真机结果：QCIPC_ROUTER 已 Running、QCOM1A0D prob=0，但开机后 Disable/Enable 重试 qcpdsr 仍为 prob=31（EvtDeviceAdd 依然失败）；排除“早期启动时序”单一假说

- **部署（06:24:05 BOOT → 06:27:18 recovery，t=195s）**：SYSTEM 以 `/private/tmp/SYSTEM.aud26post`（md5 `b41eee25…`）为底重置 EarlyAttempts=0/RebootAtSec=0/QCOM1A1B ConfigFlags=1 → `/private/tmp/SYSTEM.aud27`（md5 `43c276b7affbdd01a3c55f11f7b6a456`，25,153,536B）。payload `out/umdtest/roundAUD27/{aud27_probe.ps1 md5 fcca5fff…, 000-aud27.cmd md5 bc0fafc7…}`：新增 `QCIPC_ROUTER` 服务监控、`QCOM1A0D` prob 监控；Enable qcsubsys 前查询 `QCIPC_ROUTER/qcpdsr/qcGLINK/qcadsprpc/qcPILC` 服务状态与 ADF/A0D prob，并在 ADF prob≠0 时尝试 `Restart-PnpDevice`（本机无此 cmdlet）/回退 `Disable-PnpDevice`+`Enable-PnpDevice` 重试。
- **真机结果**：
  - baseline：`ADF prob=31`、`A0D prob=0`；`QCIPC_ROUTER=Running`、`qcpdsr=Stopped`、`qcGLINK/qcadsprpc/qcPILC=Running`。
  - `Restart-PnpDevice` 不可用（cmdlet 未识别）→ `ADF Disable/Enable OK`（成功执行）→ **`ADF after D/E prob=31`，qcpdsr 仍 Stopped**（重启设备后 EvtDeviceAdd 仍失败，已非纯早期启动时序问题）。
  - Enable qcsubsys 2.41s → prob=0；t=0..16s prob=0/`\\.\SUBSYS_ADSP=OK`/qcsubsys Running；t=20s 转 prob=43/Stopped；ENUM ADSP/ADCM/AUCD 始终 False；A0D 全程 prob=0、QCIPC_ROUTER 全程 Running；dwm/explorer 存活、正常关机。
  - 核查 SYSTEM.aud27post：`Services\QCIPC_ROUTER\Parameters` 完整（ProcessorID=1、NumTransports=5，Parameters\0..4 五路 SMEM 传输：RemoteSS=mpss/lpass/dsps/cdsp/wpss、PortName=IPCRTR、Size/Count 表齐全）；`Enum\ACPI\QCOM1A0D\2&daba3ff&0` 绑定 `QCIPC_ROUTER`/`{…}\00f0`。
- **qcpdsr 二进制核查**：内置两个设备接口 GUID：`{80932DC7-7F69-4040-9312-F9997D587C76}`(RVA 0x1c110) 与 `{58354DB3-F2A3-406A-A5FD-3EA0D99DDCDB}`(RVA 0x1c120)。EvtDeviceAdd（.text 0x163c0）流程：构造 `\Device\IPC` UNICODE_STRING → `IoRegisterPlugPlayNotification`（EventCategoryDeviceInterfaceChange=2, GUID=RVA 0x1c120=`{58354DB3-…}`）→ `KeWaitForSingleObject` 相对超时 1s（-10,000,000）→ 超时打印 `IPCR_INTERFACE wait timed out(1000 ms)` → `WdfIoTargetCreate`/`WdfIoTargetOpen`/`WdfIoTargetQueryForInterface`（GUID=RVA 0x1c110=`{80932DC7-…}`）→ `ipc_router_core_open_with_options` → 成功打印 `xport_open succeeded`。qcipcrouter8350.sys 代码在 .text 0x27c4/0x2a7c/0x13690 引用这两个 GUID（0xd290/0xd2a0）创建/管理设备接口。
- **下一步（AUD28，已部署 06:28:29 启动）**：在探针中补充 `CM_Get_DevNode_PropertyW` 查询 `DEVPKEY_Device_ProblemStatus`（ADF 的失败 NTSTATUS），用 `CM_Get_Device_Interface_ListW` 列出上述两个 GUID 的接口实例及 `\\.\IPC`/`\\.\PDSR` 打开探测，定位究竟卡在接口等待、TargetOpen、QueryForInterface 还是 ipc_router_core_open；据此修注册表/服务配置。
---

### §170 AUD28 真机结果：IPC Router 两个设备接口均已发布、`\\.\IPC` 可打开，但 qcpdsr 仍 prob=31（EvtDeviceAdd 失败）；排除“接口缺失”；改用 ProblemStatus(pid=4) 取失败 NTSTATUS（AUD29）

- **部署（06:28:29 BOOT → 06:31:49 recovery，t=201s）**：SYSTEM 底 `/private/tmp/SYSTEM.aud27post`（md5 `b05fd780…`）重置后 `/private/tmp/SYSTEM.aud28`（md5 `52da61445400dbaf675ec208df57b9c0`，25,165,824B）。payload `out/umdtest/roundAUD28/{aud28_probe.ps1 md5 aa2a24ef…, 000-aud28.cmd md5 b84bb4b0…}`：新增 C# `CM_Get_DevNode_PropertyW` ProblemStatus 探测、`CM_Get_Device_Interface_ListW` 枚举两个 IPC GUID 接口、`\\.\IPC`/`\\.\PDSR` 打开测试。
- **真机结果**：
  - baseline：`ADF prob=31`、`A0D prob=0`；**`IF_G1=1:\\?\ACPI#QCOM1A0D#2&daba3ff&0#{80932dc7-7f69-4040-9312-f9997d587c76}`、`IF_G2=1:\\?\ACPI#QCOM1A0D#2&daba3ff&0#{58354db3-f2a3-406a-a5fd-3ea0d99ddcdb}`** —— qcipcrouter 两个接口都已发布；**`OPEN_IPC=OK`、`OPEN_PDSR=ERR2`**（\\.\IPC 存在可打开，PDSR 设备未创建）。`QCIPC_ROUTER=Running`、`qcpdsr=Stopped`。
  - `ADF ProblemStatus=cr=37`、`A0D ProblemStatus=cr=37`：PID 用 14 错误（DEVPKEY_Device_ProblemStatus 应为 pid=4），需下一轮修正。
  - `Restart-PnpDevice` 仍不可用；`Disable/Enable OK` 后 `ADF prob=31`、`ProblemStatus2=cr=37`、两个接口列表仍为 1 条、`QCIPC_ROUTER=Running`、`qcpdsr=Stopped`。
  - Enable qcsubsys 2.43s → prob=0；t=0..16s prob=0/SUBSYS OK/qcsubsys Running；t=20s prob=43/Stopped；ENUM ADSP/ADCM/AUCD 始终 False；dwm 1676 / explorer 5484 存活、正常关机。
- **qcpdsr 反汇编补充**：DriverEntry(.text 0x46000) 建立 WDF_DRIVER_CONFIG Size=0x20、DriverInit/EvtDeviceAdd=0x23010（PAGE）；EvtDeviceAdd 0x23010 初始化 PDSR 设备名 `\Device\PDSR`/`\DosDevices\PDSR`、DMF 模块（0x2e728/0x2eb78 等）、`WdfDeviceInitAssignName`(0x23474, 0x218 函数表项)、`WdfDeviceInitSetPnpPowerEventCallbacks`(0x233ec)、设备创建(0x23640) 等；早前分析的 0x163c0 为 DMF 模块回调（xport_open：IoRegisterPlugPlayNotification(GUID 58354DB3-…)→1s 等接口→WdfIoTargetCreate/Open/QueryForInterface(GUID 80932DC7-…)+`ipc_router_core_open_with_options`→`xport_open succeeded`，另有 xport_reg/unreg/send/close 日志字符串）。接口均存在，失败可能在 EvtDeviceAdd 的其它检查/配置读写或 DMF/设备初始化。
- **AUD29（已部署 06:32:56 启动）**：把 ProblemStatus 的 PROPERTYKEY pid 改为 4（并尝试 PowerShell `DEVPKEY_Device_ProblemCode`）以拿到 EvtDeviceAdd 失败的 NTSTATUS，定位具体失败步骤。
---

### §171 AUD29 真机结果：ProblemStatus(pid=4) 仍 CR_NO_SUCH_VALUE（属性不暴露）；IPC 接口/OPEN_IPC 正常、Disable/Enable 后仍 prob=31；AUD30 改为补丁 qcpdsr 自记录失败事件 ID

- **部署（06:32:56 BOOT → 06:36:01 recovery，t=186s）**：SYSTEM 底 `/private/tmp/SYSTEM.aud28post`（md5 `3a951692f0ae2fa5abb14bc1168ff21e`）重置 → `/private/tmp/SYSTEM.aud29`（md5 `810be39c0a84fda254a741d77965c9b6`，25,178,112B）；payload `out/umdtest/roundAUD29/{aud29_probe.ps1 md5 f06d7b4e…, 000-aud29.cmd md5 c7ade683…}`（ProblemStatus pid=4，并追加 `Get-PnpDeviceProperty DEVPKEY_Device_ProblemCode` 行）。pull 后 post hive `/private/tmp/SYSTEM.aud29post` md5 `0a768ce22b54ce7bf84f056b88bec4ac`。
- **真机结果**：
  - baseline：`ADF prob=31`、`A0D prob=0`；`IF_G1`/`IF_G2` 各 1 条（`\\?\ACPI#QCOM1A0D#2&daba3ff&0#{80932dc7-…}` / `#{58354db3-…}`）、`OPEN_IPC=OK`、`OPEN_PDSR=ERR2`；`QCIPC_ROUTER=Running`、`qcpdsr=Stopped`、`qcGLINK/qcadsprpc/qcPILC=Running`。
  - `ADF ProblemStatus=cr=37`、`A0D ProblemStatus=cr=37`（pid=4 同为 CR_NO_SUCH_VALUE，该属性未暴露，A0D 正常设备也 cr=37）；`ADF ProblemCodePS` 行未出现在 `step_enable.txt`（PS 行内 try 语法/输出问题，不再使用）。
  - `Restart-PnpDevice` 不可用；回退 `Disable-PnpDevice`+`Enable-PnpDevice` 成功 → `ADF after D/E prob=31`、`ProblemStatus2=cr=37`、`IF_G1_2`/`IF_G2_2` 仍各 1 条、`QCIPC_ROUTER=Running`、`qcpdsr=Stopped`。
  - Enable qcsubsys 2.28s → prob=0；t=0..16s prob=0/`\\.\SUBSYS_ADSP=OK`/qcsubsys Running；t=20s 起转 prob=43/Stopped；ENUM[ADSP/ADCM/AUCD] 始终 False；A0D 全程 prob=0；dwm/explorer 存活、正常关机。
  - 额外拉取 `Microsoft-Windows-Kernel-PnP%4Configuration.evtx`（`/private/tmp/KernelPnP.aud29.evtx`，693 条，22:xx 仅 6 条 odinpep 400）、`Kernel-PnP%4Device Management.evtx`、`UserPnp%4DeviceInstall.evtx` 均无 qcpdsr/ADF 记录。
- **AUD29post hive 核查**：`Enum\ACPI\QCOM1ADF\2&daba3ff&0` 已含 HKR `json\{adspr,adspua,battmgr,slpir,slpius}`（`path=C:\Windows\System32\drivers\*.jsn`）与 `PDToSubsysDeviceMapping\{audio,charger}\SubsysDevice=\Device\SUBSYS_ADSP`（Device Parameters、实例键、类 0101 三处均有）；`Services\qcpdsr\Parameters\Wdf`=1.33 等齐全；`Properties` 子键仅有 PnP 标准属性，**缺少 INF 的 `AddProperty WDTFSOCDeviceCategory`**（`{5D078032-6378-437B-8DA5-9B32B7CA3FDD}\0007` UINT32=2）与 `PDSRACL` Security SD。同批其他 QCOM 设备（QCOM1A5C 等）的 `Device Parameters` 也未存 Security 值。
- **qcpdsr EvtDeviceAdd 进一步反汇编**：入口 0x23010 依次：0x2e728(DeviceInit)（非空否则 0xC0000001/ev0x24）→ WdfDeviceInit 配置(+0x3f8/+0x610/+0x1e8/+0x210/+0x218，0x23474 AssignName `\Device\PDSR`) → 0x2eb78(DMF collection) → WdfDeviceInitSetPnpPowerEventCallbacks(+0x1b8) → WdfDeviceCreate(+0x258, ev0x29) → DMF 设备配置(0x2ec40/+0x4c0，ev0x2a/0x2b) → +0x658 device property(ev0x2c) → +0x68/iotarget 创建、0x2ff88(DMF IoTarget open，ev0x2d) → 设备属性/WMI 配置(+0x2a0/+0x170/+0x650/+0x68，ev0x2e/0x2f/0x30/0x31/0x32) → WdfDeviceInterface/注册(0x28f78，ev0x34，内部 ev0x88/0x89/0x8a) → 0x29360 检查状态（返回 0xC0000225 STATUS_NOT_FOUND 视为 OK，ev0x35 level3）→ cleanup/ev0x37 返回。所有失败路径经 DMF trace wrapper 0x1630/0x16e8（w6=event id，w4=level，[sp]=status）。
- **AUD30 方案（已构建）**：`/private/tmp/patch_qcpdsr_trace.py` 剥离原签名后：将 .text VirtualSize 0x19d44→0x19e00 以容纳 cave 0x1ad44..0x1adfe；在 0x1630/0x16e8 入口写入 `b cave`，cave stub 保存 x0-x7/x29/x30，读取 caller 的 `[sp]`(status) 与 w6(event id)、w4(level)，对 level<4 的 trace 用 RtlWriteRegistryValue(RTL_REGISTRY_SERVICES=1, path=`qcpdsr`, value=`Path`(复用 0x44a70 字符串), REG_BINARY 8B={event_id,status}) 落盘，再恢复寄存器 pacibsp 跳回原函数+4；用 Odin pki sha256 重签 → `out/drv-snd6/subsys/qcpdsr_trace.sys`（285,648B，md5 `9162b1a87d0d6245463c6267e31d1980`，已 objdump 校验 cave/入口指令与签名 digest）。AUD30 探针在 baseline/D-E 后读取 `HKLM\SYSTEM\CurrentControlSet\Services\qcpdsr` 的 `Path` 值（解出 ev_id/status）并跑 `pnputil /enum-devices`。
---

### §172 AUD30 真机结果（突破）：补丁 qcpdsr 自记录到 `ev=0x25 status=0xC0000034`；pnputil 同样显示 ProblemStatus=0xC0000034 → 失败点是 `WdfFdoInitAllocAndQueryProperty(DeviceDesc)`，因 ADF 设备实例缺少 `DeviceDesc` 属性；AUD31 补 DeviceDesc 等实例值后重试

- **部署（06:41:41 BOOT → 06:44:57 recovery，t=198s）**：SYSTEM 底 `/private/tmp/SYSTEM.aud30post`（md5 `a8648aa85ac6baa640f195da14613425`，pull 后手动拉取；`SYSTEM.aud30` md5 `893f381ec3d4fc4af7b9ec640f05b230`，25,190,400B）由 `/private/tmp/SYSTEM.aud29post` 经 `apply_aud27.py` 重置；驱动换 `out/drv-snd6/subsys/qcpdsr_trace.sys`（md5 `9162b1a87d0d6245463c6267e31d1980`，285,648B，DEVICE 侧校验一致）；payload `out/umdtest/roundAUD30/{aud30_probe.ps1 md5 026edfd1…, 000-aud30.cmd md5 54a92479…}`（加 C# `RegVal` 读 `HKLM\SYSTEM\CurrentControlSet\Services\qcpdsr\Path` 的 [ev,status] 8B REG_BINARY、`pnputil /enum-devices /instanceid ACPI\QCOM1ADF\2&daba3ff&0`）。
- **真机结果**：
  - **`REGTRACE boot=len=8 ev=0x25 status=0xc0000034`**，`REGTRACE afterDE=len=8 ev=0x25 status=0xc0000034`（Disable/Enable 重试同一失败点）；post hive `Services\qcpdsr\Path = 25 00 00 00 34 00 00 c0` 持久化确认。补丁 stub 运行正常、未崩溃；dwm 1672 / explorer 5472 存活、正常关机。
  - **`PNPUTIL`：`问题代码: 31 (0x1F) [CM_PROB_FAILED_ADD] | 问题状态: 0xC0000034`**（STATUS_OBJECT_NAME_NOT_FOUND），与 trace 完全一致。
  - 其余同前：baseline ADF prob=31/A0D prob=0；IF_G1/IF_G2 各 1 条、OPEN_IPC=OK/OPEN_PDSR=ERR2、QCIPC_ROUTER=Running、qcpdsr=Stopped；Enable qcsubsys 2.21s → prob=0；t=0..16s prob=0/SUBSYS=OK，t=20s 起 prob=43/Stopped；ENUM[ADSP/ADCM/AUCD] 始终 False；A0D 全程 prob=0。
  - 探针中 `ADF ProblemCodePS=` 行因 PowerShell 不支持表达式中 `try` 打印一条错误（不影响后续执行），AUD31 移除该行。
- **根因定位（WDF 表偏移映射）**：WdfFunctions 偏移 0x3f8（index 127）为 `WdfFdoInitAllocAndQueryProperty(DeviceInit, DeviceProperty, PoolType, MemoryAttributes, PropertyMemory)`。EvtDeviceAdd 0x231e4-0x23228 调用 `Func(Globals, DeviceInit, 0, 1, 0, &out)`（DeviceProperty=0=DevicePropertyDeviceDescription，PoolType=1，属性=NULL，out=WDFMEMORY*），返回 `STATUS_OBJECT_NAME_NOT_FOUND (0xC0000034)` → event 0x25 失败分支；成功路径会调用 +0x610(`WdfMemoryGetBuffer`) 取字符串并 `RtlInitUnicodeString`（event 0x26）。原因：离线安装只写了 `Service`/`Driver`/`ConfigFlags`，**未写 `ACPI\QCOM1ADF\2&daba3ff&0` 实例键的 `DeviceDesc`（DEVPKEY_Device_DeviceDesc）等标准值**（对比 QCOM1A1B 有 DeviceDesc/FriendlyName，QCOM1AE0 有 DeviceDesc/Mfg/ClassGUID；pnputil 也显示“设备描述: 未知/类名: 未知”）。因此 qcpdsr 的 EvtDeviceAdd 在第一步查询设备描述即失败 → CM_PROB_FAILED_ADD(31) / 问题状态 0xC0000034。
- **AUD31 方案（已准备）**：基于 `SYSTEM.aud30post`，在 `ControlSet001\Enum\ACPI\QCOM1ADF\2&daba3ff&0` 写入 `DeviceDesc`=「Qualcomm(R) Protection Domain Service Registry Device」REG_SZ、`FriendlyName` 同值、`Mfg`=「Qualcomm Incorporated」、`ClassGUID`=`{4d36e97d-e325-11ce-bfc1-08002be10318}`，删除旧的 `Services\qcpdsr\Path` 诊断值，并重置 EarlyAttempts/RebootAtSec/QCOM1A1B ConfigFlags=1；继续使用 qcpdsr_trace.sys（如后续步骤再失败可继续读出下一事件 ID）。探针更新为 AUD31 并移除 ProblemCodePS 行。

---

### §173 AUD31 真机结果（突破）：补齐 DeviceDesc/FriendlyName/Mfg/ClassGUID 后 **qcpdsr 成功加载 prob=0 / Running / `\\.\PDSR` 可打开**；但 ADSP 仍卡 `DEVICE_STATE_WAIT_FOR_SMP2P_BOTH` t=20s 超时（prob=43）——PDSR 设备存在≠完成 servreg/QMI 握手，下一步 AUD32 给 qcpdsr 加分支 marker 诊断 xport_open/reg/JSON 配置

- **部署（06:47:12 BOOT → 06:50:23 recovery，t=192s）**：SYSTEM 底 `/private/tmp/SYSTEM.aud30post`（md5 `a8648aa85ac6baa640f195da14613425`）→ `/private/tmp/SYSTEM.aud31`（写入后 md5 `a7d5e406ba13c317ac11dd73afd9b835`，25,223,168B）：
  - `ControlSet001\Enum\ACPI\QCOM1ADF\2&daba3ff&0` 写入 REG_SZ：`DeviceDesc`="Qualcomm(R) Protection Domain Service Registry Device"、`FriendlyName` 同值、`Mfg`="Qualcomm Incorporated"、`ClassGUID`="{4d36e97d-e325-11ce-bfc1-08002be10318}"；
  - 重置 `Q2qA660Pnp\Parameters` EarlyAttempts=0/RebootAtSec=0、`QCOM1A1B\1` ConfigFlags=1；`hiveset del Services\qcpdsr Path`（残留 REG_NONE 空值，无害）。
  - 驱动仍 `out/drv-snd6/subsys/qcpdsr_trace.sys`（md5 `9162b1a87d0d6245463c6267e31d1980`，285,648B）；payload `out/umdtest/roundAUD31/{aud31_probe.ps1 md5 f33a5e1c…, 000-aud31.cmd md5 97d29a1f…}`（移除坏掉的 ProblemCodePS 行，保留 REGTRACE 读取/pnputil）。
  - 脚本 `/private/tmp/deploy_aud31.sh`、`/private/tmp/pull_aud31.sh`；结果 `out/umdtest/roundAUD31/out/`；post hive `/private/tmp/SYSTEM.aud31post` md5 `8deed38933ceb6ccf38fddbc31c07217`。
- **真机结果**（`step_enable.txt`、`step_monitor.txt`、`trace.txt`）：
  - baseline：**`ADF prob=0`、`A0D prob=0`**；`REGTRACE boot=len=8 ev=0x35 status=0xc0000225`（event 0x35 = 0x29360 返回 STATUS_NOT_FOUND 被接受的成功分支，EvtDeviceAdd 完整走完）；pnputil：设备描述正常、类 System、状态**已启动**、无问题；`DEV ADF: status=0x0180000A prob=0`。
  - `IF_G1`/`IF_G2` 各 1 条；**`OPEN_IPC=OK OPEN_PDSR=OK`**；`pre/post svc qcpdsr=Running`、`QCIPC_ROUTER=Running`、`qcGLINK/qcadsprpc/qcPILC=Running`。
  - Enable qcsubsys 3.28s → probNow=0；monitor t=0..16s prob=0、`SUBSYS=OK`、qcsubsys Running；**t=20s 起 prob=43、`SUBSYS=ERR2`、qcsubsys Stopped**；ENUM[ADSP/ADCM/AUCD] 始终 False；A0D 全程 prob=0；qcpdsr 全程 Running。
  - 新 WER dump `/private/tmp/QCSS_ADSP.aud31.dmp`（3MB）字符串仍 **`[HLOS] Emitted DEVICE_EVENT_EXTERNAL_STATE_TIMER_EXPIRY from DEVICE_STATE_WAIT_FOR_SMP2P_BOTH`**；`/private/tmp/OdinStage3.aud31.log` 正常（dwm/explorer 存活、正常关机）。
- **qcpdsr 逆向补充（AUD31 后）**：
  - 无 UTF-16 长串：`\Device\IPC`(0x1a910)、`\Device\PDSR`(0x44930)、`\DosDevices\PDSR`(0x44950)、`\DosDevices\`(0x44a50)、`Path`(0x44a70)、`JSON`(0x44a80)、`SubsysDevice`(0x44a90)、`PDToSubsysDeviceMapping`(0x44ab0)、`BranchTrackEnabled`(0x44bb0)、`MaxReportSizeInMB`(0x445d8)、`\Registry\Machine\SYSTEM\CurrentControlSet\Control\LKMDTel`(0x44600)、`IsCarrierFWUpdateDisabled`(0x1a408/0x1a420)。
  - **DbgPrintEx 日志格式串是 ASCII 在 .text 尾部 RVA 0x1a800..0x1ad44**（源文件 `X:\qcdksrc\main\latest\b\src\qmi\qcsi\qmi_csi_xport_ipc_wdf.c` @0x1a818）：`xport_open`(0x1a928)、NO MEMORY、`IoRegisterPlugPlayNotification failed(%d)`(0x1a958)、`IPCR_INTERFACE wait timed out(%d ms)`(0x1a990)、`WdfIoTargetCreate failed(%d)`(0x1a9c8)、`WdfIoTargetOpen failed`(0x1a9f8)、`WdfIoTargetQueryForInterface failed`(0x1aa28)、`ipc_router_core_open_with_options failed(%d)`(0x1aa60)、`xport_open succeeded. xp(%p)`(0x1aaa0)、`xport_reg`(0x1aad0)、`reg_server failed(%d)`(0x1aae0)、`reg_server succeeded`(0x1ab18)、`xport_unreg`(0x1ab50)、`dereg_server succeeded`(0x1ab98)、`xport_send`(0x1abd0)、`xport_close`(0x1ac10)、`close succeeded`(0x1ac50)、+init/Entry/Exit/deinit。调用形态：`ldr x8,[0x1b000+0x170](DbgPrintEx); w0=0x4d,w1=3,x2=fmt,x3=file,x4=line,x5=func/arg; blr x8`。
  - **xport_open 0x163c0..0x169b0**：0x163e8 用 `\Device\IPC`；`IoRegisterPlugPlayNotification`(GUID G2 0x1c120, cb 0x150ca0) → `KeWaitForSingleObject` 1s 超时打印 0x1a990 → `WdfIoTargetCreate/Open`(DesiredAccess 0x1f0000, ShareAccess=3)/`QueryForInterface`(GUID G1 0x1c110) → `[x20+0xf8]` `ipc_router_core_open_with_options`，成功 0x16934 打印 0x1aaa0 返回 x20，失败 0x168d0 打印 0x1aa60 并清理。x20 = 上层分配的 xport 上下文（+0x1e8/+0x1f0 链表节点等）。
  - **xport ops 表在 .data RVA 0x1e560..**：0x1e568=0x169e0(xport_reg)、0x1e570=0x16a90(xport_unreg)、0x1e580=0x170f0、0x1e588=0x16e10、0x1e590=0x170e0、0x1e598=0x163c0(xport_open)、0x1e5a0=0x16b40、0x1e5a8=0x174b0；引用点 0x1513c/0x1524c（`qmi_csi_xport_ipc_wdf_init` 0x15110 / deinit 0x151f8，把 transport 注册进全局列表 0x1ec98/0x1eca0/0x1ed10，最多 10 个）。
  - `xport init` 0x13a30 被 PnP 回调内调用：0x21294（SelfManagedIoInit 0x21000 内）和 0x215cc（0x21430 内）；deinit 0x17678。
  - **EvtDeviceAdd 成功路径**：0x231e4 Func+0x3f8=WdfFdoInitAllocAndQueryProperty → 0x2329c Func+0x610=WdfMemoryGetBuffer（ev0x26）→ 0x23338 清 0x90B PnpPower callbacks @x26+0x158：+0x160=0x21430(EvtDeviceD0Entry)、+0x170=0x21650(EvtDeviceD0Exit)、+0x180=0x21ed0(PrepareHardware)、+0x190=0x21870(SelfManagedIoCleanup)、+0x1a0=0x21000(SelfManagedIoInit)；调 0x2eb78(DMF config)、`WdfDeviceInitSetPnpPowerEventCallbacks`(+0x1b8)、`WdfDeviceInitAssignName`(+0x218, `\Device\PDSR`)、Func+0x650、`WdfDeviceCreate`(+0x258) → 之后 DMF/设备属性/接口注册/0x28f78/0x29360(symbolic link，返回 0xC0000225 接受) → 0x24280 cleanup → ev0x37 返回。
  - 函数 0x28a78（JSON/PD 注册表读取主函数之一，被 0x28700/0x28980 调用；内部 event 0x7e..0x81 等；0x28c80 起读 `Path`、`JSON`、`PDToSubsysDeviceMapping`、`SubsysDevice` 并调 0x336c0/0x27e78/0x273e8 解析）。
  - Windows 侧 Wdf01000 函数表定位：.rdata 0xa5660 起 648 个函数指针表（index127 = `WdfFdoInitAllocAndQueryProperty` → RVA 0x4fcb0）。`build.sh` 旧 WDK 路径 `/tmp/wdk` 不存在；`analysis/Wdf01000.dis` 存在。
- **AUD32 计划**：在 `patch_qcpdsr_trace.py` 的 cave/重签框架上扩第二组 hook，把关键分支写入 `HKLM\SYSTEM\CurrentControlSet\Services\qcpdsr` 的 REG_BINARY 值 `T2`（与 `Path` 区分）：`xport_open` 成功/各失败分支（timeout/WdfIoTargetCreate/Open/QueryForInterface/open_with_options）、`xport_reg`/`unreg`/`send`/`close` 成功/失败、init/deinit、JSON 配置读取事件（0x7e.. 经现有 hook 也写 `Path`，探针在 Enable 前后再读）。同时静态核查 `0x28a78` 读的 registry key 是 HKR 还是 Service Parameters；探针 baseline/D-E/Enable 前后读 `Path`+`T2`。

### §174 AUD32 真机结果：qcpdsr 的 QMI IPC transport 完全打通（`xport_open succeeded` → `ipc_router_core_reg_server succeeded` → `pnp_notification` 回调，无任何失败日志）；但 Enable qcsubsys 后 PDSR 无新日志，ADSP 仍 t=20s `WAIT_FOR_SMP2P_BOTH` 超时（prob=43）——需 AUD33 hook rx/send/reg 参数确认 QMI 消息是否到达与回复

- **部署**：BOOT_SENT 06:55:51 → RECOVERY_DETECTED t=183s 06:58:53（设备日志 status start 06:50:30 / ready 06:50:31 / done 06:51:57，设备/主机时钟有偏移，按原日志记录）。
  - SYSTEM：基于 `/private/tmp/SYSTEM.aud31post`（md5 `8deed38933ceb6ccf38fddbc31c07217`）用 `apply_aud27.py` 重置 EarlyAttempts/RebootAtSec/QCOM1A1B ConfigFlags=1 → `/private/tmp/SYSTEM.aud32`（md5 `533699e68dfc179ff521b91a46c67723`，25,235,456B）。
  - 驱动：新构建 `out/drv-snd7/subsys/qcpdsr_dbg.sys`（285,648B，md5 `3ead014c1ca062f04935aa4e0dbd392c`，unsigned md5 `30a86e362f7b74b0246b8662abb60ab9`），部署为设备 `C:\Windows\System32\drivers\qcpdsr.sys`。
  - payload `out/umdtest/roundAUD32/{aud32_probe.ps1 md5 d4d3cf2bb458b66e6a202ecce745f4c2, 000-aud32.cmd md5 15ce0ff9332bbbc8cd2ed2fd5eaa23c8}`；探针在 baseline/afterDE/afterEnable/每次 monitor 读 `Path` 和所有 `Fxxx` 值（`[NV]::LogVals()`）。
  - 脚本 `/private/tmp/deploy_aud32.sh`、`/private/tmp/pull_aud32.sh`；结果 `out/umdtest/roundAUD32/out/`；post hive `/private/tmp/SYSTEM.aud32post` md5 `bd35944af0caefc1b0bbed91ecbf83f9`；WER dump `/private/tmp/QCSS_ADSP.aud32.dmp`（3,145,728B）；`/private/tmp/OdinStage3.aud32.log`。
- **AUD32 补丁 `/private/tmp/patch_qcpdsr_dbg.py`（已成功上机验证）**：
  - 起点 `out/drv-snd6/subsys/qcpdsr_trace.sys`（AUD30 补丁，md5 `9162b1a87d0d6245463c6267e31d1980`，本身源自原厂 `out/drv-snd3/subsys/qcpdsr.sys`）。
  - 扩展 `.rdata` VirtualSize 0x2ad0→0x2c00，在 RVA `0x1dad0` 写入 ASCII hex 表 `"0123456789ABCDEF"`（16B）。
  - 扩展 `PAGE` VirtualSize 0x2433c→0x24400，并给 PAGE 段 characteristics 加 `IMAGE_SCN_MEM_NOT_PAGED 0x08000000`（原 0x60000020→0x68000020）。
  - 在 PAGE 尾部 cave `RVA 0x4533c..0x453e3`（168B，42 条 instr；该 cave 总 196B，剩 28B）写入 DbgPrintEx 捕获 trampoline：保存 x0-x7/x30，按 `w2 & 0xfff` 查 hex 表构建 UTF-16 注册表值名 `F<3位hex>`，调用 IAT `0x1b188` 的 `RtlWriteRegistryValue(1, "qcpdsr"(0x1adf0), name, REG_BINARY=3, {w6,w4}, 8)`，然后恢复 x0-x7、加载 IAT `0x1b170` 真 DbgPrintEx 调用、恢复 x30 返回。
  - 把 20 个 .text DbgPrintEx 调用点 `blr x8` 改为 `bl 0x4533c`：`0x13a84,0x13abc,0x15ce0,0x16028,0x1612c,0x1619c,0x16394,0x1658c,0x168f8,0x1695c,0x16998,0x16a48,0x16a70,0x16af8,0x16b20,0x16c38,0x16e7c,0x170c0,0x176b8,0x17774`。PAGE 0x43xxx 的 11 个 DbgPrintEx 调用点（w0=5，LKMDTEL 等）故意不改。
  - objdump 校验通过：trampoline 反汇编正确（`strh/ubfx/ldrb w12,[x13,x11]/str/ldr/ble` 等正常）；`osslsigncode verify` digest 匹配（chain 自签错误为预期）；20 个调用点校验 word=0xD63F0100 并成功改为 bl。
- **AUD32 真机结果**：
  - baseline：`ADF prob=0`、`A0D prob=0`；`REGTRACE boot=len=8 ev=0x35 status=0xc0000225`（成功分支）；`PNPUTIL` 已启动无问题；`OPEN_IPC=OK OPEN_PDSR=OK`；`IF_G1`/`IF_G2` 各 1 条；`pre/post svc QCIPC_ROUTER=Running, qcpdsr=Running, qcGLINK/qcadsprpc/qcPILC=Running`。
  - **`FVALS boot` 与 `FVALS afterEnable` 及全程 monitor 相同**：
    `F858(arg=57a13db0,line=107) FAA0(arg=57a13db0,line=458) FB18(arg=00000000,line=490) FCA0(arg=00000000,line=820) FCB8(arg=00000080,line=822)`
    解码（`/private/tmp/decode_map.txt`）：F858=`pnp_notification` `xp(%p)`；**FAA0=`.text` `xport_open succeeded. xp(%p).` (line458)**；**FB18=`ipc_router_core_reg_server succeeded.` (line490)**；FCA0=`qmi_csi_xport_ipc_wdf_init` `Entry.` (line820)；FCB8=`Exit.` (line822)。**没有任何失败消息**（无 F958/F990/F9C8/F9F8/FA28/FA60/FAE0/FBE0/FC20 等）。
  - `Enable qcsubsys` 3.08s → probNow=0；monitor t=0..16s prob=0 / `SUBSYS=OK` / qcsubsys Running；**t=20s 起 prob=43、`SUBSYS=ERR2`、qcsubsys Stopped**；ENUM[ADSP/ADCM/AUCD] 始终 False；ADF/A0D 全程 prob=0；qcpdsr 全程 Running；Enable 及 monitor 期间 qcpdsr 无新增 DbgPrintEx 消息（FVALS 无变化）。
  - dwm.exe PID 1548、explorer.exe PID 5244 存活；正常关机回 recovery。
  - WER dump `/private/tmp/QCSS_ADSP.aud32.dmp` strings 仍只有 `[HLOS] Emitted DEVICE_EVENT_EXTERNAL_STATE_TIMER_EXPIRY from DEVICE_STATE_WAIT_FOR_SMP2P_BOTH`（2 条）。
- **结论**：PDSR 设备/驱动/QMI IPC transport / QMI server 注册链路已完全打通；问题不在 qcpdsr 启动或注册，而在 ADSP 仍不置 SMP2P ready（可能：ADSP 根本没发 servreg QMI 消息、发错 instance/service、qcpdsr 收到但未回、或 ADSP 自身卡在更早阶段/qcsubsys SMP2P 侧问题）。
- **逆向/静态分析（AUD32 后）**：
  - qcpdsr PE 段布局：`.text va=0x1000 vsz(原)0x19d44 raw=0x400 rsz=0x19e00`；`.rdata va=0x1b000 vsz=0x2ad0 raw=0x1a200 rsz=0x2c00`；`.data va=0x1e000 vsz=0xf30 raw=0x1ce00 rsz=0xa00`；`.pdata va=0x1f000 vsz=0x12d0 raw=0x1d800 rsz=0x1400`；`PAGE va=0x21000 vsz=0x2433c raw=0x1ec00 rsz=0x24400`；`INIT va=0x46000`；`.rsrc va=0x47000`；`.reloc va=0x48000`。文件原 302,208B；AUD30/32 补丁后 285,648B（剥离原签+重签）。
  - **rx 回调 `0x15fd0`**（`ipc_router_core_open_with_options` 的 x2 参数）：形参 `x1`(→x20)、`x2`([sp+0x10] 存，后 `[x19,#0x18]`)、`x3`(→x21，后 `ldr x8,[x21]` 存 `[x19,#0x24]`)、`w4`(→x22，后 `[x19,#0x20]`，疑似长度)、`w5`(→x23，后 `[x19,#0x2c]` 字节)；若 x20==0 打 DbgPrintEx "Received NULL xp"(0x1a880, line241)；否则 alloc 0x30 入队。
  - **event 回调 `0x16150`**：x1→x20，w2=事件号(3/4/5)，x3→x21；w2==3/4/5 分支（4 调 0x15dc0）；x1==0 打 0x1a880 Received NULL xp line278。
  - **`xport_reg 0x169e0`**：`stp w1,w2,[sp,#0x10]`，load `[x20+0x120]` 调 `ipc_router_core_reg_server([x20+8], &{w1,w2})`；成功 0x16a54 打 0x1ab18 返回 0，失败 0x16a28 打 0x1aae0 返回 8。**w1/w2 即 service/instance 参数，可 hook 记录**。
  - **`xport_send 0x16b40`**（失败在 0x16c38 打 0x1abe0；成功无日志）；`xport_unreg 0x16a90`；`xport_close` 0x170c0 打 0x1ac50 close succeeded、0x16e7c 打 0x1ac20 close failed。
  - `0x15ce0` pnp_notification 回调（x5=0x1a800 名称，w4=line107，打 `xp(%p)`）。
  - `.text` 尾部 ASCII DbgPrintEx 格式串 0x1a800..0x1ad44（完整列表见 `/private/tmp/decode_map.txt`）。`/private/tmp/qcpdsr.dis` 为全量反汇编。
  - **PDSR 配置/JSON**：`qcpdsr.inf` `[PDSRReg]` 为空；JSON/PD 映射来自 `SurfaceDuo2_ext_adsp8350.inf` 的 `PDSR_Device_JSN_EXT`（匹配 `ACPI\VEN_QCOM&DEV_1ADF&SUBSYS_AND08350`，odin HWID 是 `...SUBSYS_MTP08350`，需手动写入）；SYSTEM.aud32 中三处（Enum\ACPI\QCOM1ADF\2&daba3ff&0、其 Device Parameters、Class 0101）都有 `json\{adspr,adspua,battmgr,slpir,slpius}\path` 和 `PDToSubsysDeviceMapping\{audio,charger}\SubsysDevice=\Device\SUBSYS_ADSP`。JSON：adspr.jsn sr_domain soc=msm/domain=adsp/subdomain=root_pd/qmi_instance_id=74 + sr_service provider=tms service=servreg；adspua.jsn audio_pd 同样 servreg + provider=avs service=audio；battmgr.jsn charger_pd servreg；slpir/slpius slpi qmi 90。PAGE 0x44978..0x44a30 是 JSON 查询串；`0x28a78` 主函数、`0x2aa3c` 用 "PDToSubsysDeviceMapping"、`0x2a570` 用 "SubsysDevice"。
  - **qcsubsys8350.sys 关键信息**：strings 含 `QMI_CLIENT_SSCTL`, `QMI_CLIENT_SERVREG_LOC`, `QMI_CLIENT_SERVREG_NOTIF`, `QMI_CLIENT_DMS`；`tms/servreg` 字符串 fileoff `0xe6e08` / PAGE RVA `0xe9e08`；状态串 `DEVICE_STATE_WAIT_FOR_SMP2P_BOTH`、`DEVICE_STATE_GOT_ERR_HDL_RDY`、`DEVICE_STATE_GOT_PWR_CLK_RDY`、`DEVICE_STATE_WAIT_FOR_PD_UP/DOWN`、`DEVICE_EVENT_SMP2P_ERR_HDL_RDY/PWR_CLK_RDY` 等；`Smp2pRead returned Ack = '%s', ErrFatal = '%s' (data: 0x%x)`。表明 qcsubsys 用 QMI servreg client/loc/notif 与 PDSR 交互；等 ADSP 的 SMP2P err_hdl_rdy + pwr_clk_rdy。
  - **段空间**：PAGE tail 仅剩 28B；`.rdata` tail 0x1dae0..0x1dc00 可用 288B；内部零间隙候选 `0x1bf95` len115、`0x1c682` len87（结束 0x1c6d8 有 reloc）、`0x1c713` len165（之后 0x1c7b8 是 RSDS）；`.rdata` flags 原 `0x48000040`=READ+NOT_PAGED+INITIALIZED_DATA，无 EXECUTE，放代码需加 `0x20000000`→`0x68000040`（待真机验证）；`.data` 0x1e8dd..0x1ea00 零区被 BSS 全局引用（0x1e900,0x1e9e0/0x1e9e8），不可当 cave。
- **AUD33 计划**：给 qcpdsr 增加通用 registry marker `emit(code12, arg1, arg2)`（值名 `F<3hex>`；复用 hex 表、0x1adf0 路径、IAT RtlWriteRegistryValue），hook `0x15fd0` rx_cb（D01，记录 w4/w5/首 DWORD）、`0x16b40` xport_send（D02，记录 w1/w2/w3）、`0x169e0` xport_reg（D03/R<4hex> 记录 service/instance）、可选 `0x16150` event_cb（D04）；解决代码空间（迁 trampoline 入 .rdata 加 EXECUTE 或内部零隙）；探针改为列出所有 F/R 值并保留 Path/IF/OPEN 检测。

### §175 AUD33（2026-12-17 07:04–07:07）— qcpdsr QMI 钩子实证：仅注册 service 0x40/instance 0x101，Enable 期间零 rx/send/event

- **目标**：在 AUD32 qcpdsr 已注册 QMI server 的基础上，用注册表 marker 直接观测 qcpdsr 的 `rx_cb / event_cb / xport_send / xport_reg` 调用参数，判断 ADSP 启动物理链路中 QMI 双向握手的哪一段缺失。
- **驱动补丁 `out/drv-snd8/subsys/qcpdsr_dbg33.sys`**（签名版 286,160B md5 `f6e5e3637cbabc1757d041ced6eb0a44`；unsigned 282,624B md5 `e27dd6b13325d852a5e2b23996a3910e`；脚本 `/private/tmp/patch_qcpdsr_aud33.py`，基于 `out/drv-snd7/subsys/qcpdsr_dbg.unsigned.sys` md5 `30a86e362f7b74b0246b8662abb60ab9`）：
  - **PAGE raw 插页扩 cave 技术（首次真机验证成功）**：在 PAGE raw 末尾文件偏移 0x43000 插入 0x200 零字节；PAGE VirtualSize/SizeOfRawData 0x24400→0x24600；INIT/.rsrc/.reloc 的 PointerToRawData 各 +0x200（0x43000→0x43200、0x44000→0x44200、0x44a00→0x44c00）；新可执行 cave RVA 0x45400..0x45600（PAGE 本身已有 NOT_PAGED+EXEC 属性，无需改属性）。
  - **通用 emit(code12, arg1, arg2)** @0x45400（32 条指令/128B）：保存 x19/x20/x30 及两个参数，按 hex 表（RVA 0x1dad0）构造 UTF-16 值名 `F<3hex代码>`，调用 IAT RVA 0x1b188 的 `RtlWriteRegistryValue(RTL_REGISTRY_SERVICES=1, "qcpdsr"(RVA 0x1adf0), name, REG_BINARY=3, {w1,w2}, 8)`，恢复寄存器返回。
  - **4 个钩子**（均在 cave 内）：
    * rx_cb 0x15ff8（原 `cbnz x20,0x16030` word 0xB50001D4）→ 0x45480：code `0xE01`，数据 `{len(w22), flag(w23)}`，重放 cbnz 回 0x16030/0x15ffc。
    * event_cb 0x1616c（原 `cbnz x20,0x161a4` word 0xB50001D4）→ 0x45498：code `0xE03`，数据 `{event(x2), x3低32}`，用 x19 暂存 event 后恢复 w2，重放 cbnz。
    * xport_send 0x16b6c（原 `mov w22,#0` word 0x52800016）→ 0x454b8：code `0xE02`，数据 `{dest(w23), len(w25)}`，x22 暂存 w4 后恢复，执行 `mov w22,#0; b 0x16b70`。
    * xport_reg 0x169f0（原 `stp w1,w2,[sp,#0x10]` word 0x29020BE1）→ 0x454d8：code `0xF00|(w1&0xff)`，数据 `{w1,w2}`，栈暂存 w1/w2 调 emit 后重放 stp、b 0x169f4。
  - objdump 校验 cave/补丁点指令正确；osslsigncode remove-signature + Odin pki sha256 重签；真机加载成功（无崩溃、正常关机），证明“扩 raw 插页 + 新建 cave”方法可用。
- **SYSTEM/探针/部署**：`/private/tmp/SYSTEM.aud33`（由 `/private/tmp/SYSTEM.aud32post` md5 bd35944af0caefc1b0bbed91ecbf83f9 经 `/private/tmp/apply_aud27.py` 重置 EarlyAttempts/RebootAtSec/ConfigFlags=1，md5 `128f90c0bf9e53aa4a28067b73097373`，25,247,744B）；`out/umdtest/roundAUD33/aud33_probe.ps1`（md5 `02d3e35acb31abe8566f34fbc463f105`，输出 S:\AUD33 / C:\aud33，LogVals 格式 `Fxxx(a=8hex,b=8hex)`）；`out/umdtest/roundAUD33/000-aud33.cmd`（md5 `ff19dfb3c14a62c1f0247821ede2b65b`，CRLF，300s watchdog + `shutdown /r /f /t 5`）；`/private/tmp/deploy_aud33.sh`、`/private/tmp/pull_aud33.sh`。
- **真机时间线**：07:04:12 BOOT_SENT → Windows 启动正常（dwm/explorer 存活）→ 07:07:22 RECOVERY_DETECTED t=192s；结果 `out/umdtest/roundAUD33/out/`；post hive `/private/tmp/SYSTEM.aud33post` md5 `3165f44b0a60309c3e0e8bf2c9ff31e5`；WER dump `/private/tmp/QCSS_ADSP.aud33.dmp`（3,145,728B）。
- **真机结果**：
  - baseline（trace 07:05:25）：`S3 baseline prob=22`，`S3 REGTRACE=len=8 ev=0x35 status=0xc0000225`；**`FVALS=F858(a=3e090c00,b=0000006b) FAA0(a=3e090c00,b=000001ca) FB18(a=00000000,b=000001ea) FCA0(a=00000000,b=00000334) FCB8(a=00000080,b=00000336) FE03(a=00000001,b=6188fb98) FF40(a=00000040,b=00000101)`**。
    * 解码：F858/FAA0/FB18/FCA0/FCB8 为 AUD32 已知点（a=xp/status，b=行号 0x6b=107/0x1ca=458/0x1ea=490/0x334=820/0x336=822）；
    * **FE03 = event_cb 携带 event=1（x3 低32=0x6188fb98）**，开机时触发一次；
    * **FF40 = xport_reg(service=0x40, instance=0x101)**，QMI server 仅注册一次。
  - `S4 before Enable qcsubsys` 07:05:26.921 → `S5 after Enable qcsubsys elapsed=3.58s prob=0` 07:05:30.514。
  - Monitor t=0..16s prob=0 正常；**t=20s 起 prob=43、qcsubsys=Stopped**；ADF 全程 prob=0、qcpdsr=Running、QCIPC_ROUTER=Running、qcPILC/qcadsprpc/QCRPEN/qcGLINK=Running；ENUM[ADSP/ADCM/AUCD]=False；`OPEN[SUBSYS=OK GLINK=ERR2 QSM=ERR2 PIL=OK]`；`IF[GLINK=0: GLINK2=...F9D15453... PIL=...E2EB84C1... RP=...E022FF1A...\rpc-mapping]`。
  - **全程 FVALS 与 baseline 完全一致**：Enable 及 64s 监控期间**没有任何新 FE01（rx_cb）、FE02（xport_send），FE03 未再触发，FF40 未再注册**。结论：PDSR 在这轮 ADSP 启动中完全未收到/未发出任何 QMI 消息。
  - WER dump 字符串仍只有 2 条 `[HLOS] Emitted DEVICE_EVENT_EXTERNAL_STATE_TIMER_EXPIRY from DEVICE_STATE_WAIT_FOR_SMP2P_BOTH`；post hive 中 `Services\qcpdsr`、QCOM1ADF（json/adspr/adspua/battmgr/slpir/slpius path、PDToSubsysDeviceMapping audio/charger）均齐全。
- **静态分析（ADSP 固件 + qcsubsys）**：
  - `out/odin-fw/qcadsp8350.mbn`（md5 `377cb07618ad8ccd379f93d2fba2a81a`，与设备一致）为 ELF32 Hexagon DSP6（e_machine=0xa4），llvm-objdump `--arch-name=hexagon` 可反汇编；含 `sys_m_smsm.c`/`dog_hal_common.c` 的 “ERR RDY SMP2P bit set successfully/…did not succeed” 日志串、`tz2qdsp_smp2p`、`servreg_qmi_notifier_client.c`/`server.c` 等；固件无 err_hdl_rdy/pwr_clk_rdy 字符串（可能在另一侧置位或由不同命名）。
  - **ADSP dump 映射规律**：`QCSS_ADSP.aud33.dmp` 从偏移 ~0x42400 起是 ADSP 物理内存线性快照，`phys = dump_offset + 0x872bfce4`（跨 segment 3 phys 0x87302000 与 segment 7 phys 0x8755d000 一致）；可看到 QURT kernel/root_process/audio_process/charger_process/ADSP_DRIVER_POOL 等静态/初始化内容，但不含 SMEM/SMP2P 共享内存区间（在该物理区间之外）。
  - `qcsubsys8350.sys`（md5 `3c4a6f4149d799823b3ab5a7c539d432`，AUD20 mutex 补丁版）：导入 `RtlWriteRegistryValue` IAT RVA **0x583a8**（ntoskrnl）；`.text` va 0x1000 raw 0x400 rsz 0x56400；`.rdata` va 0x58000；`.data` va 0x65000；`.pdata` va 0x6d000；`PAGE` va 0x70000 raw 0x6d000 rsz 0x82400（vsz 0x823e8，尾部仅 0x18B）；`INIT` va 0xf3000 raw 0xef400 rsz 0x2600；`.rsrc` va 0xf6000 raw 0xf1a00；`.reloc` va 0xf7000 raw 0xf2400。全量反汇编 `/private/tmp/qcsubsys.dis`。
  - SMP2P 相关格式串（.text，file→rva +0xc00 in .text）：`WriteOutgoingSmp2pBit with 0x%x` 0x52dd0、`Smp2pRead failed with 0x%x` 0x52e20、`Subsystem Type = %d : Smp2pRead returned Ack = '%s', ErrFatal = '%s' (data: 0x%x)` 0x52e50、`New Smp2pRead ...` 0x535a0、`[HLOS] Failure in the SMP2P monitor thread` 0x53218；状态/事件名字符串在 .rdata：`DEVICE_STATE_WAIT_FOR_SMP2P_BOTH` 0x5c930、`DEVICE_STATE_GOT_ERR_HDL_RDY` 0x5ca98、`DEVICE_STATE_GOT_PWR_CLK_RDY` 0x5cab8、`DEVICE_STATE_START_SMP2P_THREAD` 0x5d230、`DEVICE_EVENT_SMP2P_ERR_HDL_RDY` 0x5dbe0、`DEVICE_EVENT_SMP2P_PWR_CLK_RDY` 0x5dc00、`DEVICE_EVENT_SMP2P_SHUTDOWN_ACK` 0x5e420、`DEVICE_EVENT_SMP2P_ERRFATAL` 0x5e4d0；名称表 `{u64 id; u64 ptr}` 位于 file 0x597xx（事件 id 0x10/0x11…）与 0x59dfx（状态 id 0x20001…）。`Smp2pRead` 相关函数 0x1400053f0..0x1400056b8（循环经函数指针读 data/old，变化时打印并检查 bit0/bit3）；0x1400055f0 引用该格式串（x27+0xe50）；0x140020610 引用 New Smp2pRead（x8+0x5a0，位于 0x1400204xx..）；0x140023b78 也引用旧格式串。
  - qcpdsr 中 0x101 常量仅在 0x2d380/0x2d5d4 出现，二进制内无 tms/servreg 字符串，0x40/0x101 与 JSON qmi_instance_id=74 的关系未明（留待后查）。
- **结论与 AUD34 计划**：AUD33 证实 AP 侧 PDSR QMI 已就绪但全程零收发，问题焦点转到 qcsubsys 的 SMP2P 状态机/读取链路与 ADSP 固件是否置位。AUD34 将给 `qcsubsys8350.sys` 打补丁（复用 cave+emit 技术，写 `Services\qcsubsys` 的 `Fxxx` marker），hook：Smp2pRead 返回/数据读取点、SMP2P monitor thread/New Smp2pRead 点、状态机事件处理（0x10/0x11 事件）及 QMI servreg client 发送点，探针同步读取 `Services\qcsubsys` 与 `Services\qcpdsr` 的 F 值。

## 176. AUD34（2026-12-17 07:17–07:20）：qcsubsys 10 钩子首次命中——WriteOutgoingSmp2pBit 调用与状态/事件记录，Smp2pRead 未写（IRQL guard）
- **部署**：主机 07:17:19 BOOT_SENT → Windows 正常进入（`dwm.exe`/`explorer.exe` 存活）→ 07:20:12 recovery detected t=174s。
  - `SYSTEM.aud34`（`/private/tmp/SYSTEM.aud34`）：由 `SYSTEM.aud33post`（md5 `3165f44b0a60309c3e0e8bf2c9ff31e5`）经 `/private/tmp/apply_aud27.py` 重置 EarlyAttempts/RebootAtSec/QCOM1A1B ConfigFlags=1，md5 `97210bcf736b85598f73c77ab58f4e33`（25,260,032B）；部署前设备 SYSTEM 核对一致。
  - qcsubsys 补丁 `/private/tmp/patch_qcsubsys_aud34.py`：基础 `/private/tmp/qcsubsys8350.patched.unsigned.sys`（md5 `feb3969458d41232b51048bca9706c81`，994,816B，AUD20 mutex 补丁版）；在文件偏移 0x56800 插入 0x800 零字节，`.text` VirtualSize/SizeOfRawData 扩至 0x56c00（VA 0x1000..0x57c00），后续节 PointerToRawData 及 Debug Directory 两处指针 +0x800；cave RVA 0x57400..0x57bff（0x800B，EXEC）。emit@0x57400 保存 x19/x20/x30 与 arg1/arg2，先调 HAL IAT 0x58018 `KeGetCurrentIrql`，**仅 PASSIVE(0) 时**构造 UTF-16 名 `F<3hex>` 并调用 ntoskrnl IAT 0x583a8 `RtlWriteRegistryValue(1,"qcsubsys",name,REG_BINARY,{w1,w2},8)`；IRQL≠0 直接跳过返回。10 个 hook（均保存/恢复 x0-x12,x30，重放原指令）：E01 0x5444（old Smp2pRead 0x53f0 入口 cbnz x20，{w20,w22}）、E02 0x55d4（{w9 new data,w8 old data}）、E03 0x5644（{w0 err,w22}）、E04 0x54d4（{w0 res,w22}）、E05 0x204d0（New Smp2pRead 0x20404，{w21 irql,w20}）、E06 0x205f8（{w6,w8}）、E07 0x2066c（{w0,w21}）、E08 0x2054c（{w0,w21}）、E09 0x157ac（WriteOutgoingSmp2pBit 0x15780 入口，{w22 handle,w24 bit}）、E0A 0x24300（0x24178 写入 [ctx+0x278]，{w24,w25}）。
  - 产物：`out/drv-snd9/subsys/qcsubsys8350_aud34.unsigned.sys`（996,864B，md5 `f4bc64b678feb9f46d41cb8b9ba85c1e`）；签名版 `out/drv-snd9/subsys/qcsubsys8350_aud34.sys`（1,000,400B，md5 `ae64ef68d97552e413f6cb3014048937`，设备部署后一致）。
  - 探针 `out/umdtest/roundAUD34/aud34_probe.ps1`（md5 `4eb17862d3431d2c4507dd6921e7c0c0`，CRLF）LogVals 改为同时读 `Services\qcpdsr` 与 `Services\qcsubsys` 的 4 字符 `Fxxx` 值，格式 `qcpdsr:Fxxx(a,b),... | qcsubsys:NONE`；`000-aud34.cmd` md5 `7ad8f49a91751f761b4971f149810590`；qcpdsr 保持 AUD33 版 md5 `f6e5e3637cbabc1757d041ced6eb0a44`；`qcadsp8350.mbn` 保持 `377cb07618ad8ccd379f93d2fba2a81a`。
- **真机结果（结果目录 `out/umdtest/roundAUD34/out/`，post hive `/private/tmp/SYSTEM.aud34post` md5 `b50cf3568b940711be2c37facd97cca3`）**：
  - `step_enable.txt`（Windows 07:07:43）：baseline `ADF prob=0 A0D prob=0`、`REGTRACE ev=0x35 status=0xc0000225`；FVALS `qcpdsr` 与 AUD33 完全一致（F858/FAA0/FB18/FCA0/FCB8/FE03/FF40），`qcsubsys:NONE`；pnputil ADF 已启动；`OPEN_IPC=OK OPEN_PDSR=OK`；pre/post svc QCIPC_ROUTER/qcpdsr/qcGLINK/qcadsprpc/qcPILC 均 Running；**`Enable OK 3.45s probNow=0`**；afterEnable 仍 `qcsubsys:NONE`。
  - `step_monitor.txt`（07:07:47 起每 4s，至 60s）：
    * t=0：prob=0，`OPEN[SUBSYS=OK GLINK=ERR2 QSM=ERR2 PIL=OK]`，SVC qcsubsys=Running；ENUM[ADSP/ADCM/AUCD]=False；`qcsubsys:NONE`。
    * **t=4s（07:07:51.940）：`qcsubsys:FE09(de87bff8,00000001)`** —— 首次实证补丁加载成功且 WriteOutgoingSmp2pBit 被调用：arg1=handle 低32 `0xde87bff8`，arg2=bit 1。
    * t=8s：仍 `FE09(de87bff8,00000001)`。
    * **t=12s（07:08:00.598）：`FE09(de87bff8,00000001),FE0A(00000049,00020001)`** —— 状态/事件记录函数 0x24178 写入 {w1=0x49=**DEVICE_EVENT_RESET_CHILDREN_SKIPPED**，w2=0x20001=**DEVICE_STATE_WAIT_STATES_START**（状态区间哨兵，非表内 handler 状态）}。
    * **t=16s（07:08:04.877）：`FE09(de87bff8,00000000),FE0A(00000049,00020001)`** —— 同一 handle 再次调用 WriteOutgoingSmp2pBit，arg2=0；FE0A 未变。
    * **t=20s（07:08:09.100）起：prob=43，`SUBSYS=ERR2`，qcsubsys=Stopped**；ADF prob=0、qcpdsr/QCIPC_ROUTER/qcPILC/qcadsprpc/QCRPEN/qcGLINK 均 Running；ENUM 始终 False；FE09/FE0A 不再变化。
  - **E01–E08 未在注册表出现**：old/new Smp2pRead 的 8 个 hook 未写出任何 `FE01..FE08`。注意 emit 只在 IRQL==0(PASSIVE) 写注册表，因此目前**不能区分“函数从未被调用”与“在 DISPATCH/APC 等 IRQL>0 被调用后跳过写”**（E09/E0A 被写出说明其调用发生在 PASSIVE）。
  - post hive `ControlSet001\Services\qcsubsys` 持久化值：`FE09`=`f8bf87de 00000000`（handle低32 `0xde87bff8`，bit 0），`FE0A`=`49000000 01000200`（event 0x49，state 0x20001）；`ControlSet001\Enum\ACPI\QCOM1A1B\1` ConfigFlags=1、Service=qcsubsys。WER QC dump `/private/tmp/QCSS_ADSP.aud34.dmp`（3,145,728B，md5 `bfeb6d32bb5c450f7741bd1ddd7e7850`）已拉回。
- **AUD34 后静态分析（qcsubsys 控制流，orig `out/drv-snd5/subsys/qcsubsys8350.sys`）**：
  - **WAIT_FOR_SMP2P_BOTH handler 0x1400bb390**（状态表 0x20002→0xbb390）：入口 x0=subsystem handle（0→返回 0xc0000369）；通过 [0x14006bb98+0x650] 间接调用查 ctx（null→0xc000000d）；**`ldr w8,[ctx+0x32c]; cbnz → 0xbb59c`**：仅当 [ctx+0x32c]!=0 时调用 0x14008f0c0(handle,0)；若 [ctx+0x32c]==0 则日志 line 229 后置 w24=7 并返回 7。调用 0x8f0c0 后：结果 0→日志 line 231→w24=7（返回 7）；结果 1→日志 line 230→返回 0；其它→w21=0xc00002d3→`csel w19,0x1b,w24,lt` 返回 0x1b。
  - **0x14008f0c0**：查 ctx；检查 `[ctx+0x320]`（PoFx Device 句柄，setter 0x14008eec0 写 `[x0+0x320]=x1`，清除点 0x14008f0ac/init 0x1400a1804/0x1400ae760，清除时把 [ctx+0x32c]=0x7fffffff；另有 0x14000f208 把 [x20+8] 写 [ctx+0x32c]）非空（ctx/句柄 null→返回 0xc000000d）。置 [ctx+0x328]=5；若 w22(idx)>=4 → 置 2 返回 2；否则写 in={0,idx} 到 ctx+0x330 并调 `PoFxPowerControl(Device=[ctx+0x320], GUID {3404DAAC-8E2C-41E4-8458-3158E5AD442B} @RVA 0x593e0, In=&ctx+0x330, InSize=8, Out=&ctx+0x338, OutSize=0xc, BytesReturned=sp+0x20)`：out[0]==3 → [ctx+0x32c]=out[2]([ctx+0x340])、[ctx+0x328]=0、返回 0；out[0]==1 → [ctx+0x328]=1、返回 1；PoFx 返回 NTSTATUS==0xC00000BB(STATUS_NOT_SUPPORTED) 时按成功路径（读 [ctx+0x340]→[ctx+0x32c]，返回 0）；其它 → [ctx+0x328]=3、返回 3。
  - **WriteOutgoingSmp2pBit（0x140015780，x0=handle, w1=bit）8 个调用点**：0x00552c（old Smp2pRead 0x53f0，bit=1）、0x020548（New Smp2pRead 0x20404，bit=1）、0x0c0a0c（NONRECOVERABLE_ERROR handler 0x1400c0840，bit=1）、0x091c74（函数 0x140091b70，bit=1，先比对 GUID @0x14005ac98）、0x0759bc（bit=2）、0x00f8cc（函数 0x14000f620，bit=0）、0x013528（函数 0x140013158，bit=0；被 START_SMP2P_THREAD handler 0x1400bc1a0 在 0xbc358 直接调用，0xbc34c 先查 [ctx+0xd39]）。
  - **0x24178 状态/事件记录函数**：写入 [ctx+0x278]=w1、[ctx+0x27c]=w2、+0x280 复制 x3 字符串；8 个直接调用者中 0x1400b5988 传 w1=0x49、w2=[x25]（当前 state id，实机=0x20001）——位于 0x1400b4df0 内，该函数由 0x1400ca050（state 0x10044 表项 handler 地址，0xca774 调 0xb4df0）调用；0x20001 只是状态表哨兵 `DEVICE_STATE_WAIT_STATES_START`（真实等待状态 0x20002=WAIT_FOR_SMP2P_BOTH）。0x140024618 为另一轮询/超时函数（0x91ce4 以 event 0x52 调用）。
  - ADSP 侧证据（AUD33 dump）：固件 3MB 快照中除 99B 加载/启动器改动外，.data/BSS 全零，说明 ADSP 镜像已被 PIL 加载进 RAM 但**固件几乎未执行**（未跑到置位 ERR_HDL_RDY/PWR_CLK_RDY SMP2P）。结合 0x8f0c0 PoFxPowerControl→qcpep（同 GUID 在 `out/qcpep8350-WORKING.sys` RVA 0x19f1e8，处理函数 0x140088ff0 邻域）与 qcsubsys 启动链，下一轮重点验证 PoFx/PEP 调用是否发生/返回什么、以及 Smp2pRead 是否在高 IRQL 被调用。
- **AUD35 计划**：给 qcsubsys 增补 `.rwtrace` RW 节（新 PE 节，任意 IRQL 可写原子 trace 槽：count/IRQL/LR RVA/最近 4 参数 + E09/E0A 环形历史），修复 PASSIVE-only 观测盲区；AUD35 hooks 增加：E0B/E0C WAIT_FOR_SMP2P_BOTH handler 0xbb390 入口/返回、E0D/E0E/E0F 0x8f0c0 入口 / ctx+0x320 加载点 0x8f198 / PoFx 后状态+out 读取点 0x8f25c，保留 E01–E0A 并带 LR 返回地址以定位 WriteOutgoing 调用点；TRACE 在关键 PASSIVE 变更时刷入 `Services\qcsubsys\TRACE`（post hive 解码）。据结果决定修 PEP 电源/复位路径或 SMP2P 位/QMI 流程。

## 177. AUD35 失败根因（`.rwtrace` 缺 NOT_PAGED）→ AUD35b 真机成功：TRACE 实证 `WAIT_FOR_SMP2P_BOTH` 卡在 `PoFxPowerControl(GUID 3404DAAC…) = STATUS_NOT_SUPPORTED`，`[ctx+0x32c]` 被置 0 永不推进；Smp2pRead 全程零调用

- **AUD35 首轮失败（07:26:59 BOOT_SENT → 07:27:57 RECOVERY，t=58s，Windows 未进桌面）**：Stage3 无新日志、SYSTEM hive 仅 2 字节 diff（REGF seq/checksum，说明挂载后早期崩溃）。
  - **根因**：AUD35 给 qcsubsys 新增的 PE 节 `.rwtrace`（RVA 0xF8000, raw 0xF3A00, 0x2000B 字节）Characteristics 设为 `0xC0000040`（INIT_DATA|READ|WRITE），**漏了 `IMAGE_SCN_MEM_NOT_PAGED (0x08000000)`**；原驱动 `.text/.rdata/.data` 均带 0x08000000（如 0x68000020/0x48000040/0xC8000040），仅 PAGE 节 0x60000020 不带。`.rwtrace` 因此成为可分页节，早期高 IRQL 钩子首次访问即缺页蓝屏。
  - **修复**：`/private/tmp/patch_qcsubsys_aud35.py` 两处 characteristics 改 `0xC8000040`（旧脚本备份 `/private/tmp/patch_qcsubsys_aud35.py.pre-notpaged`）；重建 `out/drv-snd10/subsys/qcsubsys8350_aud35.unsigned.sys`（1,006,080B md5 `8423bf4e68cd844ea46d4660de579788`）→ 重签 `out/drv-snd10/subsys/qcsubsys8350_aud35.sys`（1,009,616B md5 `8fcd7f8ab63ef69d7a2305527bc4b586`，PE char @0x37C = `40 00 00 c8`）。
  - **教训**：任何新增 PE 数据节必须带 `IMAGE_SCN_MEM_NOT_PAGED`（与 `.text/.rdata/.data` 一致）。
- **脏卷绕过（未 fsck / 未 force / 未 raw 写）**：AUD35 崩溃后 NTFS 变脏，`mount.ntfs` 拒绝 rw（`unclean file system ... falling back ro`）。改为**只挂 ESP（vfat rw）**，把修复版驱动放到 `S:\AUD35\qcsubsys8350.sys`；新 cmd `out/umdtest/roundAUD35/000-aud35b.cmd`（md5 `1bbbeaa2c29a15a0a3da0482e8e74a78`，在 `echo start ... > status.txt` 之后插入 `copy /y S:\AUD35\qcsubsys8350.sys C:\Windows\System32\drivers\qcsubsys8350.sys >> status.txt` 与 `dir ... >> status.txt`）在 Windows 进桌面后先拷驱动再跑 `S:\AUD35\aud35_probe.ps1`（md5 `07d6aff79f9510577177ff36f0320a05`）。由 `/private/tmp/deploy_aud35b_esp.sh` 部署（删旧 `000-aud35.cmd`，队列只留 `000-aud35b.cmd`）。Windows 启动时自行处理脏卷；probe 后 clean shutdown，NTFS 恢复，pull 脚本挂载成功。
- **AUD35b 真机结果（07:31:57 BOOT_SENT → 07:35:11 RECOVERY_DETECTED，t=195s，Windows 正常进桌面并 clean shutdown）**：
  - Stage3 新 boot 行 `07:10:00.50` 取走并运行 `000-aud35b.cmd`；驱动拷贝成功（status 中 `已复制 1 个文件`，设备 `System32\drivers\qcsubsys8350.sys` md5 确认 `8fcd7f8a...`）。
  - probe（`out/umdtest/roundAUD35/out/status.txt`）：baseline `S3 baseline prob=22`（qcsubsys 禁用）；Enable qcsubsys `elapsed=3.44s prob=0`；monitor t=0..12s prob=0，**t=16s prob=43、qcsubsys=Stopped、OPEN[SUBSYS=ERR2]**；ENUM[ADSP/ADCM/AUCD]=False；ADF prob=0；qcpdsr/QCIPC_ROUTER/qcPILC/qcadsprpc/QCRPEN/qcGLINK 均 Running；dwm/explorer 存活；结束 Set ConfigFlags=1 OK、S10 end prob=43。
  - post hive `/private/tmp/SYSTEM.aud35post` md5 `fc5693d1668a3cfe73d8359e5586a786` 25,272,320B；`/private/tmp/OdinStage3.aud35.log` 127,470B；WER dump `/private/tmp/QCSS_ADSP.aud35.dmp`（3,145,728B，来自 `WER/ReportQueue/Kernel_.../QCSS_ADSP-20261217-0733.dmp`）。结果目录 `out/umdtest/roundAUD35/out/`（status/step_enable/step_events/step_logfiles/step_monitor/trace + c_* + qcsubsys8350.sys）。
  - **TRACE 解码**（`python3 /private/tmp/decode_aud35.py /private/tmp/SYSTEM.aud35post`）：
    - post registry `Services\qcsubsys` F 值：`FE09 a=f8e73ff8 b=0`；`FE0A a=0x49 b=0x20001`；`FE0D a=f8e73ff8 b=2`；`FE0E a=0718c330 b=07178560`；`FE0F a=c00000bb b=0`；`FE0B a=f8e73ff8 b=0x40`；`FE0C a=7 b=0` + `TRACE` 3328B。
    - `TRACE` header @0x400: seq=4, idxA=1, idx9=3。
    - **slots**（count/irql/lr_rva/last）：
      - 09 E09 WriteOutgoing count=3 irql=0 lr=0x13530 last=(f8e73ff8,0)
      - 10 E0A state/event count=1 irql=0 lr=0x242b8 last=(0x49,0x20001)
      - 11 E0B WAIT_BOTH entry count=1 irql=0 lr=0xb5808 last=(f8e73ff8,0x40,0,0x0669ccc0)
      - 12 E0C WAIT_BOTH exit count=1 irql=0 lr=0xbb598 last=(w19=7, w21=0, w24=7, w23=f8e73ff8)
      - 13 E0D 0x8f0c0 entry count=4 irql=0 lr=0xbbccc last=(x0=f8e73ff8, w1=2, x2=e0b25318, x3=0669ce90)
      - 14 E0E ctxchk count=3 irql=0 lr=0x8f190 last=(ctx=0718c330, PoFxDev=[ctx+0x320]=07178560, w22=1, w21=f8e73ff8)
      - 15 E0F postPoFx count=3 irql=0 lr=0x8f1f0 last=(w21 status=0xc00000bb, out0=[ctx+0x338]=0, out2=[ctx+0x340]=0, [ctx+0x32c]=0)
      - **E01–E08（old/new Smp2pRead）slot 全为 0：整个 round 完全没有被调用（任意 IRQL 都没有）！**
    - **rings（共享 seq）**：
      - seq=1 E09 WriteOutgoing w1=handle f8e73ff8 w2(bit)=1 lr_rva=0xc0a10（caller 0xc0a0c，位于 state 0x1001c NONRECOVERABLE_ERROR handler `0x1400c0840`，该处先查 `[ctx+0xd39]`，非 0 才写 bit=1）
      - seq=2 E0A w1=0x49 (RESET_CHILDREN_SKIPPED) w2=0x20001 (WAIT_STATES_START) lr=0x242b8
      - seq=3 E09 bit=1 lr=0xc0a10（第二次）
      - seq=4 E09 bit=0 lr=0x13530（caller 0x1352c，函数 `0x140013158`，被 state 0x10013 START_SMP2P_THREAD handler `0x1400bc1a0` 在 0xbc358 调用，先查 `[ctx+0xd39]`）
- **本轮新增静态分析（qcsubsys base `/private/tmp/qcsubsys8350.patched.unsigned.sys` md5 feb396…，全量反汇编 `/private/tmp/qcsubsys_base.dis`）**：
  - 状态表（file 组：0x63d28 / 0x66528 / 0x686c8；条目结构 fn 为 64 位如 `0x1400bb390`）确认：0x20002 WAIT_FOR_SMP2P_BOTH → 0x1400bb390（f4=0xffffffff）；0x20003 REQUEST_P0 → 0x1400bb720；0x20004 REQUEST_P1 → 0x1400bbab0；0x20009 WAIT_FOR_MODEM_SHUTDOWN_ACK → 0xbad70（f4=0xa）；0x2000b → 0xbe4b0（f4=0x1e）；0x2000e → 0xc2870（f4=0x1e）；0x1001c NONRECOVERABLE_ERROR → 0x1400c0840；0x10013 START_SMP2P_THREAD → 0x1400bc1a0；0x10004 LOAD_IMAGE → 0xbc500；0x10015 AUTH_IMAGE；0x10005 ENUMERATE_CHILDREN → 0xbf9b0；0x20011 → 0xc4f80（f4=0xa）。
  - `0x8f0c0` 三个调用点：`0x1400bb5a4`（WAIT_FOR_SMP2P_BOTH，w1=0）、`0x1400bb938`（REQUEST_P0 handler 0xbb720，w1=1）、`0x1400bbcc8`（REQUEST_P1 handler 0xbbab0，w1=2）。
  - 三个 handler 逻辑（已反汇编）：
    - WAIT_FOR_SMP2P_BOTH（0xbb390）：handle 非空→查 ctx；`ldr w8,[ctx+0x32c]; cbnz w8→0xbb59c`（若 ==0 则 log line229 → w24=7 return 7）；0xbb59c 调 `0x8f0c0(handle,0)`：返回 0→log line231→w24=7 return 7；返回 1→log line230→w24=0,w21=0→return 0（成功推进）；其它→w21=0xC00002D3→return 0x1b。
    - REQUEST_P0（0xbb720）：`ldr w8,[ctx+0x32c]; cmp w8,#1; b.ne 0xbb930`；若 ==1 → log line237 → 0xbba08（w24 仍 0 → return 0 成功）；否则调 `0x8f0c0(handle,1)`：返回 0→log line239→w24=8→return 8（等待）；返回 1→log line238→0xbba08 return 0；其它→w21=0xC00002D3→0x1b。
    - REQUEST_P1（0xbbab0）：`ldr w8,[ctx+0x32c]; cmp w8,#2; b.ne 0xbbcc0`；==2 → log line245 → `b 0xbbd94`（w24=9，待复核）；否则调 `0x8f0c0(handle,2)`：返回 0→log line247→w24=9→return 9；返回 1→log line246→0xbbd98（w24=0→return 0 成功）；其它→w21=0xC00002D3。
  - `0x8f0c0` 调用约定/行为：x0=handle，w1=idx(0..3)；查 ctx（全局表 [0x14006b000+0xb98]+0x650 经函数指针查找）；`ldr x0,[x19,#0x320]`（PoFx Device 句柄，非空）；置 [ctx+0x328]=5；idx>=4→置 2 返回 2；写 in={0,idx} 到 ctx+0x330/334；调 PoFxPowerControl(IAT `.rdata` 0x58198, GUID @RVA 0x593e0 = `acda04342c8ee44184583158e5ad442b` = {3404DAAC-8E2C-41E4-8458-3158E5AD442B}; In=&ctx+0x330 size 8; Out=&ctx+0x338 size 0xc; BytesReturned=sp+0x20)。结果：out[0]==3→[ctx+0x32c]=out[2]([ctx+0x340])、[ctx+0x328]=0、返回 0；out[0]==1→[ctx+0x328]=1、返回 1；NTSTATUS==0xC00000BB→按成功路径读 [ctx+0x340]→[ctx+0x32c]，返回 0；其它→[ctx+0x328]=3、返回 3。
  - `[ctx+0x32c]` 写入点：初始化/重置写 `0x7fffffff`：`0x1400ae9e4`、`0x1400a184c`、`0x140072cc0`；实际值写入：`0x14000f208`（函数 0x14000f0e0 内，`[ctx+0x32c]=[x20+8]`，然后按值 0/1/2 选 w1=7/8/9 调 `0x140024618(x0=[ctx+0x30], w1, 0)`，最后写 `[x22]=x23`；此函数 x0=ctx, x4=struct{x20}, x5, x6，无直接 bl xref/数据指针未找到，可能通过间接回调）；`0x14008f274`（0x8f0c0 内）。
  - `[ctx+0x32c]` 读取点：0xbb538、0xbb8c8、0xbbc58（三个 handler）。
  - **qcpep 侧**：`out/qcpep8350-WORKING.sys`（2,844,056B）与原始 `drivers/zeta/.../qcpep8350.sys`（2,853,104B）中 GUID {3404DAAC...} 均在 `.rdata` RVA 0x19f1e8（file 0x19c9e8）。该 GUID 在 qcpep 的 GUID resolver `0x140088e98`（被 9 个函数调用：0x14008b370、0x14008c3d0、0x14008ee94、0x14008fbe4、0x1400907e4、0x1400910d4、0x140091cc4、0x1400927ac、0x1400933e0）第一个比较（`0x140088ff8 bl 0x14003b1a0`，0x3b1a0=memcmp16 相等返回1）匹配返回 1；调用者 0x14008b370 用返回值索引 `.data` 表 `0x14021aca0 + idx*8` 得字符串指针：table[0]=0x14019d638 "POWER_DEFAULT"、**table[1]=0x14019d648 "POWER_CHANGE_P_STATE"**、[2]="POWER_TEST_CLOCK"、[3]="POWER_SET_SELEXTSOURCE"、[4]="POWER_LOG"、[5]="POWER_CHANGE_P_STATE_V2"、[6]="POWER_QUERY_MONITOR"、[7]="POWER_SDBUS_PSTATE_REGISTER"、[8]="POWER_SDBUS_PSTATE_REQUEST"… 所以该 GUID 对应 qcpep 日志名 `POWER_CHANGE_P_STATE`。0x14008b370 读取 request 的 `[+8]` 指针作 GUID、`[+0x10]` 取 context 指针存 sp+0x68；PEP 处理逻辑尚未完全逆向。
  - **odinpep 现状**：`kmd/odinpep/odinpep.c`（937 行，v14，WDM PnP FDO + `\Device\QCOM_PEPDriver` + CX GPUPWR/ICB/ACD bypass + 32KB log/IOCTL `0x80002000`）；post hive 确认 `Enum\ACPI\QCOM1A17\2&daba3ff&0\Service = odinpep`，`Services\odinpep Start=0 Group=Base`，`Services\qcpep Start=0 Group=Base ImagePath=DriverStore\...\qcpep8350.sys`（qcpep 服务存在但未绑定 PEP0）。odinpep 是普通 WDM，无 PoFx/PEP framework 回调，因此 PoFxPowerControl 无 PEP 处理者→STATUS_NOT_SUPPORTED。
  - **历史背景**：原版 qcpep 绑 PEP0 导致启动/运行卡死（AUD25/§130），已放弃原版 qcpep 绑定，改用 odinpep stub 满足 GPU/SMMU 的 `\Device\QCOM_PEPDriver` 与 {55BECA03...} 接口；运行期对 PEP0 做 PnP 重配会硬复位（禁止）；pep_lmh.py 是给 qcpep 打 LMH 补丁工具。
- **下一步**：解决 PoFxPowerControl STATUS_NOT_SUPPORTED（路线 A 二进制补丁 qcsubsys 0x8f0c0 模拟 PEP 应答快速实验；路线 B 彻底逆向 qcpep POWER_CHANGE_P_STATE 语义/让 PEP 框架注册回调）。


## §178 AUD36 真机：假 PEP 应答消除超时，但状态机未继续（2026-12-17 07:52）

- **目的**：验证 AUD35b 结论——在 `qcsubsys8350.sys` 的 `0x8f0c0` 内 `0x8f1ec`（原 `blr x8` 调 PoFxPowerControl）处改为调用 FAKE（`mov w8,#1; str w8,[x19,#0x338]; mov w0,#0; ret`），强制 out0=1、status=0；同时新增 E10–E13 hook（REQUEST_P0/P1 handler 入口/返回）。
- **构建**：`/private/tmp/patch_qcsubsys_aud36.py`（base `/private/tmp/qcsubsys8350.patched.unsigned.sys` md5 `feb3969458d41232b51048bca9706c81`，assert 通过）；`.rwtrace` char `0xC8000040`（NOT_PAGED 保持）；产物 `out/drv-snd10/subsys/qcsubsys8350_aud36.unsigned.sys` 1,006,080B md5 `2fca6fc777a39f30344a41830c25be9c`，重签 `qcsubsys8350_aud36.sys` 1,009,616B md5 `d04763b0dc40e16bc0692bdf3aed7012`；objdump 验证 `14008f1ec: bl 0x140057e70` 与 FAKE 指令、sections 含 `.rwtrace`。
- **Round**：`out/umdtest/roundAUD36/`：`aud36_probe.ps1` md5 `3fcf2f9c885cf2b843adb2c5ddf41bed`（monitor 20 次=80s，`S:\AUD36`、`C:\aud36`）；`000-aud36.cmd` md5 `0b6aa879c84f5ece2ab88051eb8cb1e2`（copy 驱动到 System32\drivers，watchdog 300 pings + 结尾 shutdown /r /f /t 5）；`/private/tmp/SYSTEM.aud36` = `SYSTEM.aud35post` + `apply_aud27.py` → md5 `5538336f495d1010df0347f942b59762`。部署核对：设备 SYSTEM `553833...`、qcsubsys `d04763...`、qcpdsr `f6e5e363...`、qcadsp8350.mbn `377cb076...`、ESP `AUD36/aud36_probe.ps1` `3fcf2f9c...`、`OdinQueue/000-aud36.cmd` `0b6aa879...`，NTFS 当时 RW_OK。
- **真机时间线**：BOOT_SENT 07:41:32 → RECOVERY_DETECTED t=513s 07:50:09（明显慢于 AUD35b 的 195s；Stage3 07:35:22 起，07:44:18 完成 probe，07:50:09 才回 recovery，疑似 shutdown 阶段被 Running 的 qcsubsys 拖延或 watchdog 触发，原因待查）。Stage3 log：`RUN 000-aud36.cmd @ 7:35:23.59`，`ready`，`AUD36 endProb=0`，`enable rc=0 07:44:17.77`，dwm/explorer 存活，`done 07:44:18.79`。
- **Probe 结果**：baseline ADF/A0D prob=0；REGTRACE `ev=0x35 status=0xc0000225`；OPEN_IPC=OK、OPEN_PDSR=OK；IF_G1/G2 各 1；qcGLINK/qcadsprpc/qcPILC/QCIPC_ROUTER/qcpdsr 均 Running。**`Enable qcsubsys Enable OK 3.86s probNow=0`**（AUD35b 为 3.44s prob=0 随后超时→43）。monitor t=0..76s（20 次）全程 `prob=0`；SVC：`qcsubsys=Running qcpdsr=Running QCIPC_ROUTER=Running qcPILC=Running qcadsprpc=Running QCRPEN=Running qcGLINK=Running qcadcm=ABS qcaucd=ABS qcaudminiport_Base=ABS`；`ENUM[ADSP=False ADCM=False AUCD=False]`；**`OPEN[SUBSYS=OK GLINK=ERR2 QSM=ERR2 PIL=OK]`**（SUBSYS 由 ERR2→OK）；IF[GLINK=0 GLINK2=1 `\?\ACPI#QCOM1A84#0#{f9d15453-...}`, PIL=1 `\?\ACPI#QCOM1AE0#2&daba3ff&0#{e2eb84c1-...}`, RP=1 `\?\ACPI#QCOM1A5C#2&daba3ff&0#{e022ff1a-...}\rpc-mapping`]；ADF/A0D prob=0。结束 `S9 Set ConfigFlags=1 OK`、`S10 end prob=0`。
- **TRACE 解码**（`python3 /private/tmp/decode_aud36.py /private/tmp/SYSTEM.aud36post`）：
  - registry F 值（仅 changed!=0 才写）：`FE09 a=946b6ff8 b=1`；`FE0A a=0x49 b=0x20003`；`FE0D a=946b6ff8 b=1`；`FE0E a=6b949330 b=67d7aaa0`；`FE0F a=0 b=1`；`FE10 a=946b6ff8 b=0xb`（FE11 ret=0/status=0 因 changed=0 未写 key，以 TRACE slot 为准）。
  - header seq,idxA,idx9 = (2,1,1)。slots：
    - 09 E09 WriteOutgoing count=1 irql=0 lr=0xc0a10 last=(946b6ff8,1)（bit=1，来自 NONRECOVERABLE_ERROR handler `0xc0840`）
    - 10 E0A state/event count=1 irql=0 lr=0x242b8 last=(0x49,0x20003)（event RESET_CHILDREN_SKIPPED，state REQUEST_P0）
    - 13 E0D `0x8f0c0` entry count=1 irql=0 lr=0xbb93c last=(946b6ff8,1,439a5318,67d21aa0)（来自 REQUEST_P0 handler `0xbb938`，idx=1）
    - 14 E0E ctxchk count=1 lr=0x8f190 last=(ctx=6b949330, [ctx+0x320]=67d7aaa0, idx=1, handle=946b6ff8)
    - 15 E0F postPoFx count=1 lr=0x8f1f0 last=(w21 status=0, out0=1, out2=0, [ctx+0x32c]=0x7fffffff)
    - 16 E10 REQUEST_P0 entry count=1 lr=0xb5808 last=(handle=946b6ff8, w1=0xb, 0, 0x67d21aa0)
    - 17 E11 REQUEST_P0 exit count=1 lr=0xbb9a8 last=(w19 ret=0, w21 status=0, w24=0, handle=946b6ff8)
    - **slot11/12（WAIT_BOTH E0B/E0C）全零：WAIT_BOTH handler 本轮未被调用**；**slot18/19（P1 E12/E13）全零：P1 未执行**；E01–E08（Smp2pRead old/new）全零。rings：seq1 E09 bit=1 lr=0xc0a10；seq2 E0A event 0x49 state 0x20003 lr=0x242b8。
- **本轮静态新发现**（base 同上，`/private/tmp/qcsubsys_base.dis`）：
  - state/event 枚举（.rdata `{char* name, u64 id}` 表）：state `0x20001=WAIT_STATES_START`、`0x20002=WAIT_FOR_SMP2P_BOTH`、`0x20003=REQUEST_P0`、`0x20004=REQUEST_P1`、`0x20005=REQUEST_P2`、`0x2000b=WAIT_FOR_PD_UP`、`0x20012=WAIT_FOR_LOW_POWER_READINESS`、`0x10013=START_SMP2P_THREAD`、`0x1001c=NONRECOVERABLE_ERROR`；event `0x7=POST_POFX_REGISTER`、`0x8=P0_ACTIVE`、`0x9=P1_ACTIVE`、`0xa=P2_ACTIVE`、`0x11=SMP2P_ERR_HDL_RDY`、`0x12=SMP2P_PWR_CLK_RDY`、`0x49=RESET_CHILDREN_SKIPPED`、`0x4a=EXTERNAL_STATE_TIMER_EXPIRY` 等（235 条）。
  - state handler 表 descriptor at RVA `0x140065500`（header 5×qword `0x10000,0,0,0,0`，entries 0x28 字节从 0x65528 起 ~80 条；副本 0x67d00、0x69ea0 供其他子系统类型）。条目 `{u64 state_id; u64 fn; u64 0; u64 0; u32 f4(timeout?)}`。关键：`0x20002→0x1400bb390 f4=ffffffff`；`0x20003→0x1400bb720`；`0x20004→0x1400bbab0`；`0x20006→0x1400c7490 f4=7`；`0x20009→0x1400bad70 f4=0xa`；`0x2000b→0x1400be4b0 f4=0x1e`；`0x10013→0x1400bc1a0`（entry 70 @0x66018）；`0x1001c→0x1400c0840`（entry 72 @0x66068）；`0x20001/0x2000c/0x2000d` fn=0 f4=ffffffff；`0x2000a` fn=0 f4=0x1e；`0x2000f` fn=0 f4=5；`0x20005` 无条目。
  - descriptor 引用：`0x14007327c/0x140073280`（`adrp x19,0x140065000; add x1,x19,#0x500`）→ 调 `0x1400b4240(handle, desc, 0x140066590)`；`0x1400733c0`（同 add #0x500）；`0x1400ac134/0x1400ac138`（add x1,x8,#0x500）→ 调 `0x1400ac1d8(handle, desc)`；两函数为 state engine 大函数，handler 返回值 0/7/8/9 语义与 wait-state 推进条件**尚未确认**（0x1400ac1d8 中见到比较 `#9`、`#8`）。
  - `0x14000f0e0`（写 `[ctx+0x32c]`，无直接 xref，疑似 PEP 异步通知回调）：设 `[ctx+0x32c]=[x20+8]`，按值 0/1/2 选 w1=7/8/9 调 `0x140024618(x0=[ctx+0x30], w1, 0)`；尚未 hook/逆向完。`0x140024178` 为状态/事件记录函数（E0A hook 在 0x24300 写 store）；事件分发 `0x1400b4df0`（事件 0x49 分支在 `0x1400c1ab0`）；`0x1400ca050` 在 0xca774 调 `0x1400b4df0(handle,event,data)`。
  - qcpep 侧（`out/qcpep8350-WORKING.sys`，部分反汇编 `/private/tmp/qcpep_8b370.dis`）：GUID `{3404DAAC-...}` 在 .rdata RVA 0x19f1e8；`0x140088e98` GUID resolver；`0x14008af98` 为 PEP power-control 请求处理函数（[req+8]=GUID ptr, [req+0x10]=context ptr，w2），在 0x8b370 调 resolver 后处理并调 `0x140126828`、`0x140127388`；`POWER_CHANGE_P_STATE` 为字符串表 index 1（表 0x14021aca0），out0=1/3、out2 语义及是否做硬件动作仍未完全逆向。
- **结论与疑点**：假 PEP 成功（out0=1）使 REQUEST_P0 返回 0，qcsubsys 保持 prob=0/Running 超 80s（不再 prob=43/Stopped），`\\.\SUBSYS_ADSP` 可打开，相比 AUD35b 实质推进；但 WAIT_BOTH handler 本轮一次都没跑（E0B/E0C=0），只在事件 0x49 时 state=0x20003 并执行 REQUEST_P0 一次；P0 返回 0 后 P1 未执行、无后续事件/状态；ADSP/ADCM/AUCD 仍未枚举，GLINK/QSM 仍 ERR2。推测：wait-state 推进需额外事件/唤醒（如 PEP 异步通知触发 P0_ACTIVE=8 等或 timer/事件），或 handler 返回 0 不代表可继续到下一 wait state，或 0x8f0c0 假应答应模拟 out0=3/out2 或不同 idx(0/1/2) 的响应，也可能 state 0x20003 等待特定事件。AUD37 需增加状态引擎（`0x1400ac1d8`/`0x1400b4240`/`0x14000f0e0`/事件分发/状态 handler 调用与返回）trace，并试验不同假 PEP 应答（或按需主动投递 P0_ACTIVE/P1_ACTIVE 事件）。
- **设备现状**：recovery 在线；`/mnt/win` ro、`/mnt/esp` rw 挂载中；SYSTEM=`fcaf504ab1124f6867768a833f31edda`（post AUD36）、qcsubsys=`d04763b0...`（AUD36）、qcpdsr=`f6e5e363...`、qcadsp8350.mbn=`377cb076...`；无新 WER dump。

## §179 AUD37 真机：假 PEP 生效 → 状态机完整跑通 LOADING 主路径直到 `WAIT_FOR_SMP2P_BOTH`，卡点定位到 SMP2P monitor thread（0x138a0 仅 entry，0x14de8/事件 0x10/0x11 从未产生）（2026-12-17 08:10）

- **目标**：修正 AUD36 的假 PEP 应答（out0=3 / out2=idx / STATUS_SUCCESS），验证状态机能否推进到 P0/P1/P2 及后续；同时追踪 state engine / 事件投递 / SMP2P 入站路径，定位 `WAIT_FOR_SMP2P_BOTH` 卡点。
- **补丁构建**（`/private/tmp/patch_qcsubsys_aud37.py`，基于 `/private/tmp/qcsubsys8350.patched.unsigned.sys` md5 `feb3969458d41232b51048bca9706c81`）：
  - 删除无用的 E01–E08 hooks；保留 EMIT @ CAVE `0x57400`（133 instr，end `0x57614`）+ hooks E09..E1D 从 `0x57614` 连续 4B 对齐（每 stub 25 instr=100B），FAKE @ `0x57e50`（end `0x57e64` ≤ HEX_TABLE `0x57F00`）。
  - `.rwtrace` 仍 RVA `0xF8000` raw `0x2000`，char `0xC8000040`（INITIALIZED_DATA|READ|WRITE|MEM_NOT_PAGED，未用 RWX，规避 HVCI W^X）；SizeOfImage `0xfa000`。
  - **FAKE 修正**：`0x8f1ec blr x8` → `bl 0x57e50`；FAKE = `mov w8,#3; str w8,[x19,#0x338]; str w22,[x19,#0x340]; mov w0,#0; ret`（out0=3, out2=idx, STATUS_SUCCESS）。
  - hooks（slots 20..29）：E14 `0x0B4240` engine1 entry；E15 `0x0B5808` handler ret `mov w19,w0`；E16 `0x0B5694` state change `str w8,[x25]` {newState, event, from, old}；E17 `0x015DE0` SendEv10；E18 `0x024618` EventPost {w1=event,w2=data,w3=handle,x3}；E19 `0x014DE8` Smp2pBitHandler；E1A `0x0138A0` monitor thread entry；E1B `0x00F0E0` PEP async cb；E1C `0x0AC1D8` engine2 entry；E1D `0x0160E0` SendShutdownAck(0x4d) entry。
  - ring A (`0x500`) 记录 E16 `{seq, newState, event, lr}`；ring 9 (`0x900`) 记录 E18 `{seq, event, data, lr}`；E09/E0A 仅 slot last/count。
  - 产物：`out/drv-snd10/subsys/qcsubsys8350_aud37.unsigned.sys` md5 `7095fbe4db925bcc390300977dd9a122` size 1006080；`qcsubsys8350_aud37.sys` md5 `30e43fd57501495776756964131277c0` size 1009616。
- **解码/部署**：`/private/tmp/decode_aud37.py`（NAMES 9..29 正确命名）→ `/private/tmp/aud37_decode.txt`；`roundAUD37/aud37_probe.ps1`（20×4s monitor）、`000-aud37.cmd`；SYSTEM `/private/tmp/SYSTEM.aud37`（由 `/private/tmp/SYSTEM.aud36post` 经 `apply_aud27.py` 生成）md5 `57ef1a7468dcafb1e0a5ac7f8dfefc19`；`deploy_aud37.sh` / `pull_aud37.sh`。
- **部署核对**：device SYSTEM `fcaf504ab1124f6867768a833f31edda`（AUD36 post）→ 覆盖为 `57ef...`；device qcsubsys `d04763...` → `30e43f...` ✓；qcpdsr `f6e5e363...`；qcadsp8350.mbn `377cb076...`。
- **真机时间线**：BOOT_SENT 08:01:33 → RECOVERY_DETECTED t=207s（08:04:59，比 AUD36 的 513s 快）→ 结果 `out/umdtest/roundAUD37/out/`；`/private/tmp/SYSTEM.aud37post` md5 `e6f12186891c886a74386136178f70d4`；`/private/tmp/OdinStage3.aud37.log`；`/private/tmp/QCSS_ADSP.aud37.dmp`（WER `QCss_ADSP-20261217-0803.dmp`，3MB）。
  - probe：Enable OK 3.34s probNow=0（08:02:51）；monitor t=0..16s prob=0；**t=20s（08:03:12）prob=43 且 `SVC:qcsubsys=Stopped`**，`OPEN[SUBSYS=ERR2]`；ADF 一直 prob=0；ENUM[ADSP/ADCM/AUCD=False]；IF[GLINK2 仍存在]；dwm/explorer 存活；probe 正常结束回 recovery、SYSTEM ConfigFlags=1 已恢复（S9 OK）。
- **TRACE 解码实证**（`/private/tmp/aud37_decode.txt`，header seq=79, idxA=70, idx9=9）：
  - slots：E09 count=3 last=(handle,bit=0) lr_rva=0x13530（stop 函数 0x13158 内 WriteOutgoingSmp2pBit(bit=0)）；E0A count=1 (0x49,0x20001)；**E0B/E0C（P0 entry/exit）count=1 ret=7；E10/E11（P1）count=2 ret=8；E12/E13（P2）count=2 ret=9 → 假 PEP 完全生效，P0/P1/P2 均成功**；E0D/E0E/E0F（0x8f0c0）count=5，out0=3/out2=2 等；E14 engine1 (0xb4240) entry count=1，x1 low=0x91a99ea0（table3 RVA 0x69ea0 + KASLR base low 0x91a30000），x2 low=0x91a99840（0x69840）→ **ADSP 使用表3（config3）**；E1C engine2 (0xac1d8) entry count=1 也用 table3；E15 count=67（last ret=0x4b, fn low=0x91af39b0, state=0x10041, handle）；E16 count=70；E18 count=9；**E1A monitor thread 0x138a0 count=1**（x0=0x20c0fff8=handle；lr_rva=0xfb0c13b4 外部/ntoskrnl，实际 LR low32=0x8caf13b4、x2=0x8caf1360、x3=0x8ca073a0，符合 PspSystemThreadStartup 调用线程入口）；**E17/E19/E1B/E1D 无 slot（count=0）** → SendEv10/Smp2pBitHandler/PEP async cb/SendShutdownAck 从未调用；**SMP2P 事件 0x10/0x11 从未投递**。
  - **ring 时间线（E16: newState,event；E18: event,data）**：E18 seq1-4：event 0x4 INTERFACE_OPENED ×3、0x6 POST_POFX_REGISTER（早期）。E16 seq11..：0x10001 EXIT/ev2；0x10032 CHECK_AND_MARK_IMAGE_AS_PRELOADED/ev2；0x40004 COMP_APSS_INITIATED_SSR/ev0x53；0x40005 COMP_HALTING/ev1；0x1001c HALT_SUBSYSTEM/ev1；0x10001/ev0x3f；0x10008 RPE_ERROR/ev2；0x20003 REQUEST_P1/ev0xb；0x1000e SYSMON_BEFORE_SHUTDOWN/ev8；0x40009 COMP_RPE_RESTARTING/ev0xc；0x10009 RPE_RESTARTING/ev1；0x20009 WAIT_FOR_RPE/ev0xb；0x20009/ev0x17（EventPost seq23 ev0x17 CLIENT_RPESTATE_CHANGED）；0x10001/ev0x18；0x10013 STOP_SMP2P_THREAD/ev2；0x10005 UNLOAD_IMAGE/ev0x14；0x20004 REQUEST_P2/ev0x26；0x10011 SYSMON_AFTER_SHUTDOWN/ev9；0x10001/ev0xc；0x10039 CHECK_HIBERNATE_SHUTDOWN/ev2；0x10044 CHECK_SKIP_RELOAD/ev2；**seq37 0x40000 COMP_LOADING/ev0x34（FALSE）**；seq38 0x10002 LOAD_FTD_PATH_MAPPINGS/ev1；seq39 0x20002 REQUEST_P0/ev0x40；seq40 0x1000f SYSMON_BEFORE_POWERUP/ev7；seq41 0x10003 LOAD_IMAGE/ev0xc；seq42 0x10006 RPE_IN_RESET/ev0xa（LOAD_IMAGE_SUCCESS）；seq43 0x10012 START_SMP2P_THREAD/ev0xb；seq44 0x10014 AUTH_IMAGE/ev0xd（SMP2P_THREAD_STARTED）；**seq45 0x20001 WAIT_FOR_SMP2P_BOTH/ev0xf（RELEASED_FROM_RESET）**；seq46 E18 event **0x49 EXTERNAL_STATE_TIMER_EXPIRY** data 0xae4b0820 lr 0x1937c；seq47 0x40006 COMP_HALTING_BEFORE_FATAL_ERROR/ev0x49；seq48 0x1001c HALT_SUBSYSTEM/ev1；seq49 0x2000f WAIT_FOR_SHUTDOWN_ACK_ASYNC/ev0x67；seq50 E18 event 0x49 data 0xab3e7f60 lr 0x1937c；seq51 0x10001 EXIT/ev0x49；seq52 0x40003 COMP_FAILING_BEFORE_FATAL_ERROR/ev2；seq53 0x20003 REQUEST_P1/ev1；seq54 0x10008 RPE_ERROR/ev8；seq55 0x1001e FILLING_IN_ERROR_DETAILS/ev0xb；seq56 0x10001/ev0x37；seq57 0x10027 READ_BUGCHECK_FLAG/ev2；seq58 0x4000a COMP_YELLOW_BANG_PREP/ev0x29；seq59 0x1002d CHECK_SSR_DUMP_STATUS/ev1；seq60 0x10019 STARTING_SSR_DUMP/ev0x2e；seq61 0x1000e SYSMON_BEFORE_SHUTDOWN/ev0x23；seq62 0x40009 COMP_RPE_RESTARTING/ev0xc；seq63 0x10009 RPE_RESTARTING/ev1；seq64 0x20009 WAIT_FOR_RPE/ev0xb；seq65 E18 event 0x17 CLIENT_RPESTATE_CHANGED；seq66 0x20009/ev0x17；seq67 0x10001/ev0x18；seq68 0x10013 STOP_SMP2P_THREAD/ev2；seq69 0x10042 FINALIZING_SSR_DUMP/ev0xe；seq70 0x10005 UNLOAD_IMAGE/ev0x24；seq71 0x20004 REQUEST_P2/ev0x27；seq72 0x10011 SYSMON_AFTER_SHUTDOWN/ev9；seq73 0x10001/ev0xc；seq74 0x10045 CHECK_SKIP_YELLOW_BANG/ev2；seq75 0x10028 TRIGGER_YELLOW_BANG/ev0x34（FALSE）；seq76 0x1003a CHECK_HIBERNATE_SHUTDOWN_AFTER_YELLOWBANG/ev2；seq77 0x10041 SET_POWER_DOWN_FLAG/ev2；seq78 E18 event 0x4f SHUTDOWN_REQ data 0；**seq79 0x10040 PWR_DWN_NO_ACTION/ev0x4b（FLAG_SET）**。
  - ring A 最早 6 个 E16 转换（global seq 5–10，约对应 event 4/6 后 STATES/COMP_OPERATING/初始 LOADING 前置状态）因 ring 64 项被覆盖不可见。
  - **结论**：状态机完整走完 LOADING 主路径并到达 `WAIT_FOR_SMP2P_BOTH`(0x20001) 等事件 0x10/0x11；因 SMP2P err_hdl_rdy(0x10)/pwr_clk_rdy(0x11) 事件一直没来，外部 timer 到期（event 0x49）→ 失败/SSR/HALT/YELLOWBANG 收尾 → STOP_SMP2P_THREAD → PWR_DWN_NO_ACTION；驱动 start 失败 prob=43、服务 Stopped。WER dump 字符串 `[HLOS] Emitted DEVICE_EVENT_EXTERNAL_STATE_TIMER_EXPIRY from DEVICE_STATE_WAIT_FOR_SMP2P_BOTH` 确认该 dump 由失败路径触发（非 bugcheck）。
- **静态分析新发现（供 AUD38）**：
  - **名称表已从二进制重新提取确认**（RVA 0x5ae50 起 `{u64 eventId; ptr name}`）：事件 0x17=CLIENT_RPESTATE_CHANGED、0x18=RPE_CLIENTS_RESTARTED、0x33=TRUE、0x34=FALSE、0x37=DONE_READING_SFR、0x49=EXTERNAL_STATE_TIMER_EXPIRY、0x4b=FLAG_SET、0x4d=SMP2P_SHUTDOWN_ACK、0x4f=SHUTDOWN_REQ；状态 0x10019=STARTING_SSR_DUMP、0x10042=FINALIZING_SSR_DUMP、0x1003a=CHECK_HIBERNATE_SHUTDOWN_AFTER_YELLOWBANG、0x10040=PWR_DWN_NO_ACTION、0x10041=SET_POWER_DOWN_FLAG、0x10044=CHECK_SKIP_RELOAD、0x10045=CHECK_SKIP_YELLOW_BANG、0x1001e=FILLING_IN_ERROR_DETAILS、0x10027=READ_BUGCHECK_FLAG、0x10028=TRIGGER_YELLOW_BANG、0x1002d=CHECK_SSR_DUMP_STATUS。
    - **对 §178 的更正**：§178 中 `0x49=RESET_CHILDREN_SKIPPED`、`0x4a=EXTERNAL_STATE_TIMER_EXPIRY`、`0x20001=WAIT_STATES_START`、`0x20002=WAIT_FOR_SMP2P_BOTH`、`0x20003=REQUEST_P0`、`0x20004=REQUEST_P1`、`0x20005=REQUEST_P2`、`0x10013=START_SMP2P_THREAD`、`0x1001c=NONRECOVERABLE_ERROR`、`0x11=SMP2P_ERR_HDL_RDY`、`0x12=SMP2P_PWR_CLK_RDY`、事件 `0x7=P0_ACTIVE/0x8=P1_ACTIVE/0x9=P2_ACTIVE` 等命名均有偏移错误：实际 P0/P1/P2 请求状态为 `0x20002/0x20003/0x20004`，Px_ACTIVE 事件为 0x7/0x8/0x9（分别由 handler 返回值 7/8/9 投递），事件 0x10=SMP2P_ERR_HDL_RDY、0x11=SMP2P_PWR_CLK_RDY，0x49=EXTERNAL_STATE_TIMER_EXPIRY；`WAIT_FOR_SMP2P_BOTH` 实为状态 `0x20001`（E0B/E0C hooks 0xbb390 也正对应它）。旧 §178 保留，以本节为准。
  - **SMP2P monitor thread 机制**：START_SMP2P_THREAD state 0x10012 handler `0x1400bbe40` 调 `0x140012be8`（StartSmp2pThread）：ctx+0x3e0 KeInitializeEvent，`PsCreateSystemThread`（IAT 0x58310）start routine = **0x1400138a0**，StartContext = handle；成功后 KeSetEvent(ctx+0x3e0)（IAT 0x58318），保存线程对象指针；返回 event 0xd。STOP_SMP2P_THREAD state 0x10013 handler `0x1400bc1a0` 调 `0x140013158`（StopSmp2pThread）：set ctx+0x3e0 唤醒 monitor → KeWaitForSingleObject 等退出 → clear/解引用 → `bl 0x15780(handle, w1=0)` 写 outgoing bit 0（E09 lr=0x13530），返回 event 0xe。另一 caller 0x9f620（cleanup）在 0x9fb34 调 0x13158。
  - **Monitor thread `0x1400138a0` 结构**：ctx 经 handle 查得存 [sp+0x10]；检查 ctx+0xd39（SMP2P 使能）；wait 对象数组 `[sp+0x28]=ctx+0x3e0`（object[0]），`[sp+0x30]=0`（object[1] 待填）；调 `0x140011ad8(handle, GUID @ 0x5ad18 {f9d15453-8335-434c-aa72-fcd925f135f3}, &sp+0x10, &sp+0x18)`（疑似 DMF/GLINK 设备接口解析），失败走日志退出；用 **ctx+0x368 函数指针** 以 (x0=&ctx+0x3c8, x1=[ctx+0x3b8], x2="master-kernel") 解析 master 项，再 (x0=&ctx+0x3d0, x1=[ctx+0x3b8], x2="slave-kernel") 解析 ctx+0x3d0（字符串 RVA 0x52378 "master-kernel"、0x52388 "sleepstate"、0x52398 "slave-kernel"；0x52f78 另一处 "master-kernel" ref）；w19==-3（STATUS_OBJECT_NAME_NOT_FOUND）记日志退出（0x13c44..）；成功进 0x142a8 分支。随后多个分支从 ctx+0x3c8/0x3d0/0x3c0 取对象经 **ctx+0x3a0 函数指针**调用（`[ctx+0x3a0]([ctx+0x3c8])` 等）得到 **wait object[1]** 存 [sp+0x30]；每轮调 `0x1400122e8` 日志/状态封装，再 **KeWaitForMultipleObjects**（IAT 0x581c8，Count=2，Object=&sp+0x28，WaitAny=1，Timeout=0 无限），4 处 wait 站点：0x13d7c、0x14074、0x1451c、0x14944；wait 之后在 0x14630 / 0x14a50 调 `0x140014de8(handle, w1=bitmask, ...)`，以及 KeWaitForSingleObject@0x14c74、PsTerminateSystemThread@0x14da4。
  - **0x140014de8（SMP2P 入站 bit handler）**：`tbz w21,#1`（bit1=0x2）→ 0x15638 调 `0x140015de0(handle)` 发事件 **0x10**（0x15de0 在 0x15ed8 设 w1=0x10 → bl 0x24618）；`tbz w21,#2`（bit2=0x4）→ 0x156b8 调 `0x140015f60(handle)` 发事件 **0x11**（0x15f60 在 0x16058 设 w1=0x11 → bl 0x24618）；`tbz w21,#3`（bit3=0x8）且 [ctx+0xd54]!=0 → 0x15480 调 0x160e0 发 **0x4d**（0x160e0 不是发 0x11，§178/E1D 挂错，AUD38 应挂 0x15f60）；0x14de8 还直接 bl 0x1640/0x16f8/0x17c0/0x11ad8/0x122e8/0x12af0/0x16488 等。
  - **Smp2pRead 两实现**：旧 `0x1400053f0`（查 ctx+0xd39 → 0x11ad8(GUID@0x59370) → 查 ctx+0x388/0x3c0 → 0x15780(handle,1) 写 outgoing bit1 → 30ms 轮询 `[ctx+0x388]([ctx+0x3c0], &out)`，bit0 或 bit3 置位返回 1，超时返回 0）；新 `0x140020404`（GUID@0x5ad88，同样 0x15780(handle,1) at 0x20548）；AUD37 仍未调用。
  - 驱动用 **DMF (Driver Module Framework)**：字符串 `X:\qcdksrc\...\Dmf_*.c`；`0x140011ad8` 疑似 DMF/设备接口解析 helper（内部调 0x2b848/0x2b768/0x10ce8/0x95fd8）；ctx+0x368/0x388/0x3a0/0x3a8/0x3c0/0x3c8/0x3d0/0x3e0 为 DMF/SMP2P 回调/对象字段；0x13704、0xb79d4 等处清零 [ctx+0x3c0/0x3c8/0x3d0]。
  - 字符串：RVA 0x52140 "Subsystem not using SMP2P. Invalid request!"、0x52170 "GetDMFModuleWithRefIfVersionMatches failed with 0x%x"、0x521a8 "Invalid Smp2pRead/Smp2pApi context"、0x521d0 "WriteOutgoingSmp2pBit with 0x%x"、0x521f8 "Invalid Smp2pRead/Smp2p context"、0x52220 "Smp2pRead failed with 0x%x"、0x52250 readret、0x52618 "[HLOS] Failure in the SMP2P monitor thread"、0x52978 "WriteOutgoingSmp2pBit with 0x%x "、0x529a0 New readret。
  - IAT 映射 `/private/tmp/iat_map.json`（155 项）：KeWaitForMultipleObjects=0x581c8、PsTerminateSystemThread=0x58200、KeDelayExecutionThread=0x58220、KeBugCheckEx=0x58240、KeClearEvent=0x58308、PsCreateSystemThread=0x58310、KeSetEvent=0x58318、KeWaitForSingleObject=0x58340、KeInitializeEvent=0x58348、KeGetCurrentThread=0x58398 等。
  - **疑点**：monitor thread 仅 entry 1 次，0x14de8 从未进入 → 线程要么卡在某个无限 KeWaitForMultipleObjects（object[1] 事件从未被 signal）、要么在解析 "master-kernel"/"slave-kernel" 或 0x11ad8(GUID f9d15453) 失败后提前退出；同时待确认 LOAD_IMAGE/AUTH_IMAGE handler（0x1400c03a0 / 0x1400bfed0）是否真正驱动了 PIL 加载 qcadsp8350.mbn 与释放 ADSP reset，还是仅是返回事件。
- **设备现状**：recovery 在线 `ODIN_SERIAL_PLACEHOLDER`；`/mnt/win`、`/mnt/esp` 已由 pull_aud37.sh 挂载（下轮先 umount 重挂）；device qcsubsys=`30e43fd57501495776756964131277c0`（AUD37）、SYSTEM=`e6f12186891c886a74386136178f70d4`（AUD37 post，ConfigFlags=1 已恢复）；qcpdsr=`f6e5e363...`；qcadsp8350.mbn=`377cb076...`；无 Minidump/MEMORY.DMP。

## §180 AUD38 真机：SMP2P master/sleepstate 解析返回 -3，monitor 阻塞 wait1 直到 stop；WER dump 证实 ADSP 固件已载入 RAM 但几乎未执行（2026-12-17 08:22）

- **目的**：AUD38 追踪 SMP2P monitor thread `0x138a0` 的解析/等待/退出路径（E01–E06、E08/E0A–E0C/E0E/E1B/E1C 等），确认 master-kernel/sleepstate 解析与 wait 行为。
- **构建/部署**：`/private/tmp/patch_qcsubsys_aud38.py` → `out/drv-snd10/subsys/qcsubsys8350_aud38.sys` md5 `c6070662...`（已部署真机）；round `out/umdtest/roundAUD38/`（`aud38_probe.ps1`、`000-aud38.cmd`）；SYSTEM `/private/tmp/SYSTEM.aud38` → post `/private/tmp/SYSTEM.aud38post`（ConfigFlags=1 已恢复）；部署/拉取脚本 `/private/tmp/deploy_aud38.sh` `/private/tmp/pull_aud38.sh`；解码 `/private/tmp/decode_aud38.py` → `/private/tmp/aud38_decode.txt`（115 行）。
- **真机时间线**：BOOT_SENT 08:12:50 → `RECOVERY_DETECTED t=213s 08:16:22`；结果 `out/umdtest/roundAUD38/out/`（trace.txt、step_enable.txt、step_monitor.txt、status.txt 等）；WER dump `/private/tmp/QCSS_ADSP.aud38.dmp`（3,145,728B）；Stage3 log `/private/tmp/OdinStage3.aud38.log`。
- **Probe**：Enable qcsubsys OK 3.32s prob=0；monitor t=0..16s prob=0 Running，**t=20s prob=43 qcsubsys=Stopped**（与 AUD37 相同，非新退化）；ADF prob=0；ENUM[ADSP/ADCM/AUCD=False]；OPEN[SUBSYS=OK(0..16s) GLINK=ERR2 QSM=ERR2 PIL=OK]；IF[GLINK2=1, PIL=1, RP=1]；SVC qcpdsr/QCIPC_ROUTER/qcPILC/qcadsprpc/QCRPEN/qcGLINK=Running；qcadcm/qcaucd/qcaudminiport_Base=ABS。WER dump 字符串 `[HLOS] Emitted DEVICE_EVENT_EXTERNAL_STATE_TIMER_EXPIRY from DEVICE_STATE_WAIT_FOR_SMP2P_BOTH`。
- **TRACE 解码（header seq=79 idxA=70 idx9=9）**：
  - **E01** `0x13B30` monitor post-GUID status count=1 last `w0=00000000`（`GetDMFModuleWithRefIfVersionMatches` GUID f9d15453 成功），`handle=16512ff8 ctx=e9aed330 [x26+8]=15db46c8`。
  - **E02** `0x13BEC` master-kernel resolve count=1 last `w0=fffffffd (-3), ctx=e9aed330, [ctx+3c8]=e5846728, [ctx+368]=43cad140`。
  - **E03** `0x13C28` sleepstate resolve count=1 last `w0=fffffffd (-3), ctx=e9aed330, [ctx+3d0]=e5843248, [ctx+3c8]=e5846728`。
  - **E04** `0x13D40` wait1 getter pre count=1 `x19 fn=43cadf70, x22 obj=e5846728, [ctx+3a0]=43cadf70, [ctx+3c8]=e5846728`。
  - **E05** `0x13D48` getter ret `x0=e5846750`（= obj+0x28，KEVENT）。
  - **E06** `0x13D84` KeWaitForMultipleObjects#1 返回 `w0=00000000`（object[0]=e9aed710 stop event 被 signal；object[1]=e5846750；`[x26+4]=fffffffd`）。即 monitor 卡在 wait1 直到 stop。
  - **E08/E0A/E0B/E0C/E0E/E1B/E1C 未出现（count=0）**：从未进入 slave-kernel/后续 wait；`0x14de8` 未调用；事件 0x10/0x11 未产生。
  - E09 WriteOutgoing count=3 last `(handle=16512ff8, bit=0)` lr_rva=0x13530（StopSmp2pThread）；E15 handler ret count=67 last `(w0=0x4b, ...)`、E16 count=70、E18 count=9、E1E SendEv11 0、E19 0、E1A monitor entry count=1、**E1D thread exit count=1 last `(w19=00000000, status=0, ctx=e9aed330, handle=16512ff8)` lr_rva=0x14b48**（stop event 触发 clean exit）。
  - ring 时间线与 AUD37 完全一致：seq37 0x40000 COMP_LOADING→seq45 0x20001 WAIT_FOR_SMP2P_BOTH(ev0xf)；seq46 E18 event 0x49 EXTERNAL_STATE_TIMER_EXPIRY → SSR/HALT/YELLOWBANG→seq79 0x10040 PWR_DWN_NO_ACTION。
- **本轮静态/离线新发现**：
  - **qcglink 函数定位**（runtime base 0x43ca0000，RVA 换算已确认）：`ctx+0x368`=RVA **0xd140**（smp2p client open/resolve，参数 `x0=&out, w1=host_id([ctx+0x3b8]), x2=name`）：分配 0x40B client obj（+0x28 KEVENT，+0x8 id，+0xc 1，+0x10 name[16]，+0x20 lookup status），`*x0=obj` **即使返回 -3 也写入非空对象**；仅当 host global state==2 且找到条目才返回 0。返回 -3=host/SMP2P 未就绪（entry 不存在/未解析）。`ctx+0x3a0`=qcglink RVA **0xdf70**（getter `return x0+0x28`）。`ctx+0x3c8/0x3d0` 为 master-kernel/sleepstate client obj（e5846728/e5843248），`ctx+0x3c0` slave-kernel 仍 0。
  - **monitor 0x138a0 完整逻辑核对**：`[x26+0x10]=ctx`；`0x13aa4 ldrb [ctx+0xd39]` SMP2P enabled；`0x13b0c..0x13b2c` 调 `0x11ad8(handle, GUID @0x5ad18=f9d15453..., &sp+0x10, &sp+0x8)`；成功后 `ctx+0x3c8` 非 0 跳过，否则调 `[ctx+0x368](&ctx+3c8,[ctx+3b8],"master-kernel")`，同理 `ctx+0x3d0` "sleepstate"；w19=-3 → `0x13c44` 取 obj、调 `[ctx+0x3a0](obj)` 得 event 存 `[x26+0x30]`，`KeWaitForMultipleObjects(2,{ctx+0x3e0 stop, event},WaitAny=1,Timeout=NULL)`；w19=0→0x13e80→0x14b34 clean exit；=1→0x1430c 重新解析 slave-kernel；其他→0x14248 报错 + `[ctx+0x2b4]=3` + EventPost(handle,ev0x1b,3) 后 exit。
  - **qcglink8350 INF 参数**（`win25-work/qc8350-drivers/BASE_MINIMAL/SOC/Buses/qcglink8350.inf`）：Services\qcGLINK\Parameters（SYSTEM.aud38post 已核对完整存在）：`Version=1, HWMutexReg_PA=0x01F40000, HWMutexReg_Size=0x20000, TZ_WONCE_PA=0x01FD4000, TZ_WONCE_Size=8, RPM_MSG_RAM_PA=0x00778000, RPM_MSG_RAM_Size=0x7000, IPC_REGISTER_PA=0x017C000C, IPC_REGISTER_Size=4`。`SMP2P_interrupts\NumSmp2pInterrupts=3`：`\0` Host=2(ADSP, lpass_irq_in_apcs[2], SMEM_Q6), Processor=3, irq=2, Reserved=0；`\1` Host=3(SSC), Processor=4；`\2` Host=5(CDSP/NSP0), Processor=6。
  - **qcglink 反汇编**（`/private/tmp/qcglink.dis`，vaddr 0x140000000 基）：`0x14000d140` smp2p client open、`0x14000df70` event getter、`0x14000dfb8` name copy；`0x1400120f8/1217c` SMEM init（x20=0x140038120 SMEM 状态结构，x19=0x140037998，调 `0x140014048` 取 SMEM 描述后 MmMapIoSpaceEx；`str x0,[0x140038100]` @0x1400127a8、`str x0,[0x1400380f8]` @0x1400128dc；SMEM magic `0x53494949` @0x140012c14/0x140014178）；IAT：MmMapIoSpaceEx=0x1400200a8、KeBugCheckEx=0x140020120、MmUnmapIoSpace=0x140020138、PsTerminateSystemThread=0x140020100、KeSetEvent=0x140020110、strncmp=0x140020118；**host 状态数组基址 `0x1400386c0`，stride 0x40，状态字 +0x14**（host struct +0x38 锁指针）；另有 stride 0x18 表（id*0x18，entry name 在 +0x10，strncmp 匹配）0x140038c40/0x140038dc0/0x140038540/0x140038ac0；SMEM ISR 字符串 xref 0x14000c418/0x14000c484；smp2p query/parse 字符串 xref 0x140014d88..（`smp2p_parse_interrupt_descriptor` 0x1400152e8）。
  - **qcsubsys LOAD_IMAGE/AUTH_IMAGE 确实调 PIL**：`0x1400c03a0`(LOAD_IMAGE) @0x1400c0698 调 `0x14008c818(handle,&struct@x26+0x40,0)`（返回>=0 成功 ev0xa，否则 ev0x1d）；`0x1400bfed0`(AUTH_IMAGE) @0x1400c01f0 调 `0x14008cd80(handle)`（返回>=0 成功，否则 ev0x1e）。两 helper 内引用 GUID `e2eb84c1-4068-4994-a48f-f3ac0d38dc29`（PIL，RVA 0x593d0），经 `0x140010ce8(handle,&GUID,&out)` 打开 PIL 模块再调模块函数（+0x9c8/+0x610）。设备 qcpil.sys=原版 `570dafa66306b42aacc76f73ea9d90e8`（out/qcpil.sys，442592B）。
  - **WER dump 与 ADSP 固件对比**：dump 头 PAGEDU64，0x40000 起 "DumpBlob/SSR DUMP/OPTIONAL/ADSP"；物理映射 `phys=dump_offset+0x872bfce4`（dump 0x4031c → phys 0x87300000）。对比 `out/odin-fw/qcadsp8350.mbn`（ELF32 Hexagon，md5 `377cb07618ad8ccd379f93d2fba2a81a`，21MB）：seg2 paddr 0x87300000 仅 1B 差异；seg3 paddr 0x87302000 filesz 0x24b208 仅 99B 差异（.data 尾部指针/计数被写）；seg4/6 0 差异；seg7 被 dump 截断（dump 仅覆盖 ~3MB 至 phys 0x875bfce4）。**结论：固件已被 PIL 加载进 RAM，但几乎未执行（未置位 ERR_HDL_RDY/PWR_CLK_RDY SMP2P）**（与 AUD33 结论一致）。
  - **DSDT 来源**：`/private/tmp/DSDT_release_d.dsl.dsl` OEM ID "QCOMM "/"SDM8350 "，Compiler "MSFT"（Surface Duo 2 类 Win DSDT）；含 PEP0(QCOM1A17)、PILC(QCOM1AE0)、RPEN(QCOM1AE1)、ADSP(QCOM1A1B, _DEP PEP0/PILC/GLNK/IPC0/RPEN/SSDD/ARPC/TFTP/PDSR, _CRS IRQ, 子设备 SLM1/ADCM/AUCD/QCRT)、IPC0(QCOM1A0D)、GLNK(QCOM1A84, _DEP IPCC/RPEN, 无 _CRS)、IPCC(QCOM1AC2)、PDSR(QCOM1ADF)、QSM 等。
  - **历史 PEP 结论**：原版 qcpep8350.sys（2.8MB，自带 PEP framework/RPMh，字符串 ExecuteVddArcVotes/RpmhCommit/POWER_CHANGE_P_STATE，GUID resolver 0x140088e98、处理函数 0x14008af98/0x14008b370）绑定 PEP0 后启动/运行卡死（§025/§129–131），已放弃改用 odinpep stub（\Device\QCOM_PEPDriver + GPU CX）。
- **结论/推断（未实证）**：master-kernel/sleepstate 的 SMP2P entry 在 qcglink host2 未就绪（open 返回 -3，out obj 非空）；monitor 卡在 wait1（object[1] 的 KEVENT 无人 signal）直到 qcsubsys stop（t=20s timer expiry）clean exit。ADSP 固件虽已由 PIL 载入 RAM 但几乎未执行、未创建 SMP2P entries。**当前推断**：ADSP 未被真正上电/释放复位（odinpep stub 只骗过 PoFx 状态机，未做真实 RPMh/ARC 上电投票），并可能叠加 qcglink host2 SMP2P/interrupt 初始化问题；尚未实证。
- **AUD39 计划**：基于 `patch_qcsubsys_aud38.py` 保留核心 trace hooks（E09/E15/E16/E17/E18/E19/E1E/E1A 等），去掉已证实的 E01–E0E/E1B–E1D 腾 cave；新增诊断 hook（monitor ctx 取得后/0x13b0c 附近）计算 `qbase=*(u64*)(ctx+0x368)-0xd140`（AUD38 实值 0x43cad140→base 0x43ca0000），校验内核 VA 后读取 `ctx+0x3b8`(host id)、`[qbase+0x38100]`(SMEM VA)、`[qbase+0x380f8]`、host 状态 `[qbase+0x386c0+id*0x40+0x14]`(id 0..7)；若 SMEM VA 合法则扫描 2MB SMEM 搜 ASCII `"master-kernel"`/`"slave-kernel"`/`"sleepstate"`/`"smp2p"`，记录命中/偏移到 trace/registry：无串→ADSP 确实未跑（转 PEP/RPMh 上电方案）；有串且 bits≠0→问题在 qcglink 查找/通知路径（再修 qcglink 或轮询）。
- **设备现状**：recovery 在线 `ODIN_SERIAL_PLACEHOLDER`；/mnt/esp、/mnt/win 已挂（pull 用 ro）；SYSTEM=`/private/tmp/SYSTEM.aud38post`（ConfigFlags=1 已恢复）；device qcsubsys=`c6070662...`(AUD38)、qcpdsr=`f6e5e363...`、qcadsp8350.mbn=`377cb076...`、qcpil=`570dafa6...`、qcglink=`9eb00b9e...`。

## §181 AUD39 真机：诊断 SCAN 触发系统崩溃/快速回 recovery（推断=设备内存未对齐 8B 读对齐异常）；改 4B 对齐读构建 AUD40（2026-12-17 08:30）

- **构建**：`/private/tmp/patch_qcsubsys_aud39.py`（基于 aud38 框架；保留 E09/E15/E16/E17/E18/E19/E1A/E1E 8 hooks，删除 monitor 细节 hooks 腾 cave；新增 SCAN cave 0x57934 + STUB_E 0x57c40(0x13bec) + STUB_L 0x57cd8(0x13d84) + FAKE 0x57d70；`.rwtrace` 0x1800 放模式常量 `master-k`/`slave-ke`/`sleepsta`）→ `out/drv-snd10/subsys/qcsubsys8350_aud39.sys` 1,009,616B md5 `b527c7dac933303ab8187ea13016fbfa`；SYSTEM `/private/tmp/SYSTEM.aud39`（由 aud38post 经 apply_aud27）md5 `1900bc8b0516f3c2150afdf0150e6740`。
- **真机时间线**：部署核对 SYSTEM `1900bc8b...`、qcsubsys `b527c7da...` OK；BOOT_SENT 08:27:13 → `RECOVERY_DETECTED t=99s 08:28:50`（异常快速，明显早于正常 ~190-210s）。Stage3 log：boot 08:16:36(device clock) `RUN 000-aud39.cmd @ 8:16:38.61`；probe trace（`out/umdtest/roundAUD39/out/`）S0 08:16:48→S5 Enable OK 3.17s probNow=0（08:16:53.579）→ monitor t=0（08:16:53.795，prob=0 ENUM=False OPEN[SUBSYS=OK GLINK=ERR2 QSM=ERR2 PIL=OK]）→ ADF 0（08:16:53.803）后日志戛然而止（无 t=4s 及以后行、无 step_monitor/step_events/step_logfiles、无 S9 ConfigFlags 恢复）。
- **Post 状态**：SYSTEM post `/private/tmp/SYSTEM.aud39post` md5 `5de7ed2ccbc9d5fbd67599743c4ec6a3`；`out/umdtest/roundAUD39/out/trace.txt`（2062B）停在 ADF 0；无新 Minidump/MEMORY.DMP、无新 WER QCSS_ADSP dump（LiveKernelReports/QCSS_ADSP 空、ReportQueue 空）→ 系统疑似 bugcheck/硬复位。FVALS afterEnable 显示 FE15/FE16/FE18 已有更新（f=2,759b4a20 等），证实新 hook 确实执行；SYSTEM 里 TRACE 值仍为上次 AUD38 的 79-seq 旧内容（因 SCAN 后未再发生 IRQL0+changed 的 EMIT flush）。
- **根因推断（未直接验证）**：SCAN 通过 qbase/smem_va 校验后进入逐字节扫描循环 `ldr x13,[x27]`（x27 每次 +1），对 MmMapIoSpaceEx 映射的设备内存（非缓存/Device 属性）做**未对齐 8 字节读** → ARM64 对齐异常/内核数据中止 → bugcheck/复位。时间点与“SCAN 校验通过并开始扫描后立即挂”一致（若 smem_va 校验失败会跳过扫描，系统应能存活到 monitor 循环）。反推：qbase 校验与 SMEM VA 有效性检查很可能通过（需 AUD40 确认）。
- **修复（AUD40）**：`/private/tmp/patch_qcsubsys_aud40.py` 将扫描循环改为 **4 字节对齐读**：`ldr w13,[x27]; ldr w14,[x27,#4]; lsl x14,x14,#32; orr x13,x13,x14`，x27 步进 4，结束条件 `cmp x27,x28; b.ls loop`（x28=va+size-8）；其余诊断槽不变（D01..D11：ctx/hostid/fn368/qbase/flags、smem_va/size/ver、host_states[0..7]、phys/table/state、host2 extra、scan meta、三串命中计数+偏移；phase1 在 0x13bec、phase2 在 0x13d84，extra 分别记录 master resolve status 与 wait1 返回状态）。产物 `out/drv-snd10/subsys/qcsubsys8350_aud40.sys` 1,009,616B md5 `9d9ec3c37cda03f67397ef09a151bff4`（unsigned f3e8e3dc...，SCAN 0x57934/198 instr/0x318，STUB_E 0x57c4c、STUB_L 0x57ce4、FAKE 0x57d80，end 0x57d94<0x57f00）；objdump 校验 4B 对齐 ldr/lsl/orr/b.ls 正确、两 hook 点 `b 0x57c4c`/`b 0x57ce4`、0x8f1ec `bl 0x57d80`。
- **设备现状**：recovery 在线 `ODIN_SERIAL_PLACEHOLDER`，pull 已 mount /mnt/esp、/mnt/win(ro)；SYSTEM=`5de7ed2ccbc9d5fbd67599743c4ec6a3`（aud39post，ConfigFlags 未恢复，下一轮 apply_aud27 重置）；device qcsubsys=`b527c7da...`(aud39)。

## §182 AUD39 minidump 实证根因（对齐异常）+ AUD40 真机（4B 对齐扫描仍快速死，无 dump）+ AUD41 方案（去 x18 + 主动 FLUSH + live 采样）（2026-12-17 08:36）

- **AUD39 minidump 实证（已 pull `/private/tmp/minidump_aud.dmp`，1,009,183B，`121726-39937-01.dmp`）**：
  - `tools/dumpcode.py` → bugcheck `0x1E KMODE_EXCEPTION_NOT_HANDLED`，param1 `0xFFFFFFFF80000002` = **STATUS_DATATYPE_MISALIGNMENT**，param2 `0xFFFFF80375947BA8`（异常指令地址）；dump 0xdcec 附近含异常指令字节 `6d0340f9` = `ldr x13,[x27]`（AUD39 SCAN RVA `0x57ba8` 的 8 字节 load）与 status `0x80000002`。
  - 换算 qcsubsys 加载基址 = `0xFFFFF80375947BA8 - 0x57ba8 = 0xFFFFF803758F0000`（64KB 对齐）：AUD39 SCAN 已通过 qbase 校验（`*(ctx+0x368)-0xd140`）、进入 SMEM 扫描循环，且在第一次 `x27=smem_va` 对齐读成功、`x27+1` 时未对齐 8B 读 MmMapIoSpaceEx 设备内存触发对齐异常（SCTLR.A/严格对齐）→ bugcheck。反推 SMEM VA 校验通过、SMEM 首 8 字节可读（AUD39 在 loop 前 D08 已读 `[smem_va]`/`[smem_va+4]` 成功）。
  - 崩溃造成 NTFS 脏卷（recovery 下 mount ro；严禁 ntfsfix/force），后续部署改 ESP-only。
- **AUD40 构建/部署**：`/private/tmp/patch_qcsubsys_aud40.py`（AUD39 基础上 SCAN 循环改 4B 对齐 `ldr w13,[x27]; ldr w14,[x27,#4]; lsl x14,x14,#32; orr x13,x13,x14`，步进 4、`cmp x27,x28; b.ls loop`，x28=va+size-8）→ `out/drv-snd10/subsys/qcsubsys8350_aud40.sys` 1,009,616B md5 `9d9ec3c37cda03f67397ef09a151bff4`；objdump/capstone 复核 SCAN 0x57934（198 instr）、STUB_E 0x57c4c、STUB_L 0x57ce4、FAKE 0x57d80、两 hook 点 `b 0x57c4c`/`b 0x57ce4`、0x8f1ec `bl 0x57d80` 均正确，循环确为 4B 对齐读。
  - **ESP-only 部署（绕脏 NTFS）**：`/mnt/esp/AUD40/{qcsubsys8350.sys,aud40_probe.ps1}` + `/mnt/esp/OdinQueue/000-aud40.cmd`（md5 `3b9496a2989ad82ac4250cd8e1d3771c`）；Windows 内 `copy /y S:\AUD40\qcsubsys8350.sys C:\Windows\System32\drivers\qcsubsys8350.sys` 成功（status.txt“已复制 1 个文件”；device 驱动 md5=`9d9ec3c33...` 生效）；SYSTEM hive 保持 aud39post `d28c94b1...`，其中 ConfigFlags=1/EarlyAttempts=0/RebootAtSec=0（无需 apply_aud27）。
- **AUD40 真机时间线**：BOOT_SENT 08:30:30 → `RECOVERY_DETECTED t=111s 08:32:20`。
  - Stage3 log `/private/tmp/OdinStage3.aud40.log`：boot 8:16:52.62（未同步时钟）→ RUN 000-aud40.cmd @ 8:16:52.94。
  - probe trace `out/umdtest/roundAUD40/out/trace.txt`：S0 08:31:51.519（时钟已同步）→ S2 OK → baseline prob=22 → S4 Enable 08:31:54.151 → **S5 Enable OK elapsed=4.21s prob=0**（08:31:58.400）→ step_enable 写入成功（其 `FVALS afterEnable` 显示 FE15(2,1eac4a20)/FE16(00010033,2)/FE18(6,0) 等已更新，说明 AUD40 新 hook 与状态机确实运行）→ monitor t=0 08:31:58.638（prob=0 ENUM=False OPEN[SUBSYS=OK GLINK=ERR2 QSM=ERR2 PIL=OK] IF[GLINK2/PIL/RP=1] svc qcsubsys/qcpdsr/QCIPC_ROUTER/qcPILC/qcadsprpc/QCRPEN/qcGLINK 全 Running）→ ADF 0 08:31:58.653 **后日志再次中断**（无 t=4s 及以后、无 step_monitor/events/logfiles、无 S9 ConfigFlags 恢复、status.txt 无 enable rc/done）。
- **AUD40 Post 状态**：SYSTEM post `/private/tmp/SYSTEM.aud40post` md5 `d28c94b14ec65eb42a66bb35f5d91628`（磁盘内容未变，TRACE/F 仍为上次干净关机的 AUD38 持久化值——本轮注册表更改未 flush 即复位）；Windows `Minidump` 目录仅旧 `121726-28750-01.dmp` 与 AUD39 的 `121726-39937-01.dmp`（无新 dump）、无 `MEMORY.DMP`、LiveKernelReports/WER 空 → **AUD40 未产生任何新崩溃转储**；device qcsubsys=`9d9ec3c3...`（AUD40 已覆盖生效）。
- **AUD40 仍快速死的原因分析（待验证）**：
  1. **首要新假设：SCAN 使用了 `x18`**。Windows ARM64 将 x18 保留为平台寄存器（内核侧通常指向 KPCR/KTHREAD 等），任何内核代码不得改写；AUD40 SCAN 在循环前 `add x18, x22, 0x180` 并用 x16/x17/x18 保存槽指针、长扫描（最多 2MB）期间未恢复 x18。若期间发生定时器中断/DPC，异常入口/处理程序使用错误 x18 → 内核崩坏/硬复位且可能写不出 minidump（与“无新 dump”吻合）。AUD39 因第二轮立即对齐异常（微秒级）未经历中断，故有 dump。AUD38 的 hooks 未碰 x18，稳定。
  2. 其他可能：原 clamp 在 size=0/<0x1000/>0x200000 时强制扫 2MB，若实际映射小于 2MB 会跨出映射；或大小字段/结构偏移有误导致访问未映射页（但 AUD39 D08 读取成功）。另外 STUB_L 的 `[x26+0x10]` ctx 与 x21=ctx 均经静态反汇编核对在 hook 点有效（x26 为 frame pointer 全程未改写）。
  3. 数据丢失机制：EMIT 只在后续 IRQL0 & changed 时写注册表，本轮 SCAN 后无机会 flush；崩溃时 hive 脏页未落盘，post hive 看不到本轮 F/TRACE。→ 需要主动 FLUSH_TRACE + probe 在系统存活期间直接读 live 注册表并落盘到 ESP。
- **AUD41 计划/已实现**：
  - 基于 aud40 创建 aud41，SCAN/FLUSH 全程**不碰 x18**（也不预存 x16/x17/x18；命中时直接用 `add x4,x22,#0x140/0x160/0x180`），临时寄存器仅用 x0–x15（x15 改回 volatile）与 x19–x28（STUB 已保存恢复）。
  - 扫描长度不再强制 2MB：`scan_size = min(raw_size, 0x200000)`，若 raw_size==0 或 <8 直接跳过循环（仅读 D08 首 8B），避免越界；size 标记 bit2=扫描开始、bit3=完成。
  - 新增 `FLUSH_TRACE` helper：保存 x0–x5/x8/x30（栈 0x40，不动 x18），调 IAT_IRQL(0x58018) 判 `IRQL==0` 后调 `RtlWriteRegistryValue`(IAT 0x583A8, Root=1 "qcsubsys", "TRACE", REG_BINARY, TRACE_RVA 0xD00) → 在 STUB_E 的 SCAN 返回后及 STUB_L 的 SCAN 返回后各调用一次，把 D01–D11 槽写入 live 注册表（进程可读，不依赖落盘）。
  - probe（aud41_probe.ps1）：Enable 返回后先做 2s 快速采样（每 100ms 用 RegistryKey 读 `HKLM\SYSTEM\CurrentControlSet\Services\qcsubsys\TRACE` 原始字节写 `S:\AUD41\tracep\pXX.bin`），随后 monitor 循环缩短为 10×4s=40s（仍覆盖 t=20s WAIT 超时与 STUB_L phase2），每轮也保存 `mXX.bin` 和最终 `TRACE.bin`，再写 steps/S9 后 shutdown /r。
  - cmd（000-aud41.cmd）：开测前清理 Windows `Minidump\*.dmp`/`MEMORY.DMP`/LiveKernelReports，把 `S:\AUD41\qcsubsys8350.sys` copy 覆盖 System32\drivers（NTFS 仍脏时 ESP-only 部署），300s watchdog 后 shutdown /r。
  - 预期：若 x18 为根因则系统存活到 clean shutdown，可直接解码 D01–D11（qbase/smem_va/size/host_states/host2/三串命中）判定 ADSP 是否运行；若仍复位，probe 的 100ms live 快照（若在死前落盘）仍可能给出 D01–D08 或至少确定死时点。
- **设备现状**：recovery 在线 `ODIN_SERIAL_PLACEHOLDER`；/mnt/esp rw、/mnt/win ro（NTFS 脏）；SYSTEM=`d28c94b1...`；device qcsubsys=`9d9ec3c3...`(AUD40)。

## §183 启动防护定型（SSDT_AUDIO hide + Start=4）+ AUD41 真机（Enable 成功、worker 仍快速死、TRACE 全零）+ AUD42 构建（2026-12-17 09:08）

- **启动崩溃循环排查结论**：
  - 关 testsigning/nointegritychecks 导致 `odinpep.sys`（test-signed boot-start Start=0）启动失败（~58s 早崩），已恢复原 BCD（md5 465b5438ceac4fafed054d5e9954b98f）与 BCD.LOG（md5 fa9d528ef9906eed27ac974b06d577c4），放弃该路线。
  - 采用 **UEFI SSDT_AUDIO `_STA=0` 隐藏设备**：临时改 `Silicium-ACPI/Platforms/Xiaomi/odin/SSDT_AUDIO.asl` v5 的 ADSA `_STA`→Return(0x00)，iasl 编译 129B，`./build-uefi.sh DEBUG` 增量构建 → `/private/tmp/uefi-odin-woa-noaud.img`（md5 d8eda34bc3c0029384c758dd26822450，= out/umdtest/roundAUD41/uefi-odin-woa-noaud.img）；FVMAIN.Fv 核对新 AML 出现 1 次、旧 130B AML 不存在。SSDT_AUDIO.asl/.aml 已恢复 v5（asl md5 0c437544…，aml md5 d07b6363…）；注意 out/uefi-odin-woa-DEBUG.img 当前是 no-aud 构建；原版镜像在 out/umdtest/roundAUD9/uefi-odin-woa-AUD9.img（md5 18112c994fe8d7fff966c42bfc86c2e3）。
  - 用 no-aud 镜像启动 Windows（testsigning/odinpep 正常、设备不存在）跑 `OdinQueue\000-fix.cmd`（reg ConfigFlags=1、copy 驱动 1,009,616B、`safe-fix done`）→ 干净重启后 NTFS 干净 rw、System32\drivers\qcsubsys8350.sys md5 d8da0c5ba19a6adf59df9e3f0707a464（AUD41 signed）。
  - **AUD9 镜像 + ConfigFlags=1 仍早崩**：因 hive 日志回放/Start=3 使 qcsubsys 在启动阶段被 PnP 加载。定型流程：先用 no-aud 镜像跑 prep payload（`000-preaud41.cmd`：Enum\ACPI\QCOM1A1B\1 ConfigFlags=1/EarlyAttempts=0/RebootAtSec=0 + Services\qcsubsys Start=4 + `S:\DIAG\status.txt` + `shutdown /r /f /t 10`），干净重启后再 fastboot boot 原 AUD9 镜像跑正式 probe（cmd 内先 `reg add Start=3` 再手动 Enable）。preaud41 实机成功：DIAG 显示 ConfigFlags=0x1、Start=0x4、driver 1,009,616B，NTFS 干净 rw。
  - 修改 `out/umdtest/roundAUD41/000-aud41.cmd`（原版 .v1 md5 c4f9b549…）：probe 前插入 `reg add Services\qcsubsys Start=3`，新 md5 93de43d45db2397eee3190284de0aec9（1699B）。
- **AUD41 真机（09:01，AUD9 镜像）**：
  - boot 08:59:59 → Stage3 执行 000-aud41.cmd：status.txt copy OK / ready / Start=3 OK → probe：
    - S0 09:01:07.177 → S3 baseline prob=22，REGTRACE len=8 ev=0x35 status=0xc0000225；FVALS 含 FE01..FE1C。
    - S4 before Enable 09:01:09.070 → **S5 after Enable elapsed=3.14s prob=0 09:01:12.219**（Enable/StartDevice 成功）。
    - P0 len=3328 s1=0000000000000000 s8=0000000000000000 09:01:12.298（TRACE 全零）。
    - 之后无 S5b fastpoll done / enable rc / done；S:\AUD41\tracep 为空（probe 用 WriteAllBytes 未 Flush(true)，崩溃后 vfat 未落盘）；C:\aud41 仅 trace.txt；Minidump 被 cmd 清空且无新 dump；recovery 09:01:32 检测（boot 起 ~93s，probe ~5s 内复位）。
  - 拉取 `/private/tmp/SYSTEM.aud41run` md5 eb0e6a647bb52ad1059dc7ff2337583b：Services\qcsubsys\Start=4（磁盘仍为 preaud41 的 4，cmd 的 Start=3 未落盘）；TRACE 仍 3328 全零（/private/tmp/aud41_trace_hive.bin）→ AUD41 FLUSH 从未成功写入。
  - 说明：S_EARLY(0x13BEC `str w0,[x26,#4]`) 与 S_LATE(0x13D84 `mov w19,w0`) 均在 worker 线程（非 Enable 同步路径）；崩溃发生在 Enable 返回后 <2s、SCAN 完成前（FLUSH 在 stub 的 SCAN 返回后才调用）。
  - 代码审查发现 AUD41 build_scan 中 `ldr pat1→x11` 被 `mz(11,4); orr32(25,25,11)` 覆盖（slave-ke pattern 失效，非崩溃主因）。
  - 现有证据：AUD39 minidump 已证明 qbase/SMEM 校验与 D01–D08 读/loop 进入成功（+4 未对齐读挂）；AUD41 4B 对齐+去 x18 仍快速复位 → 最可能为 scan 越过 SMEM 实际映射（raw size 字段可能过大/mapped 更小）触发数据/总线异常，或长扫描触发其他复位；无 minidump 符合硬复位/SMMU/外部 abort。
- **AUD42 已构建（待真机）**：`/private/tmp/patch_qcsubsys_aud42.py`（基于 aud41）：
  - 修复 pattern 覆盖 bug（改用 x15 存 bit2）。
  - TRACE 扩展诊断头（TRACE+0x1E0..0x1F8）：magic 0x4321、last IRQL(0x1E4)、FLUSH 调用计数(0x1E8)、RtlWriteRegistryValue 返回状态(0x1EC)、progress offset(0x1F0)、done flag(0x1F4)。FLUSH 每次调用递增计数并记录 IRQL/写状态。
  - SCAN 内嵌 FLUSH：F1 入口（写 magic 即刷，确认 SCAN 进入）、F2 头读完（D01–D08+flags，确认 qbase/smem_va/raw size/D08）、F3 loop 每 0x4000B 记录 progress 并刷（最多 ~128 次，2MB 上限）。loop 状态/3 个 pattern 全放 callee-saved x19–x28（FLUSH 调 C 函数不破坏）；退出设 done=1 并写 flags bit3。两遍布局：占位 FLUSH 求 SCAN size → 算 FLUSH 地址 → 重建 SCAN（size 断言一致）。
  - 产物：`out/drv-snd10/subsys/qcsubsys8350_aud42.sys` 1,009,616B md5 a77bbd340f866f4b931a0416f22386b5（unsigned md5 6352af3342d9cb8551a2d03a9b15af79）；布局 SCAN 0x57934（215 instr/0x35c）、FLUSH 0x57c90（37 instr/0x94）、STUB_E 0x57d24、STUB_L 0x57dc0、FAKE 0x57e60，end 0x57e74 ≤ HEX_TABLE 0x57F00；pedis 反汇编核对 bl 目标、patterns@0xf9800、progress 计算、FLUSH 记录指令正确。
  - probe `out/umdtest/roundAUD42/aud42_probe.ps1` md5 6cb1a710237baa9fffa321513751aa8b：新增 SaveBin（FileStream Write+Flush(true)）替换全部 WriteAllBytes；fastpoll 200×40ms(~8s)，仅变化时 Log+SaveBin pNN.bin，Log 含 NV::TraceInfo（len/s1/s2f/s8sz/X[magic,irql,cnt,st,prog,done]）；monitor 同步 MT + SaveBin mXX.bin；结束保存 TRACE_final.bin。
  - cmd `out/umdtest/roundAUD42/000-aud42.cmd` md5 be6f77f5a3b13676a625156d7305d35a（reg Start=3、清 Minidump、copy driver、300s watchdog）；`out/umdtest/roundAUD42/000-preaud42.cmd` md5 e6af19185bb12b5504349aeb7b92db1f。
  - 下一步部署：当前 recovery（/mnt/esp rw、/mnt/win ro dirty）→ 推 000-preaud42.cmd 到 OdinQueue 清旧 cmd → fastboot boot no-aud 镜像（/private/tmp/uefi-odin-woa-noaud.img）→ 轮询回 recovery（干净重启+Start=4/ConfigFlags=1）→ 推 AUD42 驱动/probe/000-aud42.cmd 到 ESP & OdinQueue → fastboot boot AUD9 镜像 → 轮询回 recovery → pull 分析 F1/F2/F3 进度与 D01–D08。

## §184 AUD42 真机（重大进展：SCAN/FLUSH 正常工作；SMEM 读到 0x88000 后崩溃）+ AUD43 方案（0x40000 安全上限）（2026-12-17 09:13）

- **部署**：preaud42 在 no-aud 镜像下成功（DIAG: ConfigFlags=1、Start=4、driver 1,009,616B、done）→ 干净重启回 recovery（NTFS rw 验证 OK、ESP 修复后 rw）→ 00:55:55 Stage3 执行 000-aud42.cmd（copy driver md5 a77bbd34… 确认）。
- **AUD42 真机时间线**：fastboot boot AUD9 09:11:03 → **recovery 09:12:37（t=96s）**。
  - probe trace：S0 09:12:12.839 → S3 baseline prob=22 → S4 09:12:14.793 → **S5 Enable OK elapsed=3.53s prob=0 09:12:18.325**。
  - **P0 09:12:18.431** len=3328，全零 `X[m=0000 irql=0 cnt=0 st=00000000 prog=0 done=0]`。
  - **P31 09:12:20.107** len=3328 `s1=00000001,00000001 s2f=00000001 s8sz=00200000 X[m=4321 irql=0 cnt=36 st=00000000 prog=00088000 done=0]`。
  - 此后无日志（无 S5b fastpoll done、无 monitor）；tracep 仅 `p00.bin`（全零快照 3328B，第一次变化时保存）——p01.bin 未落盘（SaveBin 写盘时刻恰逢系统复位）；step_enable/step_monitor 无；Minidump 空、无 WER；SYSTEM.aud42post md5 `206cdde18fa838dc1b1dc23800534143`（相对启动前 1c83834c… 有变化但 TRACE 仍全零：/private/tmp/aud42_trace_hive.bin，hive 未落盘到 TRACE）。
  - System32\drivers\qcsubsys8350.sys md5 = a77bbd34…（AUD42 确已加载运行）。
- **关键解码**：
  - **SCAN 入口 F1、头部 F2、进度 F3 全部成功执行并通过 RtlWriteRegistryValue 写入 live 注册表**：magic=0x4321，IRQL=0，status=0 (STATUS_SUCCESS)，FLUSH 计数 cnt=36。
  - 进度 `prog=0x88000`（544KB）与预期完全吻合：F1+F2=2 次 + 0x88000/0x4000=34 个 chunk 进度 flush = 36。即 **SMEM VA 从 0 到 0x88000 字节全部可读且循环正常**（D01 marker/phase=1、D02 flags=1 已写入）。
  - `s8sz=0x200000` 说明 raw_size ≥ 2MB（触发 cap），但实际可读范围在 0x88000 之后不久越界/故障 → SCAN 在 [0x88000, 0x8C000) 或稍后崩溃复位（无 minidump 符合页错误/外部 abort 硬复位）；重启后 TWRP 约 15s 出现（09:12:37）。
  - pattern 修复后 x19/x20/x21 在 chunk FLUSH 后保持（callee-saved 生效）。
- **AUD43 已构建（待真机）**：`/private/tmp/patch_qcsubsys_aud43.py` = aud42 仅把 scan size cap `0x200000 → 0x40000`（256KB，低于已验证可读的 0x88000，留足余量；扫描耗时 ~0.8s）。目的：让 SCAN 完整返回（done=1、flags bit3=8、D02 flags 更新），系统存活，从而获取：完整 D01–D08（qbase/smem_va/raw_size/ver/host_states[0..7]/smem_phys/table/state/host2 extra/hits）；probe 完整 pXX/mXX/step_enable/step_monitor；20s WAIT_FOR_SMP2P_BOTH 超时与 phase2 STUB_L 时间线；clean shutdown 后 post hive 持久化。
  - 产物：`qcsubsys8350_aud43.sys` md5 fa3ef30d7516887a68392d1a664aa173（unsigned dd558a81a489556d933a10a1dfa3177a）；probe `out/umdtest/roundAUD43/aud43_probe.ps1` md5 a06a7e72ffed1e4577d5b11ea4388aa6；cmd md5 b8579175a031f3ec2d13cc980bc7ac20；pre cmd md5 9375bfdefc4b50806958309f069cc953。
  - 状态：recovery（ESP rw）；preaud43 已部署，正在 boot no-aud 镜像做干净重启（Start=4/ConfigFlags=1）。

## §185 AUD43 真机（cap 0x40000 仍快速复位）→ 发现 SCAN 致命 bug：bl FLUSH 覆盖 x30(LR) 导致 SCAN 永不返回 + 栈指针循环递增崩溃；AUD44 修复（2026-12-17 09:18）

- **AUD43 真机**：fastboot boot AUD9 09:15:45 → recovery 09:17:19（t=96s）。Stage3 9:15:43 执行 000-aud43.cmd（driver md5 fa3ef30d… 已 copy 确认）。
  - probe trace：S0 09:16:53.834 → S3 baseline prob=22 → S4 09:16:55.940 → **S5 Enable OK elapsed=3.68s prob=0 09:16:59.631** → P0 09:16:59.741（全零 X[m=0000…]）。之后无任何 P/HB/S5b/monitor 日志。
  - tracep 仅 p00.bin（全零 3328B，保存成功）；step_enable/step_monitor 空；Minidump 空；SYSTEM.aud43post md5 7840967847e83fab5c144f99fe876a48（TRACE 仍全零：/private/tmp/aud43_trace_hive.bin）。
- **定位到 AUD42/43 SCAN 代码的致命 bug（x30/LR 被覆盖）**：
  - SCAN 入口由 STUB `bl SCAN` 设置 x30=返回 STUB 地址；但 AUD42 起 SCAN 内部调用 FLUSH 用 `bl FLUSH`，**覆盖 x30**（=FLUSH 返回 SCAN 内地址），FLUSH 恢复的是自身入口的 x30（即 SCAN 内返回地址），于是 SCAN 结束时 `ret` 用的是被覆盖的 x30 → **返回到 SCAN 内部最后一条 bl FLUSH 之后的指令**，不再回到 STUB。
  - 结果：`scandone → addsp 0x10 → ret → 跳回 SCAN 内部` 无限循环，每轮 `addsp 0x10` 抬升栈指针 0x10，最终栈越界/破坏内核数据 → 系统复位（无 minidump）。
  - 与现象吻合：AUD43（cap 0x40000）扫描约 0.8s 结束即进入该死循环并在 ~1-2s 内复位；AUD42（cap 0x200000）可能也完整扫到 2MB 后进入死循环（P31 prog=0x88000 只是 probe 阻塞前抓到的最后快照；也可能中途另有越界，待 AUD44/45 验证）。
  - AUD43 无 P1 日志的另一个原因：probe 每次变化都同步 Log（两次 Flush(true)）+ SaveBin（Flush(true)）到 vfat，单次可阻塞数百 ms，期间扫描完成/复位 → 没有 P1。AUD44 probe 已改为**去抖持久化**（内存队列，每 ≥300ms 批量 Log + 保存最新快照）并加 **HB j= 心跳**（每 25 轮在 pend 中，随批次落盘）。
- **AUD44 已构建（待真机）**：`/private/tmp/patch_qcsubsys_aud44.py` = aud43 + SCAN 入口 `sub sp,#0x20; str w2,[sp]; str x30,[sp,#0x10]`，出口 `ldr x30,[sp,#0x10]; add sp,#0x20; ret`（pedis 核对 0x57934 `sub sp,sp,#0x20 / str w2,[sp] / str x30,[sp,#0x10]`，0x57c8c `ldr x30,[sp,#0x10] / add sp,sp,#0x20 / ret` 正确）。cap 保持 0x40000（安全区）。
  - `out/drv-snd10/subsys/qcsubsys8350_aud44.sys` md5 6899a5cc8cd27ffc41b34c746cae0970（unsigned 6e40b310519e878b3479e217dd73f5ef）；布局 SCAN 0x57934（217 instr/0x364）、FLUSH 0x57c98、STUB_E 0x57d2c、STUB_L 0x57dc8、FAKE 0x57e70、end 0x57e84 ≤ 0x57f00。
  - `out/umdtest/roundAUD44/aud44_probe.ps1` md5 3491a6f236fac4a6c1a065b2280b5255；`000-aud44.cmd` md5 087e4a95570b69a4fa2b689d362b0714；`000-preaud44.cmd` md5 6f13d99097f6a92f3eb35bbebfa94d28。
  - 预期：SCAN 完成（done=1, flags bit3, done 前 17 次 flush），正常返回 STUB → worker 恢复；系统存活跑满 monitor（观察 20s WAIT 超时与 phase2 STUB_L 再次 SCAN）；最终得到完整 D01–D08/hits 与 clean shutdown 后 post hive。

## §186 AUD44 真机成功（x30 修复生效：SCAN 完整返回、系统存活 clean shutdown、拿到完整 D01–D08）+ AUD45（全 2MB 扫描）准备（2026-12-17 09:25）

- **AUD44 真机（全流程成功，t=180s 正常回 recovery）**：preaud44 no-aud 干净重启 → AUD9 镜像 boot 09:21:00 → Stage3 09:20:58 执行 000-aud44.cmd（driver 6899a5cc… 确认）→ probe：
  - S0 09:22:08.593 → S4 09:22:10.794 → **S5 Enable OK elapsed=3.76s prob=0 09:22:14.560**。
  - **P0 09:22:14.924** 零；HB 心跳正常（j=0/25/…/225）；**P27 09:22:16.558** `s1=00000001,00000001 s2f=0000000f s8sz=00040000 X[m=4321 irql=0 cnt=18 st=0 prog=0x3c000 done=1]`（phase1 SCAN 完成、正常返回）。
  - S5b fastpoll done 09:22:28.203；monitor t=0（09:22:28.647）prob=0、OPEN[SUBSYS=OK GLINK=ERR2 QSM=ERR2 PIL=OK]、SVC qcsubsys=Running；t=4s（09:22:33.058）prob=43/Stopped（同 AUD38 WAIT 超时时间线）；**MT 09:22:33.194**：`s1=00000001,00000002 ... cnt=18 prog=0x3c000 done=1`（phase2：S_LATE 在 ~18s 触发第二次 SCAN 完成）。
  - monitor 跑满至 t=36s；FINAL 09:23:13.068；S9 ConfigFlags=1 OK；S10 end prob=43；随后 cmd shutdown /r /5s 干净重启；recovery 09:23:59（t=180s）。
  - **probe bug**：monitor 循环内 `foreach ... { $s = Get-Service ... }` 因 PowerShell 大小写不敏感 **覆盖了脚本变量 `$S`**（=S:\AUD44），导致 monitor 期间 SaveBin/Log/WriteFlush 的 `$S...` 路径变成 `\tracep\...`（SaveBin err m01.bin; 实际由 C:\aud44 fallback 写入 c_step_*）。AUD45 probe 已改 `$s`→`$so`。
  - tracep：p00.bin（零）与 **p01.bin（phase1 完整 TRACE）** 已拉取；SYSTEM.aud44post md5 `4e9d87c14837facba124add8db6cabc1`（clean shutdown，hive 内 TRACE 为 phase2 /private/tmp/aud44_trace_hive.bin）。
- **D01–D08 解码（phase1 p01.bin；phase2 同构，extra=0, h2[1c]=0xc0）**：
  - D01 ctx_lo=0xb697a330 hostid=2 fn368=0xfffff80377a0d140
  - D02 qbase=0xfffff80377a00000 flags=0xf extra=0xfffffffd(-3, phase1) / 0(phase2)
  - D03 **smem_va=0xffffd670e5800000 raw_size=0x200000 (2MB) ver=0x0000027d**
  - D04 host_states[0..3]=[0,0,1,0]；D05 host_states[4..7]=[0,0,0,0]（仅 index2=1）
  - D06 **phys=0x80900000 table_lo=0x77a206d0 state=3**
  - D07 host2 extra [0]=0xe59d3070 [8]=0 [1c]=0x80→0xc0 [38]=0xb0d66638
  - D08 scan_size=0x40000(cap) smem[0]=0 smem[4]=0 flags=0x7（写时 bit0/1/2）
  - hits：master-k/slave-ke/sleepsta 在 [0,0x40000) 均 0 命中。
- **TRACE ring（post hive）**：E09 count=3、E15 67、E16 70、E18 9、E1A 1；ring 见 event 0x49（timer expiry，data 0xf27e7d20 lr 0x1937c；后又一次 0x49 data 0xe3c06080）、多次 E16 状态迁移（含 0x20001/0x20003 等），末态 newState=0x10040 event=0x4b；呈两轮状态机/重试周期后停止（qcsubsys Stopped prob=43）。E0A–E0F 槽位在 AUD42+ 被 D09–D11/X 头复用（对应 hooks 未安装，无冲突）。
- **AUD45 已构建（全 2MB 扫描验证）**：`/private/tmp/patch_qcsubsys_aud45.py` = aud44 仅把 cap 0x40000 → 0x200000（x30 已修，验证 [0x40000,0x200000) 是否可读 + 全量 pattern 命中）；`qcsubsys8350_aud45.sys` md5 **83267fe6df3310ca7248ce2113b80ce7**（unsigned dcb9b9b345ad0da890616589c2b9096c）；probe `out/umdtest/roundAUD45/aud45_probe.ps1` md5 f6016b7ce7eae8b8c5481c5192c1c052（修 $S 覆盖 bug）；`000-aud45.cmd` md5 cd82a3526ba868135079ed1383377d65；`000-preaud45.cmd` md5 a95372d87c6843c3de8ec91a1517df15。部署中。

## §187 AUD45 真机（x30 已修但全 2MB 扫描仍在 ~1.5s 快速复位，无 P 快照）→ AUD46 方案（即时 512B 快照定位越界点）（2026-12-17 09:29）

- **AUD45 真机**：preaud45 no-aud 干净重启（DIAG done、NTFS rw）→ AUD9 镜像 boot 09:27:15 → recovery 09:28:46（t=93s，快速复位）。Stage3 09:27:12 执行 000-aud45.cmd（driver 83267fe6… 已 copy）。
  - probe trace：S0 09:28:21.896 → S3 baseline prob=22 → S4 09:28:23.927 → **S5 Enable OK elapsed=3.28s prob=0 09:28:27.222** → P0 09:28:27.543（零）→ HB j=0（27.562）、HB j=25（28.719）→ 之后无任何日志；无 S5b/monitor。
  - tracep 仅 p00.bin（3328B 零）；step_enable/step_monitor 空；SYSTEM.aud45post md5 4acd19d5f698343bec016a392a52162b；System32 driver md5 83267fe6…。
  - 分析：AUD44 证明 cap=0x40000 扫描可完整返回且存活；AUD45（x30 已修）仅在 cap 改回 2MB 后于 Enable 后 ~1.5s 内复位 → **SMEM 在 [0x40000,0x200000) 某处读取引发硬复位/页错误**（与 AUD42 一致：AUD42 曾抓到 prog=0x88000，随后复位；AUD41 <2s 复位同为该越界，非 x30）。AUD42/AUD43 的 x30 死循环 bug 是独立且真实的问题（AUD43 cap 0x40000 也复位；AUD44 修好后存活）。
  - AUD45 未看到 P1 是因为 probe 去抖 300ms 批量落盘：TRACE 改变发生在两次落盘之间即复位（HB25 28.719 后 ~300ms 内死），信息丢失在 pend 内存中。
- **AUD46 方案/已构建**：驱动沿用 aud45（x30 修复 + 全 2MB cap，代码不变，仅文件名 aud46）→ md5 见下；probe 改为**每次 TRACE 变化立刻 SaveBin 512B 快照**（只存 TRACE[0..0x1FF]，含 D01–D08/hits/X 头，减小 vfat flush 开销；先落盘再延后写日志），日志行/心跳放 pending 每 300ms 批量 Log；TraceInfo 增加 hits 计数 h=a/b/c；修 `$s`→`$so`（aud45 已修，保留）。目标：抓到崩溃前最后的 prog（16KB 粒度）以确定越界窗口，然后用 cap 二分定位精确地址/页。


## §188 AUD46 真机（512B 快照抓到 phase1 F1+F2：cnt=2 prog=0）+ 根因修正（扫描仅 ~0.1s，probe 采样跟不上；qcglink SMEM 实际按 0x200000 全量映射）→ AUD47 扫描节流 + 高分频快照（2026-12-17 09:36）

- **AUD46 真机**（preaud46 no-aud 09:29:34→recovery 09:31:20 t=108s 成功，DIAG done、WIN_RW_OK；AUD9 boot 09:31:30→recovery 09:33:04 t=94s 快速复位）：Stage3 09:31:27 执行 000-aud46.cmd（driver md5 89ffe0e3… 确认）。
  - probe trace：S0 09:32:37.508 → S4 09:32:39.806 → **S5 Enable OK elapsed=3.53s prob=0 09:32:43.357** → **P0 09:32:43.700** len=3328 s1=0 s2f=0 s8sz=0 X[m=0000 cnt=0] h=0/0/0 → HB j=0 43.708、HB j=25 44.795 → 之后无日志/无 S5b/monitor（快速复位）。
  - tracep 拿到 **p00.bin（00 零）与 p01.bin（512B 快照）**；p01 解码：`X: magic=0x4321 irql=0 cnt=2 st=0 prog=0x0 done=0`；D01 phase=1 ctx=0x8806f330 hostid=2 fn368=0xfffff800765bd140；D02 qbase=0xfffff800765b0000 flags=0x1 extra=-3；D03 smem_va=0xfffff97103200000 raw_size=0x200000 ver=0x27d；D04 host_states[0..3]=[0,0,1,0] D05=[0,0,0,0]；D06 phys=0x80900000 table_lo=0x765d06d0 state=3；D07 [0]=0x033d3070 [8]=0 [1c]=0x80 [38]=0x832b7568；D08 scan_size=0x200000 smem[0]=0 smem[4]=0 flags=0x7。→ **F1/F2 正常（cnt=2、D01–D08 完整可读、smem_va 校验通过、flags=0x7），但还没到第一个 0x4000 chunk 进度 flush（cnt=3）即复位**。
  - post hive SYSTEM.aud46post md5 01e3eb0699cc7b7642bac62009f81d94（hive 中 TRACE 是旧 AUD44 残留，AUD46 注册表写未来得及随崩溃刷盘，不可用于本轮）。
- **根因/时序修正**：
  - AUD44 时间线重新解读：HB25 09:22:16.110、P27 09:22:16.558（cnt=18 done=1）→ 整个 0x40000 扫描（16 chunk flush）实际只需 **~0.1–0.2s**（每次 RtlWriteRegistryValue 约数 ms），并非 1.6s；之前 AUD42 的 P31（prog=0x88000）只是 40ms 轮询 + 同步 Log/SaveBin 阻塞期间抓到的中途状态。
  - AUD46 中 p01 抓到 cnt=2（F1+F2 在极短时间连续完成），随后 scan 在数 ms–数十 ms 内推进到故障点并复位；probe 40ms 轮询 + SaveBin 慢，没机会落盘后续/日志。**这不是慢扫描/delay 触发，而是 SMEM 某偏移读取异常导致立即复位**（AUD44 cap=0x40000 完整存活；AUD42 曾见 0x88000）。
- **静态核查 qcglink8350 SMEM 映射（/private/tmp/qcglink.dis）**：qbase 实为 **qcglink8350 模块基址**（ctx+0x368 指向 qcglink RVA 0xd140）；qbase+0x38120 为 qcglink .data SMEM 结构。`0x1400120f8` SMEM init：descriptor [0x140037998]={magic=0x49494953, +4=size, +8=phys, +0x10=ver(u16, 实为 0x27d)}（来自 `0x140014048` 拷贝 24B）；`0x1400121c4-1e4` 用 `MmMapIoSpaceEx(phys, size, 0x204 PAGE_READWRITE|NOCACHE)` 映射整段并存入 [x20]（=qbase+0x38120）=smem_va，[x20+8]=phys，[x20+0x10]=size。即驱动确实按 0x200000 全量映射，[0x0,0x200000) 理论上都应可访问；故障或与物理地址 0x80900000+偏移处平台保留/未映射 hole 或 cache 属性有关（待 AUD47 定位精确窗口）。
- **AUD47 已构建（扫描节流 + 高分频快照定位故障窗口）**：`/private/tmp/patch_qcsubsys_aud47.py` = aud46 基础上：
  1. `AUD47_CAP` 环境变量任意 32-bit 粒度 cap（`movz hi16; lsl 16; movz lo16; add`，默认 0x200000）；
  2. 每个 0x4000 chunk FLUSH 后加 **cntvct_el0 延时 ~31ms**（`mrs x14,cntvct_el0; mrs x15,cntfrq_el0; lsr x15,#5; add; loop mrs/cmp/b.lo`）→ 128 chunk 总耗时 ~4s，让 probe 能稳定采样每个 chunk 进度；
  - 产物 `out/drv-snd10/subsys/qcsubsys8350_aud47.sys` 1009616B md5 **afe799ef13005072a8bdc050d9705a25**（unsigned abb8ad28eb68843c8568cb595283ac93）；布局 SCAN 0x57934（224 instr/0x380）、FLUSH 0x57cb4、STUB_E 0x57d48、STUB_L 0x57de4、FAKE 0x57e80、end 0x57e94 ≤ 0x57f00；capstone 核对 0x57c08-0x57c24 延时循环、x30 保存/恢复正确。
  - probe `out/umdtest/roundAUD47/aud47_probe.ps1` md5 **3f4c01cdc7d3ca22d289737ddff80d2d**（fastpoll 1600×3ms、SaveBin 512B/变更、TraceInfo 含 h）；`000-aud47.cmd` md5 **2f38c5ae218911e77baf05c55e6f2ce3**；`000-preaud47.cmd` md5 **ed95f9af61b9455d8405c1126ddd3238**。预期：即使仍复位，tracep pXX 快照/日志能记录到最后一次成功 chunk 的 prog，直接给出 16KB 故障窗口。


## §189 AUD47 真机成功定位故障窗口：最后成功 chunk **prog=0x94000**（600KB），故障在 [0x94000,0x98000)（~1KB快照链路验证有效）→ AUD48 细扫 [0x94000,0xA4000) 1KB 粒度（2026-12-17 09:42）

- **AUD47 真机（两阶段）**：preaud47 no-aud 09:36:51→recovery 09:38:39 t=111s（DIAG done、WIN_RW_OK；Stage3 09:31:35 设备 RTC 偏慢记录 000-preaud47）。首次 deploy_aud47 boot 09:38:55 在 60s 内回 recovery 且未执行 cmd（OdinQueue 保留 000-aud47.cmd、Stage3 无新条目，推测首启异常）；随后 `adb reboot bootloader; fastboot set_active a; fastboot boot AUD9.img` 重试 09:40:17→recovery 09:41:52（t=95s，正常 AUD 崩溃周期）。
  - Stage3 09:38:54 执行 000-aud47.cmd（driver **afe799ef…**、probe 3f4c01cd…、cmd 2f38c5ae… 均校验）。probe trace：S0 09:41:26.113 → S4 09:41:27.795 → **S5 Enable OK elapsed=3.83s prob=0 09:41:31.632** → P0 09:41:31.968 全零 → HB j=0/25/50/75 → **P72 09:41:33.447 prog=0x4000 cnt=3** → P73 prog=0x14000 cnt=7 → P74 0x18000 cnt=8 → P75 0x20000 cnt=10 → P76 0x24000 cnt=11 → P77 0x2c000 cnt=13 → P78 0x34000 cnt=15 → P79 09:41:34.611 prog=0x70000 cnt=30 → P80 0x78000 cnt=32 → P81 09:41:34.751 prog=0x80000 cnt=34。之后无日志（pend 未及 300ms 刷盘即复位）。
  - tracep 共 **p00..p13 14×512B 快照**；逐张解码：p01 cnt=3 prog=0x4000；p02 cnt=7 prog=0x14000；p03 cnt=8 prog=0x18000；p04 cnt=10 prog=0x20000；p05 cnt=11 prog=0x24000；p06 cnt=13 prog=0x2c000；p07 cnt=15 prog=0x34000；p08 cnt=30 prog=0x70000；p09 cnt=32 prog=0x78000；p10 cnt=34 prog=0x80000；p11 cnt=36 prog=0x88000；p12 cnt=38 prog=0x90000；**p13 cnt=39 prog=0x94000 (606208) done=0**。所有快照 D01–D08 一致：ctx=0xd902d330 hostid=2 fn368=0xfffff800d0dfd140 qbase=0xfffff800d0df0000 flags=0x1 extra=-3；smem_va=0xfffff371cc400000 raw=0x200000 ver=0x27d；host_states=[0,0,1,0,0,0,0,0]；phys=0x80900000 table=0xd0e106d0 state=3；h2[1c]=0x80；scan_size=0x200000 flags=0x7；h=0/0/0（无 pattern 命中，至少在已扫 0x94000 内）。
  - 结论：**SMEM [0,0x94000) 全部可读**；chunk 节流后 probe 每 0x4000B 进度可见（每 chunk ~42ms 含 31ms 延时+FLUSH）；p13 为最后一个刷出的 chunk 进度 0x94000，随后在下一 chunk（或 probe 阻塞期间 1–3 个 chunk）内触发复位。保守故障窗口取 **[0x94000,0xA4000)**（64KB，覆盖采样跳过）。
  - 另外注意到第一次异常 boot 后 Minidump 出现过 `121726-25968-01.dmp`（998747B，后被 aud47 cmd 删除）；AUD47 崩溃的 dump 可能在下次 preaud48 Windows 启动时落盘到 C:\Windows\Minidump，待拉取分析（确认是否 0x94000 区域 device-memory 读取异常/其他 bugcheck）。
- **AUD48 已构建（细粒度扫描故障窗口）**：`/private/tmp/patch_qcsubsys_aud48.py` = aud47 + 参数化 AUD48_CAP / AUD48_START / AUD48_CHUNK / AUD48_SHIFT：
  - 本次编译 `AUD48_CAP=0x10000 AUD48_START=0x94000 AUD48_CHUNK=0x400 AUD48_SHIFT=3` → 扫描 smem_va+0x94000 起 64KB，**chunk=1KB**、每 chunk FLUSH 后延时 ~125ms（cntfrq>>3），进度 prog 仍为绝对偏移（0x94400,0x94800,…）；64 chunk 总耗时 ~8.6s。
  - 产物 `out/drv-snd10/subsys/qcsubsys8350_aud48.sys` 1009616B md5 **17facff00bba336852fc556adcd99e50**（unsigned f0e0043ea511ad08474d5edd57185c90）；布局 SCAN 0x57934（230 instr/0x398）、FLUSH 0x57ccc、STUB_E 0x57d60、STUB_L 0x57dfc、FAKE 0x57ea0、end 0x57eb4 ≤ 0x57f00；capstone 核对 START 构造 0x94000（movz 9; lsl 16; movz 0x4000; add）、end=x27+0x10000-8、chunk=0x400、delay lsr #3 正确。
  - probe `out/umdtest/roundAUD48/aud48_probe.ps1` md5 **b3e700f6d4398abf29acffc4b787f685**（fastpoll 1800×3ms）；`000-aud48.cmd` md5 **ae006fdb70cc11ddf0b36eaab69d230b**；`000-preaud48.cmd` md5 **dda81045f5fb7c9bb4bfa8672bc9c1a9**。
  - 预期：本轮快照 pXX 给出 0x94000..0x98000 内 1KB 粒度最后成功 prog，确定故障页（4KB）与精确偏移；若 64KB 全部通过（done=1）则故障在更晚位置（再扩大窗口）。


## §190 AUD48 真机（细扫通过 0x94000→0xA3C00 共 63×1KB chunk，最后 p45 prog=0xA3C00 后复位）→ 故障收窄到 **0xA3C00–0xA4000**（末段 1KB/chunk 完成/返回阶段）→ AUD49 64B 粒度 + 初始 prog=START（2026-12-17 09:50）

- **启动故障排障**：AUD47 崩溃后首次 preaud48 no-aud 启动（09:42:44）与首次重试（09:43:52）均在 ~60-69s 提前回 recovery、OdinQueue 未消费、Stage3 无新条目；第三次（fsck ESP 后 09:45:43）正常 t=111s 回 recovery，Stage3 记录 000-preaud48.cmd rc=0，DIAG done、WIN_RW_OK。**规律：崩溃后第一/二次 fastboot boot 偶发早退，重试 + fsck ESP 可恢复**。
  - 检查崩溃后 SYSTEM.aud47post hive（md5 26ae8b61…）：Services\qcsubsys Start=4、Enum\ACPI\QCOM1A1B\1 ConfigFlags=1（磁盘状态仍是 preaud 干净态，aud47 cmd 的 Start=3/ConfigFlags=0 未刷盘）。
- **AUD48 真机**（driver md5 17facff0… 确认；Stage3 09:47:42 执行 000-aud48.cmd；AUD9 boot 09:47:45→recovery 09:49:26 t=101s）：probe S5 Enable OK 09:48:59.621 elapsed=3.65s prob=0；P0 09:48:59.965 零。
  - scan 配置：START=0x94000 LEN=0x10000 CHUNK=0x400 SHIFT=3（~125ms/chunk），s8sz=0x00010000，初始 prog=0（AUD48 未设初值）；probe trace 从 **P76 09:49:01.672 cnt=3 prog=0x94400** 起逐 KB 记录直至 **P225 09:49:09.158 cnt=63 prog=0xA3400**；HB j=0/25/…/225 正常。
  - tracep 共 **46 张 512B 快照（p00..p45）**：p01 cnt=3 0x94400 → p02 0x94800 → p03 0x94c00 → …（每 1KB 递增，偶尔跳 1 张因 SaveBin 阻塞）→ p43 cnt=62 0xa3000 → p44 cnt=63 0xa3400 → **p45 cnt=65 st=0 prog=0xA3C00 done=0**（全部 D01–D08 同前，h=0/0/0）。
  - 结论：**SMEM [0x94000, 0xA3C00+3] 全部可读！** AUD47 的「0x94000 后崩」是因为 probe 在 p13(0x94000) 的 SaveBin/日志处阻塞，driver 实际继续扫过 0x98000/0x9c000/0xa0000 并在 ~0xa3c00 附近复位；AUD48 按 1KB chunk 证实直到 **0xA3C00 边界 flush 成功**，随后在最后一段（chunk 0xA3C00–0xA4000 / 扫描结束返回阶段）内复位。故障窗口收窄为 **0xA3C00–0xA4000（1KB）**。
- **AUD49 已构建（64B 粒度定位 + 初始 prog=START）**：`/private/tmp/patch_qcsubsys_aud49.py` = aud48 + X 头初始化时把 prog 预置为 START（`movz hi; lsl16; movz lo; add; str [TRACE+0x1F0]`），便于 F1/F2 快照也显示扫描起点；编译 `AUD49_CAP=0x400 AUD49_START=0xa3c00 AUD49_CHUNK=0x40 AUD49_SHIFT=3` → 扫描 0xA3C00 起 1KB，chunk=64B，每 chunk 延时 ~125ms（16 chunk 总 ~2.2s），末边界 0xA3FC0、最后 64B 后退出设 done=1。
  - 产物 `out/drv-snd10/subsys/qcsubsys8350_aud49.sys` 1009616B md5 **b5c362d69c1e2e239eb8ba0df556a3e3**（unsigned 14d600a2d0ac63b054f412b50810e8f3）；布局 SCAN 0x57934（235 instr/0x3ac）、FLUSH 0x57ce0、STUB_E 0x57d74、STUB_L 0x57e10、FAKE 0x57eb0、end 0x57ec4 ≤ 0x57f00；capstone 核对 0x57950 `movz 0xa; lsl16; movz 0x3c00; add; str [x22,#0x1f0]`、0x57bcc START 构造一致。
  - probe `out/umdtest/roundAUD49/aud49_probe.ps1` md5 **ea1cdfe334c028f806aba0a94d931696**；`000-aud49.cmd` md5 **6095473dd076af435134c3394f62f2b7**；`000-preaud49.cmd` md5 **064e1a92272aed71d3bfe92931b250e6**。
  - 预期：若在扫描该 1KB 内某处崩，最后快照 prog 给出 64B 窗口；若收到 done=1 快照后崩，则故障不在 SMEM 读取而在 SCAN 完成/返回后（需另查）。下一轮再以 4B chunk 精确定位最终地址。

## §191 AUD49 真机（重大更正：SMEM [0xA3C00,0xA4000) 完整可读 done=1！phase1 扫描全部通过并存活；~18s 后 stop/wait 触发 phase2 STUB_L 再次扫描时在 0xA3F80 处复位）→ AUD50 去掉 phase2 hook，扫剩余 [0xA4000,0x200000)（2026-12-17 10:00）

- **部署/时间线**：preaud49 第 2 次 no-aud 成功（09:52:50→09:54:36 host，t=106s；第 1 次 66s 早退未消费 cmd）。deploy_aud49 10:54:50 fastboot boot AUD9 → recovery 10:56:39 host（t=111s）。Stage3 设备钟 9:49:02.44 执行 000-aud49.cmd（driver b5c362d6…/probe ea1cdfe3…/cmd 6095473d… 校验）；Windows 本地钟初比 host 慢 ~6m40，于 host≈09:56:10（Windows 09:56:10）被一次性校正（fastpoll HB j=225→j=250 由此产生“6m44 跳变”，实际间隔仅 ~0.9s，非系统挂死）。
- **Phase1（STUB_E 0x13BEC，Enable 后立即）**：probe S5 Enable OK 09:49:20.721 elapsed=3.10s prob=0（host≈09:56:03.7）。SCAN 配置 START=0xA3C00 LEN=0x400 CHUNK=0x40 SHIFT=3（每 64B chunk ~65ms）。tracep p00..p13：
  - p01 cnt=3 prog=0xa3c40（09:49:22.717）→ … → p11 cnt=16 prog=0xa3f80 → p12 cnt=17 prog=0xa3fc0 → **p13 cnt=18 prog=0xa3fc0 done=1 flags=0xf**（P122 09:49:24.867）。
  - 全部快照 D01–D08 一致：ctx=0x4bd54330 hostid=2 fn368=0xfffff80038aad140 qbase=0xfffff80038aa0000 flags=0x1 extra=-3；smem_va=0xffffff7188200000 raw=0x200000 ver=0x27d；host_states=[0,0,1,0,0,0,0,0]；phys=0x80900000 table=0x38ac06d0 state=3；D07 h2[1c]=0x80；s8sz=0x400 flags=0x7；hits h=0/0/0。**结论：SMEM 1KB 窗口 [0xA3C00,0xA4000) 在设备活跃期完整读完（含最后 64B [0xA3FC0,0xA4000)），无 fault！AUD48 的固定窗口假设被推翻。**
- **之后存活 + Phase2（STUB_L 0x13D84）**：HB j=0..750 正常持续（host≈09:56:09.7 时钟校正后 09:56:10.6→09:56:21.0）。约 S5 后 17.7s（host≈09:56:21.2，与 AUD38/44 的 ~18s stop/timer 时间线吻合）phase2 hook 触发（s1 由 00000001,00000001 → 00000001,00000002；D02 extra=0=wait 返回 w0=0 即 stop event；h2[1c] 0x80→0xc0）：再次 SCAN [0xA3C00,0xA4000)：p14 cnt=3 prog=0xa3c40 → … → **p25 cnt=16 prog=0xa3f80**；trace 最后 P797 09:56:23.169 cnt=15 prog=0xa3f40，之后无 cnt17/done=1；host 09:56:39 回 recovery（≈复位→TWRP 15s）。
- **dump 检查**：C:\Windows\Minidump 空、LiveKernelReports 空、无 MEMORY.DMP（无 BSOD dump；类似外部 abort/硬复位/挂死看门狗）。SYSTEM.aud49post 的 TRACE 仍是上次刷盘内容（AUD48: scan_size=0x10000），说明 AUD49 崩溃前 TRACE 未刷盘（最后 probe 尚未写入 step_enable/monitor）。
- **判断**：AUD48 与 AUD49-phase2 均在“扫描收尾/stop/teardown”附近终止（AUD48 最后 p45 cnt=65 prog=0xA3C00 后无 done=1，约 0.4s 内复位；AUD49-phase2 在 [0xA3F80,0xA3FC0) 或第 17 次 FLUSH 处复位）。差异：AUD49-phase1 明确在 2s 内完整扫完同一 1KB 且系统继续存活 ~65s。高度怀疑 **qcsubsys stop/teardown 期间（~18s timer expiry 之后）继续从 monitor 线程调用 SCAN/FLUSH（RtlWriteRegistryValue）或访问 SMEM 映射 → 访问被撤除的 SMEM/电源域或注销注册表导致硬复位**；AUD48 的 8-9s 长扫描可能与另一线程/状态机 timeout 重叠触发同样问题（待 AUD50 验证）。
- **AUD50（已构建并部署 preaud50）**：`/private/tmp/patch_qcsubsys_aud50.py` = aud49 全局改名 + **注释掉 S_LATE (0x13D84) hook 安装**（0x13D84 保持原指令 `2a0003f3 mov w19,w0`，已 capstone 验证），仅保留 STUB_E phase1 SCAN；编译 `AUD50_CAP=0x15c000 AUD50_START=0xa4000 AUD50_CHUNK=0x8000 AUD50_SHIFT=5` → 扫描剩余 SMEM [0xA4000,0x200000)，43×32KB chunks + 末段 16KB，约 3s；用于验证剩余 1.5MB 可读性 + 找 master-kernel/slave-ke/sleepsta 命中，并避开 stop 期二次扫描。
  - 产物 `out/drv-snd10/subsys/qcsubsys8350_aud50.sys` 1009616B md5 **ea3d25a50d7c9abe7fe1a608cfa8e0c9**（unsigned 19f53638b901705a036e4d17eb276f1c）；布局 SCAN 0x57934（236 instr/0x3b0）、FLUSH 0x57ce4、STUB_E 0x57d78、STUB_L 0x57e14（未安装）、FAKE 0x57eb0、end 0x57ec4；capstone 已核对 START 0xA4000、chunk 0x8000、lsr #5、x28=x27+x26-8。
  - probe `out/umdtest/roundAUD50/aud50_probe.ps1` md5 **d645a3b56c87704c3cdea7c9849a6bae**；`000-aud50.cmd` md5 **8efff09a748e2a25e3445ac4531bd259**；`000-preaud50.cmd` md5 **554d0e6b63b3b1350b7a39718d83330a**；scripts `/private/tmp/deploy_pre50.sh` `/private/tmp/deploy_aud50.sh` `/private/tmp/pull_aud50.sh`。preaud50 fsck ESP 后 10:00:23 BOOT_SENT（部署中）。

## §192 AUD50 真机（去 phase2 hook 后仍在 phase1 复位）：唯一快照 p01 cnt=3 prog=0xAC000，故障收窄到 **[0xAC000,0xB4000)** → AUD51 1KB 粒度细扫（2026-12-17 10:04）

- **部署**：preaud50（fsck ESP 后）10:00:23 BOOT_SENT → 10:02:10 recovery（t=108s，成功；Queue 空、Stage3 9:49:10 设备钟记录 000-preaud50.cmd rc=0）。deploy_aud50 10:02:18 BOOT_SENT → recovery 10:03:53（t=96s；Stage3 9:50:09 执行 000-aud50.cmd；driver ea3d25a5…/probe d645a3b5…/cmd 8efff09a… 校验通过）。
- **Probe**：S0 09:50:22.091（设备钟）→ S4 09:50:24.117 → S5 Enable OK elapsed=3.44s prob=0 09:50:27.571 → P0 零 → HB j=0/25/50/75（到 09:50:29.100）；此后无日志。tracep 仅 p00 零 + **p01.bin**：
  - `X: magic=0x4321 cnt=3 st=0 prog=0xac000 done=0`；D01–D08：ctx=0xaeb8c330 hostid=2 fn368=0xfffff80048dfd140 qbase=0xfffff80048df0000 flags=0x1 extra=-3；smem_va=0xffff89f0b5400000 raw=0x200000 ver=0x27d host_states=[0,0,1,0,...]；phys=0x80900000 table=0x48e106d0 state=3；h2[1c]=0x80；**s8sz=0x15c000 flags=0x7**；hits=0/0/0。
- **分析**：phase1 SCAN 从 START=0xA4000 起，chunk=0x8000 首个边界 flush 在 **0xAC000**（cnt=3）成功；随后在读取 [0xAC000,0xB4000) 或第二个边界 flush 前复位。**说明 [0xA4000,0xAC000) 可读，故障点在 [0xAC000,0xB4000) 内**（与 AUD47 按时间的推算 ~0xB8xxx 大致吻合）。不是 stop/teardown 竞态（本轮根本没有 phase2 hook，且 ~5s 内就崩）。
- **AUD51 已构建/部署**：`/private/tmp/patch_qcsubsys_aud51.py` = aud50 改名；编译 `AUD51_CAP=0x8000 AUD51_START=0xac000 AUD51_CHUNK=0x400 AUD51_SHIFT=3`（1KB chunk，32 个 chunk，~4s）；产物 `qcsubsys8350_aud51.sys` md5 **72af6dae542d8b34028d1a99078784d2**（unsigned b053efb0477eaf82c3c11a77bfe86421）；布局 SCAN 0x57934(235 instr/0x3ac)、FLUSH 0x57ce0、STUB_E 0x57d74、FAKE 0x57eb0、end 0x57ec4；S_LATE 未 hook。probe `177e5e98e811a2d29e10a382dfb0c700`，cmd `5de224f83475450e318422c03fa112b3`，preaud51 `91f2ee68c42971883b68b0c832223769`；scripts `/private/tmp/deploy_pre51.sh` `/private/tmp/deploy_aud51.sh` `/private/tmp/pull_aud51.sh`。preaud51 10:04:21 BOOT_SENT。

## §193 AUD51 真机（1KB 粒度细扫 [0xAC000,0xB4000)）：快照到 p09 **cnt=13 prog=0xAEC00** 后复位 → 故障进一步收窄到 **[0xAEC00,0xB4000)**；AUD52 跳过该小段扫描剩余 [0xB4000,0x200000)（2026-12-17 10:11）

- **启动**：preaud51 首次 10:04:21 早退 t=60s（Stage3 无新 boot、cmd 留在 OdinQueue）；fsck ESP 后重试第 2 次 10:05:27→10:07:14（t=107s 成功）。deploy_aud51 10:07:23 AUD9 首次 t=60s 早退（cmd 未消费）；fsck 后重试 10:08:30→10:10:08（t=98s，Stage3 9:51:27.98 执行 000-aud51.cmd，driver 72af6dae… 校验通过）。
- **Probe**：S0 10:09:40.669（设备钟已≈host）→ S4 10:09:42.843 → S5 Enable OK elapsed=3.31s prob=0 10:09:46.156 → P0 零 → HB j=0/25/50/75 → trace 从 P58 10:09:47.968 cnt=3 prog=0xac400 起逐 KB 记录到 P78 10:09:49.042 cnt=10 prog=0xae000；tracep 共 10 张（p00..p09）。
- **快照解码**：p01 cnt3 0xac400；p02 cnt4 0xac800；p03 cnt5 0xacc00；p04 cnt6 0xad000；p05 cnt8 0xad800；p06 cnt9 0xadc00；p07 cnt10 0xae000；p08 cnt12 0xae800；**p09 cnt13 0xaec00 done=0**。全部 D01–D08 一致：smem_va=0xffffbdf1dec00000 raw=0x200000 ver=0x27d，host_states=[0,0,1,0,...]，phys=0x80900000 state=3，h2[1c]=0x80，**s8sz=0x8000**，flags=0x7，hits 0/0/0。
- **结论**：[0xAC000,0xAEC00+3] 可读（即到 0xAEBFC）；随后在 [0xAEC00,0xB4000) 内复位（probe SaveBin 可能滞后 1–2 chunk，实际故障点可能在 [0xAEC00,0xB0000] 附近）。无 dump；system 复位后 return recovery ~18s。
- **AUD52 已构建/部署**：`/private/tmp/patch_qcsubsys_aud52.py` = aud51 改名；编译 `AUD52_CAP=0x14c000 AUD52_START=0xb4000 AUD52_CHUNK=0x4000 AUD52_SHIFT=5` → 跳过 [0xAEC00,0xB4000) 故障小段，扫 [0xB4000,0x200000)（16KB chunk，~4s），验证剩余 1.56MB 可读性并寻找 master-kernel/slave-ke/sleepsta 命中；产物 `qcsubsys8350_aud52.sys` md5 **fe348b08b05c47e8e64b8b37effda548**（unsigned 5ed7279bb917042ad9b8d8863a7a0db8）；capstone 核对 START=0xb4000、CAP=0x14c000、chunk=0x4000、lsr #5、S_LATE 原样 `2a0003f3`。probe md5 53789e8d9009b4e6b6b033ddabcb1537；cmd 95c95c4631aa2fe96458bac4a8ae2da5；preaud52 c6a7ea2e62081477bf5f50d6409ce949；scripts deploy_pre52/deploy_aud52/pull_aud52。preaud52 10:11:00 BOOT_SENT。

## §194 AUD52 真机第 1 次：SCAN 未开始即复位（无 magic，仅 HB 到 j=50）→ 判为偶发不稳定，重走 preaud52 重试（2026-12-17 10:15）

- **启动**：preaud52 首次 10:11:00 早退 t=60s；fsck 后第 2 次 10:12:06→10:13:52（t=106s 成功，Queue 空）。deploy_aud52 10:14:00 BOOT_SENT → recovery 10:15:35（t=96s；Stage3 9:52:41 执行 000-aud52.cmd，driver fe348b08… 校验通过，Queue 空 cmd 已消费）。
- **结果**：probe S0 09:52:53.762 → S4 09:52:55.724 → S5 Enable OK elapsed=3.09s prob=0 09:52:58.824 → P0 零（09:52:59.161）→ HB j=0/25/50（到 09:53:00.000）→ 无后续日志；tracep 仅 p00（全零/无 magic）。即 STUB_E SCAN 的 F1 尚未写入（连 magic 0x4321 都没有），系统在 Enable 后 ~1.2-2s 内复位。与 AUD41/45 的“Enable 后 <2s 复位 TRACE 全零”同类，判为偶发/早期复位（非 SMEM 扫描所致）。
- **处置**：fsck ESP 后 10:15:58 重新启动 preaud52（no-aud），随后重新部署并重试 AUD52（同样 driver/roundAUD52 文件）。

## §195 AUD52 真机第 2 次：SCAN 仍未捕捉到任何 flush（无 magic，2/2 一致）→ 坏区疑延伸至 [0xB4000,0xB8000) 及以后（2026-12-17 10:22）

- **启动**：deploy_aud52 首次 10:20:10 t=60s 早退（Stage3 无新 RUN、cmd 仍在 Queue）；fsck ESP 后重试 `fastboot boot AUD9` 10:21:17→10:22:51（t=94s；Stage3 9:54:08 执行 000-aud52.cmd，driver fe348b08… 校验通过，Queue 空）。
- **结果**：probe S0 09:54:20.7 → S4 09:54:23.115 → S5 Enable OK elapsed=3.72s 09:54:26.845 → P0 零 → HB j=0/25/50/75（09:54:28.499）→ 无后续日志；tracep 仅 p00（全零/无 magic）。
- **分析**：AUD52 两次尝试（10:14→10:15:35 与 10:21:17→10:22:51）均未出现 TRACE F1 magic → 扫描从 0xB4000 开始后第一个 16KB? 实际 chunk=0x4000 不对，AUD52 CHUNK=0x4000（16KB）但 probe 轮询间隔下若在首个 chunk 内崩溃，F1 写入（SCAN 前）后微秒级即崩且 registry hive 未刷盘→ prope 轮不上。故判断 [0xB4000,0xB8400) 起即故障（或坏区延续覆盖 0xB4000+）。结合 AUD49–51：可读区确认至 [0xAEC00,0xAEC00+0x400) flush；故障区可能从 0xAEC00 一直延伸 ≥0xB8000。
- **待决**：坏区边界到底多长？建议 AUD53 探测末端可读性（例如 START=0x100000 或 0x180000 小窗）或转向 ADSP 上电/SMP2P 路线（根因 audio blocker：ADSP 载入未执行、host_state=1、qcglink open -3）。

## §196 AUD53 真机（RPMh 投票新方向首轮）：AUD38 fake-PEP 稳定跑完，但 odinrpmh 服务运行期新建未被 SCM 识别（1060）→ 驱动未加载、DUMP/VOTE 全未执行（2026-12-17 10:43）

- **启动**：preaud53 首次 10:32:07 早退 t=60s（cmd 未消费）；fsck 后 10:33:49→10:34:50 t=55s 早退、10:34:54→10:35:59 t=63s 早退；再 fsck 后 `retry_pre53.sh` 10:36:40→10:37:47 t=67s 早退，10:37:53→10:39:40 t=107s 成功（Queue 空、status done 9:54:42）。
- **deploy_aud53**：10:39:49 BOOT_SENT（AUD9 镜像，ESP 文件 md5 校验通过：drv c6070662、rpmh 17063686、ps1 79786746、cmd 68e57a5e）→ 10:43:10 recovery（t=201s，无硬复位/无 minidump，AUD38 驱动稳定）。
- **Probe**：S0 10:40:59.743 → S5 Enable OK（qcsubsys）→ 20s timer expiry prob=43/Stopped；monitor 40s 全程正常写出 step_monitor.txt/trace.txt，S10 10:42:34.991 end prob=43。
- **关键失败**：status.txt 记录 6 条 `reg add Services\odinrpmh` 均“操作成功完成”，但紧随的 `sc start odinrpmh` 报 `[SC] StartService: OpenService 失败 1060: 指定的服务未安装`，`sc query` 同 1060；`C:\Windows\System32\drivers\odinrpmh.sys` 已正确复制（11,736B）。结果 probe 中 `K DUMP OPEN_ERR2` / `K VOTE_30010 OPEN_ERR2` / `K FINAL OPEN_ERR2`（CreateFile `\\.\OdinRpmh` 失败，err=2），DUMP/VOTE 全未执行。系统正常 shutdown 返回 recovery，SYSTEM hive 更新为 918b9b34…，hivexget 证实 `ControlSet001\Services\odinrpmh` 键已写入（Type=1 Start=3 ErrorControl=0 ImagePath=REG_EXPAND_SZ `System32\drivers\odinrpmh.sys` DisplayName）。
- **原因判断**：Windows SCM 对运行期由 reg.exe 外部新建的 Services 子键存在异步刷新窗口，紧接着 `sc start` 看不到新服务；下次启动 SCM 才会加载该键。
- **AUD54 准备**：`roundAUD54` 文件由 AUD53 克隆（aud54_probe.ps1 md5 7f230066b4de2ef831f8001ac12ce580、000-aud54.cmd a2265170d9f4fcd41c358677f43ec16f、000-preaud54.cmd 9b425f229f325fcd3f5b831bdeaec1db）。preaud54 新增在重启前预注册 `Services\odinrpmh` 的 5 个值（Type/Start/ErrorControl/ImagePath/DisplayName），确保下一轮启动时 SCM 已载入该服务；deploy_pre54 已发出（10:43:xx）。其余（DUMP op 0x80002010、VOTE op 0x80002014、地址 mx.lvl=0x30010 data 0x180、lcx.lvl=0x30030 data 0x180、xo.lvl=0x300b0 data 0x3）沿用 AUD53。

## §197 AUD54 真机（odinrpmh 服务 RUNNING、RSC DUMP + 3 次 TCS VOTE 全成功）：发现投票资源/数值两处错误 → AUD55 修正为 lcx.lvl(0x30030)=6、lmx.lvl(0x30040)=5、xo.lvl(0x300b0)=3（2026-12-17 10:52）

- **启动**：preaud54 10:43:45 BOOT_SENT → 10:45:26 recovery t=102s（Queue 空、status 9 条 reg add 全成功）。deploy_aud54 10:45:39 → 10:49:14 recovery t=216s（AUD38 驱动稳定，无硬复位）。
- **odinrpmh 服务**：preaud54 预写 `Services\odinrpmh` 后，SCM 启动时加载成功；`sc start odinrpmh` / `sc query` 显示 `TYPE: 1 KERNEL_DRIVER STATE: 4 RUNNING`、WIN32_EXIT_CODE=0，驱动成功执行 DriverEntry 建立 `\Device\OdinRpmh`。
- **RSC DUMP（MAP_VA=0xFFFFEE86F4228000）**：RSC_SOLVER=0x04010100，RSC_CFG=0x800C8104（MAXTCS2=8，NCPT=16），IRQ_EN=0x1，IRQ_ST=0；T0_WFC=0 T0_CTRL=0 T0_STAT=1 T0_EN=0 T0_C0_MSGID=0x10108 T0_C0_ADDR=0x40D00 T0_C0_DATA=0x370 T0_C0_STS=0；T1_WFC=7 T1_CTRL=0x01010000 T1_STAT=1 T1_EN=7 T1_C0_MSGID=0x10108 T1_C0_ADDR=0x42600 T1_C0_DATA=0x708 T1_C0_STS=0x10101（UEFI 遗留）。硬件布局/映射正确。
- **VOTE 结果**：三次均选 TCS0（en=0, stat=1）；V_SYNCOK=1、V_DONE=1、V_ITERS=1（首轮即完成）、V_STS=0x00010101（ISSUED bit8 + COMPL bit16 + bit0）、V_CTRL=0x01010000、V_STAT=1、V_EN=1、V_IRQST=0、VOTE_RET=0。证明 odinrpmh 的 TCS 编程/触发序列有效且命令被 RSC 接受。
- **关键离线核对（发现 AUD54 投票参数错误）**：
  1. 重新核对 DT：`qcom,lpass@17300000` 的 `vdd_cx-supply=<0xba>`（pm8350_l8_level，rpmh-regulator-lcxlvl，resource `lcx.lvl`），**`vdd_mx-supply=<0xbb>`（pm8350_l4_level，rpmh-regulator-lmxlvl，resource `lmx.lvl`）**；并非 `mx.lvl`。phandle 0xbb 在 dts 第 827 行为 pm8350_l4_level。
  2. 下载 LineageOS sm8350 `drivers/regulator/rpmh-regulator.c`（ARC 驱动）核对：ARC 资源 vote 的 `cmd.data` 是 **ARC hlvl selector 索引**，`rpmh_regulator_arc_list_voltage()` 返回 cmd_db aux 数据映射的 vlvl 值，regulator 框架按 `min_uV=0x180` 选最小满足的 selector：lcx.lvl aux=[0,0x10,0x40,0x80,0xc0,0x100,0x180] → **selector 6**；lmx.lvl aux=[0,0x10,0x80,0xc0,0x100,0x180] → **selector 5**。TWRP debugfs `/sys/kernel/debug/cmd_db` 再次确认：lcx.lvl@0x30030、lmx.lvl@0x30040、xo.lvl@0x300b0（clk-rpmh `DEFINE_CLK_RPMH_ARC(lahaina, bi_tcxo, ..., "xo.lvl", 0x3, 2)` 直接发 data=0x3，不是 selector）。
  3. AUD54 实际发送 `0x30010=0x180`（mx.lvl 错资源）、`0x30030=0x180`（lcx 数据应为 6）、`0x300b0=3`（正确），所以 LPI CX/MX 电源轨并未抬高，ADSP 仍 20s timer expiry prob=43、ENUM ADSP=False、OPEN GLINK/QSM=ERR2。
- **AUD55 文件**：roundAUD55（probe 投票列表改为 `@(@(0x30030,6),@(0x30040,5),@(0x300b0,3))`）：aud55_probe.ps1 md5 f297c606c49aebe8d7612c6e68897fa7；000-aud55.cmd md5 802e278241074fb3abad91c2a4d2c783；000-preaud55.cmd md5 5c5bed291ab6efef17c53edde16e20e3；deploy_pre55 已发出（10:52）。

## §198 AUD55 真机（重大突破：ADSP 真正启动！修正 RPMh 投票后 prob=0 持续，qcsubsys 走出 WAIT_FOR_SMP2P_BOTH，事件 0x10/0x11 到达）

- **启动**：preaud55 10:52:09 BOOT_SENT → 10:53:52 recovery t=105s（成功，Queue 空）。deploy_aud55 10:54:02 BOOT_SENT → 10:57:34 recovery t=213s（AUD38 fake-PEP 驱动稳定无硬复位；ESP 文件 md5 校验通过：drv c6070662、rpmh 17063686、ps1 f297c606、cmd 802e2782）。
- **Probe 流程**：S3 baseline prob=22 → R0 DUMP + 三次 VOTE（`lcx.lvl@0x30030=6`、`lmx.lvl@0x30040=5`、`xo.lvl@0x300b0=3`；三次 VOTE_RET=0）→ S4 10:55:15.132 Enable qcsubsys（AUD38）→ **S5 10:55:19.272 Enable OK elapsed=4.14s prob=0**。
- **关键变化**：prob 保持 **0** 贯穿 38s fastpoll（HB 正常）与 40s monitor（t=0..36s 全部 prob=0），S10 end prob=0；`qcsubsys=Running`（不再 20s timer expiry/Stopped）；`OPEN[SUBSYS=OK GLINK=ERR2 QSM=ERR2 PIL=OK]`；`ENUM[ADSP=False ADCM=False AUCD=False]`；SVC: qcsubsys/qcpdsr/QCIPC_ROUTER/qcPILC/qcadsprpc/QCRPEN/qcGLINK=Running，qcadcm/qcaucd/qcaudminiport_Base=ABS。
- **TRACE 证据（AUD38 驱动 hooks，对比 AUD54）**：`FINAL len=3328 s1=00000001,00000000 s2f=ad382368 s8sz=fffffffa`；FVALS afterEnable 大量更新（FE06=1、FE08=fffffffa、FE09…、FE18=0x11 等）。
  - slot 06 E06 wait1 返回 **w0=1**（AUD54 为 0）；slot 08 E08 slave-kernel resolve 返回 **-6**（AUD55，不同失败码）；slot 10/11 E0A/E0B wait2 **w0=1**；slot 12 E0C wait3；slot 24 count=7 last event=0x11；slot 27 E1B；slot 30 **E1E SendEv11 0x15f60**。
  - ring 状态机：seq45 state `0x20001`（WAIT_FOR_SMP2P_BOTH）event 0xf → **seq46 EventPost event=0x10** → seq47 transition state `0x2000c` → **seq48 EventPost event=0x11** → seq49 state `0x10001` event 0x11 → seq50–61 状态机继续推进；**无 event 0x49/0x4f timer expiry**（AUD54 seq45 后直接走 timeout 路径，monitor thread 退出）。
  - 事件 0x10/0x11 对应 `DEVICE_EVENT_SMP2P_ERR_HDL_RDY` / `SMP2P_PWR_CLK_RDY`，由 ADSP 固件写出 SMP2P 后触发 → **证明 ADSP 固件真正运行**。
- **结论**：音频最核心阻塞（ADSP 未上电/未执行）已解决；根因是 Windows 假 PEP/odinpep 未做 Linux pil-tz 的 proxy vote，odinrpmh 用 RPMh TCS 发三票（lcx selector 6 / lmx selector 5 / xo 3）即可。仍待解：`ENUM\ADSP/ADCM/AUCD` 设备节点未出现、`\\.\GLINK`/`\\.\QSM` 仍 ERR2。
- **产物**：`out/umdtest/roundAUD55/`：aud55_probe.ps1 md5 `f297c606c49aebe8d7612c6e68897fa7`、000-aud55.cmd `802e278241074fb3abad91c2a4d2c783`、000-preaud55.cmd `5c5bed291ab6efef17c53edde16e20e3`；结果在 `out/umdtest/roundAUD55/out/`（含 TRACE_final.bin、step_enable/monitor、tracep p00..p02）；SYSTEM 备份 `/private/tmp/SYSTEM.aud55post`；解码 `/private/tmp/dec_aud55.txt`（脚本 `/private/tmp/decode_aud38.py`）。下一轮 AUD56：音频子设备枚举/GLINK/QSM 就绪条件排查 + 安装 ADCM/UCD/AUD 驱动链。

## §199 AUD56 真机（实例键根镜像未生效）+ 逆向修正 ENUMERATE_CHILDREN handler

- **部署/运行**：`run_pre56.sh` 11:05:57 BOOT_SENT；AUD56 于 11:08:03 首次 boot，probe 11:08:17→11:12:33 完整运行（`enable rc=0`、`AUD56 endProb=0`），recovery 11:13:07 dt=240s。证据 `out/umdtest/roundAUD56/out/`、`/private/tmp/SYSTEM.aud56post`、`/private/tmp/OdinStage3.aud56.log`。
- **R0a MIRROR 成功**：Desktop fromDP=196 fromCls=16，PDInfo=196/11，Resources=196/1，Mappings=196/153；`INSTROOT subs=[Desktop,Device Parameters,LogConf,Mappings,PDInfo,Properties,Resources]`；Desktop\0 `_HID=QCOM1A0F Name=SLM1 UID=0 Type=29`；Desktop\1 `_HID=QCOM1A22 Name=ADCM UID=0 Type=29`。
- **结果仍失败**：Enable OK 4.92s probNow=0；80s monitor 全程 `ENUM[ADSP=False ADCM=False AUCD=False]`、`ENUMDEVS ADSP=ABS ADCM=ABS AUCD=ABS`、`MEDIA` 无设备；SVC: qcsubsys/qcpdsr/QCIPC_ROUTER/qcPILC/qcadsprpc/QCRPEN/qcGLINK=Running，qcadcm/qcaucd/qcaudminiport_Base=ABS；`OPEN SUBSYS=OK GLINK=ERR2 QSM=ERR2 PIL=OK`。TRACE_final.bin 与 AUD55 完全一致：seq=61 idxA=54，slot21 c=52、slot22 c=54 last=(0x10016 IDLE,0x2 EXIT,0x40001,0x40001)。实例键根 mirror 未改变任何行为，仍 CHILDREN_NOTFOUND。
- **逆向修正（重要）**：从原版 `drivers/zeta/components/QC8350/Platform/PLATFORM.SOC_QC8350.BASE/Source/Drivers/Subsystems/qcsubsys8350.sys` 正确提取 state/event 名字表（id(u64)+name_ptr(u64)，.text rva 0x1000/off 0x400，.rdata rva 0x58000/off 0x56800，.data rva 0x65000/off 0x63800，PAGE rva 0x70000/off 0x6d000）：
  - `0x10004 = DEVICE_STATE_ENUMERATE_CHILDREN`，`0x10005 = DEVICE_STATE_UNLOAD_IMAGE`。此前把 `0x1400bf9b0` 当 ENUMERATE_CHILDREN 是错的：它是 UNLOAD_IMAGE handler（返回 w22=0x27/0x26/0x25/0x1b = UNLOAD_IMAGE_DONE/IMAGE_NOT_LOADED/UNLOAD_IMAGE_FAILED/INTERNAL_ERROR），所调 `0x14008d2b8` 与子设备枚举无关。
  - **真正 ENUMERATE_CHILDREN handler = `0x1400bc500`**（state descriptor .data rva 0x65ca8/0x68430）：`x24=x0`，typed context 0x65000+0x330 (SUBSYS_DEVICE_CONTEXT) 存 `[x29+0x18]`；若为 0 返回 0xc000000d；**检查 `[SUBSYS_DEVICE_CONTEXT+0x498]`，若为 0 → `w22=0x14 (DEVICE_EVENT_CHILDREN_NOTFOUND)` 直接结束**；非 0 则调 `0x14007fa38(x0=x24)`，成功 → w22=0x12 CHILDREN_ENUMERATED，失败 → w19=0x1b INTERNAL_ERROR。当前正走 `[ctx+0x498]==0` 路径。
  - `0x1400785e8`（Desktop 子设备解析器，参数 (device, DesktopKeyHandle)）：`0x14001f500(device)` 取 SUBSYS_DMF_DEVICE_CONTEXT(0x2e0) 首 qword；取 SUBSYS_DEVICE_CONTEXT(0x330)；`0x1400788a4-8c0` 调 WdfFunctions+0x68 `WdfCollectionCreate(globals, attrs=&[x29+0x38], out=&[x22+0x498])`；成功则 `0x14007894c-960` 调 `0x1400d4c00(x0=[x29+0x30], x1=DesktopKeyHandle, x2=0x140077050, x3=device)` 遍历子键回调 `0x140077050` 解析（回调在 `0x140077028` 返回 w21 状态）；返回 0 则错误 0xc0000001；随后 `0x1400789e8-a10` 用 WdfFunctions+0x70 查集合 count，若 count==0 则 `0x140078a3c str xzr,[x22+0x498]` 清空并返回 STATUS_NOT_FOUND（0xc0000225 待确认），这也是 `[ctx+0x498]==0` 的直接来源之一；函数末尾返回 w20。
  - `0x140079df0`（Desktop 注册表加载器，被 `0x140073bc8`/`0x1400a2578`/`0x1400af6a8` 调用）：`0x14001f500(device)` 存 `[x26+0x18]`；`0x140090aa8(device,&[x26+8])` 打开注册表键；`0x14007a0e4` 取 x1=[x26+8], x0=[x26+0x18]，w19 决定串 `0x1400e9c88="Desktop"`/`0x1400e9c98="Mobile"`，调 `0x1400d4db0(x0,x1,str)` → `0x1400d3660(parentKey,str)` 调 WdfFunctions+0x728 打开子键返回 WDFKEY 存 `[x26+0x10]`；若 NULL 直接失败（不会调用 0x1400785e8）；非 NULL 则 `0x14007a17c bl 0x1400785e8(x0=x22(device), x1=key)`。
  - `0x140090aa8(device,&out)` → `0x140010078(device,w1=1,out)` → `0x1400d4ea8` → `0x1400d3558(ctx,w1=1,...,out)` 调 **WdfFunctions+0x180 = WdfDeviceOpenRegistryKey(globals, deviceObj, PLUGPLAY_REGKEY_DEVICE=1, DesiredAccess=0x80000000 GENERIC_READ, attrs=0, &out)**，deviceObj 来自 `0x140027d30`。AUD56 已将 Desktop 放入实例键根 `Enum\ACPI\QCOM1A1B\1\Desktop`、`Device Parameters\Desktop`、`Control\Class\{4d36e97d...}\0100\Desktop`，若打开的是实例键根或 Device Parameters 则 Desktop 打开应成功；失败点可能在 (a) `0x140079df0` 未被调用/更早失败；(b) 解析回调 0x140077050 返回错误或 0 child → count==0 清空；(c) `0x140090aa8` 打开键失败（[x26+8]=0）。
  - `0x140010ce8`（接口解析）实为在 SUBSYS_DMF_DEVICE_CONTEXT 接口表查 `{E2EB84C1-4068-4994-A48F-F3AC0D38DC29}`(PIL_TZ) 调 `0x140027728`；属 UNLOAD_IMAGE/接口路径，与子设备枚举不同。
  - typed context typeinfo 对应：0x65278=SUBSYS_DRIVER_CONTEXT(0x290)，0x652c8=SUBSYS_DMF_DEVICE_CONTEXT(0x2e0)，0x65318=SUBSYS_DEVICE_CONTEXT(0x330)，0x652a0/0x653c0 其他。
- **AUD57 已构建（14 个新观测 hook + 修复隐患）**：脚本 `/private/tmp/patch_qcsubsys_aud57.py`（SRC `/private/tmp/qcsubsys8350.patched.unsigned.sys` md5 feb39694…）；输出 `out/umdtest/roundAUD57/qcsubsys8350_aud57.sys` md5 **ca63b265d42cc5c51e660633987a0416**（unsigned md5 4b27ddc85652b1dccc44ed7e2b07288c，size 1009616）；emit 0x57400..0x57614，17 hooks 到 0x57c54，FAKE PEP 0x57cc0，cur 0x57cd4 (< HEX_TABLE 0x57f00)。保留 E15(0x0B5808 返回值)/E16(0x0B5694 state change)/E18(0x024618 EventPost) slots 21/22/24。新增：
  - F01 slot1 `0x0BC6AC ldr x8,[x0,#0x498]` args=[r0(ctx),[x0+0x498],[x29+0x18],0] → ENUMERATE_CHILDREN 检查 ctx+0x498。
  - F02 slot2 `0x0BC71C mov w20,w0` args=[r0(0x14007fa38 返回),[x29+0x18],r24,r22]。
  - F03 slot3 `0x0BC79C mov w22,#0x12` args=[r20,[x29+0x18],0,0]（已修复原先对无效 x0 解引用的危险写法）。
  - F04 slot4 `0x0BC814 mov w0,w19` args=[r19(事件),r20(status),r22,[x29+0x18]]。
  - F05 slot5 `0x0788C4 str w0,[x29,#0x10]` after WdfCollectionCreate args=[r0(status),[x22+0x498],r22,r20]。
  - F06 slot6 `0x078964 uxtb w8,w0` after 0x1400d4c00 args=[r0(结果),[x22+0x498],[x29+0x20],[x29+0x28]]。
  - F07 slot7 `0x078A14 ldr x19,[x22,#0x498]`（仅 count==0 路径到达）args=[[x22+0x498],r22,[x29+0x20],0]。
  - F08 slot8 `0x078B20 mov w0,w20` parser 返回 args=[r20(status),[x22+0x498],r22,r21]。
  - F09 slot9 `0x07707C mov x11,x0` 回调入口 args=[r0,r1,0,0]（count=回调次数）。
  - F0A slot10 `0x077028 mov w0,w21` 回调返回 args=[r21(status),[x26+0],[x26+0x70],[x26+0x78]]。
  - F0B slot11 `0x079E1C mov x22,x0` loader 0x140079df0 入口 args=[r0,r1,r2,0]（count=是否被调用）。
  - F0C slot12 `0x07A0E4 ldr x1,[x26,#8]` before 0x1400d4db0 args=[r19(mode 0=Desktop),[x26+8](parentKey低32),[x26+0x18](dmf ctx低32),[x26+0x10]]。
  - F0D slot13 `0x07A108 str x0,[x26,#0x10]` after 0x1400d4db0 args=[r0(DesktopKey低32),r19,[x26+8],[x26+0x18]]。
  - F0E slot14 `0x07A180 str w0,[x26]` after 0x1400785e8 args=[r0(status),r22,[x26+8],[x26+0x10]]。
  - 新 probe `out/umdtest/roundAUD57/aud57_probe.ps1` md5 `7fbe48c2b63a0af1eca3f1f4aeab868b`（fastpoll 400、monitor 8×3s、step_enable 增加 FVAL 行）；cmd `000-aud57.cmd` md5 `7986dfc14d00042297d853c2bfe3496f`；preaud57 md5 `0176c1cde4ed0c1dfe26964058dc0fcc`。
  - 解码脚本 `/private/tmp/dec_aud57.py`（slots E15/E16/E18/F01–F0E + RingA state 变化 0x500 + Ring9 EventPost 0x900 + header 0x400）。
- **preaud57 误判事件**：`run_pre57.sh` 沿用 85s 阈值，正常 58s 恢复被误判早退并自动重试 2 次；attempt1 已消费 cmd（Stage3 11:13:40 `RUN 000-preaud57.cmd rc=0`）→ 后续空 OdinQueue 启动停在 Windows，11:22 自动回到 recovery。已把 `run_aud57.sh` 改为单次启动、固定等待 210s 后再轮询、不自动重试（防止再次破坏 OdinQueue），并随后发出 AUD57 运行。
- **AUD57 结果判读指引**：F0B count=0 → loader 未调用；F0C/F0D 若 F0D r0=0 → Desktop 子键打开失败；F0E 为 0x1400785e8 返回状态；F05/F06/F07/F09/F0A 显示 count/回调次数/失败点。若 Desktop 解析成功则 F01 w2 非 0、F02/F03/F04 到 CHILDREN_ENUMERATED(0x12) 并出现 Enum\ADSP 设备 → 转 AUD58 安装 qcadcm 链（`out/umdtest/roundAUD57/prep/` 已重签 qcadcm/qcaucd/qcaudminiport）。

## §200 AUD57 真机（Desktop 键打开成功、2 个子键回调均执行但集合仍为 0）+ AUD58 构建

- **部署/运行**：11:22:57 fastboot boot AUD9（AUD58？否，AUD57），Stage3 11:22:02 启动日志（实际设备时间）运行 `000-aud57.cmd`；11:25:45 回到 recovery（dt≈168s）。`run_aud57.sh` 改为单次启动+固定等待 210s 成功。拉取 `out/umdtest/roundAUD57/out/`、`/private/tmp/SYSTEM.aud57post`（md5 5059e2ac…）、`/private/tmp/OdinStage3.aud57.log`。
- **结果（TRACE_final.bin 解码 + FVALS）**：
  - `FF0B` loader `0x140079df0` 入口命中 1 次；`FF0C` mode=0(Desktop)、parentKey=0x587c0208；`FF0D` DesktopKey=**0x587c18c8（非 0，Desktop 子键打开成功）**；`FF0E` 解析器 `0x1400785e8` 返回 **0xC0000225 (STATUS_NOT_FOUND)**。
  - `FF05` WdfCollectionCreate 成功（status=0，collection=**0x585ceb88**）；`FF06` `0x1400d4c00` 返回 **1 (TRUE)**，子键枚举成功；`FF09` 回调 `0x140077050` 入口命中 **2 次**（对应 Desktop\\0、Desktop\\1）；`FF07` 命中 count==0 路径（collection=0x585ceb88），`FF08` 返回 0xC0000225；`FF01` 检查 `ctx+0x498` 时已为 0，`FF04` 事件=0x14 CHILDREN_NOTFOUND。状态机仍 56 ENUMERATE_CHILDREN → 57 RPE_PDR_IN_RESET(CHILDREN_NOTFOUND)，ADSP 运行正常（seq61）。
  - 修正：AUD57 的 `F0A` hook 放在 `0x140077028`，实际是前一个函数的收尾（非 0x140077050 的返回）；0x140077050 正常返回恒为 1（w0=1，0x1400785a0）。该函数在末尾 `0x140078234-0x140078260` 调 `WdfFunctions+0x78`（WdfCollectionAdd?）把对象加入集合；当前两个 child 均未成功加入集合。
- **离线反汇编（解析回调 0x140077050）**：从 0x14007？实际 0x140077050 读取 Desktop 子键值：
  - `0x1400d5540(x0=dmfctx, x1=subkey, x2="DeviceObjectName", x3=&[x26+0xf0], w4=5)` 查询字符串（UNICODE_STRING at x26+0xf0），`ldrh [x26+0xf0]` 为 0 则失败 0x1400783e0。
  - `0x140002870(out=x26+0x100, cch=5, fmt="%S", arg=&x26+0xf0)` 格式化为 ANSI 4 字符设备名（ADCM/SLM1）。
  - `0x140086030(device, buf("ADCM"), "_ADR", out=&[x26+0x18], w4=3)` 之后检查 `cbnz w0 / cbz x24`，失败跳 0x14007835c。
  - 之后 `+0x610/+0x110` 步骤（0x1400775f8-0x140077648）、`0x140086030(..., "_STA", &[x26+0x10])`（失败跳 0x1400782d8）、检查 `[x26+0x68]!=0`（否则 0x1400778f8 提前返回）、`0x1400779d0` `WdfFunctions+0x600`（参数含 `[x26+0x90]=&[ctx+0x498]` 的集合句柄）→ 创建子设备对象并加入集合 → 再查 `_UID`(0x1400d5320)/`_HID`/`DeviceType`/`SupriseRemoval`/`SurpriseRemovePD`/`ChildRemoval`/`WaitForD0Entry`。
  - 常量：0xc000000d=INVALID_PARAMETER、0xc0000008=INVALID_HANDLE、0xc0000034=OBJECT_NAME_NOT_FOUND、0xc000090b、0xc00000a0；`_ADR`/`_STA` 为 ANSI 串（0xba8/0xbb0），`_UID`/`_HID`/`DeviceType`/`SupriseRemoval`/`SurpriseRemovePD`/`ChildRemoval`/`WaitForD0Entry` 为 UTF-16。
  - 实例键现状（SYSTEM.aud56post 检查）：`Desktop\\0` 和 `Desktop\\1` 只有 DeviceObjectName/_HID/_UID(DWORD)/DeviceType(DWORD 29)/SupriseRemoval/ChildRemoval/FriendlyName/SurpriseRemovePD，**无 `_ADR`、无 `_STA`**（与 Surface ext_adsp8350.inf [ADSP_Children] 一致）。
- **AUD58 已构建/发出**：`/private/tmp/patch_qcsubsys_aud58.py` 基于 aud57，移除旧 17 hooks，仅保留 12 个回调分支探针（codes 0x001-0x00C）：0x07748C(DeviceObjectName 后)、0x0775EC(_ADR 后)、0x077644(+0x610/+0x110 后)、0x07773C(_STA 后)、0x0777B8(STA 分支)、0x077880(STA 子解析后)、0x077A14(+0x600 后)、0x078264(+0x78 后)、0x07835C(_ADR 失败标签)、0x0783E0(DeviceObjectName 失败标签)、0x0782D8(STA 失败标签)、0x0778F8(STA=0 早退)。输出 `out/umdtest/roundAUD58/qcsubsys8350_aud58.sys` md5 **29e4bd440737c547ccf4ea2115d6810c**（unsigned b9fbd2e8…，1006080B；FAKE PEP 0x57ad0 保持）；probe `1b4580cebf851ac4093b2af25fba9a61`，cmd `1c0eb5b30ada944621c99e7a3b6d2517`；run_aud58.sh 调用中。


## §201 AUD58 判读 + AUD59 真机（SSDT_AUDIO v6 加回 SLM1/ADCM/AUCD/QCRT 子设备 → 回调走通到 +0x78，1 个子设备进集合；PnP 仍未见子设备）

- **AUD58 判读（补拉：11:30:12–11:31:09 运行，11:25:53 cmd 启动）**：`out/umdtest/roundAUD58/out/TRACE_final.bin` 12 槽解码：001 DeviceObjectName 后 c=2 r0=0；002 _ADR 后 c=1 r0=0xC0000034（ANSI 名 "SLM1"）；009 _ADR 失败标签 c=1 r0=0xC0000034；其余槽 0。结论：qcsubsys 回调按 DeviceObjectName 格式化名字后向 ACPI 求值 `_ADR`，SSDT_AUDIO v5 的 ADSA 下没有 SLM1/ADCM 子设备 → OBJECT_NAME_NOT_FOUND 提前退出。
- **改动**：`Silicium-ACPI/Platforms/Xiaomi/odin/SSDT_AUDIO.asl` v5 → v6（v5 备份 `/private/tmp/SSDT_AUDIO.v5.asl/.aml`）：在 ADSA 下按厂商 DSDT 原样补子设备 `SLM1`(_ADR 0,_CCA 0,_CRS,_STA 0x0F)、`ADCM`(_ADR 1,_SUB,_STA 0x0F,CHLD "ADCM\\QCOM1AC1"，内含 `AUCD`(_ADR 0,_SUB,_STA,_CRS,CHLD "AUCD\\QCOM1A29"，内含 `QCRT`(_ADR 0,_STA 0x0F)))；未带 `_DEP`（单变量）。`iasl -ve` 628 B、0 错 0 警；`./build-uefi.sh DEBUG` 14 s → `out/uefi-odin-woa-DEBUG.img` md5 `2af5b5574cafa9995c00e46bc778b94f`（FVMAIN.Fv 确认 SLM1/ADCM/AUCD/QCRT 均在）；复制为 `out/umdtest/roundAUD59/uefi-odin-woa-AUD59.img`。
- **AUD59 部署/运行**：`roundAUD59/` = 同 AUD58 的 `qcsubsys8350_aud59.sys`（md5 `29e4bd440737c547ccf4ea2115d6810c`，12 槽探针不变）+ `aud59_probe.ps1`(md5 `32821071adaf06a6eb4146025d18cf5f`) + `000-aud59.cmd`(md5 `7e6159f67b196ddd43e68b275b4326cd`) + 新 UEFI 镜像；16:41:38 BOOT_SENT → 16:45:08 recovery（dt=210s，正常）。
- **AUD59 结果（TRACE_final.bin 12 槽）**：001 c=2 r0=0；002 c=2 r0=0（_ADR 成功，末次名 "ADCM"）；003 c=2 r0=0；004 c=2 r0=0；005 c=2 r0=0；006 c=2 (STA=0xF)；007(+0x600) c=2 r0=0；008(+0x78) **c=1 r0=0** → 成功加入 1 个对象到集合；009–00C 仍 0。`Enable OK 4.17s`、prob=0 全程，系统稳定。
- **未变**：`ENUM[ADSP=False ADCM=False AUCD=False]`，`ACPI[1A22/1AC1/1A29=False]`。仅 1 个子键走到 +0x78（另一个在 +0x600 之后、+0x78 之前退出）；且集合有 1 项但 PnP 仍未出现子设备。
- **下一步 AUD60**：在 0x140077ad8–0x140078264 之间的查询点（0x1400d5320、0x1400d5540、0x140009740、blr x8 @0x140077ff4/0x140078214 等）加状态探针，找第 2 个子键的失败/退出点；再看外层的子设备上报路径为何集合有 1 项仍无 Enum。


## §202 AUD60 真机（突破：qcsubsys 子设备枚举完全成功，Enum\ADSA 出现 SLM1/ADCM 两个 PDO）

- **部署/运行**：`out/umdtest/roundAUD60/`：`qcsubsys8350_aud60.sys` md5 `f1726e41f0f22a0c6d8ca8a2864aff42`（unsigned `3a5fc3948be3aa10851bed8fdf1da815`，1006080B，CAVE 0x57400..0x57D34，18 个钩子 code 0x001–0x012，保留 FAKE PEP），`aud60_probe.ps1` md5 `4779415490e72949ac40917bde61523f`，`000-aud60.cmd` md5 `3e6acfeafec794351c485d145e23c1a7`，`uefi-odin-woa-AUD60.img`（= AUD59 新 UEFI，含 SSDT_AUDIO v6，md5 `2af5b5574cafa9995c00e46bc778b94f`）。21:16:54 BOOT_SENT → 21:20:24 recovery（dt=210s，正常）。结果在 `out/umdtest/roundAUD60/out/`。
- **18 槽 TRACE 解码**（`/private/tmp/patch_qcsubsys_aud60.py`、`/private/tmp/dec_aud60.py`）：
  - H01 slot1 `0x78264` WdfCollectionAdd 后：c=2，r0=0，name=`ADCM`（两个 child 均加入集合成功）。
  - H02 slot2 `0x77508` 失败汇聚点：c=0（无子键失败退出）。
  - H03–H08：`_UID`、`_HID`、DeviceType(0x1d)、SupriseRemoval(1)、SurpriseRemovePD、`0x9740` copy、GUID 转换、ChildRemoval(1) 均 c=2、r0=0。
  - H0B slot11 `WaitForD0Entry`：c=2、r0=`0xc0000034`（实例键缺失但非致命，继续）。
  - J01 slot12 `0xBC71C` handler 返回：c=1、r0=**0 SUCCESS** → 子设备枚举回调成功完成（CHILDREN_ENUMERATED）。
  - J02/J03 slot13/14：集合取项 c=2，item=`0x7e250e08`、count=2、index=1，`0x140080038` 返回 0 成功。
  - J04 slot15：parent typed context 获取 c=2 r0=0x7e5c3330；J05 slot16：取 child list handle c=2 r0=0x7e9081b8；J06 slot17：WdfFunctions+0x48（ChildListAddOrUpdate）c=2、r0=**0 成功**、`_ADR`=1（ADCM）；J07 slot18：`EvtChildListCreateDevice`(0x140080420) 入口 c=1（参数 x1/x2 因 stub 寄存器覆盖不可靠，仅 x0=0x7e9081b8 可信）。
  - 说明：注册表 TRACE 只在 PASSIVE 且 changed!=0 时 flush，计数快照可能略滞后；上述以最终 SYSTEM/Enum 结果为准。
- **重大突破（SYSTEM.aud60post 实查）**：`ControlSet001\Enum\ADSA` 总线键出现，内含两个子设备 PDO：
  - `Enum\ADSA\VEN_QCOM&DEV_1A0F&SUBSYS_MTP08350\3&3064a92&0&0`：DeviceDesc=`AMSS_Child00`、LocationInformation=`AMSS Bus 0`、UINumber=0、Address=0、ConfigFlags=**64 (0x40)**；HardwareID(REG_MULTI_SZ)=`ADSA\VEN_QCOM&DEV_1A0F&SUBSYS_MTP08350` / `ADSA\VEN_QCOM&DEV_1A0F` / `ADSA\QCOM1A0F`；CompatibleIDs=`*QCOM1A0F`；**无 Service/Driver 值**。
  - `Enum\ADSA\VEN_QCOM&DEV_1A22&SUBSYS_MTP08350\3&3064a92&0&0`：DeviceDesc=`AMSS_Child01`、LocationInformation=`AMSS Bus 0`、UINumber=1、Address=1、ConfigFlags=**64**；HardwareID=`ADSA\VEN_QCOM&DEV_1A22&SUBSYS_MTP08350` / `ADSA\VEN_QCOM&DEV_1A22` / `ADSA\QCOM1A22`；CompatibleIDs=`*QCOM1A22`；**无 Service/Driver 值**。
  - `Enum\ADSP` 不存在；`Enum\ACPI\QCOM1A0F/1A22/1AC1/1A29` 均不存在（ACPI QCOM1A1B 实例仍为 `ACPI\QCOM1A1B\1`）。
- **结论**：qcsubsys 的子设备枚举链路已完全打通（SLM1 + ADCM 两个 PDO 已由 ADSA 总线创建）；之前 probe 检查的 `Enum\ADSP` / `Enum\ADCM` / `Enum\AUCD` 路径/名称不对。当前阻塞转为**两个 PDO 尚无匹配驱动**（ConfigFlags=0x40，预期 problem 28），因为音频 INF 的 model ID 是 Duo2 的 `ADSP\QCOM1A22` / `ADCM\QCOM1AC1` / `AUCD\QCOM1A29`，而 Odin 枚举出的前缀为 `ADSA` 且 SUBSYS=`MTP08350`。
- **下一步 AUD61**：适配音频 INF/离线绑定 qcadcm（model → `ADSA\VEN_QCOM&DEV_1A22&SUBSYS_MTP08350` / `ADSA\QCOM1A22`），安装 qcadcm8350.sys + HKR 注册项（`/private/tmp/audio_reg_spec.json`），验证 qcadcm 加载及子设备链（AUCD/QCRT）出现；逐级再做 qcaucd/qcaudminiport/ext_codec/ext_acdb。


## §203 AUD61 真机（qcadcm 成功加载 Running/prob=0，并枚举出 Enum\ADCM\VEN_QCOM&DEV_1AC1&SUBSYS_MTP08350\4&2e3a314d&0&0）

- **构建/部署**：`/private/tmp/aud61_mkhive.py` 基于 `SYSTEM.aud60post` 生成 `/private/tmp/SYSTEM.aud61`（md5 `9c7eb7d343a8fc761d95500060d063cb`，25,399,296B）：写入 qcadcm HKR 25 条 + ext_acdb ACSPReg 21 条到 ADCM 实例 `Device Parameters` 与类键 `{4d36e97d...}\0102`；建 `Services\qcadcm`（Start=3/ErrorControl=1/ImagePath `qcadcm8350.sys`/Parameters\Wdf 1.33/1/33）；建类键 `0102`（DriverDesc/InfPath `qcadcm8350.inf`/InfSection `ADCM_Device.NTARM64`/MatchingDeviceId `ADSA\VEN_QCOM&DEV_1A22&SUBSYS_MTP08350`/Class System）；绑定 `Enum\ADSA\VEN_QCOM&DEV_1A22&SUBSYS_MTP08350\3&3064a92&0&0`（Service=`qcadcm`/Driver=`...\0102`/ConfigFlags=1 延迟启用/Class System/ClassGUID/Mfg/DeviceDesc/FriendlyName）；重置 `ACPI\QCOM1A1B\1` ConfigFlags=1/EarlyAttempts=0/RebootAtSec=0，`Services\qcsubsys` Start=3。
- **测试包** `out/umdtest/roundAUD61/`：`aud61_probe.ps1`（md5 `e03df2baf6908ba05656aa83fe57d5c3`，Enable qcsubsys→Enable qcadcm PDO→24×2s 监控 Enum\ADSA/ADSP/ADCM/AUCD、服务、IF、ADF/FVALS）、`000-aud61.cmd`（md5 `90b5e2d6184412093f81b991794a132f`，复制 qcadcm/qcaucd/qcaudminiport sys 与 acdb_cal.acdb/workspaceFile.qwsp/ADCMResources.bin/ACDResources.bin/fai*.pmd 到 drivers，reg query，probe，watchdog 300s，结束后 `shutdown /r /f /t 5`）；驱动/资源文件同 AUD59/AUD60（qcsubsys8350.sys md5 `f1726e41f0f22a0c6d8ca8a2864aff42`，odinrpmh `170636860b38cab866ead925e6e99b5a`，qcadcm `470f95cfa6253147f5cc3b59220aa850`，qcaucd `0a6c3fff59bb844a1fb9497d3eb38b6f`，qcaudminiport `371b2c0c84578da33180b598f7314cba`）；UEFI 镜像 `uefi-odin-woa-AUD61.img` md5 `2af5b5574cafa9995c00e46bc778b94f`（=AUD60，SSDT_AUDIO v6）。`/private/tmp/run_aud61.sh`（device SYSTEM md5 校验 `21505276b9282c2f0186331c4dcb6406`→离线改 SYSTEM→推 ESP S:\AUD61→`fastboot boot` 单次→固定 sleep 210→轮询 recovery）。
- **运行**：BOOT_SENT 21:27:15 → RECOVERY 21:31:01，dt=226s，稳定无快速复位，正常回 recovery。输出拉取到 `out/umdtest/roundAUD61/out/`（`status.txt`/`step_enable.txt`/`step_monitor.txt`/`trace.txt` 等）；`SYSTEM.aud61post`、`OdinStage3.aud61.log` 已保存。
- **关键结果**：
  - `ADSA before model-enable`：`SLM1 pr=28 svc= cfg=64`；`ADCM pr=22 svc=qcadcm cfg=1 drv={4d36e97d...}\0102`（离线绑定生效，problem 22 = 已禁用）。
  - `Enable ADCM OK 3.49s`；`sc query qcadcm`：**STATE 4 RUNNING**（STOPPABLE, WIN32_EXIT_CODE=0）；`ADCM_DEV after: prob=0 status=0x0180200A cfgFlags=0` → **qcadcm8350.sys 成功加载并启动 ADCM 设备**（音频驱动链 Level 1 打通）。
  - monitor t=0..46s（24 次×2s）：`ENUM[ADSP=False ADCM=True AUCD=False]`；服务 `qcsubsys/qcpdsr/QCIPC_ROUTER/qcPILC/qcadsprpc/QCRPEN/qcGLINK/qcadcm=Running`，`qcaucd=ABS`、`QCAUD=ABS`（尚未安装）；`ENUMDEVS`：`ADSA=[SLM1 pr=28 cfg=64; ADCM pr=0 svc=qcadcm cfg=0 drv=...\0102]`、**`ADCM=[VEN_QCOM&DEV_1AC1&SUBSYS_MTP08350\4&2e3a314d&0&0[pr=28 svc= cfg=64 drv=]]`**、`ADSP=ABS`、`AUCD=ABS`；`MEDIA` 无设备。
  - `SYSTEM.aud61post` 复核（enumdump）：`Enum\ADCM\VEN_QCOM&DEV_1AC1&SUBSYS_MTP08350\4&2e3a314d&0&0` 存在，HardwareID=`ADCM\VEN_QCOM&DEV_1AC1&SUBSYS_MTP08350|ADCM\VEN_QCOM&DEV_1AC1|ADCM\QCOM1AC1`（短 ID 含 `ADCM\QCOM1AC1`），CompatibleIDs 空，ConfigFlags=64，无 Service/Driver，DeviceDesc 尚无 —— 即 qcadcm 通过 ACPI `CHLD`（SSDT_AUDIO v6 的 `CHLD "ADCM\\QCOM1AC1"`）成功创建子 PDO。
  - `OPEN[SUBSYS=OK GLINK=ERR2 QSM=ERR2 PIL=OK]`、`IF[GLINK=0: GLINK2=1:\?\ACPI#QCOM1A84#0#{f9d15453...} PIL=1:... RP=1:...]` 与 AUD60 相同；ADF prob=0；qcsubsys/qcpdsr FVALS 正常；无新 WER dump。
- **结论**：音频 Level 1 成功。当前阻塞转为 `Enum\ADCM\...DEV_1AC1...` 子 PDO 尚无匹配驱动（qcaucd），期望模型 `ADCM\QCOM1AC1` 已在 HardwareID 列表第 3 位（匹配 INF model 短 ID）。下一步 **AUD62**：离线安装 qcaucd（服务/WDF 1.33/Media 类键 `0000`/绑定 ADCM 子 PDO ConfigFlags=1 延迟 Enable/注入 AUCDReg_Common 2 条 + ext_codec 37 条 HKR），验证 qcaucd Running 并生成 `Enum\AUCD\...DEV_1A29...`（短 ID `AUCD\QCOM1A29`）PDO。

## §204 AUD62 真机（qcaucd 绑定 → prob=31 / WIN32_EXIT_CODE=1077，EvtDeviceAdd 失败）+ 静态反汇编定位

- **运行**：BOOT_SENT 21:33:29 → RECOVERY 21:37:46，dt=257s；无快速复位。使能顺序：qcsubsys OK 5.27s prob=0 → qcadcm OK 3.26s prob=0 RUNNING（Enum\ADCM PDO 存在 pr=22 cfg=1 svc=qcaucd）→ `Enable AUCD OK 2.52s` 后 `sc query qcaucd` STATE=1 STOPPED WIN32_EXIT_CODE=1077；AUCD dev prob=31 status=0x01802400，`Enum\AUCD` 不存在，MEDIA 无设备，QCAUD ABS。monitor 30×2s 全程 pAucd=31/qcaucd Stopped/ENUM AUCD=False；qcsubsys/qcpdsr/qcadcm Running；OPEN[SUBSYS=OK GLINK=ERR2 QSM=ERR2 PIL=OK]；evtx 无 qcaucd/SCM 错误，setupapi.dev.log 无 qcaucd 记录。Hive 校验通过。
- **关键结论**：qcaucd 驱动被 SCM 加载后立即失败（1077=ERROR_SERVICE_NOT_IN_EXE? 实为 ERROR_INVALID_DATA? 记录原值），PnP 报 CM_PROB_FAILED_START/31；`EvtDriverDeviceAdd` 返回失败导致设备未创建。qcsubsys/qcadcm 本身正常。
- **qcaucd8350.sys 静态反汇编（本轮，IAT 映射 + WDF1.33 函数表）**：
  - WDF 函数表索引（offset=idx*8）：75 WdfDeviceCreate(0x258)、55 WdfDeviceInitSetPnpPowerEventCallbacks(0x1b8)、116 WdfDriverCreate(0x3a0)、124 WdfFdoInitWdmGetPhysicalDevice(0x3e0)、130 WdfFdoInitSetDefaultChildListConfig(0x410)、84 WdfDeviceSetPowerCapabilities(0x2a0)、31 WdfDeviceWdmGetDeviceObject(0xf8)、202 WdfObjectGetTypedContextWorker(0x650)、381 WdfWorkItemGetParentObject(0xbe8)。校验：ARM64 CFG `mov x15,target; ldr x8,[guard]; blr x8` 只是 check；实际调用为后面的 `blr x19`。
  - **EvtDriverDeviceAdd 0x140041110–0x140041614**：`WdfFdoInitWdmGetPhysicalDevice(globals, DeviceInit)` → PDO；`IoGetAttachedDeviceReference(PDO)` → 发 `IoBuildDeviceIoControlRequest(IOCTL 0x0032C020, In={0x48696541,1,0,0} 16B, Out=0x800B, Event)` → `IofCallDriver` 等待；输出首 DWORD 必须==`0x47696541`，否则返回 `0xC000000E(STATUS_NO_SUCH_DEVICE)`；输出 +0x10 起找最后一个 '.'，扩展名须 `strcmp(ext,"AUCD")==0`，否则同样 0xC000000E；然后 `0x140041c40` 设置 7 个 PnP/Power 回调（EvtDevicePrepareHardware 0x140043590 等）+ WdfDeviceInitSetPnpPowerEventCallbacks + WdfFdoInitSetDefaultChildListConfig + WdfDeviceCreate（失败日志 w3=#0x3c/0x3d）+ WdfDeviceSetPowerCapabilities + WdfDeviceWdmGetDeviceObject + 读 `AUCD\Parameters\EnableIFRLogging`（可失败）→ 调 `0x14004f640`，返回非 0 则把状态改为 `0xC0000001` 返回失败；成功返回 0。
  - 常量（RVA）：0x41618 tag "acda"；0x4161c 0xC000009A；0x41620 0x48696541；0x41624 IOCTL 0x0032C020；0x41628 0x47696541；0x4162c 0xC000000E；0x53cd0 "AUCD"；0x53cd8 "EnableIFRLogging"(UTF16)；0x53d00 "AUCD\Parameters"；0x53d20 "ADCODR_IFR_LOG"；0x53d40 "Z:\b\WP\AudioCodecDriver\rel\10...."；0x53d60 "MDF.c"；0x53d80+ AUCD\BUSINFO、AUCD\CodecInitializationParameters\SlaveInfo 等。
  - **0x32C020 协议**：全盘仅 `qcaucd8350.sys`（文件偏移 0x3a620/0x3a624/0x3a628）、`qcsubsys8350.sys`（RVA 0x793a4/0x793a8/0x793ac）和 `qcmpss8350.sys`（out/drv-snd3/subsys/qcmpss8350.sys @0x80fbc/0x80fc0/0x80fc4）含这三个常量；qcadcm/qcaudminiport 不含。qcsubsys 函数 `0x140078b58` 使用同协议：先发 `{0x48696541,...}` 输出 0x14B（期望首 DWORD 0x47696541、次 DWORD 长度≥0x14；允许 0x80000005 STATUS_BUFFER_OVERFLOW），再发 `0x30737371`（"qss0"? 常量 @0x793b4）读数据；错误常量 @0x79398=0xC0000369、0x7939c=0xC0000008、0x793a0=0xC000000D；从 DMF 全局 `0x14006bc8`/`0x14006bb98` 取 WdfDriverGlobals/模块，目标句柄来自 `[x26+0x50]`。qcadcm 的 DMF RPEN 模块用 IOCTL `0x00568004`（常量 @0x85db0，"RPEN" UTF16 @0x18b50）。
  - **WDF 源码核实**（/private/tmp/wdfsrc）：FxPkgIo::Dispatch（fxpkgio.cpp:280-295）若设备未配置该 MajorFunction queue 且非 filter → 完成 STATUS_INVALID_DEVICE_REQUEST；PDO 默认不转发给父（仅 WdfPdoInitSetForwardRequestToParent）；FxDevice::CreateDevice 对 FDO 调 IoAttachDeviceToDeviceStack。故 EvtDeviceAdd 期间向 PDO 的 attached device 发 0x32C020 在标准 WDF 下通常 INVALID_DEVICE_REQUEST —— 需确认真机接收者（PDO 是否已有上层设备/或 PDO 为特制/或实际走到 0x14004f640 失败）。**AUD63 需要 sys 级/注册表实查确定具体失败点**。
- **SYSTEM.aud62post 复核**：ADSA ADCM `Service=qcadcm Driver={4d36e97d...}\0102 ConfigFlags=1 ParentIdPrefix 4&2e3a314d&0`；`Enum\ADCM\VEN_QCOM&DEV_1AC1&SUBSYS_MTP08350\4&2e3a314d&0&0` Service=qcaucd Driver={4d36e96c...}\0000 ConfigFlags=1 Class Media（Media 类键 `\0000` 及 AUCD HKR 全部写入）；**`ControlSet001\Control\DeviceClasses\{8feaf834-4edc-4634-80d1-2d1d77f09f2b}` 不存在**（qcadcm INF 的 `[ADCM_Device.NTARM64.Interfaces] AddInterface`）；Services\qcadcm 有 Parameters/Wdf 1.33。qcadcm8350.inf 另含 AddProperty WDTFSOCDeviceCategory `{5D078032-6378-437B-8DA5-9B32B7CA3FDD},2,7,,2`、AddProps `{026e516e-b814-414b-83cd-856d6fef4822},8,0x2012,, "microsoft.hsaTestCustomCapability_q536wpkpf5cy2"`，无 LoadOrderGroup，Service Type=1 Start=3。
- **下一步 AUD63**：a) 探针加 qcadcm 接口/GUID/DeviceClasses 查询 + qcaucd 失败诊断（事件/sc query/Get-PnpDevice、触控 touchdiag.ps1 部署与截图）；b) 视分析补 hive 接口注册或对 qcaucd 加 TRACE 探针（重签）定位 EvtDeviceAdd 失败点；c) qcaucd 成功后尝试 pnputil 安装 qcaudminiport（修正 CAPTURE GUID `{65E8773D-8F56-11D0-A3B9-00A0C9223196}`）并检查 AUCD PDO/QCAUD/MEDIA/KSCATEGORY。


## §205 AUD63 真机（qcaucd 补丁 0x412f4 仍 prob=31，确认失败在 0x14004f640；触控诊断为桌面 Rotation=4 landscape vs HID portrait 不匹配）

- **部署/启动**：roundAUD63 BOOT_SENT 22:07:28 → recovery 22:11:57（dt=269s）。盘上 `C:\Windows\System32\drivers\qcaucd8350.sys` md5 `e53243722fbd218450606c5acd3e98bb`（AUD63 patched signed，RVA 0x412f4 `b 0x1400413d8`）已复核。
- **结果**：Enable ADCM OK prob=0/Running；Enable AUCD OK 2.25s 后 `AUCD_DEV prob=31`、qcaucd STOPPED / WIN32_EXIT_CODE 1077、Enum\AUCD 仍缺失；`PEPLOG_BEFORE 2083 → AFTER 2179`，diff 仅 `CREATE a0=0x6`（probe 自身打开 `\\.\QCOM_PEPDriver` 造成），无任何新 QI_FDO_IN/interface 记录；IF_PEP a0e1dd36/55beca03/99f8bbdb 均=1；DeviceClasses a0e1dd36 已有 ACPI\QCOM1A17 子键；ADCM 1AC1 HKR `AUCD\ASLResourceFile\BinaryPath=C:\Windows\System32\drivers\ACDResources.bin` 等齐全。setupapi 无 qcaucd 记录，无 Minidump。
- **静态复核**：EvtDeviceAdd 0x140041110 成功/失败只由 0x140041520 `bl 0x14004f640` 返回决定（w0!=0 → 0xC0000001）；0x140041c40 恒返回 0。0x14004f640 依次：0x140045960 读 HKR `AUCD\ASLResourceFile\`（字符串 0x140054160 带尾反斜杠）的 BinaryPath → 拼 `\DosDevices\`+BinaryPath → ZwOpenFile → 0x140045d40 ZwQueryInformationFile(class 0x22) → ExAllocatePool2(tag `cda'`) → ZwReadFile → 0x14004f518（IoGetDeviceInterfaces(a0e1dd36) → WdfIoTargetOpen → 0x1400455d0 WdfIoTargetQueryForInterface a0e1dd36 0x28）→ PEP slot0。任何早期返回都会在 PEP QI 前失败，与 PEP 日志无新增吻合。
- **触控诊断（顺带）**：touchdiag 原 Add-Content 在 ESP 上静默失败（仅 screen.png 生成，1371x617）；SYSTEM 显示配置 `QJQ06600_01_07EA_1A...` ActiveSize 1080x2400 Rotation=4（ROTATE270），桌面实际 2400x1080 landscape；触控 HID 描述符/报告为 portrait X 0..10799、Y 0..23999（FTS 原始坐标即 10800x24000）。判定“点一下点别处”根因=触控坐标系与当前显示旋转/轴向不匹配（AUD64 修复 touchdiag 输出后取 SCREEN/DISPLAY 实证，再改 odintouch 变换/描述符）。
- **AUD64 构建/部署（22:22:55 BOOT_SENT）**：roundAUD64 以 AUD63 基线构建 qcaucd 三变体（D 诊断标记：EvtDeviceAdd 保留原状态、0x14004f718→0xFFFFFFF0 / 0x14004f848→0xFFFFFFF1 / 0x14004f9ac→0xFFFFFFF2；A 删除 0x140054188 尾反斜杠；B 0x140041520 `mov w0,#0` 跳过 0x14004f640）；probe 修 ProblemStatus pid=12、新增 CM_Disable/Enable_DevNode 变体切换与 RunPostAucd（pnputil 安装 qcaudminiport）；touchdiag 改为最终 WriteAllText 输出。roundAUD64 md5：probe 30890e15596d95c3ddcfe6ed1d76175a / cmd dcbe2264d117fa410f2a6c9be6286567 / touch f688535d900f0cba02992588c8cf9395 / qcaucd D 482f314cf7e0a3f7e3283c5dacf01d58 A 2fbaeba6a27846bafec11211a3c53b19 B b01e7197ebf3a048721100059f9d0006。


## §206 AUD64 真机（qcaucd D 变体：ProblemStatus=0xC000000D，失败锁定 0x14004f518；触控 touchdiag 成功；AUD63 基线含 0x412f4 skip 补丁）

- **运行**：roundAUD64 BOOT_SENT 22:22:55 → recovery 22:27:40（dt=285s，SUCCESS_LIKELY）；拉取 38 文件（step_enable/touchdiag/pep_before+after+diff/trace/status/setupapi/screen.png 等）。
- **关键发现**：AUD63 的 unsigned 基线（qcaucd8350_aud63.unsigned.sys md5 24f2872b…）相对原始 unsigned（b57328b8…）只含 **1 处补丁**：`0x1400412f4: b 0x1400413d8`（跳过 IOCTL 0x32C020 返回状态与 magic/`.AUCD` 校验）；AUD64 的 D/A/B 都以它为基线，因此 AUD64 D 必然越过早期 IOCTL 校验进入 `0x1400413d8 → 0x140041c40(WdfDeviceCreate 等) → 0x140041520 bl 0x14004f640`。
- **AUD64 D 结果**：Enable ADCM OK（qcadcm RUNNING / ADCM prob=0，Enum\ADCM\...\4&2e3a314d&0&0 存在）。Enable AUCD 2.39s 后 `AUCD_DEV prob=31 status=0x01802400`、qcaucd STOPPED WIN32_EXIT_CODE=1077、Enum\AUCD 缺失。**`AUCD_PS_AFTER=0xC000000D`（STATUS_INVALID_PARAMETER）**：D 补丁 NOP 掉 0x140041550 的状态转换以保留 0x14004f640 原始返回值；F0=0xFFFFFFF0 / F1=0xFFFFFFF1 / F2=0xFFFFFFF2 标记均未命中 → 0x140045960 注册表读取与 ACDResources.bin 打开/读取均成功；PEP 日志 pep_diff 仅 `CREATE a0=0x6 a1=0`（probe 自己打开 `\\.\QCOM_PEPDriver`），**无任何 QI_FDO_IN** → 未到达 PEP slot0。失败点锁定在 **0x14004f518**：
  - `0x140044b78(3, &0x140017570, callbacks, 0)`：IoGetDeviceInterfaces(A0E1DD36) → 取 list[0] RtlInitUnicodeString → `WdfIoTargetCreate`(0x538, attrs Size=0x38/Exec=1/Sync=1/Parent=[0x140017960]) → `WdfIoTargetOpen`(0x540, Type=2 ByName, TargetDeviceName=符号链接, DesiredAccess=0x1F01FF, CreateOptions=0x40)。
  - 成功则 `0x1400455d0` → `WdfIoTargetQueryForInterface`(0x588, guid=A0E1DD36, size=0x28, ver=1) → 返回接口写入 0x140017580（slot0 位于 0x1400175a0，0x14004f948 调用）。
- **WDF 源码核对（/private/tmp/wdfsrc）**：`FxIoTargetValidateOpenParams` 对 ByName 若 `TargetDeviceName.Buffer==NULL || Length==0 || MaxLength==0` 返回 **STATUS_INVALID_PARAMETER 0xC000000D**；Size 错为 0xC0000004；`WdfIoTargetCreate` 的 attributes 合法，正常不会返 0xD；`WdfIoTargetQueryForInterface` 会向目标栈顶发 IRP_MN_QUERY_INTERFACE（到达 odinpep 应有 QI_FDO_IN 记录）；odinpep 的 DispatchCreateClose 对 FDO 打开会记 `CREATE a1=1`（未有）。odinpep 只注册 {55BECA03…}/{99F8BBDB…}，A0E1DD36 接口来自 INF AddInterface；用户态 CM 可见 `1:\\?\ACPI#QCOM1A17#2&daba3ff&0#{a0e1dd36-…}`。候选：(a) IoGetDeviceInterfaces 返回成功但列表空/异常→ByName 校验 0xD；(b) ZwCreateFile 返回 0xD 未到 PEP；(c) 其他。
- **AUD64 变体切换 bug**：probe `DisableDev` 误用 `CM_Disable_DevNodeW`（cfgmgr32 无 W 后缀入口点→抛异常），A/B 未真正重载（PEP 仅见 PepLog 自身 CREATE）；只有开机首个 D 变体实际运行。AUD65 改 `Disable-PnpDevice` 并校验 prob==22。
- **触控 touchdiag（修复后成功输出）**：SCREEN bounds=0,0,1371x617 / work=1371x569（PowerShell 非 DPI-aware，÷1.75 → 真实 2400×1080）；DPI graphics=96x96；DISPLAY ok=True w=2400 h=1080 bpp=32 hz=64 **orient=3 (DEGREE270)**；HIDTOUCH=Enum\HID\ODIN0001&Col01\...；HKCU LogPixels 空 / Win8DpiScaling=0；PERMON QJQ06600_01_07EA_1A DpiValue=0；WISP PanningDisabled=0 TouchGate=1。→ 触控 HID 坐标（portrait X 0..10799 / Y 0..23999）与当前桌面 2400×1080 landscape(orient=3) 错配；待 selftest 驱动实测（roundAUD65/odintouch_selftest.signed.sys 已构建未部署；原驱动已恢复）。

## §207 AUD65 真机（qcaucd 变体 E 失败点标记 + 修复变体切换 + 接口 OpenIf 测试）

- **变体 E**（基于 /private/tmp/qcaucd_orig_unsigned.sys md5 b57328b8…；保留 0x1400412f4 `b 0x1400413d8`、0x140041550 NOP、F0/F1/F2 标记）新增：
  - `0x140044eb0`: `mov w19,#0xE005; movk w19,#0xC00D,lsl #16; b 0x140044f74` → WdfIoTargetCreate 失败标记 **0xC00DE005**
  - `0x140044f50`: `mov w19,#0xE006; movk w19,#0xC00D,lsl #16; b 0x140044f74` → WdfIoTargetOpen 失败标记 **0xC00DE006**
  - `0x14004f5cc`: `mov w20,#0xE004; movk w20,#0xC00D,lsl #16; b 0x14004f5f0` → QueryForInterface 失败标记 **0xC00DE004**
  - 签名 md5 `be53bc4f28036071185e82d8ff5a9ab7`（var/qcaucd_E.sys = 主 qcaucd8350.sys）。
- **probe AUD65**（md5 `21d211fe1280a04babd85af63329b11f`；cmd `ccdfaabdf68f337edbb54a105466564f`；touch `2ce2cf9470d98a9c6ff9b3ef56070da8`）：修正 `CM_Disable_DevNode/CM_Enable_DevNode`（无 W）并优先 `Disable-PnpDevice`+轮询 prob==22 验证禁用后再切换；新增 `NV::OpenIf`（CreateFileW 打开 A0E1DD36 接口路径）与 `TryOpenIf`（打印 open 结果 + PEP 日志增量）；流程：E 启用 → `E_RESULT prob/PS` → `TryOpenIf E` → 失败则 `TestAucdVariant 'B_skip_f640'`（禁用→拷 var\qcaucd_B.sys→启用→PS/PEP→`TryOpenIf B`→若成功 RunPostAucd 安装 qcaudminiport）。
- **SYSTEM.aud65** = 复制 SYSTEM.aud64（md5 `4ae58c2f9cb4f2ff0304942d8752cfc7`）；`run_aud65.sh` 22:42 部署 ESP S:\AUD65 并 `fastboot boot uefi-odin-woa-AUD65.img`（沿用 AUD63/64 UEFI）。

## §208 AUD65 第 1 次启动异常复位 + 第 2 次启动挂起（待人工强制重启；尚无 AUD65 输出）

- **第 1 次启动（22:42:39 fastboot boot）**：TWRP recovery 于 ~22:43:28 起来（uptime 反推，dt≈48s），**Stage3 未运行**（`OdinStage3.log` 无新 boot 行、mtime 仍 22:12；`S:\AUD65` 无 status/trace/step 文件；`C:\aud65` 空；盘上 SYSTEM md5 仍 `4ae58c2f…` 未被 Windows 改写；`qcaucd8350.sys` 仍为 AUD64 留下的 B `b01e7197…`）。NTFS 因此变脏（recovery 下 `mount.ntfs` 报 unclean、回退只读）。原因未定：推测 Windows 在登录前早期 bugcheck/复位（还原了 AUD64 留下的 B 驱动或偶发启动故障；本轮 SYSTEM 与 AUD64 启动时相同 `4ae58c2f…`，UEFI md5 相同 `2af5b557…`）。
- **第 2 次启动（22:47:31，带完整 fastboot 日志重发）**：`Sending 'boot.img' OKAY / Booting OKAY`；UEFI/Windows 未在 48s 复位，但**直到 23:02:11（dt≈880s）仍未回 recovery**（正常 AUD64 为 285s；cmd 420s watchdog 也未生效/关机被卡）。推测 Windows 自行重放脏 NTFS 后进入 AUD65 探针，可能在 E→B 变体测试（`Disable-PnpDevice` + 写 B 驱动 + `Enable-PnpDevice` 让 B 的 EvtDeviceAdd 跳过 0x14004f640 继续成功路径）或后续 `pnputil /add-driver qcaudminiport_Base8350.inf /install` 时内核挂死（PEP 日志 `QI_FDO_IN`/`CREATE a1=1` 仍未出现过，E 的标记结果未拉取到）。**未取得任何 AUD65 探针输出**。
- **当前设备状态**：23:02 起 `adb devices` 无设备、主机 USB 无枚举；需要人工长按电源键强制关机后重新进 TWRP recovery。
- **恢复后第一步（待办）**：
  1. 进 recovery 后运行 `/private/tmp/pull_aud65.sh` 拉 ESP `S:\AUD65` 和 `C:\aud65`（若探针已写）→ 看 `trace.txt`/`step_enable.txt` 停在哪个 S 阶段、`E_RESULT` 是否已出现（若已出现则 E 的 0xC00DE00x 标记可用）。
  2. 立刻把设备盘上 `C:\Windows\System32\drivers\qcaucd8350.sys` 恢复为**安全驱动**（AUD63 signed `e53243722fbd218450606c5acd3e98bb` 或 E signed `be53bc4f…`），并部署已知 `SYSTEM`（`4ae58c2f…`，AUCD ConfigFlags=1）避免下次启动自动加载 B/异常驱动。
  3. **AUD66 设计原则**：E 测试后禁止再 `Enable-PnpDevice` 测试 B（高风险挂起）；改为：
     - 若 E 标记为 E006（WdfIoTargetOpen 失败）：在 probe 里只做用户态 `TryOpenIf` 验证接口可打开；准备变体 F（在 `0x140044db4` 检查 `IoGetDeviceInterfaces` 列表指针/首 wchar 是否为空并编码为 0xC00DE007/0xC00DE008），并在 F 中不再进入 B；
     - 若 E 标记为 E005/E004 按标记继续缩小（E005 查 WdfDeviceInit/attrs/Parent handle；E004 查 PEP 目标栈与 `WdfIoTargetQueryForInterface` 参数/回调）。
     - 探针结尾必须将 AUCD 保持 `ConfigFlags=1` 并把 `qcaucd8350.sys` 写回安全版本（如 E）再关机。
  4. 每次 boot 前先 `mount.ntfs` 确认卷状态：若脏，依赖 Windows 自行重放日志（不得 ntsfix/fsck），并注意脏卷启动可能明显变慢。

## §209 AUD65 真实结果（E=E006 / B=prob0 RUNNING 但无 Enum AUCD；关机挂死→强启）+ A0E1DD36 根因定位

- **恢复与拉取（23:12 用户强启进 recovery 后）**：`/private/tmp/pull_aud65.sh` 拉回 `out/umdtest/roundAUD65/out/`（38 文件）、`SYSTEM.aud65post`（md5 `1676b97a19e88634a97dcd7dc44ab6eb`）、`OdinStage3.aud65.log`。NTFS 变脏（`mount.ntfs` 报 unclean，回退 ro），按约束不用 ntsfix/fsck，靠 Windows 自行重放。
- **变体 E**（md5 `be53bc4f28036071185e82d8ff5a9ab7`）：`AUCD_PS_AFTER=0xC00DE006` → **`WdfIoTargetOpen` 失败**（0x140044f50 标记）；probe `TryOpenIf` 用 CreateFileW 打开 A0E1DD36 接口路径返回 `ERR2`（ERROR_FILE_NOT_FOUND=2）。
  - 根因：A0E1DD36 设备接口（`DeviceClasses\{a0e1dd36-dfb9-4c0e-bbaa-78f0746be181}\##?#ACPI#QCOM1A17#2&daba3ff&0#{...}` registry 键存在）**没有对象管理器符号链接（DosDevices 接口路径）**，因为 odinpep 没注册/启用它，INF 也没有 AddInterface。
- **变体 B**（skip 0x14004f640，md5 `b01e7197ebf3a048721100059f9d0006`）：`Disable-PnpDevice` 生效、Copy B md5 一致、`Enable-PnpDevice OK 2.55s`、`AFTER prob=0`（status=0x0180200A）、`qcaucd STATE: 4 RUNNING`、WIN32_EXIT_CODE=0；但 `ENUM_AUCD=ABS`、ACPI 1A22/1AC1/1A29 无、`pnputil /add-driver qcaudminiport_Base8350.inf /install` 注册 oem45 但 `Unable to find any matching devices`（INF 匹配 `AUCD\QCOM1A29`）、MEDIA 无设备/无 KSCAT。monitor 30×2s 全程 prob=0 / RUNNING / `OPEN[SUBSYS=OK GLINK=ERR2 QSM=ERR2 PIL=OK]` / IF_GLINK2/PIL/RP present / ACPI all False。随后 `shutdown /r /f /t 5` **挂死**（两次 AUD65 启动在 B/探测阶段均挂起），用户 23:17 强重启进 recovery。
- **probe S9b 恢复 ConfigFlags 实际覆盖**：`ACPI\QCOM1A1B\1`(qcsubsys cfg=1)、`ADSA\VEN_QCOM&DEV_1A22...`(qcadcm cfg=1)、`ADCM\VEN_QCOM&DEV_1AC1...`(qcaucd cfg=1)。因此 `SYSTEM.aud65post`（md5 `1676b97a...`）中音频设备全部 ConfigFlags=1、`ACPI\QCOM1A17` cfg=0；**不是之前以为的 cfg=0**。
- **静态分析（A0E1DD36 来源与 qcaucd 0x14004f640 全流程）**：
  - `0x14004f640`：①读 HKR `AUCD\ASLResourceFile\BinaryPath`=`C:\Windows\System32\drivers\ACDResources.bin`（`0x140045960` WdfDeviceOpenRegistryKey/WdfRegistryOpenKey/WdfRegistryQueryString，字符串 VA 0x140054160/190）；②拼 `\DosDevices\`(VA 0x140054208)+路径 → `ZwOpenFile`(IAT 0x14000f138) → `ZwQueryInformationFile`(class 0x22 FileNetworkOpenInformation→EndOfFile 大小, 0x140045d40) → alloc → `ZwReadFile`(IAT 0x14000f0e0)；③调 `0x14004f518`：`0x140044b78(w9=3,x1=&[0x140017570] target, x2=sp+0x10, x3=0)` → `IoGetDeviceInterfaces`(IAT 0x14000f150, GUID A0E1DD36 @0x140010d20) → WdfIoTargetCreate(WDFFunctions+0x538 idx167) → WdfIoTargetOpen(+0x540 idx168) → 成功则 `0x1400455d0(target, &GUID_A0E1DD36, &[0x140017580], 0x28)` = WdfIoTargetQueryForInterface(size 0x28,v1)（0x28=INTERFACE 头 0x20+slot0 @+0x20 → 全局 [0x1400175a0]）；④ `0x14004f944`: x0=x23(ACDResources buffer)，`blr x19`(slot0) → 返回值非 0 失败（log#0x47）；成功则释放 buffer 返回 0。
  - `0x140044b78` 四种选择：0→IoGetDeviceInterfaces(GUID 0x140010cc0)、1→字符串路径、2→GUID 0x140010cd0、3→GUID A0E1DD36；随后 WdfIoTargetCreate/Open。
  - **A0E1DD36 注册来源**：原厂 qcpep（`drivers/zeta/components/QC8350/Platform/PLATFORM.SOC_QC8350.BASE_MINIMAL/Drivers/SOC/PowerManagement/qcpep8350.sys`，GUID offset 0x19c388/VA 0x14019eb88）在 `0x140046d18` 注册：`0x140045b58`=WdfDeviceCreateDeviceInterface wrapper；`0x140046e90` 构造 INTERFACE（Size=0x28, Version=1, Context=0, Ref/Deref=0x140045290, **slot0=0x1400202e0**）；`0x1400202e0` 为原厂解析/加载 ACDResources.bin 的函数（内部 `0x1402448d0(x0=buffer, x1=0x140222528, w2=1,w3=1,x4=0,x5=0)`，AML/资源字节码极复杂）。
  - qcaucd 其它：`0x1400499e0`（child 枚举 workitem 0x1400429d0 第一步）失败会使 workitem 状态=3 且不调 0x140041a50（WdfDeviceCreateDeviceInterface ec873017）——解释 B 变体无 ec873017/无 Enum\AUCD；依次调 0x140050bd8、0x140047008、0x14004c630([0x1400178f0] 的 0x180B 结构，由 BUSINFO 解析函数 0x1400482e0 分配/填充，AUD65 时非空)、0x140052230([WdfDevice])，前 3 步任一非 0 则 fail。BUSINFO 当时仅 `Bustype=3` 但解析成功。
  - 原厂 qcpep 的资源解析极复杂，决定先 **stub 返回 STATUS_SUCCESS** 让 qcaucd 走通。

## §210 FIX66（odinpep 新增 A0E1DD36 接口 + AcdResStub）与 AUD66 准备

- **odinpep 改动**（备份 `/private/tmp/odinpep.pre66.c`；源 `kmd/odinpep/odinpep.c`）：
  - FDO_EXT 增加 `UNICODE_STRING SymLinkRes`；新增 `GUID_QCOM_PEP_RES = {A0E1DD36-DFB9-4C0E-BBAA-78F0746BE181}`。
  - 新增 `AcdResStub(a0..a3)`：计数 + `LogCall("CB_ACDRES",...)` + 读 buffer 前 16B `LogCall("ACDRES_HDR",...)`，返回 STATUS_SUCCESS。
  - OdinPepAddDevice：`IoRegisterDeviceInterface(Pdo,&GUID_QCOM_PEP_RES,NULL,&ext->SymLinkRes)` + `LogCall("ADDDEV_IFRES",...)`（注册设备接口，内核会创建符号链接/DeviceClasses 项）；HandleQueryInterface 新增 isRes 分支 slot0=AcdResStub，其余 IcbFailStub；START_DEVICE `IoSetDeviceInterfaceState(&SymLinkRes,TRUE)` 记入 FDO_START_OK a3；REMOVE 关闭释放。
  - 构建 `cd kmd/odinpep && ./build.sh` 成功 → `odinpep.signed.sys` md5 **`aa474e654f3def84c6d3524fe6d3e550`**（21968B）；验证 GUID 字节 `36dde1a0b9df0e4cbbaa78f0746be181` 与字符串 CB_ACDRES/ACDRES_HDR/ADDDEV_IFRES 存在。
- **FIX66 payload**（`out/umdtest/roundAUD66/fix66/`）：`odinpep66.sys`(=新 signed)、`qcaucd8350.sys`(=E 变体 be53bc4f)、`qcaucd_safe.sys`(=AUD63 signed e53243722fbd218450606c5acd3e98bb)、`000-fix66.cmd`（md5 `2061404dfa8f6120137a3b2be1a8d04a`；复制 odinpep66→`C:\Windows\System32\drivers\odinpep66.sys`、复制 E→qcaucd8350.sys、`reg add Services\odinpep ImagePath REG_EXPAND_SZ="System32\drivers\odinpep66.sys"`、写 `S:\AUD66\fix66.log`）。已部署 ESP `/mnt/esp/AUD66/fix66/*` + `/mnt/esp/OdinQueue/000-fix66.cmd`（md5 校验正确）。
- **首次启动异常**：`run_fix66.sh` 23:26:47 BOOT_SENT；~23:27:35 就回 recovery（dt≈48s 早期复位），Stage3 未执行（`S:\AUD66\fix66.log` 不存在、`OdinStage3.log` 仍旧、盘上 odinpep.sys 仍旧 `0624dbbd`、qcaucd 仍 B `b01e7197`）。盘上 SYSTEM md5 由 1676b97a → `a11f03db7888b096cc00826c0a77087b`（Windows 跑了一段并改写 hive），NTFS unclean；`Windows/Minidump` 空、无 MEMORY.DMP、`DUMP855c.tmp` mtime 仍是 00:17（旧）。与 AUD65 第 1 次 48s 复位同型，按经验重试一次 `fastboot boot` 通常即可成功。
- **重试**：23:28:53 `retry_fix66.sh` 再次 fastboot boot `uefi-odin-woa-AUD65.img`（ESP 000-fix66.cmd 仍在）。结果待填。
- **AUD66 已准备（本地未部署）**：`out/umdtest/roundAUD66/` 全部静态文件 + `000-aud66.cmd`（md5 `4c9a2bb1715e9a198f24531896abb917`，420s ping 看门狗，Stage3 后拷文件到 C:、启 odinrpmh、跑 `S:\AUD66\aud66_probe.ps1`、末尾 copy C:\aud66→S:\AUD66 并 `shutdown /r /f /t 5`）+ `aud66_probe.ps1`（45867B）：E 启用后 `E66_RESULT` + `DC_EC87`/`IF_EC87`/`TryOpenIf E66_after_enable`，成功/Enum 存在则 `RunPostAucd 'E66_pepfix'`，失败仅记 `AUCD_NOT_OK_NO_B_FALLBACK`（**已删 B_skip_f640 回退**）；monitor 后 `step_postmon.txt` 若 Enum\AUCD 存在且 QCAUD 服务 ABS 则重试 `pnputil /add-driver qcaudminiport_Base8350.inf /install` 并记 Enum/MEDIA/服务/KSCAT；S9 末尾 S9a 若 prob==0 先 Disable-PnpDevice(best-effort) 再设 ConfigFlags=1。脚本 `/private/tmp/run_aud66.sh`（ESP-only 部署 + boot + sleep210+poll）、`/private/tmp/pull_aud66.sh`（拉 S:\AUD66→`out/umdtest/roundAUD66/out/`、C:\aud66、SYSTEM→/private/tmp/SYSTEM.aud66post、OdinStage3→/private/tmp/OdinStage3.aud66.log）。

## §211 FIX66 成功 + AUD66 真机（qcaucd E 打通 f640，启动 RUNNING）+ 子枚举静态分析与变体 G 诊断（AUD67）

- **FIX66 成功确认**：23:17/23:30 Windows Stage3 执行 `000-fix66.cmd`，`fix66.log` 含 `FIX66_DONE`；`odinpep66.sys` md5 `aa474e654f3def84c6d3524fe6d3e550`，`qcaucd8350.sys` md5 `BE53BC4F28036071185E82D8FF5A9AB7`(E)。`shutdown /r /f /t 5` 后挂死，23:53 用户长按电源强启进 recovery。拉回 `out/umdtest/roundAUD66/fix66out/fix66.log`、`/private/tmp/SYSTEM.fix66`(md5 `bc257f13b74a7f7cf0431a209f6cad80`)；hive 验证 `Services\odinpep` Start=0 ErrorControl=0 ImagePath REG_EXPAND_SZ `System32\drivers\odinpep66.sys`；盘上 `odinpep.sys` 旧 `0624dbbd`、`odinpep66.sys` `aa474e65`、`qcaucd8350.sys` `be53bc4f`(E)。
- **AUD66 真机（23:53:56 boot）**：
  - **新 odinpep 生效**：`pep_after.txt` 有 `ADDDEV_OK`、`ADDDEV_IFRES`、`FDO_START_OK`、PEP 日志 `CREATE`、`QI_FDO_IN {A0E1DD36-...} sz=0x0028 ver=01`、`QI_FDO`、`CB_ACDRES`、`ACDRES_HDR`；probe `IF_PEP_BEFORE/AFTER=1`、`TRY_OPEN_IF {a0e1dd36} open=OK`。
  - **qcaucd E 走通 `0x14004f640`**：`Enable AUCD OK 2.92s`；`AUCD_DEV after: prob=0 status=0x0180200A`；`SCM qcaucd STATE: 4 RUNNING WIN32_EXIT_CODE=0`；`E66_RESULT prob=0 PS=cr=37 enumAucd=False`；`AUCD_PS_AFTER=cr=37`；monitor 30×2s 全程 qcaucd RUNNING / prob=0 / `OPEN[SUBSYS=OK GLINK=ERR2 QSM=ERR2 PIL=OK]` / ADSA/ADCM 正常 / ACPI[1A22/1AC1/1A29]=False。
  - **仍无子设备**：`ENUM[ADSP=False ADCM=True AUCD=False]`、`ENUM_AUCD=ABS`、`DC_EC87=MISSING`、`IF_EC87=0`；`pnputil /add-driver qcaudminiport_Base8350.inf /install` rc=0（已存在 oem45）无匹配设备；`QCAUD/qcaudminiport_Base/qcaudminiport` 服务 ABS；MEDIA 只有 ADCM `DEV_1AC1`；`IF_AUD/KSREN/KSCAP/TOP=0`。**根因（f640/WdfIoTargetOpen A0E1DD36）已解决。**
  - **probe 卡死点**：`c_trace.txt` 最后 `23:57:16.675 S8c wevt len=35469`，无 `S9a` → 卡在 S9a `Disable-PnpDevice -InstanceId $auId`（qcaucd RUNNING 时禁用挂死）。11.5 分钟轮询无 recovery，00:11 用户强启进 recovery，`/private/tmp/pull_aud66.sh` 拉回 `out/umdtest/roundAUD66/out/`(39 文件)、`/private/tmp/SYSTEM.aud66post`(md5 `7d0e873a…`，与当前盘一致)。
- **静态分析（qcaucd 子枚举路径）**：
  - EvtDeviceAdd 返回 0；子枚举在 D0Entry/PrepareHardware `0x140042f98` 注册两个 `IoRegisterPlugPlayNotification`（回调 `0x140043220`，GUID `5be1e2d0…`/`cd2c19a2…`，均挂 qcadcm ADCM 设备，probe IF_OTHER 显示两者已存在）。回调收到 ARRIVAL 后置两标志 [0x1400178c0+0x12/+0x13]；若 [+0x990]==0 且两标志均为 1 → `0x140044858(0x1400429d0,0)`（`PsCreateSystemThread`）启动线程 `0x1400429d0`，句柄存 [0x1400178b0]。
  - 线程 `0x1400429d0`：先锁 `0x140005b80`；state [0x140017960+0x20]==2 跳过；否则 state=1 调 `0x1400499e0`；返回非 0 → log #0x54、state=3、`0x140049ce8` 清理停止；返回 0 → log #0x55、state=2、调 `0x140041a50` 创建 EC87 DeviceInterface（`WdfDeviceCreateDeviceInterface(WdfDriverGlobals,[0x140017960],&{ec873017-...},NULL)`）；失败 → log #0x56、`0x140049e00`、state=3；成功 → log #0x58、`0x140049748` 按 [0x140017930] 数量调 `0x1400423a0/0x1400422a8` 创建子 PDO。
  - `0x1400499e0` 四阶段：① `0x140050bd8`（分配 [0x140017508]，`0x140050f30` 经 `0x140044b78(0)` 打开接口 `cd2c19a2…` + QI → [0x140017518]）；② `0x140047008`（`0x140047fc0`、分配 [0x1400174c8]、`0x140046198` 打开 `5be1e2d0…` + QI → [0x1400174d8]）；③ `0x14004c630`（`0x1400482e0` 填 0x180B BUSINFO 结构来自 [0x140017920]/[0x1400178f0]）；④ `0x140052230([0x140017960])`（非致命）。前 3 步失败分别 log #0xb/#0xd/#0xf 并以 w0=stage(0/1/2)、w1=原始 NTSTATUS 调 `0x140049ce8`，返回 w20。
  - 结论：AUD66 中 qcaucd prob=0/RUNNING 但无 EC87/Enum AUCD。可能 (a) 通知回调/线程未启动；(b) `0x1400499e0` 某阶段返回非 0（最可能）；(c) `0x140041a50` CreateDeviceInterface 失败。需运行时标记诊断。
- **变体 G（诊断，已签名 md5 `b08063302ab10548980042ce19ff1096`）**：在 E 全套补丁上，用 `clang --target=aarch64-none-elf` + `ld.lld -T layout.ld` 生成 helper(140B @VA 0x140054240) 与 stubs(72B @VA 0x140040700)：
  - `stub_cleanup` @0x140040700：`w23=w0; w1=w20; bl helper(stage=w23,status=w20); w20=w21(=0); b 0x140049d08`，hook `0x140049d00`（8B → `b 0x140040700; nop`）。
  - `stub_thread_entry` @0x140040718：`helper(0xA,0); state=1; b 0x140042a8c`，hook `0x140042a84`（原 `mov w8,#1; str w8,[x23,#0x20]`）。
  - `stub_thread_ok` @0x140040730：`helper(0xB,0); state=2; b 0x140042af0`，hook `0x140042ae8`（原 `mov w8,#2; str w8,[x23,#0x20]`）。
  - helper 构造 16B GUID `{4F44<stage>-494E-1234-<status LE4>-00000000}`（将小端字节序写入 Data4），guard check 后调用 `WdfFunctions[0x268]`=`WdfDeviceCreateDeviceInterface(WdfDriverGlobals=[0x1400148c8], Device=[0x140017960], &GUID, NULL)` → 注册表 `Control\DeviceClasses\{4F44000S-494E-1234-XXXXXXXX-00000000}` 持久化（X 小端状态可读）。
  - 产物 `out/umdtest/roundAUD67/qcaucd8350.sys`（=var/qcaucd_G.sys，332752B）。
- **AUD67 准备与启动**：`out/umdtest/roundAUD67/` 复制 AUD66 全部静态文件/pkg/orig/UEFI（`uefi-odin-woa-AUD67.img` md5 `2af5b557…`），`000-aud67.cmd`(md5 `a82dcba5…`)，`aud67_probe.ps1`(md5 `9a473ce9…`，46499B)：**删除 S9a Disable-PnpDevice**（仅 `S9a skip disable (diag67)` + 500ms + prob/DIAG_DC 日志），新增 `DiagDC` 枚举 `Control\DeviceClasses` 下 `{4f44...}` 键（写入 `step_enable.txt`/`step_monitor.txt` 变化时/`step_postmon.txt`/trace）；脚本 `/private/tmp/run_aud67.sh`（ESP-only 部署 S:\AUD67 + fastboot boot + 210s+poll）、`/private/tmp/pull_aud67.sh`（拉 S:\AUD67→`roundAUD67/out/`、C:\aud67、SYSTEM→`/private/tmp/SYSTEM.aud67post`、OdinStage3→`/private/tmp/OdinStage3.aud67.log`）。00:19:07 已部署（md5 校验一致：probe `9a473ce9e124fd8f7c72bf3511cdc54c`、drv `b08063302ab10548980042ce19ff1096`）并 `fastboot boot` AUD67 img。结果待填（§212）。

## §212 AUD67 异常 + AUD68 真机（G2：线程启动/stage0 成功，stage1 失败 0xC0000002）+ PoFx 根因定位 + LOG1 补丁 + 变体 H / AUD69 启动

- **AUD67（00:19:07 boot，G `b0806330…`）异常**：probe 卡在 `S5c before ADCM enable prob=22`（qcadcm 被禁用后 Enable 阶段挂死，之后无任何日志/DiagDC 输出，`step_enable/monitor` 未生成）；设备再次需强启进 recovery，`/private/tmp/pull_aud67.sh` 拉回 `out/umdtest/roundAUD67/out/`。因 probe 未改 S5，判为偶发/上轮残留（qcadcm 被禁用期间挂起）。
- **AUD68 真机（00:34:06 S0 开始 → 00:36:21 S10 end，probe 完整跑完）**：变体 G2（md5 `b5bbb5c6b5281c1ac8e4f4113c42bebc`，G + stage0xA 线程启动 marker）+ 同款 probe（S9a 已删、S9/S9b 写回 ConfigFlags=1 成功）。
  - `Enable AUCD OK 2.47s`；`AUCD_DEV after prob=0 status=0x0180200A`；qcaucd RUNNING；`E66_RESULT prob=0 PS=cr=37 enumAucd=False`；`ENUM_AUCD=ABS`；`DC_EC87=MISSING`；`IF_EC87=0`；`QCAUD/qcaudminiport=ABS`；MEDIA 仅 ADCM `DEV_1AC1`；`S10 end prob=0`。
  - **DiagDC 新 marker**（写入 ADCM 设备实例键 `##?#ADCM#VEN_QCOM&DEV_1AC1...`）：
    * `{4f44000a-494e-1234-0000-000000000000}` → 线程 `0x1400499e0` 启动（stage 0xA, status 0）；
    * `{4f440001-494e-1234-0200-00c000000000}` → **stage=1、原状态 `0xC0000002`（STATUS_NOT_IMPLEMENTED）**；
    * 无 stage0 marker → `0x140050bd8`（打开 `cd2c19a2` 接口 + QI sz 0x38）成功返回 0；无 0xB → `0x140041a50` 未执行。
  - probe 结尾 `shutdown /r /f /t 5` 仍挂死，00:46 用户长按电源强启进 recovery；`/private/tmp/pull_aud68.sh` 拉回 `out/`、`/private/tmp/SYSTEM.aud68post`、`/private/tmp/OdinStage3.aud68.log`。
- **静态定位根因（qcaucd 子枚举链 + qcadcm 对照）**：
  - stage1 `0x140047008`：`0x140047fc0` → `0x140046198`（成功则 `0x14004ec38`，失败 log #0xd 返回状态）→ `0x14004ec38`（PoFx，失败 log #0x12 返回状态）→ `0x140051de0`（失败 log #0x14）。
  - `0x140046198`：`0x140044b78(mode=2)` 打开 GUID `5be1e2d0-4323-4d19-81fe-5c4185ae7c05`（IoGetDeviceInterfaces→WdfIoTargetCreate(0x538)→WdfIoTargetOpen(0x540)）→ `0x1400455d0`=WdfFunctions[0x588] WdfIoTargetQueryForInterface(target, GUID=5be1e2d0, size=0x28, ver=1)。
  - 扫描 `qcadcm8350.sys`（md5 `470f95cfa6253147f5cc3b59220aa850`，643024B）函数 `0x14007cfa0`：用 WdfDeviceCreateDeviceInterface 创建 3 个设备接口（`0x14001b748`、`cd2c19a2`、`5be1e2d0`），并用 WdfFunctions[0x720]=WdfDeviceAddQueryInterface 三次注册（size 0x40/0x38/0x28，ver=1 均匹配 qcaucd 请求）；`0x14007bfe0/0x14007bf40` 状态机用 WdfDeviceSetDeviceInterfaceState 开关接口。probe `IF_OTHER_BEFORE/AFTER` 显示 5be1/cd2c 两个接口均在 `\\?\ADSA#VEN_QCOM&DEV_1A22...` 且已启用 → QI 应成功。
  - `0x14004ec38`：WdfObjectGetTypedContextWorker(globals, device=[0x140017960], typeinfo=[0x140013098]) → context；若 ctx=[x0]!=0 且 flags([0x140017990]/[0x140017995]) 未置位 → 调 `0x14004e5d8(ctx)`。
  - `0x14004e5d8`：`ldr x0,[ctx]`=PDEVICE_OBJECT；分配 0x380 的 PO_FX_DEVICE（Version=1、ComponentCount=0x1a=26、6 个回调 `0x140006910/6a00/6950/6b50/6ab0/...`、26 组件 GUID 来自 `0x1400108e0`）；调 IAT `0x14000f188`=ntoskrnl!**PoFxRegisterDevice**(pdo, pofxdev, &[0x140017568])，失败记录 #0x17 返回该状态。成功后对 26 组件循环调 IAT `0x14000f1a0`=**PoFxRegisterComponentPerfStates**（`0x14004e8f8: mov x2,#0` 即 **Flags=0**，未设 `PO_FX_FLAG_PERF_PEP_OPTIONAL (0x1)`）；每次非 0 记录 #0x1c 继续；循环末尾 w19 负 → 清 [0x140017568]、记录 #0x1e、返回 w19 错误。
  - **根因**：原厂 `qcpep8350.sys`（2.8MB）import `PoFxRegisterPluginEx` 并作为 PEP plugin 注册（提供 PEP_DPM_* 通知/性能状态）；我们的 `odinpep.sys`（md5 `aa474e654f3def84c6d3524fe6d3e550`）是普通 WDM FDO stub（只做 QUERY_INTERFACE: 55BECA03/99F8BBDB/FF4F9890/A0E1DD36），**没有 PoFxRegisterPluginEx**，系统无 PEP plugin。无 PEP 时 PoFxRegisterDevice 成功（qcadcm 同样调用但失败仅记录）；`PoFxRegisterComponentPerfStates` 在 Flags=0 且无 PEP 时返回 `STATUS_NOT_IMPLEMENTED (0xC0000002)`；加上 `PO_FX_FLAG_PERF_PEP_OPTIONAL(1)` 后即使无 PEP 也返回 success。qcaucd 因此 stage1 失败、不建 EC87/Enum\AUCD。
- **LOG1 旧页副本清理**：盘上 SYSTEM md5 `2b11681d9cff626cab147238ee5be3f5`（三项 ConfigFlags=1：ACPI QCOM1A1B\1、ADSA 1A22、ADCM 1AC1）。SYSTEM.LOG1（7,405,568B，md5 `391f8ec43cb5d3d54e88126f4c3d524d`）含两份旧页副本 ConfigFlags=0（ADSA @0x5d6e6c、ADCM @0x5d7574；较新副本 0x660f04/0x66360c 及 ACPI @0x708efc=1）。按 §161 块级原位补丁法（不改 MFT/元数据）改两处 0→1（fresh record 197298 runs `[(0,507,28854429),(507,512,47339879),(1019,551,11074173),(1570,70,10777448),(1640,168,32408608)]`；cluster 11074648 rem 0xe6c、11074649 rem 0x574 写后回读 `01000000`），LOG2 无相关页；改前 `umount /mnt/win`。
- **变体 H 构建（AUD69）**：基于原厂 unsigned（md5 `b57328b8…`）构建，含 E 补丁 + G2 marker hooks + 新增 4 个 marker hooks 与 Flags 修复：
  - `0x14004e8f8`: `52800022`（`mov w2,#1`，Flags=PO_FX_FLAG_PERF_PEP_OPTIONAL）；
  - `0x1400470e4` → stub_s1（marker **stage 8** = `0x140046198` 结果，CONT_ok 0x14004712c / err 0x1400470ec）；
  - `0x1400471a8` → stub_s2（marker **stage 4** = `0x14004ec38` 总结果，CONT_ok 0x1400471dc / err 0x1400471b0）；
  - `0x14004e7ac` → stub_pofxdev（marker **stage 6** = PoFxRegisterDevice 结果，CONT_ok 0x14004e7b4 / err 0x14004e9cc）；
  - `0x14004e948` → stub_pofxperf（marker **stage 7** = PoFxRegisterComponentPerfStates 结果，CONT_ok 0x14004e978 / err 0x14004e950）；
  - helper@0x140054240 140B、stubs@0x140040700 200B（均在原镜像安全零区，0x140040800 起有数据/0x140054240 区 0x1c2 偏移才非零）；capstone 逐处校验编码。
  - unsigned `/private/tmp/qcaucd8350_aud69_H.unsigned.sys` md5 `b3e5fc99c6e6f567ac15c606d9569e43`；signed `out/umdtest/roundAUD69/var/qcaucd_H.sys` = `out/umdtest/roundAUD69/qcaucd8350.sys` md5 `80ae3baaf6c5a1d46db4ebd93494784d`（332752B）。
  - `roundAUD69` 由 roundAUD68 复制改名（`uefi-odin-woa-AUD69.img` md5 `2af5b557…`；`000-aud69.cmd` md5 `51f2f34cf57729872a86f69d30760981`；`aud69_probe.ps1` md5 `567879aa9371351c2af2404eb248d678`）。
- **AUD69 启动**：`/private/tmp/run_aud69.sh` 部署校验 PROBE_WANT/GOT、DRV_WANT/GOT 一致 → `BOOT_SENT 00:56:14`。结果见 §213。

## §213 AUD69 真机（变体 H：PoFx 修复成功 stage8/6/7/4 全 0，但线程仍无 0xB/EC87）+ 变体 I 诊断（AUD70）

- **AUD69 第 1/2 次启动**：00:56:14 首 boot 58s 早期复位（Stage3 未执行、SYSTEM ConfigFlags 全 1，SYSTEM hive 有 PnP 时间戳更新）；00:57:43 重试成功，Windows Stage3 01:06? 跑完 probe（trace 00:58:5x→01:01:08，monitor t=0..58s 全部 prob=0/qcaucd RUNNING），01:06:54 回 recovery（dt=551s，probe 末尾 shutdown 仍较慢）；`/private/tmp/pull_aud69.sh` 拉回 `roundAUD69/out/`、`/private/tmp/SYSTEM.aud69post`、`OdinStage3.aud69.log`。
- **AUD69 真机结果（变体 H 修复验证）**：
  - `Enable AUCD OK 2.43s`；`AUCD_DEV after prob=0 status=0x0180200A`；qcaucd RUNNING；`E66_RESULT prob=0 PS=cr=37 enumAucd=False`；`ENUM_AUCD=ABS`、`DC_EC87=MISSING`、`IF_EC87=0`、`QCAUD/qcaudminiport=ABS`、MEDIA 仅 ADCM；`S10 end prob=0`。
  - **DiagDC**（hive 时间戳区分新旧：stage1/0xA 键仍是 AUD68 16:34:37 旧键；新键均为 AUD69 16:59:18）：
    * `{4f440008-494e-1234-0000-000000000000}` → `0x140046198` 返回 **0**；
    * `{4f440006-494e-1234-0000-000000000000}` → `PoFxRegisterDevice` 返回 **0**；
    * `{4f440007-494e-1234-0000-000000000000}` → `PoFxRegisterComponentPerfStates` 返回 **0**（`0x14004e8f8 mov w2,#1` 生效，PoFx 根因修复确认）；
    * `{4f440004-494e-1234-0000-000000000000}` → `0x14004ec38` 返回 **0**；
    * 无 stage 0xB（`thread_ok`）→ 子枚举线程在 `0x140047008` 的 stage4 之后仍未完成，卡/挂在 `0x140051de0`（调用接口循环）或 stage2 `0x14004c630` 或 `0x140052230`（0x140052230 结果非致命）。
  - 静态复核 `0x140047008`：stage8(`0x140046198`)→stage4(`0x14004ec38`)→ `0x1400471fc bl 0x140051de0` → 返回 0 → `0x1400499e0` stage2 `0x14004c630` → `0x140052230` → return 0 → 线程 state=2 → `0x140041a50` 建 EC87 接口。`0x140051de0` 遍历 [0x140017934] 个条目调 `0x140044b78(mode=1, entry+0x10, ...)`；`0x14004c630` 调 `0x14002d620(0,0x601,...)` 与 `0x14002b010(sp)`（后者涉及 ADSP/QMI 类初始化，可能等待）。
- **变体 I（诊断，已签名 md5 `71f28daa6e4d1704a1c5efebe184ade1`，unsigned `5fc29216444b64e2f1742bb44062137c`）**：在 H 全套上增加 7 个 marker 钩子（stage 保持 4-bit）：
  - stage 3 @`0x140042af0`（`0x140041a50` 入口前）；stage F @`0x1400471fc`（`0x140051de0` 入口前，status=[0x140017934] 条目数）；stage 9 @`0x140047200`（`0x140051de0` 返回状态 w0）；
  - stage E @`0x140049b94`（`0x14004c630` 入口前）；stage C @`0x140049b98`（`0x14004c630` 返回状态 w0）；
  - stage 5 @`0x140049bf8`（`0x140052230` 入口前）；stage D @`0x140049c04`（`0x140052230` 返回状态 w0）。
  - 新 diag 布局：helper 140B @0x140054240；原 stubs 200B + `stub_call41a50` 20B = 220B @0x140040700..0x1400407dc（cave 0x140040700..0x140040800 全零）；新 stubs2 176B @0x1400542d0..0x140054380（cave 0x140054240..0x140054402 全零）；capstone 全量校验通过。
  - **AUD70 probe**：`aud70_probe.ps1`（md5 `81883ef14a98bff0970f8d51f2d7011e`，46996B）在 S2 后新增删除 `HKLM\SYSTEM\CurrentControlSet\Control\DeviceClasses\{4f44*` 旧 marker 键并记日志 `S2b diag cleared n=`，避免旧键混淆；`000-aud70.cmd` md5 `f6a3d895a1b19a37be14b5ca125ca7d8`；`uefi-odin-woa-AUD70.img` md5 `2af5b557…`。
- **AUD70 启动**：01:08:50 `BOOT_SENT`（`/private/tmp/run_aud70.sh`，部署校验 PROBE/DRV md5 一致）。结果待填 §214。

## §214 AUD70 真机（变体 I：stage F/9/E 定位卡在 `0x14004c630` 内部，无 C/5/D/3/B）+ 变体 J（AUD71）细分 2d620/2b010

- **AUD70 第 1/2 次启动**：01:08:50 首 boot 58s 早期复位（与 AUD69 首 boot 同模式）；01:09:57 重试成功，probe 01:11:08→01:13:07，recovery 01:18:59（dt=542s，shutdown 仍慢）。`/private/tmp/pull_aud70.sh` 拉回 `roundAUD70/out/`、`/private/tmp/SYSTEM.aud70post`、`OdinStage3.aud70.log`。
- **AUD70 真机结果**：
  - `S2b diag cleared n=6`（删除 AUD69 遗留 6 个 4f44 键）；`Enable AUCD OK 2.72s`；`E66_RESULT prob=0 PS=cr=37 enumAucd=False`；`DC_EC87=MISSING`、`IF_EC87=0`、`ENUM_AUCD=ABS`、MEDIA 仅 ADCM；`S10 end prob=0`。
  - 新 DiagDC（hive 时间戳 17:11:33 UTC = 01:11:33 local）：`{4f44000f-494e-1234-0500-000000000000}`（**stage F = `0x140051de0` 入口，status=5 即条目数 [0x140017934]=5**）、`{4f440009-494e-1234-0000-000000000000}`（**stage 9 = `0x140051de0` 返回 0**）、`{4f44000e-494e-1234-0000-000000000000}`（**stage E = `0x14004c630` 入口**）。
  - **无 stage C**（`0x14004c630` 返回）、无 stage 5/D（`0x140052230`）、无 stage 3（`0x140041a50`）、无 stage B → 结论：**子枚举线程卡死在 stage2 `0x14004c630` 内部**（`0x140051de0` 遍历 5 个条目并打开接口成功返回 0）。
  - 附注：旧 marker GUID（stage 8/4/6/7/A）在 probe 删除键后本次未重建（DDC 仅 9/E/F；推测 WdfDeviceCreateDeviceInterface 对已删除旧 GUID 重建失败），不影响卡点判定；AUD71 起不再清键并对新 marker 使用全新 GUID 编号（>0xF）。
- **静态定位 `0x14004c630` 内部**：读入 0x190B 栈结构（来自 [0x140017920]/[0x1400178f0]）校验后：① `0x14004c698 bl 0x14002d620(0, 0x601, [x19+0x178])`（PDR/RPE 分发/通知类）；② 填 BUSINFO 结构并 `0x14004c884 bl 0x14002b010(sp)`（RPE/PDR workitem 初始化类，长函数，内部多步调用 0x140002170/0x14002ae58/0x140027a98/0x140026788/0x140026a80/0x1400268a0/0x14002e378/0x14002e748/0x14002aac8/0x140029558/0x140029498/0x140029630/0x140029730/0x14002a348）。二进制含 `RPE not initialized! Call RpeInit() first`、`PE_PDR_WORKITEM_CONTEXT`、`lpass`、`AUCD\\BUSINFO` 等字符串，怀疑 0x14002b010 在等待 RPE/PDR 或 DSP 响应而线程卡住。
- **变体 J（AUD71，unsigned `b89023d803d65a399789b4568863a328`，signed `ea6541b1a5a8a3bee6a92671daf43edc`）**：
  - helper 改为 16-bit stage（`orr w8,w21,w9`，低 0..0xF 旧 GUID 不变，新 stage 0x10+ 形如 `{4f440010-...}`）；新增 3 marker：stage **0x10** @`0x14004c69c`（`0x14002d620` 返回状态 w0）、stage **0x11** @`0x14004c884`（`0x14002b010` 入口前）、stage **0x12** @`0x14004c888`（`0x14002b010` 返回状态 w0）。
  - 布局：stubs 220B @0x140040700..0x1400407dc；helper 136B @0x140054240；stubs2 264B @0x1400542d0..0x1400543d8（均在原镜像零 cave 内）；capstone 逐处校验。
  - `aud71_probe.ps1`（md5 `87af0b2a4eef24c5eb8620222efb16df`，取自 AUD69 不删键）；`000-aud71.cmd` md5 `ad8407cc6b9c301179fb7d52ca917ebb`；`uefi-odin-woa-AUD71.img` md5 `2af5b557…`。
- **AUD71 启动**：01:20:25 `BOOT_SENT`（`/private/tmp/run_aud71.sh`，PROBE/DRV md5 一致）。结果待填 §215。
## §215 AUD71 真机（变体 J：0x14002d620 返回 0、卡死在 `0x14002b010` RPE/PDR 初始化）+ 变体 J2（AUD72）逐子调用定位

- **AUD71 启动/结果**：01:21:23 首 boot 58s 早期复位（与 AUD69/70 同规律）；01:21:31 `/private/tmp/retry_aud71.sh` 重试成功，probe 01:22:xx→01:24:xx，recovery 01:30:15（dt=524s）。`/private/tmp/pull_aud71.sh` 拉回 `roundAUD71/out/`、`/private/tmp/SYSTEM.aud71post`、`OdinStage3.aud71.log`。
  - `Enable AUCD OK 2.53s`；`E66_RESULT prob=0 PS=cr=37 enumAucd=False`；`DC_EC87=MISSING`、`IF_EC87=0`、`AUCD_OK[E66_pepfix] prob=0 enumAucd=False`；MEDIA 仅 ADCM。
  - 新 marker：`{4f440010-494e-1234-0000-000000000000}` = **`0x14002d620` 返回 0**；`{4f440011-494e-1234-0000-000000000000}` = **`0x14002b010` 调用前**；**无 `{4f440012-...}`** = `0x14002b010` 未返回。
  - 结论：**线程卡死在 `0x14004c884` 调用 `0x14002b010(sp)` 内部**（RPE/PDR workitem 初始化），`0x14002d620(0,0x601,...)` 正常返回 0。
- **静态：`0x14002b010` 结构**：入口若 `[0x1400171fc]==1` 直接返回 0；否则 `[0x1400171e8]=0`，调用 `0x140002868`（结果存 `[0x140015ea0]`，失败返 0xFFFFFFF1），若 x25 非空则顺序执行 14 个子调用：`0x140002170`→`0x14002ae58(x25)`→`0x140027a98`→`0x140026788(1,0)`→`0x140026a80([x24])`→`0x1400268a0`→`0x14002e378`→`0x14002e748`→`0x14002aac8(x21+0x60)`→`0x140029558(8)`→`0x140029498(8)`→`0x140029630`→`0x140029730`→循环 `[0x140017220]` 条目调 `0x14002a348`；之后检查 `[0x140014e8c]`（BSS 初值 0，未发现直接写）非零则回 `0x14002b120` 重试；成功置 `[0x1400171fc]=1`，失败调 `0x14002b418` 清理。
- **变体 J2（AUD72，unsigned `7b36170ab877f858daa41a4532edc9f7`，signed `d4ba438684c8bc92f9c19126cf506b9f`，332752B）**：
  - 在 `0x14002b010` 每个子调用 `bl` 处替换为 `bl` 到 marker stub（stub 保存 x0/x1→`diag_helper(stage,0)`→恢复→`b 原目标`，尾调用保持返回地址与 x0 返回）：stage **0x13..0x21** 依次对应上述 14 子调用 + 循环体 `0x14002a348`；stage **0x24** @`0x14002b298`（`b 0x14002b120` 重试回跳，仅 w8!=0 到达）；stage **0x25** @`0x14002b36c`（成功路径 epilogue 入口，复现 `ldr x8,[x20]`）。
  - 新 cave：stubs3 240B @`0x140056268..0x140056358`（PAGEmbha 尾部零填充）、stubs4 172B @`0x140058000..0x1400580ac`（PAGEmbhd 尾部零填充）；helper/stubs/stubs2 同 J；全部 17 处 hook 用 capstone 核对目标一致。
  - `aud72_probe.ps1` md5 `1e6d6dffddb308db8937152c599b7efa`；`000-aud72.cmd` md5 `cbade346e80be4efc42b859c5ff3a9aa`；`touchdiag.ps1` md5 `2ce2cf9470d98a9c6ff9b3ef56070da8`；`uefi-odin-woa-AUD72.img` md5 `2af5b557…`；`/private/tmp/mk_aud72_variants.py`、`/private/tmp/{run,pull,retry}_aud72.sh`。
  - **AUD72 部署/启动**：01:31:45 `/private/tmp/run_aud72.sh` 启动，待结果填 §216。判读：从 0x13 顺序看最后出现到哪个 stage（如仅到 0x17 无 0x18 → 卡在 `0x140026788`；到 0x20 无 0x21 → 卡在 `0x140029730`；见 0x24 → 重试死循环；见 0x12 且 w0!=0 → 得到错误码）。

## §216 AUD72 变体 J2 首次运行崩溃（stub 未保存 x30）+ 变体 J3（AUD73）修复重启

- **AUD72 启动/结果**：01:31:52 `BOOT_SENT`；probe 正常跑到 01:33:24.362 `S5g before AUCD enable prob=22`（qcadcm 已 prob=0、ADCM 子 PDO qcaucd prob=22），随后设备在 Enable AUCD 期间复位，01:33:44 回 recovery（dt=112s，`trace.txt` 末尾停在 S5g，无 `S5 after Enable AUCD`、无 `step_enable.txt`）。`/private/tmp/pull_aud72.sh` 已拉回现场（`roundAUD72/out/`）。
- **根因（AUD72 stub 缺陷）**：J2 的 17 个股调用前 marker stub 形如 `stp x0,x1; mov w0,stage; bl diag_helper; ldp x0,x1; b TARGET`——`bl diag_helper` 把 x30 改成了 stub 内返回点；随后 `b TARGET` 时目标函数返回（`ret`）跳回 stub 中段，重复 `ldp`/`b TARGET` 形成递归与栈破坏 → 系统在 `0x14002b010` 首个打点调用附近崩溃复位。
- **变体 J3（AUD73，unsigned `d6890553ff0767015e684b7625183cf8`，signed `1d4940954aef787d5e7584e4a6e8f8ce`，332752B）**：
  - 修复所有新 stub：`stp x0,x1,[sp,#-0x10]!; stp x30,xzr,[sp,#-0x10]!; mov w0,stage; mov w1,#0; bl diag_helper; ldp x30,xzr,[sp],#0x10; ldp x0,x1,[sp],#0x10; b TARGET`（32B/stub；epilogue stub `0x36` 36B 随后 `ldr x8,[x20]; b 0x14002b370`）。
  - 使用全新 stage 编号避免 AUD72 残留：**0x26..0x34** 对应 `0x14002b010` 的 15 个子调用/循环体 `0x14002a348`（0x26=0x140002868、0x27=0x140002170、0x28=0x14002ae58、0x29=0x140027a98、0x2a=0x140026788、0x2b=0x140026a80、0x2c=0x1400268a0、0x2d=0x14002e378、0x2e=0x14002e748、0x2f=0x14002aac8、0x30=0x140029558、0x31=0x140029498、0x32=0x140029630、0x33=0x140029730、0x34=0x14002a348）；**0x35**=`0x14002b298` 重试回跳；**0x36**=`0x14002b36c` 成功 epilogue。
  - 布局：stubs3 388B @`0x140056268..0x1400563ec`（c26..c30 共 11×32B + s36 36B，PAGEmbha 尾部）；stubs4 160B @`0x140058000..0x1400580a0`（c31..c35 共 5×32B，PAGEmbhd 尾部）；其余 helper/stubs/stubs2/old hooks 同 J；capstone 校验全部 hook 目标与 stub 指令。
  - `aud73_probe.ps1` md5 `4901694198fe54b37b54e0d559cd59be`；`000-aud73.cmd` md5 `9445036057207f7b4834ec57387e6224`；`touchdiag.ps1` md5 `2ce2cf9470d98a9c6ff9b3ef56070da8`；`uefi-odin-woa-AUD73.img` md5 `2af5b557…`；`/private/tmp/mk_aud73_variants.py`、`/private/tmp/{run,pull,retry}_aud73.sh`。
  - **AUD73 部署/启动**：01:34:30 `BOOT_SENT`（部署 md5 校验一致），结果待填 §217。

## §217 AUD73 首 boot 基线异常（AUD72 崩溃遗留 ConfigFlags=0 致启动期自动启动失败 prob=43；S9 已恢复）+ 第 2 次启动

- **AUD73 首 boot**：01:34:39 `BOOT_SENT` → 01:38:45 回 recovery（dt=246s）。probe 跑完 S0→S10，但结果无效：`S3 baseline prob=43`（正常应为 22=ConfigFlags=1 禁用），`S4 Enable qcsubsys` 用 `Enable-PnpDevice` 返回 OK 但 prob 仍 43，`qcsubsys/qcadcm/qcaucd` 全部 Stopped、ADCM/AUCD 子设备 LOCATE_FAIL，`Enable ADCM/AUCD ERR: 常规故障`，`E66_RESULT prob=-1 PS=locfail enumAucd=False`；无新 marker `{4f440026..36}`（qcaucd 未运行；DDC 中 0x10/0x11/4/6/7/8/9/a/e/f 均为 AUD71 遗留键）。
- **根因**：AUD72（J2）崩溃是 bugcheck `0x50 PAGE_FAULT_IN_NONPAGED_AREA`（wevt: 相关驱动 qcaucd8350.sys，minidump `121826-27328-01.dmp`，即 stub x30 递归/栈破坏），probe 未到 S9 就中断，`ACPI\QCOM1A1B\1` 的 `ConfigFlags` 保持 0；AUD73 启动时 Windows 在 probe 投票/启用之前自动启动 qcsubsys → 失败 `CM_PROB_FAILED_POST_START(43)`，后续 Enable-PnpDevice 对已失败设备不重新启动（prob 仍 43）。另：系统时钟在 01:36:02 被校正（wevt Kernel-General 时间更改事件），导致 trace 中 `S4→S5 elapsed=1081s` 属跨校时假象，实际 Enable 仅数秒。
- **恢复**：AUD73 probe 走到了 S9：`S9 Set ConfigFlags=1 OK`（ACPI\QCOM1A1B\1）与两条 `S9b CFG1 OK`（ADSA/QCOM1A22、ADCM/QCOM1AC1）于 01:37:50 成功写入，恢复了以往“启动时禁用、probe 投票后再 Enable”的安全基线；`/private/tmp/pull_aud73.sh` 已拉回现场（`roundAUD73/out/`、`/private/tmp/SYSTEM.aud73post`、`OdinStage3.aud73.log`）。
- **AUD73 第 2 次启动（同 J3 镜像）**：01:40:04 `/private/tmp/retry_aud73.sh` `BOOT_SENT`；预期基线 prob=22，probe Enable qcsubsys 成功后再启用 ADCM/AUCD，读取新 marker `{4f440026..36}`。结果待填 §218。



## §218 AUD73（J3）第 1–4 次启动结果 + 静态定位 0x14002e748 失败/cleanup 死锁 + AUD74（J4）方案

- **AUD73 第 1 次 boot（01:34:39，J3 signed md5 `1d4940954aef787d5e7584e4a6e8f8ce`）**：AUD72 崩溃遗留 ConfigFlags=0 → Windows 启动期自动启动 qcsubsys 失败（基线 prob=43，Enable-PnpDevice 返回 OK 但 prob 仍 43，qcadcm/qcaucd Stopped，ADCM/AUCD 子设备 LOCATE_FAIL），无新 marker 0x26+；probe 走到 S9 成功恢复 ConfigFlags=1（`S9 Set ConfigFlags=1 OK` + 两条 S9b），01:38:45 recovery。备注：wevt 显示时钟 01:36:02 被校正，trace elapsed 1081s 为跨校时假象。
- **AUD73 第 2 次（01:40:04 retry）**：58s 早期复位（Stage3 未消费 cmd）。
- **AUD73 第 3 次（01:41:11 retry）**：OdinQueue cmd 已在首 boot 被消费，Stage3 未跑 probe；约 12min 后 01:53:18 回 recovery（无新 minidump，Windows 自身重启）。教训：已消费 cmd 后必须重新 `run_audXX.sh` 入队，retry 仅用于 58s 早期复位且 Stage3 未消费。
- **AUD73 第 4 次（01:55:22 run → 58s 早期复位 → 01:56:28 retry → 02:05:37 recovery dt=549s）成功**：
  - `S3 baseline prob=22`；`Enable qcsubsys`、`Enable ADCM OK 3.23s`、`Enable AUCD OK 2.58s`；`E66_RESULT prob=0 PS=cr=37 enumAucd=False`；S10 prob=0。
  - 新 marker：**0x26,0x27,0x28,0x29,0x2a,0x2b,0x2c,0x2d,0x2e,0x36 均为 0**；**无 0x2f/0x30/0x31/0x32/0x33/0x34/0x35**；**无 0x12**；旧 0x10/0x11 为 AUD71 遗留。
  - 判读：`0x14002b010` 依次通过 0x140002868、0x140002170、0x14002ae58、0x140027a98、0x140026788、0x140026a80、0x1400268a0、0x14002e378，进入 stage 0x2e=`0x14002e748`；`0x14002e748` 返回 **w0≠0** → 0x14002b18c 跳错误路径 0x14002b2c8 → 日志 → 0x14002b36c（触发 0x36）→ 置 [0x1400171fc]=1 → 调 cleanup `0x14002b418`，**清理阶段卡死不返回**（无 0x12），`0x14004c630`/子枚举线程死锁，仍无 EC87/Enum AUCD。
  - 拉回现场：`out/umdtest/roundAUD73/out/`、`/private/tmp/SYSTEM.aud73post`、`/private/tmp/OdinStage3.aud73.log`。本 boot cmd 启动（Win 时钟）01:53:39、probe 结束 01:59:53（共 374s，420s 兜底仅余 46s）；probe 自身 shutdown 后约数分钟才回 recovery，疑似 qcaucd 死锁线程拖慢关机。下轮保留 ping 420 兜底以免打断 probe。
- **静态分析（J3 驱动）**：
  - `0x14002e748` 依次：`bl 0x1400271b8`→w19；查 [0x140017304] 选表（=1 用 0x140016070 动态表，否则 0x140014170 静态表）调 cb1(x0=0,x1=0)（结果丢弃）；`bl 0x14002e8f8(sp+0x20)`→w22；调 cb2(x0=0,x1=sp+0x20)→w20；`bl 0x140027068(sp)`→w19；`bl 0x140027360()`→w0；返回 `w19|w22|w20|w0`。AUD73 只有 0x1400271b8/2e8f8/27068/27360 可能决定非零（cb1 返回值不参与 OR）。
  - `.data` 初始 [0x140013f80]=0x300000001（低 32 位=1）；`0x14002e378` 调 0x140022c60(3,0) 取指针 0x140013f80 检查 `[ptr]==1` 后把平台 ops 表 0x140013ed0 拷到动态表 0x140016070，置 [0x140017308]=0x140013f80、[0x140017304]=1。平台 ops 表：cb1=0x140022940、cb2=0x140022bd0（恒返 0）、+0x30=0x140022c60（0x14002e8f8 用 w0=4 查询状态结构并拷贝 0x18B）、+0x18=0x140022b40（cleanup 调）。静态表 fallback cb2=0x14002e110 恒返 -1。
  - `0x140026a80` 用 0x140002498 分配 0x18 字节存 [0x140057028]（+0 初值=[0x140017210]、+8 mutex、+0x14 refcount）；`0x1400271b8`/`0x140027360` 依赖该 ctx（NULL 返 -5）；`0x140027068` 调 0x14001a360/0x14001a4f8（[0x140057000] 状态/设备接口路径）。
  - cleanup `0x14002b418`：4 槽清零 → `0x14001af60` → 0x140022b40(cb +0x18) → 清 [0x140017310..] → `0x14002e4c8` → `0x140026998` → `0x140026bd0` → `0x140026788(2,0)` → 释放 [0x140015ea0] → `0x140002310`（全局池清理）：加锁 [0x140015ba0]、清 [0x140015ba8]=0、解锁、若 [0x140015b98] event 非空则 `0x140002a28(event, w1=0x7fffffff 秒)` 无限等待；event 只在 refcount/工作项回收时被 set，若计数为 0 则**永久阻塞**。高度怀疑 AUD71/AUD73 均卡死于 `0x140002310`（0x14002b694 调用）。
- **AUD74 变体 J4 方案（本次构建）**：在 J3 功能补丁基础上（保留 0x14004e8f8 mov w2,#1 等全部非 hook 补丁，丢弃旧 marker hooks、重写精简 stubs）：
  - `0x14002e748` 内部子步返回值 marker：0x37=0x1400271b8 返回；0x38=cb1 返回、0x3e=cb1 地址低 32；0x39=0x14002e8f8 返回；0x3a=cb2 返回、0x3f=cb2 地址低 32；0x3b=0x140027068 返回；0x3c=0x140027360 返回；0x3d=最终 OR(w9) 值。
  - cleanup 路径 marker：0x40=进入 0x14002b418（hook 0x14002b3c0）；0x41=cb 0x140022b40 返回后（0x14002b538）；0x42=0x14002e4c8 前（0x14002b588）；0x43=0x140026998 前（0x14002b61c）；0x44=0x140026bd0 前（0x14002b620）；0x45=0x140026788(2,0) 前（0x14002b650）；0x46=0x140026788 返回值（0x14002b654）；0x49=进入 0x140002310（0x14002b694）；0x47=0x140002310 内 wait 前记录 [0x140015b90] 计数（hook 0x1400023d8）；0x48=wait 返回状态（hook 0x1400023e0）；0x4a=0x140002310 返回（0x14002b698）。
  - **同时把 0x1400023d8 的无限等待改为 2 秒超时**（stub 中 mov w1,#2 后回 0x1400023dc）：避免 cleanup 死锁，让 0x14002b010 返回错误并观察 0x14004c630 线程后续行为。
  - 线程进度 marker：0x4b=0x14002b010 返回（hook 0x14004c888，含 w0 错误码）；0x4c=0x14004c630 返回（hook 0x140049b98，含 w0）。
  - 配套：`ping -n 420` 兜底保持不变（probe 全程约 374s，不能缩短）；probe 仍 S9 恢复 ConfigFlags=1；若 2s 超时解锁 cleanup，预计关机也能加速；成功结果回填下一节。
## §219 AUD74 真机两次（Q2QCRS11 缺音频 ACPI；DEBUG UEFI 下 Enable AUCD 崩溃 → J4 stub_h3/h4 破坏寄存器根因）

- **AUD74 第 1 次（Q2QCRS11 UEFI，02:24:44→02:28:43 recovery，dt=239s）**：Windows 成功启动并执行 `000-aud74.cmd`，但 trace 显示 `S3 baseline prob=-1`、`Enable qcsubsys/ADCM/AUCD` 全部 `prob=-1`、`AUCD=ABS`，J4 新 marker `0x37..0x4c` 全部无输出。
  - 根因：`out/uefi-odin-woa-Q2QCRS11.img`（md5 `0984d51ad2e9cdd4d8816b5cbd5e6e99`，Dec17 00:35 构建）早于 `SSDT_AUDIO.asl` v6（Dec17 16:40 发布 QCOM1A1B + SLM1/ADCM/AUCD/QCRT）与 `AcpiTables.inf` 更新（Dec17 04:04），不含音频 ACPI 设备，`CM_Locate` 失败。**此后所有音频轮统一用含 SSDT_AUDIO v6 的 DEBUG UEFI（md5 `2af5b5574cafa9995c00e46bc778b94f`），不再用 Q2QCRS11 跑音频。**
  - 该次 Q2QCRS11 启动顺带清理了 AUD73 遗留的 NTFS 脏标志（之后 `mount.ntfs rw` 恢复正常）。
- **AUD74 第 2 次（DEBUG UEFI 2af5，02:30:45→02:32:37 recovery，dt=112s）**：音频设备枚举正常（S3 baseline prob=22；Enable qcsubsys prob=0；Enable ADCM prob=0），**在 Enable AUCD（S5g 02:32:15.617 之后、S5h 之前）发生 crash/reboot**：无新 marker 输出、无 Minidump、SYSTEM hive 脏写入（md5 `eb4e2e441affca5ecbd0b1cd0d28c5d3`，`/private/tmp/SYSTEM.aud74b`）。
  - **J4 crash 根因（静态反汇编审计）**：J4 stub 寄存器保护不全。`stub_h3`（hook `0x14002e81c` 原 `mov w22,w0`，位于 `ldr w8,[x25,#0x304]`/`ldr x9,[x21,#0x20]` 之后）调用 diag_helper 破坏 x8/x9 且未保存 → 返回 `0x14002e820` `cmp w8,#0` 用垃圾 w8 非零 → `csel x19,x9,x8,ne` 选垃圾 x9 → `blr x19` 崩溃；`stub_h4`（hook `0x14002e854` 原 `mov w20,w0`，位于 `0x14002e844-850` 加载 x8,x9,x10,x11 之后）破坏 x8-x11 → 返回 `0x14002e858` `stp x8,x9,[x11]` 写垃圾地址崩溃。其余 stub 已核对（T2B418/T2E4C8/T26998/T26BD0/T2310 无参数；T26788 需 w0/x1，J4 stub_c5 已保存）。
- 教训：diag_helper 会破坏 x0-x15（含 x8-x11），任何 hook stub 必须全量保存/恢复 x0-x15+x30（J5 起统一 `SAVE_ALL`/`RESTORE_REGS`）。

## §220 AUD75/J5 构建与两次实测（全寄存器保护修复 + force e8cc/2s 超时仍 crash）

- **J5 构建**（`/private/tmp/diag75/`、`/private/tmp/mk_aud75_variants.py`；`out/umdtest/roundAUD75/`）：
  - 全新 `diag.s`：所有 stub 用统一 `SAVE_ALL`（`sub sp,#0x90` + 保存 x0-x15 + x30）与 `RESTORE_REGS`+`DONE_REGS`；call 型 stub 恢复参数后 `bl` 目标再 `ldr x30,[sp,#0x80]` 返回。
  - 保留 J3/J4 全部非 hook 功能补丁（`0x1400412f4`、`0x140041550`、`0x14004f718`、`0x14004f848`、`0x14004f9ac`、`0x140044eb0`、`0x140044f50`、`0x14004f5cc`、`0x14004e8f8`）。
  - **新增 force 补丁 `0x14002e8cc: 0x52800000`（`mov w0,#0`）** 强制 `0x14002e748` 返回 0 使 `b010` 继续后续阶段；**`stub_w0` 将 `0x1400023d8` 无限等待改为 `mov w1,#2`（2 秒超时）** 尝试解除 cleanup 死锁；新增 7 个后续阶段 hooks（stub_d0..d6：`0x14002b19c/1ac/1b8/20c/234/270/3f4` → marker 0x4d,0x4e,0x4f,0x50,0x51,0x52,0x54）与 r0/r1（`0x14004c888`/`0x140049b98` → 0x4b,0x4c）。
  - 产物：`qcaucd8350.sys` signed md5 `7816ed62f26bce0998a28ad6f1412289`（unsigned `/private/tmp/qcaucd8350_aud75_J5.unsigned.sys` md5 `36fcdd72ee31b775847e32369dc524c9`）、`aud75_probe.ps1` md5 `c8368ac4ed13784d436a13b735100d9a`、`000-aud75.cmd` md5 `cc973bb05f1be787cd244197a1af3261`、`touchdiag.ps1` md5 `2ce2cf9470d98a9c6ff9b3ef56070da8`、`uefi-odin-woa-AUD75.img` md5 `2af5b5574cafa9995c00e46bc778b94f`（=DEBUG 2af5，含 SSDT_AUDIO v6）。脚本 `/private/tmp/{run,pull,retry}_aud75.sh`，`analyze_aud.py` 加入 marker 4d..54。
- **AUD75 第 1 次（02:36:09 run → 59s 早期复位；02:37:27 retry → 02:41:20 recovery，dt=233s）**：首 boot 59s 早期复位，Stage3 未消费 cmd（`000-aud75.cmd` 仍在 OdinQueue）；retry 成功进入 Windows，probe 完整跑完并**干净关机（dt=233s，无死锁）**。但 S3 baseline prob=43、Enable qcsubsys/ADCM/AUCD 均 `prob=-1/LOCATE_FAIL cr=13` → S9 前为 J4 crash 遗留（设备 ConfigFlags=0/半启用），J5 驱动未加载、marker 全无；probe S9 已成功恢复 ConfigFlags=1（`S9b CFG1 OK` ADSA/ADCM）。拉取 `roundAUD75/out/`，`/private/tmp/SYSTEM.aud75post` md5 `4410986c63852d4b851e9f20d94c2529`。
- **AUD75 第 2 次（干净 ConfigFlags=1 状态 redeploy：02:41:44→02:43:31 recovery，dt=107s）**：启动越过早期复位窗口，probe 正常开始；`S3 baseline prob=22 → Enable qcsubsys prob=0 → Enable ADCM prob=0` 全部正常；到达 `S5g before AUCD enable prob=22`（trace 最后一行）后**再次 crash/reboot**，S5h 未写出、无 Minidump、C:\aud75 有 13874B trace（已 pull 至 `/private/tmp/aud75b_trace.txt` 261 行）。
  - 结论：J5 相比 J3（AUD73 prob=0 跑完）的差异为 force e8cc=0（继续后续 2aac8/29558/29498/29630/29730/2a348 阶段）、2s 超时 unblock cleanup 与新 hooks。stub 已全寄存器保护，故高度怀疑 **force e8cc=0 让 b010 进入后续阶段后崩溃**，或 2s 超时解除 cleanup 死锁后 UAF/二次崩溃。→ AUD76/J6 先回退此两项，仅在 J3 已知安全路径取 marker。
## §221 AUD76/J6 两次实测 + 根因更正（代码洞穴越界覆盖 PE 节数据/不可执行页，而非寄存器保存）+ AUD77/J7 构建与启动

- **AUD76/J6 构建**（`/private/tmp/diag76/`、`/private/tmp/mk_aud76_variants.py`；`out/umdtest/roundAUD76/`）：回退 J5 的 force `0x14002e8cc=0` 与 2s 超时（恢复 0x14002e8cc 原 `mov w0,w19`、stub_w0 恢复 `mov w1,#0x7fffffff` 无限等待），只保留 h1..h7（0x37..0x3d、0x3e/0x3f）、c0..c8（0x40..0x46、0x49、0x4a）、w0/w1（0x47、0x48）marker；`qcaucd8350.sys` signed md5 `ed81616bfbd428c7e9ed1101b4b84195`（unsigned `4d80dfb693e04f43863fee054ec4cede`），`aud76_probe.ps1` md5 `a2b33c5fdf82a8c46369c67ceee09f89`，`000-aud76.cmd` md5 `cb23d510aee0f21ab805f19bc1c08a8a`。
- **AUD76 实测**：
  - 第 1 次 02:44:57 boot → 61s 早期复位（cmd 仍在 OdinQueue）；retry 02:46:09 → 02:49:59 recovery dt=230s。trace 为 S3 baseline prob=43、qcsubsys/ADCM/AUCD 全 LOCATE_FAIL（AUD75#2 crash 遗留 ConfigFlags 脏状态），无 J6 marker；probe S9 成功恢复 `ConfigFlags=1` 并干净关机。
  - 重新部署第 2 次 02:50:16 boot → 02:52:06 recovery dt=110s：`S3 baseline prob=22 → Enable qcsubsys prob=0 → Enable ADCM prob=0 → S5g prob=22` 全部正常，`S5g`（02:51:46.195）后约 20s **再次 crash/reboot**（无 S5h、无 Minidump、无 DDC 输出）。
- **根因更正（关键）**：不是 stub 寄存器保存问题，而是 **J4/J5/J6 的 SAVE_ALL 大桩超出各节 RawData 零填充洞穴，mk 脚本 `va2fo` 按扁平文件偏移连续写入，越界覆盖了下一节的真实代码/数据**：
  - `stubs.bin` 624B 写于 0x140040700（PAGE 节，vs=0x6e4、raw 至 RVA 0x40800）→ 尾部 0x40800..0x40970 越界写入 PAGEacd 节开头（0x140041000..0x140041170），破坏 qcaucd 代码。
  - `stubs2.bin` 820B 写于 0x1400542d0（PAGEacd 节 raw 至 RVA 0x54400）→ 尾部越界写入 PAGEmbha 节开头 0x204 字节。
  - `stubs4.bin` 904B 写于 0x140058000（PAGEmbhd 节 vs=0x10、rs=0x200、属性 `0xC0000040`=RW 数据**不可执行**）→ 既覆盖 RW 数据又越界写入 INIT 节开头；cleanup 路径 `0x14002b694` 总是执行 stub_c7（0x140058000），NX 执行违例 → 约 20s 后 bugcheck 重启。J3（AUD73）的桩只有 172B 且 0x31..0x35 从未被执行，侥幸未触发；J3 也覆盖了 0x140058000 的 0x10B（该 16B 数据原为全零）。
  - 教训：patch 必须校验编辑范围位于所属节 RawData 内且原始字节为 0，不得跨节写入；可执行洞穴必须位于带 EXECUTE 属性的节内。
- **AUD77/J7 构建（修复洞穴越界）**：`/private/tmp/diag78/`（新紧凑方案）：
  - 共享 `common_do` 仅 96B（保存/恢复 x0-x15+x30 后调 `diag_helper(stage,arg)`）；`diag_helper` 136B 置于 PAGE 节零填充 `0x1400406f0..0x140040778`，`common_do` 置于 `0x140040778..0x1400407d8`（均在 raw 0x1400406e2..0x140040800 零区内）。
  - 18 个紧凑桩共 352B 置于 PAGEacd 节零填充 `0x140054230..0x140054390`（raw 零区 0x140054222..0x140054400）；每个桩 16–28B：h1..h7 在原指令前修改目标寄存器后 `b common_do`（common ret 回原 hook 下一条），cleanup 尾调用桩 c0/c2/c3/c4/c5/c7 用 `stp x30,[sp,#-16]!` 保存原返回地址→`bl common_do`→恢复 x30→`b TARGET`。**完全不再触碰 0x140058000**（校验保持原始 0x0）。mk 脚本加入原始字节全零与 RawData 边界断言、hook 原指令字校验。
  - `qcaucd8350.sys` signed md5 `5edaea8bcefd517a1b2e83c9b00e89c4`（unsigned `9c4410f6ae7f6521f783da53f5801f93`）；`aud77_probe.ps1` md5 `9bff8236e830113409642eea978265ff`；`000-aud77.cmd` md5 `c9dd2934f5bdf0f5f3e940b9cd0b476a`；`uefi-odin-woa-AUD77.img` md5 `2af5b5574cafa9995c00e46bc778b94f`。脚本 `/private/tmp/{run,pull,retry}_aud77.sh`。
  - **AUD77 启动**：第 1 次 02:55:44 boot → 58s 早期复位（cmd 仍在队列）；02:56:50 retry 启动，至 02:58:24 已越过 60s 窗口仍在运行。结果待填 §222。


## §222 AUD77/J7 干净轮实测与回调链定位（03:01–03:16）

- **AUD77 三次启动**：
  - 第 1 次 02:55:44 boot → 58s 早复位（Stage3 未消费 cmd，OdinQueue 仍有 000-aud77.cmd）。
  - retry 02:56:50 → 03:00:46 recovery dt=236s：prob=43 恢复轮（AUD76#2 crash 遗留 ConfigFlags 脏），qcsubsys/ADCM/AUCD 均 LOCATE_FAIL、无 J7 marker；probe S9 恢复 ConfigFlags=1 后干净关机。
  - 重部署 03:01:01 boot（干净状态）→ 03:10:19 recovery **dt=558s**（cleanup 死锁，wait 420s 兜底后关机），`S3 baseline prob=22` → `Enable qcsubsys prob=0 (3.98s)` → `Enable ADCM prob=0 (3.48s)` → `Enable AUCD prob=0 (2.28s)` → `S5i AUCD=ABS` → `S9a after skip prob=0 PS=cr=37` → `S10 end prob=0`。**J7 洞穴修复验证成功：Enable AUCD 不再崩溃**。
- **J7 markers**（`out/umdtest/roundAUD77/out/trace.txt`）：
  - `0x37`（stub_h1 @0x14002e7a8，紧接 `bl 0x1400271b8` 后 `mov w19,w0`）= **0xFFFFFFF1 (-15)** → `0x1400271b8` 返回 -15。
  - `0x38..0x3D` 缺失：`0x14002e748` 在第一个子调用 0x1400271b8 返回非零后立即走错误路径，h2..h7 未执行。
  - cleanup 侧 `0x40,0x41,0x42,0x43,0x44,0x45,0x46` 均为 0；`0x49=0`；`0x47=0`（[0x140015b90]）；无 `0x48`（wait 未返回）、无 `0x4a`（0x140002310 未返回）→ 死锁在 0x1400023d8 的无限 wait（同 J3）。
  - 注意：0x4..0x11、0x26..0x2e、0x36 是 AUD73 遗留 registry 键，J7 未覆盖。
- **静态定位（0x1400271b8 → 0x140047b90 → 0x140046b40）**：
  - `0x1400271b8`：读 `[0x140057028]` ctx，`bl 0x1400028e0` 返回 0，`[ctx+0x10]==0`、`[ctx]==2` → 构造 `{cmd=8, ptr=sp+0x10}`，`[sp+0x10]={3,1}`，取回调 `[0x140017200]`（非零即此，否则 fallback 0x14002b7c0 返 -7），经 `[IAT+0x2a8]` thunk 后 `blr x19(sp)`，返回即 w19。
  - `[0x140017200]` 由 dispatcher `0x14002d620` case 0x601 经 setter `0x14002c278` 写入；dispatcher 由线程函数 0x140049b94 的 `bl 0x14004c630(ctx)` 调用，回调固定为 `0x140047b90`（0x140049b58-60 写 [ctx+0x178]）。线程入口 0x140049ac0 先 `bl 0x140047008` 初始化 RPE 状态，成功（否则不达 0x140049b94）。
  - `0x140047b90`: `[x0]=8` → case 8；`[x0+8]=sp+0x10`，`[sp+0x10]=3` → w24=1（4→2，其余 -15）；`[sp+0x14]=1` 非零 → `bl 0x140046b40(w0=1)`；若返回非零 w21 → 记录 log 0x37(w5=w21) → **w20=-15 返回**。即外层恒返 -15，不能由此反推 46b40 具体错误码。
  - `0x140046b40` 五步任一非零即失败：①`[0x1400174c8]` 经 `0x140005b80(x0,0)`（x0=0→0xC000000D；否则调 IAT+0xb8 锁）②`ldrb [0x1400174d0]`（0→0xC0000001；该 byte 由 `0x140046198` 初始化最后一步 `strb #1,[x19,#0x10]` 在 0x1400462d8 写入，前提是 0x140044b78/0x1400455d0 均成功）③`bl 0x14004f068(0xe,1)`（ETW/事件分发：需 ETW 句柄 `[0x140017568]` 非零，否则 0xC0000001）④`[0x1400174f8](3, sp)` 回调，返回 w19 与 `[sp+0x2c]` w6 ⑤`0x140005c58([x20+8])` 解锁（x0=0→0xC0000001；否则 IAT+0x110 >0 时置错误码）。
- **AUD78/J8 构建（待启动）**：在 J7 全部 18 hooks + 9 项非 hook 补丁基础上，于 PAGEmbha 可执行洞穴 `0x140056268..0x140056318`（176B，raw 零区、ch=0x60000020、不碰 0x140058000）新增 11 个紧凑桩（stage 0x55..0x5f）：0x55=b9c(5b80 返回)、0x56=bdc(ldrb 4d0)、0x57=c28(4f068 返回)、0x58=c6c([0x174f8] 指针低32)、0x5a=c8c(w6=[sp+0x2c])、0x59=c90(blr x19 返回)、0x5b=cfc(5c58 返回)、0x5c=d00(46b40 返回 w19)、0x5d=470e4(46198 返回)、0x5e=4708c(44968 返回)、0x5f=47d68(47b90 收到的 46b40 返回)。校验 RawData 边界+全零+新 hook 原指令全匹配。产物 `out/umdtest/roundAUD78/`：`qcaucd8350.sys` signed md5 `34d179cab9402dbb6e8ccf464a136479`（unsigned `/private/tmp/qcaucd8350_aud78_J8.unsigned.sys` md5 `a821c61ba87348d67991f8413116544c`）、`aud78_probe.ps1` md5 `63da499d66dd00de6aa8552ec5f7d0ff`、`000-aud78.cmd` md5 `802cbef3e9851b84e7ce6f7fa08c0c6c`、`uefi-odin-woa-AUD78.img` md5 `2af5b5574cafa9995c00e46bc778b94f`。脚本 `/private/tmp/{run,pull,retry}_aud78.sh`。


## §223 GPU Round H13（FL10_0 P1 特性覆盖，ESP-run 变体；03:13:59–03:16:43）— 3 项新 PASS，暴露 4 项 UMD/probe 缺口

- **部署前状态**：AUD77 后 NTFS 为脏（recovery 下 `/mnt/win` fuseblk ro），`deploy_h13.sh` 因 `NOT_RW` 中止；按 §161 原生块级流程运行 `/private/tmp/recover_rawfix.py`（pull SYSTEM md5 `2cde8a4b98ebb1e3c0c3dd52c6bd72da`，仅 raw dd 1 个簇 vcn=6180/lcn=7056060 修改 EarlyAttempts 2→0；新 SYSTEM md5 `401fa3a937b1a8150f47ad9a265662f9`；ConfigFlags 已=1 无改；未 fsck/未改 MFT）。H13 改为 **ESP-run 变体** `/private/tmp/000-h13-esp.cmd`（md5 `873a40bfb7baa51d5a6d19d9b920eff4`）：probe/exe 放 `S:\H13\bin`（d3dprobe9 `1cea5457…`、d3dprobe8 `bf608b04…`、d3dtest `474b4fc…`），cmd 自行 touch `C:\ProgramData\topaz\umd.log.enable`、跑 probe9 9 项（带日志）→回归→删日志标志→重复 9 项→30x tri 压测→收集；900s watchdog。UMD 保持 H11/H12 `q2qa660umd.dll` md5 `029b45633e519f1cd784162fb9dd5462`，未动任何 `.sys`/分区。boot Q2QCRS11 03:13:59 → recovery 03:16:43 dt=164s（Windows status 起始钟 3:05:42，随后时间同步跳至 ~3:15:5x；stress_done 3:15:55/done 3:15:56）。
- **结果（`out/umdtest/roundH13/out/`，两遍 t_* 与 t2_* 一致除注明外）**：
  - PASS：`tex1d`（x4 红/x12 绿）、`tex3d`（4 层红/绿/蓝/白）、`large`（1920x1080 clear/read/draw/20 帧循环/不可变上传采样）均 rc=0 两遍一致 PASS。
  - PASS 回归：`d3dtest tri` rc=0、`probe8 msaa2`（含 4x/2x RGBA8、边缘覆盖、4x D24S8 depth）rc=0、`probe8 raster` rc=0、`probe8 shader2` rc=0；**30x d3dtest tri 压测 0 失败**；`dwm.exe`(1888)/`explorer.exe`(5536) 存活；`C:\woa-diag\dumps` 空；16 个 umd 日志已收集；结束时 `umd.log.enable` 已删（repeat/压测无日志），`C:\ProgramData\topaz` 留 16 个 umd-*.log。
  - FAIL `gs`：两遍均 **0xC000001D STATUS_ILLEGAL_INSTRUCTION**（rc=-1073741795），t_gs 停在 `gs.compile hr=00000000` 之后；新增 2 条 WER `AppCrash_d3dprobe9.exe…`（Report.wer 已拉回 `/private/tmp/h13_wer/`）：**故障模块 q2qa660umd.dll +0x13cc8c，异常 c000001d**（UMD 崩溃/UD2，不是系统 KMD 崩溃）。
  - FAIL `so`：`so.compile gs hr=0`，`so.create GS+SO hr=80070057`（E_INVALIDARG，gs=0）——`CreateGeometryShaderWithStreamOutput` 未支持/参数校验失败。
  - FAIL `a2c`：两遍一致 `a2c.off.control(full red): got=800000ff expect=ff0000ff` FAIL；`a2c.half`(red=128)/`a2c.quarter`(red=64) PASS → **AlphaToCoverageEnable=FALSE 被忽略**（alpha=0.5 仍被施加）。
  - FAIL `msaadepth`：首遍 `near_wins got=ff000000`(黑) FAIL、repeat `near_wins` PASS（偶发）；`front_wins` 两遍 `got=ff0000ff`(红) expect `ffff0000`(蓝) FAIL。
  - FAIL `raster2`：`wireframe` PASS；`slopeBias+100` got 红(control) expect 绿、`depthBias-10000` got 红 expect 蓝、`depthclip.on(z1.5)` got 绿 expect 黑 均 FAIL；`depthclip.off(z1.5)` PASS → 深度偏移/深度裁剪状态疑似未下传。
  - FAIL `msload`：probe9 HLSL 源码错误（`Texture2DMS<float4>.Load` 缺 sample 参数报 X3013；int2+samp 变体报 X4539 Unsized MSAA textures aren't supported on this target），属 probe 问题非 UMD。
- **后续**：已把 H13 产物/WER 交给 GPU 子代理离线分析并准备 H14（修 q2qa660umd.dll +0x13cc8c GS 崩溃（绝不允许非法指令崩进程）、SO E_INVALIDARG、A2C 关闭标志、raster2 depth bias/clip、核查 msaadepth 偶发/front_wins、修 probe9 msload HLSL；沿用 ESP-run；另清旧 WER）。H13 后设备 NTFS 恢复 rw（Windows 干净重启清脏标志），随即转回音频 AUD78/J8。


## 224. AUD78/J8 真机结果：qcaucd 侧全通，阻塞锁定 qcadcm 状态门（state != 5）；qcadcm 静态深挖 + AUD79/J9 诊断构建

- **AUD78/J8 真机轮**：部署 `roundAUD78`（qcaucd J8 signed md5 `34d179cab9402dbb6e8ccf464a136479`、qcadcm 原版 `470f95cfa6253147f5cc3b59220aa850`、probe md5 `63da499d…`、cmd `802cbef3…`、UEFI 2af5 `2af5b557…`）。03:17:22 BOOT_SENT → **03:26:27 recovery dt=545s**（cleanup 死锁 wait 420s 兜底）；probe：`S3 baseline prob=22` → `Enable qcsubsys prob=0 (3.92s)` → `Enable ADCM prob=0 (3.76s)` → `Enable AUCD prob=0 (2.51s)` → `S5i AUCD=ABS` → `S9a after skip prob=0` → `S10 end prob=0`。
- **J8 markers 解码（`out/umdtest/roundAUD78/out/trace.txt`，parse_markers.py）**：
  - `0x55=0`（46b40 step1 `0x140005b80` 取锁返回 0）
  - `0x56=1`（`[0x1400174d0]=1`，46198 已成功 QueryForInterface）
  - `0x57=0`（step3 `0x14004f068(0xe,1)` PoFxActivateComponent 返回 0）
  - `0x58=0xac84ae20`（`[0x1400174f8]` 回调指针低 32，带 KASLR slide，对应 qcadcm `0x14007ae20`）
  - **`0x59=0xC0000184`（qcadcm 回调返回 STATUS_INVALID_DEVICE_STATE）**
  - `0x5a=0`（w6=0）、`0x5b=0`（解锁 5c58 返回 0）、`0x5c=0xC0000184`（46b40 最终返回）、`0x5d=0`（46198 返回 0）、`0x5e=0x21770070`（44968 返回对象指针低 32）、`0x5f=0xC0000184`（47b90 收到 w21）
  - `0x37=0xFFFFFFF1 (-15)`（271b8 最终返回）；旧 `0x04..0x36`/`0x40..0x47,0x49` 为历史遗留键或 0，无 `0x38..0x3D`/`0x48`/`0x4a`。
  - **结论**：qcaucd `0x140046b40` 五步（锁→4d0 标志→PoFxActivate→qcadcm 回调→解锁）全部正常，唯一失败是 **qcadcm（ADCM）回调 `0x14007ae20` 的状态检查 `state==5` 不满足**（返回 0xC0000184）。
- **qcadcm（ADCM：Qualcomm Audio DSP and Calibration Manager，原版 md5 `470f95cf…`，643024B）静态分析**：
  - 回调 `0x14007ae20(w0=cmd, x1=struct*)`：①`bl 0x140006e18` 加锁读全局 state `[0x140027690+0x38]`（KMUTEX@0x140027690，IAT KeWaitForSingleObject/KeReleaseMutex）；`cmp w0,#5` 不等→返回 `0xC0000184`；②查 `[0x140027c08]` 对象有效，否则 `0xC0000001`；③cmd 1/2 处理 `[x1+0x10]` 写 {1/0, 6/1}；cmd 3/4 调 `0x14005f978(payload, len, msgid, out)`（msgid `0x0100100F`/`0x01001010`）向 ADSP/RPE 发送，失败返回 `0xC0000001`；cmd 5/6 同类发送。
  - 46b40 传入的 cmd3 载荷 20B（qcaucd sp+0x20 起）为 `{0x08001032, 0, 4, 0, 1}`（其中最后 4B=参数 1）；qcadcm 读 `[x1]=&payload, [x1+8]=0x14`。
  - state setter `0x140006e80`：w0==3 时 1→2、5→4；其他值直接写 `[0x140027690+0x38]`。state=1 由 D0Entry 尾 `0x14007cf20` setter(1) 写入；**state=5 只由 AudioDspInit `0x14007c980` 末尾 `0x14007cd70/74` setter(5) 设置**；失败路径在 AdcmInitRoutineForD0 `0x140007af4` 调 setter(1) 覆盖回 1，且该函数 `0x140007b38` **恒返回 0**（故 `Enable ADCM prob=0` 掩盖初始化失败）。
  - `0x14007c980 AudioDspInit(dev)` 流程（WPP 格式串已解码）：state 已 5→日志 `already in ADCM_STATUS_D0`；否则：
    1. `0x140068590` **AdcmDbInit**（失败 `0x14007caf8 b 0x14007cd94`）
    2. `0x140068ae0` **AdcmEndpointDbInit**（失败 `0x14007cb2c b 0x14007cd1c`）
    3. `0x1400806b8` AdcmGetWritableDeviceDirectory（失败只 log，不中止）
    4. `0x140061610` **gsl_init**（失败 `0x14007cb98 b 0x14007cd14`，w20=0xC0000001）
    5. `0x140089078` **AdcmRpeInit**（失败 `0x14007cbe0 b 0x14007cd10`）
    6. `0x140048800` **ats_init**（失败 `0x14007cc14 b 0x14007cd08`，w20=0xC0000001）
    7. 12 路 `0x14008a080` 循环（失败仅 log `GetEpGainStepTable failed`，不中止）
    8. `0x14007bfe0(dev,2)` **PublishDeviceInterfaceClass**（失败落至 `0x14007cd04 bl 0x140048ba8` 后 cleanup）
    9. `0x140001db8` gsl_enable_acdb_persistence（失败只 log 不失败）
    10. `0x14007cd70/74` setter(5) → 成功；末尾 `0x14007cd94..` 记录 `AudioDspInit(0x%x)` 并返回 w20。
  - qcadcm 已通过 `0x14007cfa0` 注册 DeviceInterface（含 `5be1e2d0-4323-4d19-81fe-5c4185ae7c05`），因此 qcaucd 的 `WdfIoTargetQueryForInterface(size=0x28)` 能成功拿到回调 `0x14007ae20`；该注册独立于 AudioDspInit 成功。postmon `IF_EC87=0`。
- **NTFS 状态澄清 + clean 轮**：AUD78 后 `/mnt/win` 显示 ro 其实是 `pull_aud78.sh` 遗留的 `mount.ntfs -o ro` 挂载（并非真脏）；仍按 §161 安全流程运行 `/private/tmp/recover_rawfix.py`（只 raw dd 1 簇 vcn=6180/lcn=7056060 offset 0x84，EarlyAttempts 2→0；SYSTEM md5 `12db63c6…`→`c9c29ef386b63e8fffe65d31dd75e644`；ConfigFlags 已=1；未 fsck/未改 MFT）。随后跑 ESP clean 轮 `/private/tmp/000-clean.cmd`（md5 `76bbb9362e0a97bdb4094a0cd72260b2`；03:29:01 boot Q2QCRS11 → 03:30:47 recovery dt=106s；`S:\CLEAN\status.txt` start 3:21:51/ready 3:21:53/shutdown 3:21:57）；recovery 下 `umount /mnt/win; mount.ntfs /dev/block/sda35 /mnt/win` → **fuseblk rw**（RW_OK）。
- **AUD79/J9 构建（qcadcm 诊断补丁，待跑）**：以原版 qcadcm8350.sys 为基，在 `.text` VirtualSize 内零字节对齐洞穴加 7 个桩（F0..F6）：
  - `0x140001044`(F0: movz w20,#0xF0; b 0x14007cd88)、`0x14000104c`(F1: #0xF1→0x14007cd94)、`0x140001054`(F2: #0xF2→0x14007cd1c)、`0x1400010a8`(F3: #0xF3→0x14007cd14)、`0x1400010b0`(F4: #0xF4→0x14007cd10)、`0x1400010b8`(F5: #0xF5→0x14007cd08)、`0x1400011a4`(F6: movz w20,#0xF6; bl 0x140048ba8; b 0x14007cd08)。
  - 7 个失败出口 branch/bl 原位全部断言匹配：`0x14007ca58`(0x140000cc)→bl F0、`0x14007caf8`(0xa7)→F1、`0x14007cb2c`(0x7c)→F2、`0x14007cb98`(0x5f)→F3、`0x14007cbe0`(0x4c)→F4、`0x14007cc14`(0x3d)→F5、`0x14007cd04`(0x97ff2fa9)→F6。
  - 功能 patch：`0x140007af0` `mov w0,#1`(0x52800020)→`mov w0,w19`(0x2a1303e0)（把 AudioDspInit 返回的诊断码 0xF? 经 setter 写入 state）；`0x14007ae68` `ldr w20,[0x14007b12c]`(0x18001634)→`mov w20,w0`(0x2a0003f4)（state!=5 时回调直接返回 state 值，供 qcaucd 0x59 marker 捕获）。
  - 断言：洞穴均在 `.text` 且 EXECUTE、全部在 VirtualSize 内、原字节全 0。osslsigncode 重签：`out/umdtest/roundAUD79/qcadcm8350.sys` signed md5 **`ca92ea1d0395094834b223dacadf592d`**（unsigned `c89c5238e83eb28420f2df57b84966c7`）；qcaucd 沿用 J8 `34d179…`；`aud79_probe.ps1` md5 `3680dfe62315c80ec8008733d29061af`、`000-aud79.cmd` md5 `cd6344d0d2bbfddcb94e27f24babcb3b`、UEFI 2af5。脚本 `/private/tmp/{run,pull,retry}_aud79.sh`。
  - 预期 marker 0x59：`0xF0`=AudioDspInit 参数/dev 无效；`0xF1`=AdcmDbInit 失败；`0xF2`=AdcmEndpointDbInit 失败；`0xF3`=gsl_init 失败；`0xF4`=AdcmRpeInit 失败；`0xF5`=ats_init 失败；`0xF6`=PublishDeviceInterfaceClass 失败；`1`=AudioDspInit 未被调用（D0Entry 直接 state=1）；`0`=state=5 成功进入 `0x14005f978`（继续看 0x59 实际返回）。


## 225. GPU H14 真机验证：主要缺陷全部修复（msaadepth/a2c/raster2/msload/GS/SO 不再崩溃），仅 GS/SO 错误码 runtime 映射问题

- **H14 部署与运行**：clean 轮后 `/mnt/win` rw（`umount; mount.ntfs` 默认挂载成功，之前的 ro 实为 pull 脚本遗留 ro 挂载）。`out/umdtest/roundH14/deploy_h14.sh`：`rwcheck=RW_OK`；host 侧把 `SYSTEM.h14` 的 `Q2qA660Pnp\Parameters\EarlyAttempts=0/RebootAtSec=0`（HIVEOUT 确认）并写回设备 SYSTEM；更新 UMD `C:\Windows\System32\q2qa660umd.dll` md5 **`a490f30bbba0a81185e8d3fbf52fb930`**；probe9 `334dbceb6ef33aa587359dd7dbf09020` / probe8 `bf608b04…` / d3dtest `474b4fc…` 放 `S:\H14\bin` 与 `C:\woa-diag`；cmd `000-h14.cmd` md5 `954ffbd43c156e53adf447693b3ba6ee`。**03:31:06 BOOT Q2QCRS11 → 03:33:32 recovery t=135s**；设备文件 `umd_md5.txt` 确认 UMD=`a490f30b…`、probe9=`334dbceb…`、probe8=`bf608b04…`、d3dtest=`474b4fc…`；Windows 时间 3:22:50 start / 3:22:55 ready / 3:32:50 done。
- **结果（`out/umdtest/roundH14/out/`，status.txt + t_* 首遍与 t2_* 重复一致）**：
  - **PASS 两遍（rc=0）**：`tex1d`、`tex3d`、`large`（1920x1080/clear/draw/20 帧/不可变上传采样全 PASS）、**`msaadepth`**（near_wins 红 + front_wins 蓝全 PASS，偶发黑已消失）、**`a2c`**（off=800000ff PASS；half=bf000080 red=128 PASS；quarter=cf000040 red=64 PASS）、**`msload`**（`Texture2DMS<float4,4>` compile/create/load(s0,s1) got=ffbf8040 expect=ffbf8040 PASS，新 LD_MS/MSAA-SRV 路径硬件验证成功）、**`raster2`**（wire solid_px=1352 wire_px=154 PASS；slopeBias control(red)/+100(green) PASS；depthBias+10000(red)/-10000(blue) PASS；depthclip.on(z1.5→黑)/off(z1.5→红) PASS）。
  - **回归 PASS**：`d3dtest tri` rc=0（像素 ff4080ff 正确）、`probe8 msaa2` rc=0（4x RGBA8/边缘覆盖/4x D24S8 depth 全 PASS）、`probe8 raster` rc=0（scissor/cull PASS）、`probe8 shader2` rc=0（ddx/loop/branchCb/discard/clip 全 PASS）；**30x d3dtest tri 压测 0 失败**；dwm.exe(1736)/explorer.exe(5464) 存活；`C:\woa-diag\dumps` 空；WER diff vs before H14 为空（无新 AppCrash）；UMD 日志共收集 24 个（`out/logs/umd-*.log`，两遍 probe 共 22 进程日志）。
  - **唯一失败项 `gs`/`so`（两遍均 rc=1，但不再崩溃）**：`gs.compile hr=0` 后 `gs.create hr=887a0005 gs=0`；`so.create GS+SO hr=887a0005 gs=0`。UMD 日志确认 DDI 已执行且 SetError 被调用：`CreateGeometryShader: GS unsupported on freedreno/ir3 -> E_NOTIMPL` + `SetError 0x80004001 in CreateGeometryShader:758`（WithStreamOutput 同 `0x80004001` line 924），**H13 的 q2qa660umd+0x13cc8c 0xC000001D 非法指令崩溃彻底消失、无新 WER/dump**。但 D3D11 runtime 把该失败映射为 `0x887A0005 (DXGI_ERROR_DEVICE_REMOVED)` 而非 `E_NOTIMPL/E_FAIL`，probe9 仅把 `E_NOTIMPL/E_FAIL` 记 SKIP，因此 rc=1。
  - 其它：`t_a2c` 的 off control 期望 `800000ff` 已正确；`raster2` wireframe 等符合预期。
- **结论与后续**：H14 达成全部实质修复（msload 新路径验证、msaadepth、a2c、raster2 depth bias/clip、GS/SO 安全降级不再崩溃、回归/压测全过、0 WER/0 dump）。GS/SO 真实硬件功能受 freedreno/ir3 a6xx 无 GS 限制，短期不可实现；仅剩 probe/runtime 错误码表现问题（已把 H14 结果发给 GPU 子代理 prep `roundH15`：查 SetError(E_NOTIMPL)→887A0005 映射原因/尝试 E_FAIL，或 probe9 接受 0x887A0005 记 graceful SKIP，同时保持 H14 全回归 PASS）。设备随后转回音频 AUD79/J9（ESP-only，不需 rw）。

## 226. AUD79/J9 崩溃→raw-fix→clean→AUD79b 无效轮→J9b/AUD79c 真机（0xF3）；AUD80/J10 与 AUD81/J11 定位 gsl_init 首个失败点

- **AUD79/J9 首次（03:34:20 boot → 03:36:12 recovery dt=112s 早复位）**：trace 停在 `S5c before ADCM enable`，Enable ADCM 期间崩溃/复位；归档 `out/umdtest/roundAUD79_crash112/`。根因：`mk_aud79.py` 多字 stub 的 `br/bl` 用 stub 起始 VA 而非指令实际 PC，所有分支目标偏 +4 字节，F1 等跳偏后在 AudioDspInit 失败路径崩溃。修复：`mk_aud79.py` 改用指令实际 PC 并加分支目标自检，J9b signed qcadcm md5 `76f380fe65007b8beb17404b254751e9`。
- **NTFS 脏恢复与 clean 轮**：`/private/tmp/recover_rawfix.py` 做 §161 原始簇级补丁（SYSTEM EarlyAttempts 1→0、`ACPI\QCOM1A1B\1 ConfigFlags=1`，未 fsck/未改 MFT；SYSTEM md5 `9e5c59ef…`→`d768ae2b…`）；`/private/tmp/run_clean.sh` 03:38:04 boot Q2QCRS11 → 03:39:46 recovery dt=102s（ESP status start/ready/shutdown，Windows 时钟 3:33:46–51），后 `mount.ntfs` 恢复 rw 成功 `RW_OK`。新建 `/private/tmp/prep_aud79b.sh`（pull SYSTEM→`tools/hivesetval.py` 重置 EarlyAttempts/RebootAtSec=0→hivex 验证→push 回并删 SYSTEM.LOG1/2）。
- **AUD79b 无效轮（03:40:13 boot → 03:44:05 recovery dt=232s）**：crash112 未执行 S9，`ACPI\QCOM1A1B\1` 残留启用（ConfigFlags=0），开机 auto-start `qcsubsys` 失败 **Code 43**，probe 基线 prob=43、Enable 无效，qcadcm/qcaucd 未加载（marker 为 AUD78 残留）；该轮 S9 已把 ConfigFlags=1 写回（post hive 验证 ADSA/ADCM 实例均 ConfigFlags=1）。归档 `out/umdtest/roundAUD79_boot43/`。教训：崩溃/中断轮后必须先确认/离线修复 ConfigFlags=1。
- **AUD79c/J9b 真机（03:45:36 boot → 03:54:52 recovery dt=556s）**：S3 baseline=22 → Enable qcsubsys 4.02s prob=0 → ADCM 3.85s prob=0 → AUCD prob=0 → S10 prob=0。markers（`out/umdtest/roundAUD79/out/`）：`0x55=0,0x56=1,0x57=0,0x58=0xc1f7ae20`（KASLR 后回调 `0x14007ae20`）、**`0x59=0x5c=0x5f=0xF3`**，其余 0x37=-15。结论：J9b marker 管道生效；AdcmDbInit、AdcmEndpointDbInit 通过，**gsl_init(`0x140061610`) 失败**，qcaucd 收到 state=0xF3 并透传。
- **AUD80/J10 真机（03:57:04 boot → 04:06:02 recovery dt=538s）**：signed qcadcm md5 `695b367b295325a1e7ea03f2fafb33b1`（unsigned `7a555c22…`，probe `c5ca1b30…`，qcaucd 沿用 J8 `34d179…`，UEFI 2af5）；Enable 全通、S10 prob=0。**关键陷阱**：probe 的 `DiagDC` 不清旧 `{4f44*}` 接口 GUID，历史值累积；对比 AUD79 得出 AUD80 **新增 `0x59=0x5c=0x5f=0x1b`**（`0x58` 新增 `0x9e67ae20`、`0x5e` 新增 `0xc0f22ef0`）。J10 把 GSL 各失败点编码 0x10..0x25（`line39c` 曾与 stubB 同为 0x11），`0x1b` 对应 `0x140061b24`，即 `bl 0x140052430(id=0x2003)` 返回非 0 后的失败日志。静态分析该路径需 `[0x1400283f0]` OSAL 哈希表，而该表由前序 `0x140050910` 初始化。
- **AUD81/J11 真机（04:10:44 boot → 04:19:45 recovery dt=541s）**：**发现并修复 J10 的 `cbnz32` 编码 bug**：`mk_aud80.py` 中 `(((target-pc)>>2)&0x1fffff)<<5` 掩码写成 21 位（应为 imm19 的 0x7ffff），实际被汇编成 `tbnz w0,#0x19,target`（0x140061700、0x140061be8 两处），导致 `0x140050910` 失败时 `cbnz w0` 不跳转而继续注册并设 `[0x14001f665]=1`，最终以空表在 `gsl_init` 阶段 0x1b 报错。J11 修正掩码（`0x35cfd860`=真 `cbnz w0,0x14000120c`；`0x35cfc1b3`=真 `cbnz w19,0x14000141c`）并把 `line39c` 改为 0x27；signed md5 `ff8437950569fcd62f465e684999e1d4`（unsigned `13c80fea…`，probe `50951df4…`，cmd `db4a57ce…`）。AUD81 结果：Enable 全通、S10 prob=0，**新增 `0x59=0x5c=0x5f=0x10`** → 确证 `0x140050910` 返回非 0（`gsl_init` 在 `0x140061700` 捕获到失败）。
- **AUD82/J12 构建**：在 `0x140050910` 各失败分支加独立阶段桩（`0x60`：`0x14005097c` 即 `0x1400507a0` 失败；`0x61`：`0x1400509a4`；`0x62`：`0x1400509f8`；`0x63`：`0x140050a80` 大分配失败；`0x64`：`0x140050ab4` 0x60 分配失败；`0x65`：`0x140050acc` 即 `0x140052098` 失败；`0x66`：`0x140050b88` 回调失败，把回调实际返回码写入 w19 透传），0x140050c04 `mov w0,#1`→`mov w0,w19`，gsl stubA 改为 `mov w19,w0` 透传；signed md5 `98d807bcb7afbd4bb1cb74157d38ad3a`（unsigned `99198dc2…`，probe `25b6f93e…`，cmd `c52f696e…`，UEFI 2af5），04:20 后已部署运行。

## 227. GPU H15 真机验证：全部测试/回归/重复/压测 rc=0，GS/SO 优雅降级 SKIP，无 WER/dump

- **部署与运行**：recovery 下先 `umount /mnt/win; mount.ntfs`（RW_OK），执行 `out/umdtest/roundH15/deploy_h15.sh`（UMD `topazgpu_d3d10.dll` md5 `526f39639b0839071bd7657d04d335d5`，probe9 `9c6d85d0162c919ca39075b43d399117`，probe8 `bf608b041979952ed955d026c8f76d03`，d3dtest `474b4fcdfbc6ad39a8fbfc322c68f63c`；host 重置 `SYSTEM` 的 Q2qA660Pnp EarlyAttempts/RebootAtSec=0 并清旧日志/WER 队列/dumps）；04:20:31 `fastboot boot` Q2QCRS11 → 04:22:53 recovery t=132s。设备侧 `umd_md5.txt` 证实 UMD `526f…`、probe9 `9c6d…` 生效。
- **结果（`out/umdtest/roundH15/out/`，`status.txt` + t_*/t2_* 一致）**：所有步骤 rc=0：probe9 `tex1d/tex3d/msaadepth/a2c/msload/raster2/gs/so/large` 全 rc=0；回归 `reg_tri/reg_msaa2/reg_raster/reg_shader2` 全 rc=0；repeat 9 项全 rc=0；stress_done 正常（04:22:11）；dwm.exe(PID 1844)/explorer.exe(PID 5540) 存活；dumps 空；WER diff vs before H15 为空（无新 AppCrash）。
  - **GS/SO 优雅降级**：`t_gs/t2_gs`：`gs.compile hr=0`、`gs.create hr=8007000e(E_OUTOFMEMORY)`、`gs.device_removed_reason hr=0`、`gs -> SKIP (graceful: expected unsupported GS; UMD returned DDI-allowed E_OUTOFMEMORY hr=8007000e, gs=NULL, device still alive, no crash)`；`t_so/t2_so` 同 `8007000e`、`device_removed_reason=0`、`SKIP`；UMD 日志确认 `CreateGeometryShader: GS unsupported on freedreno/ir3 -> E_OUTOFMEMORY (DDI-allowed non-fatal error)`、`SetError 0x8007000e in CreateGeometryShader:761`，WithStreamOutput 同（line 929）。
  - 其余 PASS 项与 H14 一致（含 msload `ffbf8040`、a2c 三档、raster2 depth bias/clip/wireframe、msaadepth near/front 全 PASS、msaa2/raster/shader2/tri、large 1920x1080 全 PASS）。
- **结论**：H14 的 GS/SO runtime 返回 0x887A0005 问题已通过 H15 的 E_OUTOFMEMORY + probe9 graceful SKIP 修复；H11/H12/H14 回归全部保持；GPU D3D10 功能与稳定性基线最终合格（GS/SO 为 a6xx/ir3 硬件不支持项，按预期优雅降级）。H14 基线 `out/umdtest/roundH14/out` 未动。
## 228. AUD82/J12 真机完成 + AUD82 run1 早复位根因（AUD81 关机 0x9F）+ J13/AUD83 诊断补丁
- **AUD82 run1 早复位（04:23:07 boot → 04:24:06 recovery dt=59s）根因**：无 OdinStage3 启动日志、无 `S:\AUD82\status.txt`，`mount.ntfs` 报 `The disk contains an unclean file system (0, 0). Metadata kept in Windows cache, refused to mount.`，**不是 J12 驱动问题**（J12 未被加载）。设备 `/mnt/win/Windows/Minidump/121826-28218-01.dmp`（600418B，已存 `/private/tmp/aud82_minidump.dmp`、`/private/tmp/wer9f/`）为 PAGEDU64（bugcheck=0x9F DRIVER_POWER_STATE_FAILURE, P1=3, P2=ffffad0e3d030060, P3=ffffdf8b856598b0, P4=ffffad0e3b542010），DumpStack.log 显示 dump 结束于 UTC 2026/12/17 20:19:26 = 本地 04:19:26（AUD81 结束/关机时刻），dump 内 UTF-16 含 `\Driver\qcadcm`、`\Driver\qcaucd`、`\Driver\qcsubsys`、`ADSA\VEN_QCOM&DEV_1A22...`、`ADCM\VEN_QCOM&DEV_1AC1...`、`ACPI\QCOM1A1B\1` → 为 AUD81 关机 PoFx/IRP 阻塞于音频驱动栈；WER `Kernel_9f_b9d31d1a...`（EventTime 本地 04:21:59 WER 处理时间）。
- **恢复与 clean 轮**：保留 §161 约束未 fsck/未改 MFT；按 `/private/tmp/recover_rawfix.py` 等原始簇补丁 + `000-clean.cmd` 做到 04:29:22 boot → 04:31:14 recovery dt=112s（PREP_OK/clean 成功，SYSTEM 恢复后可读、ConfigFlags 保持 1）。
- **AUD82/J12 真机 run2（04:31:32 boot → 04:40:20 recovery dt=528s, SUCCESS_LIKELY）**：probe md5 `25b6f93e6c2493db2489f55cc95858f9`、qcadcm signed `98d807bcb7afbd4bb1cb74157d38ad3a`、qcaucd `34d179...`、UEFI 2af5；Enable 全通、`AUD82 endProb=0`、dwm/explorer 存活、无新 dump/WER；post SYSTEM 验证 `ACPI\QCOM1A1B\1`、ADSA、ADCM `ConfigFlags=1`。
- **AUD82 markers 对比 AUD81（`out/umdtest/roundAUD82/out/trace.txt`，注意 probe DiagDC 不清历史）**：新增 `0x59=0x5c=0x5f=0x00000001`（`0x58=f651ae20`、`0x5e=3ce77d50` 为当轮 KASLR/指针）；`0x60..0x66` 均未出现。静态定位：`0x140050910` 的 7 项回调表（0x14001e5a0，id=2 callback=`0x140005e60`、id=3 callback=`0x140050f70` 恒返 0）中 **id=2 回调 `0x140005e60` 返回 1**（S66 `mov w19,w0` 把 w0=1 透传并覆盖了索引；0x59=1 即该回调返回值经 gsl_init→AudioDspInit→setter→state 传出）。
- **0x140005e60 失败点静态分析**：该回调在 `0x140005f48 bl 0x14007b3b8`（返回 w20=NTSTATUS）、`0x140005f94 bl 0x14007b590`（返回 0/C0000001/负 NTSTATUS）、`0x140006150 bl 0x14007b788`（初始化线程/事件/等待队列等，返回 w0）三处检查返回；**0x140006160 `mov w20,#1` 把 `0x14007b788` 的非 0 返回硬编码为 1**，掩盖真实状态。结合 AUD82 得到 1，最可能为 `0x14007b788` 失败被掩盖。
- **J13/AUD83 补丁（最小改动）**：qcadcm 在 J12 基础上仅改 `0x140006160`：`0x52800034`(mov w20,#1) → `0x52020294`(eor w20,w20,#0x40000000)，保留 `0x14007b788` 原始 NTSTATUS 并翻转 bit30 作为标记，经 w19/S66→gsl_init→AudioDspInit→state→qcaucd 0x59 marker 透出。signed md5 `15cf33f3d39ca4cf196e3e07bc03feb4`（unsigned `d9e65635...`），probe `6d6494c44c8f6bd37b4e6b63eb055b85`，cmd `fd5dad053011548ebdaff69490b783e3`，UEFI 2af5。解码：`0x59=0x40000000 ^ b788_ret`（如 b788 返回 C0000001→80000001、C000009A→8000009A、正 1→40000001）；若仍为 1 则排除 b788，转查 `0x14007b3b8`/`0x14007b590`。04:46 已部署启动。
## 229. AUD83/J13 真机：0x59=0x80000001 → 0x14007b788 返回 C0000001；发现 EarlyAttempts≥2 触发早复位；AUD84/J14 细粒度分点
- **AUD83 run1 早复位（04:45:50 boot → 04:46:49 recovery dt=59s）根因**：无 OdinStage3 条目、ESP `000-aud83.cmd` 未消费、`/mnt/esp/AUD83` 未被 Windows 写入；`/mnt/win` 脏（AUD82 关机 04:35:23 发生 bugcheck 0x124 WHEA，AUD82 结束到 recovery dt=528s 含约 5min dump/fallback）。核对 `SYSTEM.aud82post`：`Q2qA660Pnp\Parameters\EarlyAttempts=2`；rawfix 前 `SYSTEM.aud81post` 也=2→AUD82 run1 同样 dt=59s。**规律：`EarlyAttempts>=2` 时下次 Windows 启动直接早退 recovery（dt=59s）**；NTFS 脏主要阻止 rw 挂载/可能伴随，需一起清。
- **恢复流程（本轮验证）**：`recover_rawfix.py` 原始簇补丁 `EarlyAttempts 2→0`（SYSTEM md5 `07c6bf56…`→`0f62d220…`，仅 cluster vcn=6229 lcn=7161808 offset 0x84 改 4 字节，readback MATCH，ConfigFlags=1）；clean 轮 Q2QCRS11 + `000-clean.cmd` 04:48:21 boot → 04:50:00 recovery dt=99s（`S:\CLEAN\status.txt` start/ready/shutdown），之后 `/mnt/win` 恢复 **RW_OK**、dirty 清；`EarlyAttempts`=1 经 rw 挂载 `hivesetval` 重置 0 并删 LOG1/2（SYSTEM md5 `27d3bb1c…`）。同时拉出 AUD82 关机 0x124 minidump `Windows/Minidump/121826-25812-01.dmp`（454724B，PAGEDU64，`/private/tmp/aud82_124.dmp`）留证。
- **AUD83/J13 真机 run2（04:50:17 boot → 04:59:12 recovery dt=535s，SUCCESS_LIKELY；本轮干净关机无 0x124，recovery 时 `RW_OK`、`EarlyAttempts=1`、配置 `ConfigFlags=1`、DumpStack 未新增）**：probe md5 `6d6494c4…`、qcadcm signed `15cf33f3…`、qcaucd `34d179…`、UEFI 2af5；Enable 全通、`AUD83 endProb=0`、dwm.exe(1800)/explorer.exe(5564) 存活。
- **AUD83 markers 对比 AUD82**：新增 `0x59=0x5c=0x5f=0x80000001`（`0x58=5e17ae20`、`0x5e=973733d0` 为当轮 KASLR 指针）→ 逆 J13 变换 `ret=0x80000001^0x40000000=0xC0000001` → 确认 `0x14007b788` 失败返回 **STATUS_UNSUCCESSFUL (0xC0000001)**，J13 通道工作正常。
- **0x14007b788 结构静态梳理**：依次初始化 9×KeInitializeEvent + 3×KeInitializeSpinLock → ExAllocatePool2(0x80, tag '5DAQ') → ExInitializeNPagedLookasideList/KeClearEvent → PsCreateSystemThread(#1) → ObReferenceObjectByHandle(#1) → KeSetPriorityThread → ExAllocatePool2(0x80) → ExInitializeNPagedLookasideList/KeClearEvent → PsCreateSystemThread(#2) → ObReferenceObjectByHandle(#2) → KeSetPriorityThread → `0x1400058a0`（内部：锁检查 `0x140009010`、ops cb `[x21+0x30]`、`KeWaitForMultipleObjects(2, [x24, x20+0x98], WaitType=1(WaitAny), timeout=-9,999,744(≈1s))`，期望返回 1=第二个 event 信号；任何失败统一返回 C0000001）→ 20× `0x140005410(x23+0x1d0, 0x200)` 循环（失败返回负值；其中 `0x140005638` 显式把失败设 C0000001）。
- **AUD84/J14 补丁（细粒度诊断）**：在 J13 基础上加 8 处单指令 tag：`0x140005a38`(0x58a0 wait 失败→w19=0x80010000)、`0x140005a64`(0x58a0 锁/ops 失败→w19=0x80020000)、`0x140005a7c`(mov w0,#-0x3fffffff→mov w0,w19)、`0x140005638`(0x5410 显式失败→0x80210000)、`0x14007b9b0`(PsCreateThread#1→0x80100000)、`0x14007ba18`(ObRef#1→0x80110000)、`0x14007bae8`(PsCreateThread#2→0x80120000)、`0x14007bb38`(ObRef#2→0x80130000)；caller 的 J13 `eor 0x40000000` 保留，故 marker 0x59 = `0x40000000 ^ tag`：`0xC0010000`=0x58a0 wait 失败、`0xC0020000`=0x58a0 锁/ops 失败、`0xC0210000`=0x5410 显式失败、`0xC0100000..0xC0130000`=对应线程/ObRef；raw NTSTATUS 仍原样∨0x40000000。signed qcadcm `8ff3b042eb647057d7558a1278be2c33`（unsigned `ce53af7b…`），probe `c2616393fc7de0bec2e86607550afa0a`，cmd `1be6289232356f2ad5b47dddc1f165cc`，UEFI 2af5。05:01:02 已启动。


## §230 AUD84/J14 真机结果（wait-fail 确认）与 J15/AUD85 构建（05:10-05:16）
- **AUD84/J14 真机（05:01:02 boot → 05:10:00 recovery dt=538s，SUCCESS_LIKELY；干净关机）**：probe md5 `c2616393…`、signed qcadcm `8ff3b042…`、UEFI 2af5；Enable 全通、`AUD84 endProb=0`、enable rc=0、dwm.exe(1760)/explorer.exe(5472) 存活；recovery 后 `/mnt/win` RW_OK、Minidump 空、`EarlyAttempts=1`、`ConfigFlags=1`。
- **AUD84 markers 对比 AUD83**：新增 `0x58=87beae20`、`0x5e=083935e0`（当轮 KASLR 指针）；**`0x59=0x5c=0x5f=0xC0010000`** → 逆 J13 `0x40000000 ^ ret = 0xC0010000` → ret=`0x80010000` → 命中 J14 在 `0x140005a38` 的 wait-fail tag（0x80010000）→ 确认 `0x1400058a0` 内 `KeWaitForMultipleObjects` 失败（返回值 != 1=STATUS_WAIT_1），走 0x5a20 日志(0x321)/0x5a70 cleanup 路径返回 C0000001。
- **静态分析补全（WPP 字符串 / ops 语义）**：`0x1400058a0` = **OpenGlinkChannel**（失败串 `INTERFACE.INIT.WaitForGlinkConnectEvent cancelled` @0x140017d48，成功串 `OpenGlinkPort.WaitForGlinkConnectEvent succeeded` @0x140017d10）；其前调用 `[devobj+0x30](channel_obj, channel_obj+0x90)` 返回 0，随后 WaitAny 等待 `{ctx, channel+0x98}`（timeout≈1s，`0x140005a98=0xffffffffff676980`=-10,000,000）。`0x140004750` = **glink_notify_state_cb_fn**：w2=0 (`GLINK_CHANNEL_CONNECTED`)→`[channel+0x220]=4`+`KeSetEvent(channel+0x98)`；w2=1 (`LOCAL_DISCONNECTED`)→state=3+SetEvent(+0xb0)；w2=2 (`REMOTE_DISCONNECTED`)→state=2+SetEvent(+0xc8)。`0x14007b590` = **GlinkInit**（RegisterLinkState + WaitForLinkstateUp）；AUD84 已越过它说明 linkstate-up 事件（slot+0x218）已 signal 且 0x140003ed0 返回 0。`0x14007b788` 的 devobj 0x518 布局：`slot[idx]=devobj+0x1d0+idx*0x78`（+0x08 KMUTEX、+0x48 KEVENT、+0x60 state、+0x64 idx、+0x68 channel(obj 0x230)、+0x70 devobj）；channel 9 events (+0x98/+0xb0/+0xc8 Sync 初始 0；+0x128/+0x140/+0x158/+0x1a0/+0x1b8/+0x1d0 Notify 0) + 3 spinlocks (+0x100/+0x170/+0x1e8)；ops 表 (+0x28=0x140004c00,+0x30=0x1400048f0,+0x40/+0x48=0x140004750,+0x50=0x140004b00,+0x68=0x140004d00,+0x70=0x140004aa0)。
- **J15/AUD85 构建（捕获 wait 实际返回码）**：在 J14 基础改 4 处单指令：①`0x1400059e8 0x52800100(mov w0,#8)→0x2a0003f7(mov w23,w0)` 保存 KeWaitForMultipleObjects 返回；②`0x140005a10 0x52806383(mov w3,#0x31c)→0x52800100(mov w0,#8)` 保持成功路径 WPP 的 w0=8；③`0x140005a38 0x52806423(mov w3,#0x321)→0x320102f3(orr w19,w23,#0x80000000)` fail tag = 0x80000000|wait；④`0x140005a3c 0x97fff421(bl log)→0xd503201f(nop)` 跳过失败日志（避免 w0/参数无效）；保留 `0x140005a7c mov w0,w19`、J13 `0x140006160 eor 0x40000000` 与其余 J14 tag。预期 marker 0x59 = `0x40000000 ^ (0x80000000|wait_ret)`：**0xC0000102=STATUS_TIMEOUT(0x102)**、**0xC0000000=WAIT_0(0 或 alert?)**、**0x8000xxxx=负 NTSTATUS**。启动前已把 `SYSTEM\...\Q2qA660Pnp\Parameters\EarlyAttempts` 重置 0（并删 LOG1/2）。
## §231 AUD85/J15 真机结果（OpenGlinkChannel wait=STATUS_TIMEOUT）· clean 轮 · J16/AUD86 构建与部署事故（05:16-05:29）
- **AUD85/J15 真机（05:16:04 boot → 05:25:03 recovery dt=539s，SUCCESS_LIKELY）**：部署校验 probe `3dcad4ac…`、qcaucd `34d179cab9402dbb6e8ccf464a136479`、qcadcm `e31f48d2…` 与本地一致；`AUD85 endProb=0`、enable rc=0、`dwm.exe(1824)`/`explorer.exe(5472)` 存活、done 设备时间 05:19:33。拉回 `/private/tmp/aud85_pull1.log`、`out/umdtest/roundAUD85/out/`、`/private/tmp/SYSTEM.aud85post`（md5 `cd18e1546dad5d57306d10d60ad7505a`；EarlyAttempts=1/RebootAtSec=0/Diag=1/Stage=3/CxStep=4）。
- **AUD85 markers 解码**：相对 AUD84 新增 `0x59=0x5c=0x5f=0xC0000102`（KASLR `0x58=0x2b4cae20`、`0x5e=0xdc2e5e70`，注意 DiagDC 不清旧 `{4f44*}` 历史值，须取新增值）。逆 J15/J13：`0x40000000 ^ 0xC0000102 = 0x80000102 = 0x80000000 | 0x102` → **`KeWaitForMultipleObjects({ctx, channel+0x98}, WaitAny, timeout=-1s)` 返回 0x102 = STATUS_TIMEOUT**（不是 WAIT_0，也不是负 NTSTATUS）。即 qcglink DDI fn2 (devobj+0x30) 已返回 0 并写回 handle，但 1s 内 qcglink 未通过 `0x140004750` w2=0 分支 KeSetEvent(channel+0x98)。
- **关机 0x9F 与 NTFS 脏**：AUD85 `step_wevt.txt` 记录 `0x0000009f (3, 0xffffbd80085bfd80, 0xfffff8037fb888b0, 0xffffbd8002ce4010)` DRIVER_POWER_STATE_FAILURE（AUD84 亦有 0x9F arg1=3）。pull 后 `/mnt/win` 因 unclean 只读挂载；clean 轮后从 `/mnt/win/Windows/Minidump/121826-28203-01.dmp`（603826B，mtime 21:20 UTC=05:20 CST）拉到 `/private/tmp/aud85_9f.dmp`（PAGEDU64，待解析栈），另有 `/mnt/win/DumpStack.log`(21:05)/`.tmp`(21:20)。
- **clean 轮（05:25:33→05:27:24 recovery dt=111s）**：Q2QCRS11 + `000-clean.cmd`（md5 `76bbb9362e0a97bdb4094a0cd72260b2`），恢复后 `/mnt/win` 挂载为 `/dev/block/sda35 fuseblk rw,relatime,...`（RW_OK；注意 fresh recovery 的 `/mnt/win`、`/mnt/esp` 挂载点目录不存在，需 `mkdir -p`）。拉出 `/private/tmp/SYSTEM.aud86pre` 发现 `EarlyAttempts=2`（clean 轮 Windows 启动改写），已用 Regf 原地改 `EarlyAttempts=0`、`RebootAtSec=0`，校验三处 `ConfigFlags=1`（`ControlSet001\Enum\ACPI\QCOM1A1B\1`、`...\ADSA\VEN_QCOM&DEV_1A22&SUBSYS_MTP08350\3&3064a92&0&0`、`...\ADCM\VEN_QCOM&DEV_1AC1&SUBSYS_MTP08350\4&2e3a314d&0&0`），输出 `/private/tmp/SYSTEM.aud86pre.fixed` md5 **`aed10511ef456c8c77ff8c8e564b7b70`**（hivexget 读回 EarlyAttempts=`0`），已 push 覆盖、删 SYSTEM.LOG1/2、sync、md5 一致、umount 成功。
- **J16/AUD86 构建（离线）**：signed qcadcm `76af19e7eb5beb14781dc2f534b93aba`(J16b)（unsigned `4000d7bec5abea5181d93ee8e5ced99e`，643024B）、probe `3440a29ebf729aa29627090b6da7e9d8`、cmd `cbeba6bdb4f52140b4c2ebb0326cdfc5`、qcaucd `34d179cab9402dbb6e8ccf464a136479`、UEFI `2af5b5574cafa9995c00e46bc778b94f`。J16 补丁：① wait 超时 1s→10s：`0x140005a98`（文件偏移 0x4e98）原 `806967ffffffffff`(-10,000,000) → `0xfffffffffa0a1f00`(-100,000,000)；② fail 路径 tag 重写（J16b）：`5a20 mov w19,#0x80000000` / `5a24 ldr w10,[x20,#0x224]` / `5a28 bfi w19,w10,#28,#2` / `5a2c ldr x9,[x20,#0x90]` / `5a30 cbz x9,5a3c` / `5a34 ldr w10,[x9,#0x30]` / `5a38 bfi w19,w10,#24,#4` / `5a3c bfxil w19,w23,#0,#12` / `5a40 b 0x140005a70`；经 J13 `eor w20,w20,#0x40000000` 后 marker 0x59 = `0xC0000000|(cbcode<<28)|(qstate<<24)|(wait&0xfff)`（cbcode=0 回调未调用、1=w2=0 CONNECTED、2=w2=1 LOCAL_DISCONNECTED、3=w2=2 REMOTE_DISCONNECTED；qstate=qcglink 内部 entry+0x30 状态，0=空指针、2=OPEN 待 ACK、3=ACK 已处理、4=关闭）；③ lock/ops fail `0x140005a44` = `mov w19,#0x80020000; b 0x140005a70`；④ state callback `0x140004750` 入口 `pacibsp`→`b 0x140005a4c`，stub 9 words：`stp x8,x9,[sp,#-0x10]!; cbz x1,5a64; ldr x8,[x1,#0x68]; cbz x8,5a64; add w9,w2,#1; str w9,[x8,#0x224]; ldp x8,x9,[sp],#0x10; pacibsp; b 0x140004754`（`[x1+0x68]`=channel obj，与 fail 路径 x20 同对象；已核对原反汇编与 signed 文件 words，无其他分支落入 5a44..5a6c）。
- **05:27:56 AUD86 首次启动部署事故**：`run_aud86.sh` 沿用旧脚本未 `mkdir -p /mnt/esp`；clean 轮后的 fresh recovery 无 `/mnt/esp` 目录 → `mount /dev/block/by-name/esp /mnt/esp` 报 `No such file or directory`，后续 `mkdir -p /mnt/esp/AUD86/...` 在 rootfs tmpfs 建目录并把文件/000-aud86.cmd 写到 tmpfs，md5 自检全过但真实 ESP 无 cmd；仍执行 `fastboot boot`（2af5 UEFI）→ Windows 正常启动，设备 `C:\OdinStage3.cmd` 为 stay-mode（无 watchdog/无结尾重启），ESP OdinQueue 空 → 无 cmd 执行、无 `shutdown /r`，设备驻留 Windows 桌面（Mac 无 adb/USB 设备），不会自动回 recovery。已立即修 `run_aud86.sh`：首行 `mkdir -p /mnt/esp /mnt/esp/OdinQueue ...`、`grep " /mnt/esp " /proc/mounts` 校验失败即 `ESP_MOUNT_FAIL` 退出、增加 CMD_WANT/GOT 与 PROBE/ADCM md5 断言；`pull_aud86.sh` 已有 `mkdir -p /mnt/win /mnt/esp`。待用户长按电源强制重启回 recovery 后重新部署 AUD86（须确认 000-aud86.cmd 已在真实 ESP）。

## §232 Windows 更新事故与 J16b 重签（08:08-08:27）
- **08:08-08:16 恢复**：用户强启回 recovery（08:08:49）；`/mnt/win` 脏 ro；08:09:02 clean 轮（Q2QCRS11 + 000-clean.cmd）启动，Windows logon 后 Stage3 于设备钟 5:35:54 运行 000-clean.cmd（OdinStage3.log 150761B），但关机触发 Windows 更新安装屏（用户 08:13 报“系统在更新”），08:15 用户强制关机→08:16:00 recovery。检查发现 `C:\Windows\SoftwareDistribution\Download` ~282MB（215MB/32MB/30MB 等分片文件，mtime 00:07-00:10 UTC=08:07-08:10 CST）、`C:\Windows\WinSxS\pending.xml` 55MB（mtime 22:19 UTC=06:19 CST）、`C:\Windows\Logs\CBS\CBS.log` 1.8MB（00:10 UTC）、`$WinREAgent`、`PostRebootEventCache.V2` → Windows 在 05:27-08:08 驻留桌面期间已下载并 stage 更新。
- **08:16 raw 簇补丁（`/private/tmp/rawfix_aud86upd.py`）**：基于 `/private/tmp/SYSTEM.aud86pre3`（EarlyAttempts=1）改 `EarlyAttempts→0`、`wuauserv 3→4`、`UsoSvc 2→4`、`WaaSMedicSvc 3→4`、`DoSvc 2→4`、`BITS 3→4`，写 SYSTEM 6 个簇（vcn 542/1069/1092/1189/1230/6235）均校验 readback OK，md5 `7f842ab401d99c27d69a96f7b6d67152`。部署 `000-fixupd.cmd` md5 `717708979ebea6fbc5c80d91d8c68bc5`（ESP OdinQueue）。
- **08:16:44 fixupd 首次启动 dt=64s 早退**：Stage3 无新条目、FIXUPD 目录未创建、ESP 队列仍留 000-fixupd.cmd；拉 SYSTEM（pre4）显示 `EarlyAttempts=2`、`BITS=3`（NTFS 日志回放把这两个簇还原为 08:09 会话日志值），而 wuauserv/UsoSvc/WaaSMedicSvc/DoSvc Start=4 保留。**教训：脏 NTFS 下 raw 簇修改可能被 Windows 启动时 $LogFile 回放覆盖**。
- **08:18:56 重试启动进入 Windows 更新安装屏**（用户 08:20 确认“还是在更新”），一直运行到 08:27 仍未回 recovery；判断 Windows 正在应用 pending.xml 更新，决定让其完成（避免中断造成系统文件损坏），更新完成后会自动重启回 recovery（boot_a=TWRP）。恢复后首要任务：rw 挂载 → 彻底停用更新服务（wuauserv/UsoSvc/WaaSMedicSvc/DoSvc/BITS + 策略 NoAutoUpdate/DisableWindowsUpdateAccess + 禁用 UpdateOrchestrator 计划任务）+ 清 Download/DataStore/PostRebootEventCache → `EarlyAttempts=0` 重置 + 删 SYSTEM.LOG1/2 → 再跑 AUD86/J16b。
- **J16b 重签**：`mk_aud86.py` 更新 fail tag 逻辑并重签；signed qcadcm `76af19e7eb5beb14781dc2f534b93aba`、unsigned `4000d7bec5abea5181d93ee8e5ced99e`、probe `3440a29ebf729aa29627090b6da7e9d8`、cmd `cbeba6bdb4f52140b4c2ebb0326cdfc5`、UEFI 2af5；fail tag 布局 `0xC0000000|(cbcode<<28)|(qstate<<24)|(wait&0xfff)`（`5a20..5a40` 10 words 已核对）。

## §233 GPU G1/G1b：x64 软渲染根因闭环 + ARM64X 方案打通（2026-12-18 23:38 – 2026-12-19 01:17）
- **用户指令**：音频暂停，优先修 GPU（x64 应用全软渲染/软解）。
- **G1 诊断轮**（`out/umdtest/roundG1/out/`，01:01:38 boot → 01:04:55 recovery dt=197s）：H15 回归 PASS（`reg_adapter` FL=a000 adapter test PASS、`reg_tri` pixel=ff4080ff）。`probe_arm64`：原生 D3D11CreateDevice Adreno FL10_0 `hr=0 got_fl=0xa000`；`probe_x64`：DXGI 能枚举 Adreno（vendor=4d4f4351 device=36334131），但 **所有 Adreno/HARDWARE FEATURE_LEVEL 组合（含 10_0）D3D11CreateDevice 全部 `887a0004`**（DXGI_ERROR_UNSUPPORTED），仅 WARP 成功（fl=0xb100）。UMD 日志 7 个全是原生 ARM64 进程（dwm/explorer/probe），无 x64 进程 CreateDevice 日志。→ **根因：纯 ARM64 UMD 不能加载进 x64 模拟进程（x64 进程需要 ARM64EC 视图 / ARM64X 混合二进制）**。
- **gpuprobe bug 修复**：`diagtools/gpuprobe.cpp` OutFmt 不认 `%-20s` 左对齐导致参数错位/解引用崩溃；修后重编 `/private/tmp/g1b/gpuprobe_{arm64,x64}.exe`（md5 `d1a0b5f8bf38da23baf4c0f4ee35f18e` / `8ba988aecaba5a6d462813e38824a6aa`，已存 `roundG1b/bin`、`roundG2/bin`）。
- **G1b 验证轮**（`out/umdtest/roundG1b/out/`，01:09:12 boot → 01:11:17 recovery dt=125s）：a64x_arm64/a64x_x64/probe_arm64/probe_x64 全 rc=0。
  - **ARM64X 工具链样例设备实测 PASS**：`a64xtest.dll`（COFF-ARM64X，md5 `4e4b9eddba64c8eca5a8cf63520cfda6`）由 `a64xprobe_arm64.exe`/`a64xprobe_x64.exe` 加载：ARM64 进程 `view_id()=1`、`crt_test(7)=105`（native 视图）；x64 进程 `view_id()=2`、`crt_test(7)=205`（EC 视图，经 ucrtbase 动态 UCRT 调 calloc/snprintf/free 正常）。
  - **ARM64X 构建要点**（lld-link 23 `/opt/homebrew/bin/lld-link`，clang 23）：`/MACHINE:ARM64X /DLL /DEF:xxx.def /defarm64native:xxx.def`，native（ARM64）与 EC（ARM64EC）两套同名对象分属两个 symtab；`/tmp/winsdk-arm64/crt/lib/aarch64/libcmt.lib`+`libvcruntime.lib` 是 hybrid 归档（含 chpev2_support.obj / icall_helper_arm64ec.obj，提供 `__os_arm64x_dispatch_*`/`__icall_helper_arm64ec` 与 `#_DllMainCRTStartup`）；SDK `ucrt.lib` 无 EC 符号 → 用设备拉取的 `ucrtbase.dll` 生成 `/private/tmp/a64x/ucrtbase.def`，`llvm-lib -machine:arm64x -def:ucrtbase.def -defArm64Native:ucrtbase.def -out:ucrt_x.lib` 生成混合导入库，复制为 `/private/tmp/a64x/libucrt.lib` 放入 `/libpath` 覆盖默认 `libucrt.lib`（不加 `/NODEFAULTLIB`，否则 meson find_library 失败）。仅 `/DEF` 不给 `/defarm64native` 时 native ExportTableRVA=0，原生进程 GetProcAddress 失败。
  - **probe_arm64 补充**：ID3D11VideoDevice/Context=E_NOINTERFACE(80004002)；vs_5_0 CreateShader=E_INVALIDARG(80070057)，4_0/4_0_level_9_3 OK；D3D9Ex `Direct3DCreate9Ex ok`（Identifier 显示 q2qa660umd.dll）但 HAL CreateDevice/CreateDeviceEx 全 `8876086a`（native 与 x64 均失败）；OpenGL `opengl32.dll` 加载 OK 但 `GL_RENDERER=GDI Generic / GL_VERSION=1.1.0`（ICD 未接）；arm64 MFTEnumEx 80004003（非主线）。
  - **probe_x64 补充**：MF `MFStartup hr=0`；`MFTEnumEx(decoder HW 0x4) hr=0 count=0`；ALL(0x3f) count=16 全软解；`encoder HW count=2`: `QCOM Hardware Encoder - HEVC/H264`（硬件编码 MFT 有、无硬件解码 MFT）；x64 ANGLE（mhy launcher 2.1.19909 / QQ 2.1.26625）`D3D11/HW eglInitialize=0 eglGetError=0x3001`（stderr `DisplayD3D.cpp:158 Failed to create D3D renderer: Could not create D3D11 device.`），`D3D9/HW` 失败（`Renderer does not support PS 3.0`），`D3D11/WARP/REF` 成功（`ANGLE (Microsoft, Microsoft Basic Render Driver Direct3D11 ...)`）。ANGLE `Renderer11.cpp` 源码确认 mAvailableFeatureLevels 默认含 10_0（12_1…10_0 依次），硬件路径 `D3D11CreateDevice(adapter, UNKNOWN, flags=0, 含10_0)`，FL10_0 足够。
- **ARM64EC Mesa 构建成功**：打包工具 `mesa-build/cross-arm64ec-mac.ini` + `/private/tmp/ecbin/{clang-cl,lld-link,llvm-lib,llvm-rc}`（llvm-lib wrapper 把 `/MACHINE:arm64|aarch64` 改写为 `arm64ec`）；EC zlib `/private/tmp/a64x/zlib_ec/zlib_ec.lib`。`build-d3d10-ec` 需 PATH 含 `/opt/homebrew/opt/bison/bin`（系统 bison 2.16 不支持 `%code`）与 `venv/bin`；`meson setup --reconfigure /private/tmp/mesa build-d3d10-ec`。**ARM64EC 会同时定义 `_M_X64`/`_M_AMD64`/`__x86_64__` 和 `_M_ARM64EC`/`__arm64ec__`（不定义 `__aarch64__`/`_M_ARM64`）** → 补丁：`src/util/detect_arch.h` x86_64 分支加 `&& !defined(_M_ARM64EC) && !defined(__arm64ec__)`；`src/util/blake3/blake3_impl.h` 同修（`(defined(__x86_64__) || defined(_M_X64)) && !...`）。之后 `ninja -C build-d3d10-ec src/gallium/targets/d3d10umd/topazgpu_d3d10.dll` 708 步全绿（NINJA_EXIT=0，产出 8.5MB 纯 EC DLL）。
- **ARM64X UMD 链接成功**（`out/umdtest/roundG2/link_g2.py`）：lld-link `/MACHINE:ARM64X /DLL /DEF:<d3d10.def> /defarm64native:<d3d10.def>`，同时输入 native `build-d3d10` 全部静态库 + `d3d10_gdi.c.obj` 与 EC `build-d3d10-ec` 对应静态库 + obj，`/wholearchive` 两套 `libd3d10umd.a`，libs `libcmt.lib libvcruntime.lib libucrt.lib(+hybrid ucrtbase import lib) zlib.lib zlib_ec.lib ws2_32.lib synchronization.lib ...`。首次 LINK_EXIT=0 → `q2qa660umd_arm64x_unsigned.dll` 16,520,704B md5 `7efd46121f52b5db57158cda9a6d94be`；`llvm-readobj` 确认 **COFF-ARM64X**、主 Export 49 项 + `HybridObject COFF-ARM64EC` Export 49 项（`OpenAdapter10`/`OpenAdapter10_2`/`D3DKMTCreateDevice`… 双视图齐全），导入 `KERNEL32.dll` + `api-ms-win-core-synch-l1-2-0.dll` + **`ucrtbase.dll`**（旧 UMD 仅前两个）。osslsigncode 重签（`-in unsigned -out out/umdtest/roundG2/q2qa660umd.dll`，md5 **`4cd0c9f07850698bfb4dfb025f251b61`**，16,524,240B）。旧 H15 UMD 备份 `out/umdtest/roundG2/q2qa660umd_h15_backup.dll` 及设备 `S:\G2\q2qa660umd_h15.dll.bak`（md5 `526f39639b0839071bd7657d04d335d5`）。KMD 仍 `c4b4a5a5c0fda52db99df6a20ef0fc7a`。
- **G2 部署**（`out/umdtest/roundG2/deploy_g2.sh`，01:17:18 boot）：旧 UMD md5 校验=526f、KMD=c4b4；新 UMD 写入 System32 并校验 `4cd0c9f07850698bfb4dfb025f251b61`、备份校验 526f；SYSTEM hive 修复值全对（Q2qA660Pnp EarlyAttempts/RebootAtSec=0、ACPI\QCOM1A1B\1 ConfigFlags=1/EarlyAttempts=0/RebootAtSec=0、6 更新服务 Start=4）。G2 cmd 含 H15 全回归（adapter/tri/9×probe9/msaa2/raster/shader2）+ gpuprobe_arm64 + gpuprobe_x64 + UMD 日志采集 + 30× tri stress + WER/dumps/进程检查 + 600s watchdog + shutdown /r /f /t 5。待结果。

## §234 GPU G2b/G3/G4：ARM64X UMD 根因修复 + x64 硬件 D3D11/ANGLE 全打通（2026-12-19 01:17 – 01:46）
- **G2b 崩溃根因定位**：G2b 中 x64 进程 `dev->Release()` AV 于 `q2qa660umd.dll+0x5c8274`（异常写地址 0x1，ARM64EC 视图），arm64 `gpuprobe` 报堆损坏。PDB + capstone 反汇编映射 `0x5c8274 -> thrd_join+0x3c`，栈 `thrd_join -> util_queue_destroy+0x48 -> u_trace_context_fini+0x88 -> fd_context_destroy+0x340 -> fd6_context_destroy -> DestroyDevice`；崩溃指令 `str w8,[x19]`，`x19` 来自 `mov x19,x2`，而 `util_queue_destroy` 按 Mesa ABI 将 `res=NULL` 放 `x1`（`x2` 是垃圾寄存器，x64 进程里=1）。**根因**：`out/umdtest/roundG2/link_g2.py` 把 `common_libs`（libcmt/libvcruntime/libucrt）放在 Mesa 静态库之前，Homebrew lld-link 23.1.4 归档解析回溯从 SDK `libvcruntime.lib` 抽了其 `thrd_join`（SDK `thrd_t` 布局与 Mesa 头文件不一致，结果指针在 x2；同时 cnd/mtx/tss/call_once 整套 C11 threads 也被解析成 SDK 版）。
- **修复**：调整 `link_g2.py` 链接顺序——gdi objs + NAT/EC 全部 Mesa `static_libs` + `zlib.lib/zlib_ec.lib` 放前，`common_libs` 移到静态库之后。重链后 `vcr_x2` 模式计数 0（native/EC 均用 Mesa 内联 thrd_join），98 导出、COFF-ARM64X、导入 KERNEL32/api-ms-win-core-synch-l1-2-0/ucrtbase。新 UMD：unsigned `out/umdtest/roundG2/q2qa660umd_arm64x_unsigned.dll`（16,434,176 B，PDB 同步），signed `out/umdtest/roundG3/q2qa660umd.dll` md5 **`d8229eaa8dc331c08ee191c966dd952f`**（16,437,712 B）。
- **G3 轮**（`out/umdtest/roundG3/out/`，01:34:02 boot → recovery dt=206s）：`diag_arm64 rc=0`、`diag_x64 rc=0`（堆 Validate 全 OK，Release 后 OK）；H15 全回归 rc=0（`reg_adapter`/`reg_tri`/9×probe9/`reg_msaa2`/`reg_raster`/`reg_shader2`）；`probe_arm64`/`probe_x64` rc=0（x64 D3D11CreateDevice Adreno FL10_0 `hr=0`）；30× stress 全过；dwm.exe/explorer.exe 存活；UMD d822、KMD c4b4 正确，无新 dump。x64 ANGLE（QQ/mhy libEGL）`eglInitialize=1`、D3D11 device 初始化成功，但 `gpuprobe` 只请求 `EGL_OPENGL_ES3_BIT` → `chooseConfig n=0`。查 ANGLE 源码（`Renderer11::initializeConfigs`/`caps.allowES3OnFL10_0`）：FL10_0 默认仅暴露 `EGL_OPENGL_ES2_BIT`，ES3 需 feature `allowES3OnFL100`。
- **G4 轮**（`out/umdtest/roundG4/out/`，UMD 仍 d822）：升级 `diagtools/gpuprobe.cpp`——`EglTryInit` 先试 ES3，n=0 回退 ES2（`kEGL_OPENGL_ES2_BIT=0x0004`）；新建 16×16 pbuffer+context+makeCurrent，打印 `GL_VENDOR/GL_RENDERER/GL_VERSION`，`eglGetProcAddress` 取 `glViewport/glClearColor/glClear/glFinish/glReadPixels/glGetError` 做 `clearColor(0.25,0.5,0.75,1)`+clear+1×1 readback。新 bin：`gpuprobe_arm64.exe` md5 `2015a3e650578307ea979119712a5e41`、`gpuprobe_x64.exe` md5 `a136f3b460edea0e6e7448941b8781a2`。cmd 常规 probe_x64 后再以 `set ANGLE_FEATURE_OVERRIDES_ENABLED=allowES3OnFL100` 跑 `probe_x64_es3.txt`。01:41:25 boot → 01:45:04 recovery（status 全 rc=0；diag_arm64/x64、H15 12 项、probe_arm64/x64/es3、stress_done；dwm 1852 / explorer 5356 存活；UMD d822/KMD c4b4 正确）。
  - **`probe_x64.txt`（无 env）**：mhy/QQ `[default]` 与 `[D3D11-HW]`：`chooseConfig(es3)=1 n=0`、`chooseConfig(es2)=1 n=1`，pbuffer/context/makeCurrent 成功；`GL_RENDERER=ANGLE (Qualcomm, Surface Duo 2 Adreno(TM) 660 GPU (0x36334131) Direct3D11 vs_4_0 ps_4_0, D3D11-0.0.0.0)`（mhy 为 `Unknown`）`GL_VERSION=OpenGL ES 2.0...`，**`clear+readback px=64,128,191,255 glErr=0x0`**（精确 0.25/0.5/0.75/1×255），证明 x64 进程硬件 GPU 实际执行渲染并回读正确。
  - **`probe_x64_es3.txt`（env override）**：mhy/QQ `[default]/[D3D11-HW]`：`chooseConfig(es3)=1 n=1`，`GL_VERSION=OpenGL ES 3.0`（ANGLE 2.1.19909/2.1.26625），同一 Adreno Direct3D11 renderer，`clear+readback px=64,128,191,255 glErr=0x0` → ES3 on FL10_0 可工作。
  - 同进程后续 `D3D11-WARP/REF` 显示 Adreno 是 `eglTerminate`/display 缓存 quirk（`getPlatformDisplayEXT(WARP)` 返回与 HW 相同 display 指针），非真实 WARP 验证；关键 default/HW 是首个真实初始化且有效。
  - H15 回归保持全绿（`reg_adapter`/`reg_tri`/9×probe9/`msaa2`/`raster`/`shader2`/30× stress），未改 KMD/qcdx8350/dxgkrnl/qcglink。
- **结论**：ARM64X UMD 修复后，x64 进程 D3D11 硬件设备/着色器/交换链/Present/销毁 + x64 ANGLE（QQ/mhy）硬件 ES2（默认）与 ES3（env override）真实渲染全部打通；H15 原生 D3D10 无回归。
- **G5（进行中）**：在 SYSTEM hive `ControlSet001\Control\Session Manager\Environment` 持久化 REG_SZ `ANGLE_FEATURE_OVERRIDES_ENABLED=allowES3OnFL100`（`tools/hiveset set-sz` 验证写入成功），部署 `out/umdtest/roundG5/`（UMD d822）：不手动 set env 跑 `gpuprobe_x64` 预期默认 `chooseConfig(es3)=1`/ES3.0 硬件 readback，并启动真实 x64 应用 QQNT（`QQ.exe`）与米哈游启动器（`launcher.exe`）各 35s，抓取 `tasklist/PowerShell` 窗口信息与 UMD 日志确认硬件 CreateDevice；随后 H15 回归与压力测试保持；`/private/tmp/SYSTEM.g5pre` 为改前备份。

## §235 GPU G5：系统级 ANGLE ES3 环境变量持久化 + 真实 x64 应用启动验证（2026-12-19 01:47 – 01:55）
- **G5 部署**（`out/umdtest/roundG5/`，UMD 仍 signed d8229eaa…，KMD c4b4；01:47:23 boot → 01:52:27 recovery dt=304s）：在 `SYSTEM` hive `ControlSet001\Control\Session Manager\Environment` 用 `tools/hiveset set-sz` 写入 REG_SZ `ANGLE_FEATURE_OVERRIDES_ENABLED=allowES3OnFL100`（`/private/tmp/SYSTEM.g5pre` 备份；fixed hive 校验 `"ANGLE_FEATURE_OVERRIDES_ENABLED"="allowES3OnFL100"`，其余 EarlyAttempts/ConfigFlags/6 更新服务 Start=4 全对）。cmd 不再手动 set env。
- **结果（`out/umdtest/roundG5/out/`，status 全 rc=0）**：
  - `env.txt`/`env_reg.txt`：`ANGLE_FEATURE_OVERRIDES_ENABLED=allowES3OnFL100` 已由系统环境继承；`status.txt` 头部同值。
  - `probe_x64.txt`（无任何手动 env）：mhy/QQ `[default]` 与 `[D3D11-HW]` 均 `chooseConfig(es3)=1 n=1`，`GL_VERSION=OpenGL ES 3.0`（mhy ANGLE 2.1.19909 / QQ 2.1.26625），`GL_RENDERER=ANGLE (Qualcomm, Surface Duo 2 Adreno(TM) 660 GPU (0x36334131) Direct3D11 vs_4_0 ps_4_0, D3D11-0.0.0.0)`（mhy 为 Unknown），**`clear+readback px=64,128,191,255 glErr=0x0`** → 系统级 env 生效，默认即 ES3 硬件渲染。
  - H15 回归保持全绿（diag_arm64/x64、reg_adapter/reg_tri、9×probe9、reg_msaa2/reg_raster/reg_shader2、probe_arm64/x64、30× stress 全 rc=0）；dwm.exe 1784 / explorer.exe 5304 存活；UMD d822/KMD c4b4；无新 crashdump。
  - **真实 x64 应用启动**（`apps.txt`：QQ 01:50:08–01:50:56；mhy 01:50:56–01:51:50）：
    - **QQNT**：`C:\Program Files\Tencent\QQNT\QQ.exe` 启动后 8 个 `QQ.exe` 进程（2 个窗口标题 `QQ`，主窗口 pid 6728/10164，内存约 290MB；其余渲染/GPU/工具子进程），窗口存活正常；但 `C:\ProgramData\topaz` 无对应 QQ 新 UMD 日志（`qq_umd-*.log` 只有 3 个被 dwm/explorer 占用的旧 pid 文件）→ 需要确认是 Chromium GPU 进程沙箱无法写 ProgramData 日志，还是 QQ 未走硬件（G6 用 `tasklist /m q2qa660umd.dll` + Chromium `--enable-logging` + `--disable-gpu-sandbox` 判别）。
    - **米哈游启动器**：`launcher.exe` 经 `HYSafeMode.exe` 拉起 `HYP.exe`（主窗口 pid 9724 标题 `米哈游启动器`，内存约 340MB，CPU 41s）+ 多个 `HYPHelper.exe`（pid 9116/9736/11172/11208）；`launcher.log` 显示 01:50:56 正常启动。UMD 日志有多个米哈游子进程 **`CreateDevice ifc=0xa0009` / `CreateDevice ok`**（pid 7180/8964/10148/10488，其中 10148/10488 各 2 次、带完整 CMQL caps 初始化；pid 5072 为 curl 网络辅助进程），证明真实 x64 米哈游启动器 UI/Web 子进程确实通过 ARM64X UMD 创建硬件 D3D11 设备。`mhy2_` 时段还见 `umd-6340/8820` 类 Present 日志。
- **G6（运行中）**：`out/umdtest/roundG6/`（UMD d822，cmd md5 fad34b22…）：对 QQ 做 A 常规、B `--enable-logging --log-file=... --v=1`、C `--disable-gpu-sandbox` 三次启动，抓 `tasklist /m q2qa660umd.dll`、每进程模块列表、Win32_Process 命令行、桌面截图；对米哈游启动器抓 `tasklist /m`、命令行、截图；并保留 `gpuprobe_x64`/`d3dtest tri` 快检。目的：确认 QQ GPU 进程是否加载/使用 q2qa660umd.dll（区分沙箱日志权限问题 vs 未走硬件）。

## §236 GPU G6：真实 x64 应用硬件渲染最终确认（2026-12-19 01:55 – 02:03）
- **G6 部署**（`out/umdtest/roundG6/`，UMD 仍 d8229eaa…，KMD c4b4；cmd md5 fad34b22662038d56de8a3c771878a93；01:55:52 boot → 02:02:33 recovery dt=401s）：快检 `gpuprobe_x64 rc=0`（默认 ES3 `chooseConfig n=1`、ES3.0、readback 64,128,191,255）、`d3dtest tri rc=0`、`gpudiag_x64 rc=0`；status 全绿，dwm 1820/explorer 5340 存活。
- **QQNT（x64 Electron）三次启动证据**：
  - **A 常规（无参数）**：procs 8 个 QQ.exe（主窗 pid 7772/9796 标题 `QQ`）；`tasklist /m q2qa660umd.dll` 显示 **QQ.exe pid 7672 与 10156 加载了 q2qa660umd.dll**；`cmdlines_qqA.txt` 确认 7672 命令行含 `--type=gpu-process --user-data-dir=C:\Users\MIX4\AppData\Roaming\QQ --gpu-preferences=...`（GPU 进程），10156 为第二个实例 GPU 进程；每进程模块列表（`mods_qqA.txt`）显示 GPU 进程加载 `dxgi.dll, d3d11.dll, D3DCompiler_47.dll, libegl.dll, libglesv2.dll, q2qa660umd.dll, vk_swiftshader.dll`。ProgramData 无日志是 Chromium GPU 进程沙箱无权限写 `C:\ProgramData\topaz` 所致，不是未用硬件。
  - **B 带 Chromium 日志**（`--enable-logging --log-file=... --v=1`）：GPU 进程 pid 10572 同样加载 `q2qa660umd.dll` + libEGL/libGLESv2/d3d11；`qq_chrome_B.log` 仅报两条 `ui\gl\direct_composition_support.cc: GetGpuDriverOverlayInfo/CheckVideoProcessorFormatSupport: Failed to retrieve video device`（因 UMD 无 `ID3D11VideoDevice`），无 ANGLE 硬件失败/SwiftShader 回退/D3D11CreateDevice 错误。
  - **C `--disable-gpu-sandbox`**：GPU 进程 pid 11052 成功写 UMD 日志 `qqC_umd-11052.log`（210KB）：`CreateDevice ifc=0xa0009` → `CreateDevice ok`，CFS/CMQL caps 初始化，随后 **`DXGI Present #1…#60` 全部 `-> 0x00000000`**；`umd_mods_qqC.txt` 同 pid 在列。证明 QQ 的 ANGLE D3D11 后端在硬件 UMD 上真实渲染/呈现，正常模式下仅日志写入被沙箱拦住。
  - **截图** `out/umdtest/roundG6/out/shot_qqA.png`（1600×720）：QQ 登录窗（手机 QQ 扫码登录 + 清晰二维码）正常硬件合成显示。
- **米哈游启动器**：`procs_mhy.txt`：HYP.exe pid 9592 标题 `米哈游启动器` + HYPHelper 3076/10040/10792/11148；`mhy_umd-8424/10260.log` 等子进程 `CreateDevice ifc=0xa0009 / ok`（各 2 次），`mhy_umd-4144.log` 为 curl 辅助进程；截图 `shot_mhy.png` 显示原神 7.3 启动器页面完整渲染（下载中 1.26%），桌面背景/图标正常。
- **结论**：x64 QQNT、米哈游启动器（x64）在正常系统环境（无额外参数、系统级 `ANGLE_FEATURE_OVERRIDES_ENABLED=allowES3OnFL100`）下均通过 ARM64X `q2qa660umd.dll` 走 Adreno 660 D3D11 硬件渲染并正常显示；H15 原生 D3D10 回归保持。CPU 时间偏高是 x64 模拟 + Electron/Qt 启动本身。
- **剩余 GPU 空白（供后续决策）**：
  - 硬件视频解码（硬解）：`probe_x64` 中 `QI ID3D11VideoDevice/ID3D11VideoContext = E_NOINTERFACE (80004002)`，`D3D11CreateDevice` 带 `VIDEO_SUPPORT` 返回 887a0004；MF `MFTEnumEx(decoder HW 0x4) count=0`（仅 16 个软解 MFT + 2 个 QCOM Hardware Encoder）→ Chromium/QQ 视频播放只能软解（但渲染仍走硬件 D3D11）。需在 UMD 实现完整 D3D11 Video/DXVA 解码或额外硬件解码 MFT，工作量很大，且可能依赖 Adreno Venus/固件协议（Mesa freedreno 无现成视频解码）。
  - D3D9：`CreateDevice/Ex(HAL)` 仍 `8876086a`（缺 D3D9 UMD DDI）。
  - OpenGL：`GL_RENDERER=GDI Generic`（未接 Mesa ICD）。
  - FL11_0/Compute/Tessellation：`D3D11CreateDevice(11_0)` 返回 887a0004，UMD 仅 FL10_0（`vs_5_0` 无效），Genshin Impact 等要求 FL11 的游戏无法硬件运行；Genshin 本体尚未下载完成（目录只有 YuanShen_Data/staging，无 exe）。
  - Vulkan Turnip：历史 `vkCreateDevice` 冻机，仍搁置。

## §237 OpenGL G7：Mesa freedreno WGL 首次真机打通（2026-12-19 02:02–02:21）
- **架构**：新增 `src/gallium/targets/wgl/freedreno_wgl.c`：`gdikmt_create_from_hdc` 打开 Adreno D3D 设备 → `fd_wddm_open` 以 escape 走 KMD msm 协议 → `fd_screen_create` 得 FD660 screen；`wgl_freedreno_resource_from_shared_handle` 对 `IDXGIResource::GetSharedHandle` 句柄做 D3DKMTOpenResource（`queryAllocation`/`openAllocation`）取 `topazgpu_alloc`，用 `fd_bo_from_name` GEM_OPEN 导入 BO 构造 `pipe_resource`。`dxgi_framebuffer.cpp` 改 D3D11 swapchain + 共享纹理 + 自有小 ComPtr（去 WRL 依赖），修复 depth/stencil attachment 索引越界与引用计数，present 前 WGL pipe flush+fence 等待；`wgl.c` 在 `wgl_screen_create` 自动选 freedreno（无 env 也可）。构建选项 `-Dgallium-drivers=freedreno -Dplatforms=windows -Dopengl=true -Dshared-glapi=enabled -Dgles*=disabled`，ARM64 (`build-gl`) 与 ARM64EC (`build-gl-ec`) 均产出 `opengl32.dll` + `libgallium_wgl.dll` + `libglapi.dll`。
- **构建修复**：`util/strndup.h` 在 fd_wddm `#define strndup fd_wddm_strndup` 下跳过 static inline 避免重复符号；`llvm-lib` 包装器按对象头机器类型选 `/MACHINE:arm64ec|arm64`；`program_lexer.l` MSVC 用 `_isatty`。
- **G7 真机结果**（`out/umdtest/roundG7/out/`，02:18:29 boot → 02:21:35 recovery dt=186s；UMD d822、KMD c4b4 保持；快检 `probe_x64 rc=0`、`t_tri rc=0`）：
  - **x64（ARM64EC 视图）完全成功**：`glprobe_x64` 加载 app-local `S:\G7\glbin\x64\opengl32.dll`，`[freedreno_wgl] gdikmt device ... freedreno screen ... name=FD660`；`GL_VENDOR=freedreno`、`GL_RENDERER=FD660`、`GL_VERSION=3.2 (Compatibility Profile) Mesa 24.3.0-devel`、GLSL 1.50；clear readback `64,128,191,255`；红色三角形中心 `255,0,0,255`、角 `64,128,191,255`、`glErr=0`；`wglSwapBuffers=1` ×2。UMD 日志显示共享纹理导入 `shared 0x40000302 -> alloc 344x261 d3dfmt=21 pitch=1536 bo=622 ... imported bo=622`，`ResourceCopy` + `DXGI Present` 全 `-> 0x00000000`。截图 `shot_gl_x64.png`：GL Probe 窗口整窗绿色（0.1,0.7,0.2 第二帧）真实显示在桌面上。
  - **ARM64 原生失败**：加载 app-local opengl32 成功，`gdikmt`/freedreno screen FD660 创建成功；但 `wglCreateContext` 前进入后进程崩溃（无返回、无新 UMD 日志）。初步根因定位：meson 生成的链接命令把 `libcmt.lib/libvcruntime.lib/libucrt.lib` 排在 Mesa 静态库之前，CRT 的 C11 `mtx_*` 符号抢在 Mesa `libmesa_util_c11.a`（`simple_mtx.h` Windows 路径使用 C11 `mtx_t`）之前，导致 `st_api_create_context` 中 `simple_mtx_init(&screen->st_mutex)` 调用 CRT 实现时布局/ABI 错配崩溃（ARM64EC 构建路径未触发）。修复：`mesa-build/bin/lld-link` 包装器把 CRT 三个库参数延后到所有 Mesa 静态库之后（与 G2 UMD 手工链接经验一致）。
- **脚本**：`out/umdtest/roundG7/{000-g7.cmd,deploy_g7.sh,pull_g7.sh}`；G8 为 ARM64 日志版诊断轮。

## §238 G8/G9 诊断：ARM64 崩溃根因 = `/merge:.tls=.rdata` 破坏 TLS 偏移（2026-12-19 02:24–02:30）
- **G8**（`out/umdtest/roundG8/`，02:24:27 boot → 02:26:56 recovery dt=149s）：build5（旧链接顺序 + `[glck]` 检查点）。`gl_arm64.txt` 停在 `[glck] st_api_create_context enter`，未进入 `after _mesa_initialize`；x64 快检 `probe_x64 rc=0`、`t_tri rc=0`。
- **G9**（`out/umdtest/roundG9/`，02:27:36 boot → 02:30:12 recovery dt=156s）：使用 build6（已用 `lld-link` 包装器把 CRT 库延后，`call_once` 经 `/MAP` 验证来自 `libmesa_util_c11:threads_win32.c.obj`），但 **仍崩溃在同一位置**，证伪“仅 CRT 链接顺序”假设。
- **WER 取证**：拉取最新 `AppCrash_glprobe_arm64` 的 `Report.wer`：故障模块 `libgallium_wgl.dll`，异常 `c0000005`，偏移 RVA `0xe1ec8`。反汇编该点：
  `ldr x9,[TEB+0x58]; ldr w8,[_tls_index]; ldr x8,[x9,x8,lsl#3]; add x8,x8,#0x5db000; add x8,x8,#0x90; str x9,[x8]` → 正是 `thread_local call_once_context` 写入。
- **根因**：ARM64 交叉构建链接参数含 `/merge:.tls=.rdata`，`.tls` 被并入 `.rdata` 后，`IMAGE_REL_ARM64_SECREL_*` 重定位把 TLS 变量偏移算成 `.rdata` 段内偏移 `0x5db090`，而 TLS 目录 RawData 大小仅 `0x8034`；写入 TEB TLS 块越界/空指针 → AV。ARM64EC（G7 x64 成功）链接参数无此合并，所以未触发。
- **修复**：从 `mesa-build/cross-arm64-mac.ini` 与 `out/umdtest/roundG10/link_glx.py` 移除 `/merge:.tls=.rdata`；Meson reconfigure 未刷新已缓存 `c_link_args`，故同时从 `build-gl/build.ninja` 去除（备份 `build.ninja.bak_tls`）。重建后 NAT `libgallium_wgl.dll` 出现正常 `.tls` 段（RawData 0x180D3A000..0x180D42034），重定位偏移核对正确（ARM64X 链接中 native `call_once_context` 偏移 0x10020、EC 0x10040；`util_call_once_data_slow` 反汇编 `add #0x10000 + #0x20/#0x40` 正常）。
- **附带修正**：ARM64X 的 `link_glx.py` 最初也带了 `/merge:.tls=.rdata`，已一并移除；验证 ARM64X `libgallium_wgl.dll` 存在 `.tls` 段且 native/EC 双 TLS 目录正确（Raw 0x181A0B000..0x181A1B058，索引分别 0x18199B260 / 0x1819C0470）。

## §239 G10：ARM64X 单目录双架构真机验证全通（2026-12-19 02:33:38–02:36:29 dt=171s）
- 交付形态：三个 ARM64X DLL（NAT `build-gl` + EC `build-gl-ec` 合并，`/MACHINE:ARM64X /DEF.. /defarm64native..`，Mesa 静态库在 CRT 之前）：
  `out/gl-freedreno-arm64x/`（同 `out/umdtest/roundG10/glx64x/`）：
  - `opengl32.dll` 135,168B md5 `7186f82b06cf64bc09b5117e571dd42e`（762 导出 = 381×双视图）
  - `libgallium_wgl.dll` 27,068,928B md5 `f293473e4bddef6566aa0dee6c662a53`（98 导出，含 `.tls`）
  - `libglapi.dll` 758,784B md5 `cc9dd1bc522b676ed05494fff189b60b`（36 导出，含 `.tls`）
- G10 测试目录 `S:\G10\glbin\` 同时放 3 个 ARM64X DLL + `glprobe_arm64.exe` + `glprobe_x64.exe`（单目录双架构加载）。
- **ARM64 原生结果（`out/umdtest/roundG10/out/gl_arm64.txt`）**：加载 `S:\G10\glbin\opengl32.dll`；`[freedreno_wgl] gdikmt device ... freedreno screen ... name=FD660`；`wglCreateContext=0x1`、`wglMakeCurrent=1`；`GL_VENDOR=freedreno`、`GL_RENDERER=FD660`、`GL_VERSION=3.2 (Compatibility Profile) Mesa 24.3.0-devel (git-62f1e49a1e)`、GLSL 1.50；clear readback `64,128,191,255 glErr=0x0`；三角形中心 `255,0,0,255`、角 `64,128,191,255`、`glErr=0x0`；`wglSwapBuffers=1`×2；`==== glprobe done ====`。
- **x64/ARM64EC 结果（`gl_x64.txt`）**：同样全通（FD660 / GL 3.2 / readback 完全一致 / Swap ×2 / done）。
- **UMD 证据**：`gl_arm64_umd-7260.log` 与 `gl_x64_umd-4264.log` 均出现 `[freedreno_wgl] shared 0x40000302/0x40000342 -> alloc 344x261 d3dfmt=21 pitch=1536 bo=247/823 ...` → `imported bo=... -> pipe_resource` → `DXGI Present #1/#2 -> 0x0`。
- **截图**：`out/umdtest/roundG10/out/shot_gl_arm64.png` 与 `shot_gl_x64.png` 均为 GL Probe 窗口整窗绿色；`status.txt` dwm(1808)/explorer(5284) 存活，`crashdumps.txt` 空，`wer_archive.txt` 无新增 glprobe 崩溃；`md5.txt` UMD `d8229eaa8dc331c08ee191c966dd952f`、KMD `c4b4a5a5c0fda52db99df6a20ef0fc7a` 校验一致；`probe_x64 rc=0`、`t_tri rc=0`。

## §240 OpenGL 交付与使用说明（2026-12-19 02:36）
- 最终交付目录：`<repo>/out/gl-freedreno-arm64x/`，含 `opengl32.dll` + `libgallium_wgl.dll` + `libglapi.dll` 及 `README.txt`；三 DLL 均为 ARM64X，ARM64 进程走 native 视图、x64 进程走 ARM64EC 视图。
- 使用方式：把该目录 3 个 DLL 复制到目标 exe 所在目录（app-local）；`System32\opengl32.dll` 被 WRP 保护不可替换。运行目标 exe 即加载 freedreno FD660 硬件 OpenGL 3.2 Compatibility（兼容立即模式、GLSL 1.50、wglSwapBuffers 经 D3D11 共享纹理 + Topaz UMD BO 导入上屏）。
- 源码/脚本：`/private/tmp/mesa`（含 `freedreno_wgl.c`、`wgl.c`、`dxgi_framebuffer.cpp` 修改；临时 `[glck]` 检查点已全部清除）；`mesa-build/build-gl`（ARM64）、`mesa-build/build-gl-ec`（ARM64EC）；`mesa-build/bin/{lld-link,llvm-lib}` 包装器（CRT 延后、zlib 追加、按 obj 机器类型选 lib machine）；`out/umdtest/roundG10/link_glx.py`（ARM64X 链接）；`out/umdtest/roundG10/{000-g10.cmd,deploy_g10.sh,pull_g10.sh}`；G8/G9 诊断结果保留在 `roundG8/`、`roundG9/`。
- 限制/未做：仅 OpenGL（WGL）；Mesa 版本 24.3.0-devel；无 EGL/GLES/Vulkan 硬件（Vulkan Turnip 仍搁置）；System32 WRP；x86（32 位）进程未验证（ARM64X 仅 ARM64+ARM64EC/x64）；OpenGL 性能未测；未动 KMD/UMD/其他分区（md5 保持不变）。

## §241 H16：D3D11 DDI + FL11_0/SM5 原型（TOPAZ_D3D11=1 门控）
- 目标：在自研 Mesa `d3d10umd`（TopazGpu）上增加 D3D11_0 DDI 表皮 + FL11_0/SM5 解析，默认行为不变（仅 `TOPAZ_D3D11=1` 时向 runtime 暴露 D3D11 版本与 D3D11 caps）。
- 源码改动（`/private/tmp/mesa/src/gallium/frontends/d3d10umd/`）：
  - `State.h`：`#define SUPPORT_D3D11 1`，`Device::isD3D11`。
  - `Adapter.cpp`：`TopazD3D11Enabled()` 读 `TOPAZ_D3D11[0]=='1'`；`OpenAdapter10/10_2` 接受 D3D11 接口版本；`GetSupportedVersions` 开启时返回 5 项（`000a000100040000, 000a000600000000, 000a000900000000, 000b000a00020000, 000b000b00020000`），关闭时仍为 3 项；详细日志。
  - `Device.cpp`：约 720 行 D3D11 DDI 包装与 `FillD3D11DeviceFuncs`（150 字段全填）；`CreateResource11` 复用 D3D10 前缀兼容结构；SRV/DSV 适配；`SetRenderTargets11`；GS/SO、Hull/Domain、Compute 创建返 E_OUTOFMEMORY；UAV/deferred/commandlist/indirect/DW 为 stub；`CheckFormatSupport` 对 D3D11 设备补 BUFFER/VERTEX_BUFFER；`CreateDevice` 按 `pCreateData->Interface==0xb000a/0xb000b` 置 `isD3D11` 并选表。
  - `ShaderParse.h/.c`、`ShaderTGSI.c`、`Shader.cpp`：SM5 容错（链式 extended opcode token、RESOURCE_DIM/RETURN_TYPE、可选 DCL_RESOURCE 尾 token、`DERIV_RTX_COARSE/FINE`、`DERIV_RTY_COARSE/FINE`、`RCP`）；解析失败/不支持时干净返回 NULL → `CreateShader` 返 `E_OUTOFMEMORY`（runtime 可接受的唯一非致命错误），不崩溃。
- 构建/签名：venv PATH 下 ninja 构建 NAT `build-d3d10-19` 与 EC `build-d3d10-ec`；`out/umdtest/roundH16/link_h16.py`（H17/H18 沿用 `link_h17.py/link_h18.py`）链接 ARM64X；`osslsigncode sign -certs pki/chain.pem -key pki/leaf.key -h sha256 -n "odin bringup"` 签名。H16 signed md5 `378493ce6646b8cbff66ee6f03a6f2cf`。
- H16 真机：runtime 仍选 D3D10_0_7 DDI（`CreateDevice ifc=0xa0009`），`D3D11CreateDevice(11_0)` 失败。

## §242 H17：`3DPIPELINESUPPORT` 位图修复，runtime 首次选中 D3D11 DDI
- 逆向 `/private/tmp/d3d11.dll`（10.0.26100.10248，ARM64X）：`GetCaps` wrapper `0x1aea0`、`GetSupportedVersions` wrapper `0x1bc10`；3DPIPELINESUPPORT 解析在 `0xbc30-0xbd3c`：bits0-3 popcount→1:FL10_0/2:10_1/3:11_0/4:11_1，必须连续累积。此前 H16 返回 `0x5`（缺 10_1）被 popcount 判为 FL10_1。
- 修复：`GetCaps D3D11DDICAPS_3DPIPELINESUPPORT(130)` 在开启时返回 `0x7`（10_0|10_1|11_0）。H17 signed md5 `d190dbc32c45629f26faf946043d1d4e`。
- H17 真机：runtime `OpenAdapter10_2 ifc=0xb0011 ver=0x60000`，`GetCaps type=130 caps=0x7`，`GetSupportedVersions` count=0→5 再取 5 项，随后 `GetCaps 128(THREADING)`、`GetCaps 129(SHADER)`，但 `D3D11CreateDevice` 全部返 `hr=0x887a0020`（DXGI_ERROR_DRIVER_INTERNAL_ERROR），从未进 CreateDevice。
- 逆向定位：`d3d11.dll 0x3e968` 查 128、`0x3e9c0` 查 129；`0x3ea24` 对 FL>=11_0 要求 SHADER caps bit1（值 `0x2`），否则 `0x40758` 返回 `0x887a0020`（字符串 `0x3aa378` = "Driver doesn't support compute on FL11"）。

## §243 H18：SHADER caps=0x2 修复 → FL11_0 设备/SM5 shader/swapchain/ANGLE D3D11 全通（2026-12-19 03:18:22–03:20:51 dt=149s）
- 修复：`GetCaps D3D11DDICAPS_SHADER(129)` 开启时返回 `0x2`（`..._COMPUTE_PLUS_RAW_AND_STRUCTURED_BUFFERS_IN_SHADER_4_X`）；`THREADING(128)=0`。signed UMD md5 `27267d5c90458b9ad4c77e485e90026a`（KMD 保持 `c4b4a5a5c0fda52db99df6a20ef0fc7a`）。cmd `out/umdtest/roundH18/000-h18.cmd` md5 `c5fe64fb74efabff21f66136a85f054e`。
- 真机结果（`out/umdtest/roundH18/out/`，`win_topaz/` 拉回全部 UMD 日志）：`status.txt` 03:17:01 start→ready→`t_tri rc=0`→`probe_x64 rc=0`→dwm.exe 1844/explorer.exe 5308 存活→03:20:01 done，无新 dump/WER（wer_archive 为历史）。
  - D3D10 回归（不设 `TOPAZ_D3D11`）：`d3dtest.exe tri` D3D11CreateDevice hr=0 fl=0xa000，`pixel[0,0]=ff4080ff pixel[63,63]=ff4080ff` PASS。
  - `probe_x64.txt`（`TOPAZ_D3D11=1`）：`D3D11CreateDevice` **FL11_0 成功**（adreno adapter 与 pAdapter=NULL HARDWARE 均 `hr=0 got_fl=0xb000`；FL10_1→`0xa100`、FL10_0→`0xa000`、default→`0xb000`、BGRA 变体成功、BGRA+VIDEO 10_0 `0x887a0004` 预期不支持 video）；QI `ID3D11Device1`/`IDXGIDevice1/2`/`ID3D10Multithread` OK、`ID3D11VideoDevice` E_NOINTERFACE；`Threading` cmdlists=0；**`vs_4_0/ps_4_0`、`vs_5_0`（524B）/`ps_5_0`（488B）、`vs_4_0_level_9_3/ps_4_0_level_9_3` 全部 CreateShader hr=0**；swapchain 4 种（FLIP_DISCARD/FLIP_SEQUENTIAL/DISCARD BGRA8、FLIP_DISCARD RGBA8）CreateSwapChainForHwnd/GetBuffer/CreateRTV/Present/Present(1) 均 hr=0；WARP 参考正常。
  - ANGLE 硬件后端：米哈游启动器（ANGLE 2.1.19909）与 QQNT（ANGLE 2.1.26625）的 `libEGL.dll` 在 `[default]`/`[D3D11-HW]` 下均 `GL_RENDERER=ANGLE (Qualcomm, Surface Duo 2 Adreno(TM) 660 GPU (0x36334131) Direct3D11 vs_5_0 ps_5_0, D3D11-0.0.0.0)`、`clear+readback px=64,128,191,255 glErr=0x0`（D3D11 FL11_0 路径真实 GPU 清屏+回读）。
  - UMD 日志（`win_topaz/umd-5388.log` = gpuprobe 进程含 ANGLE 同进程）：`CreateDevice ifc=0xb000b flags=0x4 flvl=2`、`FillD3D11DeviceFuncs done (1200 bytes)`、`CreateDevice ok d3d11=1` 多次；`CreateVertexShader tok0=0x00010040/0x00010050 len=23/24`、`CreatePixelShader tok0=0x00000040/0x00000050 len=14/15` 均成功；ANGLE 大量 `CreateResource11`/`ResourceCopyRegion`。日志中 `SetError 0x887b0001 in QueryGetData:258` 是 `DXGI_DDI_ERR_WASSTILLDRAWING` 正常轮询。
- ESP 空间教训：H16 曾把 16MB UMD 备份写进 ESP 导致写满中止；此后 H17/H18 不在 ESP 存大日志/大备份，UMD 日志从 `/mnt/win/ProgramData/topaz` 拉取（ESP 仅剩约 4.2MB）。
- 已知限制（截至 H18）：Compute/Hull/Domain/Geometry/UAV/deferred contexts 未实现（对应 Create*Shader 返 E_OUTOFMEMORY，runtime 不崩）；Video 不支持；独立 FL11_0/SM5 Draw+readback 验证待 H19。


## §244 H19–H23：FL11_0/SM5 Draw+readback 全通（BFI 4 源修正）与 DeferredContext stub（2026-12-19 03:42）
- 探针：`d3dtest/d3d11probe.cpp` → `out/umdtest/roundH20/bin/d3d11probe.exe` md5 `46cde8aa256dd9c67e3217d0b13af52b`（修正 T2 中点期望 `(128,65,63,255)`；T1 `vs_5_0`+`ps_5_0` 常量色、T2 VB+InputLayout+`vs_5_0`/`ps_5_0` 顶点色插值、T3 `ps_5_0` cbuffer、T4 Texture2D/SamplerState Sample、负向 CreateComputeShader/CreateGeometryShader/CreateDeferredContext）。
- H19（UMD H18 `27267d5c…`）：T2 **PASS**（`p00=ff7f0180`、`pmid=ff3f4180`、`p63=ff017f80`）；T1/T3/T4 失败同因 `CreateVertexShader(vs_5_0) hr=8007000e`，日志 `Shader_tgsi_translate: unsupported opcode 140 (0x8c) sm=5.0`（BFI）。d3d11.dll 在 UMD E_OUTOFMEMORY 时会抛 C++ 异常 e06d7363（探针 VEH 捕获后继续，不影响 API 返回）。
- H20（UMD `249ee0f2dd2697a22372ce424b3ca894`，已加 ShaderParse/ShaderTGSI 位操作映射）：T2 再次 PASS；T1/T3/T4 仍在 BFI 失败 → 说明不是翻译表缺失而是解析器置 `unsupported`。
- H21 诊断（UMD `268bf5c37b086be1cb3ce0ddb5ccf6ea`，加 parse 失败原因日志 + 原始 token dump）：T1 `vs_5_0` 60 tokens dump 定位：`0b00008c`（len=11）BFI 编码为 **4 个源操作数**：`bfi dst, src0(width)=l(1), src1(offset)=l(1), src2(insert)=v0.x, src3(base)=l(0)`；之前 `opcode_info[BFI]={1,3}` 只解析 3 源，尾部多 2 token 触发 `parse: layout mismatch op=140 len=11 delta=-2`。按官方语义：`width=src0&0x1f, offset=src1&0x1f, mask=((1u<<width)-1)<<offset, dst=(base&~mask)|((insert<<offset)&mask)`；同时核对 `UBFE/IBFE` DXBC 顺序为 `(width, offset, value)`，与 TGSI `(value, offset, width)` 相反。
- 源码修复（`/private/tmp/mesa/src/gallium/frontends/d3d10umd/`，备份 `.bak_H20/.bak_H22`）：`ShaderParse.c` BFI `num_src=4` + parse 诊断日志；`ShaderTGSI.c` BFI 展开 4 源（SHL/UADD/AND/NOT/OR，width/offset 掩 0x1f）、UBFE/IBFE 重排为 TGSI 顺序并掩 width/offset 0x1f；opcode_xlate 中 UBFE/IBFE/BFI 置 TGSI_EXPAND。
- H22（UMD `39a8a8ac30f21104127e610c96764f59`）：**probe 4/4 PASS**（`out/umdtest/roundH22/out/probe_d3d11.txt`）：T1 三像素 `ff4080ff` OK；T2 `p00=ff7f0180 pmid=ff3f4180 p63=ff017f80` OK；T3 cbuffer `p00=pmid=p63=ff408080`（128,128,64,255）OK；T4 Texture2D/SamplerState `p00=pmid=p63=ffbf8040`（64,128,191,255）OK；负向 CS/GS 干净返 `hr=8007000e`；`t_tri` D3D10 回归 PASS；dwm 1788/explorer 5308 存活、crashdumps 空、WER 无新增；UMD 日志仅 CS/GS 预期错误，无 unsupported opcode。
- H23（当前设备 UMD `1a7929cb38a4cb389463d8e791517594`，将 `CreateDeferredContext11` stub 改为 `SetError(E_OUTOFMEMORY)`）：T1–T4 仍全 PASS、T2 像素一致、D3D10 回归 PASS、dwm 1812/explorer 5404 存活、无 dump、`umd_md5` 校验 `1a7929cb…`。注意：探针 `CreateDeferredContext(0)` 仍返回 `hr=00000000`，UMD 日志未见 `CreateDeferredContext called` → d3d11 runtime 在 THREADING=0 时未调用 UMD 的 pfnCreateDeferredContext（已知限制，deferred context 实际不可用；后续如需可查 runtime 对 D3D11DDI_DEVICEFUNCS 的调用条件）。
- 当前限制（截至 H23）：Compute/Hull/Domain/GS/UAV/Deferred/Video 未实现（CS/GS CreateShader 干净返 E_OUTOFMEMORY）；SM5 opcode 覆盖仍有限（已支持常用 SM4 + DERIV_*_COARSE/FINE、RCP、UBFE/IBFE/BFI/BFREV/COUNTBITS/FIRSTBIT_HI/LO/SHI；LOD/GATHER4/SAMPLE_INFO/F32TOF16/F16TOF32/UADDC/USUBB/SWAPC 等未实现，遇未知 opcode 仍返 E_OUTOFMEMORY 不崩）；仅 FL11_0（无 11_1/11_2）；KMD 未改 `c4b4a5a5c0fda52db99df6a20ef0fc7a`；H15 备份 `526f39639b0839071bd7657d04d335d5` 保留；只 fastboot boot AUD88 未 flash；原神本体未安装（仅安装器），DX11 路径已可供安装后实测；DX12 仍未实现（Mesa d3d10umd 无 D3D12 UMD；qcdx 历史 AddDevice 0xC0000182 + 缺伴生驱动；Turnip 枚举通但 stage6 冻机）。


## §245 H24–H25：T5/T6 探针与 SM4 LOD swizzle 修复；T5 RESINFO 根因定位（2026-12-19 04:38）
- 探针扩展（`d3dtest/d3d11probe.cpp`）：新增 **T5 texture_getdimensions**（`HLSL_INFO`：`Texture2D.GetDimensions(0,w,h,n)` → DXBC `RESINFO`+`UTOF`，期望像素 `(16,8,1,255)`）、**T6 calculate_lod**（`HLSL_LOD`：`CalculateLevelOfDetail/Unclamped`，期望 `(128,64,0,255)`）。
- **H24**（signed `96003d674cfd7217c166ba174205d884`）：probe **pass=6 fail=2**（T1–T4 PASS，T5/T6 FAIL，T7/T8 PASS），D3D10 `tri` 回归 PASS，dwm/explorer 存活、无 dump。
- **H25**（signed `b62c2750ff7a7d82b3579c790d5f7ff1`，当前设备）：`tgsi_to_nir.c` `ttn_sm4_lod` swizzle 修复 → **T6 PASS**（p00=`ff004080`，R=128 G=64）；`Shader.cpp` `DestroySampler` 槽位失效清理；保留 `ttn_sviewinfo` 的 `TOPAZ_SVIEWINFO` 诊断。probe **pass=7 fail=1**（仅 T5 FAIL，像素 `ffffffff`）；日志 `TOPAZ_SVIEWINFO sview=0 target=0x2 dim=1 array=0 shadow=0 stype=0xa0 nsamp=1`；TGSI dump 显示 RESINFO 走了 RCPFLOAT 分支（`SVIEWINFO TEMP[1]` + `I2F TEMP[1]` + `RCP TEMP[0].x/.y` + `MOV TEMP[0].z,TEMP[1].w`），尽管 DXBC RESINFO opcode token `0x8900103d` bits[12:11]=2=RETURN_UINT。D3D10 `tri` PASS、dwm/explorer 存活、无崩溃/WER/dump。
- **诊断坑**：`IR3_SHADER_DEBUG=disasm` 在 Windows freedreno 不可用——`ir3_shader.c` `assemble_variant` 的 `open_memstream` 被宏映射为 `fd_wddm_open_memstream`（`fd_wddm.c` stub 直接返回 NULL）→ `fprintf(NULL)` → UCRT invalid parameter → fastfail `0xC0000409`；且 `tgsi_dump` 走 `OutputDebugStringA` 触发大量 `DBG_PRINTEXCEPTION_C`。H25 cmd 已删除 `MESA_LOG`/`IR3_SHADER_DEBUG`（修正后 md5 `f728a3891fa09c2023afa6c7a33d62c2`）。
- **T5 根因（H26 修复）**：`ShaderParse.h` 中 `opcode->specific` union 的 `dcl_resource_dimension` 与 `resinfo_ret_type` 共用存储。T5 DXBC 的 RESINFO 带链式扩展 token `0x800000c2`（类型 2=RESOURCE_DIM，dim=3=TEXTURE2D）与 `0x00155543`（类型 3=RESOURCE_RETURN_TYPE，四分量全 5=FLOAT）。`ShaderParse.c` 先由 opcode token 解出 `resinfo_ret_type=2 (UINT)`，随后处理 RESOURCE_DIM 扩展 token 时写 `specific.dcl_resource_dimension=3` **覆盖**了 `resinfo_ret_type`；`ShaderTGSI.c` RESINFO 的 `if (==UINT) / else if (==FLOAT) / else` 因此落入 RCPFLOAT 分支：对 (16,8,1) 做 I2F+RCP，接着 DXBC `UTOF` 被译成 TGSI `U2F` 把浮点位型当 uint 转成十亿级数值再乘 1/255 → 全部饱和 255 → `ffffffff`。**修复**：把 `dcl_resource_dimension` 移出 `specific` union 改为 `Shader_opcode` 顶层字段（`ShaderParse.h`、`ShaderParse.c` 两个赋值点、`ShaderTGSI.c` DCL_RESOURCE 4 处引用同步改）。H26 signed UMD `a4b9af33d89eb6dc79698304ee8409bf`（unsigned `545627d1afb0d13d1bee45ab90f540d7`），cmd `44b46a688dfb6c2b89adeacf782b16b5`。

- **H26 真机结果（04:38:37 boot → 04:40:42 recovery dt=125s，`out/umdtest/roundH26/`）**：probe **pass=8 fail=0 RESULT: PASS**（T1–T8 全 PASS；T5 三像素 `ff010810` = R=16 G=8 B=1 A=255 命中期望 `(16,8,1,255)`，T6 `ff004080`，T7 gather4 R=`ff8010c0` G=`ff008080`，T8 gather4_cmp=`ffffffff`）；`d3dtest tri` D3D10 回归 PASS（`ff4080ff`）；dwm 1792 / explorer 5352 存活；crashdumps 空、WER 无新 d3d11probe 崩溃；`umd_md5` 确认 System32 UMD `a4b9af33d89eb6dc79698304ee8409bf`；T5 TGSI dump 已变为 `0: SVIEWINFO TEMP[1], IMM[0].xxxx, SVIEW[0]` → `1: MOV TEMP[0].xyz, TEMP[1].xywz` → `2: U2F TEMP[0].xyz, TEMP[0].xyzx` → `3: MUL OUT[0].xyz, TEMP[0].xyzx, IMM[1].xxxy`。负向阶段 CreateComputeShader/CreateGeometryShader 仍干净返 `8007000e`（`EXCEPTION e06d7363` 为 d3d11.dll 内部被 runtime 处理，正常）；CreateDeferredContext hr=0（runtime THREADING=0 未调 UMD，已知限制）。
- 当前状态（H26）：独立 FL11_0/SM5 探针 8/8 PASS；设备 UMD `a4b9af33d89eb6dc79698304ee8409bf`；KMD 仍 `c4b4a5a5c0fda52db99df6a20ef0fc7a`；H15 备份保留；仅 fastboot boot AUD88 未 flash。已知限制同上：Compute/Hull/Domain/GS/UAV/Deferred/Video 未实现；部分 SM5 opcode 未覆盖；仅 FL11_0；**DX12 未实现**；原神本体未安装（仅安装器）；`ttn_sviewinfo` 的 `TOPAZ_SVIEWINFO` 诊断 fprintf(stderr) 仍在（可后续加 env 门控或移除）。

## §246 H27–H29：F32TOF16/F16TOF32 修复 + SAMPLE_INFO/SAMPLE_POS 与 MSAA 渲染（2026-12-19 05:06）
- **H27**：新增 T9 `f32tof16/f16tof32` 与 T10 `texture2dms_sample_info_pos` 探针（`d3dtest/d3d11probe.cpp`）。T9 FAIL 像素 `ffc0c0c0`（G=192 应为 128）：根因 `F32TOF16/F16TOF32` 被译为 TGSI `PK2H/UP2H` 打包/解包语义，而 DXBC 是逐分量。T9b `uint64_t` 编译失败（FXC 47 不支持，SKIP）。T10 `CreatePixelShader hr=8007000e`，UMD 日志 `unsupported opcode 110 (0x6e)`=SAMPLE_POS（dxbc_21 含 SAMPLE_POS 0x6e + SAMPLE_INFO 0x6f）。
- **H28**：改为逐分量展开，但就地写 dst 覆盖同寄存器后续分量源（`f32tof16 r0.yz, r0.xxyx` 别名）→ T9 仍 FAIL `ffc000c0`（G=0）。H28 signed md5 `74eabfca1834f773f3ad8fa8e7557d63`。
- **H29 源码修复**：
  - `ShaderTGSI.c`：`F32TOF16/F16TOF32` case 开头把 src 快照到临时寄存器 `in`（`ureg_MOV(in, src)`，结尾释放）避免别名覆盖；`opcode_xlate` 的 `SAMPLE_POS/SAMPLE_INFO` 改 `TGSI_EXPAND`；新增 `SAMPLE_INFO`（`TGSI_OPCODE_SAMPLE_INFO`：SVIEW src1，按 `sample_info_uint` 选择 UINT 原样或 I2F）与 `SAMPLE_POS`（`TGSI_OPCODE_SAMPLE_POS`：3 src=index/SVIEW/dummy）。
  - `ShaderParse.h/.c`：`Shader_opcode` 顶层新增 `bool sample_info_uint`；`opcode_info` SAMPLE_POS `{1,2,0}`、SAMPLE_INFO `{1,1,OP_SAMPLE_INFO_RET_TYPE}`；控制位 bit11 `0x800` 解析为 `sample_info_uint`；尾部 token switch 接受 SAMPLE_POS 尾随 0 DWORD（非零则 unsupported）。
  - `tgsi_to_nir.c`：新增 `ttn_sm4_texture_samples`（`nir_texop_texture_samples`，dest_type uint32，dest size 1）与 `ttn_sm4_sample_pos`（31 项标准采样位置表 1/16 单位，`valid=(idx<count)&&(idx<=16)`，`raw=count+idx-1`，bcsel 链返回 vec2）；`ttn_emit_instruction` 新增 `TGSI_OPCODE_SAMPLE_INFO`（取 `Src[1]` SVIEW）与 `TGSI_OPCODE_SAMPLE_POS`。
  - 探针 T10 升级为真渲染测试：4x4 `R8G8B8A8_UNORM`、`SampleDesc.Count=2`、SRV；`uint w,h,n; mstex.GetDimensions(w,h,n); float2 sp=mstex.GetSamplePosition(0); return float4(w/16, sp.x*0.5+0.5, sp.y*0.5+0.5, n*0.25);` 期望 `(64,159,159,128)` 容差 2。
  - 构建：ninja `build-d3d10-19` 与 `build-d3d10-ec` 均成功；`out/umdtest/roundH29/link_h29.py` 链接 ARM64X unsigned 16513024B；`osslsigncode sign` 输出 signed md5 `a5e0b050c14052288daa30b6502883ad`（16516560B）；probe md5 `a4a00411137c3e4b609daf14e5de224d`。
- **H29 真机（05:03:52 boot → 05:05:57 recovery dt=125s，`out/umdtest/roundH29/`）**：probe **pass=10 fail=0 RESULT: PASS**。T9 三像素 `ffc080c0`=(192,128,192,255) OK；T10 三像素 `809f9f40`=(64,159,159,128) OK（CreateVertexShader/CreatePixelShader/MSAA tex/SRV 均 hr=0，pixel 在 `(192,128,192,255)` 处为 `ffc080c0`、T10 为 `809f9f40`，验证 SampleInfo count=2、GetSamplePosition(0)=(0.25,0.25)、w=4、`nir_texop_texture_samples` 与采样位表均正确）；T1–T8 全 PASS；`t_tri` D3D10 回归 PASS（`ff4080ff`）；dwm 1808 / explorer 5360 存活；`umd_md5` 确认 System32 UMD `a5e0b050c14052288daa30b6502883ad`；无新 d3d11probe 崩溃（probe 输出中 `EXCEPTION e06d7363` 为 d3d11.dll 内部首次异常、被 runtime 处理，rc=0）。CS/GS 负向仍返 `8007000e`。
- 当前限制：Compute/GS/Hull/Domain/UAV/Deferred/Video 未实现；UADDC/USUBB/SWAPC 未运行验证（FXC 47 无 uint64_t）；仅 FL11_0；**DX12 未实现**；原神本体未安装（仅安装器）。下轮计划：GS（ir3 已有 `ir3_nir_lower_gs` 与 `nir_lower_io` per-vertex input 支持，需补 ttn GS properties/input 数组/EMIT-ENDPRIM 与 UMD `CreateGeometryShader`）或 Compute/UAV。

## §247 H30：Geometry Shader 支持（SM5 GS 字节码 + ir3 GS lowering 闭环，2026-12-19 05:33）
- **H30a（run A/B）**：`out/umdtest/roundH30/` 首次部署（UMD md5 `702d7528a7970c29e413689a783e5649`）因 ESP 100% 满（H29/H30 bin 并存 0K free）导致 cmd 卡住，用户 580s 强制重启；清 `/mnt/esp/H29/bin` 得 284K free 后 ESP-only 启动（NTFS 脏卷只读、未 fsck，run B 正常 shutdown dt=122s）。run B 探针 T1–T10 PASS、T11 `CreateGeometryShader hr=8007000e`，日志根因 `Shader_tgsi_translate: unsupported opcode 143 (0x8f)`（`DCL_STREAM`），GS blob 还含 `0x75 EMIT_STREAM`（dxbc_23 含 0x75/0x76，dxbc_26 含 0x75）。
- **H30b 源码修复**（`/private/tmp/mesa/src/gallium/frontends/d3d10umd/`）：
  - `ShaderParse.c`：`opcode_info` 新增 `DCL_STREAM {1,0,OP_DCL}`、`EMIT_STREAM/CUT_STREAM/EMITTHENCUT_STREAM {0,1,0}`（designated init）；src 0-component 操作数 assert 放宽允许 `D3D11_SB_OPERAND_TYPE_STREAM (16)`。
  - `ShaderTGSI.c`：`opcode_xlate` 新增上述 4 opcode（`TGSI_EXPAND`）；translate switch 新增 `DCL_STREAM`（忽略/告警非 0 stream）、`EMIT_STREAM`→`ureg_EMIT(0)`、`CUT_STREAM`→`ureg_ENDPRIM(0)`、`EMITTHENCUT_STREAM`→EMIT+ENDPRIM。
  - `tgsi_to_nir.c` 为 H30a 已加的 GS 支持（GS default info、property GS_INPUT/OUTPUT_PRIM/MAX_OUTPUT_VERTICES/INVOCATIONS、PRIMID/INVOCATIONID 系统值、GS 输入数组 var 与 `deref_array(vidx)` 读取、EMIT→ttn_emit_output_stores+nir_emit_vertex、ENDPRIM→nir_end_primitive、RET 前 output stores）保留并备份 `.bak_H30`（ShaderParse.c/ShaderTGSI.c/Shader.cpp/Shader.h/Device.cpp/tgsi_to_nir.c）。
  - 备份：`ShaderParse.c.bak_H30`、`ShaderTGSI.c.bak_H30`（另 H30a 已留 `Shader.cpp.bak_H29` 等）。
- **构建/签名**：ninja `build-d3d10-19` 与 `build-d3d10-ec` 通过（需 `PATH=mesa-build/bin:$PATH` 才能找到 clang-cl wrapper）；复制 `out/umdtest/roundH30b/link_h30b.py` 链接 unsigned 16517632B；`osslsigncode sign -certs pki/chain.pem -key pki/leaf.key -h sha256 -n "odin bringup"` → signed md5 **`87452a9cd0e624a3db2fbe7d899767b8`** 16521168B；bin `d3d11probe.exe` md5 `6257f11e3c8d77c49d70276419df8f78`、`d3dtest.exe` md5 `474b4fcdfbc6ad39a8fbfc322c68f63c`、`000-h30.cmd` md5 `acf1450f743acaa351771f45bb88dd6b`（CRLF 54 / CRCRLF 0）。
- **H30b 真机（05:30:37 boot → 05:32:42 recovery dt=125s，`out/umdtest/roundH30b/`）**：NTFS 用 `mount.ntfs -o rw` 成功挂载；部署脚本 `deploy_h30b.sh`（EXPECT_UMD=702d7528…，NEW_UMD=87452a9c…，含 SYSTEM hive 修复校验）。探针 **pass=11 fail=0 RESULT: PASS**：新增 T11 三像素 `ffbf8040`=(64,128,191,255) OK；简单 GS 创建成功（`CreateGeometryShader(simple) hr=0`）；`d3dtest tri` rc=0；dwm/explorer 存活；UMD md5 校验一致。日志 `umd-8668.log`：`CreateGeometryShader(GS): tok0=0x00020050 len=161 ... handle=...` 与 len=29 均成功。
- **当前限制**：Compute/UAV/Hull/Domain/Deferred/Video 未实现；GS 仅 stream 0、无 Stream Output targets；UADDC/USUBB/SWAPC 未运行验证；仅 FL11_0；**DX12 未实现**；原神本体未安装（仅安装器）。下轮计划：H31 Compute Shader + UAV（CS 翻译/ttn CS 属性/Dispatch11→launch_grid/UAV DDI/CsSetUAV/ClearUAV/SSBO-SRV-UAV 读回探针 T12）。

## §248 H31：Compute Shader + Structured UAV 支持（SM5 CS 字节码 + SSBO + Dispatch 闭环，2026-12-19 05:53）
- **H31 源码备份**：`/private/tmp/mesa/src/gallium/frontends/d3d10umd/*.bak_H31`（State.h、Shader.h、Shader.cpp、Device.cpp、Resource.cpp、ShaderParse.h、ShaderParse.c、ShaderTGSI.c、Adapter.cpp）。
- **解析器（ShaderParse.h/.c）**：
  - `opcode_info` 新增 `DCL_THREAD_GROUP {0,0,OP_DCL}`、`DCL_UNORDERED_ACCESS_VIEW_TYPED/RAW/STRUCTURED {1,0,OP_DCL}`、`DCL_THREAD_GROUP_SHARED_MEMORY_RAW/STRUCTURED {1,0,OP_DCL}`、`DCL_RESOURCE_RAW/STRUCTURED {1,0,OP_DCL}`、`LD/STORE_UAV_TYPED {1,2}`、`LD/STORE_RAW {1,2}`、`LD/STORE_STRUCTURED {1,3}`、`SYNC {0,0,OP_DCL}`。
  - token0：`SYNC` 提取 `sync_flags`；dst 4_COMPONENT 支持 MASK/SELECT_1/SWIZZLE 编码（SELECT_1→`MASK_X<<comp`，fallback `0xf0`），0/1_COMPONENT dst 保持 mask=X；src 4_COMPONENT 非 immediate 也统一 XY.. 默认 swizzle；src 0_COMPONENT assert 放宽 `type<=40`（覆盖 UAV=30/THREAD_* =32..36）。
  - 尾随 token：`DCL_THREAD_GROUP` 读 x/y/z；`DCL_UAV_TYPED/STRUCTURED`、`DCL_RESOURCE_STRUCTURED`、`DCL_TGSM_RAW` 读 1 dword 到 `dcl_uav_stride`；`DCL_TGSM_STRUCTURED` 读 stride+count；越界设 `unsupported=true`。
- **TGSI 翻译（ShaderTGSI.c）**：
  - `opcode_xlate` 新增全部 H31 opcode；`struct Shader_xlate` 新增 `uavs[]`/`uav_stride[]`/`uav_declared[]` 及 `cs_global_id/cs_group_id/cs_local_id/cs_group_index`。
  - `cs_init_sysvals()`：懒声明 `TGSI_SEMANTIC_BLOCK_ID/THREAD_ID/BLOCK_SIZE`，`UMAD` 计算 global_id（DispatchThreadID），`UMUL/UADD/UMAD` 计算 `GroupIndex = tid.y*bsz.x+tid.x+tid.z*bsz.x*bsz.y`。
  - 允许 `D3D11_SB_COMPUTE_SHADER` → `ureg_create(PIPE_SHADER_COMPUTE)`；`DCL_INPUT` 增加 CS 分支（记录忽略 type=32..36）；`translate_operand`/`translate_src_operand` 支持 UAV 与 INPUT_THREAD_* 操作数（注意避免在 `translate_relative_operand` 中误插）。
  - 主 switch：`DCL_THREAD_GROUP`→`TGSI_PROPERTY_CS_FIXED_BLOCK_WIDTH/HEIGHT/DEPTH` + 预计算系统值；`DCL_UAV_RAW/STRUCTURED`→`ureg_DECL_buffer(ureg, idx, false)` 并记录 stride；`DCL_RESOURCE_RAW/STRUCTURED`→共享 ssbo slot 声明；`SYNC`→`ureg_BARRIER`；`LD_STRUCTURED/RAW`→地址 `UMAD(index, stride, byte_off)`/`MOV` + `ureg_memory_insn(TGSI_OPCODE_LOAD, BUFFER, addr, TGSI_TEXTURE_BUFFER, PIPE_FORMAT_R32_UINT)`；`STORE_STRUCTURED/RAW`→UAV dst mask 构造 `ureg_writemask(ureg_dst_register(TGSI_FILE_BUFFER, idx), wm)` + `ureg_memory_insn(TGSI_OPCODE_STORE, ...)`；typed UAV/TGSM/`LD_UAV_TYPED`/`STORE_UAV_TYPED` 记录明确失败。
  - 新增 `Shader_tgsi_get_thread_group()` 扫描 `DCL_THREAD_GROUP` 供 UMD 取 block 尺寸。
- **UMD DDI（State.h/Shader.h/Shader.cpp/Resource.cpp/Device.cpp）**：
  - `Shader` 加 `cs_block[3]`；`Device` 加 `bound_cs`；`Resource` 加 `StructureByteStride`（`CreateResource11` 在 `CreateResource` 返回后写入，因后者 memset）；新增 `UnorderedAccessView { resource, offset, size, raw, valid }` 及 caster。
  - `DestroyShader` 处理 `PIPE_SHADER_COMPUTE`；新增 `TopazCreateComputeShader`（`pipe_compute_state{PIPE_SHADER_IR_TGSI, tokens}` → `pipe->create_compute_state`）；新增 `CsSetShader`（记录 `bound_cs` + `bind_compute_state`）、`CsSetShaderResources`/`CsSetConstantBuffers`/`CsSetSamplers` 转发到现有 Set*(PIPE_SHADER_COMPUTE)。
  - `translation_resource_flags` 加 `D3D11_DDI_BIND_UNORDERED_ACCESS`→`PIPE_BIND_SHADER_BUFFER`。
  - `CreateComputeShader11` 转发真实实现；移除 Cs 四个 stub，`FillD3D11DeviceFuncs` 改指真实 Cs*；`CsSetShaderWithIfaces11` 调用 `CsSetShader`。
  - `CalcPrivateUnorderedAccessViewSize11`→`sizeof(UnorderedAccessView)`；`CreateUnorderedAccessView11` 支持 BUFFER 维度（raw 以字节计、structured 以 `StructureByteStride` 计，支持 FirstElement/NumElements 并 clamp，非 BUFFER 返回 E_OUTOFMEMORY）；`DestroyUnorderedAccessView11` 清零；`ClearUnorderedAccessViewUint11/Float11`→`pipe->clear_buffer(..., 4)`；`CsSetUnorderedAccessViews11` 构造 `pipe_shader_buffer[]` 并对每个有效 UAV 设 `writable_bitmask` 后调 `pipe->set_shader_buffers(PIPE_SHADER_COMPUTE, ...)`；`Dispatch11` 取 `bound_cs->handle` 与 `cs_block`，填 `pipe_grid_info{work_dim=3, grid, block, last_block}` 调 `pipe->launch_grid`；`CheckFormatSupport` 对 `isD3D11 && Format==DXGI_FORMAT_UNKNOWN` 返回 `BUFFER|UAV_WRITES`；`DispatchIndirect11`/`CopyStructureCount11`/初始计数保留 stub 记录。
- **探针**：`d3dtest/d3d11probe.cpp` 新增 `HLSL_CS2` + T12：`RWStructuredBuffer<uint> outBuf : register(u0)`，`[numthreads(4,1,1)]`，用 `SV_GroupThreadID/SV_GroupID/SV_DispatchThreadID/SV_GroupIndex` 写入 `did*1000+gid*100+gi*10+tid`；D3D11 buffer 32B DEFAULT Bind=UAV Misc=STRUCTURED Stride=4，UAV UNKNOWN/NumElements=8，staging 32B，`CSSetShader`/`CSSetUnorderedAccessViews`/`Dispatch(2,1,1)`/`CopyResource`/`Map` 回读；negative 中 CreateComputeShader 文案改 informational。
- **构建/签名**：`ninja -C mesa-build/build-d3d10-19` 与 `build-d3d10-ec` 的 `libgallium.a`+`libd3d10umd.a` 通过；`out/umdtest/roundH31/link_h31.py` 链接 unsigned 16517664B；`osslsigncode sign -certs pki/chain.pem -key pki/leaf.key -h sha256 -n "odin bringup"` → signed md5 **`403233c9f582689f0c25a9e854cee85f`** 16533456B；`d3d11probe.exe` md5 `fa95570347035c6b15ddc33345875a2c`、`d3dtest.exe` md5 `474b4fcdfbc6ad39a8fbfc322c68f63c`；`000-h31.cmd` CRLF 54 / CRCRLF 0。
- **H31 真机**（boot 05:49:52 → recovery 05:51:57 dt=125s，`out/umdtest/roundH31/`，deploy 前清 `/mnt/esp/H30`+`H31` 并确认 ESP 空间）：探针 **pass=12 fail=0 RESULT: PASS**：
  - T12：`CreateComputeShader(cs_5_0) hr=0`；`CreateBuffer(UAV structured) hr=0`；`CreateUnorderedAccessView hr=0`（日志 `buf=... fmt=0 first=0 n=8 flags=0x0 raw=0 stride=4 -> off=0 size=32`）；`Dispatch: grid=2x1x1 block=4x1x1`；回读 `out: 0 1011 2022 3033 4100 5111 6122 7133` **PASS**。
  - T1–T11 全 PASS（回归）；simple empty CS 创建 `hr=0`（informational）；`CreateDeferredContext hr=0`；`d3dtest tri` rc=0 PASS（`ff4080ff`）；dwm/explorer 存活；无新 dump/WER；UMD md5 校验一致。
  - 日志 `umd-7620.log` 显示：`dcl UAV u0 structured stride=4`、CS `DCL_INPUT type=36/33/34/32` 忽略、`CS thread group 4x1x1`、`CreateComputeShader(CS): tok0=0x00050050 len=59 ... group=4x1x1`、`CsSetShader`、`CsSetUnorderedAccessViews start=0 n=1 writable=0x1`、`Dispatch`、`CsSetUnorderedAccessViews ... writable=0x0`、`CsSetShader` 解绑；TGSI (85 tokens) 生成 `COMP / PROPERTY CS_FIXED_BLOCK 4,1,1 / DCL SV BLOCK_ID/THREAD_ID/BLOCK_SIZE / DCL BUFFER[0] / UMAD... / STORE BUFFER[0].x, TEMP[4], TEMP[0].xxxx, PIPE_FORMAT_R32_UINT`。
- **当前限制**：typed UAV（`LD/STORE_UAV_TYPED`）、TGSM、atomics 未实现（明确失败）；`DispatchIndirect`/`CopyStructureCount`/UAV 初始计数仍 stub；`OMSetRenderTargets11` 的 UAV 绑定仍忽略；未测 RAW UAV（RWByteAddressBuffer）/`LD_STRUCTURED`/`SYNC`；仅 FL11_0；Tessellation（Hull/Domain）、Deferred、Video、FL11_1 未实现；**DX12 未实现**；原神本体未安装（仅安装器）。
- **下一步**：阶段 B — 检查设备磁盘/网络与现有安装器，安装原神 PC 本体，拉起游戏收集真实 DX11 日志与失败点，整理缺口清单。


## §249 CPU 锁频修复完成（EPSS 投票）+ 签名/脏 NTFS 恢复 + 用户 GPU 新问题（2026-12-19 06:37）

- **背景**：06:18 PWR3 用含 500ms 值守线程的 odinpep（785c，24528B）验证 EPSS 写成功但未确认运行时效果；随后两次启动 dt=49s 早退（NTFS dirty、无 OdinRun 输出），判定 DriverEntry 创建系统线程导致启动早期复位。
- **Version A（无线程）**：`kmd/odinpep/odinpep.c` 删除 `OdinEpssStartThread`/线程函数与 FDO_START 二次调用，保留 DriverEntry `OdinEpssVote()` 与 IOCTL `0x80002004`（op0 读状态 / op1 写 `+0x320` 及 per-core DCVS）。unsigned 19456B；正常签名 22992B（3fb5）。
- **签名陷阱**：直接把 22992B 零填充到 24528B 会使 Authenticode 失效（osslsigncode verify: "Ignoring PE signature not at the end of the file / No signature found"）；第 3 次启动 06:27 因此进 Startup Repair 卡住，用户长按强制回 TWRP。修复：unsigned 先零填充 1536B → 20992B 再 `osslsigncode sign` → **24528B 且 verify OK**，md5 `5863d4799daf368c9e98abfd59c96d71`（`/private/tmp/odinpep_24528.sys`）。
- **脏 NTFS 写入**：TWRP ntfs-3g 无 force rw（报 unclean/Windows cache），禁 fsck；用 `/private/tmp/ntfs_raw.py` + dd 原始簇补丁写 `C:\Windows\System32\drivers\odinpep66.sys`（MFT record 1470，run vcn0 6 clusters lcn 7069432），未改 MFT/元数据；读回 md5=5863... MATCH。保留 `.bak_preepss`（aa474e65）与 `.bak_pwr3`（4b2e314e，22480B）。
- **PWR4（06:32:06 boot AUD88/set_active a → 06:33:38 recovery，dt=92s，干净无 Startup Repair）**：odinpep loaded（peplog 有 EPSS_DOM/EPSS_SET/EPSS_IOCW），drv_md5=5863...；运行时 EPSS 保持 perf=15/15/20（dom0/1/2）、dcvs=0；强制写后 30M mul-add 基准 **122.05ms**（PWR2 基线 199.82ms，1.64×），pinned 30M volatile cpu4 **571.41→252.49ms**、cpu7 **500.64→169.94ms**；domstate 低字节 lval 动态 81..130（约 1.55–2.50GHz），PPI 仍报 1498/710/845。results 在 `out/umdtest/roundPWR4/out/`。
- **PWR5（构建 pwrdiag v5：冷启动不写、t0/t+6s/末尾强制写三组 30M LCG best-of-3；06:35:15 boot → 06:36:54 recovery，dt=96s）**：驱动仍 5863；`[epss:start]` perf=15/15/20、domstate lval 94/92/118；t0 unpinned 56.92ms（cpu0 342、cpu2 90.9、cpu4 107.6、cpu6 66.8、cpu7 27.7）；t+6s **unpinned 26.11ms**（cpu0 85.4、cpu2 83.4、cpu4 28.41、cpu6 28.53、cpu7 23.73），domstate lval 94/122/140（1804.8/2342.4/2688MHz）；末尾强写同值后 29.20ms（cpu4 27.52、cpu6 26.20、cpu7 20.19）无额外收益 → **DriverEntry EPSS 投票持续生效，CPU 频率已解锁（约 1.80/2.34/2.69GHz），OS PPI 上报旧值仅因缺 _PSS/_CPC/PEP perf states**。results 在 `out/umdtest/roundPWR5/out/`。
- **新用户反馈（06:30）**：暂停原神下载（B2 暂停）；CPU 修好后继续 DX11/DX12；反馈 GPU 任务管理器占用 0% 且界面开始渲染常断层。初探：3D 工作全部经 `DxgkDdiEscape` msm 协议直接写 CP ring（`q2q_wddm_msm_umd.inc`）绕过 WDDM scheduler node，`q2q_wa_submit` 仅处理 Present/CPU copy，故任务管理器节点利用率≈0%；渲染断层疑与 `TopazWddmPresent` 默认 nowait、KMD `q2q_disp_scanout` 直接 MDP `q2q_mdp_scan_point`（VIG0/VIG1+CTL_FLUSH）切换/CPU copy、无 vsync 同步有关。UMD 403233c9、KMD c4b4a5a5 未动。
- **下一步**：DX11 继续（typed UAV/TGSM/atomics、Tessellation、Deferred/Video/FL11_1 探针）；DX12 路线调研；排查 GPU 0% 与断层。B2 暂停。

## §250 H32 真机 16/16 全 PASS：typed/RAW/structured UAV + atomics + TGSM + barrier（2026-12-19 07:26）

- **产物**：`out/umdtest/roundH32/`；最终 UMD `q2qa660umd.dll` 16570320B md5 `8920a1c5782441d3aa162b04235e3e40`（NAT/EC 编译 + `link_h32.py` + osslsigncode `Succeeded`）；probe `out/umdtest/roundH32/bin/d3d11probe.exe` 177664B md5 `04f85822e34144f3991e0589355fb32b`；d3dtest 沿用 H31 md5 `474b4fcdfbc6ad39a8fbfc322c68f63c`；KMD `c4b4a5a5c0fda52db99df6a20ef0fc7a`、H15 备份 `526f39639b0839071bd7657d04d335d5` 未动；`.bak_H32*` 备份保留（`d3dtest/d3d11probe.cpp.bak_H32`、`Device.cpp.bak_H32b`、`ShaderTGSI.c.bak_H32b`）。
- **UMD 修复（H32）**：
  1. `Device.cpp::CreateUnorderedAccessView11` raw UAV：`stride = raw ? 4 : (StructureByteStride ? StructureByteStride : 4)`（首次错误改成 `raw?1` 导致 size 1/4；FirstElement/NumElements 实际为 R32 dword 计数）；保留 clamp。
  2. `Device.cpp::CheckFormatSupport`：D3D11 分支为 `R32_UINT/SINT/FLOAT` 增加 `D3D11_1DDI_FORMAT_SUPPORT_UAV_WRITES`（typed UAV 创建依赖）。
  3. `ShaderTGSI.c` `LD_RAW/LD_STRUCTURED`：解析 dst write mask + resource operand swizzle；低连续且 swizzle 顺序匹配走单次 TGSI LOAD，否则逐分量 `addr+4*swz[i]` 单 dword LOAD → MOV 到 dst 对应分量；日志 `LD_%s wm=... swz=... component-wise`。
  4. `ShaderTGSI.c` `STORE_RAW/STORE_STRUCTURED`：低连续 mask 快速 STORE；非连续 mask 按 compacted slot k 逐分量 `addr+4*k` STORE，日志 `STORE_%s wm=... component-wise`。
- **probe 扩展 T13–T16**（`d3dtest/d3d11probe.cpp`）：`HLSL_CS_ATOMIC_UAV`（T13：Structured+RAW UAV 的 Add/Min/Max/And/Or/Xor/Exch/CmpExch 全套 + 多 UAV）、`HLSL_CS_TYPED_UAV`（T14：RWBuffer<uint/float/int> typed UAV + typed atomics + `ClearUnorderedAccessViewUint` 子范围 + Dispatch）、`HLSL_CS_TGSM`（T15：groupshared raw/structured + `GroupMemoryBarrierWithGroupSync` + 原子计数）、`HLSL_CS_UAV_MULTI`（T16：多 UAV + 多分量 LD/STORE + Pair swizzle）。
- **部署/运行**：
  - run1（07:21:26 boot AUD88 → 07:22:19 recovery dt=97s）：`t_tri rc=0`，T1–T12 回归 PASS，T13/T14/T16 PASS，**T15 实际数据全对**但 probe checker 把 `out[64..79]`（raw0 InterlockedAdd 的 old 值，0..15 排列，不保证顺序）与 sentinel 比较报 `T15 mismatches=16` → probe pass=15 fail=1 rc=7。日志 `umd-8720.log` 确认 `dcl UAV structured stride=4 / raw`、`LD_RAW wm=0x4 swz=0000 component-wise`、`CsSetUnorderedAccessViews n=4 writable=0xf`、`ClearUnorderedAccessViewUint off=1024 size=64`、TGSM offsets 0/16/32/48/176/304、`SYNC flags 0x1800 -> TGSI barrier` ×2、`LD_STRUCTURED wm=0xc swz=0001`/`wm=0x8 swz=0000` component-wise。run1 归档在 `out/umdtest/roundH32/out_run1/`。
  - 修 checker：只比较 `got/exp[0..63]` 与 `[80..95]`，另校验 `[64..79]` 为 0..15 排列；重编 probe md5 `04f85822e34144f3991e0589355fb32b`（未动 UMD）。
  - run2（07:23:55 `fastboot boot AUD88` → 07:25:30 recovery dt=95s）：脚本阈值判 `EARLY_RECOVERY`（注意误报，实际完整跑完），之后 pull/analyze。`status.txt`：ready 07:23:05 → step-d3d10-regress `t_tri rc=0` → step-d3d11 `probe_d3d11 rc=0` → done 07:24:49；`probe_d3d11.txt`：**T1–T16 全 PASS，T13/T14/T15/T16 mismatches=0，`pass=16 fail=0`，`RESULT: PASS`**；T9b uint64 SKIP（FXC 47 不支持，info）；`t_tri` D3D10 回归 PASS（`pixel=ff4080ff`）；dwm 1680 / explorer 5356 存活；crashdumps 空；WER 无新 d3d11probe 崩（新增的 AppCrash_Microsoft.Window 为 OS 队列变动，无 d3d11probe）；`umd_md5.txt` UMD `8920…` / probe `04f858…` / d3dtest `474b4f…` 全部一致；部署后 ESP free 100K，未删 H28/H29。
- **结论**：H32 完成，阶段 C 进度 30%（加权 6%），总进度 31%。持续限制：SRV RAW/STRUCTURED buffer LD 未实现；`DispatchIndirect`/`CopyStructureCount`/UAV 初始计数 stub；OMSetRenderTargets11 UAV 忽略；typed UAV 仅 R32_UINT/SINT/FLOAT buffer；FL11_1、Tessellation（Hull/Domain）、Deferred/Video 未实现；DX12 未实现；原神暂停；GPU 0% 与初渲染断层待查。
- **下一步**：继续 DX11 缺口（SRV RAW/STRUCTURED buffer 读、UADDC/USUBB/SWAPC、FL11_1、Tessellation、Deferred/Video）与 DX12 路线（Turnip + ARM64EC vkd3d-proton）、GPU 0%/初渲染断层排查。
## §251 H33/H34 SRV RAW/STRUCTURED buffer 读取真机 17/17 全 PASS（2026-12-19 07:34）

- **产物**：`out/umdtest/roundH33/`（失败轮归档、`out/` 保留）与 `out/umdtest/roundH34/`（最终）；最终 UMD `out/umdtest/roundH34/q2qa660umd.dll` 16570320B md5 `5010e0767677ecf0371a3b19391466ac`（NAT/EC 编译 + `link_h34.py` + osslsigncode `Succeeded`）；probe 沿用 H33 `out/umdtest/roundH33/bin/d3d11probe.exe` 180736B md5 `6d597f768730fb2a8ea869a6c7238c31`；d3dtest `474b4fcdfbc6ad39a8fbfc322c68f63c`；KMD `c4b4a5a5c0fda52db99df6a20ef0fc7a`、H15 备份 `526f39639b0839071bd7657d04d335d5`、odinpep `5863d4799daf368c9e98abfd59c96d71` 未动；`.bak_H33` 备份保留。
- **UMD 实现（H33/H34）**：
  1. `State.h` `ShaderResourceView` 增加 `bool is_buffer; UINT offset; UINT size;`。
  2. `Shader.cpp::CreateShaderResourceView1`：初始化新字段；`ResourceDimension==BUFFER` 且（`Format==UNKNOWN || Format==R32_TYPELESS || resource->StructureByteStride!=0`）时，`stride = StructureByteStride ?: 4`，`offset=FirstElement*stride`、`size=NumElements*stride`（clamp 到 total），置 `is_buffer=true` 并直接返回（不创建 sampler view）；日志 `CreateShaderResourceView1: buffer SRV fmt=... stride=... first=... n=... -> off=... size=...`。
  3. `Shader.cpp::SetShaderResources`：除原有 sampler_views 绑定外，将 `is_buffer` 视图装入 `pipe_shader_buffer`，调用 `pipe->set_shader_buffers(pipe, shader_type, 16+Offset, count, sbuf, 0)`（UAV 用 SSBO 0..15，SRV buffer 用 16..31），`buffer_offset=srv->offset`、`buffer_size=srv->size ?: width0`；命中 bufferSRV 时日志 `SetShaderResources: stage=... off=... n=... bufferSRV=...`。调用后 freedreno 仅更新对应 range，UAV 绑定不会覆盖 16..19。
  4. `Shader.cpp::GetPipeShaderResourceView`：**H33 崩溃修复**——原函数未判空 `pShaderResourceView->handle`，buffer SRV `handle==NULL` 时解引用 `currentSurface->texture`（偏移 0x50）触发 `c0000005`；改为 `if (!currentSurface || !res || !res->resource) return currentSurface;`。
  5. `ShaderTGSI.c`：`#define TOPAZ_SRV_BUFFER_BASE 16`；`DCL_RESOURCE_RAW/STRUCTURED` 验证 `t#`（RESOURCE operand、imm32、idx<16），`bslot=16+idx`，`uav_stride[bslot]=structured ? (stride?:4) : 0`，`ureg_DECL_buffer(bslot)`，日志 `dcl SRV buffer t%u -> b%u %s stride=%u`；`translate_get_resource` 新增 `D3D10_SB_OPERAND_TYPE_RESOURCE` 分支映射 `b16+t#`。
- **probe T17**：`d3dtest/d3d11probe.cpp` 增加 `make_srv_buf`/`make_srv`（structured 用 `D3D11_SRV_DIMENSION_BUFFER`，raw 用 `D3D11_SRV_DIMENSION_BUFFEREX`+RAW flag）与 `HLSL_CS_SRV`（`StructuredBuffer<uint> t0`、`StructuredBuffer<Pair> t1`、`ByteAddressBuffer t2`、`StructuredBuffer<uint4> t3`、`RWStructuredBuffer<uint> u0`）；T17 使用 view offset：srcU first=4 n=16、srcP first=2 n=16、srcR raw first=8 n=40 dwords、srcV first=3 n=16，输出 256 uints 全量校验（mismatches=0）。
- **H33 真机失败轮（归档）**：07:28:52 fastboot boot AUD88 → 07:30:33 recovery dt=101s；部署/MD5 全部一致，t_tri rc=0，T1–T16 PASS，T17 编译/创建全部成功；绑定阶段崩溃 `EXCEPTION c0000005 at q2qa660umd.dll+0xeb30 access 0 addr 50` → probe rc=-1073741819。通过 PE `.pdata` 定位函数 0xeab4–0xed60 并用 capstone 反汇编到 `ldr x9,[x2,#0x50]`（x2=srv->handle==NULL）确认根因即 GetPipeShaderResourceView 空句柄解引用；dwm 1712/explorer 5468 存活，无 crashdump。WER 归档条目在 H34 启动后落地（TargetAppId q2qa660umd.dll c0000005，为 H33 崩溃）。
- **H34 真机通过轮**：07:32:39 `fastboot boot out/umdtest/roundAUD99/uefi-odin-woa-AUD88.img`（set_active a）→ 07:34:13 recovery dt=94s（脚本因 <100s 判 EARLY_RECOVERY 误报，实际完整跑完，status 记录 ready 07:30:35 → done 07:30:40 Windows 时钟）。`status.txt`：`t_tri rc=0`、`probe_d3d11 rc=0`；`probe_d3d11.txt`：**T1–T17 全 PASS，`pass=17 fail=0`，`RESULT: PASS`**，T17 mismatches=0；日志 `umd-3520.log` 确认 `dcl SRV buffer t0 -> b16 structured stride=4`、`t1->b17 stride=8`、`t2->b18 raw stride=0`、`t3->b19 stride=16`、`CreateShaderResourceView1: buffer SRV` 4 条（off/size 16/64、16/128、32/160、48/256）、`SetShaderResources: stage=5 off=0 n=4 bufferSRV=4`、`Dispatch: grid=1x1x1 block=16x1x1`；`t_tri` D3D10 回归 PASS（pixel=ff4080ff）；dwm 1688 / explorer 5276 存活；crashdumps 空；WER diff 仅新增 H33 崩溃归档与无关 OS 条目，无 H34 d3d11probe 崩溃；`umd_md5.txt` UMD `5010…` / probe `6d597f…` / d3dtest `474b4f…` 一致。仅用 fastboot boot AUD88 + set_active a，未 flash；未删 H28/H29；ESP 部署后仅剩少量空间（H33 旧目录已删，已及时归档）。
- **结论**：H33/H34 完成，阶段 C 进度 40%（加权 8%），总进度 33%。限制更新：SRV RAW/STRUCTURED buffer 读已支持（t0..t15→SSBO 16..31，D3D11 buffer SRV 路径仅 Format UNKNOWN/R32_TYPELESS 或 StructuredByteStride!=0；非 structured typed buffer SRV 仍走旧 sampler view 路径）；UAV 仍占 SSBO 0..15，SRV 占 16..31；`DispatchIndirect`/`CopyStructureCount`/UAV 初始计数仍 stub；`OMSetRenderTargets11` UAV 仍忽略；typed UAV 仅 R32_UINT/SINT/FLOAT buffer；UADDC/USUBB/SWAPC、FL11_1、Tessellation(Hull/Domain)、Deferred/Video 未实现；DX12 未实现（vkd3d-proton 已 clone，待构建；Turnip WDDM 缺失源待恢复）；原神本体未安装（B2 暂停）；GPU 0%（已定位 msm escape 绕过 WDDM node，建议 wddm35 marker + UMD pfnRenderCb 门控，未改）与初渲染断层（首因 CPU 拷贝写 live FB + 软件 tick 提前报 flip 完成，待日志 A/B 与低风险修复）未修。
- **下一步**：先跑 roundV2（Vulkan/Turnip stage3/8/6 复测，输出改 NTFS `C:\\woa-diag\\v2out`，避开 ESP 空间不足）；继续 DX11 缺口与 vkd3d-proton/Turnip DX12 构建；按调研最小方案做 GPU 0%/断层 A/B 与修复。


## §252 roundV2 Turnip stage3/8 通过 + 退出挂死修复；vkd3d-proton ARM64 静态构建 + D3D12 探针；roundV3 待测（2026-12-19 07:42）

- **roundV2（07:35:01 boot AUD88 → 07:41:20 recovery dt=379s，watchdog 生效）**：V2 cmd 执行 stage3（rc=0）后调用 `q2qvkprobe.exe 8`；`C:\woa-diag\vkprobe_s8.txt` 打印 `STAGE 8 END (device + cmd buffer recorded, no GPU submit)`，但 `v2out\status.txt` 无 `stage8_rc`、`vkprobe_s8.txt` 未拷贝，cmd 一直等到 watchdog 360s 重启。手动拉取 `vkprobe_s8.txt`（1787B）、`vk_alive.txt`、`vkdbg.log`（13526B）、KMD journal `C:\Windows\System32\LogFiles\Q2qGpu\entry.jsonl`（4120 行）：
  - stage3：`vkCreateInstance=0`、`count=1`、`Turnip Adreno (TM) 660` apiVersion `0x00403124`、driverVersion `0x06002063`、vendorID `0x5143`、deviceID `0x06060001`、props-buffer intact；Khronos loader 从注册表 Drivers 找到 `C:\Windows\System32\q2qa660vk_arm64.json` → `.\q2qa660vk_arm64.dll`。
  - stage8：queue family 0 flags=0x7 count=1；`vkCreateDevice result=0`；buffer mem req size=0x4000 bits=0x3、host-visible coherent type 0；`vkAllocateMemory` / `vkBindBufferMemory` / `vkCreateCommandPool` / `vkAllocateCommandBuffers` / `vkMapMemory` / poison 16KB 0x11111111 / `vkBeginCommandBuffer` / `vkCmdFillBuffer 0xCAFEBABE over 16384 B` / `vkEndCommandBuffer` 全部 result=0。
  - journal：uptime ~0x73de（29662ms）出现 q2qvkprobe 的 `wddm20_create_device_process` 与 `wddm_count_create_context` 等，之后 DWM/各进程与 `wddm_logger_uptime_ms` 持续到 ~0x4fde8（327s）→ **内核与系统未冻结**，只是 probe 进程 return 后未终止（上下文未 destroy，cmd 等待子进程退出）。
  - 修复：基于 `/private/tmp/gpu_h13/vk/vkprobe.c`（roundV1 源）生成 `out/umdtest/roundV2/vkprobe_s6fix.c`，新增 `GetCurrentProcess/TerminateProcess` 声明与 `die(rc)`，将 main 内 25 处 `return` 改为 `{ die(x); }`；重建 ARM64 无 CRT probe `out/umdtest/roundV2/q2qvkprobe.exe`（19456B，md5 `b114b02d84f55c088e2bc24d8c68c728`，仅导入 KERNEL32）；旧 probe 保留为 `q2qvkprobe_bf717_orig.exe`。V2 输出归档 `out/umdtest/roundV2/out/`。
- **vkd3d-proton ARM64（/private/tmp/vkd3d-proton v3.2.0, HEAD f5210c14）**：交叉文件 `/private/tmp/cross-arm64-vkd3d.ini`（clang-cl/lld-link aarch64-pc-windows-msvc，`widl` 用 `x86_64-w64-mingw32-widl` 回退、`windres` 用新 wrapper `/private/tmp/llvm-windres-arm64` 调 `llvm-windres --target=aarch64-w64-mingw32` 修 rc obj machine x64 冲突；`ar=llvm-ar`；`vkd3d_common.h` 排除 ARM64 `__rdtsc`；`/MT` 静态 CRT 去掉 VCRUNTIME140/MSVCP140 依赖；`meson` 需显式由 python3.13 调用并替换 build.ninja 中路径）。产物：`out/umdtest/roundV3/d3d12.dll` 153088B md5 `55be5e415f059dfaba0ed859f69b61c9`（导出 D3D12CreateDevice 等 8 个）、`d3d12core.dll` 4126720B md5 `eca1d29d0a5df617f8eed5791bc73afa`；仅导入系统 DLL（KERNEL32/DXGI/ADVAPI32/GDI32/VERSION/api-ms-win-core-path）；d3d12core 运行时动态载 `vulkan-1.dll`，d3d12.dll 动态载 `d3d12core.dll`。
- **D3D12 探针**：新建 `d3dtest/d3d12probe.cpp`（crash handler + CreateDXGIFactory1/EnumAdapters1 打印 desc/flags/luid → D3D12CreateDevice(nullptr/chosen/adapter0, FL11_0) → CreateCommandQueue/Allocator/List → UPLOAD/DEFAULT/READBACK committed 4096B → Map 填 1024 u32 pattern → CopyBufferRegion + barrier → Close → ExecuteCommandLists → CreateFence/Signal/SetEventOnCompletion/WaitForSingleObject(15s) → Map readback 校验 mismatches；结束时 `TerminateProcess` 防 Turnip 退出挂死）。编译 ARM64 `out/umdtest/roundV3/bin/d3d12probe.exe` 120832B md5 `1010173698b1ce851c9026865a52f7c9`，导入 d3d12.dll/dxgi.dll/KERNEL32。
- **roundV3 准备**：`000-v3.cmd`（纯 CRLF，47 行，2519B，md5 `62af1c78093f28c8f0e53f7121d76229`）：等 dwm/explorer → 注册 Vulkan Drivers → 列 d12 文件与系统 DLL → 跑 `q2qvkprobe.exe 6`（stage6，10s fence timeout，TerminateProcess）→ 设 `VKD3D_DEBUG=info`/`VKD3D_LOG_FILE=C:\woa-diag\d12\vkd3d.log`/`VKD3D_VULKAN_DEVICE=0`/`PATH` 跑 `C:\woa-diag\d12\d3d12probe.exe` → 拷贝结果到 NTFS `C:\woa-diag\d12out` → shutdown；watchdog 360s。`deploy_v3.sh`（先校验 UMD `5010…`/KMD `c4b4…`/H15 `526f…`，推送 d3d12.dll/d3d12core.dll/d3d12probe.exe 到 NTFS `woa-diag\d12`、新 vkprobe 到 `woa-diag`、cmd 到 ESP OdinQueue，修 SYSTEM hive，fastboot boot AUD88 + set_active a）与 `pull_v3.sh` 就绪，待执行。
- **备份**：`out/umdtest/backup_turnip_src_20261219.tgz`（413K，md5 `85979c806846e6932b8a6a3c486a7678`，含 `/private/tmp/mesa/src/freedreno/vulkan` 与 `drm`；其中 `tu_knl_wddm.cc`/`fd_wddm_sync.c` 仍缺失，后续从 build-vk obj/PDB 恢复）。
- **进度**：阶段 F 15%（加权 15%×15%=2.25%），总进度 **35%**（A20+B5+C8+F2.25）。注意：`pull_v2.sh` 因 `df /mnt/esp` 未挂载 esp 报错，已手动 mount 并拉取（V3 pull 脚本已含 mkdir/mount esp 或可后续修）。GPU 0%/断层代码未改。


## §253 roundV3：Turnip stage6 GPU 提交全 PASS + D3D12 设备/资源创建成功；roundV4 修复 probe 初始 Close（2026-12-19 07:45）

- **roundV3（07:42:56 boot AUD88 → 07:44:30 recovery dt=94s，部署/MD5 全一致，ESP 24KB free）**：
  - **Turnip stage6（`vkprobe_s6.txt`, 修正 probe b114b02d…）**：`vkCreateInstance=0`、`count=1`、`Turnip Adreno (TM) 660` apiVersion `0x00403124`；family 0 flags=0x7 count=1；`vkCreateDevice=0`；`vkCreateBuffer=0`（req size 0x4000 bits 0x3，host-visible coherent memory type 0）；`vkAllocateMemory=0`、`vkBindBufferMemory=0`、`vkCreateCommandPool=0`、`vkAllocateCommandBuffers=0`、`vkMapMemory=0`，poison 16KB 0x11111111；`vkBeginCommandBuffer=0`、`vkCmdFillBuffer 0xCAFEBABE over 16384 B`、`vkEndCommandBuffer=0`、`vkCreateFence=0`；`vkQueueSubmit result=0`、`vkWaitForFences result=0 elapsed_ms=0`；`vkMapMemory(readback)=0`、`first=0xcafebabe last=0xcafebabe mismatches=0/4096`；**STAGE 6: GPU WORK CONFIRMED (vkCmdFillBuffer reached memory)**；TerminateProcess 修复生效 `stage6_rc=0`。
  - **D3D12 探针（`probe.txt`, md5 10101736…）**：`CreateDXGIFactory1=0`；EnumAdapters1[0] `Surface Duo 2 Adreno(TM) 660 GPU` vendor 0x4d4f4351("QCOM" little-endian) device 0x36334131 flags 0 shared 1GiB luid 0:0x1587c；[1] Microsoft Basic Render Driver vendor 0x1414 device 0x8c flags 0x2；[2] NOT_FOUND；`D3D12CreateDevice(NULL, FL11_0) hr=0`；`CheckFeatureSupport(OPTIONS) hr=0 bindingTier=3 resourceHeapTier=2`；GetNodeCount=1；`CreateCommandQueue/Allocator/List` hr=0；`CreateCommittedResource(upload/default/readback)` hr=0；`upload->Map hr=0 ptr=0x1F9B9800000`；`list->Reset hr=80004005 (E_FAIL)` → T1 FAIL rc=1（其它后置未执行）。vkd3d-proton 源码（`libs/vkd3d/command.c:7269`）确认 CreateCommandList 后 `is_recording=true`，必须先 Close 才能 Reset；`vkd3d.log`：vkd3d-proton 3.2.0 build f5210c14b390d2d，UMA-like/HVV allowed、EXT_mutable_descriptor_type/EXT_descriptor_buffer 均支持，初始化正常无 ERR。
  - **修复**：`d3dtest/d3d12probe.cpp` 在 CreateCommandList 后增加 `hr = list->Close(); printf("initial list->Close hr...")`，重编 ARM64 `out/umdtest/roundV3/bin/d3d12probe.exe` md5 `703c05d7ca5fbfd1c92c71da84458ae5`（同步到 `roundV4/bin/`）。
- **roundV4 准备与部署**：`out/umdtest/roundV4/000-v4.cmd`（38 行 1843B，纯 CRLF，md5 `096659add17033f8c8bbdd1e961b0a47`）：只跑 `C:\woa-diag\d12\d3d12probe.exe`，`VKD3D_DEBUG=warn`、`VKD3D_LOG_FILE=C:\woa-diag\d12\vkd3d.log`、`VKD3D_VULKAN_DEVICE=0`、`VKD3D_SHADER_CACHE_PATH=C:\woa-diag\d12\cache`，输出到 NTFS `C:\woa-diag\d12out`，watchdog 300s。`deploy_v4.sh`/`pull_v4.sh`（pull 脚本已修 mount esp）；07:45 部署并 fastboot boot AUD88（仅 boot + set_active a）。
- **进度**：阶段 F 进度 35%（加权 15%×35%=5.25%），总进度 **38%**。GPU 0%/断层仍未改代码。


## §254 roundV4 D3D12 无头全链路真机 PASS + 断层根因锁定（scan VIG1=0 全程 CPU copy）（2026-12-19 07:47）

- **roundV4（07:45:02 boot AUD88 → 07:46:36 recovery dt=94s，EARLY_RECOVERY 误报阈值，实际完整）**：部署 MD5 全部一致（d3d12.dll `55be5e41…`、d3d12core.dll `eca1d29d…`、d3d12probe.exe `703c05d7…`、cmd `096659ad…`），ESP 28KB free，H15/KMD/UMD 未变。`status.txt`：ready 07:44:31(Windows 时钟) → probe_rc=0 → dwm 1708 / explorer 4912 存活 → done 07:44:33。
- **`probe.txt`（D3D12 T1）**：`CreateDXGIFactory1 hr=0`；适配器0 `Surface Duo 2 Adreno(TM) 660 GPU`（vendor 0x4d4f4351, device 0x36334131, shared 1GiB, luid 0:0x15822）；适配器1 Microsoft Basic Render Driver；`D3D12CreateDevice(NULL, FL11_0) hr=0`；`CheckFeatureSupport(OPTIONS) hr=0 bindingTier=3 resourceHeapTier=2`；GetNodeCount=1；CreateCommandQueue/Allocator/List hr=0；`initial list->Close hr=0`；CreateCommittedResource(upload/default/readback) hr=0；upload->Map hr=0；`list->Reset hr=0`；`CopyBufferRegion(upload->default) ok`；`ResourceBarrier(default COPY_DEST->COPY_SOURCE) ok`；`CopyBufferRegion(default->readback) ok`；`list->Close hr=0`；ExecuteCommandLists ok；CreateFence hr=0；queue->Signal hr=0；SetEventOnCompletion hr=0；**`WaitForSingleObject res=0 elapsed_ms=0 completed=1`**；readback->Map hr=0；sample[0..3]=a5a50000/3b9279b0/99cbf360/7f036d10；**`mismatches=0/1024`**；`-- T1 -> PASS`；`RESULT: PASS pass=1 fail=0`；probe_rc=0。证明 vkd3d-proton(ARM64 静态 CRT) + Turnip ICD + WDDM KMD 上 D3D12 设备/命令队列/缓冲拷贝/围栏/读回全链路真机成立。
- **`vkd3d.log`（VKD3D_DEBUG=warn）**：vkd3d-proton 3.2.0 build f5210c14b390d2d+；`fixme:d3d12_find_physical_device: Could not find Vulkan physical device for DXGI adapter.` → `warn: Using first available physical device...`；可选扩展 VK_KHR_surface_maintenance1 / swapchain_maintenance1 不支持（headless 不影响）；UMA-like topology、HVV allowed（DEVICE_LOCAL|HOST_COHERENT for UPLOAD）；EXT_mutable_descriptor_type、EXT_descriptor_buffer 支持；TotalLaneCount=4096 提示可能不准；shader cache 指向 `C:\woa-diag\d12\cache\vkd3d-proton.d3d12probe.exe.cache`。
- **界面断层根因取证（KMD journal `entry.jsonl`/`entry-prev.jsonl`，V2/V3/V4 均一致）**：
  - `wddm69_scan_vig0_addr_stride 0xea600000000010e0`（addr=0xea600000=framebuffer pa, stride=0x10e0=4320），**`wddm69_scan_vig1_addr_stride 0x0`**（VIG1 addr/stride 都 0），`wddm69_scan_vig_formats 0x237ff00000000`（VIG0 格式 0x237ff bpp=32 合法，VIG1 格式 0）→ `wddm69_scan_preconditions_failed` STATUS_NOT_SUPPORTED(-1073741637)，`q2q_scan_setup` 返回后 `Q2qScanReady=0`。
  - 结果 `wddm69_scan_direct_flips_fallbacks` 恒 0x0（从无直扫、无 fallback）；`wddm16_display_flips_copies` 高/低 flips≈copies（V4 三个 100s 快照 249/248、438/438、1320/1320；V2 约 300s 累计 6557/6557），每 100s 周期 `wddm16_display_copy_microseconds_total` 大幅增长（V2 到 0x18f539e≈26.2s 累计拷贝耗时）；`wddm16_scanout_copy` 日志 6 条（事件限流）均为 1080x2400/pitch 0x10e0 全帧 CPU 拷贝；`wddm124_flip_sample_lit_black` 因直扫 never active 恒 0x0。→ 全程走 `q2q_disp_scanout` 的 CPU copy 到 live `Q2qDispFb` + `q2q_disp_present_rects`，无 vblank 同步，是用户所见初始渲染断层/撕裂的直接原因。
  - KMD probe CSV：`C:\q2q-session\dsi-probe.csv`/`sspp-probe.csv`/`cover-probe.csv` 因 `C:\q2q-session` 目录不存在写入失败（journal `wddm56_dsi_probe_file_written`/`wddm65_cover_probe_file_written` ntstatus -1073741766 = STATUS_OBJECT_NAME_NOT_FOUND）；下次部署将先在 NTFS 创建该目录再 boot，获取 VIG0–3/LM0–3/CTL0 实际寄存器值确认 VIG1 为何为 0（是否单 pipe 或改用其他 VIG 作为第二 pipe）。
- **下一轮计划（roundV5）**：创建 `C:\q2q-session` 拉取显示 probe CSV；写 `C:\ProgramData\topaz\umd.env` 开 `TOPAZ_TIMING=1`（加 `umd.log.enable`）采 DWM TIMING；D3D12 探针加 T2（D3DCompile cs_5_0 + RootSignature + Compute PSO + DescriptorHeap/UAV + Dispatch + readback 校验，验证 DXBC→SPIR-V 与 descriptor_buffer 路径）；后续据 CSV 修直扫前置（VIG1 条件/CTL_FLUSH），并实施 GPU 0% wddm35 marker（UMD pfnRenderCb 门控）。
- **进度**：阶段 F 50%（加权 15%×50%=7.5%），总进度 **41%**（A20+B5+C8+F7.5）。DX12 尚未完成（仅 T1 基础链路通过；swapchain/Present、更多特性、ARM64X/x64 封装、Turnip 缺失源恢复、原神本体/实际游戏运行均未完成）。


## §255 roundV5：D3D12 T2 Compute 真机 PASS + dsi-probe 证实仅 VIG0 单管活跃（CPU 全帧拷贝根因）+ DWM 日志开销（2026-12-19 07:56）

- **D3D12 T2 实现（`d3dtest/d3d12probe.cpp`，备份 `.bak_V4` md5 `1291c0c77be3b37b66cdcbf3cd4da23c`）**：新增 `test_compute()`（在 T1 readback 校验后调用）：
  - HLSL `RWStructuredBuffer<uint> dst : register(u0); [numthreads(16,1,1)] void main(uint3 dtid:SV_DispatchThreadID){ dst[dtid.x]=(dtid.x*2654435761u)^0x12345678u; }`，`D3DCompile(..., "cs_5_0", OPTIMIZATION_LEVEL3)`；
  - Root Signature V1_0 1 个 DESCRIPTOR_TABLE（UAV range BaseShaderRegister=0 NumDescriptors=1，winsdk 字段 `DescriptorTable.NumDescriptorRanges/pDescriptorRanges`）；
  - DescriptorHeap(CBV_SRV_UAV,1,SHADER_VISIBLE)；UAV DEFAULT 4096B ALLOW_UNORDERED_ACCESS / Initial UNORDERED_ACCESS；READBACK COPY_DEST；UAV desc Format UNKNOWN Buffer NumElements=1024 StructureByteStride=4；
  - `CreateComputePipelineState` → `Reset(alloc,pso)` → SetComputeRootSignature / SetDescriptorHeaps / SetComputeRootDescriptorTable → `Dispatch(64,1,1)` → Barrier(UAV→COPY_SOURCE) → `CopyBufferRegion(uav→rb,4096)` → Close → Execute → Signal fence=2 → `SetEventOnCompletion(2,ev)` → Wait 15s → Map rb 校验 1024 u32；`TerminateProcess` 规避 Turnip 退出挂死。
  - 构建命令（clang-cl `--target=aarch64-pc-windows-msvc` + winsdk-arm64；lld-link ARM64 console；链接 `d3d12.lib d3dcompiler.lib dxgi.lib user32.lib uuid.lib`）：产出 `out/umdtest/roundV5/bin/d3d12probe.exe` 124416B md5 **`9a8d70bf1fce5b8deaaa3e3bb80968ac`**（imports KERNEL32/D3D12/D3DCOMPILER_47/DXGI；设备 `C:\\Windows\\System32\\D3DCompiler_47.dll` 存在）。
- **roundV5 部署与脚本**：`000-v5.cmd` 2604B md5 `91176a105372b6953759bc7fe20b4fc9`（50 行纯 CRLF，watchdog 300s，等 dwm+explorer→等 12s→copy `umd-*.log`/`C:\\q2q-session\\*.csv`→reg Vulkan Drivers→运行 probe→tasklist→done→`shutdown /r /f /t 5`）；`deploy_v5.sh`（验证 UMD KMD H15 probe cmd umd.env MD5；清 OdinQueue；建 `q2q-session`、`woa-diag/topaz_prev`、`ProgramData/topaz`；旧 UMD 日志移至 topaz_prev；写 `umd.env=TOPAZ_TIMING=1`；SYSTEM hive 修复+AUD88 环境；fastboot boot AUD88；轮询 recovery）；`pull_v5.sh`。部署日志 `deploy_v5.log` DEPLOY_RC=0，RECOVERY dt=100s；ESP free 24–28KB。
- **真机结果（07:50:07 boot AUD88 → 07:51:47 recovery dt=100s，部署 MD5 全一致）**：
  - `probe.txt`：EnumAdapters1[0]=Surface Duo 2 Adreno(TM) 660 GPU（vendor 4d4f4351 device 36334131 shared 1GiB luid 0:0x15067）、[1]=Microsoft Basic Render Driver；T1 全 PASS（elapsed_ms=0 completed=1 mismatches=0/1024）；**T2 全 PASS**（`D3DCompile hr=0 size=660`、SerializeRootSignature/CreateRootSignature/DescriptorHeap/ComputePSO/UAV/readback/views/Reset/Dispatch(64,1,1)/Barrier/CopyBufferRegion/Close/Execute/Signal/SetEventOnCompletion 全 0、`WaitForSingleObject res=0 elapsed_ms=0 completed=2`、samples `12345678/8c032fc9/2e5aa51a/c8923b6b`、mismatches=0/1024）；`-- T2 -> PASS`、`-- T1 -> PASS`、`RESULT: PASS pass=2 fail=0`、probe_rc=0；dwm 1604 / explorer 5052 存活；status done 7:46:47。
  - `vkd3d.log` 同前（`Could not find Vulkan physical device for DXGI adapter`→Using first available；缺 KHR_swapchain_maintenance1；EXT_descriptor_buffer 支持；TotalLaneCount 4096 fixme；cache `C:\\woa-diag\\d12\\cache\\vkd3d-proton.d3d12probe.exe.cache`）。本轮证明 vkd3d-proton DXBC→SPIR-V + descriptor_buffer/UAV + 根签名/PSO + Turnip compute 执行与围栏读回真机闭环。
- **dsi-probe.csv 首次成功生成（`C:\\q2q-session`）**：`dsi-probe.csv` 37994B、`cover-probe.csv` 16369B、`dsi-cmd.csv` 2724B；无 `sspp-probe.csv`（`q2q_wddm_sspp_probe3.inc` 未调用/被门控）。2 passes 一致：
  - `ctl0+0x000 = 0x01000005`（LAYER0 活跃）、`ctl0+0x004 = 0`（LAYER1 未启用）；其它非零 +0xd8=0xe0400000、+0xdc=0x1f971fc7、+0xe0=1、+0xe8=1、+0xf4=2、+0xfc=0x00010000、+0x118=0xffd71fc7、+0x134=2；
  - `mdp_top` +0x2ac=0x404、+0x2b4=0x404、+0x2bc=0x04440004、+0x3a8=0x00404000、+0x488=0x11，多处 0xdeadbeef；
  - `mdss_top` +0x054=0x40000002、+0x058=0x40000000、+0x068=0x00038044、+0x084=0x0000010e、+0x090..0x0cc 第二遍变 1。
  - **结论**：当前 AUD88 固件只启用 VIG0 单管扫描全屏 1080x2400（stride 0x10e0=4320）；VIG1 全 0 未启用。旧 KMD `q2q_mdp_scan_setup` 要求两管都有效 → 失败 → `Q2qScanReady=0` → 永远 CPU 全帧拷贝到 live FB（无 vblank 同步，断层/撕裂根因）。
- **journal（V5 `entry.jsonl` vs V4 `entry-prev.jsonl`）**：`wddm69_scan_preconditions_failed` nt=-1073741637；`wddm69_scan_direct_flips_fallbacks`=0；`wddm69_scan_vig0_addr_stride`=`0xea600000_000010e0`、vig1=0；`vig_formats`=`0x237ff_00000000`；`wddm16_display_flips_copies` 最后 `1816771166632` → Flips=423 Copies=424；`wddm16_display_copy_microseconds_total`=5481549us（5.48s，约 12.9ms/帧）；`wddm69_scan_fence_wait_us_total`=53463us；`wddm16_scanout_copy` 6 条（限流）pitch 0x10e0；`wddm124_flip_sample_lit_black`=0。**新发现 marker**：`wddm35_marker_render_slot_k` V5 出现 5 次（slot=0, Color 1..5），每次前置 `wddm_ddi_render` value=16（CommandLength=16）、`wddm20_create_device_process`/`wddm20_umd_private_query_process`（value 低字节解码 `d3d12pro`）、一次 `wddm_ddi_create_context`；V4 同位置 3 次（1..3）；V2（仅 q2qvkpro）无 marker。DWM/explorer 无 marker 事件；sender 尚未确认（Mesa/vkd3d/probe 二进制未见 ASCII `Q2MK`，可能是 ARM64 movz/movk 立即数或其他系统组件）。
- **UMD 日志分析（`out/umdtest/roundV5/out/topaz/umd-*.log`，10 个新日志）**：`umd-1604.log`（DWM，7776 行，60 presents，唯一带 TIMING）：`TIMING 60 presents: frame 31.7 ms, flush 0.08, gpu wait 0.00, present cb 0.07, NO_OVERWRITE flushes/frame 2.2 (0.00 ms/frame), draws/frame 7 in 1.34 ms`；另有 frame 29.8/56.8ms、draws 6–8 仅 0.23–0.34ms；FENCES 例 control 1233 last 1234 / 2363 last 2377 / 3942 last 3948；BO cache hits 数千。`umd-5052.log`(explorer 22 presents)、1612(7)、6296(19)、6312(2)、5668(612 行 OpenAdapter10_2×2+GetSupportedVersions+CreateDevice+caps/CMQL dump 截断，疑 probe/DXGI 探测进程)、其余 0 presents。**判断**：flush/present cb/gpu wait 均近 0，frame 30–57ms 主因是 CPU 全帧拷贝(7–13ms) + `umd.log.enable` 导致每调用无缓冲写 300–895KB 日志的巨量开销；下轮应移除 `umd.log.enable` 与 `TOPAZ_TIMING`（保留按需开关）。
- **下轮计划（roundV6）**：① KMD `q2q_mdp_scan_mdp.inc` 支持单管活跃：记录每管 active mask（k=0 必须有效；k=1 若 addr==stride==format==0 则视为 inactive 不失败），`q2q_mdp_scan_point/restore` 只写 active 管，CTL_FLUSH 用 active mask；重编+签名 KMD 并备份旧 c4b4 到 NTFS `C:\\woa-diag\\kmd_prev\\`；部署后 journal 验证 `wddm69_scan_direct_flip_*` / `direct_flips_fallbacks`、flips>copies、copies 停止增长。② 移除 `umd.log.enable` 与 `umd.env` 日志/TIMING（或清空），恢复 DWM 正常性能。③ UMD 补 `pfnRenderCb` marker（保存 context 的 command buffer 字段，提交后调 `gdikmt_d3dddi_render` 发 Q2Q marker）以合成 GPU 占用。④ 回归 D3D12 T1/T2 + D3D11 H34 probe。
- **进度**：阶段 F 60%（加权 15%×60%=9.0%），总进度 **42%**（A20+B5+C8+F9）。DX12 尚未完成（仅 T1/T2 无头通过；swapchain/Present、更多特性、ARM64X/x64 封装、Turnip 缺失源恢复、原神本体/实际游戏运行均未完成）。额外问题：GPU 0% 35%、渲染断层 45%。

## §256 roundV6 失败（pepbypass 丢失）+ roundV6b 单管直扫生效 + D3D12 T1/T2 回归 PASS + V7 UMD marker 实现（2026-12-19 08:06）

- **roundV6（KMD e2d1）失败复盘**：在现行源码重编的 V6 KMD（含单管直扫改动）启动时 `start_device → exercise_pep_and_mmio` 的 `query_pep_interface_v2 0 48` 之后 `pep_provider_original_anchors -1073741701 (0xC000007B)`，随后 `pnp_owned_gmu_hfi_query_complete -1073741701`、`pnp_context_removed 0`、`dxgk_ddi_unload 0`。原因：此前 V2–V5 使用的旧 KMD `c4b4…` 是 Dec13 构建的 **二进制 pepbypass 补丁版**（file off `0x5798` 处 `ldrh/cmp` 改为跳转，跳过对原厂 PEP 模块锚点的校验），而现行源码未含该补丁；设备上 QCOM PEP 被 odinpep 替换后回调地址不在 `0xffff0000000205e0` 以上，校验失败返回 `STATUS_INVALID_IMAGE_FORMAT`。后果：无 Adreno adapter，V6 `probe.txt` 只剩 `Microsoft Basic Render Driver`（vendor1414 dev008c luid 0:0x15923/0x1595e），`D3D12CreateDevice hr=80004005`，`-- T1 -> FAIL / RESULT: FAIL pass=0 fail=1`，probe_rc=1；dwm 1724/explorer 4840 在 WARP 上存活，gpuperf 见 WARP luid 60%。旧好版备份未损坏：NTFS `C:\\woa-diag\\kmd_prev\\Q2qA660Pnp.sys.c4b4.bak`=c4b4、host `out/Q2qA660Pnp.pepbypass.signed.sys`=c4b4、`/private/tmp/Q2qA660Pnp.4d23.bak.sys`。
- **V6b KMD 修复**：备份 `kmd/q2qa660/q2q_gmu_cold_pnp.inc.bak_V6b`；在 `exercise_pep_and_mmio` 中用 `(void)validate_pep_provider;` 替换 `validate_pep_provider + trace(pep_provider_original_anchors) + if(!NT_SUCCESS)` 块（等价 pepbypass）。重编：`q2q_*.obj` 全 rc=0；`out/Q2qA660Pnp.v6b.unsigned.sys` 512512B md5 `46972c4f195983cce8ce0e6b29e27eb9`（validate 函数及其指纹字节被编译器消除）；`osslsigncode` 签名 `out/Q2qA660Pnp.v6b.signed.sys` 516048B md5 `85897c072bb8a44e64ef6ca7d76ba337`（Succeeded，SHA256 digest 一致）。roundV6b 脚本复制自 roundV6（`EXPECT_KMD=e2d1`、`OLD_BACKUP_MD5=c4b4` 仅新增校验不覆盖 c4b4 备份，当前坏版备份为 `kmd_prev/Q2qA660Pnp.sys.v6bad.bak`）；`000-v6.cmd` md5 `92aa419a9216e616e23e77cf2eaf265f`、`d3d12probe.exe` `9a8d70bf1fce5b8deaaa3e3bb80968ac`、`umd.env` 0B、`gpuperf.ps1` `e914dc0c…`、ESP free 28KB、H15 备份 `526f3963…` 完整；SYSTEM hive 按固定流程修复（6 服务 Start=4、EarlyAttempts/RebootAtSec=0、ConfigFlags=1、ANGLE env 保持）。
- **V6b 真机**：08:03:23 fastboot boot AUD88（`set_active a`）→ 08:05:07 recovery dt=104s。`status.txt`：ready 08:01:25→desktop_wait_10s→probe_begin→probe_rc=0→done，dwm 1736（128,404K）/explorer 4352（211,464K）存活。`probe.txt`：`EnumAdapters1[0] = Surface Duo 2 Adreno(TM) 660 GPU`（vendor 4d4f4351 device 36334131 luid 0:0x1584d，shared 1GiB），`D3D12CreateDevice(NULL,FL11_0)=0`，T1/T2 全链路 0 错误、T2 readback `12345678/8c032fc9/2e5aa51a/c8923b6b`、`mismatches=0/1024`、**`RESULT: PASS pass=2 fail=0`**、`-- T1 -> PASS / -- T2 -> PASS`。
- **单管直扫生效（断层根因修复验证）**：journal `entry.jsonl` 3459 行（`entry-prev.jsonl` 为 V6 失败 2722B）：`wddm69_scan_vig0_addr_stride=0xea600000_000010e0`、`vig1=0`、`vig_formats=0x237ff_00000000`、**`wddm69_scan_vig_active_mask=1`**、`wddm69_scan_ready_primary_bytes=10371072`、`wddm71_scan_pool_buffers=4`、`wddm71_scan_pool_buffer_pa_bytes`×4、`wddm16_display_start_result=0 (1|1<<32)`；之后 `wddm72_adopted_bo_pa` 3 条（bo 0x49/0x4a/0x4b → pa 0xfadc8000/0xfa148000/0xf94c8000）、`wddm69_scan_direct_flip_pa_pitch`×4（pitch 0x1100=4352）、`wddm72_witness_ok_new_pages_written`×3（old≠new）、三快照：`wddm16_display_flips_copies` flips/copies = 767/39 → 845/39 → 955/39；`wddm69_scan_direct_flips_fallbacks` direct/fallbacks = 728/0 → 806/0 → 916/0；`wddm16_display_copy_microseconds_total`=370122 三次不变（370ms 全部发生在直扫接管前）；`wddm124_flip_sample_lit_black` lit/black=722/6 → 800/6 → 910/6；`wddm72_adopt_skips_fails_witness_ok_flat_broken` skips0/fails0/witness_ok3/flat0/broken0；`wddm71_scan_pool_taken_missed_released` contigmade=3/miss=0/released=0；`reclaim_scan_reclaimed_refused_none=0`；`it_slow_enter_exit` 26 条；`wddm35_marker_render_slot_k`×5（仍仅来自 VKD3D/Turnip T2 提交，DWM d3d10umd 仍无 marker）。结论：VIG0 单管直扫 + adopt 3 个 DWM primary 工作正常，CPU 全帧拷贝已停、fallback=0、无黑屏（lit 910/916）→ 初始渲染断层/撕裂主因消除；待用户目视确认。
- **GPU 占用基线**：`gpuperf.txt` 输出 `sample 0..3 zero (n=18/19)`，无 WARP luid 干扰（因为 Adreno 正常驱动了 DWM），但 DWM/explorer 经 msm escape 绕过 WDDM node → 任务管理器仍 0%，确认 V7 目标。
- **V7 UMD marker 实现（已改码，构建中）**：备份 `.bak_H35`：`src/freedreno/drm/wddm/fd_wddm.c`、`.../include/xf86drm.h`、`src/gallium/auxiliary/gdikmt/gdikmt.h`、`src/gallium/frontends/d3d10umd/gdikmt_d3dddi.h`、`src/gallium/frontends/d3d10umd/topaz_wddm.cpp`。改动：① `gdikmt.h` `struct gdikmt_device` 末尾加 `void *topaz_marker_ctx;`；② `gdikmt_d3dddi.h` 声明 `gdikmt_d3dddi_render/destroycontext`；③ `xf86drm.h` 新 `fd_wddm_marker_fn` + `fd_wddm_set_marker(void *ctx, fn)`；④ `fd_wddm.c` `fds[]` 增 marker 成员，`fd_wddm_set_marker`，`esc()` 对 `nr == DRM_COMMAND_BASE + DRM_MSM_GEM_SUBMIT` 在调用真实 escape（`fn`）前调用 `marker(ctx, ++seq)`（与 Turnip 的 v1 marker 协议一致：DxgkDdiRender 先建 slot，随后的 GEM_SUBMIT escape 返回时 KMD `q2q_mk_submit_done()` 用 `Q2qMsmLastSubmit` seqno 配对，GPU retire 前 marker fence 保持 busy；因 marker 紧邻真实 GEM_SUBMIT，不会出现 1500ms 超时）；⑤ `topaz_wddm.cpp`：新增 `TopazWddmEnsureContext`（挪到 Present 开头、flush 之前：保存 `cc.pCommandBuffer/pAllocationList/pPatchLocationList` 及 3 个 Size，设 `c->base.render=gdikmt_d3dddi_render`、`destroy`，写 `device.base.topaz_marker_ctx`，调 `fd_wddm_set_marker(&pDevice->device.base, TopazWddmMarker)`）；`TopazWddmMarker` 检查 `TOPAZ_NOMARKER`，pCommandBuffer 不足 16B 时先 resize 4096，写 `cmd[0]=0x4b4d3251, cmd[1]=1, cmd[2]=GetCurrentThreadId(), cmd[3]=seq` 后 `c->render(&opts{CommandOffset=0,CommandLength=16})`。构建注意：`build-d3d10-19/ec` 的 build.ninja 在 03:02 重新生成时记了 `/usr/bin/bison`（macOS bison 2.3 不支持 `%code` 导致 ir3_parser 生成失败）；已用 `PATH=mesa-build/bin:mesa-build/venv/bin:/opt/homebrew/opt/bison/bin:... meson --internal regenerate /private/tmp/mesa .` 重生成两目录 build.ninja（`/usr/bin/bison` 计数 0 → homebrew bison 3.8.2×8），NAT/EC ninja 构建进行中。
## §257 roundV7：H35 UMD D3D10/11 marker 真机生效（Markers=27927/Done=27926）+ D3D11/D3D12 回归 PASS + V8 T3/稳健 gpuperf 部署（2026-12-19 08:13）

- **V7 部署**：`out/umdtest/roundV7/`：`q2qa660umd.dll` = H35 `d0cf6701b00819f3320c94bf9c0d7e49`（16582096B，NAT+EC `libd3d10umd.a`/`libfreedreno_drm.a`/`d3d10_gdi.c.obj` 重编，`link_h35.py` 链接 + osslsigncode Succeeded；改动 `fd_wddm.c`/`xf86drm.h`/`gdikmt.h`/`gdikmt_d3dddi.h`/`topaz_wddm.cpp`，备份 `.bak_H35`），KMD V6b `85897c072bb8a44e64ef6ca7d76ba337`，`000-v7.cmd` `5b590f9a01727f01ba9101fec9dbdb62`（58 行纯 CRLF），`d3d12probe.exe` `9a8d70…`，`gpuperf.ps1` `e914dc…`，`umd.env` 0B，ESP free 24KB；旧 H34 UMD 备份 `kmd_prev/q2qa660umd.h34.bak`=5010…；SYSTEM hive 固定流程修复通过。
- **V7 首启早退与重试**：08:07:39 fastboot boot AUD88 → 08:08:28 recovery dt=49s（无新 WER/minidump，`000-v7.cmd` 仍未消费，SYSTEM mtime 未变）。不重写文件直接 `retry_boot_v7.sh`：08:09:34 → 08:11:18 recovery dt=104s，完整启动。
- **V7 结果**：`status.txt` ready→gpuperf_begin→d3d10_loop1 8×d3dtest rc=0→d3d11probe rc=0→loop2 8×d3dtest rc=0→gpuperf_wait_done→probe_begin→probe_rc=0→done；dwm 1676(128,752K)/explorer 5336(224,520K) 存活。`probe_d3d11.txt` **pass=17 fail=0 RESULT: PASS**（T17 mismatches=0）；`probe.txt` **RESULT: PASS pass=2 fail=0**（T1/T2 mismatches=0/1024，Adreno 660 luid 0:0x158b9）。`vkd3d.log` / ProgramData/topaz 32 个 dxbc 文件正常生成。
- **marker 真机数据**：journal `entry.jsonl` 3529 行：`wddm35_marker_render_slot_k` 8 条：`{slot0 Color1..6}` 与 `{slot1 Color1, Color2}`（KMD 日志上限 `Q2qMkEventsLogged<=24`、render 日志仅前 8）；`wddm35_marker_markers_done_at_fence` 14 条：Markers/Done = 1966/1966 → 3956/3955 → 5958/5957 → 7959/7959 → 9966/9966 → 11949/11941 → 13940/13939 → 15940/15939 → 17941/17940 → 19927/19927 → 21928/21928 → 23927/23926 → 25926/25926 → **27927/27926**（≈每 2000 fence 上报；done 紧跟 markers，说明 TopazWddmMarker 的 `DxgkDdiRender` marker 与随后 GEM_SUBMIT seqno 配对/retire 正常，无积压）。`wddm_ddi_create_context` 10 条（slot0/1/2）、`wddm_ddi_render` 日志 12 条（value=16，rate-limit 后未逐条记录）。
- **直扫保持**：`wddm69_scan_direct_flips_fallbacks` = 714/0 → 804/0 → 866/0；`wddm16_display_flips_copies` = 762/48 → 852/48 → 914/48；`wddm16_display_copy_microseconds_total` = 378308 三次冻结；`wddm124_flip_sample_lit_black` = 708/6 → 798/6 → 860/6；V7 开机接管前有 9 次新 copy/48 vs V6b 39，接管后完全冻结。
- **gpuperf 异常**：`gpuperf.txt` 仅 `gpuperf start 08:10:32.8` + `sample 0 ERR 一个或多个指定的计数器在读取时无效...` + `end 08:10:35.7`，脚本 break；与 V6b 成功（zero n=18/19）不同，判为 Get-Counter 首轮样本 Status 无效，需稳健重试。
- **V8 准备与部署**：`d3dtest/d3d12probe.cpp` 备份 `.bak_V7` 后新增 T3 `test_graphics`（`vs_5_0` 全屏三角 SV_VertexID + `ps_5_0` 常量色 `(0.25,0.5,0.75,1)`，空根签名 ALLOW_IA、`CreateGraphicsPipelineState` R8G8B8A8_UNORM、RTV heap、DEFAULT 64×64 ALLOW_RENDER_TARGET 清红 `{1,0,0,1}` → DrawInstanced(3,1) → Barrier→COPY_SOURCE → CopyTextureRegion 到 READBACK 64×64 rowpitch 256 → Map 校验 4096 像素期望 `0xFFBF8040`）；clang-cl（`-fuse-ld=lld`，PATH 含 `/opt/homebrew/bin`）构建 `out/umdtest/roundV8/bin/d3d12probe.exe` 131072B md5 `f7b7b9190385067c77081b83cb9e09db`。新 `gpuperf.ps1` 731B（`1d92f31d9b3fa5e998a437f0ce096432`）按样本 `Status -eq 0` 过滤并 catch 后继续重试 30×400ms；`000-v8.cmd` 3148B（`8c550a4de92c85fdfc89f025a2aeb73e`，65 行纯 CRLF，含 `:gpuwait` 等 `gpuperf end` 最多 30×2s）；`deploy_v8.sh`/`pull_v8.sh`（EXPECT_UMD=d0cf，备份旧 probe `kmd_prev/d3d12probe.v7.bak` 与 `gpuperf.v7.ps1.bak`，rm `000-v7.cmd`），08:12 启动部署+真机。
## §258 roundV8：Task Manager GPU 占用 0% 修复真机验证通过（dwm 24.35%）+ D3D12 T3 首轮定位 IA 拓扑遗漏（2026-12-19 08:15）

- **V8 部署与真机**：08:12:04 fastboot boot AUD88 → 08:14:15 recovery dt=131s；部署 MD5 全一致：probe `f7b7b9190385067c77081b83cb9e09db`、`gpuperf.ps1` `1d92f31d9b3fa5e998a437f0ce096432`、`000-v8.cmd` `8c550a4de92c85fdfc89f025a2aeb73e`、UMD H35 `d0cf…`、KMD V6b `85897c…`、c4b4 备份一致、H15 备份一致，ESP free 28KB；旧 probe/gpuperf 备份为 `kmd_prev/d3d12probe.v7.bak` 与 `gpuperf.v7.ps1.bak`。
- **GPU 占用验证（0% 问题关闭）**：`gpuperf.txt` 30 样本 ×400ms：`sample 0/1` d3d 测试进程 pid 6436 LUID 0x158fc `eng_0_engtype_3d` 0.02/0.01%；`sample 2–8` 零（n=18 valid=18，冷态）；`sample 9` dwm pid 1732 **24.35%**；`sample 10` dwm 9.48% + pid 2180 0.24%；`sample 11` dwm 5.50% + pid 2180 1.34%；`sample 12` dwm 0.76% + pid 2180 0.44%；`sample 13–22` dwm 2.3–3.9% + pid 2180 3.4–4.8%（max 4.86%）；`sample 23` dwm **20.81%** + pid 2180 3.17% + pid 4 0.05% + explorer pid 5340 0.04%；`sample 24–26` dwm 2.3–4.1% + pid 2180 3.4–4.8%。实例名均 `pid_<P>_luid_0x00000000_0x000158fc_phys_0_eng_0_engtype_3d`。结论：TopazWddmMarker → KMD marker → WDDM node busy 通路使 Windows GPU Engine 性能计数器正常计入，Task Manager GPU% 不再是 0。
- **回归与直扫**：status：ready→d3d10_loop1 8×d3dtest rc=0→d3d11probe rc=0（`pass=17 fail=0 RESULT PASS`）→loop2 8×d3dtest rc=0→gpuperf_wait_done→probe_begin→probe_rc=1（仅 T3 FAIL）→done；dwm 1732(127,344K)/explorer 5340(227,116K) 存活。probe T1 `mismatches=0/1024`、T2 `mismatches=0/1024`、`-- T2 -> PASS`、`-- T1 -> PASS`。journal 3694 行：`wddm35_marker_markers_done_at_fence` 最终 **31929/31928**；`wddm69_scan_direct_flips_fallbacks` 863/0→1080/0→1436/0；`wddm16_display_flips_copies` 911/48→1128/48→1484/48；`wddm16_display_copy_microseconds_total=374904` 三次冻结；`wddm124_flip_sample_lit_black` 857/6→1074/6→1430/6。
- **D3D12 T3 结果与根因**：`T3 D3DCompile(vs) hr=0 size=728`、`D3DCompile(ps) hr=0 size=520`、`D3D12SerializeRootSignature hr=0 size=68`、`CreateRootSignature/DescriptorHeap(rtv)/CreateGraphicsPipelineState/CreateCommittedResource(rtv 64x64 R8G8B8A8 UNORM ALLOW_RENDER_TARGET)/CreateCommittedResource(readback 16384)` 全 hr=0；`CreateRenderTargetView ok`、`alloc->Reset/list->Reset hr=0`、`ClearRenderTargetView ok`、`DrawInstanced(3,1) ok`、`CopyTextureRegion(rtv->readback) ok`、`list->Close hr=0`、`ExecuteCommandLists ok`、`queue->Signal/SetEventOnCompletion hr=0`、`WaitForSingleObject res=0 elapsed_ms=0 completed=3`、`readback->Map hr=0`；但所有像素 `got=ff0000ff`（清屏红）`mismatches=4096/4096`。`vkd3d.log` 无 shader/pipeline 报错。定位：vkd3d-proton `libs/vkd3d/command.c:7162` 初始化 `dynamic_state.primitive_topology = D3D_PRIMITIVE_TOPOLOGY_POINTLIST`，D3D12 需显式 `IASetPrimitiveTopology(TRIANGLELIST)`；T3 漏调 → DrawInstanced(3,1) 只画 3 个点。修复：T3 在 `SetGraphicsRootSignature` 后加 `list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST)` 并打印日志；重编 `out/umdtest/roundV9/bin/d3d12probe.exe` 131072B md5 **`e96a1c296ece70349a49b3f9b55fefec`**。
- **V9 部署**：`out/umdtest/roundV9/{000-v9.cmd(2119B 44 行纯 CRLF md5 84f38f4c79354089e5af9097b2a2dd4d), deploy_v9.sh, pull_v9.sh, bin/d3d12probe.exe}`；`000-v9.cmd` 仅等待 dwm/explorer → 注册表 Vulkan Drivers=0 → 1×d3dtest tri 回归 → d3d12probe T1/T2/T3 → tasklist → shutdown（watchdog 180s）；`deploy_v9.sh` 校验 UMD/KMD/VK、备份旧 probe `kmd_prev/d3d12probe.v8.bak`、rm 000-v8..v3、SYSTEM hive 固定流程；08:14 启动部署+真机。
## §259 roundV9：D3D12 T3 图形管线真机 PASS（mismatches=0/4096，像素 ffbf8040）+ T1/T2 回归 PASS（2026-12-19 08:17）

- **V9 部署与真机**：`out/umdtest/roundV9/`：`000-v9.cmd` 2119B 44 行纯 CRLF md5 `84f38f4c79354089e5af9097b2a2dd4d`（等待 dwm/explorer → reg add Vulkan Drivers=0 → 1×d3dtest tri → d3d12probe T1/T2/T3 → tasklist → shutdown；watchdog 180s）；`bin/d3d12probe.exe` 131072B md5 `e96a1c296ece70349a49b3f9b55fefec`（在 T3 `SetGraphicsRootSignature` 后补 `list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST)`；源 `d3dtest/d3d12probe.cpp` 备份 `.bak_V7`）；`deploy_v9.sh` 校验 UMD H35 `d0cf…`、KMD V6b `85897c…`、VK `207b…`、c4b4 备份、H15 备份，备份旧 probe `kmd_prev/d3d12probe.v8.bak`，rm `000-v8..v3.cmd`，SYSTEM hive 固定流程修复；08:14:54 fastboot boot AUD88 → 08:16:34 recovery dt=100s。
- **结果**：`status.txt`：ready→reg_rc=0→`t_tri_rc=0`→probe_begin→`probe_rc=0`→copy_done→done；dwm 1728(127,880K)/explorer 5384(228,032K) 存活。`t_tri.txt`：D3D11CreateDevice FL a000、pixel[0,0]/[63,63]=`ff4080ff` PASS。
- **D3D12 探针 `probe.txt`**：Adreno 660 luid 0:0x1587c；`GetNodeCount=1`；T1 upload→default→readback `mismatches=0/1024` PASS；T2 Compute `mismatches=0/1024`、`Wait elapsed_ms=16 completed=2` PASS；**T3**：`D3DCompile(vs) hr=0 size=728`、`D3DCompile(ps) hr=0 size=520`、`SerializeRootSignature hr=0 size=68`、`CreateRootSignature/DescriptorHeap(rtv)/CreateGraphicsPipelineState/CreateCommittedResource(rtv 64x64 R8G8B8A8 ALLOW_RENDER_TARGET)/CreateCommittedResource(readback 16384)` 全 hr=0、`CreateRenderTargetView ok`、`alloc->Reset/list->Reset hr=0`、**`IASetPrimitiveTopology(TRIANGLELIST) ok`**、`ClearRenderTargetView ok`、`DrawInstanced(3,1) ok`、`CopyTextureRegion(rtv->readback) ok`、`list->Close hr=0`、`ExecuteCommandLists ok`、`queue->Signal/SetEventOnCompletion hr=0`、`WaitForSingleObject res=0 elapsed_ms=16 completed=3`、`readback->Map hr=0`、`sample[0,0..3,0]=ffbf8040`、**`T3 mismatches=0/4096`**、`-- T3 -> PASS`；**`RESULT: PASS pass=3 fail=0`**。`vkd3d.log`：无 shader/pipeline 错误；pipeline disk cache merge existing entries 1 + new entries 1（T2+T3 shader cache 持久化正常）；仅已知可选扩展 surface_maintenance1/swapchain_maintenance1 缺失警告。
- **结论与进度**：DX12 图形管线在 Odin 真机闭环成立（vs/ps DXBC→SPIR-V、空根签名、PSO、RTV、Clear、Draw、Barrier、Texture Copy、Readback、Fence）。阶段 F 68%（15% 权重 → 10.2），总进度 43%。额外问题：GPU 0% ✅（V8）；渲染断层 85%（待用户目视）。原神未安装/下载暂停，不宣称 DX12 或原神已完成。下一轮 V10：D3D12 T4 swapchain/Present（窗口 + CreateSwapChainForHwnd + 清屏 Present + fence 验证）并继续 DX11 缺口。
## §260 roundV10：D3D12 T4 swapchain 首测 → 系统 dxgi.dll 不支持 IDXGIVkSwapChainFactory（E_NOTIMPL），定位需 DXVK 2.1+ DXGI 配对（2026-12-19 08:21）

- **V10 部署与真机**：`out/umdtest/roundV10/`：`d3dtest/d3d12probe.cpp` 备份 `.bak_V9` 后新增 T4 `test_swapchain`（`RegisterClassExA`/`CreateWindowExA` 160×160 + `IDXGIFactory4::CreateSwapChainForHwnd(queue, hwnd, 64×64 R8G8B8A8_UNORM ×2 FLIP_DISCARD，失败回退 FLIP_SEQUENTIAL/DISCARD)` + `GetBuffer(0)` + RTV + `PRESENT→RENDER_TARGET` Barrier + Clear 蓝 `{0,0,1,1}` + `RENDER_TARGET→COPY_SOURCE` + `CopyTextureRegion` 到 readback + `COPY_SOURCE→PRESENT` + Fence(4) wait + 校验 0xFFFF0000 + `Present(1,0)`/`Present(0,0)` + PeekMessage）；clang-cl/lld 构建 `bin/d3d12probe.exe` 135168B md5 `0bdb1fbd332a7c30e6731daa8694dbdf`；`000-v10.cmd` 2146B 44 行纯 CRLF md5 `7d81863a00e07d9a9ed4a65019f09464`；`deploy_v10.sh` 校验 UMD H35 `d0cf…`/KMD V6b `85897c…`/VK/c4b4/H15，备份旧 probe `kmd_prev/d3d12probe.v9.bak`，rm `000-v9..v3.cmd`，SYSTEM 固定流程；08:17:51 fastboot boot AUD88 → 08:19:25 recovery dt=94s。
- **回归**：status：ready→reg_rc=0→`t_tri_rc=0`→probe_begin→probe_rc=1→copy_done→done；dwm 1680(127,624K)/explorer 5268(219,088K) 存活；`t_tri.txt` pixel `ff4080ff`；probe T1/T2/T3 全 PASS（T3 ffbf8040/4096 0 mismatch，pipeline cache 已有条目），`RESULT: FAIL pass=3 fail=1` 仅 T4。
- **T4 结果**：`T4 RegisterClassExA atom=49500 err=0`、`T4 CreateWindowExA hwnd=0000000000020230 err=0`；`CreateSwapChainForHwnd(FLIP_DISCARD) hr=80004001 sc=0`、`FLIP_SEQUENTIAL hr=80004001`、`DISCARD hr=80004001`；`-- T4 -> FAIL`。
- **根因取证**：`vkd3d.log` 无 swapchain ERR，重复 12 次 `d3d12_command_queue_QueryInterface: {54ec77fa-1377-44e6-8c32-88fd5f44c84c} not implemented, returning E_NOINTERFACE`（即 IDXGIDevice）及 device QI 同类；vkd3d 的 `d3d12_command_queue_QueryInterface` 只在 `IID_IDXGIVkSwapChainFactory`（e7d6c3ca-23a0-4e08-9f2f-ea5231df6633）时返回工厂，其余告警。扫描系统 `dxgi.dll`（`/private/tmp/dxgi.dll` 2370712B md5 `21afa03566df05edbbc3a6483ecdca92`）：包含 IDXGIDevice GUID×2、ID3D12CommandQueue×1，但 `IDXGIVkSwapChainFactory` GUID 出现 0 次。vkd3d-proton README 行 176-181：“vkd3d-proton does not supply the necessary DXGI components on its own. Instead, DXVK (2.1+) and vkd3d-proton share a DXGI implementation.” → 系统 dxgi.dll 的 CreateSwapChainForHwnd 需要真实 WDDM D3D12 设备（IDXGIDevice 查询）而 vkd3d 队列不支持，直接 E_NOTIMPL；必须提供 DXVK 2.1+ 的 dxgi.dll（其通过 IDXGIVkSwapChainFactory 对接 vkd3d）。
- **后续**：已 `git clone --depth 1 https://github.com/doitsujin/dxvk.git /private/tmp/dxvk`（9.8MB）并 `git submodule update --init --depth 1`（dxbc-spirv、Vulkan-Headers、mingw-directx-headers、libdisplay-info）；下一步尝试 ARM64 Windows 交叉构建 DXVK dxgi.dll（需 meson + clang-cl/lld-link 或 mingw；DXVK 主要用 C++20 + Vulkan WSI，Turnip ICD 支持 VK_KHR_win32_surface）；若构建或运行受阻则先推进 DX12 T5 描述符/纹理采样。阶段 F 68%，总进度 43%；额外问题 GPU 0% ✅、渲染断层 85%；原神未完成/下载暂停。

## §261 roundV11：DXVK 3.2.1 ARM64 dxgi.dll 交叉构建成功 + 首次真机（Turnip 缺 storageBuffer8BitAccess，DXVK 跳过设备）（2026-12-19 08:28）

- **构建**：`/private/tmp/dxvk`（DXVK 3.2.1，shallow clone + submodules）用 `meson`/`ninja`、clang-cl 23.1.4 + lld-link + winsdk-arm64 交叉编译，`/private/tmp/cross-arm64-dxvk.ini`（c/cpp=`clang-cl` `--target=aarch64-pc-windows-msvc`、`-imsvc` winsdk include、`-fuse-ld=lld`；ld=`lld-link` + `/MACHINE:ARM64` `/libpath`；`b_vscrt=mt`；`-Denable_d3d8/9/10/11=false -Denable_dxgi=true`）。踩坑修复：① clang-cl 需 `-fuse-ld=lld` 且 PATH 含 `/opt/homebrew/bin` 才能找到 lld-link（否则 meson `find_library('d3d9')` 失败）；② 去掉 `-mno-outline-atomics`（clang-cl 视为 unknown argument 使 meson 参数测试全 NO）；③ meson shebang 在 `/bin/sh` 下异常 → 用 `python3.13 -m mesonbuild.mesonmain setup` 使 ninja 记录 python 命令行；④ 嵌套 submodule `subprojects/dxbc-spirv/submodules/spirv_headers` 空 → 软链到 `include/spirv/include`；⑤ llvm-rc 预处理器需 `INCLUDE` 环境变量（winsdk include 路径）才能编 `version.rc`。产物 `src/dxgi/dxgi.dll` 1019904B md5 `4bbd2cd7cee304d675aac1e6ff239f8f`（ARM64，导出 CreateDXGIFactory/1/2、DXGIDeclareAdapterRemovalSupport、DXGIGetDebugInterface1；导入 ADVAPI32/GDI32/KERNEL32/SETUPAPI/USER32/VERSION，动态加载 vulkan-1.dll）；`000-v11.cmd` 2298B 47 行纯 CRLF md5 `d2413c405e652dd844403cd5ebfbdf38`；部署 `dxgi.dll` 与 V10 探针 `0bdb1fbd…` 到 `C:\woa-diag\d12\`（备份旧 probe `kmd_prev/d3d12probe.v10.bak`）。注意：Mesa Turnip 24.2.99 win32 WSI 在 `wsi_win32_init_wsi` 中 `LoadLibraryA("DXGI.DLL")` 会被进程内已加载的 DXVK dxgi 接管（`CreateDXGIFactory2`→IDXGIFactory4；`dcomp` 使用系统 DComp），Turnip 无 `get_d3d12_command_queue` 回调（仅 DZN 有）故 swapchain 走 CPU/GDI 路径。
- **V11 真机**：`out/umdtest/roundV11/`：08:24:41 fastboot boot AUD88 → 08:25:30 recovery dt=49s 早退（`000-v11.cmd` 仍留在 ESP、d12out 为 V10 旧文件、无新 crash）；08:25:40 原样重试 → 08:27:17 recovery dt=97s。`status.txt`：ready→reg_rc=0→`t_tri_rc=0`→probe_begin→`probe_rc=1`→copy_done→dwm 1732(126,644K)/explorer 4308(205,716K) 存活。`probe.txt`：`CreateDXGIFactory1 hr=80004005 factory=0`、`-- T1 -> FAIL`（未进入 D3D12）。`t_tri.txt`：pixel `ff4080ff` 正常。`dxvk_dxgi.log`：`Game: d3d12probe.exe`、`DXVK: 3.2.1 aarch64 clang-cl 23.1.4`、`Vulkan: Found vkGetInstanceProcAddr in vulkan-1.dll`、启用 `VK_KHR_surface`/`VK_KHR_win32_surface`/`VK_EXT_surface_maintenance1` 等、`Found device: Turnip Adreno (TM) 660 (turnip Mesa driver 24.2.99)`、`Skipping: Device does not support required feature 'storageBuffer8BitAccess'` → `No adapters found` → `Failed to initialize DXVK`。根因：DXVK 3.2.1 `DxvkDeviceCapabilities::checkDeviceCompatibility()`（`src/dxvk/dxvk_device_info.cpp`）要求 storageBuffer8BitAccess 等 D3D11/12 渲染特性；但 dxgi.dll 仅需 DxvkInstance/adapter 枚举，从不创建 DXVK Vulkan 设备或编译着色器（swapchain 由 vkd3d-proton `IDXGIVkSwapChainFactory` 实现）。

## §262 roundV12：DXVK dxgi DXGI-only 补丁 + D3D12 T4 swapchain/Present 真机 PASS（`RESULT: PASS pass=4 fail=0`）（2026-12-19 08:30）

- **补丁与构建**：`/private/tmp/dxvk/src/dxvk/dxvk_device_info.cpp`（原备份 `/private/tmp/dxvk_device_info.cpp.orig`）`DxvkDeviceCapabilities::checkDeviceCompatibility()` 保留 Vulkan 版本与 graphics queue 检查，跳过 `getFeatureList()` required feature 循环与 push constant 检查（注释 ODIN DXVK-DXGI-ONLY PATCH）。ninja 重编仅 4 步；新 `dxgi.dll` 1011712B md5 `bf618dd5c4d4e1eca9cd418d4f6659de`（旧 V11 dll 备份 `kmd_prev/dxgi.v11.bak`）。`roundV12/000-v12.cmd` md5 `8b9b2d39e462c7dfb925c5eaa8ddae92`（同 V11 流程，DXVK_LOG_LEVEL=info / DXVK_LOG_PATH=C:\woa-diag\d12out，VKD3D_DEBUG=warn）；`deploy_v12.sh` 校验 dxgi/probe/cmd md5、固定 SYSTEM hive 流程（SYSTEM md5 `2c98c7dccccce50110b7087a38ea67c0`）、umount/fsck.fat/reboot bootloader/fastboot boot AUD88。
- **V12 真机**：08:27:50 boot AUD88 → 08:29:30 recovery dt=100s（一次成功）。`status.txt`：ready→reg_rc=0→`t_tri_rc=0`→probe_begin 08:28:44→`probe_rc=0`→copy_done→dwm 1700(127,728K)/explorer 4452(211,280K) 存活。`probe.txt`：`CreateDXGIFactory1 hr=0 factory=0x218A0129690`；`EnumAdapters1[0] hr=0` desc `Turnip Adreno (TM) 660 vendor=5143 device=6060001 flags=0 vram=2147483648 sys=0 shared=2147483648 luid=0:0xe077a`，`EnumAdapters1[1] NOT_FOUND`；`D3D12CreateDevice(NULL, FL11_0) hr=0`（bindingTier=3 resourceHeapTier=2）；**T1** `mismatches=0/1024` PASS；**T2** Compute `mismatches=0/1024`（Wait 15ms completed=2）PASS；**T3** Graphics `sample=ffbf8040`、`mismatches=0/4096`（Wait 0ms completed=3）PASS；**T4**：`RegisterClassExA atom=49512`、`CreateWindowExA hwnd=0x50228`、`CreateSwapChainForHwnd(FLIP_DISCARD 64x64 RGBA8 x2) hr=0 sc=0x218A01740C0`、`GetBuffer(0) hr=0 res=0x218A0B37050` desc `dim=3 64x64 fmt=28 flags=1`、RTV heap/readback/`CreateRenderTargetView(backbuffer)` ok、alloc/list Reset hr=0、`ClearRenderTargetView(blue) ok`、`CopyTextureRegion(bb->readback) ok`、Close/Execute ok、Signal(4)/SetEventOnCompletion hr=0、`WaitForSingleObject res=0 elapsed_ms=0 completed=4`、Map hr=0、`T4 sample[0,0]=ffff0000 sample[1,0]=ffff0000`、`T4 mismatches=0/4096`、`Present(1,0) hr=0`、`Present(0,0) hr=0`、`-- T4 -> PASS`；**`RESULT: PASS pass=4 fail=0`**。`vkd3d.log`：`dxgi_vk_swap_chain_init: Creating swapchain (64 x 64), BufferCount = 2`、`Ensure maximum latency of 3 frames with KHR_present_wait`、`dxgi_vk_swap_chain_recreate_swapchain_in_present_task: Got 3 swapchain images`（×2）、仅 warn `Application is presenting user index 1, but it has never been rendered to`（probe 只清 backbuffer 0）；`dxvk_dxgi.log`：`Adapter LUID 0: 0:e077a`、`Found monitors not associated with any adapter, using fallback`、`MakeWindowAssociation: Ignoring flags`；Turnip 输出 `tu_device.cc:3025 FINISHME: data cache clean and invalidation are unsupported on this arch!`（非致命）。`t_tri.txt` rc=0 `ff4080ff`（Adreno D3D11 回归）。journal 3537 行：`wddm35_marker_markers_done_at_fence` 1967/1967→…→31945/31945；`wddm69_scan_direct_flips_fallbacks` 653/0→752/0→1436/0；`wddm16_display_flips_copies` 692/39→791/39→1475/39；`wddm16_display_copy_microseconds_total=398696` 冻结；`wddm124_flip_sample_lit_black` 647/6→746/6→834/602（末样本受 T4 窗口/Present 影响）。**结论：DXVK dxgi.dll + vkd3d-proton + Turnip 的 D3D12 swapchain 创建、渲染到 backbuffer、回读校验、Present 在 Odin 真机完整闭环通过；阶段 F 76%，总进度 44%。**

## §263 roundV13/V14/V15：D3D12 T5 纹理/SRV/Sampler 采样 + T6 深度/alpha 混合 + T7 VB/IB/CBV DrawIndexed，T1–T7 全 PASS（`RESULT: PASS pass=7 fail=0`）（2026-12-19 08:38）

- **探针演进（`d3dtest/d3d12probe.cpp`，备份 `.bak_V12` 为 T5 前基线）**：**T5** root signature（root constants b0：vec4 tint；descriptor table SRV t0 / Sampler s0）→ 2×2 RGBA8 DEFAULT 纹理 + UPLOAD staging `CopyTextureRegion` + barrier COPY_DEST→PIXEL_SHADER_RESOURCE + `CreateShaderResourceView`/point clamp `CreateSampler` → PS `tex.Sample(smp,uv)*tint` 全屏三角（4 象限：左上白纹×tint `ffbf8040`、右上 `ff000040`、左下 `ff008000`、右下 `ffbf0000`）。**T6** 增加 D32_FLOAT depth buffer、`ClearDepthStencilView(1.0)`、PSO `DepthEnable=TRUE/DepthFunc=LESS` + alpha blend（`SrcBlend=SRC_ALPHA/DestBlend=INV_SRC_ALPHA`、`SrcBlendAlpha=ONE/DestBlendAlpha=INV_SRC_ALPHA`）、root constants 8 浮点（depth+RGBA）、3 次 Draw：红 depth0.8 → 蓝 alpha0.5 depth0.2 → 黄 depth0.5（应被深度拒绝）→ 期望蓝(0.5)覆红 = `ff800080`。**T7** input layout `POSITION R32G32B32_FLOAT` + VB 4 顶点四边形 + IB 6×`R16_UINT` + root CBV b0（256B UPLOAD，`scale+tint` 常量缓冲）→ `SetGraphicsRootConstantBufferView(0,cb)`、`IASetVertexBuffers`、`IASetIndexBuffer(R16_UINT)`、`DrawIndexedInstanced(6,1)`、PS `return tint`。
- **V13（T5 首测，checker 期望错）**：`out/umdtest/roundV13/`；探针 `e59caf0243797dd4699f3af983949c9c`（142336B）、`000-v13.cmd` `fa7a3997c7eb5488b09b55ce469a0156`、dxgi.dll `bf618dd5c4d4e1eca9cd418d4f6659de`。08:30:49 boot AUD88 → 08:32:26 recovery dt=97s。`probe.txt`：T1/T2/T3/T4 回归 PASS；T5 D3DCompile vs 796B/ps 856B、SerializeRootSignature 172B、DescriptorHeap(SAMPLER/RTV)/PSO/tex 2×2/upload/SRV/Sampler/readback 全 hr=0、`WaitUpload res=0 elapsed_ms=0 completed=5`、`SetGraphicsRoot32BitConstants(b0 tint) ok`、`SetGraphicsRootDescriptorTable(SRV t0, sampler s0) ok`、`DrawInstanced(3,1) ok`、`WaitForSingleObject res=0 elapsed_ms=0 completed=6`、四象限 `ffbf8040/ff000040/ff008000/ffbf0000`；但 checker 期望右下 `ff0000bf`（RGBA8 little-endian 顺序写反）→ 1024/4096 mismatch（全在第四象限）、`RESULT: FAIL pass=4 fail=1`、probe_rc=1。`t_tri` rc=0 `ff4080ff`；dwm 1648(128,240K)/explorer 5420(227,880K) 存活；journal 3545 行 markers 1957/1957→31873/31872、direct 679→877→1561/fallbacks 0、flips 727/48→925/48→1609/48、copy_us 394122 冻结、lit_black 673/6→871/6→909/652。
- **V14（T5 PASS + T6 首测，1 LSB 舍入）**：探针 `2e6fdec463210fb1ca6e00d78340247d`（148480B）、`000-v14.cmd` `702a7a32f2036dc9ec52056aebae8556`。08:33:02 boot AUD88 → 08:34:36 recovery dt=94s。修 T5 期望 `0xFFBF0000u` 后 **T5 PASS**（`mismatches=0/4096`）。T6：D3DCompile vs 888B/ps 704B、SerializeRootSignature 92B、DescriptorHeap(RTV/DSV)/PSO(depth LESS + alpha blend)/rtv/depth D32_FLOAT/readback 全 hr=0、`CreateRenderTargetView + CreateDepthStencilView(D32_FLOAT) ok`、`ClearRenderTargetView + ClearDepthStencilView(1.0) ok`、`Draw x3 ok`、`WaitForSingleObject res=0 elapsed_ms=16 completed=7`、四角均 `ff80007f`（R127 G0 B128 A255，期望 `ff800080`，仅 R 差 1 LSB UNORM 舍入）→ checker `T6 mismatches=4096/4096`、`RESULT: FAIL pass=5 fail=1`、probe_rc=1。`t_tri` rc=0；dwm 1700(128,820K)/explorer 5372(224,432K) 存活；journal 3512 行 markers 1960/1960→31904/31903、direct 625→815→1516/fallbacks 0、flips 673/48→863/48→1564/48、copy_us 371910 冻结、lit_black 619/6→809/6→847/669。
- **V15（T6 PASS + T7 PASS，T1–T7 全绿）**：探针 `ddaaa614cc773972aaeafb3cfb29c325`（154112B）、`000-v15.cmd` `10e2a4f41c6ffc4ce5471081568963e8`（2334B 47 行纯 CRLF）。08:35:18 boot AUD88 → 08:36:55 recovery dt=97s。T6 校验放宽为 R/B∈{127,128}/G=0/A=255 → **T6 PASS**（`mismatches=0/4096`、Wait completed=7）。T7：D3DCompile vs 772B/ps 696B、SerializeRootSignature(root CBV b0) 88B、PSO(IL POSITION + CBV) hr=0、vb/ib/cb(256B) upload ok、`SetGraphicsRootConstantBufferView(0, cb) ok`、`IASetVertexBuffers + IASetIndexBuffer(R16_UINT) ok`、`DrawIndexedInstanced(6,1) ok`、`WaitForSingleObject res=0 elapsed_ms=0 completed=8`、四角 `ffbf8040`、`T7 mismatches=0/4096` PASS。`probe.txt`：T1 `mismatches=0/1024`、T2 `mismatches=0/1024`、T3 `mismatches=0/4096`、T4 蓝 `ffff0000` `mismatches=0/4096` + Present(1,0)/(0,0) hr=0、T5 `mismatches=0/4096`、T6 `mismatches=0/4096`、T7 `mismatches=0/4096`；**`RESULT: PASS pass=7 fail=0`、probe_rc=0**。`status.txt`：dwm 1668(127,740K)/explorer 5500(208,308K) 存活；`t_tri` rc=0 `ff4080ff`；`vkd3d.log` 39 行：`dxgi_vk_swap_chain_init Creating swapchain (64 x 64) BufferCount=2`、Got 3 swapchain images（×2）、仅原有无害 warn（user index 1 never rendered）；journal 3505 行 markers 1957/1957→17944/17944→31929/31928、direct 645→1085→1964/fallbacks 0、flips 693/48→1133/48→2012/48（copies 48 冻结）、copy_us 379558 冻结、lit_black 639/6→1079/6→1083/881。**结论：D3D12 纹理采样（SRV/Sampler/descriptor table/root constants）、深度测试+alpha 混合（D32_FLOAT/DSV/PSO blend state）、顶点/索引缓冲+root CBV+DrawIndexedInstanced 在 Odin 真机全部通过；阶段 F 84%，总进度 46%。**

## §264 roundV16：D3D12 T8 4x MSAA Clear+ResolveSubresource + T9 descriptor-heap CBV/SRV/Sampler + T10 双 MRT，T1–T10 全 PASS（`RESULT: PASS pass=10 fail=0`）（2026-12-19 08:42）

- **探针新增（`d3dtest/d3d12probe.cpp`，备份 `.bak_V15`）**：T8 创建 4x MSAA RGBA8 64×64 DEFAULT RTV + 非 MSAA resolve target（初始化 `RESOLVE_DEST`）+ READBACK，`ClearRenderTargetView(0.25,0.5,0.75,1.0)` → barrier RENDER_TARGET→RESOLVE_SOURCE → `ResolveSubresource(res,0,msaa,0,RGBA8)` → barrier RESOLVE_DEST→COPY_SOURCE → `CopyTextureRegion` 到 readback，校验全像素 `0xFFBF8040`。T9 root signature 两个 descriptor table（参数0：CBV b0 offset0 + SRV t0 offset1 同表；参数1：Sampler s0），CBV_SRV_UAV shader-visible heap ×2（`CreateConstantBufferView` slot0 + `CreateShaderResourceView` slot1，inc=32）、SAMPLER heap ×1、256B UPLOAD 常量缓冲 `tint=(0.25,0.5,0.75,1)`（`GetGPUVirtualAddress` GPUVA 0x1198ab000）、复用 2×2 纹理上传，`SetGraphicsRootDescriptorTable(0, cbv)`/`(1, smp)` + Draw 全屏三角，PS `tex.Sample(smp,uv)*tint`，校验四象限。T10 空 root signature + 2 RTV heap（inc=32）+ PSO `NumRenderTargets=2`（RTVFormats[0/1]=RGBA8）+ 两块 RTV 资源与两份 readback，PS 输出 `SV_Target0=(0.25,0.5,0.75,1)`、`SV_Target1=(1,0,0.5,1)`，`OMSetRenderTargets(2,...)` + Clear×2 + DrawInstanced(3,1) + 2×CopyTextureRegion，校验 rt0 全 `0xFFBF8040`、rt1 全 `0xFF8000FF`。
- **构建/部署**：clang-cl/lld/winsdk-arm64 编译通过（169472B md5 `41ca1881555b53974d4c0d9595fce218`）；`roundV16/000-v16.cmd` 2346B 48 行纯 CRLF md5 `e72b565ed2d70c98015c00cf1e68dfb6`（替换注释行）；`deploy_v16.sh` 校验 probe/dxgi `bf618dd5c4d4e1eca9cd418d4f6659de`/cmd、备份旧探针为 `kmd_prev/d3d12probe.v15.bak`、移除 000-v15..v3 cmd、固定 SYSTEM hive 流程（md5 `e923e2d2e2378700554cf7e0b1d0f577`，ANGLE env/服务 Start=4/EarlyAttempts=0），umount+fsck.fat+reboot bootloader+仅 fastboot boot AUD88。ESP free 28KB。
- **真机结果**：08:39:16 boot AUD88 → 08:40:53 recovery dt=97s（一次成功）。`status.txt`：ready→reg_rc=0→`t_tri_rc=0`→probe_begin→`probe_rc=0`→copy_done→dwm 1544(127,228K)/explorer 5360(210,352K) 存活→done。`probe.txt` **`RESULT: PASS pass=10 fail=0`**：T1 `mismatches=0/1024`、T2 `0/1024`、T3 `0/4096`、T4 蓝 `ffff0000` `0/4096` + Present(1,0)/(0,0) hr=0、T5 `0/4096`、T6 `0/4096`、T7 `0/4096`；**T8** msaa 4x create hr=0、resolve target hr=0、RTV/Clear ok、`ResolveSubresource ok`、CopyTextureRegion ok、Wait res=0 elapsed_ms=0 completed=9、四角 `ffbf8040`、`T8 mismatches=0/4096`；**T9** vs 796B/ps 856B、SerializeRootSignature 168B、RootSignature hr=0、DescriptorHeap(CBV_SRV_UAV×2/SAMPLER/RTV) hr=0、PSO hr=0、cb 256B upload Map ok GPUVA=0x1198ab000、`CreateConstantBufferView(b0 slot0) ok`、tex upload、`CreateShaderResourceView(tex t0 slot1) ok inc=32`、sampler ok、rtv/readback、`SetGraphicsRootDescriptorTable(CBV+SRV, Sampler) ok`、Clear black、DrawInstanced(3,1) ok、Wait res=0 elapsed_ms=0 completed=10、四象限 `ffbf8040/ff000040/ff008000/ffbf0000`、`T9 mismatches=0/4096` PASS；**T10** vs 652B/ps 556B、SerializeRootSignature(empty) 68B、PSO(2 RTVs) hr=0、rt0/rt1/rb0/rb1 hr=0、RTV×2 inc=32、`OMSetRenderTargets(2)+Clear x2 ok`、DrawInstanced ok、CopyTextureRegion(rt0->rb0, rt1->rb1) ok、Wait res=0 elapsed_ms=0 completed=11、rb0/rb1 Map ok、rt0 四角 `ffbf8040`、rt1 四角 `ff8000ff`、`T10 mismatches=0/8192` PASS。`t_tri.txt` rc=0 pixel `ff4080ff`；`vkd3d.log` pipeline cache existing 4 + new 1、dxgi swapchain 正常（Got 3 images + 无害 user index 1 warn）；`dxvk_dxgi.log` 同前；journal 3529 行：markers 1959/1959→17947/17946→31940/31940、direct 656→1001→1872/fallbacks 0、flips 705/49→1050/49→1921/49（copies 49 冻结）、copy_us 398060 冻结、lit_black 650/6→995/6→998/874。**结论：MSAA 资源+解析、heap CBV/SRV/Sampler 描述符表、双渲染目标 MRT 均在 Odin 真机通过；阶段 F 90%，总进度 47%。**

## §265 roundV17：D3D12 T12 Root Signature 1.1 静态采样器 + T13 Texture2DArray 真机 PASS；T11 ExecuteIndirect 定位 probe 参数错误（2026-12-19 08:44）

- **探针新增（`d3dtest/d3d12probe.cpp`，备份 `.bak_V16`）**：T11 `ExecuteIndirect` compute（cs_5_0 `RWStructuredBuffer<uint>` u0、numthreads(8,1,1)、256 元素、`D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH` 命令签名 ByteStride=12、UPLOAD argbuf `Dispatch(32,1,1)`、`ExecuteIndirect(1)` 后 Barrier+CopyBufferRegion 读回校验）。T12 RS1.1（`D3D12_VERSIONED_ROOT_SIGNATURE_DESC` v1_1 + `D3D12_ROOT_PARAMETER1`/`D3D12_DESCRIPTOR_RANGE1` SRV t0 PIXEL + `D3D12_STATIC_SAMPLER_DESC` point clamp s0 内嵌，`D3D12SerializeVersionedRootSignature`，PS `tex.Sample(smp,uv)*float4(0.25,0.5,0.75,1)` 校验四象限）。T13 Texture2DArray（2×2×2 RGBA8、`DepthOrArraySize=2`、UPLOAD 1024B 两片各 512B 经两次 `CopyTextureRegion` 写 subresource 0/1、SRV `TEXTURE2DARRAY` ArraySize=2、PS `uint slice=(i.pos.x<32)?0:1; return tex.Load(int4(0,0,slice,0));` 校验左白 `ffffffff`/右绿 `ff00ff00`）。
- **构建/部署**：clang-cl/lld/winsdk-arm64 编译通过（185856B md5 `8327ed18d51b744ff427456b89f942fc`）；`roundV17/000-v17.cmd` 2347B 48 行纯 CRLF md5 `31a8ce753677d22ca1f6cee62819ed6a`；`deploy_v17.sh` 校验 probe/dxgi `bf618dd5c4d4e1eca9cd418d4f6659de`/cmd、备份旧探针 `kmd_prev/d3d12probe.v16.bak`、dxgi 备份 `dxgi.v16.bak`、移除 000-v16..v3 cmd（保留 000-v17）、固定 SYSTEM hive 流程（ANGLE env/服务 Start=4/EarlyAttempts=0/ConfigFlags=1）；ESP free 28KB。08:42:17 boot AUD88 → 08:43:58 recovery dt=101s（一次成功）。
- **真机结果**：`status.txt`：ready→reg_rc=0→`t_tri_rc=0`→probe_begin→`probe_rc=1`→copy_done→dwm 1636(128,444K)/explorer 5336(228,152K) 存活→done。`probe.txt`：T1 `mismatches=0/1024`、T2 `0/1024`、T3 `0/4096`、T4 `0/4096` + Present ok、T5 `0/4096`、T6 `0/4096`、T7 `0/4096`、T8 `0/4096`、T9 `0/4096`、T10 `0/8192` 全部回归 PASS。**T12 PASS**：`D3D12SerializeVersionedRootSignature(RS1.1 static sampler) hr=00000000 size=164`、CreateRootSignature/DescriptorHeap(SRV/RTV)/PSO hr=0、tex 2×2 upload/SRV/RTV/readback 全 hr=0、Wait res=0 elapsed_ms=0 completed=13、四象限 `ffbf8040/ff000040/ff008000/ffbf0000`、`T12 mismatches=0/4096`。**T13 PASS**：D3DCompile vs 652B/ps 664B、SerializeRootSignature(SRV t0) 108B、CreateCommittedResource(tex 2x2 array x2) hr=0、upload 1024B、`CreateShaderResourceView(tex array t0, 2 slices) ok`、`CopyTextureRegion(upload->array slice0,1) ok`、Wait completed=14、`T13 sample[0,0]=ffffffff`/`[63,0]=ff00ff00`/`[0,63]=ffffffff`/`[63,63]=ff00ff00`、`T13 mismatches=0/4096`。**T11 FAIL（probe 参数错）**：D3DCompile cs 660B、RootSignature 108B、DescriptorHeap(UAV)、ComputePSO、UAV 1024B/readback/argbuf 256B `Dispatch(32,1,1)`、UAV view 全 hr=0；`CreateCommandSignature(DISPATCH stride=12) hr=80070057 (E_INVALIDARG) sig=0`。`vkd3d.log` 最后一行明确：`err:d3d12_command_signature_create: Command signature does not require root signature, root signature must be NULL.`（vkd3d-proton `libs/vkd3d/command.c:27708`：非 root 参数签名传 root_signature 必须为 NULL）。修法：probe 调 `CreateCommandSignature(&csd, nullptr, ...)`，无需改动 vkd3d。`RESULT: FAIL pass=12 fail=1`。`t_tri.txt` rc=0 `ff4080ff`；journal 3539 行 markers 1956/1955→17938/17938→31925/31925、direct 646→751→1315/fallbacks 0、flips 694/48→799/48→1363/48（copies 48 冻结）、copy_us 374426 冻结、lit_black 640/6→745/6→878/437。**结论：RS1.1 静态采样器与 Texture2DArray 真机通过；ExecuteIndirect 仅 probe 修复参数后重测；阶段 F 94%，总进度 47%。**

## §266 roundV18：D3D12 T11 ExecuteIndirect compute + T14 Texture3D Load 真机 PASS，T1–T14 全绿（`RESULT: PASS pass=14 fail=0`）（2026-12-19 08:47）

- **探针修改（`d3dtest/d3d12probe.cpp`，备份 `.bak_V17`）**：T11 将 `CreateCommandSignature(&csd, rootsig, ...)` 改为 `CreateCommandSignature(&csd, nullptr, ...)`（vkd3d-proton 对无 root 参数的 action-only 签名要求 root signature 必须为 NULL，见 §265 `vkd3d.log`）。新增 T14 Texture3D：全屏三角 VS；PS `Texture3D tex:register(t0); uint z=(i.pos.x<32)?0:1; return tex.Load(int4(0,0,z,0));`；root signature SRV t0 PIXEL；资源 `D3D12_RESOURCE_DIMENSION_TEXTURE3D` 2×2×2 RGBA8、UPLOAD 1024B（z0 像素(0,0)=`0xFFFFFFFF`、z1 偏移 512B 像素(0,0)=`0xFF00FF00`）；SRV `TEXTURE3D` MipLevels=1；单次 `CopyTextureRegion` `PLACED_FOOTPRINT` Width=2 Height=2 Depth=2 RowPitch=256 到 subresource 0；Barrier → SRV → DrawInstanced(3,1) → CopyTextureRegion 到 readback，校验左半全白 `ffffffff`/右半全绿 `ff00ff00`；信号值 15。
- **构建/部署**：clang-cl/lld/winsdk-arm64 编译通过（190976B md5 `1d2ecc6667014638c8828281ab6e0717`）；`roundV18/000-v18.cmd` 2354B 纯 CRLF md5 `66ae32a3900234ac971209fb8fbe38dc`；`deploy_v18.sh` 校验 probe/dxgi `bf618dd5c4d4e1eca9cd418d4f6659de`/cmd、旧探针备份 `kmd_prev/d3d12probe.v17.bak`、旧 dxgi 备份 `dxgi.v17.bak`、移除 000-v17..v3 cmd（保留 000-v18）、固定 SYSTEM hive 流程（ANGLE env/服务 Start=4/EarlyAttempts=0/ConfigFlags=1）；ESP free 28KB。08:45:27 boot AUD88 → 08:47:10 recovery dt=103s（一次成功）。
- **真机结果**：`status.txt`：ready→reg_rc=0→`t_tri_rc=0`→probe_begin→`probe_rc=0`→copy_done→dwm 1716(127,200K)/explorer 5248(231,636K) 存活→done。`probe.txt`：T1–T10 回归 PASS；**T11 PASS**：D3DCompile cs 660B、SerializeRootSignature 108B、CreateRootSignature/DescriptorHeap(UAV)/ComputePSO/UAV 1024B/readback/argbuf 256B `Dispatch(32,1,1)`/UAV view 全 hr=0，`CreateCommandSignature(DISPATCH stride=12) hr=0 sig=000001DD48863E60`、alloc/list Reset hr=0、`ExecuteIndirect(1) ok`、`CopyBufferRegion(uav->readback) ok`、Wait res=0 elapsed_ms=0 completed=12、`sample[0..3]=a5a55a5a/a5a55a59/a5a55a5c/a5a55a53`、`T11 mismatches=0/256`；T12/T13 回归 PASS；**T14 PASS**：D3DCompile vs 652B/ps 664B、SerializeRootSignature(SRV t0) 108B、CreateRootSignature/DescriptorHeap(SRV/RTV)/CreateGraphicsPipelineState(tex3d) hr=0、`CreateCommittedResource(tex3d 2x2x2)` hr=0、tex upload 1024B Map hr=0、`CreateShaderResourceView(tex3d t0) ok`、rtv/readback hr=0、alloc/list Reset hr=0、`CopyTextureRegion(upload Depth=2 -> tex3d) ok`、DrawInstanced(3,1) ok、CopyTextureRegion(rtv->readback) ok、Close hr=0、Wait res=0 elapsed_ms=0 completed=15、四角 `sample[0,0]=ffffffff`/`[63,0]=ff00ff00`/`[0,63]=ffffffff`/`[63,63]=ff00ff00`、`T14 mismatches=0/4096`；**`RESULT: PASS pass=14 fail=0`、probe_rc=0**。`t_tri.txt` rc=0 pixel `ff4080ff`；`vkd3d.log` pipeline cache existing 7 + new 3、dxgi swapchain 正常（Got 3 images + 无害 user index 1 warn）；`dxvk_dxgi.log` 同前（Turnip Adreno 660）。journal 3496 行：markers 1963/1963→17933/17932→31903/31902、direct 653→875→1543/fallbacks 0、flips 701/48→923/48→1591/48（copies 48 冻结）、copy_us 399806 冻结、lit_black 646/7→868/7→941/602。**结论：ExecuteIndirect compute 与 Texture3D 真机全部通过，D3D12 探针 T1–T14 全绿；阶段 F 98%，总进度 48%。**

## §267 roundH36/V19/V20：H36 UMD 实现 DX11 `DispatchIndirect`（硬件 CP_EXEC_CS_INDIRECT），d3d11probe T18 PASS 18/18；V19 探针被 DXVK dxgi 劫持定位、V20 隔离目录真机全绿（2026-12-19 08:53）

- **源码改动（`/private/tmp/mesa/src/gallium/frontends/d3d10umd/`，备份 `Device.cpp.bak_H35`、`d3dtest/d3d11probe.cpp.bak_H34`）**：`Device.cpp` 新增 `TopazLaunchGrid(hDevice, gx,gy,gz, struct pipe_resource *indirect, UINT indirect_offset)`（填 `pipe_grid_info.indirect/indirect_offset`，其余 work_dim/grid/block/last_block 同原 Dispatch）；`Dispatch11` 改调 `TopazLaunchGrid(...,NULL,0)`；`DispatchIndirect11` 由 stub 改为 `CastResource(hBufferForArgs)` 取 `res->resource`（校验 buffer 与 4 字节对齐）并调 `TopazLaunchGrid(..., res->resource, AlignedByteOffsetForArgs)`。freedreno fd6 `fd6_launch_grid` 对 `info->indirect` 发 `CP_EXEC_CS_INDIRECT` 硬件包（reloc 到 args buffer + offset），`fd_launch_grid` 自动 `resource_read(batch, info->indirect)` 保序。`d3d11probe.cpp` 新增 T18 `dispatch_indirect`：`RWStructuredBuffer<uint> outb:u0`、cs_5_0 `numthreads(4,1,1)`、`outb[id.x]=id.x*7u+3u`；`CreateBuffer` `D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS` 32B（初值前 16B 为 999 垃圾、偏移 16B 处 `{4,1,1,0}`）；`CSSetShader/CSSetUnorderedAccessViews` + `ctx->DispatchIndirect(argbuf, 16)`，staging 回读 16 槽校验 `3,10,…,108`。
- **构建/签名**：`mesa-build/build-d3d10-19` 与 `build-d3d10-ec` ninja 仅重编 `Device.cpp`→`libd3d10umd.a` 通过；`out/umdtest/roundH36/link_h36.py`（由 link_h35.py 复制改 OUT_DIR）链接 ARM64X unsigned 16578560B；`osslsigncode sign -certs pki/chain.pem -key pki/leaf.key -h sha256 -n "odin bringup"` Succeeded → `out/umdtest/roundH36/q2qa660umd.dll` 16582096B md5 `4d8e6bb629170f4fe956c8a5f4625320`；d3d11probe clang-cl/lld 编译 202752B md5 `4ce21e17aca1c0ced0166e2ae3554695`。
- **V19（08:49:01 boot AUD88 → 08:50:54 recovery dt=113s，中间轮）**：`roundV19/000-v19.cmd` `a4cd8bfadb1723abec16964afc4baf99`（2816B 纯 CRLF 57 行）；deploy 校验 H35→H36 UMD 替换（旧 H35 备份 `kmd_prev/q2qa660umd.h35.bak`）、d3d11probe 放到 `C:\woa-diag\d12\`（与 DXVK `dxgi.dll`/`d3d12.dll` 同目录）。真机：`t_tri_rc=0`、D3D12 `probe_rc=0` `RESULT: PASS pass=14 fail=0`，但 `probe_d3d11_rc=-1073741819`（0xC0000005），`probe_d3d11.txt`：`adapter selected` 后 `EXCEPTION c0000005 at d3d11.dll+0xac70`（栈 d3d11.dll+0xac70/0xaab0/0xe9e8/0x8310/…）——因 exe 所在目录的 DXVK dxgi.dll 被 d3d11.dll 优先加载所致，非 UMD 问题；dwm 1712/explorer 5380 存活；journal 3603 行 markers 1950/1950→31929/31928、direct 537→726→1221/fallbacks 0、flips 591/54→780/54→1275/54。
- **V20（08:51:18 boot AUD88 → 08:52:52 recovery dt=94s，最终轮）**：`roundV20/000-v20.cmd` `4279e2f9e46ffaf9f426db68945d6840`（2809B 纯 CRLF 57 行）将 d3d11probe 改到隔离目录 `C:\woa-diag\d11\d3d11probe.exe`（无 dxgi.dll），不重刷 UMD（校验仍为 H36 `4d8e…`）；`deploy_v20.sh` 其余固定流程（SYSTEM hive ANGLE env/服务 Start=4/EarlyAttempts=0/ConfigFlags=1，umount+fsck.fat+仅 fastboot boot AUD88）。`status.txt`：ready→reg_rc=0→`t_tri_rc=0`→`d3d11_begin`→`probe_d3d11_rc=0`→`probe_rc=0`→copy_done→dwm 1552(129,024K)/explorer 5340(222,876K) 存活→done。`probe_d3d11.txt`：T1–T17 回归全 PASS（T12 `CreateComputeShader(T18)` 前各测试无 FAIL）；**T18** D3DCompile cs 640B、CreateComputeShader hr=0、`CreateBuffer(T18 args DRAWINDIRECT_ARGS 32B) hr=0`、out 64B/UAV/stg 全 hr=0、`out: 3 10 17 24 31 38 45 52 59 66 73 80 87 94 101 108`、`T18 mismatches=0/16` → **`pass=18 fail=0`、`RESULT: PASS`**；`probe.txt` D3D12 T1–T14 回归 `RESULT: PASS pass=14 fail=0`。`umd-*.log` 确认 H36 生效：`DispatchIndirect: grid=0x0x0 block=4x1x1 indirect=00000241B37E5D50 off=16 handle=00000241B386CF60`（其他 T12–T17 `Dispatch: … indirect=0 off=0`）。journal 3523 行：markers 1950/1950→13939/13938→23941/23941、direct 474→580→951/fallbacks 0、flips 528/54→634/54→1005/54（copies 54 冻结）、copy_us 481943 冻结、lit_black 468/6→574/6→731/220。**结论：DX11 DispatchIndirect 硬件间接分派真机通过，d3d11probe 18/18 PASS，D3D12 探针 T1–T14 回归 PASS；阶段 C 45%，总进度 49%。**

## §268 roundV21/V22：手工 DXBC T19 验证 DX11 `UADDC`/`USUBB`/`SWAPC`（checksum 定位 + 真机 19/19 PASS）（2026-12-19 13:42）

- **目的**：`ShaderTGSI.c` 已实现 SM5 整数进位/借位/条件交换三条 opcode（`UADDC` 0x84、`USUBB` 0x85、`SWAPC` 0x8e）但 FXC 在 SM5.0 不生成 uint64 加/减/比较，从未真机验证；本轮在 `d3d11probe.cpp` 新增 T19，用 `/private/tmp/gen_t19_dxbc.py` 直接拼装 cs_5_0 SHEX tokens 并复用 `roundH34/out/win_topaz/dxbc_25_cs_cs_5_0.bin` 的容器（RDEF/ISGN/OSGN/STAT）生成 `d3dtest/t19_shader.inc`（`k_t19_dxbc[1348]` + `k_t19_exp[32]`）。着色器：`dcl_uav_structured u0,4`、`dcl_temps 16`、`dcl_thread_group 4,1,1`、`a = did.x*0x40000000`、`b = did.x+0x80000000`、`uaddc r2,r3,r0,r1`、`usubb r4,r5,r0,r1`、`swapc r6,r7,did.x,r0,r1`、链式 `uaddc r8,r9,0xffffffff,r3` 与 `usubb r10,r11,0,r5`（验证 dst1 carry/borrow 可作后续源）、8×(imad idx + `store_structured u0, idx, 0, value`)、`ret`（共 209 token），每线程 8 dword、共 32 dword。
- **V21（13:37:03 boot AUD88 → 13:38:52 recovery dt=109s）**：probe `de7d4ea2f29c60e04f95c4df3f13cfef`（206336B），`000-v21.cmd` `f40114ff5f91e34f3eaa99c057991b51`（2820B 纯 CRLF）；T1–T18 回归 PASS，T19 `D3DDisassemble hr=80004005 size=0`、`CreateComputeShader(T19) hr=80070057`（d3d11.dll 内校验失败，UMD 未收到 CreateComputeShader）。定位：容器 offset 4..20 的 checksum 被我填 0；Windows 运行时校验微软定制 DXBC MD5（非标准 MD5：payload 从 offset 20 起，长度位前置/尾部含 `(num_bits>>2)|1` 变体）。从本地 `/private/tmp/vkd3d-proton/libs/vkd3d-shader/checksum.c` 读出算法并在生成器中实现，先对模板验证得到 `f60e5854…` 与模板存储值一致。
- **V22（13:39:43 boot AUD88 → 13:41:24 recovery dt=101s，最终轮）**：probe `e3433c054e1e2ddd5baee9cd9cfd1eb4`（206336B），`000-v22.cmd` `fb3258c73d03da4c41f5a024a83cb2ca`（2832B 纯 CRLF），UMD 维持 H36 `4d8e…`，d3d11probe 部署于 `C:\woa-diag\d11\d3d11probe.exe`（隔离目录），`deploy_v22.sh` 先删 `000-v21.cmd` 再拷 `000-v22.cmd`。`status.txt`：ready→reg_rc=0→`t_tri_rc=0`→`probe_d3d11_rc=0`→`probe_rc=0`→dwm 1672(127,108K)/explorer 5360(220,900K) 存活→done。`probe_d3d11.txt`：T1–T18 回归 PASS；**T19** `D3DDisassemble(T19) hr=00000000 size=1879`，反汇编确认 `uaddc r2.x, r3.x, r0.x, r1.x` / `usubb r4.x, r5.x, r0.x, r1.x` / `swapc r6.x, r7.x, vThreadID.x, r0.x, r1.x` / 链式 `uaddc r8.x, r9.x, l(-1), r3.x` / `usubb r10.x, r11.x, l(0), r5.x` / 8 组 `imad + store_structured`；`CreateComputeShader(T19) hr=00000000`（UMD 日志 `CreateComputeShader(CS): tok0=0x00050050 len=209 tokens=… group=4x1x1 shared=0`）；输出：t0 `sum=80000000 c=0 diff=80000000 b=1 swap=(00000000,80000000) chain=ffffffff/ffffffff`；t1 `c0000001 c=0 bfffffff b=1 swap=(80000001,40000000) chain=ffffffff/ffffffff`；t2 `00000002 c=1 fffffffe b=1 swap=(80000002,80000000) chain=00000000/ffffffff`；t3 `40000003 c=1 3ffffffd b=0 swap=(80000003,c0000000) chain=00000000/00000000`；**`T19 mismatches=0/32` → PASS**；**`pass=19 fail=0`、`RESULT: PASS`**。`probe.txt` D3D12 T1–T14 回归 `RESULT: PASS pass=14 fail=0`；`t_tri.txt` `ff4080ff` rc=0。journal 3494 行：markers 1949/1949→15917/15917→29914/29914、direct 552→697→930/fallbacks 0、flips 605/53→750/53→983/53（copies 53 冻结）、copy_us 422375 冻结、lit_black 546/6→691/6→838/92。**结论：DX11 三个 SM5 整数 opcode（UADDC/USUBB/SWAPC）含双目标 dst1 链式使用均真机正确，d3d11probe 19/19 PASS，D3D12 探针 T1–T14 回归 PASS；阶段 C 50%，总进度 50%。**

## §269 roundB3：按用户要求不自动关机，留置 Windows 桌面供手动下载原神（2026-12-19 13:44）

- 用户 13:43：“这次别自动关机了吧，我先下好原神”。在 TWRP（V22 后）部署 `out/umdtest/roundB3/000-b3.cmd`（436B，md5 `9f91cd55361a99b8cc4c9760da2485d2`，纯 CRLF）：`mountvol S: /s` → 写 `S:\\B3\\status.txt`（boot_start / game 目录列表 / ready_for_manual_use）→ `exit /b 0`；**无 ping watchdog、无 `shutdown /r`**，不会自动重启/关机。
- `deploy_b3.sh` 固定流程：校验 UMD H36 `4d8e6bb629170f4fe956c8a5f4625320`、KMD V6b `85897c072bb8a44e64ef6ca7d76ba337`、VK `207b23526713be218599376c999011e2`、c4b4 备份、H15 备份均一致；清空 `/mnt/esp/OdinQueue/*.cmd` 后放入 `000-b3.cmd`（ESP free 28KB）；pull+修 SYSTEM hive（Angle env、服务 Start=4、EarlyAttempts=0、ConfigFlags=1、清 SoftwareDistribution/Download）；umount + fsck.fat ESP；13:43:45 `fastboot -s ODIN_SERIAL_PLACEHOLDER set_active a` + `fastboot boot out/umdtest/roundAUD99/uefi-odin-woa-AUD88.img` OKAY（未 flash）；未启动任何会在设备端重启/关机的任务。设备已进入 Windows，adb 列表为空（正常，Windows 无 adbd）。阶段 B 维持 25%（B2 用户手动下载），阶段 C 50%，阶段 F 98%，总进度 50%。

## §270 VEN1 准备：SM8350 Venus（iris/VPU2，PAS 9）KMD 硬解 bring-up 探针编写+签名，roundVEN1+B4 部署包就绪（2026-12-19 14:08）

- 背景：13:47 用户反馈播放视频卡（已定位 `C:\ProgramData\topaz\umd.log.enable` 一直存在，UMD 同步写 NTFS 日志）；13:49 问为何无硬件解码；13:51 要求“麻烦你想法搞定硬解”。本会话：总结/核对 Linux iris/venus/videocc/clk 与 qcdxkm 反汇编（PAS GUID `a5fa4c42-185d-48e8-bf69-50ceaa8e0d82`、PasId 9、`0x9c41241c` load + `0x9c412410` 4B auth/reset、`qcvss8350.mbn`、GPU0 `_CRS` 含 0xaa00000/1MB 与 GSIV 206）。
- KMD 新增 `kmd/q2qa660/q2q_venus_probe.inc`（~467 行自包含）：`venus_probe_once()` 仅在 `gpu_bo_after_fw_init()` 末尾执行一次：① `venus_pil_load_authreset()` 打开 `\??\C:\Windows\System32\drivers\qcvss8350.mbn`、记 `venus_fw_open/size/header`，ExAllocatePool2 非分页 `VenusPil`，新开 `\??\PIL`，填 `Q2Q_PIL_LOAD{GUID VenPasGuid, PasId=9, Path}` 发 `0x9c41241c`（8B out），成功且输出非 0 后同 handle 发 `0x9c412410`（4B in/out），retained handle 不关；② `MmMapIoSpaceEx` 映射 GCC 0x128000(0x1000)、VIDEOCC 0xabf0000(0x10000)、Venus 0xaa00000(0x100000)（PAGE_READWRITE|PAGE_NOCACHE，保持映射）；记录 `venus_raw_*`（gcc axi0、mvs0c/mvs0 gdsc、mvs0c/mvs0 clk、mvs0 src cmd/cfg、div/div2）；按 iris_vpu2 顺序：MVS0C_GDSC(0xbf8) on（清 bit0→poll bit31≤2000us→置 bit11）→ GCC AXI0 ARES(0x128010 bit2) 400us → MVS0C_CLK ARES(0xc34 bit2) 400us → `venus_pll0_enable`(video_pll0 0x42c，Lucid/Trion 5LPE 布局：L=0x25、CAL_L=0x44、ALPHA=0x8000、CONFIG_CTL=0x20485699、U=0x2261、U1=0x2a9a699c、USER_CTL_U=0x805、TEST_CTL_U1=0x01800000；MODE 置 bit23 PLL_UPDATE_BYPASS，OUTCTRL off→STANDBY→RESET_N→RUN→poll LOCK_DET bit31≤2000us→USER_CTL\|0x7→OUTCTRL on；已使能则跳过) → `venus_rcg0_enable`(mvs0_clk_src 0xb94：CMD_ROOT_EN bit1→等 bit31=0→CFG 清 0x0010301f 后置 0x101(src_sel=1,div=1)→CMD_UPDATE bit0 等清→清 ROOT_EN) → GCC 0x128010 bit0=1 → MVS0C_CLK(0xc34) bit0=1 并 poll CLK_OFF/FSM≤1000us → MVS0_GDSC(0xd18) on → MVS0_CLK(0xd34) bit0=1 → wrapper preset 0xb0088=0、WRAPPER_INTR_MASK(0xb0010)&=~0xC；③ 回读 wrapper 0x00/0x04/0x08/0x0c/0x78/0x80/0x88、CPU CTRL_STATUS(0xa004c)、H2X 0xa0148、IC_SOFTINT 0xa0150、TZ 0xc0010/0xc0014、AON 0xe0000/0xe0004/0xe002c/0xe0030。全部经 `trace_val` 同步写+flush journal，poll 均有界；探针返回值只记 `venus_probe_return`，不影响 GPU 初始化。
- 修改 `kmd/q2qa660/q2q_gpu_bo_pnp_main.c.inc`：第 38 行后 `#include "q2q_venus_probe.inc"`；`gpu_bo_after_fw_init()` 末尾（`gpu_ifr_observer_return` 后）调用 `venus_probe_once()`。
- 构建：WDK `/private/tmp/wdk-arm64/c/Include/10.0.26100.0`、SDK `/private/tmp/winsdk-arm64/sdk/include`、LIBS `/private/tmp/wdk-arm64/c/Lib/10.0.26100.0/km/ARM64`、PATH 优先 `/usr/bin`（Apple clang）运行 `build_clang.sh`：errors=0，`out/Q2qA660Pnp.sys` 528384B md5 `7fbaec86703e4395c7df348bf1e78995`，`.text=0x4e25c`、`.rdata=0x31698`、PAGE=0x1cc；二进制含 UTF-16 `\??\C:\Windows\System32\drivers\qcvss8350.mbn` 与 `venus_probe_begin`。`osslsigncode` 签名 `out/Q2qA660Pnp.v7.signed.sys` 531920B md5 `2970e4da08d3c8e825505ea725c2fcdc`（verify digest 一致，Subject CN=Odin Bringup Code Signing / Issuer Odin Bringup Root CA）；复制到 `out/umdtest/roundVEN1/Q2qA660Pnp.v7.signed.sys`。
- `out/umdtest/roundVEN1/`：`000-ven1.cmd`（343B 纯 CRLF md5 `033b5b5392eeb572de81fefd0be3f93f`，仅 `mountvol S: /s`→`S:\VEN1\status.txt`→`exit /b 0`，无 watchdog/无 shutdown）；`deploy_ven1.sh`（zsh -n 通过：ADB_OK 守卫；校验 UMD H36 `4d8e…`/KMD v6b `85897c…`/VK `207b23…`/H15 `526f…`/c4b4 `c4b4a5…`；备份当前 KMD 为 `kmd_prev/Q2qA660Pnp.sys.v6b.bak`；push KMD+`qcvss8350.mbn`(2031604B md5 `83287c5adc6a1b0337f41f448ca95b3c`)+cmd 并校验设备端 md5；删除 `C:\ProgramData\topaz\umd.log.enable/umd.tgsi/umd-*.log/dxbc_*.bin` 并校验 ABSENT（合并 B4 修复）；建 `C:\q2q-session`；清 `/mnt/esp/OdinQueue/*.cmd` 换 `000-ven1.cmd` 校验 md5/ESP free；固定 SYSTEM hive 流程 `.ven1pre/.ven1fixed`；umount+`fsck.fat -a` ESP；`fastboot set_active a`+`boot AUD88` 留置 Windows，不关机）；`pull_ven1.sh`（zsh -n 通过：拉 entry.jsonl/entry-prev.jsonl、`S:\VEN1\status.txt`、d12out/d11、md5 检查并 grep `venus_`）。
- 设备状态：`adb devices -l`、`fastboot devices` 均空（Windows 无 adbd，或设备未连接），本会话未执行部署/未重启设备；B4 清理合并进 deploy_ven1.sh，待设备回 TWRP 时运行 `./out/umdtest/roundVEN1/deploy_ven1.sh` 即可。风险提示：PLL/RCG 写入布局基于 mainline Lucid/Trion alias（先记录 raw 值），Venus 掉电域 MMIO 读若总线 hang 属探针风险；尚未做 SMMU（ACPI QCOM1A09 / SID 0x2100）、HFI queue/SYS_INIT、H.264/HEVC 会话及用户态 D3D11 Video/MFT，**硬件视频解码未完成**；进度文档维持阶段 B 25%、C 50%、F 98%、总进度 50%（49.7%）。

## §271 roundG1 原神启动失败日志定位 + H37（UMD 默认开 D3D11 FL11_0 / KMD v7 Venus 探针安全门）+ roundH37 部署 boot（2026-12-19 15:55）

- 背景：用户 15:46 告知原神装好、首次启动未成功，要求看日志顺带推进待部署项（VEN1 硬解探针 / B4 日志清理）。设备经用户重启至 TWRP 后 `adb restart-server`，`ODIN_SERIAL_PLACEHOLDER recovery` 可见。
- **roundG1 日志拉取**：`out/umdtest/roundG1/pull_genshin_logs.sh`（日志 `pull_genshin_logs.log`）拉取到 `out/umdtest/roundG1/out/{journal,diag,genshin,mihoyo,topaz,wer}`；当时设备端 UMD H36 `4d8e6bb629170f4fe956c8a5f4625320`、KMD v6b `85897c072bb8a44e64ef6ca7d76ba337`、SYSTEM `3e4aed8fc32d01f7b80f8f14a34208e5` 校验一致。
- **原神失败根因**：
  - `out/mihoyo/.../miHoYo/原神/output_log.txt`：15:46:00.499 启动，Unity 2017.4.30f1；`Direct3D: Version: Direct3D 11.0 [level 10.0]`，Renderer `Surface Duo 2 Adreno(TM) 660 GPU (ID=0x36334131)`，VRAM 1024MB；15:46:11.352 起大量 `D3D shader create error for vertex shader [0x80070057]` / `pixel shader [0x80070057]`（Hidden/InternalClear、Hidden/Internal-GUITexture、Hidden/BlitCopy 等）→ `ShaderProgram is unsupported` → 15:46:11.5 `**** Crash! ****`（stack walk 失败 `<Missing stacktrace information>`）。
  - `upload_err.log`：upload_crash 因 `info.txt` 缺失失败；`Temp/mihoyocrash_*` 为空。
  - `out/topaz/umd-9288.log`（pid 9288 = YuanShen.exe，mtime 07:46:11.528 UTC 与崩溃对应）：`GetSupportedVersions d3d11=0 count=3`（仅 3 个 D3D10 DDI）、`CreateDevice ifc=0xa0009 flags=0x0 flvl=0`、`CreateDevice ok d3d11=0`（D3D10_0_7 DDI → D3D11 runtime FL10_0），5162 行/244 条 CreateResource/`DXGI Present #1/#2`，**0 条 CreateVertexShader/PixelShader DDI** → SM5 DXBC 被 `d3d11.dll` 在调用 UMD 前以 E_INVALIDARG 拒（与 H16 记录 `vs_5_0 CreateShader=E_INVALIDARG、vs_4_0 OK` 一致）。同轮新日志 11108/1736/5320/6276/6552/7268/7728 为 CEF/桌面进程（ifc 0xa0009 D3D10，`CreateVertexShader tok0=0x00010040`=vs_4_0 成功）。
  - 设备上 `C:\topaz\umd.enable`（0B）存在；`C:\ProgramData\topaz\umd.log.enable`（0B）仍存在（`umd-1680.log` 44MB=dwm）；旧 `qcvss8350.mbn` 不在 drivers。
  - 结论：D3D11 DDI/FL11_0 由 `TOPAZ_D3D11=1` 门控，仅探针 cmd 设置；正常桌面环境/SYSTEM hive Environment 无 TOPAZ_D3D11 → UMD 只报 D3D10 DDI → Unity 得 FL10_0 → SM5 着色器被 d3d11.dll 拒收（非着色器翻译错误；UMD 未收到任何 SM5 着色器）。
- **UMD H37**：修改 `/private/tmp/mesa/src/gallium/frontends/d3d10umd/Adapter.cpp`（备份 `Adapter.cpp.bak_H36`）：`TopazD3D11Enabled()` 改为 `TOPAZ_D3D11=0`→false、`=1`→true，否则默认 true，但 `GetModuleFileNameA(NULL)` basename 为 `dwm.exe`/`explorer.exe` 时返回 false（保持已验证 D3D10 路径）。仅重编 `Adapter.cpp`（NAT `mesa-build/build-d3d10-19` + EC `mesa-build/build-d3d10-ec` `libd3d10umd.a`，2/2 OK）；`out/umdtest/roundH37/link_h37.py`（lkd-link `/MACHINE:ARM64X`，`LINK_EXIT 0`，unsigned 16578560B）；`osslsigncode sign -certs pki/chain.pem -key pki/leaf.key -h sha256 -n "odin bringup"` → **`out/umdtest/roundH37/q2qa660umd.dll` 16582096B md5 `ee8ba70f09757f891c89cb2b035e7217`**（verify digest 一致；二进制含 `dwm.exe`/`explorer.exe`/`TOPAZ_D3D11`）。
- **KMD v7 安全门重签**：`kmd/q2qa660/q2q_venus_probe.inc`（LF）：`venus_rcg0_enable` CMD_UPDATE 轮询超时返回 `STATUS_TIMEOUT`；`venus_probe_once` 在 MVS0C_GDSC 失败→`venus_abort_venus_mmio_gdsc`、PLL0 失败→`venus_abort_venus_mmio_pll0`、RCG0 失败→`venus_abort_venus_mmio_rcg0`、MVS0C 时钟使能后若 `0xc34` bit31 CLK_OFF 仍置位→`venus_abort_venus_mmio_clkoff`（避免未上电/未时钟域访问 Venus MMIO 挂死）→全部 `goto done`。Apple clang（WDK `/private/tmp/wdk-arm64/c/Include/10.0.26100.0`、SDK `/private/tmp/winsdk-arm64/sdk/include`、LIBS `/private/tmp/wdk-arm64/c/Lib/10.0.26100.0/km/ARM64`，`PATH=/usr/bin:/bin:/opt/homebrew/bin ./build_clang.sh`）errors=0，`out/Q2qA660Pnp.sys` 528384B md5 `b9bcfc0f2e1376db1882458735d24bc7`，`.text=0x4e2fc`、`.rdata=0x316b8`、PAGE=0x1cc；`osslsigncode sign ... -n "Q2qA660Pnp v7 venus"` → **`kmd/q2qa660/out/Q2qA660Pnp.v7.signed.sys` 531920B md5 `3e44696dfa9a6299faf8bf4beacebce8`**（verify digest 一致）；复制到 `out/umdtest/roundH37/` 和 `out/umdtest/roundVEN1/`（覆盖旧 `2970e4da` 版本）；`qcvss8350.mbn` 2031604B md5 `83287c5adc6a1b0337f41f448ca95b3c`。
- **roundH37 部署**：`out/umdtest/roundH37/000-h37.cmd`（1270B 纯 CRLF md5 `2d3f09dc9f73dda3b79a929721b741b3`，**无 watchdog/无 shutdown**：`mountvol S: /s`→建 `C:\woa-diag\h37`/写 status→等 dwm+explorer ≤60s（30×2s）→删 `umd.tgsi`→`set TOPAZ_D3D11=`/`set TOPAZGPU_ENABLE=1`→跑 `C:\woa-diag\d11\d3d11probe.exe` 输出 `probe_d3d11.txt`（验证默认开启 FL11_0）→`start "" /b cmd.exe /c C:\woa-diag\h37\run_yuan.cmd`）；`run_yuan.cmd`（324B md5 `6ea5436f88b49cba64945cfa019b11e8`：cd `C:\Program Files\miHoYo Launcher\games\Genshin Impact Game` 运行 `YuanShen.exe`，rc+tasklist 追加 `status.txt`）。`deploy_h37.sh`（`zsh -n` 通过，日志 `deploy_h37.log`）：校验旧哈希（UMD H36 `4d8e…`/KMD v6b `85897c…`/VK `207b23…`/H15 `526f…`/c4b4 `c4b4a5…`）；备份 `kmd_prev/Q2qA660Pnp.sys.v6b.bak`（`85897c…`）与 `kmd_prev/q2qa660umd.h36.bak`（`4d8e…`）；部署新 UMD/KMD/`qcvss8350.mbn` 到 `System32`/`drivers` 并校验设备端 md5 一致；删除旧 `C:\ProgramData\topaz\umd-*.log/dxbc_*.bin/umd.tgsi`，**保留 `umd.log.enable`（B4 清理延后到验证后）**；推 `run_yuan.cmd`；ESP `/mnt/esp/OdinQueue/*.cmd` 换 `000-h37.cmd`（ESP free 12KB，保留 `cats`/2 cer）；固定 SYSTEM hive 流程 `/private/tmp/SYSTEM.h37fixed`（ANGLE env、服务 Start=4、EarlyAttempts=0、ConfigFlags=1、清 SoftwareDistribution/Download）；umount + `fsck.fat -a` ESP；**15:53:24 `fastboot set_active a` + `fastboot boot out/umdtest/roundAUD99/uefi-odin-woa-AUD88.img` OKAY（仅 boot 不 flash，无自动关机）**。部署结束后 `adb`/`fastboot` 均空（设备留在 Windows 自动测 d3d11probe 1 次 + 启动 YuanShen 1 次）。
- **待验证**：用户回 TWRP 后运行 `out/umdtest/roundH37/pull_h37.sh`（`zsh -n` 已检查）：`probe_d3d11.txt` 应 `got_fl=0xb000`/`pass=19 fail=0`；新 `topaz/umd-*.log` 中原神进程应 `GetSupportedVersions d3d11=1 count=5`、D3D11 `CreateDevice`（非 0xa0009）、`CreateVertexShader/PixelShader` SM5 tok（`0x00010050/0x00000050`）是否送达 UMD 及后续 translate/unknown opcode 报错；`output_log.txt` 是否 level 11.0、shader create error/crash 是否消失；journal `venus_*` 行（KMD v7 安全门与探针阶段）；KMD/UMD 设备端 md5 `ee8ba7…`/`3e4469…`、`qcvss8350.mbn` 存在、dwm/explorer 存活。若因 SM5 opcode 缺失失败，按 UMD 日志补 ShaderParse/ShaderTGSI 后建 H38；若 Venus 导致异常，按最后 `venus_*` 阶段修正或回退 `kmd_prev/Q2qA660Pnp.sys.v6b.bak`。**硬件视频解码全链路（SMMU/qcSMMU、HFI queue/SYS_INIT、H.264/HEVC 会话、D3D11 Video/MFE）仍未完成；原神未验证通过；DX12 仍 98%。**


## §272 roundH37 真机结果 + H38（typed texture UAV / SRV buffer t16..t22 / BUFINFO）真机 21 PASS / 2 FAIL（2026-12-19 15:56–17:10）

- **roundH37 真机**（结果 `out/umdtest/roundH37/out/`）：`probe_d3d11.txt`：`TOPAZ_D3D11=(unset)`、`D3D11CreateDevice(11_0) hr=0 got_fl=0xb000`，T1–T19 全 PASS（`pass=19 fail=0 / RESULT: PASS`，验证 H37 默认 FL11_0 生效）。原神 `output_log.txt`：`Version: Direct3D 11.0 [level 11.0], Discrete GPU`、`create job queue 7`、`GameManager Awake/Start/InitGame`、`GameManager ShowLogo`、`LogoPageContext SetupView - NowTimestamp` 后 `**** Crash! ****`（stack walk `<Missing stacktrace information>`）。UMD `umd-8180.log`：`GetSupportedVersions d3d11=1 count=5`、`CreateDevice ifc=0xb000b flags=0x14 flvl=2`、`CreateDevice ok d3d11=1`；大量 `CreateComputeShader(CS): translate failed tok0=0x00050050 len=... -> E_OUTOFMEMORY`（SetError 0x8007000e in TopazCreateComputeShader:986），部分 CS/VS/PS 成功创建，末尾持续 `ResourceCopyRegion` 2400×1080（fmt 53/163）与 `QueryGetData`。
- **UMD H38**（`out/umdtest/roundH38/`，md5 `fc62c5765a00693be798dff6990f5fd6` 16598992B）：新增 typed texture UAV（2D/3D/2DArray/1DArray，image load/store）、SRV buffer 槽 t16..t22、BUFINFO 初版（仅读 count，未读 stride），并扩展 CUAV/Clear/Copy/GetCaps。
- **roundH38 真机结果**（结果 `out/umdtest/roundH38/out/`）：`probe_d3d11.txt` `pass=21 fail=2`；**T20 FAIL**：`CreateComputeShader(T20) hr=80070057`（UMD 日志 `GetCaps SHADER caps=0x2`，未声明 `TYPED_UAV_LOAD_ADDITIONAL_FORMATS`/typed UAV caps，runtime 在调用 UMD 前拒收含 RGBA8/RGBA16F typed UAV 的 shader）；**T23 FAIL**：`MISMATCH T23[0] exp=300 got=32`（BUFINFO 仅读 count 且 probe staging 64B 与 1200B buffer 不一致，未覆盖完整 buffer；原因为 H38 BUFINFO 返回 32 而非 300）；T21/T22 等其余 21 项 PASS。原神 `umd-8096.log`：`GetSupportedVersions d3d11=1 count=5`、`CreateDevice ok d3d11=1`、`create job queue 7` 后 0xC0000005，UMD 日志末尾 5381 行 `unknown TGSI opcode: SWITCH (result 0)`（ttn 不支持 DXBC SWITCH/CASE/DEFAULT/ENDSWITCH，翻译结果空指针导致访问冲突崩溃）。

## §273 roundH39：DXBC SWITCH 降级 + BUFINFO count/stride meta + typed UAV caps；probe T20-T24；构建/签名/部署 boot（2026-12-19 17:11–17:17，真机结果待拉）

- **Mesa 源修改**（备份均 `.bak_H39`）：① `ShaderTGSI.c`：新增 `SHADER_MAX_CTRL_SCOPES 32`/`Shader_ctrl_scope{kind,saw_continue,selector,active,any,cond,case_open}`/`ctrl_scopes`/`sw_continue`；`shader_push_ctrl_scope`、`shader_emit_continue`（顶层为 SWITCH 时 `MOV sw_continue,1; BRK; saw_continue=true`，否则 `CONT`）；显式处理 `LOOP`/`ENDLOOP`/`CONTINUE`；`SWITCH` 建 selector/active/any/cond 临时并预扫描同层 CASE 值 `USEQ+OR` 到 `any`，发 `BGNLOOP` + `UIF(active)`；`CASE` 关前一 `UIF`、`active|=eq(sel,val)`、`UIF(active)`；`DEFAULT` 用 `any==0` 置 `active`；`ENDSWITCH` 关 `UIF`、`BRK`、`ENDLOOP` 并在 `saw_continue` 时向父 SWITCH 发 `UIF(sw_continue){BRK}` 或向父 LOOP 发 `UIF{ MOV sw_continue,0; CONT }`；combined `CONTINUEC` 走 `shader_emit_continue`；`BUFINFO` 改为按 dst write mask 从 `TOPAZ_UAV_META_SLOT(31)` 的 meta SSBO 读 `8*idx`(count)/`8*idx+4`(stride) 到两个 X temp，分别 `MOV` 到 dst.X/Y，Z/W 写 0（仍要求 UAV 0..7 非 image）。② `State.h`：`Device::cs_uav_counts[]` → `UINT cs_uav_meta[TOPAZ_UAV_SLOT_LIMIT*2]`（每槽 `[count,stride]`，共 64B）。③ `Device.cpp`：`CsSetUnorderedAccessViews11` 清零/填 `cs_uav_meta[slot*2+0]=elem_count`、`[slot*2+1]=stride`，`uav_meta_buf` 大小 `sizeof(cs_uav_meta)`（64B）并零初始化，`buffer_subdata`+`set_shader_buffers(COMPUTE, slot31)`；`CheckFormatSupport` D3D11 分支：非 depth/compressed 且 `is_format_supported(...PIPE_TEXTURE_2D...PIPE_BIND_SHADER_IMAGE)` 的格式加 `D3D11_1DDI_FORMAT_SUPPORT_UAV_WRITES | D3DWDDM2_0DDI_FORMAT_SUPPORT_UAV_READS`（R32_UINT/SINT/FLOAT 仍加 UAV_WRITES）。④ `Adapter.cpp`：`D3D11DDICAPS_SHADER` 由 `0x2` 改为 `COMPUTE_PLUS_RAW_AND_STRUCTURED_BUFFERS_IN_SHADER_4_X | D3D11DDICAPS_SHADER_TYPED_UAV_LOAD_ADDITIONAL_FORMATS`（0x22）。编译：NAT `mesa-build/build-d3d10-19` 与 EC `mesa-build/build-d3d10-ec` 的 `libd3d10umd.a` 已 ninja 重编（后续复跑 `ninja: no work to do`，均 17:12）；DLL 中确认含 `SWITCH without matching ENDSWITCH`/`BUFINFO bad UAV operand type`/`control-flow scope stack overflow` 新串（H38 无 `SWITCH without matching ENDSWITCH`）。
- **UMD H39 构建/签名**：`out/umdtest/roundH39/link_h39.py`（由 H38 复制改路径/日志，`LINK_EXIT 0`，unsigned 16600064B）；`osslsigncode sign` → `out/umdtest/roundH39/q2qa660umd.dll` 16603600B md5 `0edecb3bbafc162bf252113c15e62238`（verify ok）。
- **probe H39**（`d3dtest/d3d11probe.cpp` 备份 `.bak_H39`；重编 `out/umdtest/roundH39/bin/d3d11probe.exe` 215040B md5 `4f13f93d174dccbc83b7e376093d8327`）：新增 `dump_dxbc(blob,tag,mode)` 摘要反汇编、`make_tex2d_uav_pair`；T20 前加 `T20diag`：`CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS2)` 打印 `TypedUAVLoadAdditionalFormats/PSSpecifiedStencilRef`，并循环 `CheckFormatSupport` R32_UINT/RGBA8_UNORM/RGBA16F/RG16F/R32G32_UINT/R32G32B32A32_UINT 打印 caps/uav_wr/shader_load；新增 T20a（RGBA8 4×4 RMW 坐标梯度）、T20b（RGBA16F 4×4 RMW half bits 校验）、T20c（RGBA8 store-only）；T23 staging 改 1200B/检查 300 words（期望 out[0]=300 其余 0xCCCCCCCC）；T23b（HLSL `RWStructuredBuffer.GetDimensions`，u0 300/4B 与 u1 32/4B，期望 out[0]=300,out[1]=4,out[2]=0x12345678）；T23d（HLSL `StructuredBuffer.GetDimensions` t0 64 elems stride4，期望 out[0]=64,out[1]=4,out[2]=0xABCD；预计 H39 BUFINFO 不支持 RESOURCE 操作数时失败并留日志）；T24a（16 threads：case 1/5/7→fallthrough 100、100、0x80000000、default 在中间后接 case 0xffffffff fallthrough；另一 switch default 在前+case3/9；case2→fallthrough case4→break、case6；CPU 参考逐项比对）；T24b（8 threads：for+switch 内 continue/条件改 k、switch+嵌套 switch 内 continue 传播到外层 for、switch 内含 for 的 continue/break、fallthrough 链；CPU 参考比对）。所有 T20a/b/c、T23/T23b/T23d、T24a/b 计入 `g_pass/g_fail`。
- **部署/启动**：`out/umdtest/roundH39/000-h39.cmd`（1414B 纯 CRLF md5 `e735b6fb8c4178adbefa931a3feee4dd`，无 watchdog/无 shutdown：等 dwm+explorer ≤30×2s→创建 `C:\ProgramData\topaz\umd.tgsi` 供 probe 期 TGSI dump→清 TOPAZ_D3D11/设 TOPAZGPU_ENABLE=1→跑 d3d11probe 输出 `probe_d3d11.txt`→删 umd.tgsi→`start` run_yuan.cmd）；`run_yuan.cmd`（324B 纯 CRLF md5 `f9a1cf0cbb062d9ad7ccc0e2fddf1cc6`）；`deploy_h39.sh`（`zsh -n` 通过，日志 `deploy_h39.log`）：校验旧 H38 UMD `fc62c576…`/probe `f13745f3…`/KMD v7 `3e4469…`/VK `207b2352…`/H15 `526f39…`/H36 `4d8e6b…` 一致，备份 `kmd_prev/q2qa660umd.h38.bak` 与 `kmd_prev/d3d11probe.v23.bak`，推送并校验设备端 UMD H39 `0edecb3b…`/probe `4f13f93d…`/run_yuan `f9a1cf0c…`，清 `umd-*.log/dxbc_*.bin/umd.tgsi` 保留 `umd.log.enable`，ESP 放 `000-h39.cmd`（ESP 余 12KB），`fsck.fat -a` ESP，`reboot bootloader`→`fastboot set_active a`→`fastboot boot out/umdtest/roundAUD99/uefi-odin-woa-AUD88.img` OKAY（17:16:48，未 flash），设备留 Windows 自动跑 probe+YuanShen 一次，fastboot/adb 均空。
- **待验证**（用户回 TWRP 后运行 `out/umdtest/roundH39/pull_h39.sh`，`zsh -n` 通过，已含拉取 `dxbc_*.bin` 与 UMD 关键词）：T20diag `TypedUAVLoadAdditionalFormats=1`/`GetCaps SHADER caps=0x22`/各格式 `uav_wr=1`；T20/T20a/b/c、T23（out[0]=300 且 300/300 匹配）、T23b（300/4）、T23d（预计 FAIL 带 `BUFINFO bad UAV operand type=4?` 供 H40 支持 SRV bufinfo）、T24a/b 全 PASS；`umd.tgsi` 期间 probe 的 umd 日志应有 `---- TGSI` blocks 可核查 switch 降级后的 UIF/BGNLOOP/USEQ/OR/BRK/CONT 及 BUFINFO meta LOAD；原神 UMD 日志是否不再出现 `unknown TGSI opcode: SWITCH`、是否越过 `create job queue 7` 崩溃点并暴露下一批缺失 opcode/翻译错误；未验证前不宣称原神/DX12/硬解完成。

## §274 H39 首轮 GPU 无驱动根因（EarlyAttempts 门控）+ 修复重启（17:43）
- **现象**：H39 首轮 boot（17:16:48 boot AUD88，Windows 时钟 16:53）后 `probe_d3d11.txt` 仅 `Adreno adapter not found`（probe_rc=2），`C:\ProgramData\topaz` 无任何 `umd-*.log`，KMD journal `C:\Windows\System32\LogFiles\Q2qGpu\entry.jsonl` mtime 停在上轮结束 08:52:37 UTC。
- **诊断（TWRP 只读拉取，`out/umdtest/roundH39/out/winlog/`）**：`System.evtx` @2026-12-19 08:52:49.209768 UTC Kernel-PnP **EID 219**：`Device=ACPI\VEN_QCOM&DEV_1A36&SUBSYS_AND08350&REV_000F\0`，`FailureName=\Driver\Q2qA660Pnp`，`Status=3221226341 (0xC0000365 STATUS_FAILED_DRIVER_ENTRY)`。pull 设备 `SYSTEM` hive 查 `ControlSet001\Services\Q2qA660Pnp\Parameters`：**`EarlyAttempts=2`**（KMD `DriverEntry` 的 `q2q_early_attempt_gate` 在 `n>=2` 时返回 `STATUS_DEVICE_CONFIGURATION_ERROR` 拒载；每 boot 自增，H37 部署时清零、H37 boot→1、H38 boot→2、H39 boot 被拒）。KMD/UMD/probe 文件 md5 与预期一致；CodeIntegrity 无新拒绝；WER Kernel_* 为旧队列重排非本轮崩溃；`setupapi.dev.log` 无本轮记录。
- **修复与重启**：`out/umdtest/roundH39/fix_and_reboot_h39b.sh`（日志 `fix_and_reboot_h39b.log`）：remount /mnt/win rw → pull SYSTEM → `fix_system_aud88.py`（`EarlyAttempts=0`/`RebootAtSec=0`/wuauserv 等 Start=4/ADSA+ADCM ConfigFlags=1）→ fixed SYSTEM md5 `04ee767bddcd1ef78b1370e6560f2f90` 写回、删 LOG1/2、设备端 md5 校验一致 → 清 topaz 旧日志 → 重放 `000-h39.cmd`（md5 `e735b6fb8c4178adbefa931a3feee4dd`）到 ESP OdinQueue → umount + `fsck.fat -a` ESP → **17:42:57 `fastboot set_active a` + `fastboot boot out/umdtest/roundAUD99/uefi-odin-woa-AUD88.img` OKAY**（仅 boot 不 flash，无自动关机；H39 UMD `0edecb3b…`、probe `4f13f93d…`、KMD v7 `3e4469…` 原样保留）。设备留在 Windows 自动跑 probe T20-T24 + 原神一次；待用户回 TWRP 后跑 `out/umdtest/roundH39/pull_h39.sh`（已修 `setopt NULL_GLOB` 并保留 `out/winlog/`）验证。
- **教训/规则**：以后每轮 boot 前必须在 TWRP 离线把 `SYSTEM\ControlSet001\Services\Q2qA660Pnp\Parameters\EarlyAttempts` 清 0（不能假定 Q2qGpuBaseline 自动复位），否则第 3 次 boot 起 KMD 会拒载导致“GPU 无驱动”。


## §275 H40 真机结果：probe 26/30 + 原神 0xC0000094 新卡点（2026-12-19 夜）
- **H40 probe**（`out/umdtest/roundH40/out/h40/probe_d3d11.txt`）：pass=26 fail=4；失败项 **T20/T20a/T20b**（`TypedUAVLoadAdditionalFormats=0` → `CreateComputeShader hr=80070057`）与 **T24b**（mismatch 17/32，嵌套 switch+continue/循环 continue 传播仍有 bug）。
- **H40 原神**：`yuan_rc=-1073741676 (0xC0000094)` 除零异常，崩溃点 `YuanShen+0x655dd4 div qword ptr [rsp+0x30]`。UMD 侧日志显示两条线索：① `QueryGetData` 在 `DataSize==0` 且 `state==NULL` 时返回 0 → Frequency=0 被除数；② `ATOMIC raw/atomic op on texture UAV u0 unsupported`（fmt=r32g32b32a32_uint）翻译失败。
- **H41 修复构建**：UMD H41（`q2qa660umd.dll` 16607696B md5 `0dd058029f02d09d30c3cdf43e34410e`）修 `QueryGetData` 返回非 0 默认值 + TIMESTAMP/DISJOINT 软件回退 + typed texture UAV `ATOMIC` atomic op；probe H41（`d3d11probe.exe` md5 `c9876ea277f8ddc12e150462ec71de83`）新增 T25（timestamp sw fallback）/T26（typed texture UAV atomics）；`000-h41.cmd` md5 `e5a6f245b2c76a6f357172fc57c58f95`（纯 CRLF，无 watchdog/无 shutdown）。

## §276 PWR4/PWR5：EPSS 实测已全速，但 Windows PPI 仍显示 1498/710/845
- 旧 `odinpep v14`（`5863d4799daf368c9e98abfd59c96d71`，备份 `drivers/odinpep66.sys.bak_pwr5`）下 `pwrdiag` PPI 仍为 cpu0-3 Max=1498、cpu4-6=710、cpu7=845（Windows 未拿到真实 PEP 性能能力，显示的是默认/旧表）。
- 但 v14 的 `OdinEpssVote`（DriverEntry 直接解析 EPSS LUT 并写 `0x18591000/2000/3000 + 0x320` 最高 OPP）已生效：PWR5 t+6s 30M LCG 基准 little 26.11ms / cpu4 28.4ms / cpu6 28.5ms / cpu7 23.73ms，证明 **EPSS 硬件投票可跑高频**，缺口在 Windows PPM（缺 PEP 插件上报真实能力/调度）。
- 据此构建 `odinpep v15`（md5 `0cf87745546da7796e47cefe632b500f`，备份 `kmd_prev/odinpep66.v15.sys.bak`）：在 v14 上新增 PoFx PEP 插件注册与 PPM 通知回调；但 H41 首轮 boot（23:58 部署，00:02 TWRP 取证）显示 Windows 早期启动即失败：`woa-diag/h41` 仅部署的 3 个工具（无 status/probe/pwrdiag/peplog）、journal `entry.jsonl` 与 H40 完全相同（md5 `e7c23bff…`）、topaz 仅 umd.env/umd.log.enable 原 mtime、设备 SYSTEM hive 30,052,352B 与 push 后完全一致（Windows 未回写 hive）→ 未到用户态，v15 为唯一内核改动、高度怀疑根因。
- **H41b 回滚**（`out/umdtest/roundH41/deploy_h41b.sh`，`deploy_h41b.log`）：odinpep 回滚到 v14 `5863d479…`（保留 H41 UMD/probe/pwrdiag/peplog/000-h41.cmd），SYSTEM fixed `/private/tmp/SYSTEM.h41bfixed` md5 `c31ee535e3f19ee7d208cfa985810ebc`（30,105,600B，EarlyAttempts=0）；**00:03:33 boot AUD88**。截至 00:24 设备仍未回 TWRP/adb（H41b 结果与失败取证待拉取，未验证）。

## §277 odinpep v15 反汇编/源码复核 + qcpep8350/ntoskrnl PEP 机制逆向
- **v15 反汇编复核**（`/private/tmp/odinpep_v15.dis`）：`OdinPepRegister` @ `0x1c0003de8` 参数/字段正确（pi V2 Size=0x20、ki V2 Size=0x58、Flags=1、AcceptDevice/AcceptProcessor 正确；`PoFxRegisterPluginEx` 由 AddDevice 和 START_DEVICE 两处调用）。`OdinPepAcceptProcessor` @ `0x1c0004a6c` PPM 3 参数签名正确；各通知写回结构偏移与 WDK `pep_x.h` 一致（`_Static_assert` 0x20/0x58 通过）。**确认 bug：`OdinPepAcceptDevice` 写成 3 参数 `(PEPHANDLE, ULONG, PVOID)`，而 WDK `PEPCALLBACKNOTIFYDPM` 是 2 参数 `(ULONG Notification, PVOID Data)`** → PoFx 传 `x0=Notification, x1=Data`，v15 把 Data 低 32 位当 Notification（虽因 >=64 基本不写数组、不直接致命，但必须修）。
- v15 更可疑的致命点：能力描述自相矛盾——`PerformanceStatesSupported=1` + `DiscretePerformanceStateCount=0`（连续模型）却同时 `SchedulerDirectedTransitionsSupported=1`、`AffinitizePerfSet=1`（SDPST/离散索引模型）；另 `FeedbackCounterCount=0`（qcpep 为 2）、AddDevice 就注册（早于 START_DEVICE）。
- **qcpep8350.sys**（`analysis/dev/qcpep8350.sys`）：`PoFxRegisterPluginEx` 在 PAGE `0x140283720`（caller `0x14027d9c0`，按设备类型 3 选 1）；注册参数 pi V2 Size=0x20（AcceptDevice=`0x1400750c0` 2 参数、AcceptProcessor=`0x1400941a0` 仅主 PEP 非空、AcceptAcpi=NULL）、ki V2 Size=0x58 Flags=1。AcceptProcessor 通知白名单：0x01,0x09-0x0C,0x0E,0x17-0x1A,0x1F-0x2B（**无 0x0D PERF_SET**，无 0x02-0x08/0x0F-0x16/0x2C/0x2F）；UID helper `0x14000c9b8` 读 `[Handle+0xb0]` 要求 0x10..0x17；QUERY_CAPABILITIES（`0x1400946e0`）写 Feedback=2、Idle=0、PerfSupported、Parking、DiscretePerformanceStateCount=N（**采用离散模型**）；DOMAIN_INFO（`0x140040660`）CoordType 全局 `[0x1401c2984]`，==2 时 Affinitize=1；支持 0x29 离散表与 0x2B PERF_SET_STATE。
- **ntoskrnl.exe**：`PoFxRegisterPluginEx` `0x140516940`→`0x140518ac0` 校验 pi/ki 版本尺寸（V2 pi>=0x18 且 AcceptDevice!=NULL；V2 ki>=0x58；V3 ki>=0x60）、分配 0x1a8 plugin、加入全局插件链表 `0x140d802e0`（Flags bit31 写单指针），无第二 PEP 拒绝检查；`PoFxProcessorNotification` `0x1402c8150` 取 `[ctx+0x40]` plugin → `[plugin+0x68]` AcceptProcessor → `[ctx+0x48]` Handle 调 `blr`。
- **SYSTEM hive 绑定**：`Enum\ACPI\QCOM1A17\2&daba3ff&0` Service=odinpep；其余 QCOM1Axx（TSENS/ADC 等）Service=qcpep。`Device Parameters\SubsystemLoad` 下已存在 `VENUS`（IsOverridden=1, MemoryAddress=-2056257536, MemoryReservation=5242880, MemoryAlignment=0）与 `ADSP`（MemoryReservation=59768832, MemoryAlignment=1048576）等 override，无需新增。

## §278 odinpep v16 本地构建（保守连续模型 + 2 参数 DPM 回调 + START_DEVICE 后注册）
- 修改 `kmd/odinpep/odinpep.c`（备份 v15：`odinpep.c.bak_v15`）：① `OdinPepAcceptDevice(ULONG Notification, PVOID Data)` 修正为 WDK 2 参数；② 移除 AddDevice 中注册，仅在 `IRP_MN_START_DEVICE` 成功后 `OdinPepRegister()`（`__atomic_exchange_n` 保证只注册一次）；③ 采用一致的连续模型：`QueryCaps={Feedback=0,Idle=0,PerfSupported=1,Parking=0,Discrete=0}`、`DomainInfo={Coord=2 HW_ALL, IdleDiscounted=1, SchedDirected=0, Affinitize=0, Latency=1000, Overhead=1000}`；④ `OdinPepAcceptProcessor` 仅对规范内核指针（top16=0xFFFF 且 >=0xFFFF800000000000）读 `Handle+0xb0`，并记录原始 Handle/Data 值；⑤ 仅处理 0x01/0x09/0x0B/0x0C/0x0D/0x2A，0x29/0x2B 记录后返回 FALSE（不宣称离散/SDPST）；新增 `PEP_HNDL/PEP_HCPU/PEP_MODE` 诊断日志。
- 构建：`bash kmd/odinpep/build.sh` 成功（2 个无害告警），`odinpep.signed.sys` 25552B **md5 `b861e45a80869b9185cb2d18d95704e1`**；反汇编确认 AcceptDevice 只读 `w0/x1`、AcceptProcessor 读 `w1` 为 Notification、Register 通过 IAT 调 `PoFxRegisterPluginEx(pi, 1, ki)`。
- 部署/取证脚本已备：`out/umdtest/roundH41/pull_h41b.sh`（H41b 结果 + Minidump/MEMORY.DMP/LiveKernelReports/System.evtx/SYSTEM 取证）、`out/umdtest/roundH42/{000-h42.cmd(md5 276355f0fdf6d86f6111df67e68d5ab0),run_yuan.cmd(a33423ad…),deploy_h42.sh,pull_h42.sh}`（未执行，等设备回 TWRP）。

## §279 硬件解码 Venus：0xFFCFFFBB 根因 = Surface Duo 2 固件被 odin TZ 拒绝；准备从设备 modem_a 提取原厂 VSS
- H40 journal `venus_fw_size=2031604 header=0x464c457f pil_open=0 attempted_pas=9 load_submitted=-3145797(0xFFCFFFBB)`：当前部署的 `qcvss8350.mbn`（2,031,604B md5 `83287c5adc6a1b0337f41f448ca95b3c`，来自 Surface Duo 2）与 odin TZ 不匹配被拒（与 ADSP 先例 §164/§165 一致）；`SubsystemLoad\VENUS` 已存在。时钟/RCG/GDSC 探针成功但读回全 0。
- 本地参考验证：ADSP 原厂分片 `out/odin-fw/image/adsp.{mdt,b00..b25}` 按 phdr 映射合并可复现 `out/odin-fw/qcadsp8350.mbn`（21,016,576B md5 `377cb07618ad8ccd379f93d2fba2a81a`）：mdt 前 0x394=ELF头+27 phdr=b00，b01..b25 → phdr[1..25] 的 p_offset，输出大小=max(p_offset+p_filesz)。
- 新增 `out/odin-fw/merge_qc_mbn.py`（已用 ADSP 验证 md5 完全一致）与 `out/odin-fw/extract_vss_odin.sh`（设备回 TWRP 后只读挂载 modem_a vfat、查找/拉取 `/firmware/image/vss.*` 或 `*venus*`、合并输出 `out/odin-fw/qcvss8350.odin.mbn`，并备份 Surface 版为 `qcvss8350.surface_duo2.mbn`）。部署时 VSS 目标路径为 `Windows/System32/drivers/qcvss8350.mbn`（KMD v7 探针读取该路径）。**尚未提取/合并，未在真机验证 PIL 通过；硬解全链路（SMMU/HFI/H.264/HEVC/D3D11 Video/MFT）未完成。**

## §280 当前状态（2026-12-20 00:24）
- 设备 `ODIN_SERIAL_PLACEHOLDER` 不在 adb/fastboot（H41b 00:03:33 boot AUD88 后未回 TWRP），需用户手动重启进 TWRP。回 TWRP 后顺序：① `out/umdtest/roundH41/pull_h41b.sh` 分析 H41b 结果与早期启动取证；② `out/odin-fw/extract_vss_odin.sh` 提取 odin 原厂 VSS；③ 确认后跑 `out/umdtest/roundH42/deploy_h42.sh` 部署 odinpep v16 + odin VSS（若已提取）+ H41 UMD/probe，真机验证 v16 可 boot 且 `PEP_REG status=0`/通知流/PPI 频率；未真机验证前不宣称硬解/CPU 高频/原神完成。


## §281 H41b 真机结果（v14 PEP + H41 UMD/probe，2026-12-20 00:03–00:06）：原神首次越过 Logo 进入登录页！probe 28/32
- **设备状态**：H41b 于 00:03:33 boot AUD88，Windows 00:04:34 用户态就绪（`status.txt`：`boot_start/ready w=0`，probe_rc=7，pwrdiag_rc=0，peplog_rc=0，yuan_launched 00:04:35）；`pull_h41b.sh` 拉取成功（`out/umdtest/roundH41/out_h41b/`），`SYSTEM.pull` md5 `9005be2258fa449c32557b7e8af944a4`，EarlyAttempts=1（KMD 正常自增）→ **确认 v14(H41b) 正常启动、H41 首轮失败确由 odinpep v15 引起**。Minidump 仍为旧的 121926-15109-01.dmp（无新内核崩溃），MEMORY.DMP 不存在，LiveKernelReports 无新项。
- **H41 probe**（`probe_d3d11.txt`）：**pass=28 fail=4**。**T25（QueryGetData/时间戳软件回退）PASS、T26（typed texture UAV atomics）PASS**；仍 FAIL 的是 **T20/T20a/b**（`CheckFeatureSupport(OPTIONS2) TypedUAVLoadAdditionalFormats=0`，`CreateComputeShader hr=80070057`；T20c store-only PASS）和 **T24b**（switch/loop 嵌套 continue 仍 mismatch 17/32）。
- **原神 H41**：`umd-10028.log` 1,389,016B，**0 条 ATOMIC 翻译失败、0 条 translate failed、0 条 unknown TGSI**（H41 修的两处生效）；`output_log.txt` 显示 `Direct3D 11.0 [level 11.0], Discrete GPU`，**首次越过 `LogoPageContext SetupView`（00:05:31）→ `Home LoadScene` → `LoginMainPageContext SetupView`（00:05:38）→ `OnAgreement`（00:05:50）**。`yuan_rc=-1073740940 (0xC0000374 STATUS_HEAP_CORRUPTION)` @00:06:18；WER `AppCrash_YuanShen.exe` Report.wer：异常 `c0000374`，故障模块 `StackHash_e8ad` / `PCH_D0_FROM_ntdll+0x174D54`（无 minidump）。UMD 日志末尾停在 PS `LD_STRUCTURED` 翻译后（无错误），故堆损坏来源待查（候选：H41/H40 UMD 某 DDI 越界/释放问题、或游戏自身在 WoA 上的问题）；暂未新增 mihoyocrash dump（00:06 那次未被游戏自带 handler 捕获）。原神仍未进入游戏主界面，不能宣称完成。
- **pwrdiag/peplog（v14）**：PPI 仍 cpu0-3 Max=1498 / cpu4-6=710 / cpu7=845；EPSS 初始 en=1 dcvs=0 dom0 perf=15(1804MHz) dom1=15 dom2=20；bench t0 unpinned 83.57ms → t6 37.84ms → forced 27.07ms（cpu7 29.51ms），证实硬件 votes 已到最高档（dom0 perf=15 ~1804MHz、dom1 15、dom2 20 ~2150-2265MHz），只是 Windows PPM 仍显示旧表。

## §282 找到 odin 原厂 Venus 固件 `vpu20_4v.mbn` 并部署 roundH42（odinpep v16 + odin VSS，01:55:12 boot）
- **VSS 根因与发现**：`/firmware`（modem_a vfat）不含 vss；改只读挂载 super 动态分区（`mount -t erofs -o ro /dev/block/mapper/vendor_a` → `/mnt/odin_vendor`），在 `/vendor/firmware/` 找到 odin 原厂 VPU 固件三种变体：`vpu20_1v.mbn` 2,030,148B md5 `6b651cc0…`、`vpu20_2v.mbn` 2,031,716B md5 `0c50cace…`（build 路径与 Surface Duo 2 `qcvss8350.mbn` 同源）、`vpu20_4v.mbn` 2,034,052B md5 `77be8c68ef588e55e8e27924faaae93c`（均 ELF32 machine 0x5e entry 0xf500000 phnum 20，与 Surface 版同结构）。设备树 `/sys/firmware/devicetree/base/soc/qcom,vidc@aa00000/vidc,firmware-name` 明确为 **`vpu20_4v`** → 选用 `vpu20_4v.mbn` 复制为 `out/odin-fw/qcvss8350.odin.mbn`（本地备份见 `out/odin-fw/vendor_vpu/`）。
- **roundH42 部署**（`out/umdtest/roundH42/deploy_h42.sh`，日志 `deploy_h42.log`，01:54:58 起）：① 设备原文件 md5 校验：odinpep `5863d479…`（v14）、KMD v7 `3e44696d…`、qcvss `83287c5a…`（Surface）；② 部署 **odinpep v16** `b861e45a80869b9185cb2d18d95704e1`（连续一致模型 + 2 参数 DPM 回调 + START_DEVICE 后单次注册 + Handle 检查）、H41 UMD `0dd05802…`、probe `c9876ea2…`、pwrdiag `834c4000…`、peplog `d4a45825…`、**odin 原厂 VSS `77be8c68…` → `Windows/System32/drivers/qcvss8350.mbn`**（备份到 `kmd_prev/qcvss8350.h42pre.bak`、`odinpep66.h42pre.sys.bak`、`q2qa660umd.h42pre.bak`、`d3d11probe.h42pre.bak`）；③ ESP 放置 `000-h42.cmd`（2020B 纯 CRLF md5 `276355f0fdf6d86f6111df67e68d5ab0`，无 watchdog/无 shutdown）与 `run_yuan.cmd`（md5 `a33423ad…`），删除旧 `000-h41.cmd`；④ SYSTEM hive：`/private/tmp/SYSTEM.h42fixed` md5 `bfcda33f571782807913db4bdb53c26e`（EarlyAttempts=0/RebootAtSec=0 校验通过），写回并删 LOG1/2；⑤ umount + `fsck.fat -a` ESP → `fastboot set_active a` + `boot out/umdtest/roundAUD99/uefi-odin-woa-AUD88.img` **OKAY @01:55:12**（仅 boot 不 flash）。
- **待验证**（用户重启回 TWRP 后跑 `out/umdtest/roundH42/pull_h42.sh`）：odinpep v16 能否正常启动并看到 `PEP_REG status=0` / `PEP_MODE` / `PEP_NOTIF` / `PEP_CAP` / `PEP_CPU`（PPM 回调流与 PPI 频率是否变化）；journal 中 `venus_fw_size`（应为 2,034,052，header 0x464c457f）与 `venus_pil_load_submitted/done/output/auth` 是否不再 `0xFFCFFFBB`；probe T20/T24b 状态回归；原神是否仍 0xC0000374 或暴露新卡点。未验证前不宣称 CPU 高频/硬解/原神完成。

## §283 H42（odinpep v16）早启动失败结论 + qcpep/ntoskrnl PoFx 逆向 + odinpep v17a 只读诊断部署（H43，02:34:03 boot）
- **H42/v16 取证结论（`out/umdtest/roundH42/out/`）**：H42 于 01:55:12 boot，约 70 秒内设备已回 TWRP；`h42/` 目录无 `status.txt`/`pwrdiag.txt`/`peplog.txt`（只有 exe），journal `entry.jsonl` 与 `System.evtx` mtime 仍为 17:52 UTC（H41b 时），无新 Minidump/MEMORY.DMP → **odinpep v16 在早期启动阶段即失败（自动复位回 TWRP），未到用户态**；与 H41/v15 同类失败；只有不注册 PEP 的 v14 能正常进系统。最可能原因：PoFx 单 plugin 设备假设被第二插件破坏，或 KCFG 拦截非 CFG 回调（odinpep 无 `/guard:cf`）。
- **SYSTEM hive / 设备绑定确认（H42 forensic `SYSTEM.pull` md5 `bfcda33f571782807913db4bdb53c26e`）**：`Services\qcpep` Start=0 Type=1 Group=Base ImagePath=`System32\DriverStore\FileRepository\qcpep.wp8350.inf_arm64_197487082d8e6200\qcpep8350.sys`（设备文件 md5 `0e05bc33707055645b416628db2a39e0` = 本地 `/private/tmp/qcpep8350.sys`，2853104B）；18 个 ACPI 设备绑定 qcpep（`QCOM1A46/47/58/59/5A/91/ABF/AC0/AC4/AC5/AC6/AC8/AC9/ACA/ACB/AD6/AD7`，**不含 1A17**）；`ACPI\QCOM1A17\2&daba3ff&0` Service=odinpep；12 个设备 Service=FxPPM。
- **qcpep8350.sys 逆向补记**：PE entry 0x17b6c0→0x17b6f8；`0x282b48`（由 PAGE 函数 ~0x27d9c0 内 `0x27e5e8` 调用）在 `0x283724` 经 IAT `0x1992e8` 调 `PoFxRegisterPluginEx(pi=sp+0x80, Flags=1, ki=0x222da0)`，成功跳 `0x2839b8`；是否运行时真被调用待 v17a 实证。`AcceptProcessor 0x941a0`：notif>=0x2c→FALSE；16B 表 `0x1c3370[notif]`，`fn(+8)==0`→FALSE，否则 CFG 检查后 `fn(x0=Data,x1=Handle)` 恒 TRUE；有效通知 `0x01,09,0A,0B,0C,0E,17,18,19,1A,1F..2B`（**缺 0x0D PERF_SET、0x05/06/07/08/0F/10/12/14/15/2C/2F**）。`QUERY_CAPABILITIES 0x946e0`：FB=2 Idle=0，PerfSupported(byte+8)=`([0x1bd4fa]!=0 && 0x3efd8(uid)>=0)`（文件初值 1），DiscreteCount(byte+0xA)=`0x335b8(uid)`，Parking(byte+9)=`([0x1c30bc]==0)`（文件值 1→初始 0）。`0x3efd8(uid)`=`0x42ba0` 映射 per-domain ctx（全局 `[0x22284c]` count、`[0x222850]` 0x300B/domain、`[0x222858]` 0x180B/uid）→`0x3daf0`→`0x3e0c8`。`PERF_CAPS 0x3f410→0x3b538`：ctx+8 频率表（tbl[0]/tbl[4] 下标查 u16 表）+`0x43c30(uid,index)=index*double[domain]`（factor 表 `[0x2228e8]`）→ Highest/Nominal/LowestNonlinear/Lowest/DomainId/DomainMembers(+0x10/+0x14)；1498/710/845 正是 SM8350 OPP 1497.6/710.4/844.8MHz。`PERF_CONSTRAINTS 0x3f460` 失败回退 `0x42cf0`+`0x43c30` 写 Guaranteed、LimitReasons=0。
- **ntoskrnl 同版 `/private/tmp/ntoskrnl_odin.exe`（11676664B）关键布局**：`PoFxRegisterPluginEx=0x5232b0`（thunk→`0x525710`）分配 0x1a8 非分页 plugin 对象：`+0x10`=Pi.Version、`+0x18`=Flags、`+0x60`=AcceptDevice、`+0x68`=AcceptProcessor、`+0x70`=AcceptAcpi(V3)；`0x5258cc` 将 plugin 链入全局双向循环链表（**head 指针在 `[base+0xd84030]`**，push lock `[base+0xd83f20]`，无重复注册检查）。`PoFxProcessorNotification=0x2c5ac0`：`x8=[POHANDLE+0x40]`（plugin）空→`STATUS_NOT_SUPPORTED 0xC00000BB`；`x15=[x8+0x68]`（AcceptProcessor）空→同；`x0=[POHANDLE+0x48]`（Handle）；`mov x15,x8; bl 0x645730`（KCFG guard，读 bitmap 指针 `[base+0x1001940]`，空则放行，否则查 x15 对应位，不合法跳 `0x201810`）→`blr x15`；返回 0→NOT_SUPPORTED，非 0→0。`PoFxRegisterDevice=0x8d7e50`（POHANDLE+0x40 赋值链尚未全追完）。
- **odinpep v17a（只读诊断，不注册）**：`kmd/odinpep/odinpep.c` 恢复为 v14（`odinpep.c.bak_pwr5`）仅加 `PoFxRegisterPluginEx` IAT import（IAT RVA 0x5738，codegen 确认 `ldr x,[x,#0x738]` 取真实导出地址）与 `OdinPepDiag()`（在 `IOCTL_ODINPEP_READLOG` 分支加锁复制前调用一次）：`fn=&PoFxRegisterPluginEx`、`kbase=fn-0x5232b0`（校验 top16=0xFFFF 且 4K 对齐，失败记 `PEPDIAG_BADFN/BADBASE`）；读 `head=[kbase+0xd84030]`、`cfg=[kbase+0x1001940]`，`LogCall("PEPDIAG_KRNL", kbase, head, cfg, &OdinPepDiagCb)`；按 ntoskrnl 0x645730 相同算法算 dummy 回调 CFG 位 `PEPDIAG_CFG`；若 head canonical+8B 对齐，遍历 plugin 链最多 6 个，记 `PEP_PLUGIN`（ptr, ver<<32|flags, AcceptDevice, AcceptProcessor）与 `PEP_PLUGIN2`（ptr, AcceptAcpi, Flink, Blink）；若 `AcceptProcessor-0x941a0` 4K 对齐且 canonical，记 `QCPEP_GLOB`（pflags=[qb+0x1bd4fa], park=[qb+0x1c30bc], ndom=[qb+0x22284c]）与 `QCPEP_TBL`（[qb+0x222850/+0x222858/+0x2228e8]）。warnings 仅 v14 原有 unused；构建 `odinpep.signed.sys` 24016B md5 `bef162c94df2f521a418914681bad991`（未改 build.sh）。
- **roundH43 部署（`out/umdtest/roundH43/`，日志 `deploy_h43.log`）**：`000-h43.cmd` 1209B 纯 CRLF md5 `b5ac00e6a6e7bef1dda1534ad2ca63af`（无 watchdog/无 shutdown；`mountvol S: /s`→建 `C:\woa-diag\h43`→等 dwm+explorer ≤30 轮→`pwrdiag.exe`→`peplog.exe`→status.txt→exit /b 0）；`deploy_h43.sh` 校验设备 odinpep=v16 `b861e45a…`、v14 `bak_pwr5` `5863d479…`、v15 备份 `0cf87745…` 一致，把 v16 备份到 `kmd_prev/odinpep66.v16.sys.bak`，部署 v17a `bef162c9…` + pwrdiag `834c4000…` + peplog `d4a45825…` 到 `C:\woa-diag\h43\`（不动 UMD/KMD/qcvss/umd.log.enable），ESP 换成 `000-h43.cmd`（md5 校验一致，ESP free 12KB），SYSTEM hive `fix_system_aud88.py` → fixed md5 `2d5e6c5983eaec6601a8f3add78dc464`（EarlyAttempts=0/RebootAtSec=0/服务 Start=4/删 LOG1/2，设备写回 md5 一致），umount + `fsck.fat -a` ESP → **02:34:03 `fastboot set_active a` + `boot out/umdtest/roundAUD99/uefi-odin-woa-AUD88.img` OKAY**。
- **H43 启动观察**：02:35:52（boot 后 ~109s）设备仍不在 TWRP/fastboot，未出现 H42 那样的 ~70s 自动复位 → **v17a 基线正常启动进入 Windows**（待用户重启回 TWRP 后跑 `out/umdtest/roundH43/pull_h43.sh` 读取 `PEPDIAG_* / PEP_PLUGIN* / QCPEP_*` 及 pwrdiag）。未验证前不宣称 CPU 高频/硬解/原神完成。

## §284 roundH43 结果（odinpep v17a 只读诊断）：KCFG 未启用；PoFx 插件链仅 1 个 v3 AcceptAcpi-only 插件（非 qcpep）
- **设备回 TWRP 后 `pull_h43` 补充读取**：`out/umdtest/roundH43/out/{h43,journal,forensic}`（`h43/status.txt`：boot_start 01:52:43 Windows 本地时钟，boot 后约 1 分钟 NTP 校时跳到 02:35:03；pwrdiag_rc=0、peplog_rc=0；设备 `odinpep66.sys` = v17a `bef162c9…`，`kmd_prev/odinpep66.v16.sys.bak` = v16 `b861e45a…`，`qcvss8350.mbn` = odin VSS `77be8c68…`）。
- **`pwrdiag.txt`（v17a 启动后 ~1 分钟）**：PPI 仍 cpu0-3 Max/Cur/Lim=1498、cpu4-6=710、cpu7=845；EPSS en=1 dcvs=0 dom0/1/2 target=15/15/20（domstate 1804/1324~1670/1555~2150MHz），force-write 后 bench unpinned 47.08ms→29.15ms、cpu7 58.08→26.50ms、cpu4 67.00→33.39ms → v17a 与 v14 行为一致，正常进系统且 epss 投票生效。
- **`peplog.txt` 诊断关键行**：
  - `PEPDIAG_KRNL a0=kbase=0xFFFFF8034DE00000 a1=head=0xFFFFF8034EB84020(=kbase+0xd84020) a2=cfg=0x0 a3=&OdinPepDiagCb=0xFFFFF803499B4818`；`PEPDIAG_CFG cb=0` → `[kbase+0x1001940]==0`，**KCFG bitmap 未启用**（ntoskrnl 0x645730 直接 ret，不会拦截非 CFG 回调）；`fn=&PoFxRegisterPluginEx` 真实导出地址校验通过（kbase 4K 对齐）。
  - `PEP_PLUGIN a0=0xFFFF89873AC9CE20 a1=0x00000003_00000000 (ver=3, flags=0) a2=AcceptDevice=0 a3=AcceptProcessor=0`；`PEP_PLUGIN2 a0=plugin a1=AcceptAcpi=0xFFFFF80348995410 a2=Flink=head a3=Blink=head` → 全系统 PoFx 插件链**仅有 1 个节点**（双向环自证单节点），是 v3、仅 AcceptAcpi 的插件（应为 Windows ACPI 侧注册，非 qcpep）。
  - 对比 qcpep8350.sys `0x283644–0x283724`：qcpep 构造 pi 为 **ver=2 size=0x20 flags=1**，AcceptDevice=qcpep+0x750c0、AcceptProcessor=qcpep+0x941a0（受 0x2836d4 特性位 `0xfb1d0(9,…)` 门控，否则 0），ki=qcpep+0x222da0 (ver=2 size=0x58)；全文件仅此一处调 `PoFxRegisterPluginEx`（IAT 0x1992e8，交叉扫描唯一引用在 0x28371c）。设备当前 PoFx 链中**不存在 qcpep 的 v2 插件** → qcpep 的注册函数 0x282b48 未被触发（或未执行到），Windows PPM 拿不到处理器能力，PPI 一直是 ACPI/默认值 1498/710/845。odinpep 的 EPSS 投票（v14 起）已独立把硬件推到 dom0 1804 / dom1 ~2150 / dom2 ~2265MHz。
  - **venv/Enum 证据**（H43 `SYSTEM.pull`）：`ACPI\QCOM1A17`（`VEN_QCOM&DEV_1A17&SUBSYS_MTP08350`、`PNP0D80`）即原 PEP 设备，现 `Service=odinpep`（本次历史改绑的结果）——所以 qcpep 从未被 PnP 启动其 PEP 设备；当前实际绑定 qcpep 的只有 3 个 tsens 设备（`QCOM1A58\1`、`QCOM1A5A\64`、`QCOM1ABF\1`，DeviceDesc "Qualcomm Temperature Sensor Device"）。`System.evtx` 中无 qcpep/QCOM1A17 相关报错事件（`forensic/System.evtx` 已拉取；旧摘要中"18 个设备绑 qcpep"实为 INF 匹配项而非当前枚举实例）。
- **v16 早启动失败原因回看**（`odinpep.c.bak_v16`；**更正此前摘要中的回调签名误述**）：WDK `PEPCALLBACKNOTIFYDPM` 本来就是 2 参数 `(ULONG Notification, PVOID Data)`，ntoskrnl `0x1402cdf70` 也是 `w0=notif, x1=Data` 2 参调用，因此 v16 的 `OdinPepAcceptDevice(ULONG, PVOID)` 签名**没有写错**。v16 真正致命点是：① 对 `PREPARE_DEVICE(0x01)` 返回 `FALSE` → `0x1402cdf70` 走 `KeBugCheckEx(0x605,1,plugin,0)`；② `QUERY_CAPABILITIES` 设 `FeedbackCounterCount=0`（后续 fxppm 要求 ≥1 并找 FREQ/PERF 计数器）；③ 未覆盖 0x06/0x07/0x08/0x14 等通知（fxppm 对这几个失败直接 `KeBugCheckEx(0x143)`）；④ 连续/离散模型自相矛盾且 `PepHandleUid` 直接解引用 `Handle+0xb0` 不安全。v17b 已按 WDK `pep_x.h` 与 qcpep/fxppm 反汇编精确重写（见 §285）。
- **下一步**：odinpep v17b 已部署 roundH44，待设备回 TWRP 后拉取结果验证。详见 `roundH44/`。

## §285 odinpep v17b（合法 PoFx PEP 插件 + 离散性能状态）：反汇编定稿、构建、H44 部署
- **关键规格核对（本轮反汇编 ntoskrnl/qcpep/fxppm）**：
  - `PoFxRegisterPluginEx`（ntoskrnl `0x140525710`）：ki `Version=2 Size=0x58`（要求 Size>=0x58）；pi `Version=2 Size=0x20`（v2 只要求大小>=0x18 且 AcceptDevice 非空，**不要求 AcceptAcpi**；仅 v3 才复制 +0x70）。新插件头插链表（`head=[kbase+0xd84030]`，entry `[+0]=Flink`）。
  - `0x1402cdf70` 设备选择：`AcceptDevice(1, PEP_PREPARE_DEVICE*)`；回调返回 FALSE → bugcheck `0x605`；返回 TRUE 后读 `Data+8` Accepted（非 0 选中，存 `[device+0x90]=plugin`）。
  - `0x1402ce0a8` REGISTER_DEVICE(0x03) wrapper：Data `{+0 DeviceId(PCUNICODE_STRING), +8 KernelHandle, +0x10 Register, +0x18 DeviceHandle(out), +0x20 DeviceAccepted(out ULONG)}`；v2+ 插件要求 `Register!=0`；回调返回 FALSE → bugcheck `0x605`。成功后 `0x1402cb9fc stp plugin,DeviceHandle -> [POHANDLE+0x40/+0x48]`，之后 `PoFxProcessorNotification` 传 `x0=[POHANDLE+0x48]`（即我们签发的 PEPHANDLE）。
  - fxppm 性能初始化强校验：`FeedbackCounterCount>=1`；每 counter `NominalRate!=0`、`Type<=1`、`flags&0x78∈{0,8}`、`flags<0x100`、`DiscountIdle(bit7)=1 ⇒ Affinitized(bit0)=1`（qcpep flags=0x83/0x8B 合法）；`QUERY_PERF_CAPABILITIES` 需 `Highest>=Nominal>=LowestNonlinear>=Lowest && Lowest!=0`；离散表 `States[0..N-1]` 必须**严格递减**、全部在 `[Lowest,Highest]`、且必须分别命中 Highest/Lowest/LowestNonlinear/Nominal 四个值，`Performance==Nominal` 的状态其 `Frequency` 必须等于 FREQ counter 的 `NominalRate`（否则 WPP reason 25）。fxppm `QUERY_FEEDBACK_COUNTERS` wrapper 传入缓冲 `4+2*8` 字节，Counters 从 `Data+4` 开始；`0x01` capabilities wrapper 会预写 `Data+0xC` 一个额外字节，我们只改写 0..0xB（不破坏 +0xC）。`0x30 QUERY_PROVISIONING_SOC_IDENTIFIER` 非致命（qcpep 也不支持，返回 FALSE）。
  - qcpep 参考：COORD_TYPE 全局 `[0x1401c2984]=2 (HW_ALL)`，`QUERY_DOMAIN_INFO` 在 HW_ALL 时 `AffinitizePerfSet=1`；`PERF_SET_STATE` Desired=0 为最高档、映射 LUT 索引 `N-1-Desired`；`FEEDBACK_READ` 用 ARM64 系统计数器/PMCCNTR 计算相对计数。
- **代码实现（`kmd/odinpep/odinpep.c`，备份 `odinpep.c.bak_v17a`）**：
  - 新增 PEP 结构 typedef + 全部 `_Static_assert`（PEP_INFORMATION 0x20 / KI 0x58 / REGISTER_DEVICE 0x28 字段偏移 / Counters@4 / Discrete.States@8 / PBUF 0x18 等）。
  - `OdinPepAcceptDevice(ULONG,PVOID)`：**任何 DPM 通知永远返回 TRUE**（避免 0x605）；`0x01 PREPARE_DEVICE` 解析 ACPI DeviceId ASCII（`OdinUsToAscii`+`OdinCpuFromId` 匹配 `CPU[0-7]` 且后随结束/`.`/`\\`/`_`/空格），CPU 设备回 `DeviceAccepted=2` 并限速日志，其余回 0 放行（链上其它插件继续）；`0x03 REGISTER_DEVICE` 给 CPU0..7 签发 token `DeviceHandle=0x4F440000+cpu`、`DeviceAccepted=2`；`0x05 DEVICE_POWER_STATE` 置 `Complete=TRUE`；`0x07 COMPONENT_ACTIVE` 置 `NeedWork=FALSE`；其余仅限速日志后 TRUE。
  - `OdinPepAcceptProcessor(PVOID Handle, ULONG Notification, PVOID Data)`：由 Handle 解码 cpu/domain（0-3→d0, 4-6→d1, 7→d2）；实现 `0x01 CAPS`（Feedback=2, Idle=0, PerfSupported=1, Parking=0, DiscreteCount=N）、`0x09 QUERY_FEEDBACK_COUNTERS`（Counters[0] flags=0x83 FREQ / Counters[1] flags=0x8B PERF，NominalRate=最高 MHz）、`0x0A FEEDBACK_READ`（CNTVCT_EL0 真实时间差 × max/cur MHz 相对计数，cur 取 EPSS domstate lval）、`0x0B PERF_CAPABILITIES`（Highest=Nominal=state0 MHz，LowestNonlinear=Lowest=stateN MHz，DomainId=d，DomainMembers=4/3/1）、`0x0C PERF_CONSTRAINTS`（Guaranteed=最高，Reasons=0）、`0x29 QUERY_DISCRETE_PERF_STATES`（严格降序，Performance=Frequency=MHz）、`0x2A DOMAIN_INFO`（HW_ALL=2, IdleDiscounted=1, SchedDirected=1, Affinitize=1, Latency=100, Overhead=50）、`0x2B PERF_SET_STATE`（记录各 CPU Desired 状态索引，按域取最高频需求 → 写 EPSS LUT 目标到 `+0x320`，并支持 Desired=0xFF 自治模式）、`0x2C/0x2F` 返回不支持（0）、`0x21` TRUE、`0x22 LPI_SUPPORTED` 返回 Override=0（沿用系统原生 _LPI 路径）、`0x06/0x14/0x07/0x08` 安全返回 TRUE（0x07 Halted=0、0x08 NeedInterrupt=1、0x14 Veto=0）、`0x0D` 及未实现通知返回 FALSE（与基线/ qcpep 一致，除 0x06..0x14 防 0x143）；所有日志限速（每类 8–110 条）避免 32KB 溢出。
  - `OdinBuildOpps()`：DriverEntry 在 OdinEpssVote 后扫描 3 域各 40 行 LUT（`+0x100+i*4`，记 `EPSS_LUT` 30 行原始行日志），筛选 `src!=0 && lval>0 && v!=0/0xffffffff` 按 lval 去重（保留首次 lut idx）降序排序，`MHz = lval*192/10`，存 `g_PepDom[d].Opps[]`；任一域 <2 档则 `g_PepPerfOk=0`。日志 `PEP_OPPS`/`PEP_OPP_DONE`。
  - `OdinPepRegisterPlugin()`：`pi={Version=2,Size=0x20,AcceptDevice=OdinPepAcceptDevice,AcceptProcessor=OdinPepAcceptProcessor}`、`ki={Version=2,Size=0x58}`，`PoFxRegisterPluginEx(&pi,1,&ki)`，记录 `PEPREG` status/plugin 指针。EPSS 增加 `g_EpssTargetValid[]` 以支持 LUT 索引 0 合法写入（原以 0 为未设哨兵）。`OdinPepDiag` 增加 `PEPREGDIAG/PEPCALL/PEPSTATE`。
  - 构建：仅原有 2 条 unused warning；`odinpep.signed.sys` **40912B md5 `f4854544c0422f601c25b786223a5776`**（`.data` VirtualSize 0xaf0c raw 0x200，bss 零填；.text 0x7670）。
- **roundH44 部署（`out/umdtest/roundH44/`，日志 `deploy_h44.log`）**：`000-h44.cmd` 纯 CRLF md5 `1f0ba68932003f87acb29d0cde275517`（仅等 dwm+explorer→pwrdiag→peplog→reg query Processor；无任何关机/重启命令）；`deploy_h44.sh` 校验设备 odinpep=v17a `bef162c9…`、备份 v17a 到 `kmd_prev/odinpep66.v17a.sys.bak`、部署 v17b `f4854544…` + pwrdiag `834c4000…` + peplog `d4a45825…` 到 `C:\woa-diag\h44\`（不动 UMD/KMD/VSS/qcvss），ESP 仅留 `000-h44.cmd`（md5 一致；ESP 剩 12KB 满但写入成功），`fix_system_aud88.py` 后 SYSTEM md5 `318f028735c22617c5ec8da8a659d3d2`（EarlyAttempts=0/RebootAtSec=0 校验通过，删 LOG1/2），umount + `fsck.fat -a` ESP，**04:17:29 `fastboot set_active a` + `boot out/umdtest/roundAUD99/uefi-odin-woa-AUD88.img` OKAY**。结果待设备回 TWRP 后运行 `pull_h44.sh`（已修正旧 pull 脚本：`setopt NULL_GLOB`、`LC_ALL=C tr`、`mount.ntfs -o ro`、mkdir 挂载点）拉取 `h44/status.txt,pwrdiag.txt,peplog.txt,regproc.txt` 与 forensic。未验证前不宣称 CPU 高频完成。


## §286 H44（odinpep v17b）早启动崩溃取证 + v17c IRQL-safe 修复与构建 + 脏 NTFS 只读阻塞（2026-12-20 04:18–04:27）

- **H44 pull 结果（`out/umdtest/roundH44/pull_h44.log`，输出 `out/umdtest/roundH44/out/{h44,journal,forensic}`）**：
  - `out/h44/` 仅有先前部署的 `pwrdiag.exe`、`peplog.exe`，**无 `status.txt/pwrdiag.txt/peplog.txt/regproc.txt`**；`Q2qGpu/entry.jsonl`、`ProgramData/topaz/*`、`System.evtx`（mtime 2026-12-19 19:52:25 UTC）、`SYSTEM.LOG1`（19:52:33 UTC）均仍是 H43 时间；无 MEMORY.DMP，Minidump 仅旧 `121926-15109-01.dmp`，LiveKernelReports 仅旧目录。H44 于 04:17:29 boot，约 62s 后已在 recovery → 与 H42 相同的**早启动崩溃**（用户态/日志未落盘）。
  - 设备 md5 确认：`odinpep66.sys`=v17b `f4854544c0422f601c25b786223a5776`、`kmd_prev/odinpep66.v17a.sys.bak`=`bef162c94df2f521a418914681bad991`、`odinpep66.v16.sys.bak`=`b861e45a80869b9185cb2d18d95704e1`、`bak_pwr5`=`5863d4799daf368c9e98abfd59c96d71`、ESP `000-h44.cmd`=`1f0ba68932003f87acb29d0cde275517`；SYSTEM pull 确认 EarlyAttempts=0/RebootAtSec=0。
- **反汇编核对（`/private/tmp/ntoskrnl_odin.dis`、`fxppm_odin.dis`、WDK `pep_x.h`）**：
  - `PEP_INFORMATION`（v2 需 Size>=0x18 且 AcceptDevice!=0；AcceptProcessor@+0x10，AcceptAcpi@+0x18 仅 v3 复制）与 `PEP_KERNEL_INFORMATION_V2`（Size>=0x58，Plugin 输出@+8）结构符合；`PoFxRegisterPluginEx`（0x1405232B0→0x140525710）把 Flags 存 plugin+0x18，**flags=1 会置 `PEP_FLAG_WORKER_CONCURRENCY`**，v17c 改传 0。`PoFxProcessorNotification` 确为 `AcceptProcessor(handle, Notification, Data)` 2 参回调。
  - **最可能崩溃点**：v17b `LogAppendRaw()` 用 `KeAcquireSpinLockRaiseToDpc`，而 PEP PPM 回调可达 **HIGH_LEVEL**（如 0x06 IDLE_COMPLETE、0x07/0x08/0x14、默认日志分支）；且 `PERF_SET_STATE(0x2B)` 持 `g_PepLock` spinlock 做 OdinEpssApply/MMIO 读，非法 IRQL 导致早崩。其他已核对项：AcceptDevice 对全部通知返 TRUE 避免 0x605 包装；fxppm 强校验包装（0x06/0x14/0x08/0x07）均 TRUE；`QUERY_CAPABILITIES` 预写 Data+0xC 不受影响；discrete 验证的 Opps 严格降序/NominalRate==Frequency 满足；次怀疑点保留 fxppm `0x14002bab0`（[buf+0xC] > 预期计数 → KeBugCheckEx 0x143,2）与反馈读取布局。
- **odinpep v17c 实现（`kmd/odinpep/odinpep.c`，备份 `odinpep.c.bak_v17b`；`ntoskrnl.def` 增加 `KeGetCurrentIrql`）**：
  - 新增 `HI_LOG_CAP 8192` / `g_HiLog` / `volatile ULONG g_HiLogLen` 与无锁 `HiLogAppend`（`__atomic_fetch_add` 预留 + MemCopy）；`LogAppendRaw` 开头 `if (KeGetCurrentIrql() > 2) { HiLogAppend(s,n); return; }`，否则走原 spinlock。READLOG 先 flush pending + `OdinPepDiag()`，若 `g_HiLogLen>0` 追加 `--- HI-IRQL LOG ---` 与内容再复制日志。
  - `g_EpssPending[3]` 原子待办位：PEP 回调不再做持锁写；`PERF_SET_STATE(0x2B)` 去掉 spinlock，用原子更新 `g_PepCpuDes[cpu&7]` / `g_PepCpuValidMask`，按域取有效 CPU 最小状态索引为 best，原子记录目标/`g_EpssTargetValid`，若 `irql<=2` 立刻 `OdinEpssApply(d)`，否则置 `g_EpssPending[d]=1`；日志读 MMIO hw/lv 仅在 IRQL<=2 时进行（否则填 0xff），日志全部经 HiLog 安全路径。`OdinPepAcceptProcessor` 入口在 IRQL<=2 时 `__atomic_exchange_n` flush pending 并 `OdinEpssApply`；`IOCTL_ODINPEP_EPSS` 处理前也 flush。
  - `0x09 QUERY_FEEDBACK_COUNTERS` 改为 `orig=q->Count`，`req=min(orig,2)`，用 `(PEP_PROCESSOR_FEEDBACK_COUNTER *)(Data+4)` 填前 2 项，若 `2<orig<=64` 清零多余项；`OdinPepRegisterPlugin` 调 `PoFxRegisterPluginEx(&pi, 0ULL, &ki)`；版本串 `"odinpep v17c (v14 base + IRQL-safe PoFx PEP plugin + discrete perf states) DriverEntry start"`。
  - 构建：`./kmd/odinpep/build.sh` 成功（仅原 2 条 unused warning `v`/`g_EpssThreadStarted`）；`odinpep.signed.sys` **39376B md5 `a84883ba8e0e09493185c0b9931ec700`**（`.text 0x7074/.rdata 0xeb0/.data raw 0x200/.pdata 0x100/.reloc 0x24`，imports 含 `KeGetCurrentIrql`、`PoFxRegisterPluginEx`）；已复制 `out/umdtest/roundH45/odinpep66.v17c.signed.sys`。
- **干净 roundH45 准备（`out/umdtest/roundH45/`）**：`000-h45.cmd`（CRLF ASCII 1303B，27 行，md5 `49646dc75dfd7162ca71497c584d9635`，无 shutdown/watchdog，流程 boot_start→等 dwm/explorer≤30 轮→pwrdiag→peplog→reg query Processor→exit）；`deploy_h45.sh`/`pull_h45.sh` 已写好（`zsh -n` 通过）。
- **H45 部署首次失败：NTFS 脏卷拒 rw**：`deploy_h45.sh` 在 `mount.ntfs -o rw` 报 `The disk contains an unclean file system (0, 0). Metadata kept in Windows cache, refused to mount. Falling back to read-only mount...` → `WIN_NOT_RW ABORT_PREP`，未 boot。反汇编 + 拉取 ntfs-3g 2022.5.17 `libntfs-3g/volume.c` 确认：`ntfs_volume_check_logfile()` 当 `$LogFile` unclean 且 restart page `major_ver==2 && minor_ver==0` 时设 `errno=EPERM`；`ntfs_device_mount()` 对 cached metadata **始终拒绝**（`(!(flags & RECOVER) || errno==EPERM)` → 若带 `NTFS_MNT_MAY_RDONLY` 则回退 ro），故 `recover`/`norecover`/`force`/`remove_hiberfile` 等选项均无法使其 rw（`mount.ntfs` debug 输出证实 cmdline `rw,recover` 仍 `Could not mount read-write, trying read-only`）。TWRP kernel 仅 `fuseblk/fuse`、无内核 ntfs3 驱动；仅 `/system/bin/fsck.ntfs`（即 ntfsfix，禁止使用），不得调用。

## §287 H45 脏 NTFS 原始簇原位部署 odinpep v17c + 04:28:48 boot（2026-12-20 04:28–04:29）

- **原始簇原位方案（沿用 PWR4 已验证做法，不改 MFT/元数据、不经 rw 挂载、不 fsck）**：
  - **精确尺寸重签**：原 v17c 签名 39376B 小于原驱动 real size 40912B；为保持 MFT real size 不变且 Authenticode 签名位于 EOF，将 unsigned `kmd/odinpep/odinpep.sys`（35840B）零填充 1536B 至 37376B，再 `osslsigncode sign`（pki/chain.pem+leaf.key）得到 **`out/umdtest/roundH45/odinpep66.v17c.40912.signed.sys` 精确 40912B、md5 `6936b439f437550695ff3fbd5876f972`**；osslsigncode verify 显示 current/calculated message digest 均为 `39185258EE4A0B1B5233111CA648B925A8656E9B07A5FFFDF853CCDB3DDCE1ED`（仅因 lab 根证书非系统信任链报 Failed，与 v17b/v17c 原签名一致），签名有效；节表与原 v17c 相同。
  - **`raw_patch_h45.py`（roundH45，待机 recovery 执行）**：确认 adb=recovery 并 `umount /mnt/win`；读 `/dev/block/sda35` 4Kn NTFS（cluster=record=4096，mft_lcn=4）MFT record 1470（lcn `4+1470`）：flags=0x1、rn2=1470、names `['ODINPE~1.SYS','odinpep66.sys']`、无 attrlist、unnamed $DATA nr start_vcn=0 last_vcn=9 alloc=40960 real=40912 runs `[(0,10,7056663)]`；读当前簇 md5 确认 v17b `f4854544…`（并本地备份 `/private/tmp/odinpep66.v17b.fromdisk.bin`）；将新 40912B + 48B 零填充为 40960B，`adb push` + `dd of=/dev/block/sda35 bs=4096 seek=7056663 count=10 conv=notrunc; sync`；回读前 40912B md5=`6936b439…` MATCH、padding 全零、MFT record 1470 原始字节未变 → `RAW_SWAP_OK`。再次只读挂载 NTFS 验证 `odinpep66.sys` md5=`6936b439…`、h44 exes 未变。
  - **SYSTEM hive（只读拉取校验，未写回）**：拉取 `SYSTEM` md5 `e51288f00c34e9aac452da86bdb4ebd1`（30265344B）；用 `regf_locate.Regf` 只读校验所有强制安全项**已满足**：`Services\Q2qA660Pnp\Parameters` EarlyAttempts=0/RebootAtSec=0；`wuauserv/UsoSvc/WaaSMedicSvc/DoSvc/BITS/TrustedInstaller` Start=4；`Enum\ACPI\QCOM1A1B\1` ConfigFlags=1/EarlyAttempts=0/RebootAtSec=0；ADSA/ADCM ConfigFlags=1 → `SYSTEM_SAFE_OK`，无需修改 hive 内容（`SYSTEM.LOG1`(2387968B)/`LOG2` 保留由 Windows 启动时自行 replay）。
  - **复用既有 exes + 新 cmd**：`C:\woa-diag\h44\pwrdiag.exe`=`834c4000…`、`peplog.exe`=`d4a45825…` 已验证与 H45 预期一致，避免在脏 NTFS 新建文件；`000-h45.cmd` 改为调用 h44 的 exe、仍输出到 `C:\woa-diag\h45\`（Windows 自行创建目录/文件），CRLF ASCII 1303B 27 行，md5 **`338e8e2fc1fb8727f0246a6c75bd3c52`**（原版备份 `000-h45.pre-raw.cmd`），无 shutdown/watchdog。
  - **ESP + boot**：`mount /dev/block/by-name/esp /mnt/esp rw`，清 `OdinQueue/*.cmd` 写入 `000-h45.cmd` md5 校验一致（ESP 12KB free），`umount` + `/system/bin/fsck.fat -a`；**04:28:48 `fastboot set_active a` + `boot out/umdtest/roundAUD99/uefi-odin-woa-AUD88.img` OKAY → BOOT_SENT（日志 `out/umdtest/roundH45/deploy_h45_raw.log`）**。04:29:03 设备已离开 fastboot、尚未见 adb（正在启动），结果待观察/拉取；未验证前不宣称 CPU 高频/硬解/原神完成。

## §288 H45（odinpep v17c）结果：仍早退回 recovery（~75s），但已推进到 Q2qA660Pnp DriverEntry（2026-12-20 04:30–04:31）

- **设备/启动结果**：04:28:48 `fastboot boot AUD88` OKAY，04:29:33 设备既非 adb 也非 fastboot，**约 04:30:03 已回 TWRP/recovery**（~75s，较 H44 的 ~62s 略长）。`pull_h45.sh` 已执行（日志 `out/umdtest/roundH45/pull_h45.log`，输出 `out/umdtest/roundH45/out/{h45,journal,forensic}`）。
- **无用户态/命令行/转储证据**：`out/h45/` **不存在**（`C:\woa-diag\h45` 未创建，status/pwrdiag/peplog/regproc 全无）；`Q2qGpu/entry.jsonl`、`entry-prev.jsonl` mtime 仍 H43（19:52）；`System.evtx` mtime 仍 19:52:25；`C:\Windows\MEMORY.DMP` 无；Minidump 仅旧 `121926-15109-01.dmp`；LiveKernelReports 均为旧文件 → 未到桌面/cmd，未到 Q2qGpu journal open，未生成新崩溃转储/事件日志。
- **但 H45 明显写入了 SYSTEM 并跑到了 Q2qA660Pnp KMD DriverEntry**：
  - 拉取 `out/forensic/SYSTEM.pull`：md5 **`697de59bc84e3bc3b0fe2bc4b89eacf4`**（30265344B），H45 前为 `e51288f00c34e9aac452da86bdb4ebd1`；`SYSTEM.LOG1` 2387968B → **32653312B**，`SYSTEM.LOG2` 0 → **20480B**（mtime 仍显示 19:52:33，RTC 不可靠）。
  - `hivexget` 读取 `Services\Q2qA660Pnp\Parameters`：**EarlyAttempts 0→1**（Diag/Tick/Stage=3 等不变）。源码 `kmd/q2qa660/q2q_gmu_cold_pnp.c.inc:158-198` `q2q_early_attempt_gate()` 在 Q2qA660Pnp `DriverEntry` 中递增该值（`n>=2` 拒绝加载，n++ 并 flush）；`q2q_early_note` 写 `REG_OPTION_VOLATILE` 的 `EarlyDiag`（掉电不落盘）。**H44 后仍为 0 → H44 未执行到 Q2qA660Pnp DriverEntry；H45 执行到了**，证明 v17c 修复了 v17b 的极早崩溃，但仍在 Windows 启动早期崩溃。
  - H44（`out/umdtest/roundH44/...`）vs H45 SYSTEM 值 diff（104520→104641 vals，379 处变化）：除 EarlyAttempts 0→1 外，关键为 `Control\DirtyShutdownCount 202→203`、`PrefetchParameters\BootId 598→600`、`Session Manager\Memory Management\ExistingPageFiles` 被删、ACPI `QCOM1A17\2&daba3ff&0` 与 `QCOM1A1B\1` 属性时间戳更新、大量 Autologger `{GUID}\Status None→0`（正常启动过程）；`Services\odinpep` 未变。无明确导致复位的新配置错误。
- **结论**：odinpep v17c 仍触发早期异常复位（未到用户态、未落 evtx/dump/journal），剩余触发点可能在后续 PEP PPM 回调（离散/反馈/Perf 路径或 fxppm 校验）、PnP 设备启动（ACPI\QCOM1A17 绑定 odinpep 的 StartDevice/AddDevice）或 GPU KMD StartDevice。下一步以极简安全 PEP 插件做 v17d 二分定位。
- **风险提醒（下轮 boot 前必须处理）**：SYSTEM `EarlyAttempts=1`；下次 Q2qA660Pnp DriverEntry 会 1→2（仍允许），再下一次 n>=2 将直接拒载。当前 NTFS 仍为脏卷（不能 rw 挂载，严禁 `fsck.ntfs`/`ntfsfix`），下轮部署前须用原始簇原位方式复位 EarlyAttempts=0（并谨慎处理 SYSTEM.LOG1/LOG2 的 replay 影响，切勿用 fsck）。未验证前不宣称 CPU 高频/硬解/原神完成。


## §289 H46（odinpep v17d 实时日志线程 + SYSTEM clean-hive 原始簇修复）结果（2026-12-20 04:47–04:49）

- **部署**：`out/umdtest/roundH46/`。`raw_fix_system_h46.py` 以只读 pull 校验 pre `SYSTEM` md5 `697de59bc84e3bc3b0fe2bc4b89eacf4`（seq1=0x5008 seq2=0x5007 dirty，EA=1 @0x1cd1084）→ 置 `EarlyAttempts 1→0`、`Seq2:=Seq1=0x5008` 使 hive clean（规避旧 LOG2 seq 0x5007 中 EA=2 replay）、重算 header checksum `0x9c42563c→0x9c425633`，new md5 `f0860ca7b40c6920deedba6e1ad55f3f`；只 raw dd 改 vcn0 与 vcn 0x1cd1 两簇（MFT rec 2201 字节未变、回读/再挂载校验 `SYSTEM_RAW_FIX_OK`）。`raw_patch_h46.py` 校验 old md5 `6936b439…` → new v17d `a1ba83c31f3a8bad0f1248703b394001`（40912B，MFT rec 1470，lcn 7056663 10 clusters，`RAW_SWAP_OK`）。`000-h46.cmd` 1697B（md5 `c71d4ff6b87ae596bb80169962ccb292`，纯 CRLF ASCII 无 shutdown/watchdog，输出 `C:\woa-diag\h46`），ESP rw 更新+`fsck.fat -a`，**04:48:25 `fastboot set_active a` + `boot AUD88` OKAY**。
- **结果（~04:49:23 回 TWRP，~58s）**：`out/umdtest/roundH46/pull_h46.log` / `out/forensic/`：`C:\woa-diag\h46\` 与 `peplog_h46.txt` **均不存在**；Q2qGpu journal 仍 4 行 md5 `ae0914c6…`（entry.jsonl mtime 19:52:47Z）。`SYSTEM.pull` md5 **`55e9a067bcd434975be13a9bed3e056c`**（seq1=0x5009 seq2=0x5008 clean=False，main EA=0）；新 `SYSTEM.LOG1` 1892352B 含 entry seq 0x5008（206 脏页，0x1cd0000 页 EA=**1**）→ **证明 clean-hive 技巧生效：旧 LOG2 EA=2 未被 replay，Windows 从 EA=0 启动后 Q2qA660Pnp DriverEntry 跑到并递增 EA 0→1**。v17d 无日志根因：`ZwCreateFile` CreateDisposition 写成 `0x4`（FILE_OVERWRITE，仅对已存在文件有效），新文件 `peplog_h46.txt` 不存在时恒失败 `STATUS_OBJECT_NAME_NOT_FOUND`。

## §290 H47（odinpep v17e：FILE_OVERWRITE_IF + 备用路径 + AddDevice 重试）结果（2026-12-20 04:49–04:51）

- **v17e 构建**：备份 `odinpep.c.bak_v17d`；`CreateDisposition 0x4→0x5`（FILE_OVERWRITE_IF），双路径 `\??\C:\woa-diag\peplog_h47.txt` / `\SystemRoot\System32\LogFiles\peplog_h47.txt`，新增 `g_LiveStarted`+`OdinLiveStart()`（DriverEntry 与 OdinPepAddDevice 均调用，PsCreateSystemThread 失败可重试），日志头写 `p=0/1`；unsigned 31232B（.text 0x5c7c rdata 0x1170 data 0x200 pdata 0x138 reloc 0x24）零填充到 37376 后签 40912B，md5 **`000a18d37a0d269c253682aa13a5b4e0`**，反汇编确认 `ZwCreateFile` 参数 x1=0x100002, x5=0x80, x6=3, x7=5, stack 0x62/0/0, OA Length=48 Attr=0x240 正确。
- **部署**：`out/umdtest/roundH47/`；`raw_fix_system_h47.py` 校验 pre `55e9a067…` → clean `a2446a1d69f3acb71aa2811ee84fdfd3`（seq1=seq2=0x5009，EA=0）；`raw_patch_h47.py` old `a1ba83c3…`→new `000a18d3…`（`RAW_SWAP_OK`）；`000-h47.cmd` md5 `158c894445197b39f5a48878580001a6`（另加 copy `LogFiles\peplog_h47.txt` 快照），ESP rw+`fsck.fat -a`，**04:50:44 `fastboot set_active a` + `boot AUD88` OKAY**。
- **结果（~04:51:41 回 TWRP，~57s）**：`out/umdtest/roundH47/pull_h47.log`：`C:\woa-diag\peplog_h47.txt`、`LogFiles\peplog_h47.txt`、`C:\woa-diag\h47\` 经 ntfs-3g ro 均 **不存在**；但 `Q2qGpu/entry.jsonl` 与 `entry-prev.jsonl` 更新为 19:52:53/19:53:00 UTC（4 行内容同 md5 `ae0914c6…`），`SYSTEM.pull` md5 **`ae6e89691766b31a6029472cedfc1702`**（seq1=0x500a seq2=0x5009，main EA=0；新 LOG1 1892352B entry seq 0x5009 含 0x1cd0000 页 EA=1）；设备 `odinpep66.sys` md5 `000a18d3…` 确认已部署 v17e。

## §291 H47 日志从 MFT record 2659 恢复（v17e 实际工作）+ odinpep v18 构建 / roundH48 准备（2026-12-20 04:52–04:56）

- **整盘 MFT 取证**：拉取 `/private/tmp/mft_h47.bin`（1174405120B，`ntfs_raw` 解析 cluster=4096 record=4096）扫描 UTF-16LE 文件名命中 `peplog_h47.txt` 唯一文件记录 **record 2659**（短名 `PEPLOG~1.TXT`，父目录 rec 195041 = `woa-diag`）；该记录 `$DATA`（unnamed）为 **resident 3621B**（record flags=1，bytes_in_use 4064/4096，$DATA attr 3648B）。提取得 `/private/tmp/peplog_h47_resident.txt`（已另存仓库 `docs/evidence/peplog_h47_resident.txt`）。
- **恢复出的日志证明 v17e 正常打开并写入**：开头 `=== LIVE OPEN p=0 tries=30 ok=1 ===`（线程重试 30 次 ~0.9s 后成功打开 `\??\C:\woa-diag\peplog_h47.txt`），随后是 `odinpep v17e ... DriverEntry start`、`\Device\QCOM_PEPDriver ready`、`LIVE_THR a0=0x0 a1=0xFFFFFFFF8000025C`（PsCreateSystemThread STATUS_SUCCESS）、`EPSS_DOM`×3、`EPSS_SET`×3（dom0=15/dom1=15/dom2=20，后续回读 0x0F/0x0F/0x14）、`DRV_EPSS_DONE a0..a2=1`、`EPSS_LUT`（dom0 10 行、dom1 10 行、dom2 5 行）与 `PEP_OPPS`（dom0 N=15：a2=`0x00070C000F` 即首项 1804MHz/idx15，a3=`0x0001930001` 末项 403MHz/idx1；dom1 N=16：a2=`0x0973000F` 首项 2419MHz/idx15，a3=`0x02C60000` 末项 710MHz/idx0），内容在 dom2 第 6 行 `EPSS_LUT a0=0x0000000000000002 a1=0x...0014` 处截断（resident 容量/崩溃读写边界），未及 `PEP_OPP_DONE/PEPREG/EVT/HB`。
- **为何 ntfs-3g 看不到**：NTFS 新建小文件为 MFT resident；本次启动 `$LogFile`（从 rec 2 提取，67108864B）位于 LSN ~0x3f3064a26–0x3f3072f76，其中 0x3275e0 保存 rec 2659 初始副本（`$DATA resident vlen=0`）、0x3278c4/0x327afc 保存 `woa-diag` 目录索引事务（含 `peplog_h47.txt`），MFT main record 与目录项更新均在 `$LogFile` 中未 checkpoint；TWRP 的 ntfs-3g 只读挂载不 replay 日志，因此看不到。**结论：v17e 机制有效，H47 崩溃发生在 DriverEntry 的 OdinBuildOpps 日志/构建阶段（或紧随其后）**。
- **odinpep v18 设计/构建**：备份 `kmd/odinpep/odinpep.c.bak_v17e`（v17e md5 `52a86c66…`）。v18 日志线程改为打开**既有非驻留大文件**（`\??\C:\woa-diag\topaz_prev\umd-1708.log` / `umd-1712.log` / `umd-1696.log`，MFT rec 42774/42482/42726，alloc 851968–917504B，已确认本地有备份 `out/umdtest/roundG1/out/diag/topaz_prev/umd-1708.log` 等），CreateDisposition=1(FILE_OPEN)，固定上限 `LIVE_MAX_BYTES=700000`，每次写完追加 `<ODIN-EOF>\r\n` sentinel（可在崩溃后直接从 raw cluster 找到有效数据结尾），EVT ring 每 loop(~30ms) drain，HB/HB2 每 16 loops(~480ms)；日志头 `ODINPEP18 LIVE OPEN p=...`。编译 unsigned 31232B md5 `752275b741e72389e15498acb3abcdc8`，pad 37376 → signed 40912B md5 **`629f7b666c01d325f3263f87da007958`**（`out/umdtest/roundH48/odinpep66.v18.40912.signed.sys`）。
- **roundH48 准备（未部署）**：`out/umdtest/roundH48/raw_fix_system_h48.py`（pre md5 `ae6e89691766b31a6029472cedfc1702`→dry 新 clean md5 `366b86c3834eb47d5ff681fe7ee0aba0`，seq1=seq2=0x500a，csum 0x9c425633）；`raw_patch_h48.py`（old `000a18d3…`→new `629f7b66…`）；尚未生成 `000-h48.cmd`/deploy/pull 脚本，未部署。后续 H48 需先确认 `umd-1696/1708/1712.log` 备份存在并可覆盖（本地已有 umd-1708/1712 备份，umd-1696 需确认），然后按既有原始簇流程部署，运行后以 raw cluster 读 sentinel 恢复实时日志定位崩溃点（当前最可疑：OdinBuildOpps 后 `OdinPepRegisterPlugin` 或 PEP 回调）。
- **封存**：用户要求将现有成果保存封存入仓库；本次将源码/脚本/文档/证据/Mesa 补丁纳入 git（大二进制、厂商驱动/固件、密钥、设备/日志归档本地 out/backup/logs/cfgstage 等按 .gitignore 排除）。详见仓库 `docs/` 与 `archive/`。
