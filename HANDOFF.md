# odin Windows on ARM 接手说明

> 接手日期：2026-11-30
>
> 设备：Xiaomi MIX 4（`odin` / SM8350-AC / Snapdragon 888+）
>
> 当前阶段：Windows 可启动，触摸可用，USB 不可用，正在排查。
> 证据原则：区分用户实测结论、真机日志、QEMU 日志和代码推断，不能互相替代。

## 1. 30 秒接手

| 项目 | 状态 | 证据与边界 |
|---|---|---|
| Windows 启动 | 用户实测可用 | 本轮没有重新刷机或启动验证；没有保存本次真机启动日志 |
| 触摸 | 用户实测可用 | `odintouch` 是原生 ARM64 WDM/HID minidriver，ACPI ID 为 `ACPI\ODIN0001` |
| USB | 用户实测不可用 | 已取回真机 `odinusb.log`、`odintouch.log` 与 `setupapi.dev.log`；xHCI/根集线器已启动，但 PORTSC 显示 CCS=0、PLS=RxDetect |
| UEFI | 已有可构建脚本和 DEBUG 镜像 | 已核对活跃镜像使用 Windows ACPI 变体；禁用 DWC3/PHY 复位的单变量诊断镜像已通过 `fastboot boot` 临时启动，主机侧仍未出现 USB 枚举 |
| Windows 镜像 | 已有 QEMU 离线部署工作目录 | QEMU 成功不能证明真机 USB 正常 |
| 本仓库 | 只保存源码、脚本、配置和交接文档 | 不包含 Windows、厂商驱动、签名密钥、磁盘镜像或设备备份 |

**下一轮第一件事**：将设备重启到 recovery，取回本次诊断启动留下的 `C:\Windows\SystemRoot\odinusb.log`、`odintouch.log` 与 `odinhb.log`，和基线 T20 快照逐字段比较。当前驱动仍会覆盖旧日志，因此只能拿到最近一次 T20，不能据此比较 T0/T20 演化。

设备安全边界：

| 规则 | 内容 |
|---|---|
| 目标设备 | 只操作所有者指定的 MIX 4；序列号不写入公开仓库 |
| 禁止操作 | 禁止对真机执行 `fastboot flash userdata`，禁止触碰其他设备 |
| 镜像脚本 | `build-win11-image.sh` 的 `select disk 2` / `clean` 只适用于其 QEMU 三盘布局；不得对真机磁盘编号照搬 |
| 签名 | 当前使用自建测试证书和测试签名，只适合测试模式，不是生产签名 |
| 固件来源 | 厂商固件、提取物、Windows 镜像和驱动包的再分发授权尚未审核，因此不进入仓库 |

## 2. 目录与发布范围

原工作目录约 34 GB，不能整体上传。当前 Git 仅包含以下文本文件：

| 路径 | 作用 | 说明 |
|---|---|---|
| `.gitignore` | 发布边界 | 默认排除大文件、二进制、密钥和本机状态 |
| `build-uefi.sh` | 构建并打包 odin UEFI `boot.img` | 依赖同级 `unixnu-odin` 工作区 |
| `build-win11-image.sh` | 制作 Windows 部署介质并在 QEMU 部署 | 会删除/重建工作目录中的镜像，只用于 QEMU |
| `odintouch/` | ARM64 触摸驱动、加载器和导入定义 | 只提交源码/配置，不提交 `.sys`、`.lib`、PEM |
| `win11-work/*.xml` | Windows 应答和 specialize 配置 | 已复核密码字段为空，但包含空密码管理员和自动登录；仅适合隔离实验环境 |
| `win11-work/**/*.cmd` | WinPE 驱动注入、注册表与 BCD 实验脚本 | 保留实验路径，便于理解历史尝试 |
| `win11-work/startnet.cmd`、`winpeshl.ini` | WinPE 入口 | 与构建脚本生成结果对应 |
| `HANDOFF.md` | 架构、状态、复现和排查交接 | 本文件 |
| `OPERATIONS.md` | 本次接手操作记录 | 每次变更继续追加 |

明确排除：

