# odin WoA 操作日志

所有后续操作均在此追加，便于另一个 AI 无会话上下文接手。时间均为本地时间。公开文档使用占位路径，不记录设备序列号、账号凭据或本机绝对路径。

## 2026-11-30

### 接手与盘点

1. 接手目录 `<workdir>/woa-odin`，目标为 Xiaomi MIX 4（odin / SM8350-AC）Windows on ARM。
2. 用户确认当前实测状态：可以启动 Windows，触摸可用，正在修复 USB。
3. 初次盘点：目录不是 Git 仓库；总体积约 34 GB，包含 UEFI/Windows 构建脚本、`drivers/`、`odintouch/`、`out/`、`win11-work/`、`backup/`。
4. 初次文件清单约 399 KB，包含 ISO、IMG、SWM、厂商驱动和分区备份，不能整体直接上传；改用目录大小、文件计数和最大文件列表完成盘点。
5. 建立 `HANDOFF.md` 与本日志，开始按文本/脚本/产物分类读取，并检查敏感信息、硬编码设备号和大文件体积。
6. 读取两个顶层构建脚本、`odintouch` 的 C/INF/build 脚本、导入定义、加载器、证书配置和最小 WDM ABI 头文件。
7. 读取 Windows Unattend、WinPE 驱动注入、注册表/BCD/PEP/IPCC/OOBE 相关脚本及有代表性的 QEMU 日志。
8. 核对产物 SHA-256：UEFI DEBUG 镜像、未签名/已签名触摸驱动、设备 GPT 备份；只把哈希写入交接文档，不提交产物本身。

### 敏感信息与发布范围

9. 广泛扫描私钥、token、API key 和非空密码；未发现 API token 或非空密码。
10. 定向读取两份 Unattend：`MIX4` 管理员账户的密码值为空，但启用了自动登录；保留为隔离实验模板，并在交接文档中明确风险。
11. 确认 `odintouch/testkey.pem` 是实际测试签名私钥；与证书、注册表信任根、驱动、镜像、备份一起排除出版本库。
12. 确认 GitHub CLI 登录身份为 `qine233`，具备 `repo` scope；`qine233/odin-woa` 当时不存在。
13. 新增 `.gitignore`，采用默认排除、少量文本白名单方式，覆盖驱动、构建产物、备份、Windows 镜像、配置单元、日志、二进制和密钥。

### 源码与交接文档

14. 静态检查发现 `odintouch.c` 的 `write_diag_file()` 使用 `FILE_OVERWRITE_IF`：USB 的 T20 快照会覆盖 T0，心跳和触摸日志也只能保留最后一次写入。只记录问题，没有修改驱动行为或重新构建 `.sys`。
15. 将三个构建脚本中的本机绝对路径改为环境变量覆盖，默认值仍指向原工作区布局：
    - UEFI：`UNIXNU_ODIN_ROOT`、`WOA_OUT`。
    - Windows：`WINDOWS_ESD`、`WORK`、`DRV_SRC`。
    - 触摸：`UNIXNU_ODIN_ROOT`、`SRC_PKG`、`SRC_SPI`、`LLVM`。
