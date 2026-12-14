# MMD Studio 工作台实拍

以下图片均于 2026-12-14 在 Windows 的 UE 5.8.3 / CL58210709 编辑器离屏捕获并归档。测试使用 MMDEditor Development 和 /Game/MMDLighting/LE_Studio3Point。参阅[工作台操作说明](../../MMD_STUDIO_WORKBENCH.md)。

## 四页工作台

面板来自运行 37292 的 Slate TakeScreenshot，按顺序为 page0 至 page3。该测试显式启用本机编辑，正常启动时默认关闭。

| 场景 | 材质 |
| --- | --- |
| ![场景](scene.png) | ![材质](materials.png) |
| **物理** | **输出** |
| ![物理](physics.png) | ![输出](output.png) |

使用项目自带的 YYB_AssistantGenWorks_Miku_FF_NoSword.pmx 测试副本，文件名为 StudioDancer-F.pmx。通过 Slate 拖放事件导入模型和 mei_breath.vmd，序列自动绑定 2.5 秒动作。连续更换景别和灯光，只新增一机三灯并保留角色选择。物理页测试试播、停止、烘焙、回放、停止和试播中切页。输出页检查新建序列后可直接复用工作台相机。

## 同机位灯光对照

重新启动编辑器后复用磁盘模型，无动作，采用默认导入材质。CLI 在测试关卡临时将原有三盏方向光强度调到零，避免叠加。使用工作台半身电影机，先创建柔光，再用 reuse 将同一组三灯切换为夕阳。两次均通过 viewport.capture 捕获游戏视图，未保存测试关卡。工作台正常使用时保留原场景灯光。

**柔光**

![柔光视口实拍](portrait.png)

**夕阳**

![夕阳视口实拍](sunset.png)

两张图分别来自运行 53040 的 780871A54D17A816B6C3CA9F26A3563C.png 和 469A98794E617BD12B1966886D5D1727.png。柔光下虹膜可辨，头顶和衣服高光仍偏亮。夕阳的面部侧影更明显，这个默认材质下暖色变化有限。未做专用风格画质或完整 MRQ 成片验收。

## 验证范围

- Win64 Development 编辑器构建成功。Ue5MMDTools.Studio 和 Ue5MMDTools.Creation.CameraTiming 共 13 项通过。首次导入和重启复用分开验证，均读到 35 个模型材质槽，其中 18 个槽绑定模型底图。该 PMX 包含 178 个刚体、157 个关节。UE 对 SDEF 采用 BDEF2 近似，弯折部位可能出现差异。
- 在插件 Scripts 下执行 python -B -m unittest -v test_mmd_studio，4 项通过。另在真实编辑器验证 CLI 调灯、动作和序列、材质实例与包、物理参数及烘焙、MCP 工具发现和 PNG 返回。36 个工具均可被列出，未对每个工具做全参数组合测试。
- 测试会话通过独立参数触发 PMX 导入、模拟点击与撤销检查。普通自动化运行不主动向用户关卡放置样例。未提交测试模型、导入资产、工程 Saved 或构建产物。