| 路径/类型 | 原因 |
|---|---|
| `drivers/` | Surface Duo / QC8350 厂商驱动，约 1.6 GB，授权未审核 |
| `out/` | UEFI 构建产物 |
| `backup/` | 设备 GPT/分区备份，属于敏感设备数据 |
| `win11-work/*.img`、`*.wim`、`*.swm`、`*.fd` | Windows 镜像、虚拟磁盘和 UEFI 变量，体积大且不可公开 |
| `win11-work/media/` | 从 ESD 展开的 Windows 安装介质 |
| `win11-work/hive-edit/*` 中的配置单元和日志 | 注册表快照可能含系统/账号信息，不是交接所需 |
| `win11-work/clean-config/*` 中的配置单元和日志 | 同上 |
| `odintouch/testkey.pem`、`testcert.pem` | 签名私钥与测试证书；私钥绝不入库 |
| `*.sys`、`*.obj`、`*.lib`、`*.exe` | 可由源码重建的产物 |

## 3. 已核实的软件结构

### 3.1 UEFI 构建链

`build-uefi.sh` 的执行顺序：

| 步骤 | 操作 |
|---|---|
| 1 | 用 Clang 构建 Mu-Silicium `BootShim.S`，FD 基址 `0x9FD00000`，大小 `0x200000` |
| 2 | 构建 `Platforms/Xiaomi/odinPkg/odin.dsc`，`AARCH64` / `CLANGPDB` |
| 3 | 将 `BootShim.bin` 与 `SILICIUM_UEFI.fd` 拼接后 gzip |
| 4 | 追加设备 DTB，用 `mkbootimg.py` 生成 Android boot image header v1 |
| 5 | 输出 `out/uefi-odin-woa-<TARGET>.img`，默认 `TARGET=DEBUG` |

关键参数：`ENABLE_SECUREBOOT=0`、`DEVICE_MODEL=0`、page size 4096、空 ramdisk、cmdline `console=ttyMSM0,115200n8`。

外部依赖：

| 依赖 | 默认位置 |
|---|---|
| UniXNU 工作区 | 本目录同级 `../unixnu-odin` |
| Mu-Silicium | `$UNIXNU_ODIN_ROOT/Mu-Silicium` |
| Basecore | `$UNIXNU_ODIN_ROOT/UniXNU/out/feeds/mu_basecore-8f10084c` |
| EDK II 配置 | `$UNIXNU_ODIN_ROOT/UniXNU/out/odin/ipados-17.7.11-21H461/odin/edk2-conf` |
| 工具链 | 同一 profile 下的 `odin/toolchain` |
| 真机 DTB | `$UNIXNU_ODIN_ROOT/UniXNU-odin/facts/live.dtb` |

这些依赖不属于本仓库。克隆本仓库并不能独立重建 UEFI，必须先恢复对应 UniXNU 工作区。

### 3.2 Windows 镜像与 QEMU

`build-win11-image.sh` 使用 Windows 11 ARM64 ESD `26100.4349.250607-1500...zh-cn`：

| 步骤 | 操作 |
|---|---|
| 1 | 暂存 QC8350 `BASE_MINIMAL`、USB、USBFn、USBHost、Shutdown、qcpep 扩展 |
| 2 | ESD index 1 展开为安装介质；index 2 导出为 `boot.wim` |
| 3 | 注入自动 `startnet.cmd` |
| 4 | ESD index 6 导出为 `install.wim` 并切成 3500 MB SWM |
| 5 | 生成 3500 MB WinPE、7000 MB 安装源、32 GiB 4K 扇区目标盘 |
| 6 | QEMU `virt,highmem=on` + HVF + 4 vCPU + 4 GB RAM，三个 NVMe 设备 |

自动部署会关闭 BCD 的恢复/完整性限制并启用测试签名，只用于实验环境：

```text
testsigning on
nointegritychecks on
recoveryenabled no
bootstatuspolicy ignoreallfailures
```

### 3.3 触摸驱动与诊断

| 项目 | 实现 |
|---|---|
| 形态 | 原生 ARM64 WDM/HID minidriver，HIDClass |
| 硬件 ID | `ACPI\ODIN0001` |
| 服务 | `odintouch`，`StartType=3` |
| 总线 | Qualcomm GENI SPI / QUP，直接 MMIO |
| 触摸 | ST FTS，10 指，64 字节输入报表，8 ms 轮询 |
| 供电 | 启动时通过 RPMH 开启 LDO-C2，1.8 V |
| 构建 | Clang freestanding + `lld-link /DRIVER` + PE section flag 修补 + 测试签名 |
| 外部源码 | `OdinClocks.c`、`OdinTouchBus.c`、`FtsProtocol.c`、`GeniSpi.c` 及头文件来自 UniXNU 工作区 |

驱动启动后写入以下诊断文件：

