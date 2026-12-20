# MMD Studio 制作工作台

在 UE 主菜单选择 **窗口 → MMD Studio 制作工作台**，或点击关卡编辑器工具栏上的同名按钮。控制台命令 `MMD.Studio` 和旧命令 `MMD.OpenPanel` 也会打开同一个可停靠面板。工作台直接使用 UE 当前关卡视口，不另开 Scene 视口。

把面板停靠在关卡视口旁。在**场景**页同时拖入一个 PMX 和一个动作 VMD，等角色出现后点**一键试拍**。动作会进入 Sequencer。工作台会为当前角色取全身镜头、布置三点灯与背景纸，首次使用默认赛璐璐、Lumen 和清昼。已有材质覆盖、工作台画面设置和切镜保留。Ctrl+Z 可整体撤销试拍。详见[画面指南](STUDIO_LOOKS.md)。批量导入见[离线 CLI](CLI.md)。

## 场景

![场景页的试拍、镜头、灯光和调色](Screenshots/2026-12-19-studio-looks/scene.png)

- 顶部区域支持点选或从资源管理器拖入。可单独给 PMX、VMD，也可一次选一个 PMX 和一个 VMD，顺序不限。请保持 PMX 与贴图的相对位置。导入期间切换关卡或序列时，检查面板提示，避免把动作加到错误的场景。
- 展开默认折叠的 **PMX 导入设置**，可以看到已勾选的 **导入时使用 MMD 经典材质**。取消勾选后使用旧版分部位材质。这个设置只影响本次编辑器会话中新导入的 PMX，不会修改已有资产。
- 新模型写到 `/Game/MMDModels/`。同一路径再次拖入会复用已有网格并放置演员。同名目录冲突时会停止导入，避免覆盖已有资产。
- 也能从内容浏览器拖入角色蓝图、网格、舞台预设、AnimSequence、声音或 Level Sequence。没有打开序列时，拖入动作会自动新建。纯表情 VMD 会生成动作副本，多段动作时请先选中目标片段。镜头 VMD 在可用时加入主序列，否则保留独立镜头序列。
- **全身 / 半身**调整同一台电影摄像机，**棚拍 / 柔光 / 夕阳**调整同一组三盏 UE 方向光。切换到柔光或夕阳时收起背景。重新打开工作台可复用当前层级中唯一且完整的工作台灯组和相机。原有灯光仍会叠加，已有影棚时可直接用现有灯。单灯强度、色温和方向在大纲的 MMD 文件夹选中后用 UE 细节面板调整。
- **全局光照与反射**可在排动作时选快速预览，验收时选 Lumen 或精细。**画面调色**可点色卡、拖强度或点原色。还原光照时另选跟随关卡。
- **舞台与截图**包含舞台预设、对齐已选相机和保存透视视口 PNG。视口对齐只改变观察位置，最终取景以 Sequencer 的切镜为准。

## 材质

