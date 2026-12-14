# 经典 MMD 默认着色实拍

2026-12-14 在 Windows 的 UE 5.8.3 / CL58210709 编辑器中捕获并归档。使用项目自带 YYB_AssistantGenWorks_Miku_FF_NoSword.pmx 的测试副本 StudioDancer-G.pmx。以下均为引擎输出。

## 工作台

![常用材质库](materials.png)

运行 61640 通过 Slate 拖入 PMX 和 mei_breath.vmd，材质页来自 page1。35 个槽中，28 个使用 M_MMDStandard_Opaque，7 个使用 M_MMDStandard_Translucent，18 个引用模型导入的底图。重启后运行 58176 复用磁盘资产，三项计数一致。测试角色包含使用贴图透明度的发丝，但没有 0.5 的 PMX 漫反射透明度样本。

## 同机位布光

重启后使用 /Game/MMDLighting/LE_Studio3Point，未播放动作。原有三盏方向光临时设为零，用工作台半身机位和同一组三点灯，通过 CLI 的 viewport.capture 捕获游戏视图，未保存关卡。

| 柔光 | 夕阳 |
| --- | --- |
| ![柔光](portrait.png) | ![夕阳](sunset.png) |

对照[同日切换默认值之前的柔光实拍](../2026-12-14-studio/portrait.png)，外套保持深色，脸部明暗过渡更柔和。经典 MMD 材质通过 LightDataRT 和 MMDShadowMapRT 取光。该对照只展示这个模型在这组灯光下的表现。

## 离线出帧

![原始 VMD 首帧](offline.png)

使用 ue5mmd.ps1 render、Studio 影棚、Showcase 镜头、960 × 540，未指定角色预设。图为 GClassicVmd2 的 frame_000000.png。原始 VMD 输出 3 帧，已导入的动画 GClassic4 输出 1 帧。两次报告均记录 Original，保存了可编辑作品。加载已有动画时骨架脏标记有变化，制作阶段源包标记保持不变。核对测试目录 87 个文件的 SHA-256 均未变化。

调试期间离屏进程曾两次以 0xC0000374 退出。与后台脚本统一启动参数后，这两次短片段验证均通过。异常根因未定位，未验证长片稳定性或 MP4 编码。