| 文件 | 内容 |
|---|---|
| `\SystemRoot\odintouch.log` | DriverEntry、LDO、时钟、SPI、芯片 ID、扫描模式初始化结果 |
| `\SystemRoot\odinhb.log` | 主循环心跳，约 62 tick 更新 |
| `\SystemRoot\odinusb.log` | DWC3/xHCI MMIO 快照，tick 0 和 tick 2500 各一次 |
| `\SystemRoot\odin_disp_NN.bin` | 显示相关 MMIO 快照，历史排查 qcpep 用 |

### 3.4 当前镜像并非一键复现

盘点时发现工作目录不是由单一脚本生成的最终状态：

| 差异 | 影响 |
|---|---|
| 构建脚本生成 Disk 2 的 `clean` 部署流程，当前 `win11-work/startnet.cmd` 则是 Disk 1 的二次驱动注入流程 | 不能把当前 `startnet.cmd` 当作构建脚本的产物 |
| 最终 `winpe.img` 晚于构建脚本；中间存在 hive、OOBE、触摸和 BCD 修改 | 缺少从干净 ESD 到当前镜像的完整编排 |
| Hive/BCD 实验有脚本，但缺少统一 QEMU 启动参数和最终配置合并记录 | 需要重建时应把每轮输入、输出和哈希另存 |
| 外部 UniXNU 源码、工具链和 DTB 未固定到提交 | 换机器后必须先恢复相同版本的工作区 |

因此，本仓库保证“可理解、可继续开发”，暂不保证“一键重建当前真机镜像”。下一步应先补一份最终镜像装配清单，而不是覆盖现有工作目录重跑脚本。

## 4. USB 现状与已知诊断缺陷

### 4.1 代码里的快照点

触摸线程映射 USB 控制器物理基址 `0x0A600000`，长度 `0x100000`，读取：

| 字段 | 偏移 | 初步用途 |
|---|---|---|
| `snps` | `0xC120` | DWC3 全局寄存器，需对照对应版本 DWC3 手册确认 |
| `gctl` | `0xC110` | DWC3 全局控制 |
| `u2` | `0xC200` | USB2 相关全局寄存器 |
| `u3` | `0xC2C0` | USB3 相关全局寄存器 |
| `hs` | `0xF8810` | 代码标记为 xHCI PHY/全局侧信息，必须核对基址与寄存器定义 |
| `gen` | `0xF8808` | 同上 |
| `cmd` | `0x0020` | 代码按 xHCI `USBCMD` 解释 |
| `sts` | `0x0024` | 代码按 xHCI `USBSTS` 解释 |
| `p1` | `0x0420` | 代码按 PORTSC 1 解释 |
| `p2` | `0x0430` | 代码按 PORTSC 2 解释 |

采样时间为 tick 0 和 tick 2500。轮询间隔是 8 ms，因此 `T20` 实际约 20 秒，不是精确的 20.000 秒。已取回的基线 T20 为 `p1=0x000002a0`、`p2=0x0e0002a0`：两者均为 `PP=1`、`PLS=RxDetect`、`CCS=0`、`PED=0`、`PR=0`；Port2 另有 `WRC/PEC/CSC`，没有 `LWS`。

**注意**：`0x0A600000` 上存在不同 IP 块/多层地址窗口时，不能把上述偏移直接当成标准 xHCI 基址。读取值之前必须用 odin 的设备树、DWC3/xHCI 绑定和芯片手册确认每块基址。

### 4.2 必须先修的日志问题

`odintouch.c` 的 `write_diag_file()` 使用 `ZwCreateFile(..., CreateDisposition=5, ...)`，即 `FILE_OVERWRITE_IF`。结果是每次写入都覆盖同名文件：

| 现象 | 后果 |
|---|---|
| `T0` 写入 `odinusb.log` | 随后被 `T20` 覆盖，磁盘上通常只剩最后一次快照 |
| `odinhb.log` | 只保留最后一次心跳，不能看时间演化 |
| `odintouch.log` | 后续追加同样会覆盖前文 |
| `odin_disp_NN.bin` | 文件名不同，历史显示快照可保留 |

因此，现有 `odinusb.log` 不能用来比较启动与 20 秒后的变化。建议下一次诊断构建先二选一：

1. 最小改动：USB 两次快照分别写 `odinusb-t0.log`、`odinusb-t20.log`，不改通用写入函数。
2. 通用改动：为诊断写入增加 append/overwrite 模式，并为 USB 使用 append；同时处理并发和文件长度上限。

