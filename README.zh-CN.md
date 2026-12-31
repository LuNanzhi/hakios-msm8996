# 小米 5s Plus（`natrium`）

> 英文版：[README.md](README.md)

| | |
| --- | --- |
| 设备 | 小米 5s Plus，代号 `natrium` |
| SoC | 高通骁龙 821（MSM8996Pro）；`soc.dtsi` |
| 状态 | **实验阶段。** 真机上的 SpringBoard 已进入锁屏初始化流程。实体屏幕显示 iOS 锁屏、桌面操作和自带应用启动仍待验证。 |

## iOS 16.5 用户态进度（2026-12-31）

[运行时分支](https://github.com/LuNanzhi/hakios-msm8996/tree/natrium/xnu-ufs-runtime)包含加载器、探针和[主机工具](https://github.com/LuNanzhi/hakios-msm8996/tree/natrium/xnu-ufs-runtime/tools/runtime)。`main` 保留早期板级启动代码。构建编号、真机验证结果和已知问题见[测试记录](notes/runtime.md)。

**最新真机测试 `5296814397201`**（[云端构建 52968143972](https://github.com/LuNanzhi/hakios-msm8996/actions/runs/52968143972)）：BackBoard 已加载注意力感知过滤器，SpringBoard 的显示状态变为 `on`，触摸输入标记变为 `digitizerEnabled: YES`。两次 framebuffer 交换的表面编号均为零，尚未确认实体屏幕显示 iOS 画面。

**当前问题：** SpringBoard 两次因找不到 CoreEmoji 资源包而退出。原版 PNG 往返测试通过；动态位图在默认编码和独立探针注册软件 HEVC 编码器后均未生成图像数据。渲染服务丢弃了四次图像请求。手机已恢复 Android，暂存文件已清理。

**显示：** 实体屏幕曾显示直接提交的圆环、对勾和彩条。两个进程分别核对了 8,192 个共享像素，均无误差。SpringBoard 合成输出和 iOS 界面的触摸操作仍需单独验证。

**存储：** 测试需要解锁引导程序，使用 `fastboot boot` 临时启动。Android 会在 `/data` 写入一个 2,726,297,600 字节的暂存文件。主机从 UFS 逐字节读回核对，并确认文件所在区段未变。采集日志后需删除暂存文件。测试前请备份数据并准备已校验的 Android 恢复镜像。仅凭 CI 产物无法启动这套用户态。仓库不含苹果原版二进制或设备镜像。

## 状态

| 项目 | 特性 / 启动参数 | 状态 |
| --- | --- | --- |
| 板级包（按内核构建读取的格式检查） | — | ✅ CI 通过（`tools/boards.py check`） |
| 手机上的启动路径 | qcomloader | 运行时分支已通过 NVRAM 初始化，挂载 APFS，启动 launchd、BackBoard、RunningBoard 和 SpringBoard |
| 从一次启动中取出内核日志 | — | ✅ 通过 ramoops 控制台（`fastboot boot` 后 `cat /sys/fs/pstore/console-ramoops-0`） |
| 存储（读） | UFS | 已在测试机验证暂存 cryptex 的只读访问 |
| 按键 | `buttons-pmic` / `buttons=1` | 数据已有（PMIC arbiter v5，PM8994 PON 一代）；未启用、未尝试 |
| PMIC 时钟 | `rtc { }` | PM8994 `rtc@6000`；尚未写 section |
| 温度 | `thermal { }` / `thermal=1` | 数据已有（两个 TSENS v2 控制器）；未启用、未尝试 |
| 亮度 | `backlight { }` / `backlight=` | 暂时用 `soft`：面板的 DSI 6G 控制器比 DCS 驱动认识的 2.2 代老一代 |
| CPU 频率 | `cpufreq-epss` / `cpufreq=1` | ❌ 这颗 SoC 没有 EPSS/OSM 块（只有 kryocc + RPM SMD） |
| 内存带宽投票 | `ddr-rpmh` / `ddr=` | ❌ 这颗 SoC 没有 RPMh |
| GPU | `gpu-a660` / `gpu=1` | ❌ Adreno 530，不属于 A660 系列 |
| 触摸 | Synaptics RMI4 | 已观察到 HID 初始化，仍需验证触摸事件能否传到 iOS 界面 |
| 声音、相机、Wi-Fi | WCD9xxx/Slimbus、IMX258、QCA6174 | 尚未完成端到端真机验证 |

`tools/boards.py status natrium` 会列出每个特性还缺什么。

## 手机上的启动进展（qcomloader）

这颗 SoC 没有 UEFI 移植，所以内核自带的 loader 由 `boot/qcomloader` 取代（逐阶段的说明见 [notes/qcomloader.md](notes/qcomloader.md)）：

- **aboot** 在 EL1、CPU0 上交棒，FDT 位于 `0x82800000`；`fastboot boot qcomloader-boot.img` 把组合镜像（qcomloader + 含 XNU 的 XNUP payload）加载到 `0x80080000`。
- **stage A/B**：读 aboot 的 FDT，构造 XNU 的 `boot_args` 和一个精简的 Apple 风格设备树（`/chosen`、`/defaults`、`/options`、`/cpus`、带 GICv3 的 `/arm-io`、`/pram`）。
- **stage C/D**：读 XNUP payload，把 XNU 的各 segment 放到 `vmaddr + slide`（slide = `physBase - KERNEL_VIRT_BASE`），patch XNU 的 `XNULDRST` 返回槽，然后用 `x0 = boot_args` 跳进内核。
- **返回路径**：命中检查点（checkpoint）或内核 panic 时，XNU 跳回 qcomloader 的 stub，stub 把内核日志写进 ramoops 控制台并复位手机——所以日志能保留下来。

`main` 上的早期检查点流程（运行时分支见[测试记录](notes/runtime.md)）：

1. **CI**：`.github/workflows/qcomloader-payload.yml`（`workflow_dispatch`，输入 `checkpoint`）从 `msm8996-support` 分支构建 XNU 内核、打包 payload，产出 `qcomloader-boot.img`（checkpoint `0` = 不拦截，让内核完整启动）。
2. **手机上**：`fastboot boot qcomloader-boot.img`。复位后可能进入恢复模式，需另行确认 Android 已启动。
3. **读日志**：手机回来后 `cat /sys/fs/pstore/console-ramoops-0`。

早期检查点：`1`（入口）→ `7`/`8`（MMU 打开）→ `11`（common_start 完成）→ `30`（arm_init，进入 C 代码）→ `50`（跑过第一次 kprintf）。`0` 表示不在检查点停止。运行时分支已通过最初发生 panic 的 IOKit NVRAM 初始化阶段。

### MSM8996 与 XNU 的预期差异（已修复）

Kryo 是 ARMv8.0（没有 LSE、没有 PAC/BTI、没有 PAN），设备树也比 Apple 的薄得多。下面每一条都曾让启动停下，直到修复（补丁在内核仓库的 `kernel/patches`）：

| 症状 | 原因 | 修复 |
| --- | --- | --- |
| MMU 刚打开就死循环（checkpoint 8） | SCTLR 读回与 `SCTLR_EL1_DEFAULT` 在 Apple 私有位上不一致 → `bne .` | `bne` 改成 `nop` |
| `ret` 进 `arm_init` 时 fault（checkpoint 30） | bootstrap 块映射是 XN（不可执行），Kryo 严格按 XN 取指 | 去掉设置 `ARM_TTE_BOOT_BLOCK_UPPER` 的 `orr` |
| checkpoint 30 没有任何返回 | C 路径的 `loader_jump()` 不关 MMU，stub 写物理地址的 ramoops 时 fault | stub 自己清 MMU/D-Cache/I-Cache |
| checkpoint 30 仍然卡住 | `loader_jump()` 在 `const_boot_args` 还没建立时就解析 boot-arg | 加保护 |
| panic `cpu_id <= ml_get_max_cpu_number()` | DT 里 cpu 的 `reg` 写的是完整 MPIDR，XNU 用 Aff0-2 掩码比较 | 写 Aff0-2 部分 |
| 未定义指令 `d500419f` | 写 `PSTATE.PAN`（ARMv8.1 特性） | 运行时检查 `ID_AA64MMFR1_EL1` |
| `pmap_bootstrap` 读 DT 时 fault（`far = dt_pa+4`） | `deviceTreeP` 给的是物理地址，XNU 期望 KVA | `deviceTreeP = dt_pa - slide` |
| `pmap.c:2132` 断言失败 | DT 缺 `/defaults` 节点 | 加空的 `/defaults` |
| 每次线程切换都出未定义指令 `d5384268` | 读 `PSTATE.PAN`（ARMv8.1 特性） | `__ARM_PAN_AVAILABLE__ = 0` |
| `IOPlatformExpert.cpp:1741` 断言失败 | DT 缺 `/options` 节点（NVRAM 对象） | 加空的 `/options` |
| `IONVRAMCHRPHandler creation failed` | `/chosen` 缺 NVRAM 属性 | 运行时加载器提供 8 KiB CHRP 存储区及 NVRAM 属性 |

## 这些值从哪里来

- `soc.dtsi`：Linux 的 `arch/arm64/boot/dts/qcom/msm8996.dtsi` 与 `msm8996pro.dtsi`（torvalds/linux），用 `tools/boards.py new natrium --soc msm8996 --dts` 从合并后的源码生成。树里没有的时钟偏移来自同一棵树的 `drivers/clk/qcom/mmcc-msm8996.c` 和 `gcc-msm8996.c`（MMCC 0x8c0000 里的 `mmss_mdss_core_gdsc` 0x2304、`mmss_mdss_ahb_clk` 0x2308、`mmss_mdss_pclk0_clk` 0x2314、`mmss_mdss_mdp_clk` 0x231c——这颗 SoC 没有 dispcc，用它们顶替；GCC 0x300000 里的 `gcc_mmss_noc_cfg_ahb_clk` 0x9008 顶替它没有的 `gcc_disp_ahb_clk`）。
- `board.dts`：手机的主线设备树 `msm8996pro-xiaomi-natrium.dts`（xiaomi,natrium；msm-id 305/0x10000，board-id 47/0）。这台机器的面板是 Sharp TD4722（command-mode DSI；有的机器是 JDI r63452）。设备树本身不入库。

## 一次启动除本包之外还需要什么

早期板级流程使用 `msm8996-support`。运行时工作流固定使用[单独的内核版本](https://github.com/LuNanzhi/hakios-xnu-kernel/tree/c62056ce1b01540a4eb90c21655788bdc5056475)，需在本地配合原版资源和本次设备新生成的区段映射完成打包。

## 说明

- [notes/porting-handoff.md](notes/porting-handoff.md) —— 早期移植交接记录。
- [notes/qcomloader.md](notes/qcomloader.md) —— 裸机 loader，逐阶段说明。
- [notes/boot-path.md](notes/boot-path.md) —— MSM8996 的启动方案及各自代价。
- [notes/values.md](notes/values.md) —— 每个值的来源，以及哪些是有意省略的（RPMh、EPSS/OSM、A660 GPU、DSI 6G 背光）。
- [notes/panel.md](notes/panel.md) —— 这台手机用过的两种面板，以及 Sharp TD4722 背光在 DSI 6G 控制器驱动起来后需要什么。
- [notes/firmware.md](notes/firmware.md) —— 厂商固件，以及用 `pull-firmware.sh` 把它从手机上取出来。
