# 插件文档入口

从 **窗口 → MMD Studio 制作工作台** 或关卡编辑器工具栏打开[工作台](MMD_STUDIO_WORKBENCH.md)。控制台命令 `MMD.Studio` 和 `MMD.OpenPanel` 也会打开同一个可停靠面板。工作台和[本机 CLI / MCP](MMD_STUDIO_WORKBENCH.md#让-ai-操作当前编辑器) 共用 UE 当前关卡和视口，不另开 Scene 视口。

在[场景页](MMD_STUDIO_WORKBENCH.md#场景)把一个 PMX 和一个 VMD 一起拖入，选中角色点**一键试拍**。也可分开导入。单独导入仍默认使用 [MMD 经典材质](Screenshots/2026-12-14-mmd-standard/README.md)，通过 LightDataRT 和 MMDShadowMapRT 读取灯光与阴影。

[试拍与画面设置](STUDIO_LOOKS.md) 介绍全身构图、棚拍灯、三套角色风格、24 张材质卡、PMX 描边、Lumen 和五种调色。可查看[关卡实拍与导入耗时](Screenshots/2026-12-19-studio-looks/README.md)。

渲染先读[当前架构](RENDERING_ARCHITECTURE.md)。终末地 V2 已使用 Substrate packed 材质缓冲与原生逐灯后端；Reference／旧材质的 Unlit 兼容路径单独存在。不要把其中一条路径泛化为全插件现状。

## 当前维护说明

- [MMD 默认物理对照、插件回归与待验证项](MMD_PHYSICS_REFERENCE.md)
- [关卡视口与测速](MMD_STUDIO_WORKBENCH.md#关卡视口与测速)、[物理开销与 1080p 转视口实测](Screenshots/2026-12-15-studio-physics/README.md)（2026-12-15）
- [工作台材质库与预设恢复](MMD_STUDIO_WORKBENCH.md#材质)、[物理](MMD_STUDIO_WORKBENCH.md#物理)、[输出](MMD_STUDIO_WORKBENCH.md#输出)
- [经典角色近景和换材质性能实测](Screenshots/2026-12-15-studio-performance/README.md)（2026-12-15）
- [命令行导入 PMX／VMD 与 JSON 报告](CLI.md)
- [构建环境与打包（VS 18 / AutoSDK / UBA）](BUILD_ENVIRONMENT.md)
- [后台制作 MMD、MP4音轨与可重开序列](MMD_PRODUCTION_WORKFLOW.md)
- [Fab 场景素材候选与官方导入入口](FAB_ENVIRONMENT_OPTIONS.md)
- [2026-10-25 纯白默认与四套摄影棚预设](Screenshots/2026-10-25-studio-collection/README.md)
- [2026-10-25 已被否决的云空场景历史](Screenshots/2026-10-25-display-scenes/README.md)、[面板交互动效历史实拍](Screenshots/2026-10-25-ui-experience/README.md)
- [原生后端与源码入口](ENDFIELD_NATIVE_BACKEND.md)
- [终末地使用与维护](ENDFIELD_NATIVE_RENDERING_GUIDE.md)
- [接手状态与未完成目标](ENDFIELD_V2_FOR_GPT.md)
- [脸部几何数据](ENDFIELD_FACE_V5_GUIDE.md)、[皮肤材质](ENDFIELD_SKIN_MATERIAL_GUIDE.md)、[脸部投影控制](ENDFIELD_FACE_SHADOW_GUIDE.md)
- [固定版本插件分发](ENDFIELD_PLUGIN_DISTRIBUTION.md)
- [暖暖原生渲染与独立 Profile](INFINITY_NIKKI_NATIVE_RENDERING.md)、[最初失败实验与配置证据](Screenshots/2026-10-19-infinity-nikki/README.md)
- [修改记录](CHANGELOG.md)

## 范围受限的说明与历史材料

[旧角色工坊](TOOL_PANEL_GUIDE.md)记录了旧版面板和独立预览场景的用法。当前工作台直接使用 UE 关卡视口。

[舞台 Reference 预设](STAGE_RENDER_PRESETS.md)仅说明旧 Unlit 材质和舞台功能；[旧阴影 RT](MMD_SHADOW_MAP_GUIDE.md)仅服务依赖它的兼容材质。

`PHASE_TWO_*`、[旧路线图](MMDTOOLS_ROADMAP.md)、[原生接入前的交接入口](ENDFIELD_V2_HANDOFF.md)、[公开复刻参考审计](ENDFIELD_REPRODUCTION_REFERENCE_AUDIT.md)及 `Screenshots/<日期>/` 为相应批次的记录。日期截图、研究依据和失败记录保留，历史指令不延续为当前执行约束。

导入与动画文档按各自主题查阅：[VMD/PMX 接入](MMD_VMD_Integration_Guide.md)、[动画烘焙](VMD_PMX_Animation_Bake.md)、[UE 5.8 迁移记录](UE58_MIGRATION_STATUS.md)。
