# odin GPU 阶段：2026-12-10 夜间自主实验记录（草稿，收尾时并入主台账）

工作目录 `<repo>`，设备 `ODIN_SERIAL_PLACEHOLDER`，
每次实验都走：改离线 SYSTEM hive → push → `sync; umount; fsck.ntfs -n` → `fastboot boot uefi` → 自动回 TWRP → 读结果。

## 1. 已否定的假设（本轮新增）

| 假设 | 做法 | 结果 |
|---|---|---|
| `0xC000026C` 是 KMDF stub 直接返回的常量 | 在 `WdfLdr.sys`(66 KB)、`Wdf01000.sys`(863 KB)、`qcdxkm8350.sys`(3.2 MB) 里逐字节搜 `6C 02 00 C0`，并反汇编搜 `#0x26c` / `movk #0xc000` | **三处都没有**。`WdfLdr`/`Wdf01000` 里只有 `0xC000009A`、`0xC000001D` 两个常量 |
| 26C 来自 ntoskrnl 的驱动加载路径 | 搜 `ntoskrnl.exe`：7 处命中，可解析的分别是 `hwpolicy.sys` 资源检查（INIT 段，返回 26C，和 GPU 无关）和一张状态映射表（把 26C 作为**输出**值） | **未定位生成点**；26C 不是"KMDF 绑定失败"那么简单的解释 |
| qcdx 缺 `KMDF_VERSION_RC` 资源 | 写 PE 资源解析器比对 | qcdx 只有 `RT_VERSION(16,1,1033)`；**能正常工作的 `qcpep8350.sys` 也只有 `RT_VERSION`** ⇒ 资源不是必要条件 |
| `ImagePath` 用 REG_SZ 导致找不到文件 | 把 `odinwdfreg` 的 ImagePath 从 REG_SZ 改成 REG_EXPAND_SZ（与所有 in-box 驱动一致），Start=2 | 仍然 `win32exit=2`（ERROR_FILE_NOT_FOUND），**不是值类型问题** |
| 自建驱动 Start=1 失败是我们独有的 | 看 SCM 7026 | 同一台机 in-box 的 `dam` / `uiomap` / `WdFilter` 也"未加载" ⇒ 这个阶段整体不可靠，不能拿它下结论 |

## 2. 新的硬数据：KMDF 绑定版本

qcdx 和 qcpep 的 KMDF stub 都以同样方式调用 `WdfVersionBind(DriverObject, &regPathCopy, &bindInfo, &globals)`。
`bindInfo` 里的 `+0x10 = 1`（major）、`+0x14 = minor`：

| 驱动 | bindInfo minor | 注册表 `Parameters\Wdf` | 是否工作 |
|---|---|---|---|
| `qcpep8350.sys` | **33 (0x21)** | 1/33 | ✅ 正常加载 |
| `qcdxkm8350.sys` | **25 (0x19)** | 我们之前手填 1/29 | ❌ 39 / 26C |

⇒ 之前把 QCDX 的 `Parameters\Wdf` 设成 `1/29` 是**错的**，正确值是 **`1/25`**。
（`1/29` 这个数来源是镜像里另一处 `WDF_DRIVER_VERSION_AVAILABLE_PARAMS{12,1,29}`，那是 `WdfDriverCreate` 的校验结构，不是绑定版本。）

## 3. 环境事实（真机）

- Startup 里的 `OdinGpuLab.cmd` 以**普通用户** `desktop-ia947qk\mix4` 运行，`isAdmin=False`
  ⇒ `sc.exe start` 一律 `OpenService 失败 5`。**运行时启动服务这条路断了**，所有实验只能"改注册表 + 重启"。
- 我们自建的驱动通过 SCM 一次都没加载成功过：Start=1 → `win32exit=31`，Start=2 → `win32exit=2`。
  但自建的**显示 miniport**（`odinKmdod.sys`，走 PnP）以前是能加载的（亮度就是它做的）。
- `Control\Wdf\Kmdf\KmdfLibrary\Versions\1` = `{Service:Wdf01000, Version:"1.11"}`；
  `Control\Wdf\Kmdf\1` = `{Service:Wdf01000}`。手工补 `Control\Wdf\Kmdf\1\Versions\{15..35}` 无效。

