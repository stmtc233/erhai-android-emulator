# 问题 4：软件渲染能否避开动态 GPA 映射（HVF 实测，2027-01-01）

**结论：可以。** `-gpu swiftshader` 加上“开启 Minigbm、关闭 Vulkan 与 GuestAngle”时，官方模拟器从冷启动到关机只有 1 次 `hv_vm_map`，就是启动时的主 RAM。桌面、APK 安装与运行、GLES、视频播放、旋转屏幕都正常，启动后没有新增映射。

真正起作用的是 transport 和 gralloc，不是渲染器：只换成 SwiftShader 仍然会动态映射，而用宿主 GPU 渲染、特性开关相同时也没有动态映射。

## 环境

- Mac mini，Apple M6，16 GB，macOS 27.3.1，SIP 开启，普通用户。**不是目标平板**，这里只用 HVF 观测，不代表 Gunyah 上已能运行。
- 模拟器 37.3.10（BuildId 16970787）与镜像 API 37.0 `google_apis_playstore` arm64-v8a r7，都是本机 SDK 的独立副本。模拟器副本与原目录逐文件 SHA-256 一致（原目录多出的 4 个 `._*` 元数据文件除外）。
- AVD：4 vCPU，1080×2400。配置 2 GiB RAM，被模拟器自动提高到 4 GiB。每次清空数据、不用快照。摄像头和宿主音频关闭。
- 方法与复现：[`tests/gpa-map/`](../../tests/gpa-map/README.md)。两台 VM 同时运行，所以帧率只能粗看。

## 结果

`map` 的次数是累计值，包含主 RAM 那一次。

| 配置 | 启动完成 | APK、视频、旋转后 | Chrome、设置、桌面后 | 日志 |
| --- | --- | --- | --- | --- |
| 默认参数（对照组） | 9 | 18 | 20 | [default](m0-render-map-default.log) |
| 只加 `-gpu swiftshader` | 9 | 18 | 19 | [swonly](m0-render-map-swonly.log) |
| **`-gpu swiftshader -feature Minigbm,-Vulkan,-GuestAngle`（实验组）** | **1** | **1** | **1** | [soft](m0-render-map-soft.log) |
| `-gpu host -feature Minigbm,-Vulkan,-GuestAngle` | 1 | 1 | 1 | [hostgl](m0-render-map-hostgl.log) |

实验组前后共冷启动 5 次，每次都只有主 RAM 这 1 次映射，其中一次还打开过 YouTube。表中是最后一次完整运行；另有一次因 adb 短暂离线没装上 APK，脚本随后加了重试。实验组截图：[桌面](m0-render-map-home.jpg)、[测试应用](m0-render-map-app.jpg)。

四种配置都没有调用过 `hv_vm_protect`，所有调用都返回成功。QEMU 只静态导入 `hv_vm_map`、`hv_vm_unmap`、`hv_vm_protect` 这三个 stage-2 接口，`lib64` 下的动态库都不导入，所以没有漏记的入口。对照组能记到动态映射，说明观测本身有效。

## 对照组的映射从哪来

除主 RAM 外，全部落在 `goldfish_address_space` 的 BAR 1（`0x800000000-0x9ffffffff`）里：

| 大小 | 来源 | 生命周期 |
| --- | --- | --- |
| 64 MiB × 2 | `AddressSpaceSharedSlotsHostMemoryAllocatorContext::MemBlock` | 第一块在启动时，第二块在运行中；保持到关机 |
| 约 32 MiB（`0x2004000`） | `AddressSpaceHostMediaContext` | 视频解码时；保持到关机 |
| 32 KiB，反复 | `AddressSpaceHostMemoryAllocatorContext::allocate_impl` | 短暂存在，用完即解除 |

## guest 的 blob 能力

官方二进制仍然向 guest 声明了这项能力，guest 内核打印 `[drm] features: +virgl +edid +resource_blob +host_visible`，4 GiB 的 host-visible 窗口也分配了地址（virtio-gpu BAR 4，`0xa00000000`）。实验组里没有任何映射落进这个窗口，所以**能力在，但没有被用到**。Gunyah 后端仍应按 DESIGN.md 4.1 的计划不声明它们，这样就不依赖 guest 自觉。`goldfish_address_space` 设备在实验组里也还在，同样没有被用来映射。

## 代价

- 没有 guest Vulkan：`ro.hardware.vulkan` 未设置，依赖 Vulkan 的应用不可用。
- 没有 goldfish 硬件解码器：launcher 自动关闭 `HardwareDecoder`，H.264 由 guest 内的 `c2.android.avc.decoder` 软解。
- 更慢：测试应用的 GLES 动画约为 30 fps，对照组约为 55 fps。

## 没有覆盖

- 摄像头、录音与播放、多显示器、快照、长时间运行和 Play 商店里的大型应用。
- Gunyah：没有在平板上跑 Android。这里证明的是 guest 与宿主端不需要动态映射，不涉及 Gunyah 的中断、内存大小等问题。
- Chrome 只到首次运行页，没有浏览网页。
