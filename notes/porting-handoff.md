# 交接文档：HakiOS（XNU）移植到小米 5s Plus（`natrium` / MSM8996Pro）

> 这份文档给接手开发的人/agent（如 codex）看：目标、当前进度、仓库与 API、构建测试流程、
> 已修复问题、下一步待办、调试方法与坑。

---

## 1. 目标

把 [hakiOS](https://github.com/oosexgang/hackios-xnu-userland)（XNU/Darwin 跑在非 Apple 手机上）
移植到 **小米 5s Plus（代号 `natrium`，高通骁龙 821 / MSM8996Pro，Kryo ARMv8.0，Adreno 530，4 GB）**。

`hackios-xnu-userland` 只是个指针仓库；真正的代码在 **`hakios-xnu-kernel`**（分支 `common`），
userland 在其 `userland/` 下。移植工作 = 让 XNU 在这颗 SoC 上启动起来。

**最终目标**：XNU 能完整启动（拿到完整启动日志，进而 BSD/launchd 起来）。

---

## 2. 当前进度（截至 2026-12-05）

**一句话**：裸机 loader `qcomloader` 已能在手机上启动 XNU；XNU 跑完约 20 秒内核初始化
（VM bootstrap、调度器、IOKit、电源管理 PMRD、AMFI/Sandbox 策略），当前停在 **IOKit 的 NVRAM 初始化**
（`IONVRAMCHRPHandler creation failed`）。修复点明确（见 §7）。

### 检查点里程碑（qcomloader 的 checkpoint 机制）

| checkpoint | 含义 | 状态 |
| --- | --- | --- |
| 1 | `start_first_cpu`（汇编入口） | ✅ |
| 7 | `common_start`，MMU 打开前 | ✅ |
| 8 | MMU 打开 + SCTLR 自检 | ✅ |
| 11 | `common_start` 完成，准备 `ret` 进 `arm_init` | ✅ |
| 30 | `arm_init`（C 代码）入口 | ✅ |
| 50 | 跑过第一次 `kprintf` | ✅ |
| 0（不拦截） | 完整启动，panic 时带回内核日志 | ✅ 跑到 IOKit NVRAM |

### 最近几次运行的进展（ramoops 日志证据）

- checkpoint 50 命中：`--- XNU returned: reason=2 log=... len=0 ---`（检查点不携带日志）
- checkpoint 0：内核日志 `len=11701`，显示 `kprintf initialized`、`pmap_startup`、`vm_page_bootstrap`、
  VM bootstrap、`IOKit IOMD setownership ENABLED`、调度器、OSLog/Firehose、KDP、minicrypto、
  AMFI/Sandbox 策略加载 → 然后 panic（当时的根因是 PAN 读指令）。
- 修 PAN 后：日志 `len=15486`，跑到 **PMRD 电源管理**（`PMTraceWorker`、`PowerChangeOverride`、
  `changePowerStateWithTagToPriv`…）→ panic `IOPlatformExpert.cpp:1741 assert(gIOOptionsEntry != NULL)`。
- 加 `/options` 后：日志 `len=10209`，**NVRAM 对象创建成功** → panic
  `IONVRAMCHRPHandler creation failed`（`/chosen` 缺 `nvram-bank-size` 等属性）。

---

## 3. GitHub 资源

| 角色 | 仓库 | 分支 | 最新 commit |
| --- | --- | --- | --- |
| 设备/板级包 + loader + 文档 | **`LuNanzhi/hakios-msm8996`** | `main` | `09689f2e`（README 中英文版） |
| XNU 内核 fork（补丁 + 构建脚本） | **`LuNanzhi/hakios-xnu-kernel`** | `msm8996-support` | `c1179726`（PAN 关闭） |
| 上游（参考，不改） | `oosexgang/hakios-xnu-kernel` | `common` | — |

- 内核 fork 从上游 `common` 分出 `msm8996-support` 分支，所有移植补丁都在 `kernel/patches/`（0001–0007）。
- **本地工作区**（当前机器）：
  - `C:\Users\江月白\Documents\deepseek-harness\default-workspace\hakios-msm8996\`
  - `C:\Users\江月白\Documents\deepseek-harness\default-workspace\hakios-xnu-kernel\`
  - 提交工具：`C:\Users\江月白\Documents\deepseek-harness\default-workspace\github-api-commit.ps1`

### 认证

- 历史上用过一个 GitHub PAT（`LuNanzhi` 账号）通过 API 提交。**接手时请用户提供新的 PAT，
  并建议把旧 token revoke 掉**。
- 环境变量约定：`$env:GH_TOKEN`（PowerShell）/ `$GH_TOKEN`（bash）。
- 本机**无法访问 github.com:443**（克隆会被拦），只能用 **api.github.com** 的 Git Data API 提交
  （脚本 `github-api-commit.ps1` 已封装）。`raw.githubusercontent.com` 可读（用来查上游 XNU 源码）。

---

## 4. GitHub API 用法（可直接复用）

所有请求带：`Authorization: Bearer $env:GH_TOKEN`、`User-Agent: dsh-port`、`Accept: application/vnd.github+json`。

### 4.1 用 Git Data API 提交文件（本机唯一可用的提交方式）

`github-api-commit.ps1` 的用法（已封装：取 base ref → 建 blob → 建 tree → 建 commit → 更新 ref）：

```powershell
cd "C:\Users\江月白\Documents\deepseek-harness\default-workspace"
.\github-api-commit.ps1 `
  -Repo "hakios-msm8996" -Branch "main" -BaseBranch "main" `
  -Message "boot/qcomloader: ..." `
  -Files @("boot/qcomloader/qcomloader.c") `
  -Root "C:\Users\江月白\Documents\deepseek-harness\default-workspace\hakios-msm8996"
```

- 参数：`-Owner`（默认 `LuNanzhi`）、`-Repo`、`-Branch`（目标分支）、`-BaseBranch`（从哪分）、
  `-Message`、`-Files`（工作区相对路径数组）、`-Modes`（可保留可执行位，如 `@{ "boot/x.sh" = "100755" }`）、
  `-Root`（本地仓库根）、`-EmptyRepo`。
- **坑**：`-Message` 里**不要用 `\"` 或反斜杠/引号**（PowerShell 解析会错乱，API 返回 404）。
  用纯 ASCII 文本作为提交信息。
- 等价 curl 流程（codex 如果不在 Windows 上）：
  1. `GET /repos/{o}/{r}/git/ref/heads/{base}` → base sha
  2. `GET /repos/{o}/{r}/git/commits/{sha}` → base tree sha
  3. `POST /repos/{o}/{r}/git/blobs` `{"content":"<base64>","encoding":"base64"}`
  4. `POST /repos/{o}/{r}/git/trees` `{"base_tree":"<tree>","tree":[{path,mode:"100644",type:"blob",sha}]}`
  5. `POST /repos/{o}/{r}/git/commits` `{"message":"...","tree":"<newtree>","parents":["<base>"]}`
  6. `POST /repos/{o}/{r}/git/refs/heads/{branch}` 或 `PATCH /repos/{o}/{r}/git/refs/heads/{branch}` `{"sha":"<commit>"}`

### 4.2 触发构建（内核 + loader 打包）

工作流在**设备仓库** `LuNanzhi/hakios-msm8996`（`workflow_dispatch`）：

```powershell
$h = @{ Authorization = "Bearer $env:GH_TOKEN"; "User-Agent" = "dsh-port" }
Invoke-RestMethod -Method Post -Headers $h `
  -Uri "https://api.github.com/repos/LuNanzhi/hakios-msm8996/actions/workflows/qcomloader-payload.yml/dispatches" `
  -Body '{"ref":"main","inputs":{"checkpoint":"0"}}' -ContentType "application/json"
```

- `checkpoint`：检查点编号（0 = 不拦截；30/50 等用于定位）。
- workflow 内部：checkout 设备仓库（`phone/`）+ 内核 fork 分支（`kernel/`）→ apt 装 clang-20/lld-20 →
  `kernel/tools/device.py add --from phone`（注册板级包）→ clone theos/sdks → `kernel/kernel/build.sh -j8`
  → `mkpayload.py` 打包内核 → `make-boot-payload.sh` 组 `qcomloader-boot.img`。
- 正常约 **8–10 分钟**；偶发卡在 `Tools` 步骤（>16 分钟）→ **取消重跑**即可。

### 4.3 查询运行 / 下载 artifact

```powershell
$h = @{ Authorization = "Bearer $env:GH_TOKEN"; "User-Agent" = "dsh-port" }
# 最近一次运行
$run = (Invoke-RestMethod -Headers $h -Uri "https://api.github.com/repos/LuNanzhi/hakios-msm8996/actions/runs?per_page=5").workflow_runs |
       Where-Object { $_.name -eq "qcomloader-payload" } | Select-Object -First 1
"$($run.status)/$($run.conclusion) id=$($run.id) sha=$($run.head_sha)"

# 本轮各步骤（诊断卡在哪一步）
$jobs = (Invoke-RestMethod -Headers $h -Uri "https://api.github.com/repos/LuNanzhi/hakios-msm8996/actions/runs/$($run.id)/jobs").jobs
$jobs[0].steps | ForEach-Object { "$($_.number). $($_.name): $($_.status) $($_.conclusion) since=$($_.started_at)" }

# artifact：名字是 qcomloader-payload-boot-cp<checkpoint>；按 created_at 取最新（列表顺序不可靠！）
$a = (Invoke-RestMethod -Headers $h -Uri "https://api.github.com/repos/LuNanzhi/hakios-msm8996/actions/artifacts?per_page=20").artifacts |
     Where-Object { $_.name -eq "qcomloader-payload-boot-cp0" } | Sort-Object created_at -Descending | Select-Object -First 1
Invoke-WebRequest -Headers $h -Uri "https://api.github.com/repos/LuNanzhi/hakios-msm8996/actions/artifacts/$($a.id)/zip" -OutFile "out.zip"
```

- 取消卡住的运行：`POST /repos/{o}/{r}/actions/runs/{run_id}/cancel`。
- 下载的 zip 里有 `qcomloader-boot.img`（stage D，跳 XNU）和 `qcomloader-boot-c.img`（stage C 探针）。

### 4.4 读源码（raw）

```powershell
Invoke-WebRequest -Uri "https://raw.githubusercontent.com/apple-oss-distributions/xnu/xnu-12377.121.6/<path>" -UseBasicParsing
```

上游 XNU 版本：**xnu-12377.121.6**（内核 `Darwin Kernel Version 12377.121.6`，构建机
`DEVELOPMENT_ARM64_BCM2837`）。查系统寄存器/文件用 `raw.githubusercontent.com`；
必要时用 `GET /repos/{o}/{r}/contents/<path>` 或 `raw`。

---

## 5. 构建与测试流程（每一轮）

1. 改代码（设备仓库 `qcomloader` / 内核 fork 的补丁）→ 用 §4.1 推送。
2. 用 §4.2 触发 `qcomloader-payload`（`checkpoint: 0` 或指定编号）。
3. 等 8–10 分钟，用 §4.3 下载 artifact，解压出 `qcomloader-boot.img`。
4. 交给用户刷机（用户手动操作）：
   ```bash
   fastboot boot qcomloader-boot.img
   # 手机重启回来后
   cat /sys/fs/pstore/console-ramoops-0
   ```
5. 分析 ramoops：
   - `--- XNU returned: reason=2 ... len=... ---` = 命中检查点；
   - `reason=0` + `panic buffer` = 内核 panic 并带回日志；
   - 日志停在 `jumping to` = 挂死（无返回），需手动长按电源 15–20 秒重启。
6. 若日志是乱码（二进制），让用户用：
   ```bash
   strings /sys/fs/pstore/console-ramoops-0 | tail -140
   strings /sys/fs/pstore/console-ramoops-0 | head -140
   ```

**安全**：整个流程不写手机存储（`fastboot boot` 从 RAM 启动）；重启即回 Android。
挂死时长按电源 15–20 秒；救砖用 vol-down+power 进 fastboot 后 `fastboot reboot`，最后手段 MiFlash/EDL。

---

## 6. 目录与关键文件

### 设备仓库 `hakios-msm8996`（分支 main）

| 路径 | 作用 |
| --- | --- |
| `boot/qcomloader/qcomloader.c` | **裸机 loader 主体**（阶段 A/B/C/D、Apple DT 构造、boot_args、加载并跳转 XNU、返回 stub） |
| `boot/qcomloader/start.S` | 入口汇编（EL1、CPU0、设栈、调 `qcomloader_main(dtb)`） |
| `boot/qcomloader/link.ld` | 链接脚本（加载到 0x80080000，stub 在 0x8008xxxx） |
| `boot/qcomloader/build.sh` | 编译 qcomloader（需 `aarch64-linux-gnu-gcc` 或 clang+lld；CI 里用 clang-20；支持 `EXTRA_CFLAGS`） |
| `boot/qcomloader/make-boot-payload.sh` | 把 `qcomloader.bin`（0x40000 填充）+ `payload.bin` 组合、gzip、加 dtb，产出 `qcomloader-boot.img` |
| `boot/qcomloader/natrium.dtb` | 打包进 boot.img 的 aboot 风格 dtb（loader 读取用） |
| `boot/qcomloader/payload.bin` | XNUP 格式的 XNU payload（CI 生成，不入库） |
| `.github/workflows/qcomloader-payload.yml` | **内核构建 + payload 打包工作流**（见 §4.2） |
| `.github/workflows/qcomloader.yml` | 只构建 qcomloader（默认/stage D 编译检查） |
| `README.md` / `README.zh-CN.md` | 英文/中文 README（含进度与修复表） |
| `notes/qcomloader.md` | loader 逐阶段说明 + 检查点记录 |
| `notes/*.md` | 启动路径、面板、值来源等 |

### 内核 fork `hakios-xnu-kernel`（分支 `msm8996-support`）

| 路径 | 作用 |
| --- | --- |
| `kernel/patches/0001-build.patch` | 构建系统补丁（BCM2837 平台、跳过 KernelSupport 闭源库等） |
| `kernel/patches/0002-platform-arm64.patch` | **平台层移植主补丁**（arm_init 检查点、start.s、BCM2837.h、machine_routines、GIC 等） |
| `kernel/patches/0003-iokit.patch` | IOKit 补丁（GenericARMPE 注册、IOPlatformExpert 等） |
| `kernel/patches/0004-mach.patch` ~ `0007-vfs.patch` | 其余内核子系统补丁 |
| `arch/arm64/include/pexpert/BCM2837.h` | **BCM2837 平台头**（PAN 开关、GIC、PSCI、MPIDR 等；`__ARM_PAN_AVAILABLE__=0`） |
| `arch/arm64/kernel/gic_v3_irq.c` | hackios 的 GICv3 驱动 |
| `arch/arm64/kernel/psci_smp.c` | PSCI SMP 启动多核 |
| `arch/arm64/kernel/loader_return.c` | 内核返回 loader 的日志/stub 机制（`loader_checkpoint`/`loader_log`/`loader_jump`） |
| `drivers/iokit/GenericARMPE.cpp` | 通用 ARM 平台专家驱动（注册 CPU、`ml_set_max_cpus`、发布 IORTC 等） |
| `kernel/kernel/build.sh` | 内核构建脚本（CI 用：`XNU_CLANG_DIR=/usr/lib/llvm-20/bin DARWIN_SDK=... kernel/kernel/build.sh -j8`） |

> 注意：hackios-xnu-kernel 本地 clone **不含完整 XNU 源码**——构建在 CI 上从
> apple-oss-distributions/xnu（xnu-12377.121.6）+ patches 应用后进行。本地只有
> `arch/`、`drivers/`、`kernel/patches/`、`userland/` 等 hackios 自有部分。

---

## 7. 已修复问题清单（MSM8996 vs XNU 预期）

按出现顺序；每条都曾让启动停下。补丁都在 `kernel/patches/0002-platform-arm64.patch` 等。

| # | 症状（ramoops） | 原因 | 修复 |
| --- | --- | --- | --- |
| 1 | MMU 刚打开就死循环（checkpoint 8 不过） | SCTLR 读回与 `SCTLR_EL1_DEFAULT` 在 Apple 私有位上不一致 → `bne .` 死等 | 把 `bne .` 改成 `nop` |
| 2 | `ret` 进 `arm_init` fault（checkpoint 30 不过） | bootstrap 块映射是 XN（`ARM_TTE_BOOT_BLOCK_UPPER`），Kryo 严格按 XN 取指 | 删掉设置 `ARM_TTE_BOOT_BLOCK_UPPER` 的 `orr` |
| 3 | checkpoint 30 无返回 | C 路径 `loader_jump()` 不关 MMU，stub 写物理 ramoops（0x92920000）fault | stub 自己清 MMU/D-Cache/I-Cache |
| 4 | checkpoint 30 仍卡 | `loader_jump()` 调 `PE_parse_boot_argn("bootcpu")`，此时 `const_boot_args` 未建立（空指针） | 加 `const_boot_args[0] != 0` 保护 |
| 5 | panic `cpu_id <= ml_get_max_cpu_number()` | DT cpu `reg` 写完整 MPIDR（0x80000000），XNU 用 Aff0-2 掩码（0xFFFFFF）比较，永远匹配不上 | `reg` 改为写 Aff0-2 部分（启动核 = 0x0） |
| 6 | 未定义指令 `d500419f`（arm_init） | 写 `PSTATE.PAN`（ARMv8.1），Kryo ARMv8.0 无此寄存器 | 运行时查 `ID_AA64MMFR1_EL1` 的 PAN 字段再写 |
| 7 | `pmap_bootstrap` 读 DT fault（`far=dt_pa+4`） | `boot_args.deviceTreeP` 给了物理地址；XNU 在 `arm_vm_init` 撤掉 V=P 映射后要 KVA（`PE_slide_devicetree` 只对 KVA 正确定位） | `deviceTreeP = dt_pa - slide`（与 UEFI loader 一致） |
| 8 | `pmap.c:2132 assert(err == kSuccess)` | DT 缺 `/defaults` 节点（`pmap_compute_max_asids()` 无条件查找） | 加空 `/defaults` 节点 |
| 9 | 未定义指令 `d5384268`（每次上下文切换） | 读 `PSTATE.PAN`（`machine_switch_context` 里的 `__builtin_arm_rsr("pan")`） | `BCM2837.h` 里 `__ARM_PAN_AVAILABLE__ = 0`（PAN 读写指令全部消失） |
| 10 | `IOPlatformExpert.cpp:1741 assert(gIOOptionsEntry != NULL)` | DT 缺 `/options` 节点，`createNVRAM()` 提前返回 | 加空 `/options` 节点 |
| 11 | **当前**：`IONVRAMCHRPHandler creation failed`（`IONVRAM.cpp:1602`） | `/chosen` 缺 NVRAM 属性（`IONVRAM.cpp:1315 Unable to find nvram-bank-size property`） | **下一步**（见 §8） |

---

## 8. 下一步待办（给 codex）

### P0：补 NVRAM 属性（当前阻塞点）

在 `hakios-msm8996/boot/qcomloader/qcomloader.c` 构造 `/chosen` 节点处（`dt_begin(&w, "chosen")` 之后）
加 NVRAM 属性，照 hackios 的 UEFI loader（`hakios-xnu-kernel/arch/arm64/boot/src/run.c` 第 460–468 行
和 `src/nvram.c`）：

```c
/* NVRAM_BANK_SIZE = 0x2000 */
dt_prop_u32(&w, "nvram-bank-size", 0x2000);
dt_prop_u32(&w, "nvram-bank-count", 1);
dt_prop_u32(&w, "nvram-current-bank", 0);
dt_prop(&w, "nvram-proxy-data", nvram_image, 0x2000);   /* CHRP 格式镜像 */
```

`nvram_image` 构造（移植 `nvram.c` 的 `build_nvram_image`）：
- 8 KB 清零；
- 0x00 处：Apple NVRAM 头（sig=0x5a，字节 2–3 = blocks（bytes/16，小端），字节 4 起 "nvram"，
  字节 1 = 8 位折叠校验和 over sig/len/name）；
- 0x20 处：CHRP 分区头（sig=0x70，bytes = 0x2000-0x20，"common"）；
- 偏移 0x14 写 generation=1；偏移 0x10 写 Adler-32（覆盖 [0x14, 0x2000)）。

参考实现（直接抄）：`hakios-xnu-kernel/arch/arm64/boot/src/nvram.c` 的
`nvram_chrp_header()` 与 `build_nvram_image()`（约 80 行）。

预期：`IONVRAM.cpp:start` 拿到属性 → CHRP handler 创建成功 → 内核继续（下一站可能在
`bsd_init`/驱动匹配/`launchd`）。

### 之后的可能问题（按经验）

- DT 继续缺节点（hackios 的 loader 树比 qcomloader 的厚）：接下来可能缺 `/chosen` 的
  `boot-manifest-hash`、`firmware-version`、`certificate-*`、`secure-boot` 等（AMFI/Security 读）；
  以及 `/product`、`/buttons`、`/machine-timeouts` 等（MobileGestalt/驱动读）。
  **做法**：panic 日志里找「Unable to find xxx」或 assert 的 DT 查找，照 hackios 的 `run.c` 补齐。
- `pe_arm_init_interrupts: failed to find the interrupt-controller.`（日志里已有）——GIC 节点没被
  PE 的 interrupt-controller 匹配识别（但 GIC 驱动随后自己起来了，暂不阻塞）；后续中断/定时器问题再看。
- `pe_arm_init_debug: failed to find cpu-debug-interface`——同上，暂不阻塞。
- 其它 msm8996 不支持的 ARMv8.1+ 指令：用「未定义指令 + instr 编码」快速定位（见 §9.2）。
- 多核（当前 `cpus=1` 单核启动；hackios 的 natrium 配置是 4 核）——等单核启动稳定后再开。

### 验证方式

每修一版：push → dispatch `checkpoint: 0` → 下载 artifact → 提示用户
`fastboot boot qcomloader-boot.img` → `cat /sys/fs/pstore/console-ramoops-0`。
**不复现就无法确认**（没有模拟器，QEMU 的 BCM2837 端口不能直接代替 msm8996）。

---

## 9. 调试方法与坑

### 9.1 检查点（checkpoint）机制

`qcomloader` 用 `EXTRA_CFLAGS="-DQCOMLOADER_BOOT_XNU=1 -DQCOMLOADER_CHECKPOINT=<n>"` 编译，
把检查点号写进 XNU 的 `XNULDRST` 槽（物理 0x9655E7F0）。内核执行到 `loader_checkpoint(n)` 时：
- 命中 → 返回 qcomloader 的 stub → stub 写日志到 ramoops + 复位（`reason=2`，日志空）；
- 没命中 → 继续执行；panic 时走 `loader_return` 带回日志（`reason=0`，`len>0`）。

日志通道：ramoops mem 0x92900000，size 0x100000，**console 区 0x92920000**，size 0x80000，
`DBGC` 头；手机 `/sys/fs/pstore/console-ramoops-0` 读回。

### 9.2 用内核符号表解析 panic（本机可做）

下载的 `qcomloader-boot.img` 里 payload → `kernel` 是 Mach-O；本地用 Python 解析符号表，
把日志里的 `pc/lr` 地址映射回函数：

```python
# 1) 解 zip/gzip 取出 payload → 取 'kernel' entry（XNUP 段格式：name[16]+size+reserved+data，16 字节对齐）
# 2) 读 Mach-O：offset 0x20 起 ncmds 个 load command，找 LC_SYMTAB(0x2) 得 symoff/nsyms/stroff/strsize
# 3) 找 __TEXT_EXEC(0x19) 的 vmaddr/fileoff，把 vaddr 映射到 file offset
# 4) 对日志里的地址做 bisect 找最近的符号 + 偏移
```

历史用过的命令模式（PowerShell + `py -c`）见对话记录；关键是：
`nearest(pc)` → `_函数名 + 0x偏移`。**pc 落在某函数 +0xNN 时，直接去该函数源码/反汇编里找那条指令。**

### 9.3 反汇编验证

拿到 kernel 镜像后可以反汇编任意地址，确认编译结果（如「`d5384268` 是否消失」）：

```python
# 用 struct.unpack_from('<I', kernel, off) 逐条读 32-bit 指令；
# 已知指令编码可用于搜索/校验，例如：
#   mrs x8, S3_0_C4_C2_3  = 0xD5384268   (读 PAN)
#   msr S0_0_C4_C1_4, x8  = 0xD500419F   (写 PAN)
```

### 9.4 常见坑

1. **artifact 名字含 checkpoint**（`qcomloader-payload-boot-cp<N>`），按 `created_at` 取最新，
   **不要依赖列表顺序**；shas 相等时注意是不是旧 run。
2. **GitHub API 提交时 `-Message` 不要带引号/反斜杠**（会 404）。
3. **CI 偶发卡在 Tools 步骤**（>16 分钟）→ 取消重跑。
4. **本地无 aarch64 编译器/WSL**：所有构建走 GitHub Actions。本机只做编辑 + API 提交 + 下载 + 分析。
5. `make-boot-payload.sh` 只在 `qcomloader.bin` 不存在时才重新编译 loader —— 改了 `qcomloader.c`
   必须先重新生成（CI 里每步都是干净环境，无此问题；本地复现时注意）。
6. **stub 的 MMU 状态**：汇编检查点宏会关 MMU，C 的 `loader_jump()` 不关 → stub 必须自己清
   SCTLR（MMU/DCache/ICache，先 `ic iallu`）后使用物理地址的栈/ramoops。
7. **DT 指针**：`boot_args.deviceTreeP` 必须是 KVA（`dt_pa - slide`），不是物理地址。
8. **PAN**：msm8996 无 PAN，`__ARM_PAN_AVAILABLE__` 必须为 0，否则读写 PSTATE.PAN 都会
   未定义指令 panic（且发生在上下文切换路径）。
9. 刷机前提醒用户备份/救砖手段：`fastboot boot` 不写存储；挂死长按电源 15–20 秒；
   vol-down+power 进 fastboot，`fastboot reboot`；最后 MiFlash/EDL。

### 9.5 日志解读速查

| ramoops 特征 | 含义 |
| --- | --- |
| `--- XNU returned: reason=2 log=... len=0 ---` | 命中检查点（正常返回） |
| `reason=0` + `--- panic buffer ---` + `len>0` | 内核 panic，带完整内核日志 |
| `== EARLY PANIC: ...` / `== PANIC: ...` | hackios 早期异常处理器 panic（含 pc/instr/esr/far） |
| `Undefined kernel instruction: pc=... instr=...` | msm8996 不支持的 ARMv8.1+ 指令 → 解码 instr 定位 |
| `Assertion failed: ... at pc 0x...` | 内核 assert → 用符号表定位函数/源码行 |
| 日志停在 `jumping to ...`、无 XNU 返回 | 挂死（不是 panic）→ 手动重启后 ramoops 无新增 |
| `** Stackshot Succeeded **` | panic 时内核生成了 stackshot（说明 panic 路径正常） |
| `GenericARMPE: platform ...` / `IONVRAM.cpp:...` 等 | IOKit 驱动日志，判断进度用 |

---

## 10. 给 codex 的起步清单

1. 读：`hakios-msm8996/README.zh-CN.md`（进度/修复表）、`hakios-msm8996/notes/qcomloader.md`（loader 逐阶段）、
   本文件。
2. 拿 token（`$env:GH_TOKEN`），确认能 `GET /repos/LuNanzhi/hakios-msm8996`。
3. 做 §8 P0：给 `qcomloader.c` 的 `/chosen` 加 NVRAM 属性 + `build_nvram_image()`（抄 hackios `nvram.c`）。
4. 按 §4 推送 → 触发 `checkpoint: 0` → 下载 artifact。
5. 把镜像给用户刷机，按 §9.5 读日志，继续定位下一处。
6. 每修一个问题：**在 `notes/qcomloader.md` 或 README 的修复表里补一行**（症状/原因/修复）——
   这是这个项目最重要的文档资产。

**关键原则**：一次只改一件事；能进检查点就先设检查点定位（省去乱猜）；每次改动都要有
ramoops 证据（不复现就不算修）。
