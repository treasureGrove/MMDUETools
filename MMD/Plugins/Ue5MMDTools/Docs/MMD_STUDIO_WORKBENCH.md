# MMD Studio 制作工作台

在 UE 主编辑器选择 **窗口 → MMD Studio 制作工作台**，也可以在控制台执行 `MMD.Studio`。把面板停靠在关卡视口旁。第一次只需在**场景**页拖入一个 PMX，等角色出现后拖入动作 VMD，再点**全身**。动作会进入 Sequencer，镜头会绑定到没有切镜的当前序列。

已有角色可直接在关卡里单选。原角色工坊继续使用 `MMD.OpenPanel`，批量导入见[离线 CLI](CLI.md)。

## 场景

![已选角色后的场景页](Screenshots/2026-12-14-studio/scene.png)

- 顶部区域可以点选文件，也可以从资源管理器拖入 PMX、VMD。每次处理一个文件。请保持 PMX 和它引用的贴图的相对位置。
- 新模型写到 `/Game/MMDModels/`。同一路径再次拖入会复用已有网格并放置演员。同名目录冲突时会停止导入，避免覆盖已有资产。
- 也能从内容浏览器拖入角色蓝图、网格、舞台预设、AnimSequence、声音或 Level Sequence。没有打开序列时，拖入动作会自动新建。纯表情 VMD 会生成动作副本，多段动作时请先选中目标片段。镜头 VMD 在可用时加入主序列，否则保留独立镜头序列。
- **全身 / 半身**调整同一台电影摄像机，**柔光 / 夕阳**调整同一组三盏 UE 方向光。复用范围是本次打开的工作台和当前层级。已有切镜和场景原灯保留。原有灯光仍会叠加，已有影棚时可直接用现有灯。要单独改强度、色温和方向，在世界大纲的 MMD 文件夹选择灯，使用 UE 细节面板。
- **舞台与截图**包含舞台预设、对齐已选相机和保存透视视口 PNG。视口对齐只改变观察位置，最终取景以 Sequencer 的切镜为准。

## 材质

新导入的 PMX 默认用 **MMD 经典**，透明部位自动使用 **MMD 透明**。会读取 PMX 的漫反射色、Toon 渐变和球面贴图，缺少 Toon 时使用程序渐变。拖入已导入的同路径角色会复用原资产。若想改用旧版分部位材质，可在原角色工坊的高级选项中取消 **导入时使用 MMD 经典材质**，下次导入生效。

选中角色，打开**材质**页。**常用**和**项目**库都能在这个角色上预览材质。未指定部位时，工作台自动取景，例如用虹膜展示眼睛高光，用刘海展示发丝透明度。

![常用库按角色部位展示材质效果](Screenshots/2026-12-14-material-previews/materials.png)

1. **选部位**。点击视口内 MMD 角色的部位，重叠时可连续点击切换。也可以从下拉框选材质槽，其他骨骼网格请用下拉框。选定后，所有候选材质都用[同一机位展示这个部位](Screenshots/2026-12-14-material-previews/README.md)。在下拉框选择**自动取景**可恢复按材质取景。
2. **悬停对比**。把鼠标停在缩略图上，左图是当前材质，右图是候选材质。预览使用临时网格副本，不改角色，也不保存材质实例。调整灯光或姿势后，点**刷新预览**重新拍摄。
3. **应用材质**。按部位选择不透明或透明版本，双击缩略图，或把材质拖到面板顶部的部位框。默认勾选**保留贴图**，应用时会把兼容的底图、同名贴图、底色和透明度参数迁移到独立实例。直接使用共享材质或实例时取消勾选。底图名称无法识别时展开**自定义底图映射**。
4. **同类槽**可同时更换同一角色上用途相同的材质，通用槽逐个更换。**重置**恢复网格默认材质。Ctrl+Z 可撤销槽绑定，已创建的资产会保留。

![悬停放大对比同一部位的当前材质和候选材质](Screenshots/2026-12-14-material-previews/compare.png)

可见缩略图会逐张生成。首次使用某些材质时会显示“编译中”。未选角色、材质不支持骨骼网格、贴图映射失败或编译超时时，会显示 UE 资产缩略图。悬停可查看原因，编译完成后可点**刷新预览**重试。

常用库有八个内置父材质。项目库可以搜索、加入内容浏览器中选定的目录，或加载材质包。**新建父材质或材质包**支持从选中的表面父材质复制模板，或将所选材质、目录整理为材质包。新实例、父材质和包分别保存在 `/Game/MMDStudio/` 下的 `Materials`、`Parents` 和 `Packs`。复制模板仍共享材质函数和贴图。编辑共享资产会影响其他使用者。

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

[2026-12-14 测试条件、实拍与限制](Screenshots/2026-12-14-studio/README.md) · [修改记录](CHANGELOG.md)