新导入的 PMX 默认用 **MMD 经典**，透明部位自动使用 **MMD 透明**。材质会读取 PMX 的漫反射色、Toon 渐变和球面贴图，缺少 Toon 时使用程序渐变。要使用旧版分部位材质，可在[场景页](#场景)调整导入设置，或给[离线 CLI](CLI.md) 加上 `-LegacyMaterials`。

选中角色后，在**材质**页点**赛璐璐、柔彩、夜曲**可按部位换整套材质，点**原材质**恢复。角色自带 PMX 描边时，可独立切换**原始、柔线、墨线、关闭**。整角实例随关卡保存，点**另存编辑**可单独保存当前槽的材质。临时舞台预设需先恢复。

![角色风格、分类和 24 张预览](Screenshots/2026-12-19-studio-looks/materials.png)

常用库保留旧八项，增加 16 种 Studio Toon。未选角色时显示 24 个材质球，检测到脸部槽时三种脸部材质改拍近景。按**卡通、脸部与肌肤、发丝、布料、金属与饰品、眼睛、通用、透明与遮罩**筛选，再在分类内搜索。点**全部**取消分类限制。内置新材质依原槽自动选用不透明、遮罩或半透明版本。

1. **选部位**。在 UE 关卡视口点击已选 MMD 角色的部位，重叠时可连续点击切换。也可以从下拉框选材质槽，其他骨骼网格请用下拉框。多槽角色可选**仅浏览材质球**取消试用部位。
2. **悬停试用（可选）**。选定部位后，列表仍保留材质球。将鼠标停在缩略图上，可用同一机位比较当前材质（左）和候选材质（右）。试用只使用临时网格副本，不改角色，也不保存实例。调整灯光或姿势后，点**刷新预览**重新拍摄。
3. **应用材质**。按部位选择不透明或透明版本，双击缩略图，或把材质拖到面板顶部的部位框。默认勾选**保留贴图**，应用时会把兼容的底图、同名贴图、底色和透明度参数迁移到独立实例。直接使用共享材质或实例时取消勾选。底图名称无法识别时展开**自定义底图映射**。
4. **同类槽**可同时更换同一角色上用途相同的材质，通用槽逐个更换。**重置**恢复网格默认材质。Ctrl+Z 可撤销槽绑定，已创建的资产会保留。

角色有风格预设快照时，**材质**页会显示**恢复角色原材质**。先点它恢复整位角色套用预设前的材质、阴影和描边，再调整单个槽。

如果角色已经换了网格，同一按钮会改为**清理旧网格预设**。点击只清理旧预设，不会把旧网格的材质套到新网格上。在关卡里单选角色后，也可用[本机 CLI](#让-ai-操作当前编辑器) 调用 `material.restore`。返回的 `cleared_stale_preset` 为 `true` 时，表示清理了旧网格预设。

![悬停对比脸部当前材质和基础不透明材质](Screenshots/2026-12-14-material-spheres/compare.png)

可见缩略图逐张生成，首次使用部分材质时会显示“编译中”。若材质不支持骨骼网格或贴图映射失败，可继续浏览材质球，悬停查看原因。球体无法生成时会回退到 UE 资产缩略图。编译超时可稍后点**刷新预览**重试。

项目库可以加入内容浏览器中选定的目录，或加载材质包。**新建父材质或材质包**支持从选中的表面父材质复制模板，或将所选材质、目录整理为材质包。新实例、父材质和包分别保存在 `/Game/MMDStudio/` 下的 `Materials`、`Parents` 和 `Packs`。复制模板仍共享材质函数和贴图。编辑共享资产会影响其他使用者。

预览使用固定曝光，最终效果以实际镜头和灯光为准。可参考[同机位灯光对照与离线实拍](Screenshots/2026-12-14-mmd-standard/README.md)。通用换父材质只处理槽与兼容参数，终末地和暖暖的完整 Profile、Face 绑定请沿用[专用风格流程](RENDERING_ARCHITECTURE.md)。

## 物理

![自动匹配序列动作并显示上次烘焙](Screenshots/2026-12-14-studio/physics.png)

选中带 PMX 刚体的单网格角色。工作台会查找当前序列中该角色的动作。无法唯一匹配时可手选同骨架动作。

- 默认显示**仅播放时**。可以切到**始终模拟**或**关闭物理**。暂停 Sequencer 后点**试播动作**，可暂停、继续、停止。试播使用临时副本，停止或切走工作页会恢复原演员。
- 需要调整时再展开**模拟与烘焙设置**、**刚体**或**关节**。可显示并在视口点选刚体和关节，再编辑碰撞、形状、阻尼、弹簧和限制。修改保存在当前组件的物理配置里，保留源 PMX。地面为世界 Z = 0。
- 点**烘焙物理**，会在源动作旁生成新动画，默认 30 fps，也可选 60 fps。**回放结果**支持暂停和按帧拖动。角色、位置、动作或演算参数改变时需要重新烘焙。倒拖使用最近一次有效的烘焙结果，实时 Bullet 没有任意帧回滚。**追加到序列**把结果接到已有片段后，原片段仍保留。

## 输出

![输出页提示先保存关卡与序列](Screenshots/2026-12-14-studio/output.png)

先布镜头再建序列时，点击**使用工作台相机**。也可以在关卡选中另一台相机再绑定。已有切镜需要在 Sequencer 调整。按提示保存关卡、序列及相关改动，按需选用已保存的 Movie Pipeline Primary Config，再点**加入电影渲染队列**。在 UE 的 Movie Render Queue 中确认任务、输出路径和分辨率，手动开始渲染。

## 让 AI 操作当前编辑器

工作台底部的**允许本机 AI 编辑**默认关闭。开启后，能写入本工程 `Saved` 目录的本机程序即可执行工作台操作，包括新增资产、改变场景和读取视口。关闭开关或退出编辑器即可停止。关闭面板不会自动关闭会话。桥接使用会话独立目录 `Saved/MMDStudio/Live/`，在编辑器游戏线程处理请求，不监听网络端口。请仅在可信环境中启用。

在含 `MMD.uproject` 的目录运行以下 PowerShell 示例。先在关卡单选一个角色，使用 Python 3.8 或更高版本，无需安装第三方包。

```powershell
$studio = 'Plugins/Ue5MMDTools/Scripts/mmd_studio.py'
python $studio help
python $studio scene.inspect
python $studio scene.studio
python $studio look.status
'{"quality":"lumen","preset":"sakura","strength":0.65}' | python $studio look.apply -
'{"preset":"pastel"}' | python $studio material.style -
'{"selected":true}' | python $studio scene.inspect -
'{"preset":"portrait"}' | python $studio light.rig -
'{"shot":"portrait"}' | python $studio camera.frame -
python $studio viewport.look
python $studio viewport.capture
```

CLI 的 `light.rig` 和 `camera.frame` 默认新增对象。切换灯光预设时，将上次 `lights` 的三个 `actor` 路径按原顺序传给 `reuse`。换景别时，将原角色路径传给 `actor`，工作台相机路径传给 `camera`，按需设置 `keep_selection` 保持选择。这样可以避免叠加灯组和相机。调用 `light.set`、`camera.set`、`sequence.camera` 时传入目标的完整 `actor` 路径。

用 `asset.search` 查询 UE 资产路径，`material.list` 和 `material.parameters` 查询槽位和可调参数。场景位置用厘米，旋转按 Pitch、Yaw、Roll 输入角度。物理三元组使用 PMX 原始值，角度用弧度。多个会话并存时指定 `--pid`。烘焙可加 `--timeout 300`。超时后先检查编辑器，已经开始的操作可能仍会完成。

支持 stdio 的 MCP 客户端可以配置以下服务，替换工程路径即可。工具名如 `mmd_scene_inspect`、`mmd_material_tune`、`mmd_viewport_capture`。PNG 写入 `Saved/MMDStudio/Frames/`，同目录内不超过 8 MiB 的截图会随 MCP 响应返回。客户端如何传输图片取决于它自己的设置。

```json
{
  "mcpServers": {
    "mmd-studio": {
      "command": "python",
      "args": [
        "D:/projectGithub/MMDUETools/MMD/Plugins/Ue5MMDTools/Scripts/mmd_studio.py",
        "--project", "D:/projectGithub/MMDUETools/MMD/MMD.uproject", "mcp"
      ]
    }
  }
}
```

[本轮试拍与导入性能](Screenshots/2026-12-19-studio-looks/README.md) · [2026-12-14 历史测试](Screenshots/2026-12-14-studio/README.md) · [修改记录](CHANGELOG.md)
