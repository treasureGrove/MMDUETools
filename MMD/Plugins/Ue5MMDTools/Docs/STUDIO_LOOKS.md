# 一键试拍、材质与画面设置

从 **窗口 → MMD Studio 制作工作台** 开始。快捷命令是 `MMD.Studio`。编辑的是当前关卡，预览就在 UE 透视视口里。[完整工作台说明](MMD_STUDIO_WORKBENCH.md)还包括物理、烘焙、声音与输出。

## 从模型到第一张图

1. 在**场景**同时拖入一个 PMX 和一个动作 VMD，或点击同一区域多选这两个文件。也能分开导入，或直接在关卡里单选已有角色。贴图留在 PMX 能找到的相对目录里。
2. 等角色放好，点**一键试拍**。工作台创建或复用一台全身电影机、主灯、补光、轮廓光和无缝背景纸。没有材质覆盖或舞台预设时应用赛璐璐。首次创建画面设置时选用 Lumen 和清昼。
3. 在 Sequencer 拖时间线看动作，按需切换**半身**、**柔光**或**夕阳**。切离棚拍会隐藏背景纸。使用现成舞台灯光时，可跳过试拍，只选镜头、材质与调色。
4. 到**材质**切角色风格或试单个部位。回**场景**点色卡、拖强度。展开**舞台与截图**保存当前视口 PNG，文件在 `Saved/MMDStudio/Frames/`。成片在**输出**页加入 MRQ。

**试拍可一步撤销。** Ctrl+Z 撤销本次关卡和切镜编辑，保留导入的网格、动作及原先的动画片段。试拍不会保存用户关卡或启动渲染。想继续制作，请保存关卡和序列。若只是对齐视口，使用**舞台与截图 → 对齐相机**。

- 选择一个角色操作。锁住的层级、同层级不完整或重复的工作台灯组、重复后处理体积会收到提示。工作台不会清空关卡其他灯或后处理，叠加过亮时先检查已有照明。
- 当前主序列可编辑且无切镜时，试拍自动绑定电影机。已有切镜会保留。工作台相机本身若正被已有切镜使用，切景别仍会调整该相机的位置和焦距。
- 自动取景根据当前姿势的几何范围计算。长发、伸手和特殊姿势会影响构图，运动全程仍需检查。普通视口与电影机画幅不同时会多显示上下或左右空间，以 Sequencer 切镜和实际输出画幅为准。
- 重开面板时会寻找当前层级唯一的工作台相机、完整的三点灯和标记对应的背景。再次试拍会更新它们的构图和灯光参数，保留已有的风格和工作台画面设置。直接调过灯光后想保持参数，请只点镜头或材质按钮。

## 整角风格与单槽

| 角色风格 | 通用 | 肌肤 | 发丝 | 布料 | 金属 | 眼睛 |
| --- | --- | --- | --- | --- | --- | --- |
| 赛璐璐 | 二阶赛璐璐 | 蜜桃肌 | 绢光发丝 | 哑光棉布 | 冷调银 | 玻璃瞳 |
| 柔彩 | 水彩漫反射 | 冷瓷肌 | 绢光发丝 | 丝缎 | 珍珠柔光 | 玻璃瞳 |
| 夜曲 | 靛蓝三阶 | 冷瓷肌 | 墨色发束 | 天鹅绒 | 香槟金 | 玻璃瞳 |

**亮漆、晶石**可单独用于鞋、扣件和首饰，合计 16 种新材质。每种都提供不透明、遮罩、半透明三个版本。常用库按配方显示一张卡，并保留原八项。未选择角色时展示球体。选择角色后，检测到可用脸部槽时，蜜桃肌、冷瓷肌和旧脸部卡改用角色近景。

- **换整套**时沿用槽的混合方式、兼容的底色与贴图、透明度和遮罩阈值。空槽、瞬态材质、无法识别的底图或特殊混合方式会跳过。部位来自角色手动设置与槽名推断。部分模型会把同一部位拆成多个编号槽，识别不合适时可单选校正。
- **角色描边**只在风格接管了原有 PMX 描边槽时出现。默认柔线，另有墨线、原始和关闭。宽度按透视距离和 1080 参考高度计算，保留原顶点边线倍率。材质不提供屏幕线宽参数时沿用原始边线。极细边缘、镂空面和低分辨率画面可能仍有断点。
- **局部调整**可在关卡点击角色部位，或在下拉框选槽。悬停看同姿势、同曝光的前后对照，双击或拖放应用。材质球用固定灯光，近景按视口曝光留出高光余量，和最终画面可能有差异。换姿势或换灯后点**刷新预览**。
- **原材质**从组件内的 `UMMDStudioStyleState` 恢复工作台换风格前的材质和描边，保留之后单独替换的槽。整套试色使用内嵌实例，随关卡保存。**另存编辑**才把内嵌实例提升为独立资产。单槽应用、调参生成的独立资产不会因撤销绑定被删除。
- **恢复角色原材质**用于旧舞台临时预设的快照。它和工作台的**原材质**分别管理各自的状态。

## 光照与后处理

| 档位 | 动态间接光 | 反射 | 用法 |
| --- | --- | --- | --- |
| 跟随关卡 | 沿用关卡 | 沿用关卡 | 关闭工作台光照覆盖 |
| 快速预览 | 关闭 | SSR | 排动作、检查物理 |
| Lumen | Lumen | Lumen | 场景光照、细节、最终聚集和反射质量均为 1 |
| 精细 | Lumen | Lumen | 上述四项为 2。检查成片，开销较高 |