本轮只记录该缺陷，**没有修改驱动行为或重新构建 `.sys`**。UEFI 诊断镜像没有改动 Windows 驱动，因此日志覆盖行为保持不变。

### 4.3 历史 Windows 侧尝试

`win11-work` 保留了多组 WinPE 注册表/BCD 实验脚本，说明此前尝试过：

| 实验 | 脚本线索 |
|---|---|
| 注入测试证书 | `startnet-cert*.cmd`、`addcert*.reg` |
| 加载两个触摸驱动服务 | `startnet-testdrv.cmd`、`odintouch1/2` |
| 只启用 IPCC、关闭 qcpep | `startnet-ipcconly.cmd` |
| 多组 PEP 配置 | `startnet-pep.cmd` 至 `startnet-pep7.cmd` |
| BCD 测试签名 | `startnet-bcdts.cmd` |
| OOBE 前清理 | `clean-config/prep-oobe.cmd` |

`clean-config/prep-oobe.cmd` 会禁用一组 Qualcomm 服务，包括 `qcpep`、`qcpil`、`QcUsbFnSSFilter`、`ufnserialclass` 等，并将部分 DriverStore 目录改名。这是系统级实验，不是稳定的生产配置；不要在唯一可用的 Windows 安装上直接重放。

目录中的 `qemu-*.log` 主要是 EDK II/QEMU 启动日志，包含 `ConvertPages` 和镜像启动失败信息。它们证明的是 QEMU 侧曾尝试引导相应入口，**不是 odin 真机 USB 证据**。本轮已从 Windows 分区只读回收真机 `odinusb.log`、`odintouch.log` 与 `setupapi.dev.log`；`setupapi.dev.log` 证明 `ACPI\PNP0D10\0` 已由 `usbxhci.inf` 启动，`USB\ROOT_HUB30` 已由 `usbhub3.inf` 启动，`ACPI\QCOM1A8B\0` 已配置 `urssynopsys.inf` / `UrsSynopsys`。因此故障不是通用 xHCI 或根集线器完全未启动，而是控制器运行后端口未检测到设备连接。

### 4.4 单变量 UEFI 诊断结果

| 项目 | 内容 |
|---|---|
| 变量 | 仅在 `OdinTouchInitDxe` 中用 `#if 0` 禁用 DWC3 core、USB2/3 PHY 软复位与 Host 角色切换块 |
| 保持不变 | Windows ACPI、DTB、触摸初始化、ReadyToBoot VBUS 回调、Windows 驱动 |
| 诊断 FD SHA-256 | `29bfd69caa71d6a538e4b16c00cf1574f64283821b66927c1894c2e896a51938` |
| 诊断 boot.img SHA-256 | `f6f79a3d368f2d30019d35d3080729e73a72b4927460f84673add4cef0c22d5e` |
| 启动方式 | `fastboot boot`，未写入任何分区 |
| 结果 | 镜像加载成功；用户实测进入 Windows 后蓝屏 `INACCESSIBLE_BOOT_DEVICE`，主机侧仍无 USB 枚举 |
| 结论边界 | 诊断启动未成功，不能判断禁用复位块是否修复 USB；需先用未修改基线镜像做同样的 `fastboot boot` 对照，排除 RAM 启动方式或打包差异 |

## 5. 下一轮 USB 排查顺序

| 顺序 | 动作 | 判定 |
|---|---|---|
| 1 | 基线日志已取回；诊断启动后再次取回 `odintouch.log`、`odinusb.log`、`odinhb.log` | 对比基线与诊断镜像的 T20 PORTSC，确认禁用复位块是否改变端口状态 |
| 2 | 修正 USB 日志覆盖问题，重新构建/测试签名 | 必须同时拿到 T0 和 T20；当前只能比较不同启动之间的 T20 |
| 3 | 核对 odin DT/ACPI 中 DWC3、xHCI、PHY、USB 电源/Type-C 节点及 MMIO 资源 | 确认基址、偏移、时钟、复位、GPIO、PHY 和 ACPI 绑定，不凭寄存器名猜 |
| 4 | 查 Windows 设备管理器隐藏设备、SetupAPI 设备节点、Problem Code 和驱动服务状态 | 区分“控制器未枚举”“驱动未启动”“端口无供电”“仅 USB2/USB3 失败” |
| 5 | 核对 `QcUsbFnSSFilter`、`ufnserialclass` 是否仍被历史脚本禁用；记录当前值后逐项恢复并复测 | 历史脚本没有对应恢复记录，不能假定它们已启用 |
| 6 | 核对 QC8350 USBHost/USBFn 驱动与固件 ACPI 硬件 ID、IRQ、MDL/缓冲方式 | QEMU 的通用 xHCI 结果不能替代 odin 绑定验证 |
| 7 | 对照 Android 侧已工作的 USB 初始化序列：PHY 复位、时钟、GPIO、regulator、role/mux | 找 Windows 缺失步骤；先只读采集，不盲目写 MMIO |
| 8 | 每次只改变一个变量，分别测试数据口、充电口、USB2 和 USB3（硬件支持时） | 用 T0/T20、端口状态和枚举结果交叉验证 |