16. 对三个脚本执行 `bash -n`，全部通过。
17. 逐项检查 Mu-Silicium、Basecore、EDK II 配置、工具链、DTB、四个外部触摸源码、测试证书、QC8350 驱动和 Windows ESD，所需输入均存在。
18. 初始化本地 Git 仓库，默认分支 `main`；此时尚未提交或推送。
19. 生成候选上传清单并扫描 `/Users/`、私钥、token、非空密码；除本日志早期的本机路径外无命中，重写本日志时已去除该路径。
20. 最终候选清单为 37 个文本文件，不含镜像、驱动、`.sys`、PEM 或设备备份。
21. 重写 `HANDOFF.md`，补齐当前状态、证据等级、目录边界、UEFI/Windows/触摸结构、USB 快照字段与缺陷、日志判读、复现命令、外部依赖、产物哈希和排查顺序。
22. 补充“当前镜像并非一键复现”：构建脚本的 Disk 2 初始化流程与当前 Disk 1 二次驱动注入脚本不同，hive/OOBE/触摸/BCD 修改缺少统一编排；不能覆盖工作目录盲目重跑。
23. 补充历史服务风险：OOBE 准备脚本会禁用 `QcUsbFnSSFilter`、`ufnserialclass` 等 Qualcomm 服务并改名 DriverStore 目录；下一轮必须先核对当前状态并逐项恢复。
24. 二次只读复核确认：QEMU 日志最多证明 UEFI 到 Windows Boot Manager 的引导推进，不能证明真机触摸/USB 成功；目录中没有已回收的 `odinusb.log`。
25. 暂存检查发现 Markdown 行尾双空格和 Git 将 CMD 的 CRLF 视为尾随空白；新增 `.gitattributes` 固定 CMD/INI 为 CRLF、其他文本为 LF，并清除 Markdown 行尾双空格。没有把 Windows 脚本错误转换成 LF。
26. 准备创建私有 GitHub 仓库 `qine233/odin-woa`，仅提交上述文本白名单；发布后以远端 URL、提交 SHA 和 tag 为最终凭证。
27. 已创建私有仓库 `https://github.com/qine233/odin-woa`。
28. 首次发布提交 `9400030`，annotated tag `v0.1.0`；`main` 与标签均已推送成功。
29. 将上述实际发布结果补入日志后再次提交，保证交接文档也记录已完成的上传动作。

### USB 真机日志取证与诊断构建

