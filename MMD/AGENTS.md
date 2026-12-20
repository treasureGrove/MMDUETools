# 渲染架构入口

2026-10-19：先读 [当前渲染架构](Plugins/Ue5MMDTools/Docs/RENDERING_ARCHITECTURE.md)。终末地 V2 与迁移后的暖暖共用 Substrate packed 材质缓冲、延迟逐灯及原生 GI／阴影入口，风格响应与 Profile 独立；Reference／旧材质的 Unlit 兼容路径单独存在。共享后端现为v15／Cooked协议15，旧暖暖实验已被用户否决，不能引用其截图当作新结果。父目录 AGENTS 的旧 LightDataRT 全局摘要已替换，历史交接不作为当前架构或会话授权。

## MMD Studio 工作台

2026-12-14 新增[工作台使用与验证](Plugins/Ue5MMDTools/Docs/MMD_STUDIO_WORKBENCH.md)。编辑器实现位于 `Source/Ue5MMDToolsEditor/Private/Studio/`，场景、材质、物理、输出四页与本机 CLI / MCP 共用关卡操作。运行时物理覆盖在 `UMMDPhysicsProfile` 上，保留 PMX 原数据。工作台使用 UE 方向光、CineCamera、Sequencer 和 MRQ，未变更原生 shader 协议。材质槽换父材质不包含专用风格整套 Profile 与 Face 绑定。旧角色工坊与离线导入仍保留。

2026-12-19 UTC [一键试拍、材质和画面设置](Plugins/Ue5MMDTools/Docs/STUDIO_LOOKS.md) 支持一次拖入一个 PMX 和一个 VMD。工作台的 16 个新材质使用原生 Substrate Toon，整角与逐槽 PMX 描边状态由 `UMMDStudioStyleState` 持有。调色和 Lumen 档位分体积控制。经典导入与旧舞台仍可使用兼容路径。原生后端登记 5.8.4 / CL58902052，仍校验引擎源码与 shader 签名，协议保持 15。

2026-12-15 [关卡视口与测速](Plugins/Ue5MMDTools/Docs/MMD_STUDIO_WORKBENCH.md#关卡视口与测速) 沿用当前 UE 画质。仅测速期间创建只读视图扩展。工作台不按显存修改内部渲染比例、光追、后期或经典阴影过滤。区分视口尺寸、UE 内部比例、GPU 计时和编辑器帧间隔。

MMD 物理在游戏线程按有效配置创建 Bullet 世界，动画节点与单动画播放器共用初始化，组件空间烘焙与实时播放共用刚体同步逻辑。保留 PMX 刚体顺序、模式 2 平移锁定和原模拟步长。修改时对照[真实角色测试](Plugins/Ue5MMDTools/Docs/Screenshots/2026-12-15-studio-physics/README.md)的骨骼校验和、建世界与推进次数。


# AI Model Routing

This repository uses the following routing rules for any future AI/LLM task selection.

## Selection flow

1. Identify the task type and risk.
2. Check special-domain rules first.
3. Use the level table for normal coding work.
4. If multiple models fit, choose the cheapest one that is still safe.

## Level routing table

| Level | Task characteristics | Model |
|---|---|---|
| Level 0 | Single-file, low-risk, no architecture impact | DeepSeek V4 Pro |
| Level 1 | Bug fix, formatting, comments, small functions, clear scope | DeepSeek V4 Pro |
| Level 2 | New feature, multi-file change, medium complexity | GLM-5.3 |
| Level 3 | Complex engineering, multi-module, architecture impact, high risk | Claude Opus → Claude Fable 5 → GLM-5.3 → DeepSeek V4 Pro |
| Level 4 | Critical architecture, hard to reverse, new technical direction | Claude Fable 5 → GPT-5.6 Sol → Claude Opus → GLM-5.3 → DeepSeek V4 Pro |

## Special routing

| Domain / task | Design / analysis | Implementation | Review |
|---|---|---|---|
| Rendering / Shader / HLSL / BRDF / Lighting / GPU / GBuffer / Deferred | GPT-5.6 Sol | DeepSeek V4 Pro | Claude Opus |
| Unreal Engine architecture | Claude Fable 5 | GLM-5.3 | Claude Opus |
| Unreal Engine bug fixing | Claude Opus | DeepSeek V4 Pro | Claude Opus |
| Unity new systems | GLM-5.3 | GLM-5.3 | Claude Opus |
| Unity bug fixing | DeepSeek V4 Pro | DeepSeek V4 Pro | Claude Opus |
| Optimization / performance analysis | GPT-5.6 Sol | DeepSeek V4 Pro | Claude Opus |
| Large document / paper analysis | Kimi K3 | Kimi K3 | Claude Opus |

## Default priority order

### Normal coding
1. DeepSeek V4 Pro
2. GLM-5.3
3. Claude Opus
4. Claude Fable 5

### Architecture
1. Claude Fable 5
2. GPT-5.6 Sol
3. Claude Opus

### Debugging
1. DeepSeek V4 Pro
2. Claude Opus
3. GPT-5.6 Sol

## Cost control rules

- Do not use Claude Fable 5, GPT-5.6 Sol, or Claude Opus for simple fixes, formatting, comments, or small functions.
- Prefer DeepSeek V4 Pro unless the task clearly needs higher reasoning depth, architecture judgment, or risk review.

## 修改记录与截图归档

- 每批功能、修复、资源或配置修改完成时，同步更新 `Plugins/Ue5MMDTools/Docs/CHANGELOG.md`，记录日期、具体变化、验证结果和必要限制。
- 渲染修改归档少量代表性的实际引擎截图到 `Plugins/Ue5MMDTools/Docs/Screenshots/<日期>-<批次>/`，通过 Markdown 相对链接展示，记录捕获日期与来源。
- 引用以前的验证或截图时注明真实日期，不能写成刚重新测试；生成式目标效果图与引擎实拍分别标注。
- 只提交必要的截图和来源摘要，不提交整个 Saved、构建产物或测试角色资产。