## 6. 构建与复现

### 6.1 触摸驱动

前置：macOS ARM64、Homebrew LLVM/lld-link/osslsigncode、Python 3、UniXNU 依赖、自己的测试证书。

```bash
export UNIXNU_ODIN_ROOT=/path/to/unixnu-odin
export LLVM=/opt/homebrew/opt/llvm/bin
cd odintouch
./build.sh
```

默认输入：

```text
$UNIXNU_ODIN_ROOT/UniXNU-odin/package/{OdinClocks.c,OdinTouchBus.c,FtsProtocol.c}
$UNIXNU_ODIN_ROOT/UniXNU/drivers/QcomGeniSpi/GeniSpi.c
```

脚本还需要当前目录中的 `testcert.pem` 和 `testkey.pem`。这两个文件已排除出版本库，接手者需自行生成测试证书；不要提交私钥。

### 6.2 UEFI

```bash
export UNIXNU_ODIN_ROOT=/path/to/unixnu-odin
./build-uefi.sh DEBUG
```

### 6.3 Windows 镜像/QEMU

```bash
export WINDOWS_ESD=/path/to/windows11-arm64.esd
export WORK=/path/to/disposable/win11-work
export DRV_SRC=/path/to/qc8350/platform
./build-win11-image.sh
```

**再次警告**：该脚本会删除并重建 `$WORK` 下的镜像和暂存目录，并在 QEMU 内对 Disk 2 执行 `clean`。只能指向可丢弃的工作目录，不能对准真机或主机物理盘。

## 7. 已记录产物校验值

以下产物均不提交，仅用于确认当前工作目录对应哪次构建：

| 文件 | SHA-256 |
|---|---|
| `out/uefi-odin-woa-DEBUG.img` | `5b323b28511ec6a0eb6c294511a4e1e87e48129640173f6d6bbc0d0986bea133` |
| 诊断 FD（禁用 DWC3/PHY 复位） | `29bfd69caa71d6a538e4b16c00cf1574f64283821b66927c1894c2e896a51938` |
| 诊断 `uefi-odin-woa-DEBUG.img` | `f6f79a3d368f2d30019d35d3080729e73a72b4927460f84673add4cef0c22d5e` |
| `odintouch/odintouch.sys` | `78386be3cecf4f074d6835f554cdbe579157234e8ab1eb5b3064156802750953` |
| `odintouch/odintouch.signed.sys` | `cbaeb117590c81ac60db2eec89c38ad83bdc07e5f5ebd5e43283524170bb036f` |
| `backup/sda-gpt.bin` | `bf0cdda0cffb4e9658ca0feeb9591099309ee061e35983f3bdadc9d81c61c9d7` |

## 8. 接手时最容易踩的坑

| 坑 | 正确做法 |
|---|---|
| 把 QEMU 启动成功当成真机 USB 成功 | 只认真机日志和实际枚举结果 |
| 以为 `odinusb.log` 同时保留 T0/T20 | 当前写入是覆盖模式，先修日志 |
| 只提交源码却忘记外部依赖 | 同时记录 UniXNU 提交/工作区版本和驱动包版本 |
| 将 `select disk 2` 脚本用于真机 | 明确它是 QEMU 三 NVMe 布局 |
| 公开整个工作目录 | 只发布白名单文本文件，默认排除镜像、驱动、备份和密钥 |
| 直接重放历史禁用服务/改名 DriverStore 的脚本 | 先备份并理解每项作用，一次只改一项 |
| 将触摸驱动里的 MMIO 写入视为 USB 修复模板 | 时钟/复位/PHY 必须按对应硬件手册和 Android 初始化核对 |

逐次操作记录见 [OPERATIONS.md](OPERATIONS.md)。