30. 通过 recovery ADB 只读确认 Android 侧 USB peripheral 正常：UDC 为 `configured`、`current_speed=high-speed`、role 为 `device`，`msm-dwc3` 已绑定。该结果只作为基线，不能证明 Windows host 路径正常。
31. 修复临时 NTFS 只读解析器，正确处理 `$MFT` 无 attribute list、resident 文件、多 extent runlist 和跨 runlist 读取；从 Windows 分区提取 `odinusb.log`、`odintouch.log` 与完整的 `INF/setupapi.dev.log`。没有写入 Windows 分区。
32. `setupapi.dev.log` 显示 `ACPI\PNP0D10\0` 已由 `usbxhci.inf` 启动，`USB\ROOT_HUB30` 已由 `usbhub3.inf` 启动；`ACPI\QCOM1A8B\0` 已配置 `urssynopsys.inf` / `UrsSynopsys`。因此不能把故障归为通用 xHCI 驱动完全未启动。
33. 按 `XhciReg.h` 重新解码 T20：`p1=0x000002a0`、`p2=0x0e0002a0` 均为 PP=1、PLS=RxDetect、CCS=0、PED=0；p2 另有 WRC/PEC/CSC，没有 LWS。此前“端口已连接但停在 Reset”的判读不准确，当前证据是控制器已运行但未检测到设备连接。
34. 核对活跃 UEFI 源码与产物：当前 DEBUG FD 哈希为 `39088a33...b24358`，与已发布的 Windows ACPI DEBUG 变体一致；`OdinTouchInitDxe` 在 APRIORI 中排在 `XhciDxe`、`UsbBusDxe`、`UsbConfigDxe` 之后，却仍执行 DWC3 core、USB2/3 PHY 软复位并切 Host。
35. 只读对照确认：完整 HS PHY/regulator 初始化代码存在于未启用的 `OdinBootMemoryDxe`；当前镜像只有 Touch 驱动中的软复位块。Windows MTP ACPI 的 `USB0.PHYC` 返回空包，Surface Duo 2 同 SoC 参考则包含 PHY 配置；这是后续需要验证的差异。
36. 开始单变量诊断构建：临时将 `USE_WINDOWS_ACPI` 保持为 1，仅在 `OdinTouchInitDxe.c` 用 `#if 0` 禁用 DWC3/PHY 复位块，保留触摸初始化与 ReadyToBoot VBUS 回调。修改前源码、DSC 和基线 FD 已备份到 `/tmp`。
37. 第一次直接调用 `build_uefi.py` 因 PATH 缺少 `llvm-objcopy` 失败；第二次因未加载 UniXNU profile 的 BaseTools/外部依赖失败。未生成有效诊断镜像，随后改用仓库内 `build-uefi.sh` 并显式设置 `UNIXNU_ODIN_ROOT` 与 `WOA_OUT` 重试。
38. 诊断 FD 构建成功，但打包阶段因脚本硬编码的 `UniXNU-odin/facts/live.dtb` 不存在而失败。核对既有可启动镜像后确认实际使用的是 `UniXNU-odin/build/odin/odin.dtb`，大小 `476052`，SHA-256 `48cc079cdf347a7281a9c819f3857f4a1e46e9e7155715faece78736460d2696`。
39. 使用同款 DTB 手动完成诊断镜像打包。诊断 FD SHA-256 为 `29bfd69caa71d6a538e4b16c00cf1574f64283821b66927c1894c2e896a51938`，boot.img SHA-256 为 `f6f79a3d368f2d30019d35d3080729e73a72b4927460f84673add4cef0c22d5e`。
40. 校验 Android boot header v1：kernel `1528166` bytes、空 ramdisk、page size `4096`；解压后 FD 为 `2097152` bytes，尾部 DTB 大小与 SHA-256 均和真机基线一致。
41. 用户明确要求“不用写入，只用 ram 启动”。设备先在 recovery ADB 模式，序列号 `11b5d7c3`；执行 `adb reboot bootloader` 后确认 fastboot 设备为 `11b5d7c3`、产品 `odin`、当前槽位 `a`。
42. 使用 `fastboot boot /tmp/odin-usb-diag/uefi-odin-woa-DEBUG.img` 临时启动诊断镜像。fastboot 返回发送与启动成功，没有执行任何 flash 或分区写入。
43. 诊断镜像启动后立即及等待约 45 秒后检查主机 USB，均未出现新 USB 枚举；`fastboot devices` 与 `adb devices` 均为空。该结果说明“仅禁用 DWC3/PHY 复位块”不足以恢复枚举，但仍需回收诊断启动后的 T20 日志比较端口状态。
44. 当前设备已离开 recovery 且 USB 不通，无法通过 ADB 回收日志。下一步需由用户长按电源键 + 音量上键重启到 recovery，再只读提取本次诊断启动留下的 Windows 日志。
45. 诊断镜像已独立保存后，从构建前备份恢复 `OdinTouchInitDxe.c` 与 `odin.dsc`，避免后续构建误用 `#if 0` 或强制 Windows ACPI。恢复后的 `OdinTouchInitDxe.c` SHA-256 回到基线 `c8d50f8c34dc9208f80436ca4b4ead5e533f4b8f1d6e2d037b3f0c2d020394b0`。
46. 用户实测诊断镜像进入 Windows 后蓝屏 `INACCESSIBLE_BOOT_DEVICE`。该结果表示诊断启动未成功，不能作为 USB 修复有效或无效的证据；下一步先用未修改基线镜像执行同样的 `fastboot boot` 对照，排除 RAM 启动方式或打包差异。
47. 设备回到 recovery 后只读提取诊断启动日志。`odinusb.log` 仍为 `T20 snps=33313130 gctl=00101005 u2=00102400 u3=0b081402 hs=00000000 gen=00000004 cmd=00002005 sts=00000000 p1=000002a0 p2=0e0002a0`，与基线 T20 完全一致；`odintouch.log` 也与基线一致。目录中未找到 `odinhb.log`。
48. 使用基线 FD `39088a33da5d90194f1450684f3e3214077a7b60600f7fa9b743a3bdb4b24358`、同一 BootShim 和同一 DTB 打包对照镜像，SHA-256 `e57f551e626262240eadbb7c24b867054e5f870ae63ae37e3c66362d33e89e5b`。
49. 对照镜像已通过 `fastboot boot` 临时启动，未写入分区；等待约 45 秒后主机仍无 USB 枚举。对照是否同样出现 `INACCESSIBLE_BOOT_DEVICE` 需以设备屏幕结果为准。
50. 用户确认基线对照镜像也出现同样的 `INACCESSIBLE_BOOT_DEVICE` 蓝屏，并提供屏幕照片。因此两次 RAM 启动的蓝屏与“禁用 DWC3/PHY 复位块”无关；下一步读取当前 `boot_a` 的实际内容，与基线 FD 打包镜像、诊断镜像比较。