调色可选**清昼**（清亮冷影）、**樱雾**（粉紫、柔和辉光）、**夕照**（暖色高光、蓝紫暗部）、**霓虹**（青蓝与洋红）和**银幕**（黑白高反差）。每种配方会调饱和度、对比度、伽马、分区增益、辉光与暗角，并将运动模糊和色差压至零。不会改相机对焦、景深或自动曝光方法。**原色**停用工作台调色，**跟随关卡**独立停用光照覆盖。

工作台按需在当前层级创建两个带标签的全局 `APostProcessVolume`，优先级为 100、101。强度只控制调色体积的混合权重。更高优先级体积、相机设置及引擎画质选项仍会影响最终结果。参见 [Epic 后处理说明](https://dev.epicgames.com/documentation/en-us/unreal-engine/post-process-effects-in-unreal-engine)。

本仓库宿主项目保留原有 Lumen GI 与反射，启用网格距离场、软件细节追踪、可用时的硬件追踪及 Substrate。重启编辑器后生效。首次启动可能需要编译 shader 和构建距离场，注意显存、磁盘与等待时间。已有 CSM 和 SMAA 选择保留。硬件追踪受 GPU、驱动、平台和画质限制，软件距离场对动态骨骼网格的覆盖有限。参考 [Epic Lumen 技术说明](https://dev.epicgames.com/documentation/en-us/unreal-engine/lumen-technical-details-in-unreal-engine)。将插件单独放入其他工程时，宿主需自行启用相应设置。

## 材质实现与维护

- 新配方只依赖底图或底色参数。白图、白色乘色与材质默认参数提供兜底。`TMMDStudioSurface.usf` 处理饱和度、斜视反光和几何边缘。通过 UE 原生 Substrate Toon 与独立的 `UToonProfile` 控制逐灯明暗、阴影、双段高光与间接光。不同布料、金属和头发分别调整粗糙度、各向异性和响应曲线。没有专用 UV、脸部阈值图或额外高光贴图要求。
- 造型思路参考 [Arc System Works 的 GDC 2015 卡通渲染分享](https://media.gdcvault.com/gdc2015/presentations/Motomura_Junya_GuiltyGearXrd.pdf)和 [MooaToon 的插画式发丝高光示例](https://mooatoon.com/en/docs/Tutorial/AddStylizedHairHighlights)。这里的曲线、材质图和颜色参数由插件生成，未引入上述项目的材质或引擎修改。模型法线和切线质量仍会影响高光形状。
- 单独导入 PMX 仍默认使用经典兼容材质。Unlit 材质不会因为开启 Lumen 就自动获得原生逐灯响应。新工作台材质没有终末地或暖暖的专用 Profile 标记与 payload。透明表面也不能按不透明 GI 的能力验收。详见[渲染架构](RENDERING_ARCHITECTURE.md)。
- [配方](../Source/Ue5MMDToolsEditor/Private/Studio/MMDStudioToonLibrary.cpp)、[生成器](../Source/Ue5MMDToolsEditor/Private/Editor/MMDStudioToonCommandlet.cpp)、[表面节点](../Shaders/TMMDShader/TMMDStudioSurface.usf)、[画面参数](../Source/Ue5MMDToolsEditor/Private/Studio/MMDStudioLooks.cpp)。
- 生成器管理 `Content/Resources/StudioToon` 下 3 个 Toon 父材质、16 个 Profile、48 个实例、1 个背景纸网格及 1 个纸材质。资源随插件提供，日常使用无需运行生成器。维护时运行下列只读检查。只有明确加 `-Generate` 才重建生成器拥有的资产，保留同名非生成资产并报错。

```powershell
& "$Engine/Engine/Binaries/Win64/UnrealEditor-Cmd.exe" $Project -run=MMDStudioToon -AllowCommandletRendering -RenderOffscreen -d3d12 -sm6 -unattended
```

## 可选脚本入口

[本机 CLI / MCP](MMD_STUDIO_WORKBENCH.md#让-ai-操作当前编辑器)与面板共用操作。手动操作不需要打开桥接。脚本中的 `scene.studio` 返回相机 `actor`、灯组 `lights`、`backdrop`、`quality`、`grade` 和是否应用新材质的 `styled`。脚本需要对齐视口时，向 `viewport.look` 传入相机路径。

| 操作 | 参数 |
| --- | --- |
| `light.rig` | `preset` 为 `studio / portrait / sunset`，`reuse_level: true` 复用唯一工作台灯组 |
| `camera.frame` | `shot` 为 `full / portrait`，`reuse_level: true` 复用唯一工作台相机 |
| `material.style` | `preset` 为 `cel / pastel / nocturne / original` |
| `material.outline` | `preset` 为 `source / soft / ink / off` |
| `material.promote` | `slot` 为当前内嵌实例所在的槽号 |
| `look.apply` | `quality` 为 `level / draft / lumen / cinematic`，`preset` 为 `none / daylight / sakura / sunset / neon / ink`，强度 `strength` 在 0 到 1。可独立调整 |
| `look.status`、`look.reset` | 查询设置、停用工作台两种覆盖 |

[引擎实拍、导入计时、验证方法及限制](Screenshots/2026-12-19-studio-looks/README.md)
