# MMD Studio 试拍、材质和导入实测

[操作指南](../../STUDIO_LOOKS.md) · [工作台](../../MMD_STUDIO_WORKBENCH.md) · [变更记录](../../CHANGELOG.md)

截图捕获和原图归档于 **2026-12-19 UTC**，说明整理于 **2026-12-20 UTC**。全部为本机 UE 5.8.4 / CL58902052 Win64 编辑器原图。关卡视口使用 D3D12、SM6 和 RTX 3080。下表时间为 UTC。

## 实际画面

![赛璐璐、清昼与 Lumen，动作停在 29.6 秒](cel.png)

同一姿势下可比较[夜曲的发束和衣料](nocturne.png)与[樱雾的肤色和辉光](sakura.png)。夜曲只切换角色材质。樱雾同时切到精细档，不能据此单独估算提高 Lumen 质量的效果。

| 实拍 | 内容 | 时间 | 本机来源 |
| --- | --- | --- | --- |
| [场景页](scene.png) | 试拍、精细档、樱雾和强度 | 16:59:57 | Trial4，51192/page0.png |
| [材质页](materials.png) | 柔彩、柔线，24 张卡片，三张脸部近景 | 17:03:18 | Trial5，51164/page1.png |
| [半身 · 赛璐璐](cel.png) | 清昼，Lumen | 16:27:54 | Pose1，37860/cel-daylight-lumen.png |
| [半身 · 夜曲](nocturne.png) | 清昼，Lumen | 16:27:57 | Pose1，37860/nocturne-daylight-lumen.png |
| [半身 · 赛璐璐](sakura.png) | 樱雾，精细 | 16:27:58 | Pose1，37860/cel-sakura-cinematic.png |
| [全身 · 赛璐璐](full-shot.png) | 霓虹，Lumen | 16:58:04 | Pose3，41084/cel-neon-lumen.png |

- 来源目录为项目的 `Saved/MMDStudio/Automation/<进程号>/`。场景和材质页由 `Ue5MMDTools.Studio.Panel` 捕获。材质页使用较高窗口，以便展示所有卡片。
- [视口测试](../../../Source/Ue5MMDToolsEditor/Private/Tests/MMDStudioFrameTests.cpp)在临时空关卡中使用棚拍灯和背景纸。重新导入插件本机样本 `YYB Hatsune Miku_16th NO WING.pmx` 与 `CH4NGE.vmd`（动作目录署名 mobiusP）。用 AnimationSingleNode 停在 29.6 秒和 42.8 秒，按当前姿势取半身和全身，未播放物理。等待编译完成且至少绘制 28 帧后截取 1280 × 720 的实际透视视口。测试模型、动作和本目录截图不随插件包分发。
- 目检能分辨发束亮带、衣料明暗和调色差异。720p 下部分细发、手套和荷叶边描线仍有断点，鼻部可见小块暗色。自动取景只覆盖当前姿势，动作全程和输出画幅需要单独检查。

合并前版本 `1576713c` 包含以上画面。随后合入远端 `a7599080` 的经典材质、物理与预览改动，重新验证了 DX12 视口、试拍和保存重开。下面的计时仍对应合并前版本。

## 导入计时

同一台机器、同一组文件。模型有 351,932 个渲染顶点、634,970 个三角形、38 个槽、498 根骨骼、71 个形变目标。完整动作约 134.63 秒。使用 [FileDrop](../../../Source/Ue5MMDToolsEditor/Private/Studio/MMDStudioFileDrop.cpp) 分别模拟拖入模型和动作。每轮以新编辑器进程启动，使用 `-nullrhi`，均走首次生成模型资产路径。保留系统缓存与 DDC。每组 3 次取中位数，未计编辑器启动时间。

| 阶段 | d3348115 基线三次，毫秒 | 本次三次，毫秒 | 中位数变化 | 用时减少 |
| --- | --- | --- | --- | --- |
| PMX 拖入到角色就绪 | 8729.872 / 8179.730 / 8335.966 | 6097.740 / 6135.346 / 6873.335 | 8.34 → 6.14 秒 | 26.4% |
| VMD 拖入到同步应用返回 | 28616.591 / 38784.182 / 39322.598 | 1150.783 / 1081.259 / 859.077 | 38.78 → 1.08 秒 | 97.2% |

本机记录在 `Saved/StudioIteration/20261219/` 的 DragBase2–4 和 DragTile1–3。VMD 计时不含后续异步压缩。另在 D3D12、SM6 下用 Trial6 将 VMD 和 PMX 一次拖入，记录到就绪 6523.851 毫秒，38 槽均有底图，22 个不透明、16 个透明。该值为单次独立观察，不含之后的试拍、后台着色器编译或成片渲染。耗时取决于模型、动作、电脑和缓存。

## 核对范围

- [动作对照](../../../Source/Ue5MMDToolsEditor/Private/Tests/MMDMotionEquivalenceTests.cpp)逐帧核对 91 条轨道、4,040 帧共 367,640 个局部变换，使用零容差 `FTransform::Equals`，并核对全部 26 条表情曲线。贴图透明度寻址对照 129,933 个坐标，覆盖负坐标、非二次幂尺寸和三种寻址模式。Equivalence2 两项通过。
- SampleBase 与 SampleTiles 的网格索引 CRC 同为 `3584579A`，动作截至源帧 300 的 CRC 同为 `A71E5A27`。ValidateTiles 的导入验证 37 项通过，包含取消与关闭。该样本的 168 个 SDEF 顶点仍按 BDEF2 近似。
- StudioFinal 的工作台、取景与后端签名测试 18 项通过。另行启用真实文件和视口选项。Trial6 验证试拍、Sequencer 切镜、整步撤销与重做。FreshLookFinal 和 LookFlowFinal 分别验证 38 槽与 47 槽角色的风格、保存重开和恢复。SpheresV3 检查无角色预览。
- PoseFinal 在实际视图的最终后处理设置中读到快速预览为无动态 GI 和 SSR，Lumen 与精细档均为 Lumen GI 和反射。五种调色的辉光强度分别为 0.23、0.65、0.48、0.72 和 0.19。仅凭设置不能判断每个像素的追踪方式。
- ReadbackV3 与空白宿主均只读核对 69 个资源，0 错误、0 警告、0 写入。Win64 BuildPlugin 的编辑器开发版及游戏开发版、发行版构建通过，空白宿主后端协议读回 15。报告在本机 `Saved/Dist1220-B/distribution.json`。本轮未验证独立 Cooked 游戏、完整 MRQ 输出或 GPU 帧耗时。

合并后另通过 34 项无图形自动化、DX12 拖入试拍与材质面板测试，以及视口光照和 38 槽角色保存重开测试。合并后未重新执行三轮计时或独立发行包构建。
