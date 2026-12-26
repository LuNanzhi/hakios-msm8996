# natrium · iOS 16.5 (20F66) · 2026-12-26

[English](../README.md) · [中文](../README.zh-CN.md) · [运行时源码 / runtime source](https://github.com/LuNanzhi/hakios-msm8996/tree/natrium/xnu-ufs-runtime)

## 真机记录

平台为小米 5s Plus（骁龙 821），使用 XNU 与选取的 iOS 16.5 用户态组件。测试采用临时启动和空白内存数据目录。GitHub Actions 编译结果与本地真机测试分别记录；同一构建可用于多次本地打包测试。

- [51812025567](https://github.com/LuNanzhi/hakios-msm8996/actions/runs/51812025567)：CoreGraphics 绘图和 IOSurface 跨进程共享。两个进程各核对 8,192 个像素，误差均为零。
- [51813939301](https://github.com/LuNanzhi/hakios-msm8996/actions/runs/51813939301)：540×960 BGRA 测试图通过显示驱动直绘，实体面板上目视确认圆环、对勾和彩条。此后测试关闭直绘。
- [51882553779](https://github.com/LuNanzhi/hakios-msm8996/actions/runs/51882553779)：`backboardd` 完成启动，Core Animation 两轮主显示器查询与远程上下文创建成功。后续本地测试确认 RunningBoard 握手。
- [51915891899](https://github.com/LuNanzhi/hakios-msm8996/actions/runs/51915891899)：依次加入 CoreFoundation 元数据、数据迁移服务、移动用户 `lsd` 和 PaperBoardUI 渲染服务。本地测试 `5191589189903` 记录到 FrontBoard 完成初始化和主显示器连接。`5191589189904` 中背光状态为 Off，六分钟内未记录图层提交。通知快照未通过。

### [51924090600](https://github.com/LuNanzhi/hakios-msm8996/actions/runs/51924090600) · 最新测试

手机源码 [a4fb349](https://github.com/LuNanzhi/hakios-msm8996/commit/a4fb349de781664a40df0a2341e90faaa3baf3b4)。本轮把详细日志从 SpringBoard 切换到 `SBRendererService`，观察时间仍为 360 秒。

- `backboardd` 完成初始化并与 RunningBoard 握手，前后两次显示查询和两次远程上下文创建均通过。自动验收因 `notifyd` 状态快照返回 `errno=2` 失败。
- 渲染进程 55、58 都收到 `renderRequest:reply:`。解码 `Image` 时，`PBUICodableImage` 的 `initWithCoder:` 返回空值，请求被丢弃。
- SpringBoard 进程 25、56 均因 `NSInvalidArgumentException` 终止，字典的 `objects[0]` 为空。两份调用栈都经过 `SpringBoardHome + 0x723b0` 和 `IconServices + 0x6f9c`。下一步检查通用应用图标的来源和渲染请求中的图像数据，分别验证这两条路径。
- RunningBoard 另有 `EXC_GUARD` 记录。未发现合成器图层提交。已恢复 Android 并清理暂存。

## Hardware evidence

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
