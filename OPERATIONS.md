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
