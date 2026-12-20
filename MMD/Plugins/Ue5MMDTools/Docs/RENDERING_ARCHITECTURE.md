# 当前渲染架构

工作台与引擎适配表于 2026-12-19 UTC 更新，其余路径沿用 2026-11-10 源码核对。历史截图与测试结果保留各自实际日期。

## 2026-12-15 工作台沿用 UE 当前关卡视口

工作台不覆盖 UE 的屏幕百分比、抗锯齿、光追、后期或阴影采样。经典材质的阴影过滤恢复原有实现，取消视图族上的轻量标记。兼容光照与阴影仍在同一次 SetupView 中共用一次世界检查，不跨帧缓存。原生逐灯协议与 MRQ 不变。

点击[测帧耗时](MMD_STUDIO_WORKBENCH.md#关卡视口与测速)才注册只读的 `FStudioViewportMeasurement`，采样结束即释放。记录编辑器全帧耗时与进程内 MMD 物理计数增量，区分视口、动画与求解开销。

## 2026-12-15 经典角色编辑器近景

经典材质仍读取兼容光照。主辅光共用 `LightDataRT` 第 2 行第 18 号 texel 的有效灯位范围。缺少元数据时按容量回退。阴影强度为零时跳过 PCF。UE 拾取 ID 视图不再单独提交兼容灯光和四级阴影。

编辑器透视视口默认启用 `r.MMD.Shadow.TrimEditorCascades 1`。每帧沿用四级原有分割、分辨率和滤波。仅当经典角色接收阴影的包围盒都在某一级的淡入区之前，且该级能覆盖采样范围时，省去后续深度绘制与图集拷贝。被省略级的有效深度范围为零。投射者仍按原规则处理，不跨帧复用深度。

无有效接收者、其他兼容材质、扫描超过 256 个组件、正交或立体视图等情形保留完整级联。仅编辑器世界的非游戏视角参与裁剪，PIE、运行时与原生逐灯后端沿用原路径。自定义图集读取出现异常时，可设 `r.MMD.Shadow.TrimEditorCascades 0` 对照。[验证与限制](Screenshots/2026-12-15-studio-performance/README.md)

## 当前工作台与渲染路径

[MMD Studio](MMD_STUDIO_WORKBENCH.md) 在当前关卡创建可编辑的 UE 方向光和电影摄像机，通过 Sequencer 组织镜头并向 MRQ 添加任务。编辑器入口在 `Source/Ue5MMDToolsEditor/Private/Studio/`。灯组保留关卡已有照明，请检查叠加后的曝光。渲染后端与 shader 协议沿用下文。

工作台[试拍与材质库](STUDIO_LOOKS.md)分三条路径。判断时看实际父材质、Profile 和后端状态。

- **经典 PMX** 是单独导入的默认值。Unlit 兼容材质仍依赖下文的灯光数据与阴影 RT。
- **Studio Toon** 由 [MMDStudioToonCommandlet](../Source/Ue5MMDToolsEditor/Private/Editor/MMDStudioToonCommandlet.cpp) 创建 3 个原生 Substrate Toon 父材质、16 个普通 Toon Profile 和 48 个对应实例。[TMMDStudioSurface.usf](../Shaders/TMMDShader/TMMDStudioSurface.usf) 只准备底色、饱和度与基于几何的边缘反光。明暗、阴影和高光交给 UE Toon。没有终末地或暖暖的专用标记及 payload。半透明走自己的表面渲染路径。旧光照按需休眠识别这些父材质，但不会把它们送进终末地的专用 BSDF。
- **终末地 V2 和暖暖** 的完整风格仍经 `MMDStageLibrary` 选材，绑定专用 Profile 和 Face 数据。不能靠换一个槽的父材质代替整个流程。

工作台整角风格是组件内嵌的材质实例，`UMMDStudioStyleState` 保存来源和当前覆盖，也记录由工作台接管的 PMX overlay。启用时沿用原 PMX 几何膨胀与顶点边线倍率。Actor 重建和 BeginPlay 按当前状态恢复。关卡已存在的后处理与灯光保留，工作台只在自己的两个全局体积内设置 GI／反射和调色。

宿主 `DefaultEngine.ini` 保留 GI 及反射方式 1，启用网格距离场、Lumen 细节追踪以及硬件可用时的光追，开启 Substrate、逐灯 Toon、adaptive 格式 1、Profile 分辨率 256 和原生 Mode2。CSM 与 SMAA 保持不变。具体视图受硬件与画质设置影响，插件发行包不会改写其他工程的配置。

## 终末地 V2：原生材质缓冲与逐灯 BSDF

终末地 V2 已接入 Substrate Toon。当前适配表登记 UE 5.8.3 / CL58210709 与 5.8.4 / CL58902052。16 份 shader 按版本核对，另有两份可选引擎 C++ 文件在存在时核对。有效配置下，不透明与 Masked 材质在 BasePass 写入 Substrate packed 材质缓冲，延迟光照读取数据，调用插件 BSDF 计算当前灯的响应。原生阴影、间接光和反射参与各自阶段的合成。

这里的“走 GBuffer”指原生延迟材质缓冲路径，实际使用 Substrate 的 packed 布局，不是增加一套插件 GBuffer RT。符合门控的 Skin／Face 数据利用现有字段及额外 word 跨 pass 传递。透明 Skin／附脸层使用 Surface Forward 内的 inline payload，不把透明路径误称为延迟 GBuffer 读回。

当前共享后端：`mmd-native-bsdf-v15-style-profiles`／Cooked协议15，Graph7、终末地Profile布局42、payload5、FaceData5、Frame1保持。v15新增暖暖独立风格路由，终末地原有响应分支保留；v14的实测记录仍按原日期引用，不能当作v15回归结果。

核对入口：

- [原生材质生成器](../Source/Ue5MMDToolsEditor/Private/Editor/MMDEndfieldToonPresetsCommandlet.cpp)：`MSM_DefaultLit`、`UMaterialExpressionSubstrateToonBSDF`、`FrontMaterial` 和专用 CustomOutput。
- [后端适配](../Source/Ue5MMDTools/Private/Rendering/MMDEndfieldNativeBackend.cpp)：多版本引擎签名表（`MMDEndfieldBackendEngineProfiles`）、BasePass／packed export/read、延迟与透明灯光、间接光／反射的工程副本适配。
- [逐灯 BSDF](../Shaders/Core/TMMDEndfieldNativeBSDF.ush)：消费当前灯和原生 `FShadowTerms`。
- [间接光合成](../Shaders/Core/TMMDEndfieldNativeIndirect.ush)：在原生合成阶段处理 diffuse/specular 贡献。
- [运行时选材质](../Source/Ue5MMDTools/Private/Stage/MMDStageLibrary.cpp)：依据 Substrate 能力、预设原生父材质与角色选择实际路径，不能只凭预设名字推断。

使用原生 Toon 需要开启 Substrate，并配置对应父材质；插件自定义 BSDF 还需要原生后端成功启用及匹配的 Profile。受支持引擎版本表、源 hash、映射和 Cooked 协议不符时拒绝自定义适配或保留原生回退。安装引擎文件不写入，私有 shader 的适配副本在工程 Intermediate 内；这依然是固定版本的私有接口适配。

完整用法与限制见[原生后端](ENDFIELD_NATIVE_BACKEND.md)、[维护指南](ENDFIELD_NATIVE_RENDERING_GUIDE.md)、[分发说明](ENDFIELD_PLUGIN_DISTRIBUTION.md)。原生接入不等于终末地完整画质已验收。

## Reference 与旧材质：Unlit 兼容路径与按需休眠

`M_MMD_Reference_*`、旧 Endfield 及部分通用材质仍使用 Unlit Custom，读取 `LightDataRT`、插件阴影 RT、天空 SH 和环境镜面。它们是仍存在的兼容路径，不代表终末地 V2 的原生架构。

原生 V2 与原生暖暖不依赖旧灯光／阴影 RT 取光。通过 `r.MMD.LegacyLightPipeline.AutoSleep`（默认 `1`）与 `MMDEndfieldNativeProfile::DoesWorldRequireLegacyLightPipeline`，当当前 World 存在受管 MMD 角色材质且全部为原生 Substrate Toon（无 Legacy Unlit 角色材质或旧动态舞台材质）时，`UMMDShadowMapSubsystem` 与 `UMMDAnimeLightDataSubsystem` 会按需跳过该帧的四级 `MMDShadowMapRT` 捕获及 `LightDataRT` 采集；切回兼容 Unlit 材质或放入旧舞台时立即恢复。自动化测试已验证门控与状态切换，但未做独立 GPU 帧耗时基准测试前不宣称具体帧率提升数值。

暖暖最初实验误用了 SilverCity Reference Unlit 模板，视觉被用户否决；[旧实验记录](Screenshots/2026-10-19-infinity-nikki/README.md)保留证据。当前 `DA_Render_InfinityNikki` 已改为配置独立原生父材质和六类 Profile，共用已有材质缓冲、逐灯与 GI／反射入口；旧三份 Unlit 材质仅作非 Substrate 回退。暖暖不写入终末地 RD／RS，使用独立响应，见[原生暖暖说明](INFINITY_NIKKI_NATIVE_RENDERING.md)。迁移和画面验收分别记录。

后续暖暖等新风格应先复用或扩展已存在的原生材质、载荷和逐灯入口；风格公式与 Profile 可以独立维护，不能因名字不同就重新建立一套旧 Unlit 光照链并当作原生接入。

## 已移除或只供历史查阅的说明

旧 `ANIME_RENDERING_GUIDE.md` 描述的全屏 Compute 卡通重映射已没有对应源码，现已删除。它与 Substrate 延迟 BSDF 不是同一方案。

`PHASE_TWO_*`、旧路线图、旧交接和日期截图描述各自批次；其中的“当前”“下一步”不能用作今日架构或执行指令。最新状态从本文及具体功能指南读取，旧验证仅作为历史证据。

`TMMDAnimeFace.usf` 仍由用户维护。所有新风格保持仅底色可用与通用几何兜底，不要求模型自带固定 UV 的脸部阈值图；已有几何派生 FaceData 缓存的机制以[Face V5](ENDFIELD_FACE_V5_GUIDE.md)为准。