## 4. 新基础设施：内核内探针（不再依赖用户态权限）

`kmd/wds/video/KMDOD/odinprobe.cxx`（新文件，编进我们自己的 `odinKmdod.sys`）：
在 `DriverEntry` 里（`OdinTrack(L"S0_Entry",1)` 之后）调用 `OdinGpuProbe()`：

- `ZwQuerySystemInformation(11)` 取已加载模块表 → 打成 bitmask（ksecdd / dxgkrnl / WdfLdr / Wdf01000 / hal / qcpep / monitor / ntfs）
- `ZwLoadDriver` 依次加载 `odinhello`(纯 WDM) / `odinwdf115..135`(各 KMDF 版本的最小 KMDF) / `QCDXTEST`(指向厂商 `qcdxkm8350.sys` 的独立服务)，**把每个 NTSTATUS 原样记录**
- 结果写 `C:\Windows\odinkmdod.log` 和 `Services\QCDX\Parameters\S0_*`
- 带 180 s 看门狗线程：`KeBugCheckEx(0xDEAD0001)`，防止探针把启动挂死

## 5. 事故与教训

- `kmd/kmdod/build.sh` 开头 `rm -f "$OUT"/*.sys`，把我刚备份的 `odinKmdod.good.sys` 删了；
  已知可用的 110488 B 版本因此丢失（设备上只剩 2026-11-29 的 61848 B `.stage1`）。**备份要放到 out/ 之外。**
- 我在 push 前 `rm -f C:\Windows\odinkmdod.log`，把之前 DSI/亮度实验的历史日志删了。
- 注入探针后（112024 B）设备绑定仍在 `\0001`、`Service=QCDX`，但驱动**没有运行**：
  `S0_ProbeDone`/`S0_ModMask` 都没出现、`odinkmdod.log` 没被重建，系统是靠基本显示驱动起的桌面。
  **原因待查**（怀疑新二进制在 PnP 启动阶段就被拒，正在用 CodeIntegrity + 219 事件取证）。

## 6. 2026-12-10 22:30 之后的新结论（推翻第 5 节末尾的猜测）

### 6.1 「新二进制被拒」是错的 —— 失败与镜像内容无关

把 `Services\QCDX\ImagePath` 依次换成三种形态，结果完全一样（`Code 39`、219 = `0xC000026C`、
`ProblemStatus = 0xC0000034`、`C:\Windows\odinkmdod.log` 不存在、`S0_Entry` 保持 0）：

| 轮 | ImagePath | 类型 | DriverEntry 是否运行 |
|---|---|---|---|
| A | `\SystemRoot\System32\drivers\odinKmdod.sys` | REG_EXPAND_SZ | 否 |
| B | `\SystemRoot\System32\drivers\odinKmdod.sys` | REG_SZ | 否 |
| C | `System32\drivers\odinKmdod.sys`（与能工作的 `odintouch` 完全同格式） | REG_EXPAND_SZ | 否 |
| D | `\SystemRoot\System32\drivers\odinhello.sys`（10 080 B 最小 WDM 驱动） | REG_SZ | 否 |

D 是决定性的一条：**连 odinhello 都过不了 PnP 这条路**。所以不是 `odinKmdod.sys` 的 go。

### 6.2 同一个 odinhello.sys 作为 boot-start 驱动可以正常加载

`Services\odinhello` 设 `Start=0`、`BootDeadmanSec=86400` 启动一次，
回来后 `BootDeadmanSec` 变成 **0**（被 `OdinReadAndConsumeWatchdog()` 消费）
⇒ **内核能加载我们用 clang 构建的 ARM64 驱动镜像**，SCM boot-driver 路径正常。
失败只发生在 **PnP + 服务 `QCDX` 的那条路**上。

### 6.3 账户其实在管理员组，但被 UAC 过滤

