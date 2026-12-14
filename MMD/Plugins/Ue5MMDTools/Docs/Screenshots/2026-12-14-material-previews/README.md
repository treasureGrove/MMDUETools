# 工作台材质库的角色预览

2026-12-14 捕获并归档。Windows，UE 5.8.4 / CL58902052，MMDEditor Development，关卡 /Game/MMDLighting/LE_Studio3Point。运行 28504 使用项目已有的 YYB_AssistantGenWorks_Miku_FF_NoSword.pmx 测试副本 StudioDancer-G.pmx，复用已导入的网格和经典 MMD 材质。以下文件均来自引擎离屏运行时的 Slate 截图。

## 自动取景与指定部位

| 自动取景 | 选择 0 号脸部槽 |
| --- | --- |
| ![面部、眼睛和刘海](materials.png) | ![所有候选使用同一脸部机位](selected.png) |

左图来自 page1.png。右图来自 selected.png。测试以 -MMDStudioCapture -MMDStudioPortraitTest 启动，等待常用库八张角色图就绪，打开下拉菜单点击第一个材质槽，验证旧图清空并等待八张新图生成。测试时显式启用了本机 AI 编辑。缩略图使用临时骨骼姿势副本，在同一部位复用机位、姿势和当前材质原图。

## 眼睛的悬停对照

![当前虹膜和候选眼睛材质](compare.png)

测试把眼睛条目的实际悬停组件放在临时 Slate 窗口中截图，未模拟鼠标移动。右图可见虹膜下方变亮。脸部槽上的柔和卡通和通用动画仍较相近。透明材质用于不透明的脸部时可出现穿透，请按目标部位的混合方式选择。

## 验证范围

UE 自动化 Ue5MMDTools.Studio 与 Ue5MMDTools.Creation.CameraTiming 共 14 项通过。临时实例测试覆盖贴图、底色、透明度、同类槽、错误映射及源材质保护。测试副本 87 个文件的 SHA-256 与测试前一致。仅对这个模型和这组灯光做了目检。预览为固定曝光的局部静帧，不复现表情变形、完整专用风格绑定或最终镜头的所有渲染层。
