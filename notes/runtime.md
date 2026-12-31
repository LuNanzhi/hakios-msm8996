# natrium · iOS 16.5 (20F66) · 2027-01-01

[English](../README.md) · [中文](../README.zh-CN.md) · [运行时源码 / runtime source](https://github.com/LuNanzhi/hakios-msm8996/tree/natrium/xnu-ufs-runtime)

## 最新真机结果 · Tests 7–10

**第十轮照片中的底部提示为 “Press home to open”。** 轻触手机正面下方的电容式 Home 键后，用户没有看到响应。Android 下 `synaptics_dsx` 声明了 `KEY_HOME`，XNU 到 BackBoard 的按键事件传递仍未验证。画面为白底，未见时钟、壁纸或桌面。苹果启动图标及解锁流程仍待验证。

| 轮次 / 本地编号 | 测试配置 | 实体屏幕与日志 |
| --- | --- | --- |
| 7 · `5296814397202` | [构建 52968143972](https://github.com/LuNanzhi/hakios-msm8996/actions/runs/52968143972)，加入 7 个 CoreEmoji 资源文件 | 首次看到白底、电池轮廓及方框占位字。约 437 秒时提交 surface 5、7，未再记录 CoreEmoji 断言。缺少独立像素探针通过标记。 |
| 8 · `5300070425701` | [构建 53000704257](https://github.com/LuNanzhi/hakios-msm8996/actions/runs/53000704257)，加入 SFUI 拉丁字符子集和 ImageIO 对照探针 | 黑屏，显示状态仅记录到 off，首次交换为空。四项 CA 探针超时。 |
| 9 · `5296814397203` | 第七轮构建加同一字体子集 | 黑屏。约 327 秒时驱动收到 surface 5，随即发生 `vcputc_lock` 超时。按同 UUID 内核符号解析，显示线程在 `gc_enable` 等锁，持锁核心在 `gc_scroll_up` 绘字。 |
| 10 · `5301002635201` | [构建 53010026352](https://github.com/LuNanzhi/hakios-msm8996/actions/runs/53010026352) · [手机源码 72d491f](https://github.com/LuNanzhi/hakios-msm8996/commit/72d491fbbdacbb7c1e758edab4f45a76a5f47ca6) | 约 532.0–533.6 秒，交换 2–8 交替提交 surface 6、8（1125×2436 BGRA）。照片确认英文提示可读。未记录内核崩溃或 SpringBoard 异常退出。 |

四轮均关闭直绘。第十轮在内核基线 `c62056c` 上由手机工作流应用[滚屏补丁](https://github.com/LuNanzhi/hakios-msm8996/blob/72d491fbbdacbb7c1e758edab4f45a76a5f47ca6/tools/natrium-console-handoff.py)，保留 `-v console_screen=1 natrium_console=1`。当图形接管已停用文字控制台时，正在滚动的代码在下一行提前结束滚动循环。未放宽锁超时。关闭文字输出的中间构建 `53009231445` 未在手机上运行。

**验收限制：** 第十轮缺少偏好写入成功标记，四项 CA 探针中仅延迟远程上下文创建通过。默认进程和注册软件 HEVC 的对照进程中，PNG、JPEG 分别输出 278 和 775 字节；HEIC 目标创建成功，`CGImageDestinationFinalize` 失败，输出 0 字节。渲染服务两次解码失败，实际请求是否使用 HEIC 未确认。Android 已恢复，暂存已清理，ADB shell UID 为 2000。

**Hardware evidence.** Test 7 showed placeholder glyphs. Test 8 had no nonzero layers. Test 9 received a layer but panicked during console handoff, with no visible UI. In test 10, the phone displayed “Press home to open” and a battery outline. Seven swaps carried nonzero surfaces. The capacitive Home key produced no visible response. The clock, wallpaper, boot logo, unlock and Home Screen remain unverified. Verbose boot stayed enabled. The earlier panic did not recur in this run. Automated checks still failed: the preferences write marker was absent, three CA probes timed out and HEIC finalization failed in both processes. Android was restored and staging removed.

## 早期真机记录

平台为小米 5s Plus（骁龙 821），使用 XNU 与选取的 iOS 16.5 用户态组件。测试采用临时启动和空白内存数据目录。GitHub Actions 编译结果与本地真机测试分别记录；同一构建可用于多次本地打包测试。

- [51812025567](https://github.com/LuNanzhi/hakios-msm8996/actions/runs/51812025567)：CoreGraphics 绘图和 IOSurface 跨进程共享。两个进程各核对 8,192 个像素，误差均为零。
- [51813939301](https://github.com/LuNanzhi/hakios-msm8996/actions/runs/51813939301)：540×960 BGRA 测试图通过显示驱动直绘，实体面板上目视确认圆环、对勾和彩条。此后测试关闭直绘。
- [51882553779](https://github.com/LuNanzhi/hakios-msm8996/actions/runs/51882553779)：`backboardd` 完成启动，Core Animation 两轮主显示器查询与远程上下文创建成功。后续本地测试确认 RunningBoard 握手。
- [51915891899](https://github.com/LuNanzhi/hakios-msm8996/actions/runs/51915891899)：依次加入 CoreFoundation 元数据、数据迁移服务、移动用户 `lsd` 和 PaperBoardUI 渲染服务。本地测试 `5191589189903` 记录到 FrontBoard 完成初始化和主显示器连接。`5191589189904` 中背光状态为 Off，六分钟内未记录图层提交。通知快照未通过。

### [51924090600](https://github.com/LuNanzhi/hakios-msm8996/actions/runs/51924090600) · 图标与渲染问题基线

手机源码 [a4fb349](https://github.com/LuNanzhi/hakios-msm8996/commit/a4fb349de781664a40df0a2341e90faaa3baf3b4)。本轮把详细日志从 SpringBoard 切换到 `SBRendererService`，观察时间仍为 360 秒。

- `backboardd` 完成初始化并与 RunningBoard 握手，前后两次显示查询和两次远程上下文创建均通过。自动验收因 `notifyd` 状态快照返回 `errno=2` 失败。
- 渲染进程 55、58 都收到 `renderRequest:reply:`。解码 `Image` 时，`PBUICodableImage` 的 `initWithCoder:` 返回空值，请求被丢弃。
- SpringBoard 进程 25、56 均因 `NSInvalidArgumentException` 终止，字典的 `objects[0]` 为空。两份调用栈都经过 `SpringBoardHome + 0x723b0` 和 `IconServices + 0x6f9c`。
- RunningBoard 另有 `EXC_GUARD` 记录。未发现合成器图层提交。已恢复 Android 并清理暂存。

### 六轮真机追踪

下表中的 13 位编号标识本地重新打包的测试。前四轮沿用构建 `51924090600`，观察时限为 360 秒。第五、六轮各自使用新构建，时限为 540 秒。各轮都关闭直绘，每次重新暂存并校验 UFS 映射。

| 本地测试 | 变更 | 真机结果 |
| --- | --- | --- |
| `5192409060001` | 补入 MobileIcons 默认图标、掩模、IconServices 和图像相关框架资源 | 图标空值异常未复现。UIKit 缺少排序字典的地区标识；渲染服务两次解码失败。 |
| `5192409060002` | 补入 UIKitCore 英文分组索引和 MobileCoreTypes 类型声明 | 越过排序断言，两次在 `LanguageIdentifier.c:621` 检查文件时中止。 |
| `5192409060003` | 加入完整 `langid.inv`（9,152,288 字节），扩大 APFS 压缩范围 | 语言识别断言未复现。AddressBookLegacy 调用 CoreFoundation 时访问地址 `0x8`。 |
| `5192409060004` | 加入 AddressBookLegacy 包信息和英文 `ABLocalizableDefaults.plist` | 记录到锁屏控制器活动。未记录 SpringBoard 崩溃；末次主线程采样在 `AttentionAwareness + 0x11490`，等待 `getDebugPreferences:`。 |
| `5296454784601` | [构建 52964547846](https://github.com/LuNanzhi/hakios-msm8996/actions/runs/52964547846) · [3501e31](https://github.com/LuNanzhi/hakios-msm8996/commit/3501e310876d3c6e1395e2ce8b8be81458875c67) · 延长观察并增加独立图像往返测试 | 末次采样仍在同一位置，系统 HID 插件数为零。PNG 通过，动态位图解码失败。早期图形探针超时，延迟 CA 查询通过。 |
| `5296814397201` | [构建 52968143972](https://github.com/LuNanzhi/hakios-msm8996/actions/runs/52968143972) · [bd929cb](https://github.com/LuNanzhi/hakios-msm8996/commit/bd929cb9ecb0687c03d5f0a5a12d3e99e4be5801) · 加入原版注意力过滤器配置和独立软件 HEVC 对照进程 | 已加载 1 个 HID 插件，`com.apple.AttentionAwareness` 建立监听和客户端连接。两次 SpringBoard 启动都记录到 `backlight-on` 和 `digitizerEnabled: YES`，随后因找不到 CoreEmoji 资源包中止。 |

**第六轮判据：** 首次和延迟 CA 显示查询、远程上下文创建均通过。两次 framebuffer 交换均为 `surfaces 0 0 0 0`，没有有效图层。RunningBoard 握手后出现 `EXC_GUARD`，自动验收失败。硬件屏幕显示、实际触摸和自带应用仍需独立验证。

**图像对照：** 原版 PNG 往返后尺寸一致。64×64 动态位图在默认进程和软件 HEVC 注册成功的探针中均返回零字节，错误为 `PaperBoardImageEncoding` 代码 2，解档错误为 4865。软件编码器只在探针进程注册。`SBRendererService` 丢弃了四次请求；这些请求的具体图像表示和失败原因尚未确定。

**恢复：** 第六轮定时返回后已保存日志。手机回到 REC 时 Fastboot 型号查询仍在等待。结束该只读查询并重新核验设备后，通过临时引导恢复 Android，确认开机完成、暂存文件删除和 ADB UID 2000。之后为型号查询增加了 12 秒超时，已离线测试。未永久刷写。

## Hardware evidence

The first four follow-up tests reused build `51924090600`. Restoring the default icon
assets, UIKit section index, language identification data and AddressBookLegacy defaults
let SpringBoard reach the lock-screen controller. Two snapshots, with 360 s and 540 s
limits, caught its main thread in `AttentionAwareness` awaiting `getDebugPreferences:`.

In test `5296814397201`, the original HID filter registered and the service accepted
connections. Both SpringBoard instances reached the display-on state and then aborted
with `CoreEmoji framework bundle could not be found`. All four CA checks passed.
RunningBoard exited with `EXC_GUARD` after a successful handshake. Both swaps contained
only zero surface IDs. No lock screen or home screen was confirmed in that run.

The original PNG passed the dimension round trip. For a generated 64×64 bitmap,
both probe processes returned zero encoded bytes (`PaperBoardImageEncoding`, code 2)
and unarchive error 4865. Software HEVC registration succeeded in the second probe
only. Four renderer requests failed to decode; their exact representation is unknown.
Android was restored after retrying a stalled Fastboot identity query. The temporary
file was removed and the ADB shell returned to UID 2000.

### Earlier baseline

In run 51924090600 both renderer instances dropped `renderRequest:reply:` during
`PBUICodableImage` decoding. Both SpringBoard instances aborted on a nil dictionary
value in the generic icon preparation path. Whether these failures share a cause
is unknown. The window server and both pairs of CA probes succeeded, but no compositor
layer submission was recorded. The notifyd status snapshot failed with errno 2;
RunningBoard also reported `EXC_GUARD`. Android was restored and staging removed.

The 1080×1920 panel displayed a direct test pattern. Core Animation reported a
1125×2436 logical display. A successful remote context or a connected display
does not establish that a SpringBoard frame reached the panel. A visible interface,
touch interaction and built-in application launches each require a separate test.
Local DNS and configuration probes cover the local machine only.

The runtime workflow uses `checkpoint=0`, `cpu_limit=4` and
[kernel c62056c](https://github.com/LuNanzhi/hakios-xnu-kernel/tree/c62056ce1b01540a4eb90c21655788bdc5056475).
The host adds the local APFS root and verified cryptex map after CI. Keep the test
image, map, raw logs and any Apple files private. Android temporarily stages the
cryptex on ext4; the XNU test reads the mapped ranges. Capture the previous boot's
ramoops before another reboot. Verify Android recovery, staging cleanup and normal
ADB privileges after the run. A truncated log cannot establish that an omitted event
never happened.
