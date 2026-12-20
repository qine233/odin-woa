# odin GPU bring-up — 夜间续跑 r36–r40（2026-12-13 07:0x）

> [!WARNING]
> **本文档的结论已被推翻，只保留作历史记录。**
> 正确的结论是：`0xC0000018` 的真因 = 链接器默认加的
> `IMAGE_DLLCHARACTERISTICS_TERMINAL_SERVER_AWARE (0x8000)`，加 `/tsaware:no` 即修好；
> r65 起 PnP 已能加载我们的驱动并调用 `AddDevice`。
> 请看 [odin-bringup-log.md](file://docs/odin-bringup-log.md) 的 §72–§77。

## 一句话结论（已作废）

**代码 39 的根因不在我们的驱动代码里：这台机器上「运行期加载新内核镜像」整条路是坏的。**
- 任何 ≥4 GiB 的 ImageBase → `STATUS_CONFLICTING_ADDRESSES (0xC0000018)`
- 任何 <4 GiB 的 ImageBase → `STATUS_INVALID_IMAGE_FORMAT (0xC000007B)`
- 连 odinlab.sys 的**逐字节副本**（已知能加载的镜像）在 uptime 35 s 时 `ZwLoadDriver` 也是 `0xC0000018`
- 只有 **Start=0 的 boot 阶段**加载是好的（odinlab 自己就是这么起来的）

## 真机日志（逐轮）

| 轮次 | 变量 | 结果 |
|---|---|---|
| r33 | miniport 用 `OdinProbe` Start=1 加载；GPU 节点禁用；早期诊断写非易失注册表 + `ZwFlushKey` | lab 只到 `s-enter`；96 s 自回；完整 15 MB hive：`EarlyAttempts=0`、无 `EarlyDiag`、无 journal |
| r34 | 改回 PnP 绑定 + 新增 `OdinReport`（PowerShell 当服务） | 只到 `s-enter`；**51 s** 自回；hive 只拉到 1.5 MB（我的 `cp`+`pull` 写法笔误） |
| r35 | 早期诊断改成 `\SystemRoot\woa-diag\q2q-early.log`（`FILE_WRITE_THROUGH`），**删掉所有 `ZwFlushKey`**，开小内存转储 | lab 跑满 65 s（`s-done`/`t=0x41`/`bye`），机子健康；**仍无 `q2q-early.log`、无 `EarlyAttempts`、无 journal、无 `probe.txt`** |
| r36 | `OdinMin`（4840 B 极简驱动，只 import ntoskrnl）Start=1；另有 `OdinMin2` 由 lab 在 35 s 时 `ZwLoadDriver` | `OdinMin\Diag` **不存在**（boot 阶段也没加载）；`loadmin = 0xC0000018` |
| r37 | 同一镜像换 ImageBase：`0x1B000000`、`0x20000000` | `0x1B000000` → `0xC000007B`；`0x20000000` → `0xC000007B`；对照 `0x140000000` → `0xC0000018` |
| r38 | 再换：`0x150000000`、`0x1C0000000`（都 >4 GiB） | 两个都是 `0xC0000018` |

### 由此得到的三个硬事实

1. **r33/r34 的 40 秒自杀是我自己造成的笔误**：在 `DriverEntry`（boot 上下文）里 `ZwFlushKey` 刷 SYSTEM hive，把加载线程卡死 → 看门狗 bugcheck；r35 去掉后 65 s 全程健康。
2. **`DriverEntry` 从未执行**（`de_enter` 是第一条日志，写文件不依赖注册表），PnP/SCM 两条路都一样。
3. **加载失败与镜像内容无关**：换 base 只是把错误从 `0x18` 换成 `0x7B`；把 `odinlab.sys` 原样复制一份去加载，也是 `0x18`。

### 历史 minidump（已拉回 `logs/dumps/`）

`0x133`(DPC watchdog) / `0x14E`×2 / `0xCE` / `0x50` —— 这台机器的卡死基本都是**看门狗型**，不掉电，所以以前只看到"转圈"。

## 代码推断（不是真机证据）

- 我们的镜像（`/tmp/imp2.py` 实测）只 import `ntoskrnl`(91) + `HAL`(3) + `cng`(3)，**没有 dxgkrnl**。`DxgkInitialize` 是 `displib.lib` 里的静态实现（RVA 0x4a148）：先校验 `DXGKDDI_INTERFACE_VERSION`（`0x2005`=WDDM2.0 在白名单），再运行期解析真实入口 `blr x15`。
- 签名没问题：`osslsigncode verify` 显示 message digest 与 page hash 都**完全匹配**（只有自签名根不受信，odinlab 同证书能加载）。
- PE：`DllCharacteristics=0x81E0`（DYNAMICBASE|NX|INTEGRITYCHECK），`.reloc` 存在（miniport 376 B，odinmin 12 B/2 条），`Characteristics=0x0022`（未 strip reloc）。
- 因为 `0x7B`/`0x18` 的分界线正好在 **4 GiB**，最合理的解释是：**运行期镜像映射器在这台 WoA 端口上只能把镜像放到它自己预留的那块 VA 里，而那块已经被 odinlab 占了**；换到别的 base 时它不肯/不能重定位，于是要么说"地址冲突"，要么在 <4 GiB 时直接判镜像非法。

## 现场工具（新增）

| 文件 | 作用 |
|---|---|
| `kmd/min/odinmin.c` + `build_min.sh` | 4840 B 极简驱动，写 `Services\OdinMin\Diag` 后返回成功；用来区分"镜像问题"和"环境问题" |
| `kmd/min/odinmin{B,C,D,E}.signed.sys` | 同一份代码，ImageBase 分别 `0x1B000000` / `0x20000000` / `0x150000000` / `0x1C0000000` |
| `out/r33.sh` … `out/r40.sh`、`out/lab33..40.txt` | 每轮独立、可重放；全部 `CrashDumpEnabled=3`（小转储）+ 150 s 死手 |
| `kmd/lab` 新命令 | `loadmin/loadb/loadc/loadd/loade`（ZwLoadDriver 指定服务）、`base`（打印自身 `&g_RelocAnchor` 与 `g_RelocAnchor`，判断加载器是否重定位） |

## 下一轮的方向（已定）

1. **r40**：miniport 重编到 `0x141000000`（`0x140000000`+16 MiB，紧邻 odinlab 镜像之后），用 `OdinProbe` Start=1 在 boot 阶段加载；odinlab 仍在（安全网）；另加 `OdinReport`=`cmd.exe /c echo ok> C:\woa-diag\svcmarker.txt` 验证"用户态服务能不能跑"，为无驱动看门狗铺路。
2. 若 0x141000000 成功 → 立刻把 PnP 绑定（Start=3）切到这个 base，进入真正的 GMU 启动验证。
3. 若仍失败 → 接受"一次只能有一个新镜像"，把 150 s 死手**做进 miniport 自己**（线程 + `KeBugCheckEx`），去掉 odinlab，让 miniport 独占 `0x140000000` 走 Start=0；风险由 r40 的 `svcmarker` 结论兜底。