`whoami /groups`（真机）：`BUILTIN\Administrators` 存在但属性是**只用于拒绝**，
`NT AUTHORITY\本地帐户和管理员组成员` 也是 deny-only，IL = Medium，`fltmc` = `0x80070005`。
⇒ 会话内没有提权令牌；不改 SAM 就永远拿不到 `sc start` / `pnputil` 权限（也不该去绕 UAC）。

### 6.4 系统自身的签名/目录状态不干净

`C:\Windows\INF\setupapi.dev.log` 里连微软自己的 `prnms009.Inf` 都失败：
`INF file hash is not present in catalog file`、`Driver package appears to be tampered`
（`0xE000024B`）。这类"整机 catalog 状态异常"会影响所有驱动包安装/校验路径，
是 26C 的候选背景之一（尚未证明与本问题直接相关）。

### 6.5 新工具：native BootExecute 实验室

`kmd/bootexec/odinboot.exe`（4096 B，subsystem NATIVE，只导入 ntdll 的
`NtLoadDriver/NtUnloadDriver/NtCreateKey/NtSetValueKey/NtClose/NtFlushKey/NtTerminateProcess`）：

- 由 `Control\Session Manager\BootExecute` 在 smss 阶段以 SYSTEM 身份运行（不需要管理员）
- 对服务名列表逐个 `NtLoadDriver`，把**原始 NTSTATUS** 写到
  `Services\odinboot\Parameters\Ld_<service>`，末尾 `NtFlushKey` 保证落盘
- 当前列表：`odinhello` / `QCDXTEST`(→ 厂商 `qcdxkm8350.sys`) / `odinwdf135`
- 这样一次重启能拿到多个数据点，且完全不碰 KMDOD 的显示路径

### 6.6 hivex 的两个坑（写给以后的自己）

- `hiveset set-sz` = REG_SZ，`set-expand` = REG_EXPAND_SZ（`setval N ...` 是另一个工具的参数形态）
- `hiveset set-multi` 会把所有参数**拼成一个字符串**；写 `REG_MULTI_SZ`（如 `BootExecute`）
  必须用 `tools/hivesetmulti.py`（libhivex 的 `hive_set_value` 结构 + `HIVEX_OPEN_WRITE=4`；
  注意真实原型是 `hivex_open(file, flags)` 和 `hivex_node_set_value(h, node, &val, flags)`）

### 6.7 设备/镜像事实（本轮核对）

- Windows 11 26100.4343，KMDF `Wdf01000.sys` 1.35 —— 对 1.25/1.33 的绑定要求都够
- `qcdxkm8350.sys` 文件版本 **29.0.0.5509**，只导入 `ntoskrnl/HAL/ksecdd/WDFLDR`（无外部依赖）
- 厂商包已在 DriverStore：`surfaceduo2_dx.inf_arm64_0e3a23bb9db59a5a`（含 `qcdxkmbase8350.bin`、
  `qcdxkmbase8350_54.bin`），`Control\Class\{4d36e968}\0000` 里 `AcpiBaseFile=qcdxkmbase8350_54.bin`
- `Control\Session Manager\PlatformExecute` 里有 `QcSkExt8350.exe`（Qualcomm 平台扩展），
  即 GPU 固件/平台初始化可能还依赖这个 exe 是否真的能跑
- 设备 ACPI 是 `REV_000F`，而 `Class\0000` 是按 `REV_1825`（`_54` 基址文件）装的 —— 基址文件可能不匹配

### 6.8 下一步（按信息量排序）

1. 读 `Ld_QCDXTEST`：如果厂商 `qcdxkm8350.sys` 在 SYSTEM 的 `NtLoadDriver` 下能返回 0，
   说明镜像本身没问题，问题100% 在 PnP 绑定这条链上（Enum/Class/属性缓存/服务键）
2. 若 `Ld_QCDXTEST = 0xC000026C`：镜像自身在此机器上不可加载，接下来按 KMDF 绑定
   （1.25 vs 1.35 的 minor 语义）、CI 状态、`Parameters\Wdf` 二分
3. PnP 侧另开一条线：把 `Enum\...\0\Driver` 指回厂商 `\0000` + `ImagePath` 指回
   DriverStore 的 `qcdxkm8350.sys`，恢复"出厂配置"看 219 是否变成别的状态码
