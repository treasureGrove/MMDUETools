# 工作台材质球与分类实拍

2026-12-14 在 Windows 的 UE 5.8.4 / CL58902052 编辑器离屏捕获并归档。关卡为 `/Game/MMDLighting/LE_Studio3Point`，测试角色为工程已有模型的测试副本 StudioDancer-G.pmx，复用已导入的经典 MMD 材质。以下均为实际 Slate 截图。参阅[工作台材质操作](../../MMD_STUDIO_WORKBENCH.md#材质)。

## 浏览材质

| 未选角色 | 选中角色，尚未指定试用部位 |
| --- | --- |
| ![全部八个材质球](empty.png) | ![七个材质球与一个脸部近景](materials.png) |

内置父材质用统一的蓝色底图展示明暗和高光。MMD 透明与遮罩使用相同的低透明度示例带，可见前者透出后面的球面，后者切去该区域。示例带只用于材质球。球体和角色预览都在当前关卡内临时拍摄，使用固定曝光，实际镜头与灯光可能改变最终效果。

## 分类与试用

![卡通分类仅显示柔和卡通和通用动画](toon.png)

常用库包含通用 2 项、卡通 2 项、脸部 1 项、眼睛 1 项、透明与遮罩 2 项。测试选中 0 号脸部槽后，列表仍保留七个球体和一张脸部近景，八个条目都生成了该槽的角色对照。切到**卡通**仅显示柔和卡通与通用动画，再点**全部**恢复八项。

![当前脸部材质与基础不透明材质的悬停组件](compare.png)

左侧是当前脸部材质，右侧是候选基础不透明材质。测试把实际悬停组件放进临时 Slate 窗口截图，未模拟鼠标移动。此窗口仅用于自动化截图。对照使用相同的骨骼姿势和机位，仅代表这个模型和当前灯光，未覆盖完整表情变形和专用风格绑定。

## 截图和日志来源

截图源目录为 `Saved/MMDStudio/Automation/<运行号>/`，日志位于本机 `Saved/StudioBuild/`。

- 运行 46840（`singleA.log`）验证单面板改动和材质恢复，15 项通过。`page0.png` 归档为[场景页](scene.png)，可见折叠的 PMX 导入设置。测试使用独立的 420 × 680 Slate 面板容器，未截取整个关卡编辑器。
- 运行 34056（`sphereEempty.log`）以 `-MMDStudioSphereTest` 单独执行 `Ue5MMDTools.Studio.Panel`，通过未选角色时的八球检查。`page1.png` 归档为 `empty.png`。
- 运行 58704（`sphereF.log`）启用 `-MMDStudioCapture -MMDStudioPortraitTest` 和本机 AI 编辑，`Ue5MMDTools.Studio` 与 `Ue5MMDTools.Creation.CameraTiming` 共 14 项通过。`page1.png` 归档为 `materials.png`，`compare.png` 和 `toon.png` 保留原名。
- 此前运行 53908（`sphereE.log`）在启动阶段异常退出，尚未进入自动化测试。日志不足以判断原因，同一版本重跑完成上述验证。
