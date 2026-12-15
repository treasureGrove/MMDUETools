# 修改记录

每批功能、修复和资源调整在这里追加日期、具体变化、验证结果及必要限制。渲染改动同时链接实际引擎截图；截图捕获日期和文档归档日期分别记录。

## 2026-12-15 — 整段动作与 MMD 9.32 逐帧对照

- 根据原版实测修正 Bullet 单位、重力与阻尼次序、关节回正和力臂、模式 2 刚体同步、固定子步和动作首帧。播放器和两个烘焙入口使用动作初始化规则。已有烘焙未改写。
- 修正首次非零时间更新的动画取样、跟骨锚点的首步限位和胶囊惯量。同步首姿态时刷新惯量张量，物理刚体优先使用导入的骨骼映射。保留原碰撞几何、求解频率及动态链内部的约束判定。
- 修复模型数据路径导入 VMD 时未应用 PMX 单轴 IK 限位的问题，按模型指定次数求解标准腿部 IK。旧动画未覆盖，需重新导入才会包含 IK 修正。
- 新增 VMD 临时导入、UE 播放轨迹导出、PMM 2 逐骨比较、CSV 明细和原版重复对照。UE 5.8.4 构建、两次各 20 项自动化和 6 项脚本测试通过。等待临时动画编译完成后，两份 UE 轨迹哈希一致。
- [完整记录和复测方法](MMD_PHYSICS_REFERENCE.md)覆盖 mei_breath 第 0–75 帧、11,932 个骨骼样本。对原版 A 的位置和旋转 P95 分别为 0.0536 mm、0.1799°，最大差为 1.1551 mm、4.7693°。右膝附近发尾的位移差和长发角度差仍需排查，零容差回归未通过。

## 2026-12-15 — 按原版 MMD 9.32 实测校准默认物理

- 按原版逐帧下落轨迹及工程比例换算，默认重力改为 7.84 m/s²，默认开启第 16 组地面碰撞。运行时、工作台、CLI 和烘焙使用同一组默认值。保留已有配置与烘焙，见[旧角色调整说明](MMD_STUDIO_WORKBENCH.md#物理)。
- 修正模式 2 偏心刚体带偏骨骼原点的问题。按骨架层级保留相对父骨的动画位移，旋转取物理结果。烘焙时无刚体的中间骨也会继承父骨求解结果。未降低求解频率或精度。
- UE 5.8.4 Win64 Development 构建和 12 项自动化通过。自由落体、地面过滤和盒体接触样本共 14 个采样帧，竖直位移最大误差约 0.00334 mm。原版样本未覆盖关节和整条衣物链，详见[实测记录](MMD_PHYSICS_REFERENCE.md)。

## 2026-12-15 — 按 PMX 原值修正 MMD 物理输入

- 修正刚体和关节旋转换轴、盒体半长重复减半、线性和角阻尼 1 被限制为 0.99 的问题。同步更正工作台辅助线和盒体提示。已有覆盖和烘焙不改写。
- 未改动重力、地面开关、固定步长、子步数、模式 2 写回、碰撞过滤或弹簧求解。原版逐帧运动仍待验证。
- UE 5.8.4 Win64 Development 构建与 11 项自动化通过。已核对随包胶囊方向、实际接触高度、关节限位、阻尼和真实角色暂停恢复。详见[物理对照记录和限制](MMD_PHYSICS_REFERENCE.md)。

## 2026-12-15 — 统一 UE 关卡预览并减少 MMD 物理重复工作

- 撤除工作台画质分档和按显存降级，恢复经典材质阴影过滤。按需注册十秒只读测速，在输出日志追加进程内 Bullet 建世界和模拟次数。
- 动画节点和播放器先应用有效配置再创建世界，关闭时跳过创建。按刚体数预留碰撞池，保留动态扩容。实时与烘焙共用同步逻辑，缓存刚体偏移逆变换，移除重复排序、首帧重复同步与动态刚体的无用插值回调。
- 物理页复用选择结果及辅助线变换。暂停后姿态无变化时跳过骨骼刷新，保留始终模拟、恢复、拖动及修改后的更新。仅显示辅助线不额外驱动编辑器动画。
- UE 5.8.4 Win64 Development 构建通过，最终两轮各 19 项自动化通过。真实角色定位后首帧中位数由 6.44 降至 2.03 ms，复测 2.07 ms。两条路径各 360 帧姿态校验值一致。静置和转动视口没有 Bullet 推进。未在目标显卡上验证，详见[实测、限制与截图](Screenshots/2026-12-15-studio-physics/README.md)。

## 2026-12-15 — 当前关卡轻量预览与 1080p 测速（分档已撤除）

- 工作台打开时，对 UE 报告专用显存大于零且不超过 8 GiB 的设备默认开启轻量预览。仅调整当前关卡光照透视视图的分辨率、后期、光追与经典材质阴影过滤，切到输出页恢复。新增十秒帧耗时测量。工程关闭 RenderDoc 自动挂载，按需使用 `-AttachRenderDoc`。
- 同一视图的兼容光照与阴影复用一次世界检查。材质库按需异步加载预览，新建独立实例跳过无关子实例扫描，保留保存和撤销流程。
- UE 5.8.4 Win64 Development 构建通过。三轮各 17 项自动化与独立无角色八球测试通过。RTX 5060 Ti 的 1080p 默认环境 GPU 中位数从 2.58 降到 1.83 ms，整帧耗时变化较小。尚未在 GTX 1060 或 RTX 3070 Ti 笔记本验收。参见[实测与引擎截图](Screenshots/2026-12-15-studio-lightweight/README.md)。

## 2026-12-15 — 经典角色近景与材质切换性能

- 编辑器按经典角色的接收范围裁剪未使用的远级联，保留原分辨率和 PCF。拾取 ID 视图跳过兼容光照，经典材质只遍历有效灯位范围，无头部参数时跳过参考骨架计算。
- 材质库按悬停生成候选对照，缓存球体和脸部原图，合并连续换材质时的近景刷新。部位拾取使用批量蒙皮和局部射线，高亮通过 UE Leader Pose 跟随。慢换槽在输出日志记录准备、创建保存和绑定耗时。
- UE 5.8.4 Win64 Development 构建成功。两轮各 17 项自动化和无角色八球测试通过。材质操作流程从 32 次拍摄降到 13 次，半身近景从四级阴影降到一级。转动视口的总帧耗时未见稳定改善，另一台电脑尚未验证。参见[实测、截图和限制](Screenshots/2026-12-15-studio-performance/README.md)。

## 2026-12-14 — 关卡视口和单一工作台，材质球按用途分类

- 菜单、工具栏、`MMD.Studio` 和旧命令 `MMD.OpenPanel` 共用一个可停靠的[制作工作台](MMD_STUDIO_WORKBENCH.md)。旧布局标签重定向至工作台。场景、灯光和物理操作使用当前 UE 关卡视口。旧角色工坊源码保留，正常入口不创建旧预览窗口。
- 场景页可展开 PMX 导入设置。材质页仅为有角色预设快照的组件提供恢复按钮，CLI / MCP 提供 `material.restore`。更换网格后只清理旧预设，保留其他材质覆盖。旧工坊的整套角色风格选择界面未迁移。
- 常用库和项目库支持按用途筛选和搜索。内置父材质用相同底色的球体展示。仅脸部在识别到面部槽时使用近景。选择部位后可悬停查看同机位对比。参见[实拍和局限](Screenshots/2026-12-14-material-spheres/README.md)。
- UE 5.8.4 / CL58902052 Win64 Development 构建成功。运行 52244（`singleB.log`）15 项 UE 自动化通过，包括真实角色材质恢复及模拟过期快照清理。另以运行 61164 验证真实标签复用和经典材质开关，运行 49812 验证无角色八球。4 项 Python 测试通过。早先一次 UE 进程在启动阶段异常退出，原因未确定，后续验证完成。

## 2026-12-14 — 材质库在当前角色上预览 Shader

- [工作台](MMD_STUDIO_WORKBENCH.md)按材质选取脸部、虹膜或发束。选择部位后，所有候选材质使用同一机位和骨骼姿势。悬停缩略图并排查看当前和候选效果，灯光或姿势变化后可手动刷新。
- 预览与实际应用共享材质替换逻辑。预览只用临时网格和动态实例，按帧绘制可见条目。首次编译显示进度提示，无法预览时显示 UE 资产缩略图和原因。
- UE 5.8.4 / CL58902052 Win64 Development 编辑器编译成功，14 项 UE 自动化通过。已目检自动取景、眼睛对比和指定脸部槽，部分相近材质在当前布光下仍难区分。见[实拍、测试条件及限制](Screenshots/2026-12-14-material-previews/README.md)。

## 2026-12-14 — 新角色默认使用 MMD 经典材质

- PMX 导入默认按槽选择经典不透明或透明父材质，按模型固定导入选项，避免分帧时混用两套材质。经典透明材质的 PMX 透明度只写入 Opacity，避免与 DiffuseColor.A 重复相乘。现有资产不会自动重导。
- 工作台常用库首先展示 MMD 经典和 MMD 透明。原角色工坊可关闭经典材质，命令行可用 `-LegacyMaterials`。后台出片默认沿用网格材质，保留显式风格预设。修正 render 的离屏启动参数，分开报告动画加载时与制作阶段的骨架脏标记变化。
- UE 5.8.4 开发编辑器编译通过。13 项 UE 自动化及重启后 2 项复测通过，验证 35 个材质槽和 18 个底图绑定。离屏测试曾两次异常退出，统一启动参数后完成 VMD 3 帧和动画资产 1 帧输出。见[实拍、来源和限制](Screenshots/2026-12-14-mmd-standard/README.md)。

## 2026-12-14 — MMD Studio 关卡制作工作台

- 新增[四页停靠工作台](MMD_STUDIO_WORKBENCH.md)。场景页统一文件和资产拖放，复用电影机与三点灯组。材质页按角色部位选择和替换，物理页自动查找当前动作，输出页按缺失条件提示绑定、保存和 MRQ 入队。原角色工坊保留。
- PMX 异步导入补存本次新目录中的材质和贴图，统一含连字符的模型路径。支持 VMD 动作、表情副本和镜头序列。修正旧制作入口显式指定 VMD 相机，以及重开作品时的角色绑定范围。
- 增加缩略图库、材质目录与包、复制表面父材质、保留兼容贴图创建独立实例。新增组件级物理配置、刚体和关节编辑、试播副本、30 / 60 fps 烘焙与按帧回放。离开物理页后恢复原演员。
- 新增本机 CLI 与 MCP stdio，共 36 个工具。默认关闭，支持读取视口、调材质、复用灯组和相机。沿用现有原生与兼容渲染路径。
- UE 5.8.3 开发编辑器构建成功，13 项 UE 自动化及 4 项 Python 测试通过。验证含 PMX 与 VMD 拖放、重启读回、灯组和相机复用、物理回放及本机 CLI / MCP。参见[面板与布光实拍、测试范围](Screenshots/2026-12-14-studio/README.md)。物理倒拖依赖烘焙，未验收完整 MRQ 出片。通用换材质不代替专用风格绑定。

## 2026-11-19 — 本地化与站点文案回植（main → dev）

- **面板本地化**：`MMDImportSetting*`、`MMDViewPanel*` 六个文件里的 79 处硬编码中文改为 `LOCTEXT`（命名空间 `Ue5MMDToolsUI`），三处字符串拼接改为 `FText::Format` + `{0}`。新增 `Config/Localization/Ue5MMDTools.ini`（源语言 `zh-Hans`，生成 `en`、`ja`）与 [本地化说明](LOCALIZATION.md)。
- **翻译资源**：`Content/Localization/Ue5MMDTools/en` 与 `ja` 各含 `Ue5MMDTools.locres`（8297／8410 字节）与 `.po` 翻译源，84 条中文全部有译文；三份 README 与英日落地页的措辞同步为「英日文本已随包，跟随编辑器语言」。
- **发布树文案**：`README.md`、`github.md` 以及新增的 `README.en.md`、`README.ja.md`、`github.en.md` 从发布分支回植，按开发树路径改写（`docs/` → `MMD/Plugins/Ue5MMDTools/Docs/`，`Resources/` → `MMD/Plugins/Ue5MMDTools/Resources/`）。
- **工具与规范**：新增 `Scripts/Test-MarkdownLinks.ps1`（大小写敏感的相对链接检查）、`Scripts/CreateShareCard.ps1`、`Scripts/PreviewReadme.ps1`、`Scripts/Install-GitHooks.ps1`、`.githooks/pre-push`、`CONTRIBUTING.md` 与 issue／PR 模板；`pre-push` 同时支持发布树与开发树的脚本位置。
- **验证**：`Test-MarkdownLinks.ps1 -Root .` 在开发树检查 699 个相对链接，全部通过；六个 UI 文件与已验证发布版逐字节一致；本地化目标配置与 `.locres` 与发布分支一致。本批未做面板英文／日文的实际渲染目检。

## 2026-11-19 — 导出脚本大小写统一与发布树链接复查

- **问题**：开发分支的插件目录是 `Docs/`，而发布分支的 Pages 目录是 `docs/`。导出脚本把插件 `Docs/` 原样映射成 `Docs/`，与发布分支上的小写目录不一致；GitHub 对路径区分大小写，README 里的相对图片路径因此整片 404（实测 `Docs/...gif` 返回 404、`docs/...gif` 返回 200）。
- **修复**：`Export-ReleaseBranch.ps1` 新增 `Get-ExportPath`，把插件 `Docs/` 统一映射为 `docs/`；链接重写走同一映射，所以导出的 `README.md` / `github.md` 指向小写路径。
- **新增校验**：导出完成后按真实目录项逐段比对，复查发布树内所有 Markdown 相对链接（大小写敏感），结果写入报告的 `broken_links_after_export`，非空则 `success=false`。
- **验证**：在 `dev`（`39be91db`）导出到临时目录，1630 个文件、98.8 MB、相对链接 231 条、指向 dev 的链接 138 条，`broken_links_after_export` 为空、`success=true`；产物顶层目录为 `docs/`，README 图片指向 `docs/Screenshots/...`。把一条路径改回 `Docs/` 后同一检查能报出该链接（注入验证）。本批未涉及引擎编译或画面验收。


## 2026-11-18 — 发布分支重构、Win64 包验证、命令行导入与构建环境固化

- **仓库形态**：`main` 改为轻量插件发布树（约 98.5 MB，插件根目录即仓库根，可直接复制到 `Plugins/Ue5MMDTools`），完整 Unreal 工程留在 `dev`。新增 `MMD/Scripts/Export-ReleaseBranch.ps1` 按白名单导出发布树，并校验相对链接、禁配文件与超限文件。第三方 PMX、舞蹈动作与音频不进入发布树，改为根目录 [MODEL_SOURCES.md](../../../../MODEL_SOURCES.md) 提供原作者下载入口。
- **命令行导入（新）**：新增 `MMDImportPmx` 与 `MMDImportVmd` 两个 Commandlet 及 `Scripts/ue5mmd.ps1` 包装脚本，支持 `import-pmx`／`import-vmd`／`render`／`validate` 四个子命令，全部输出 JSON 报告并带覆盖保护。实测：16 周年模型导入得到 351,932 顶点、634,970 三角形、38 个材质、498 骨骼、71 个 Morph、14 个本次资产；`mei_wait.vmd` 导入得到 4 秒动画，骨骼轨道 87/142、表情轨道 11/29 匹配，未匹配项以 warnings 返回。详见 [CLI 说明](CLI.md)。
- **构建环境与打包（新）**：新增 [构建环境说明](BUILD_ENVIRONMENT.md) 与 `MMD/Scripts/BuildReleasePackage.ps1`，固化两处环境问题——UBT 无法枚举 VS 18 安装时，通过工程本地 AutoSDK 目录联接复用已安装 MSVC 14.50；UBA 默认缓存根目录解析为空导致初始化空引用时，用 `UBA_ROOT` 指向确定目录。脚本一次完成导出、BuildPlugin（Editor/Game Development + Game Shipping）、清理 Intermediate 与 PDB、生成 ZIP 与 SHA-256。
- **Win64 包验证**：`BuildPlugin` 三配置全部通过，产物 75,550,910 字节，SHA-256 `c3517b04de704b46371d2e67b3a57e26b3772b703feb4099e99665fcc873a532`。另把发布 ZIP 解压进全新空白工程，用 `UnrealEditor-Cmd.exe -nullrhi -unattended -ExecCmds="MMD.OpenPanel;Quit"` 无窗口启动，日志确认两个模块加载、命令被识别执行、`MMDMatEnsure` 正常完成、0 致命错误。该验证覆盖模块加载与启动逻辑，不覆盖面板渲染效果与 Cooked 游戏。

## 2026-11-10 — 预览制作舞台／参数扩展、VMD 兼容性增强、Legacy 光照按需休眠及跨版本兼容打底

- **预览制作与序列重开闭环（优先级 1A & 第二轮迭代）**：`MMDImportSetting::BuildPreviewMovieRequest` 支持在预览三套内置完整动态舞台（`NeonConcert`、`MoonMirror`、`SakuraTheater`）时直接提交后台制作，沿用对应舞台预设 ID；`FMMDPreviewMovieRequest` 新增可选 `-Camera`（自动切换 `-CameraMode Auto`）、`-Audio` 与 `-Duration` 参数组装，缺省时与原固定镜头快照命令行保持逐字符一致。`MMDCreateMovieCommandlet` 在选中内置动态舞台且未传 `-StageUseStudioLight` 时，保留舞台原配灯光、`GardenSkyLight` 与 `PostProcess` 参数，并在每帧 `EvaluateStageAtTime` 后同步 `SetPreviewLightOverrideFromWorld`（传 `-StageUseStudioLight` 可回退至影棚四点灯）。`MMD.OpenProduction` 读取 `report.json` 中的 `character_preset` 与 `stage_preset`，并在打开序列时自动对生成的角色组件无损应用 `character_preset`（传 `-NoPreset` 可跳过），不污染源 `USkeletalMesh`。
- **VMD 表情／骨骼全半角归一、标准同义名回退与组合表情持久化（第二轮迭代）**：`UMMDModelDataAsset` 新增 `Morphs`（`FMMDModelMorphData` / `FMMDModelMorphChildData`），导入 PMX 时将日／英表情名、分类、类型及 Group（`MorphType == 0`）／Flip（`MorphType == 9`）子表情权重持久化到工程资产中，使原 `.pmx` 文件不在本地时仍能完整展开组合表情与英文表情轨道。`TMMDMeshBuilder` 新增全半角 ASCII 与片假名归一（如 `右足ＩＫ` ↔ `右足IK`、`上半身２` ↔ `上半身2`、`ウインク` ↔ `ウィンク`）及 MMD 标准表情同义名回退表（如 `まばたき` ↔ `瞬き`、`笑い` ↔ `笑顔` ↔ `にこり`、`びっくり` ↔ `驚き`、`怒り` ↔ `怒` ↔ `真面目`、`困る` ↔ `困`、`じと目` ↔ `ジト目`），精确匹配始终优先。
- **Legacy 光照／阴影 RT 按需休眠（优先级 1B）**：新增 `r.MMD.LegacyLightPipeline.AutoSleep`（默认 `1`）及 `MMDEndfieldNativeProfile::IsManagedMaterial`、`IsLegacyMMDMaterial`、`DoesWorldRequireLegacyLightPipeline`。当 World 内存在受管 MMD 角色材质且全部为原生 Substrate Toon（`EndfieldV2` / `InfinityNikki`，无兼容 Unlit 材质或旧动态舞台材质）时，`UMMDShadowMapSubsystem` 与 `UMMDAnimeLightDataSubsystem` 自动跳过当帧四级 `MMDShadowMapRT` Custom Render Pass 与 `LightDataRT` 采集写入；一旦切回兼容 Unlit 材质或关闭 CVar 即恢复更新。
- **跨版本兼容层、多版本后端签名表与日志降噪（优先级 2 & 第二轮迭代）**：新增 `MMDVersionCompat.h` 统一封装版本判断宏，为 `FMMDShadowCustomRenderPass.h` 的 `bExcludeFromSceneTextureExtents` 增加 `#if MMD_UE_VERSION_AT_LEAST(5, 8)` 保护。`MMDEndfieldNativeBackend.cpp` 重构为 `FMMDEndfieldBackendEngineProfile` / `MMDEndfieldBackendEngineProfiles[]` 多版本签名表结构（保持 `UE 5.8.3 / CL58210709` 的 11 份私有 shader SHA-1 与协议 15 不变）。`MMD/Scripts/BuildPlugin.ps1` 自动探测工程本地 `Saved/PreviewProduction/2026-11-04/AutoSdk` 设置 `UE_SDKS_ROOT`。同时将 `UMMDAnimeLightDataSubsystem` 与 `TMMDMeshBuilder` 中的常规流程日志从 `Warning` 降级为 `Log` / `Verbose`，并在 `FMMDViewportClient::SetSelectedActor` 中拦截对预览世界 `RF_Transient` Actor 调用 `GEditor->SelectActor`，消除了自动化与日常运行中的 350+ 条误报 Warning。
- **后台构建与自动化验证**：全程使用隐藏子进程与 `-RenderOffscreen -unattended -nopause -nosplash -nosound -NoCrashDialog` 后台执行，未弹出前台窗口。`MMDEditor Win64 Development` 编译通过；离屏运行 `Ue5MMDTools.Creation.ProductionReload`、`Ue5MMDTools.Import.BoneNameMapping.ImportedSanitizationCollision`、`Ue5MMDTools.Import.BoneNameMapping.LegacySanitizationCollision`、`Ue5MMDTools.UI.DisplayScenes`、`Ue5MMDTools.UI.ImportState`、`Ue5MMDTools.UI.PresetClickAudit`、`Ue5MMDTools.UI.PresetWorkflow`、`Ue5MMDTools.UI.PreviewMovie` 共 8 项自动化测试全部 `Success` 且退出码为 `0`（日志：`Saved/BackgroundValidation/automation-2026-11-10-round2-final.log`，点击审计：`Saved/ClickAudit/2026-11-10_170721_65F14D7E/preset-click-audit.json`）。本批未做独立 GPU 帧耗时基准或新引擎版本的二进制编译验证。

## 2026-11-05 — 从状态栏直接打开成片

- 后台制作完成后，状态栏显示「播放成片」和「打开目录」。面板保留最近一次任务结果，换场景或镜头后的普通提示不会覆盖入口。失败或取消时可打开仍存在的输出目录，失败提示优先显示准备、渲染、编码等阶段及具体错误。
- UE 5.8.3 Win64 Editor Development 构建成功。离屏 `Ue5MMDTools.UI.PreviewMovie` 重跑通过，0 个错误。通过实际 Slate 点击导出 50 帧、2136×720、30 fps 的 H.264 MP4，核对成片与目录按钮的目标及状态保持。另以独立测试目录覆盖取消、缺报告、编码错误和缺少或为空的成片。验证期间保持系统播放器与资源管理器关闭。报告和完成截图保存在本机 `Saved/PreviewMovieResult/2026-11-05/` 和 `Saved/UIExperience/2026-11-05-preview-movie/`。

## 2026-11-05 — GitHub 首页操作视频

- 首页新增从选动作、换布光、定镜头到后台制作的动图节选和完整 MP4。独立图文指南加入视频入口，归档记录拍摄、剪辑和借物表。
- UE 5.8.3／D3D12 SM6 离屏采集 157 帧实际 Slate 画面，自动化五次点击并验证导出成功。原始出片为 75 帧，Bullet 推进 208 步（含预热）。剪辑版为 1600×900、30 fps、18.63 秒，通过完整解码。[完整视频与捕获记录](Screenshots/2026-11-05-workflow-video/README.md)

## 2026-11-05 — 首页镜头与布光画廊

- 首页新增纯白胸像、深蓝侧脸、两套影棚全身对照和角色工坊面板，集中展示动作、物理、布景、镜头与制作流程。影棚全身和面板沿用 2026-10-25 实拍，操作细节保留独立指南，补全本页画面借物表。
- UE 5.8.3／D3D12 SM6 离屏重拍 10 周年初音的两组镜头，实际原生后端与 Bullet 物理均启用。成片为 21／27 帧，归档各一张原始帧，投影设置沿用待机试拍。[拍摄记录与原图](Screenshots/2026-11-05-homepage-gallery/README.md)

## 2026-11-05 — 独立 GitHub 图文操作指南

- 将安装、导入、试动作、换场景和镜头、后台导出及 VMD 合成整理到[根目录图文指南](../../../../github.md)。指南沿用 2026-11-05 的待机动图、2026-10-25 的影棚实拍和 2026-11-04 的制作按钮记录。首页保留待机预览、借物表与快速入口，展示图注仅写角色、场景和动作。
- 核对文档相对链接、文件名大小写和章节锚点。图片、动图和成片沿用现有归档，日期见各图说明。

## 2026-11-05 — 暖暖脸部暗面补光

- 暖暖原生逐灯漫反射用现有头部几何遮罩轻抬皮肤暗面，保留正对灯光的亮面、皮肤底色和实际投影。头部遮罩也约束关闭球面法线时的几何载荷。沿用现有载荷格式与材质输入。
- UE 5.8.3／D3D12 SM6 离屏重拍 YYB 10 周年初音的同一镜头。两版均为 96 帧，确认加载原生暖暖脸材质、匹配 3 条表情轨道并完成 250 次物理步进。抽查六帧，下颊与下巴的取样亮度小幅提高，头发、衣服和背景样区像素一致。[前后实拍、验证范围与借物表](Screenshots/2026-11-05-nikki-face-fill/README.md)
- 首页展示补光后的侧脸待机，沿用上述成片。GIF 为 576×432、15 fps、48 帧，验证循环标记和眨眼帧。旧的雛乃木まや演示通过归档链接查看。[首页动图](Screenshots/2026-11-05-nikki-face-fill/yyb_10th_idle.gif)

## 2026-11-05 — 首页角色特写与 v1.0.0

- 首页展示雛乃木まや的侧头思考、轻柔呼吸和整理衣摆，分别使用头肩特写、胸像和半身镜头。UE 5.8.3 离屏实拍为 85、75、60 帧，均启用 Bullet 和原生暖暖风格。首页与归档注明模型、动作、布光来源。[待机动图与借物表](Screenshots/2026-11-05-maya-portraits/README.md)
- UE 5.8.3／CL58210709 Win64 插件包通过 UAT 的 Editor Development、Game Development、Shipping 编译。空白工程加载发行包并通过 `Ue5MMDTools.Creation.CameraTiming`。核对预编译清单、Bullet 依赖、四段附许可动作和电影脚本，检查 ZIP 完整性与 SHA-256。包内提供插件源码与预编译文件，首页演示使用的模型与贴图只用于本地渲染。

## 2026-11-04 — 从当前预览后台制作 MP4

- 三个页签共用顶部「按当前预览制作」。支持已保存的工程角色、内置 VMD 或同骨架动画、内置风格与八套角色展示场景。固定透视机位取自当前视口，沿用画幅、播放倍速、物理开关及 Substrate、原生后端和阴影配置。输出从动作第 0 秒开始，30 fps，默认展示仍为纯白影棚。定格、烘焙预览、完整舞台、独立 LookDev、自定义材质覆盖需先恢复到受支持的状态。
- 插件随附后台脚本，可直接读取工程 Content，兼容旧模型缓存入口。面板显示帧数和结果路径，支持取消并保留已生成的文件。UE 渲染与编码均使用隐藏子进程，只有渲染报告、编码与视频探测通过才写入成功结果。重开序列可引用工程内的源网格。
- 模型选择使用请求序号。旧导入仍保存资产，预览保留较新的选择。切换角色时检查制作动画骨架，清理不兼容的旧选项。相机导入后自动填入合成器，烘焙后填入合成动画并保留原烘焙输入。
- UE 5.8.3 Editor Development 构建通过。离屏验证 `ImportState`、`PresetClickAudit`、`PreviewMovie` 与独立进程 `ProductionReload` 均通过。真实 Slate 点击提交樱雾柔光与无限暖暖试片，FFprobe 核对 2136×720、30 fps、50 帧 H.264。报告记录 158 次物理步进（含预热）和实际原生后端启用。[制作入口实拍](Screenshots/2026-11-04-preview-production/README.md)
- 工程 VMD 与旧缓存分别生成 15 帧纯白影棚试片。工程动画按 1.5 倍速输出 40 帧，物理步进为 0，另起进程重开了动画和固定镜头。关闭原生后端的冷编译任务用于实测取消，退出码为 2，保留诊断日志。该配置的成片验证未完成。构建与测试报告位于 `Saved/PreviewProduction/2026-11-04/`。

## 2026-11-04 — 首次整理 GitHub 图文上手指南

- 更新仓库根 `README.md`，说明实际安装目录、Win64 源码编译、开发宿主的额外依赖，以及从「窗口 → Ue5MMDTools」进入角色工坊的操作。按载入角色、选择风格与场景、合成序列组织教程；单列后台 MP4 的模型缓存前置条件和序列重开范围。
- 引用 2026-10-23／25 已归档的四张实际引擎截图。封面使用当前纯白默认影棚；角色和风格步骤标明历史界面差异，后台画面标为成片帧。原生后端的固定版本与兼容路径分开说明，Reference 技术细节改为链接对应指南。
- 核对当前源码入口、18 个本地链接的存在与大小写、四张截图的归档 SHA-256，差异检查通过。此批只改文档，未启动编辑器、重拍截图或重跑构建／运行验证。

## 2026-10-26 — 后台审计预设制作流程与点击数

- 按用户要求停止桌面操作，使用命令行进程与 `-RenderOffscreen` 后台验证，没有打开可见编辑器窗口。新增 `Ue5MMDTools.UI.PresetClickAudit` 和一行测试 friend；只读缓存与内存蓝图用于准备角色，明确不计为实际点击导入，不修改产品功能或资产。
- 真实 Slate 鼠标事件执行轻柔呼吸→风格页→无限暖暖，共3次点击、2次滚动，保留纯白；继续场景页→樱雾柔光，累计5次点击、2次滚动。验证材质槽、314刚体物理、灯光和固定曝光。再返回角色页打开合成器，累计7次点击、3次滚动；动画和相机槽仍为空，没有 MP4 按钮，未生成资产或视频。
- 菜单／文件选择另按源码计数：以工程已打开、工具未打开、目标文件或蓝图已可见为前提，菜单2次，首次 PMX 导入3次，已有角色加载2次。动作／风格／新场景最短预览路径共10／9次，保留纯白共8／7次，全部默认共5／4次。目录定位、搜索、滚轮另记，双击按2次；入口和系统对话框没有实际执行，不能把这些合计标成全程实机点击。
- 最终 build2 成功9.03秒；后台 run1 审计通过9.32秒，0 Error、57条既有导入／IK／灯光等 Warning。实际事件：`Saved/ClickAudit/2026-10-26_175542_D1B0FAE4/preset-click-audit.json`；自动化报告：`Saved/ClickAudit/2026-10-26-validation/run1/report/index.json`。首编译误调 protected DrawWindows 已改公开 Tick，未改引擎。
- 完整 MP4 仍需独立宿主脚本，无法提供纯鼠标出片总数。普通 UI 导入到 `/Game/MMDModels`，电影依赖的 Saved 测试缓存尚未桥接；临时动作、机位、风格和布景也没有一起传给合成器。本批只验证并记录断点，没有声称修复、重拍影片或完成发行验证。

## 2026-10-25 — 恢复纯白默认并增加四套可选摄影棚

- 用户否决本日上一批云空展示效果，要求保留最初白色版本为默认。面板、命令let及宿主脚本的默认值均恢复 `Studio`，中文名为「纯白影棚」；其原有配色、圆台几何和三点布光保持。场景页单独置顶并标注默认推荐，晴空露台／暮色星台／暖光画廊收进默认关闭的「早期云空场景」。旧截图、视频和验证保留原日期并标明被否决，不作为当前效果。
- 新增樱雾柔光／`RoseStudio`、深蓝展厅／`SlateGallery`、珍珠回廊／`PearlAtrium`、薰紫摄影棚／`LilacStudio` 四套可选预设。采用无纹理渐层背景、单层圆润台面及少量侧后布景；深蓝配不对称宽光板，珍珠白配偏侧凹槽弧墙，浅紫配侧后宽背板和低台。各自配置三方向光、唯一天光和固定 EV0；人物主补光接近中性，环境色留给背景与轮廓。没有新增模型专用贴图、生成天空、Fab 资源或持久化关卡。
- 新场景台面为128段倒角瞬态网格，圆角背板与凹槽弧墙也在内存生成并缓存，继续复用固定58个场景组件；切回纯白会恢复原 Engine Cylinder 和原材质。通过统一 `GetStyles()` 枚举 UI、场景识别、离线 ID 和验证，避免新增预设后仍被四项硬编码拒绝。切换保留角色材质、动作和物理选择，不保存用户资产。
- 第一轮实拍发现动态网格绕序与 UE 约定相反，造成台面顶面被剔除并出现黑面；已按引擎几何法线约定修正，保持单面材质。新增回归对实际三类网格描述使用引擎独立重算法线，再核对原顶点法线方向，未用双面材质掩盖问题。第二轮同时降低和外移侧板／弧墙、加强柔粉与浅紫的色彩区分；原白色版本没有参与这些调整。
- 最终 UE 5.8.3 Editor Development 构建成功（`Saved/StudioCollection/2026-10-25/build2`，7.32秒），run2 的 `DisplayScenes`／`Experience`／`FrameStepping`／`MotionPreview`／`PresetWorkflow`／`PreviewFraming` 全部通过，0 Error／失败，Warning分别120／29／0／161／70／0。覆盖八套循环切换、ID解析、灯光／曝光、组件复用、旧云空默认折叠、真实卡片点击及源资产保护；折叠区展开由测试直接设置，未冒充真实标题点击验证。[本批实际引擎截图、短片与来源](Screenshots/2026-10-25-studio-collection/README.md)单独归档。没有重测 Cook／Shipping、所有模型或 GPU 性能，未修改角色 shader、共享原生协议或安装引擎。
- 纯白与四套新影棚分别实际输出1秒、30帧、1280×720／30 fps 的待机短片，均使用 TAA、118次60 Hz物理步进（含1秒预热），实际灯光与场景匹配，源资产 dirty 标志保持，烘焙资产只写新的 Saved 目录。纯白制作未传 `Stage`，实际报告确认恢复默认 `Studio`。已目检五张电影第15帧与完整面板；新几何没有首轮的缺面黑台，极薄台沿／背板仍可见少量断续暗采样，不宣称边缘无瑕疵或用户审美验收完成。拓扑与法线复核未见裂缝，采样问题的 TAA／Lumen 归因尚未做隔离对照。

## 2026-10-25 — 展示场景重排、配套布光与面板动效

- 按本轮反馈重做展示布局，撤下第一版高立柱、悬浮球和人物头后的竖环，改为宽而低的踏面、贴地细环与两侧低矮圆景，保留角色轮廓。新增晴空露台／`SkyGlass`、暮色星台／`VioletStage`、暖光画廊／`WarmAtelier`，面板及后台制作默认进入晴空露台，清透影棚仍可选。三套共享瞬态场景组件，切换不积累几何，不重置动作、物理和角色风格；完整舞台与轻量展示互斥。
- 三套展示各自绑定三方向光、一盏天光与固定 EV0，降低地面镜面反射并保留人物投影。生成三张原创天空 PNG，天空和远地面按同一世界视线采样，处理地平线硬接与侧视拼缝；角色附近地面保持真实受光。PNG 是可见艺术背景，实际照明由配套灯组提供，不当作 HDRI。图片提示词、日期与哈希见[资源来源](../Resources/DisplayScenes/README.md)，[本日实际引擎截图与短片](Screenshots/2026-10-25-display-scenes/README.md)单独归档。
- 全身、侧面、背面和展示场景机位按模型八个包围盒角点及实际视口宽高比取景，减少主体周围空白；窗口缩放只重算仍处于预设状态的镜头，保留手动构图。后台无相机动作使用同一取景计算。电影捕获组件局部启用原生分辨率 TAA 与持久历史，复用首镜头预热，保留真实换镜 Cut；报告记录实际抗锯齿方法和历史状态，项目与预览仍沿用原 SMAA 配置。
- 面板按钮增加短时悬停／按压反馈，页签加入下划线滑动与内容渐入，状态提示平滑显现；动画只改变绘制变换，交互命中区域不动，提供「界面动效」开关。修复焦点画刷遮白文字的问题。风格支持中英文关键词搜索、结果数、无结果提示和清空恢复；重复应用当前方案保留实例，按住 Shift 可明确强制刷新。
- 预览加入按源帧率精确步进与键盘时间轴操作，保持片尾边界、不意外循环；修正空格／Home 等非导航输入取消机位过渡的问题。场景页增加 Fab 官方素材入口和导入说明，整理[可用素材候选](FAB_ENVIRONMENT_OPTIONS.md)；本轮没有下载或导入账户中的 Fab 资源。
- 最终 UE 5.8.3 Editor Development 构建通过（build11，8.28秒）；原生 Mode 2 的 run8 六项 `DisplayScenes`／`Experience`／`FrameStepping`／`MotionPreview`／`PresetWorkflow`／`PreviewFraming` 全部通过，0 Error／失败，保留97／29／0／161／70／0条导入、IK、灯光及编辑器诊断 Warning。[面板实际动效、截图与来源](Screenshots/2026-10-25-ui-experience/README.md)捕获于本日。首轮被否决的布局及中间失败不计为最终效果验收。
- 三套最终场景分别实际输出1秒、30帧、1280×720／30 fps 的 Mei 待机短片；每套118次60 Hz物理步进（含1秒预热），实际灯光枚举与场景一致，TAA／持久视图历史生效，模型与 Skeleton 的源资产 dirty 标志保持，动画与镜头资产只写入新的 Saved 输出目录。目检前视、晴空侧视及三套成片抽样，检查角色无遮挡、天空衔接、投影与细边缘；审美效果仍供用户复核。未重测 Cook／Shipping、完整发行、所有模型或 GPU 性能，本轮未修改角色 shader、原生后端协议或安装引擎。

## 2026-10-23 — 后台 MMD 制作、暖肤与默认展示场景

- 完整走通本地 YYB16th NoWing 与《红马》的模型、完整动作、面捕、镜头、音乐、物理及输出流程。新增 `MMDCreateMovie` 与宿主 `Scripts/CreateMMDMovieBackground.ps1`：正式解析／映射完整 VMD，Bullet 连续以60 Hz计算，输出 PNG、带 AAC 音轨的 H.264，以及保存实际物理结果和表情的动画／镜头 Sequence。原相机保留 Bezier；新增跟随当前骨骼构图、每6秒切换全身／半身并平滑过渡的 Showcase，改善配套近景被长发遮挡的问题。两版均实际输出95.5秒、2865帧、1280×720／30 fps，最终展示版约53.9 MiB，314刚体／379关节，源模型与 Skeleton 未保存改写。
- 默认 Studio 预览与离线制作共用浅色渐层背景、哑光地面和简洁圆盘，远地面平滑融入背景。保留主光3.2，补光降至0.55、轮廓光1.25、天光0.45，改为暖主冷辅并维持 EV0；暖暖 Skin／Face 表面单独增加暖色、降低提白和镜面。只更新十三个自有暖暖包，六父材质真实 SM6 编译通过，共享原生后端／协议15及 shader 源码保持。当前宿主以 CSM 避开该模型实测的 VSM 三角自阴影，保留人物投影；VSM NormalBias=3未解决，不推广成所有 VSM／模型都有问题。
- 修复物理烘焙对原 PMX 文件和非零关节数的硬依赖，优先使用保存的 ModelData；主序列／相机保存失败立即报错，停止后续依赖创建。镜头合成迁移源时间基并归零非零起点，保持原资产。修复 LookDev 重建未初始化 World Partition、遗漏外部灯光包保存的问题；只定向重建 Studio，独立重载确认天光0.45、三盏方向光、唯一主光与固定曝光。
- Editor Development 构建、`CameraTiming`、`PhysicsBakeSavedData`、完整原相机版与最终展示版的磁盘 `ProductionReload`、面板 `MotionPreview`／`PresetWorkflow` 均通过，最终0 Error／失败。最终展示版重开0 Warning；动作与最终预设检查保留213／77条导入／IK／环境等 Warning。真实关灯线性均值0.292627→0.000100→0.292415；该审计改用受光照参考背景，避免把常亮展示背景计入灯光结果。未将首轮 PowerShell、命令let客户端初始化、ShowFlags诊断或天光保存失败计为通过。
- `MMD.OpenProduction` 可重开已烘焙骨骼物理、表情和透视镜头，仍引用原模型缓存及原材质；不包含完整展示场景、瞬态暖暖 MID 或音乐 Sequence 轨道。成片与第三方源素材仅在本机 Saved，不随插件分发；没有重测 Cook／Shipping、完整宿主发行、所有模型或 GPU 性能。[实际面板、场景、姿势及来源](Screenshots/2026-10-23-mmd-production/README.md)，[制作与重开说明](MMD_PRODUCTION_WORKFLOW.md)。

## 2026-10-23 — 固定预览控制、状态保持与姿势定格

- 播放／重播／定格／倍速／进度／物理合并到右侧底部固定栏，切换角色／风格／场景都可操作，不随左侧内容滚走。左侧卡片显示动作说明、时长和「当前」；移动／旋转／缩放、隐藏手柄及恢复原始姿态收进「编辑」。空视口显示加载引导，无模型／动作／刚体时按能力禁用相关控件；底部消息改为「提示」，区分操作提示和固定栏实时状态。
- 重复点击当前动作不再重播；不同动作切换保留暂停、倍速、定格及物理选择。定格只停止动画时间，播放状态下 Bullet 继续运算；定格换动作保留相对时间。鼠标／手柄拖动临时暂停并恢复原状态，重播明确退出定格、回零并继续播放。倍速提供0.5／1／1.5×；换角色清理旧定格和拖动状态，保留倍速／物理选择。
- 机位增加选中反馈，进入手动导航清除预设状态；仅预览视口内响应空格、Home、1—5及F，带修饰键或右键导航时不拦截，W／E／R不再抢占右键镜头导航。不注册编辑器全局快捷键，未改动作数据、shader、光照配方、模型或安装引擎。
- 最终 Editor Development 构建通过；原生 Mode 2 `MotionPreview`／`PresetWorkflow` 分别6.316／0.756秒通过，0 Error／失败，保留221／74条既有导入／IK和环境 Warning。覆盖状态保持、定格继续物理、拖动恢复、重播、快捷键与机位反馈，并通过真实 Slate 指针事件点击播放与定格按钮。定格验证中动作时间保持0.8秒，178刚体继续计算；[17:12实际面板、窄窗口截图、指标与来源](Screenshots/2026-10-23-interaction/README.md)。未重跑 Cook／Shipping、兼容配置启动、性能或实体输入设备；首轮测试构建格式串错误不充当最终通过证据。

## 2026-10-23 — 按用户反馈撤下简易动作，换用 Mei 女性待机／姿势

- 用户指出前轮抬手动作像断手，并要求寻找更自然、偏少女的 Idle／Pose，允许重定向。检索实际配布后选用 MMDAgent Sample Script 1.8 的 Mei 女性角色动作，替换为恬静待机、轻柔呼吸、侧头思考、整理衣摆；加载后默认恬静待机。撤下前轮四个程序生成 VMD 与生成脚本，备份仅留本地 Saved，历史截图保留并明确被用户否决，不用旧功能测试代替动作观感验收。
- 从官方原始 ZIP 提取四个完整 VMD，保留肩／肘／腕／手指轨道、原始插值和4／2.5／约2.833／2秒时长；文件字节未改写。每组附作者原始 README／COPYRIGHT，按 CC BY 3.0 分发，UI 有作者署名；增加原始包和逐文件 SHA-256 清单。只收动作与许可，不捆绑上游模型／语音／图片。[来源与署名](../Resources/PreviewMotions/README.md)。
- 统一预设目录的 ID、标签、路径和时长，UI、加载与测试使用同一目录；既有 ModelData 骨骼映射、临时缓存、镜头和实时 Bullet 物理沿用，不新增 FBX 重定向链、不修改网格／Skeleton／shader／灯光。改善物理验收，在同一动画时间做开／关对照，避免把动画变化算成物理差。
- Editor Development 构建通过；原生 Mode 2 的 MotionPreview／PresetWorkflow 分别7.940／0.988秒通过，0 Error／失败，保留221／74条既有诊断 Warning。实拍目检默认双手身前站姿、思考和整理衣摆的肩肘腕／手指配合；178刚体初始化，暂停／拖动／重置／循环、五机位过渡及源资产保护继续通过。[15:45当前实际截图与完整验收](Screenshots/2026-10-23-mei-idle/README.md)。不同模型的臂长和衣服形状仍可能引起接触偏移；未重测 Cook／Shipping、兼容启动、性能或人工文件对话框。

## 2026-10-23 — 原创 VMD 姿势／动作、角色机位与实时物理控制

- 角色页加入放松站姿、展示姿势、轻呼吸、抬手招呼四个原创 VMD，一键切换右侧预览；标准 MMD 加载后默认轻呼吸。站姿持续运行物理，动作4秒循环。附确定性生成脚本与来源说明，分发过滤器仅放行自有 `Resources/PreviewMotions`，未收录本地第三方舞蹈或测试角色。
- 复用正式 VMD／ModelData 骨骼映射，为导入设置增加默认关闭的临时预览选项；面板动画仅驻留内存、按当前骨架缓存，换角色清理，不注册／保存资产或写入 Skeleton 曲线元数据。导入自己的动作／表情／相机收进折叠区，制作与烘焙入口保留；内置预设要用于输出时可通过现有导入流程读取同名 VMD。
- 加入播放／暂停、时间拖动、从头播放、原始姿态、实时物理开关与重置；开关跨动作保持，状态读取真实 Bullet 初始化／刚体数，无物理模型明确提示仅骨骼动画。暂停保留物理姿态，跳转重建物理，修正正常片尾循环被误当成跳转的问题。
- 视口提供全身／半身／面部／侧面／背面五种角色机位、0.3秒平滑移动和场景机位恢复；按模型尺寸／视口比例取景，面部优先使用头骨，不转模型、不改 LookDev、不停物理。手动输入取消过渡，显式停止旧 Focus 过渡避免抢镜头；窄窗口工具栏自动换行。关闭预览清理其编辑器选区，避免临时 Actor 残留。
- 最终 Editor Development 构建通过；同一35槽、178刚体 MMD 缓存上的原生 Mode 2 `MotionPreview`／`PresetWorkflow` 均通过，5.954／0.705秒，0 Error／失败，分别保留163／74条既有导入／IK及环境 Warning。验证四个原创 VMD、真实静态姿势物理、暂停／拖动／循环／重置、缓存与源资产保护及机位过渡，原有风格／场景回归正常。[2026-10-23 15:19实际引擎截图、指标和完整来源](Screenshots/2026-10-23-motion-preview/README.md)。首轮无物理的旧材质缓存及中间镜头失败不充当通过证据；本轮未重测 Cook／Shipping、兼容启动或性能，未改光照／shader 配方。

## 2026-10-23 — 校准默认光照并同步默认 LookDev 关卡

- 默认三点检查台改为同一强度基准的主／辅／轮廓三盏方向光，加中性白天光；修正旧局部灯艺术强度直接用于原生平方衰减时角色偏暗的问题。主／辅／轮廓强度 3.2／1.8／2.4，天光 1.0；只有主光投影并拥有更高前向优先级。原生与兼容路径使用同一组方向、颜色和艺术强度，不改角色底色、自发光、shader 或后端协议。
- 默认影棚固定手动 EV0，关闭物理相机曝光与偏移曲线，避免黑衣占比、构图和切换历史改变测光；视口明确显示固定曝光。离开影棚移除覆盖，其他七套检查环境和预设舞台保持各自曝光规则。
- 重建插件自有 `LE_Studio3Point` 与对应外部包，并修复维护流程：加载未驻留的 World Partition Actor、收集脏内容包并限定外部路径保存，清理旧 SkyLight，避免新灯未保存或旧天光叠加。`MMD.RebuildLookDev Studio3Point` 可只重建指定环境；无参数的旧全量行为保留。操作前核对目标三条资源路径没有用户未提交工作，并备份原28文件；其他 Content、模型、安装引擎和用户 Face shader 保持。
- 最终 UE 5.8.3 Editor 构建通过；同一35槽 MMD 样本的原生 Mode 2 与兼容配置集成测试均通过，分别37.813／24.060秒、0 Error／失败。新增默认地图重载、唯一主光／天光和曝光切换检查，原有十套材质／三舞台／八环境继续通过。原生模式实际绘制48帧后读回「开灯／关灯／恢复」线性均值为 `.40578187/.00007404/.40577215`；以帧预热替代仅等待秒数，避免将旧帧当成当前结果。
- [本轮实际截图、历史暗图对照、ROI指标与完整来源](Screenshots/2026-10-23-studio-light/README.md)明确区分13:13原生、13:15兼容与12:40历史图。脸、黑衣与白靴的抽样区域均变得可辨，采样内没有RGB同时达到250的像素；不外推为整图无裁剪或完整原作画质通过。中间缓存帧对照、尚未稳定读回和旧地图重载失败保留本地，最终以 final2／compat 报告为准。未重测 Cook／Shipping、性能或完整GI／反射。

## 2026-10-23 — 按选定概念改为二次元浅色菜单

- 用户明确取消森林方向，并选定新生成的二次元游戏菜单示意图。面板改为 MMD STUDIO / 角色工坊，采用冷白、淡蓝紫、深蓝文字、菱形星标、渐变页眉与细线卡片；森林林徽和绿金主题移除，被否决的森林插画未加入项目。[选定的生成式概念与完整提示词](Design/2026-10-23-anime-ui/README.md)单独标注，角色及额外控件不充当引擎实拍。
- 用下划线显示当前页签，实心色显示目标范围和当前光照，淡紫底／蓝紫描边／勾选显示已应用风格与预览中舞台。方案按钮改为右对齐的小按钮，恢复入口保持独立；区分主操作与放入关卡。补齐浅色展开区、数字输入、细滚动条和可拖动的细分隔线，不注册全局编辑器样式。
- 原有十套角色预设、三套舞台、八套 LookDev 布光、临时预览与保存保护保持。UI 装饰由原生 Slate／矢量绘制，真实角色和灯光继续由引擎显示；本批未改灯光配方、shader、角色资产或项目全局设置。分发过滤器补收面板说明与本批实际截图。
- 本日最终 UE 5.8.3 Editor 构建通过；原生 Mode 2、既有 35 槽 MMD 样本的 `Ue5MMDTools.UI.PresetWorkflow` 最终通过，22.905 秒、0 失败／Error，保留23条既有灯光日志 Warning。重验预设应用／恢复、目标隔离、保存清理、舞台复用及八套环境参数；捕获五种真实面板状态并目检 960 宽窗口。[四张最终实际引擎截图、来源与限制](Screenshots/2026-10-23-anime-panel/README.md)。中间构建错误与第一轮实拍保留本地，以最终 build-final2／final-report 为准。
- 本轮不把概念角色／缩略图当作可用功能或画质目标已完成；未重测 Cook／Shipping、性能、交互式文件对话或完整 GI／反射，未将前轮兼容模式结果标成本轮重测。历史森林截图保留真实来源，当前界面以本条和[面板说明](TOOL_PANEL_GUIDE.md)为准。

## 2026-10-23 — 森林系二次元面板与 LookDev 环境对应

- 工具面板改为森林手帐主题，统一深绿、奶油字色、暖金提示、圆角卡片、原创可缩放矢量林徽与三步导航；不注册编辑器全局样式。预设按钮显示实际应用状态，明确右侧预览／关卡所选角色，长目标名省略并保留完整悬停提示。
- 舞台操作拆成「预览舞台／放入关卡」，前者在隔离世界生成真实舞台并使用原配灯光与后处理，后者才修改关卡。换角色保留环境；选择检查光照移除预览舞台并恢复中性台，避免两套灯光／后处理叠加。视口显示当前 LookDev，八套布光改为双列选择，完整关卡只留一个随当前状态变化的入口。
- 可见 HDRI 与 SkyLight 共用环境配方的 Cubemap、旋转和强度，修正黄金时刻沿用日间背景及固定 1000 倍背景强度；舞台兼容材质从实际预览世界生成灯光数据，原生路径继续消费当前场景光。舞台明确 Key／Fill／Rim 前向优先级为 1／0／0，避免透明等单主光通道争用。
- 预览世界允许 Lumen 物体跟踪，继续更新天空与反射捕获。检查台用 35° 镜头及按包围盒／视口比例计算的取景距离，舞台用场景生成器的默认机位，修正立柱遮挡；默认隐藏编辑器橙色选区边、灯泡与范围图标，操作按钮按需启用手柄。
- 本日最终 UE 5.8.3 Editor 构建通过。原生配置下使用既有 35 槽 MMD 样本、兼容配置下使用项目 Mannequin，`Ue5MMDTools.UI.PresetWorkflow` 均通过（各 1 项，0 断言失败；保留既有灯光日志 Warning）。覆盖前轮恢复／隔离／保存保护及新增八套灯光、天光／背景参数一致、舞台后处理互斥、前向主光优先级和环境保持。[四张最终实际引擎截图、来源与限制](Screenshots/2026-10-23-forest-panel/README.md)。
- 角色风格仍为临时预览，舞台可保存关卡；不自动旋转模型。未做性能、Cook／Shipping、交互式导入／烘焙、地图保存取消或完整 GI／反射像素对比。暖暖／终末地 shader 配方与用户维护的 Face 文件未改，旧截图不充当本轮证据。详见[面板用法](TOOL_PANEL_GUIDE.md)。

## 2026-10-22 — 简化工具面板并接入风格与场景预设

- 将长按钮列表整理为「角色与动作／风格预设／预设场景」三个页签；导入、动作、输出按步骤组织，MMD Standard 与旧 Aurora 资产操作收进高级选项。统一深色底、主次按钮和字号，视口工具栏中文化并移除无效测试入口。
- 风格主区提供终末地 V2、无限暖暖，更多风格提供八套兼容 DataAsset，自定义预设选择器支持现有 `MMDStageRenderPreset`。明确面板预览／关卡选中角色两种作用范围，支持关卡多选、一键应用与恢复，继续复用已有原生父材质／Profile 选择及安全回退；显示原生后端是否就绪。
- 三套动态舞台支持放入当前可编辑层级、原地切换与打开配套场景，复用带面板标签的舞台，保留其变换并保护其他舞台；尊重层级锁定与运行模式。八套光照分开提供预览与完整关卡入口，打开关卡前走 UE 未保存关卡提示，日常页移除批量重建。
- 修复基础预览场景缺少天空／反射捕获更新导致的黑色预览；通过 `FPreviewScene::UpdateCaptureContents` 随预览 Tick 更新，保持原曝光、灯光配方和 shader 不变。
- 本日 UE 5.8.3 Editor 构建通过；最终源码在默认兼容与原生 Mode 2 两种配置的 `Ue5MMDTools.UI.PresetWorkflow` 均通过，验证十套预设实际应用、原材质恢复、目标隔离、多选、源网格保护及舞台复用。报告仅有既有预览灯光日志 Warning，0 断言失败；首轮新测试未被 UBT 文件缓存收录，重新收集构建后才计入有效测试。[最终三张实际面板截图与验证边界](Screenshots/2026-10-22-tool-panel/README.md)。
- 角色风格沿用现有临时 MID／恢复记录；保存关卡前恢复原覆盖，保存完成后重新应用预览，关闭面板恢复其持有的关卡角色预设，并验证保存准备／恢复及关闭清理。风格只作用于本次会话，重载后需再次应用，不伪称已持久保存到角色资产；舞台可保存关卡。未重测导入／烘焙文件对话、地图保存取消、旧 Aurora 资产保存、Cook／Shipping 或性能。详见[面板用法](TOOL_PANEL_GUIDE.md)。

## 2026-10-19 — 暖暖画质打磨：实际GGX、连续柔肤法线与灯光隔离

- 修正首轮原生暖暖的实现错误：常量Toon高光色带会压平镜面分布，不能称保留真实GGX。暖暖逐灯改为直接计算GGX／Smith／Fresnel、面积光能量归一化与正确LTC积分；皮肤宽窄双瓣、粗糙布料与Charlie柔光、发丝染色及眼睛反射重新调校。中间过度油亮的一轮未作为最终结果。
- 新增独立暖暖几何入口，复用共享头框架／投射覆盖，传连续几何法线而非终末地阈值受光分区；默认完整头部代理减轻鼻梁硬块与低面数法线断层，附层保留源RGB和透明度。它不是空间SSS，不要求模型配套UV或阴影图。
- 预设新增可选光源角、灯光镜面与樱庭天空覆盖，默认开关关闭，暖暖单独启用；退出后恢复进入前的实际源角，避免影响终末地。原位暖暖→终末地测试覆盖自定义1.7°、镜面和天空色／强度恢复。共享BSDF路由与终末地配方未改，新增几何文件纳入完整性／发行必需清单；协议15、Graph7／payload5／FaceData5不变。
- 最终Editor构建、六父材质真实SM6编译通过，十三个自有包更新，重复生成0写入；五轮最终实拍91图／401次槽检查／0失败，包含35／39槽两模型、四类灯遮挡、GI／反射复拍、动作第2秒、终末地回归和切换恢复。GI与头发反射差超过三倍噪声，皮肤间接镜面仍未确认。516项保护文件保持，终末地BSDF逐字节相同，受检角色ROI对17时基线MAE约0～.006，整图有背景阴影噪声。[六张实际引擎前后对照与来源](Screenshots/2026-10-19-infinity-nikki-polish/README.md)，旧图明确保留17时日期，新图捕获于19时。
- 视觉仍待用户验收：原作空间SSS、预积分皮肤LUT、OIT、ShellFur、宝石折射与衣料微细节未实现，鼻影附层仍可能有局部色差。本轮没有修改安装引擎或用户Face shader，也未重测完整BuildPlugin／Cooked／Shipping、发行宿主或性能。

## 2026-10-19 — 暖暖独立原生预设与共享后端风格隔离

- 将暖暖迁移到Substrate FrontMaterial／原生packed材质缓冲与逐灯BSDF；新增六父材质、六类Profile并迁移自有预设，旧三份Unlit材质保留为兼容回退。独立响应包含连续Burley漫反射、局部柔肤、Charlie布料柔光及几何双瓣发丝高光，复用原生阴影、GI和反射，不读取LightDataRT或终末地RD／RS与肤色配方。
- 共享后端新增风格标记与缓存键隔离，升至`mmd-native-bsdf-v15-style-profiles`／Cooked协议15；Graph7／终末地布局42／payload5／FaceData5保持。完整性清单、协议反射的CPU与USF标记及发行检查同步更新。终末地八个既有着色函数、配方数据与资产保持；未运行终末地生成器，用户Face shader与既有未提交工作保留。
- 原生生成器只写十三个自有包并校验归属、图合同和真实SM6编译，重复生成0写入。探针支持暖暖独立父材质及风格标记；发现SceneCapture默认关闭Lumen后，修正显式Lumen测试的GI／反射覆盖，补充同条件复拍噪声。原默认终末地测试设置不变，一键暖暖脚本启用该显式测试。
- 最终UE 5.8.3 Editor构建与六父材质编译通过，shader数21／40／29／21／40／29。七轮有效实拍171图／506次槽检查／0失败，实际Editor协议15；覆盖35／39槽两模型、四类灯遮挡、同预设Mode0、Lumen GI／头发反射及终末地8图回归。GI和头发反射的角色ROI变化超过三倍复拍噪声；皮肤反射与AO差异未过门槛，不计效果通过。516项保护文件无变化。[五张实际引擎截图、来源与结果](Screenshots/2026-10-19-infinity-nikki-native/README.md)均捕获于本日。首轮协议标记遗漏导致的整体验证失败与未显式启用捕获Lumen的尝试单独保留。
- 本轮完成架构迁移及预设隔离，视觉仍未验收；鼻梁暗边、源附层色差及眼睛层次继续存在，没有真实空间SSS、原作预积分皮肤LUT、OIT、ShellFur或宝石体折射。没有同条件v14 GPU基线，不宣称终末地逐像素相同。未重跑完整BuildPlugin／Cooked／Shipping、干净宿主或性能，旧协议库需要重新Cook。

## 2026-10-19 — 更正渲染架构入口并清理过时文档

- 按当前源码确认终末地 V2 已具备 BasePass／Substrate packed 材质数据、延迟逐灯 BSDF、原生阴影和 GI／反射合成；透明 Skin／附脸层另走 Surface Forward inline。旧父目录 AGENTS 将所有材质描述成 Unlit／LightDataRT 的摘要错误，已替换，并同步本项目 AGENTS 与仓库 README。
- 新增文档总入口与当前架构；删除无对应源码的 `ANIME_RENDERING_GUIDE.md`，重写原生后端、终末地总览、两份旧接手入口及旧阴影 RT 说明，移除层叠的旧“当前／下一步”、Version3、单级阴影布局和旧工作区指令。Reference 使用说明明确限定兼容范围，二期／路线图／研究审计标明历史快照，日期截图和研究证据保留。
- 更正暖暖实验状态：从 SilverCity Reference 复制的三材质仍为 Unlit，原生父材质字段为空，尚未复用现有后端，视觉未获用户验收。已有24图及编译结果只证明其功能，不再作为效果完成依据。后续原生风格应复用或扩展已有后端。
- 本批仅改文档、AGENTS 和发行文档列表，未改渲染代码、材质资产或截图；146处本地链接、发行文档条目、源码锚点及差异检查通过，516项既有资产／Face shader与暖暖源码、资产和归档原图哈希保持。不把2026-10-16 GPU／Cook／BuildOnly记录冒充本日重测。

## 2026-10-19 — 无限暖暖方向：配置解包与柔光衣装预设

- REA 完成客户端 PE 身份核验后，使用 CUE4Parse 的 InfinityNikki 专用格式适配挂载 196/197 个容器，解出最新补丁六份 UE 配置。记录来源、节名、行号与 SHA-256，确认 SSS、预积分皮肤漫反射、Windows OIT 及 Lumen 相关静态设置；不把静态配置当作运行时观测。材质属性缺少匹配 `.usmap`，原作 shader 逻辑与精确 BRDF／参数未恢复；不分发游戏源码、资源、密钥或完整配置。
- 新增“无限暖暖 · 柔光衣装”预设、三种混合父材质、独立 Character shader 与原创柔肤／纤维响应。采用 Burley 连续漫反射、几何柔肤、Charlie 布料柔光及既有各向异性头发；默认关闭描边和配套细节贴图强度，保留源底色与透明语义，缺少头框架时退回通用几何法线。没有修改用户 Face shader、旧预设、工程全局 CVar 或安装引擎。
- 独立生成 commandlet 只写四个自有包，检查归属、签名、44 输入及共享节点；新增一键构建／生成／实拍脚本。指定预设的实拍入口在旧生成流程前返回，只读加载并使用瞬态副本；实际源槽检查替代独立入口对固定槽名的假设，原有固定夹具检查保持。可选择已有导入样本，只读复用八秒动作缓存。
- 本批 UE 5.8.3 Editor 构建通过；D3D12 SM6 三父材质真实编译为 21／40／37 shaders，最终重复生成写入 0 包。35／39 槽位两模型共24图通过，GPU 灯光、环境／全灯关闭、角色／透明度／Masked切换与恢复、动画物理及原材质恢复通过；516项既有资产与 Face shader 哈希保持。[四张实际引擎截图、配置及验证来源](Screenshots/2026-10-19-infinity-nikki/README.md)捕获于2026-10-19。早期固定夹具误判及第0秒物理测试失败单独记录，未计入最终通过。
- 当前是原创风格近似：尚未实现真正空间 SSS、原作预积分皮肤 LUT、OIT、ShellFur、宝石体折射及完整角色 Lumen 漫反射。离屏实拍无主视图，自定义场景阴影相机基无效，本批不宣称正常主视图遮挡已验收；作者假鼻影层仍可能有局部色差。未重测 Cook／Shipping、空白宿主发行或 GPU 性能。

## 2026-10-16 — v14：清理头发、脸面及透明附层的错误投影

- V2 预设新增角色 `ShadowCastStrength`，Hair=0，有效 Face 的 `FaceShadowSuppress=1`。使用自有 Masked 材质的 ShadowReplace 分支控制投射，仍接收原生场景阴影；原 Opaque 转 Masked 时主覆盖固定为 1，并修正描边 alpha 语义。未激活后端／缺少新父材质参数时不转换，缺有效 Face 绑定不抑制脸面。
- V5 投射覆盖不再使用接收者前层深度筛选；接收者四 tap／深度门控与明暗阈值保持。最终取消全部自有 Toon Translucent 的强制硬遮罩投影，解决透明附层与脸部投影组合产生的鼻椭圆。caster 覆盖分离单独使用的 cast3 仍有椭圆，最终 cast4 才消失，不把单项改动冒称完整修复。
- 默认 Early-Z 仅在预深度裁剪时，转换后的共面 Masked 附层会漏过 BasePass alpha 裁剪、写出黑块。Backend14 仅在插件虚拟源码副本中让自有三输出 payload 的 Masked 再裁剪；严格锚点失败不发布映射，不改安装引擎或全局项目设置。协议升至 14、Graph7，layout42／payload5／FaceData5 保持；未新增 RT、GBuffer 字段、GI 或光响应公式。
- 最终 Editor8／generate17 通过：15 包、七父材质实际编译。cast4 共 27 图／156 槽／0 失败，52 项像素与控制检查通过；Mode0、atlas64 各 8 图／78 槽／0 失败，实际 Editor 协议14。鼻核心对同角 ShadowOff 逐像素一致；外部挡板仍产生原生遮挡，ShadowOff 策略／原 Opaque alpha0／重复整图一致，四张 Unlit 与 cast3 不变。48 项静态／CPU审计通过。过程中的失败与最终验证分别记录，不沿用先前版本结果。
- 参考 ArcSys 官方 GDC 美术取舍、公开 Star Rail 非官方复刻的角色投影策略和 Unity Toon 的美术控制思路；未搬运其实现或资产。新增[投影原理、实拍与维护入口](ENDFIELD_FACE_SHADOW_GUIDE.md)，[2026-10-16 实拍归档](Screenshots/2026-10-16-endfield-cast-clean/README.md)。2,381 项保护基线仅 8 个自有 V2 包有意变化，其余保持；既有用户工作保留。
- 最终 `EFCastClean16c` BuildOnly 的 Editor Development／Game Development／Shipping 三配置及必需文件／过滤检查通过；15 份冻结 Source／HLSL、15 个自有 V2 资产与工作区逐字节匹配。构建后只补录文档，代码和资产未再改变；[分发摘要](Screenshots/2026-10-16-endfield-cast-clean/distribution-summary.json)单列验证范围。
- Hair 和 Face 投射抑制作用于所有接收面，包含地面；没有新增简化刘海代理层。完整 Cook14、干净宿主渲染、Forward MSAA／A2C、光追阴影与独立多模型／动态 LOD 尚未验收。终末地完整画质继续迭代，本批只验收上述投影修正。

## 2026-10-16 — v13：受光照约束的局部皮肤泛红

- 在独立`TMMDEndfieldSkinResponse.ush`中增加微弱暖红过渡，仅改变本灯Skin漫反射。几何NoL与脸部阈值前连续角度分别求带状权重，再按有效覆盖混合；弱NoV权重不使用独立高光法线。原生SurfaceShadow深遮挡关闭新增响应，灯色与衰减仍由既有外层相乘，高光／GI继续原路径。主光、补光及旧聚簇入口均接入，不增加RT、GBuffer字段或空间散射pass。
- 新`RednessStrength/Width/AngularWidth/Tint`参数，结构默认强度0保留既有外观；V2预设起点为`.18/.22/.035/(1,.4,.30)`。schema42复用Skin Profile尾槽216／217，216点原创颜色LUT、RD.A和九个旧metadata不变。读取兼容41并关闭泛红，42新尾参数异常只关闭泛红，不把原LUT误当高光RS；缓存键纳入新六值。后端／Cooked协议13，Graph6／payload5／FaceData5保持。
- 最终Editor3／Game1构建、17项静态／CPU边界检查通过。`generate13`保存15包、七父材质真实编译通过；最终`redness3`34图／156槽，Mode0及启动atlas64各8图／78槽，均0失败、实际Editor协议13。像素与控制检查72项通过；侧光右颊开关MAE1.303，对同条件复拍噪声.202，RGB红升绿蓝降；满逆光未超过噪声，不计有效响应。原生遮挡下右颊亮度200.026→.069，泛红开关差异1.303→0，关闭阴影后恢复；零灯开关全图一致。记录[7张原始实拍与来源](Screenshots/2026-10-16-endfield-skin-redness/README.md)，只证明审核区域，不宣称完整逐像素阴影mask或原作画质达标。
- `EFSkinRedness16`独立BuildOnly的Editor Development／Game Development／Game Shipping及载荷检查通过，12份冻结Source／Shader与发行包字节一致；本轮未重测空白宿主角色渲染、完整Cook游戏、性能或身体皮肤。补光／Legacy新增项完成编译与静态核对，未分别做独立GPU画面验证。2381项保护中2379项不变，仅自有V2预设和OffsetLinear更新，用户27项资产与11项未跟踪文件、安装引擎、项目配置和用户Face shader保持。当前为原创风格化局部外观近似，没有厚度透射或邻域扩散，不声称复现原作完整SSS。

## 2026-10-16 — v12：皮肤暗部颜色 LUT 与脸部视角响应

- 根据已核对的客户端 Skin／Face 路径和公开复刻源码，补齐暗部颜色查表与视角染色。客户端 LUT 仅留本机参考，发行使用原创的三档吸收调色配方，按编码 RGB 查表并在线性空间插值；只替换逐灯暗部颜色，不把整张底图统一染色。主光、原生遮挡、高光独立法线与 GI 合成沿用现有入口，没有新增皮肤 RT、GBuffer 附件或后处理 pass。
- 新增 `CharacterSkinLighting` 控制 LUT 权重、身体／脸部视角尺度、染色及脸部角度柔化。V2 默认启用该响应，关闭上一批两组静态肤色修正，旧参数仍可选用。6³ 共216色存于 Skin 原未启用的 RS RGB 行，RD.A 保持；schema41 参数使用 Diffuse.A 的独立平台，Hair／Cloth 行保持。缓存签名包含参数和配方，避免不同预设互相改写瞬态 Profile。
- 后端与 Cooked 协议升12；Graph6、payload5、FaceData5、头框架1保持。真正的空间 SSS、厚度透射和原作 RefineMask 尚未接入；当前脸部 NoV 稳定处理是利用现有头框架与覆盖的通用近似，不能称为逐像素原版复刻。分辨率须在应用预设前设置为至少256，不支持已有 tile／cube Profile 运行中直接降 atlas 分辨率。
- 最终Editor3／Game1运行时构建通过。`generate12b`15包／七父材质真实编译（21／40／29／21／40／29／40 shaders）；`response3`47图／195槽、Mode0与启动atlas64回退各8图／78槽，均0失败，实际Editor协议12。外部像素分析55项检查通过，主灯归零的开关全图RGB一致；逆光肤色变化高于同条件复拍噪声，对照白衣等区域在噪声容差内，不声称整图无时序差异。7个Skin、5个脸部绑定及源透明度、39槽参数／Profile／父材质恢复保持。[7张原始实拍与来源](Screenshots/2026-10-16-endfield-skin-response/README.md)记录实际效果及限制；鼻梁／分区硬边仍在，`.025`柔化仅作对照未改默认。
- 首轮`generate12`因Legacy高光调用遗漏第五参数，在出图前失败；只补该调用点读取布局标志，未改冻结的皮肤公式。`response1`46图有一项探针恢复失败：距离场阴影setter会按当前能力裁掉原属性位；改为精确恢复快照并标脏后，`response2`46图0失败。最终`response3`增加逆光OFF复拍，未放宽噪声判断。历史失败日志和原图保留Saved。
- `EFSkinResponse16c`独立BuildOnly三配置及文件检查通过，14份冻结Source／Shader在工作区与发行包逐字节一致；中间一次与本地UBT同时启动的分发重试因互斥锁退出，不是SDK缺失。v12空白宿主、发行角色绘制、完整Cook／Shipping游戏及性能未重测，不能沿用v11或v8结果。2381项保护中2379项不变，仅自有V2预设及OffsetLinear包更新；用户27项资产、10张旧PNG、Mobile文档、Face shader、安装引擎和项目配置保持。身体Skin／RefineMask／真正空间SSS与完整终末地画质仍未验收。

## 2026-10-16 — Graph6：独立皮肤／脸部材质与肤色修正

- 新增 Face Opaque／Masked／Translucent 三个父材质，保留 Skin 角色及原生后端 v11／protocol11／payload5。共享与 Face 六个 Toon 父材质均经 `TMMDEndfieldSkinMaterial.ush` 的 struct 成员函数准备实际 BaseColor、Roughness 和 Specular，材质图升 Graph6，生成白名单15包／七父材质。源贴图、BaseColor 参数与 alpha 不改写，不通过曝光或自发光补肤色。
- `CharacterSkinSurface` 与 `CharacterFaceSkinSurface` 分开设置线性乘色、权重、反射率倍率、饱和度、粗糙度与高光。身体与脸部分别从源 RGB 生成，按逐像素 V5 有效覆盖混合，附脸鼻影层继承同组参数，避免整槽染色和重复相乘。脸部中档起点 scale `.85`、tint `(1,.84,.76)`、strength `.70`、saturation `1.10`；roughness `.742`／specular `.454`。这属于本插件美术参数，未声称提取到原作 SkinLUT。
- 肤色覆盖独立于 SDF 阈值开关。只读审查发现旧缓存真失效时仅关 Direction、仍留 Version5，新增肤色可能继续采旧图；头部子系统现对 Payload 或 FaceSkin 任一启用的路径校验绑定，真失效清 Version0，有效恢复 Version5，肤色-only 不自动开启 Direction。探针增加 Data 移除／宿主名错／宿主纹理错及恢复、手动关闭和源参数恢复的35条逐槽观测，旧 payload 失效检查同步要求版本清零。
- 首轮 `skin1` 44张实拍与 CPU 检查通过后发现上述遗漏，修复后 `editor2`／`game2` 重建通过；最终 `skin2` 44图／195次槽检查、`mode0b` 8图／78次，均0失败。肤色15图包含三档、GI+天空+反射组合关闭、高光关闭、主光半／倍强度、Direction关闭及复拍。外部像素分析确认脸部响应、非目标衣物／翅膀／头发／背景在复拍容差内，39源槽参数／Profile／父材质恢复，主脸三槽及透明附层两槽原 opacity `1/1/1/.45/.001` 保持。CPU及少量图像对照不冒充全部GPU内核验证。
- [原始实拍与来源](Screenshots/2026-10-16-endfield-skin/README.md)归档6张原 PNG；[使用与维护](ENDFIELD_SKIN_MATERIAL_GUIDE.md)说明默认值、绑定、GI及失效回退。安装引擎 shader、用户 Face shader 和原有未提交工作保持；2,378项保护中2,373项不变，仅五个自有 V2 包更新，另新增三个 Face 包。插件过滤器显式增加脸部／皮肤说明与两批截图目录，不提交 Saved、构建产物或测试角色。
- `EFSkin16` 独立 BuildPlugin 的 Editor Development／Game Development／Shipping及文件过滤通过；移走私有 CustomOutput cpp 的空白宿主七父材质真实编译为30／54／48／40／30／54／48 shaders，协议11、0失败。七份冻结源码在发行包中逐字节相同；[分发来源](Screenshots/2026-10-16-endfield-skin/distribution-sources.json)。没有在空白宿主绘制角色，未重跑新 Cook／Shipping 游戏画面。本轮未实现厚度透射、真正 SSS 或 SkinLUT；本模型 `body01` 仍为 Generic，脸部实拍不代替身体 Skin 美术验收。极侧光鼻梁硬边、完整头发与眼睛等继续迭代。

## 2026-10-16 — v11：头部投影角阈值、透明附脸层与鼻斑排查

- V4几何方向场升级V5左右角阈值图：从头骨、眼骨与头附近Skin拟合共享框架，保存头骨局部中心／半径／签名，运行时使用同一标定跟随。摆脱全身翅膀／描边包围盒与UV0重叠；使用过程化坐标，原UV0和附加UV不改，不实际增加UV2／3／4。每Skin槽独立frontmost投影，RGBA分别为左右截止角、前层深度和覆盖；四tap逐点深度校验后插值。自动图是可编辑R/G的几何底图，不冒称原作手绘或真实遮挡距离场。
- payload5以16bit值、1bit类型和7bit权重携带阈值／方向，32bit旋转保持；Skin主方向光比较当前头空间角度，附加灯保留几何响应，高光／GI使用独立法线。有效外脸退出身体view tint，减少鼻侧额外压灰。旧V4自动缓存关闭并需重烘。共享头框架、EditorPreview支持、同帧新MID和原位Data变化的重绑／禁用检查一并修复。
- 对照确认残留鼻斑主要来自两层作者反向法线的半透明假鼻影壳，不能只靠改主脸SDF或关刘海投影处理。新增通用附脸关联：验证头权重、几何朝向、真实`.03R`贴合、顶点／投影面积及所有现有LOD；未分类层需与宿主共底图。通过的透明层复用宿主图，保留原RGB和连续alpha，高光／GI用头部球面代理。生产无模型名／槽号特判，腮红等未达标准的层安全拒绝。
- 原生后端升为`endfield-native-bsdf-v11-forward-face`／Cooked协议11／Graph5。不透明继续BasePass packed写入及延迟逐灯读取；透明附脸层在原有Substrate Surface Forward绘制内填inline载荷，原生GetShadowTerms后捕获当前灯，局部灯归一化并刷新自有BSDF Context。仅修改工程shader副本，不新增GBuffer RT、脸部拍摄或角色绘制；默认保留原生投影。透明Forward仍只提供选定方向光及局部灯，GI不等同于不透明Lumen。
- 首轮`overlay11`的42图／156槽CPU检查虽0失败，外部像素诊断明确判GPU回归：主脸全红且阈值不响应，透明鼻壳则有效。原因是误用`!SUBSTRATE_INLINE_SHADING`，该宏在所有BasePass均为1；换为`SUBSTRATE_OPAQUE_DEFERRED`并重编。失败证据与重试分开记录，不以exit0或绑定数替代GPU检查。详见[本批原图和验证归档](Screenshots/2026-10-16-endfield-face/README.md)、[原理与维护](ENDFIELD_FACE_V5_GUIDE.md)。
- 最终`generate11b`完成12包／四父材质编译；`final11`42图／156槽、`final0`8图／78槽、`final-lights11`11图／78槽，共61图／312槽／0失败，实际GlobalShader协议11。外部像素检查通过主脸packed和透明inline绿红负对照、始终暗／亮阈值及after5四张Unlit逐像素一致；三份主图复用至5槽，鼻壳各182顶点／100%面积通过，原opacity .45／.001保持。CPU覆盖移除／恢复Data、版本降级、同帧新MID、原位宿主名／纹理失配和手动禁用保持。归档9张实际原图／源数据导出及来源摘要。四类灯测试仍报VSM Non-Nanite Marking Job Queue overflow，未作性能验收；2,378项保护中2,373不变，仅5个自有V2包有意更新。
- 本轮Editor／Game最终C++构建通过；完整v11 Cook／BuildPlugin与性能未重测，不沿用v8结果。无投影时鼻壳仍有轻微色差，原生鼻／发影保留，极侧光鼻梁硬边与半脸分界尚待美术收敛。刚性头部／组件变换与参考姿势检查不代表独立Morph、下颌、非均匀缩放或动态LOD已通过。用户Face shader、安装引擎、配置及既有未提交资产保持；完整终末地复刻继续，Skin LUT、独立Hair高光法线、双波瓣、眼睛、深度Rim及后处理仍未完成验收。

## 2026-10-15 — v9：双层暗部、二维RS与主辅光分工

- 修正“接入原生光照但体积仍弱”的具体简化：Cloth/Hair恢复RD(NoF)、双层暗部和背光坐标；Skin增加参考视角染色，Cloth/Skin主光高光恢复日间观察方向偏置。AO无材质载荷时明确取1，皮肤LUT仍未接入。
- 原固定V高光切片改成真实Cloth04/Hair09的32×8二维重采样，使用现有Profile RGB槽，不新增RT；四点Load避免跨行串色，RD.A仍独立连续保存。缓存算法3覆盖尺寸与数据，atlas低于256整份副本恢复原曲线/Mode0并提示。低分辨率不冒充完整二维数据，增量内存/采样成本未测。
- 使用当前View已绑定的ForwardLightStruct识别主平行光，完整NPR暗底只由主光提供，附加灯使用无暗底Lambert与原生阴影。Generic的连续ramp修复NoL约.1即封顶；Hair高光独立柱面化。传统聚簇局部灯接口同步，矩形灯高光保留UE GGX/LTC兜底。同向平行光可能同时匹配，未增加跨帧缓存；原生GI/反射合成位置不变。
- 二维RGB布局变更同步升级后端/Cooked协议至9，Skin payload仍v4。Editor build3、Game game-build2和generate9b的12包/四材质编译通过；volume9b实拍34图/156槽，低分辨率Mode2/Mode0各8图/78槽，合计50图/312槽/0失败。四类灯原生遮挡及GI/高光开关已出图；新旧Unlit对照逐像素一致。原图、来源、失败重试与限制见[本批归档](Screenshots/2026-10-15-endfield-volume/README.md)。
- 保护范围2,378项中2,375保持，仅三个自有V2包有意变化；用户Face、安装引擎、Config及既有未提交工作未改。本批没有重跑v9完整Cook/BuildPlugin或fmt0聚簇GPU实拍；不沿用v8结果宣称新版本已发行验收。皮肤LUT、独立球面Hair高光法线、双波瓣、眼睛分层、Rim与完整后处理仍待完成，终末地画质尚未验收。

## 2026-10-15 — 公开复刻核对、v8 分发门控、底色描边与新角色验证

- 核查四个公开复刻仓库，固定 90 个源码／配置文件快照。MyZmdShaders `6507457` 与 Morgana `40c9229` 未发现明确源码许可证，congyu `2634c57` 为 MIT，blurfeng UE 工程 `c5be997` 为 GPL-3.0；没有将这些仓库的代码、模型或贴图直接搬入发行包。源码核对确认各方案都有范围与依赖限制，不能把展示视频或单个 shader 当作完整复刻。新增[流程与来源审计](ENDFIELD_REPRODUCTION_REFERENCE_AUDIT.md)，按材质、逐灯、单次屏幕效果、几何分层和后处理继续对应本插件架构；完整十项目标不变。
- 原生后端推进到 v8：生成副本写入协议 8，专用 GlobalShader 从实际编译参数反射记录协议，并通过 `LAYOUT_FIELD` 保存。Cooked 启动在 `OnPostEngineInit` 检查已加载 shader 的序列化协议后才允许 Profile 标记；同 v8 普通 Cook 应记录 0，启动参数不能单独授权。模块编译协议代替启动时读取私有 CustomOutput C++ 文件，支持移除该源码后的独立宿主验证。该字段只说明一份 GlobalShader 的编译来源，不代表全部材质内核或 GPU 已验证；完全缺少新增 shader 的旧 Cook 可能被 UE 提前拒绝，必须重新 Cook。引擎版本仍限定 UE 5.8.3 CL58210709，安装引擎文件不写入。
- 新增专用 `M_MMD_EndfieldV2_Outline`：从当前槽底图与 BaseColor 派生边线颜色，按部位控制亮度、饱和度；复用 PMX 边线开关、EdgeSize、顶点 EdgeScale、EdgeColor.A、骨骼 Overlay／WPO 和恢复链路。遮罩／透明槽读取表面 alpha 覆盖，避免透明区域留下实心边，Opacity 只乘一次。保留白图／白色兜底，旧预设未配置新父材质时保持原行为，不覆盖用户修改中的旧 Outline。生成白名单增至 12 个自有资产，四份父材质均参与真实 shader map 编译。
- 探针新增 `-SampleManifest` 严格指定 Saved 导入样本，失败不回退旧角色；`-PoseTime=-1` 强制参考姿势；`-FitSampleCamera` 让 full 机位按当前模型包围球取安全距离。换用仓库已有 YYB Hatsune Miku 16th 带翼款，导入 610,819 顶点、997,023 三角形、39 材质、550 骨骼、71 Morph，角色资产仅放 Saved。通用词表补 `clothes`，`clothes01..07` 七槽正确进入 Cloth；全模型 Cloth 共 14 槽。body、耳机和 wing 保留 Generic，不凭名称判定金属，本模型未覆盖 Metal 分路。
- 最终 Editor `build4`、Game `game-build2` 通过；`generate1` 完成自有资产生成与编译。旧 Librarian 样本 `outline2` 为 24 图／70 次槽检查、0 失败。新 16th 样本 `yyb16-final2` 为 24 图／78 次槽检查、0 失败，`yyb16-final0` 为 8 图／78 次槽检查、0 失败；八个共有机位的相机位置与 FOV、环境设置记录全部一致。Mode0 是同一 V2 材质中的原生 Toon 对照，不是旧 Unlit。归档五张[2026-10-15 角色原图及来源](Screenshots/2026-10-15-endfield-distribution/README.md)和两张Cooked诊断原图，PNG原字节不改；报告、输入PMX、清单与原图SHA256随归档记录。
- 独立 `BuildPlugin` 暴露此前被间接 include 掩盖的依赖，已对9个文件补最小头文件声明／包含，未改对应算法。`EF8e` 的Editor Development、Game Development、Shipping和发行文件检查通过；过滤测试角色／动作，收录Bullet头/四库、文档和脚本，声明当前仅Win64。修正空RHI格式覆写后，SM6空白宿主移出私有CustomOutput cpp仍实际编译四父材质30/54/48/40 shaders，协议8、0错误；不将AdapterOnly称为模型绘制或额外C++消费者工程验证。详见[插件分发验证](ENDFIELD_PLUGIN_DISTRIBUTION.md)。
- `package-v8b`与`package-vanilla-v8`均完成完整SM6-only Cook/Stage/Pak/Archive，实际程序SHA相同。正Cook在运行时读协议8；普通Cook即使请求Mode2仍协议0、禁止标记、0重绑并成功回退原生。正Cook正常响应与Skin packed开/关绿红实拍通过，12/12 Profile、2/2 Skin，外部像素检查仅证指定路径，CPU报告GPU字段保持false；[Cooked来源](Screenshots/2026-10-15-endfield-distribution/COOKED_VALIDATION.md)。带RenderDoc自动附加的两次首帧失败留档，其中RHIThread栈首为renderdoc.dll；仅CLI禁用捕获插件后正常/两诊断/普通Cook四次成功，用户Config不改，不宣称一般稳定性已验收。13个工具测试包与清单移回Saved，不提交测试Content。
- 最后以修正后的完整脚本重跑`EF8f`，三配置BuildPlugin、文件过滤、私有cpp缺失宿主、四父材质编译和协议严格检查全部通过；[最终报告来源](Screenshots/2026-10-15-endfield-distribution/distribution-sources.json)。源码、shader和资源未因文档整理再次变更，没有扩大为全角色或一般稳定性验收。
- 2,378 项保护基线中仅两个自有 V2 包按计划变化，其余 2,376 项不变，意外变化为 0；新 Outline 为另加的自有资产。保留既有用户工作，不提交 Saved、构建产物或测试角色。此次新角色只验证参考姿势，VMD 有 196 条不匹配轨道警告，导入数量不证明动画／Morph 已运行。白布和翅膀层次仍偏平，头发完整响应、皮肤 SSS、眼睛分层、深度 Rim、后处理与动态材质颜色同步仍待迭代。**运行检查和图片数量不代替终末地画质验收。**

## 2026-10-14 — 脸部独立方向、真实 RD／RS 与材质响应迭代

- 沿用用户认可的原生后端推进画质：图版本4、适配器v6新增专用材质CustomOutput和真实packed export/read。单Toon Skin的Mode2/adaptive fmt1把完整头空间漫反射方向及头部旋转传到逐灯BSDF；原生Normal独立用于高光/GI。复用Pattern24和预留anisotropy32，ProfileID/底色/粗糙度保持；单basis、24 bytes实际/请求预算、简化、格式、真实anisotropy及非中性UV均有门控。原生零anisotropy可跳过extra word，新通道实际会写／读此word，未测性能。
- 旧V3固定俯角阈值不是真正遮挡SDF，无法表示非连续亮区，也会污染共享高光法线。本轮V4改为完整头空间几何方向，保留UV0，按各texel分别解oct/离散镜像后插值；复杂冲突回退。新DirectionTexture/Version字段与旧阈值严格隔离，不覆盖旧SDF或用户纹理。重烘5槽共29,042有效texel，主脸15,748有效／15,555镜像／85冲突；noncontinuous统计仅作诊断，不再截断方向。方向场目前只随头骨刚性旋转，Morph/下颌修正待补。
- Skin/Hair/Cloth接完整256点客户端RD：alpha混明暗、RGB作chroma tint并保亮度；移除三档先量化，再与当前原生遮挡混合。保留无LUT影色派生、`.96` diffuse、`.04×specular` F0和GGX波瓣幅度；头发加入几何竖向切线主波瓣、水平投影edge fade，scalar代P.g。Skin代表样本禁用RS；Hair09/Cloth04真实RS暂取固定V=.5/.696相邻两行。各源字节与参数纳入缓存签名；Mode0/1恢复源曲线，Cook载体保持源RGB。Mode2明确拒绝UnifiedDiffuse=1，避免后段重复解释RD。
- Editor最终build4、Game最终game-build2通过；generate2只写11个允许包，实际3材质shader21/40/29且无fallback。fidelity2的45图/210槽、修正临时mask绑定后的fidelity3的26图/140槽均0失败；含多仰角、±35°组件旋转、三灯、平行/点/聚/矩形原生遮挡及GI。packed逐灯开/关诊断显示绿/红；V4GPU覆盖白/黑可见。关闭直射漫反射后方向开关的脸区均差.113/255、95%≤1，没有旧共享法线明显漂移，不声称逐像素无时序差。
- Mode0和后端关闭各8图/70槽通过；同新资产下脸/头发/衣料/全景均差.116/.089/.048/.005（0–255）。fmt0普通与聚簇各11图/70槽通过，仍无新脸部payload但共享RD/RS语义。新版与负对照合计109图/630槽0失败，图片数量不是画质验收。安装引擎shader、Config、用户Face及所有非本轮Content保持；2,378项保护基线中仅5个自有V2包有意变化，其余2,373不变。仅归档8张[实际原图与来源](Screenshots/2026-10-14-endfield-fidelity/README.md)及数据流SVG，不提交Saved、构建或测试角色。原用户/Claude资产与Mobile文档保留。
- 冷编译/探针失败留档：generate1主动停止补Legacy响应；fidelity1将新增C++签名路径误作shader路径，出图前终止，后续按插件物理源码路径校验修复。fidelity2临时mask材质受生产路径门控而未绑定V4，不能用该图证明采样；fidelity3已显式绑定诊断并重跑，没有修改生产门控来放宽检查。
- **限制**：这是有实际改善的开发迭代，侧光鼻/脸颊硬条块减少，仍不是最终终末地验收。没有关闭整角色普通投影；原RT后台开销仍在。本轮未重新Cook/验证发行包，不能沿用v4结果。完整二维RS/Skin LUT、头发独立高光法线与第二波瓣/体积、眼部Matcap分层、真实深度rim/底色描边、后处理及Morph继续按既定十项清单推进。

## 2026-10-14 — 原生着色入门图解与维护说明

- 新增[入门与维护指南](ENDFIELD_NATIVE_RENDERING_GUIDE.md)，用三版方案职责图、同材质直射／间接流程图和两张既有打包实拍，解释为什么接管光照方程、哪些原生数据仍由 UE 计算，以及改明暗／高光、GI、脸部数据、Profile、引擎适配和旧 RT 的具体文件入口。示意图为可维护 SVG；实拍沿用 2026-10-14 的原始归档，不生成目标效果图。
- 明确新后端不依赖旧阴影／灯光 RT，但旧系统仍在后台提交四级阴影深度 pass 与 RT 更新；尚未按材质需求停用或测得性能收益。原生 ID／GBuffer 格式保持，独立高光法线及正式 face payload 仍待补齐。
- 补充时序说明：逐灯入口直接使用当前光照 pass 的参数，不新增 RT 跨帧等待；Lumen 历史累积、VSM 有效缓存和原有线程流水线仍保留，不能声称所有结果均每帧从零重算。
- 增加管线位置图，标注 A 材质 BasePass、B RenderLights 内逐灯响应、C DiffuseIndirectComposite、D 可选 ReflectionEnvironment 的具体函数和计算边界；核对本机 UE 的早／晚 GI 调度，说明异步计算及现有 pass 内嵌入口，不把所有 GI 合成误画成固定串行顺序。
- 本批只新增图文与交付记录，没有重新运行 UE 或修改着色逻辑；沿用同日已完成的编译／Editor／Cook／打包验证。检查本地文档与源码链接、SVG 渲染和截图来源，提交范围包含终末地实现及必要承接依赖；既有旧舞台资产和 Mobile 文档保留在工作区，不上传 Saved／构建产物／测试角色。

## 2026-10-14 — 插件原生 BSDF 后端、阴影／GI 与实际发行验证

- 按用户授权实现类似自定义 ShadingModel 的插件入口：限定 UE5.8.3 / CL58210709，完整镜像 Private shader 到工程 Intermediate，通过目录映射适配五个入口；安装引擎源文件不写入。精确源 hash、锚点与版本保护，缓存签名覆盖原树、插件 ush 和最终适配源码，按签名原子发布。没有新增 ShadingModel ID 或修改原生材质缓冲布局，后端默认关闭。
- 自有 struct `.ush` 接逐灯光 BSDFContext、完整原生 ShadowTerms、AreaLight，以及50项灯光／阴影输入；补传统聚簇路径与 adaptive／传统 GI、独立反射最终合成入口。只对双签名 Endfield Profile 生效；模式及 GI 倍率写瞬态 Profile alpha，源 RGB 和资产保持，支持同一 Cook 运行时切换。模式0透传、1阴影诊断、2三档原型；正式独立高光法线尚未接通。
- Editor build8、Game game-build3 实际构建通过。r3–r8 各11图／70次槽检查，v4 r11 传统 GBuffer=0／聚簇开启另11图／70槽，全计77图／490槽通过；三种绘制材质 shader 为21／40／29，无默认／代理 fallback。VSM 下平行、点、聚光、矩形灯的 clear／blocked 遮挡均已实际出图。模式0对关闭后端间接脸视图平均RGB差0.0429（0–255），不称逐像素完全一致。
- r9 与关闭后端的 r10 在相同 VS／PS hash 处失败，核对为 Substrate tile VS 与传统聚簇 PS 语义不匹配；v4 仅改工程副本接口，r11 实跑通过。最初内存不足、移动宏条件／实验白名单和r2中断均保留原记录。首次 Cook 因编辑器资源过滤失败，第二次 Cook 成功后 Zen staging 记录404，最终命令行 SkipZenStore 的 package3 完整 Cook／Stage／Pak／Archive exit0；package4 将最新 Game 二进制重新 Stage，SHA256 与本地构建相同。
- 最终相同 Cook 的 final0/1/2/6/7 五次后台 D3D12 SM6 打包游戏均 exit0：12／12专属槽重绑并匹配控制，第120帧1280×720实拍、第160帧报告。阴影诊断、间接漫反射归零、间接镜面归零对模式2全图平均RGB差8.1818／7.5538／5.1399；同模式重复差0.4027。Cook来源加实际变化证明本批内核已消费运行时控制，CPU报告单独不宣称内核验证。首次game0第1帧0xc0000374无调用栈，原因未定位；同命令game0r与final0成功，保留失败，不宣称修复。
- 代表实际截图与来源见[本日归档](Screenshots/2026-10-14-endfield-native-backend/README.md)，机制见[后端说明](ENDFIELD_NATIVE_BACKEND.md)。全部安装引擎shader、原工程／插件Content、Config与用户Face共2,378项SHA256保持；13个专用测试包和manifest移到Saved备份，无前台窗口、无默认配置更改、未提交／推送。既有用户／Claude工作区修改保留。
- **限制**：这是原生后端完成，不是终末地画质验收；仍需正式逐像素face／SDF／独立高光法线payload，修SDF Version3侧向错误及自阴影策略，继续真实ramp、头发、眼睛、rim、描边与后处理。原生灯光剔除／早退仍生效，未接BRDF加权前的天空／capture辐射、非零独立SSR；固定私有接口不保证跨版本兼容。未验证CSM、移动端、Cook后的骨骼/Morph、SDF或透明发片，未测性能。

## 2026-10-13 — 自动 SDF 接通、ush 收敛与接触阴影修复

- 公共计算移入 `Core/TMMDEndfieldNative.ush` 的 struct 成员函数，一个 Custom 输出法线、PatternUV、脸部 mask 和可选投影覆盖率；材质图保留必要输入与原生 Toon。共享线性 offset gradient 随插件保存，避免每模型创建 Profile 和堆叠连线。图指纹纳入 ush 源码、额外输出与纹理配置。
- SDF 改成三角形 UV 栅格化；头部基与运行时对齐，R/G 独立左右角阈值。Version3 仅对几何镜像、阈值互换和侧向一致的共 UV 标记 B，运行时按实际几何侧解码而不翻 UV；复杂冲突 A=0 回退。修正 RGBA/BGRA 交换、角度范围及完整纹理包路径，纹理线性无损、无 mip。
- 同步/异步 PMX 导入完成后自动烘焙并将按槽数据保存在网格 AssetUserData；应用预设时自动绑定，分类切换与恢复支持 native/旧回退。新增 `MMDEndfieldBindSdf` 供已有网格生成或只读校验。派生纹理具有版本标记，同名非工具资产采用新名称保留；重烘无覆盖会清掉旧缓存。
- 按用户要求排查自阴影：同姿态对照确认鼻灰点来自接触阴影。V2 默认关闭角色接触阴影，保留普通投影与外部遮挡，恢复材质时恢复原开关。保留 masked ShadowPassSwitch 的脸面投影抑制选项，默认 0；启用会同时影响脸面对身体/场景的投影，不是仅关闭自身接收。
- UE5.8.3 后台构建最终 `build13` 通过；`generate4` 白名单写入 11 个包。p17 重新保存 Version3 夹具：29 图、140 次槽检查、0 失败；5 槽共 29,472 个有效 texel。主脸槽 15,777 有效、15,510 镜像、56 冲突；GPU mask 已自行看图。p18 在 Substrate=0 独立回读保存夹具，12 图、105 次槽检查、0 失败，包含 SDF 绑定/解绑、角色切换与接触开关恢复。
- 最终 `verify3` 原生资产只读回读通过、写包列表为空；p19 在 Substrate=1 独立回读 Version3，14 图、140 次槽检查、0 失败，接触阴影恢复通过。实际 Cook/打包与更多模型尚未验证。
- 早期 p13/p14 的 Version2 镜像冲突遮罩过窄，已由 p17 修正；p16 保存已有夹具包时报部分加载错误，已改为先加载完整包再重烘，并由 p17 成功重跑。失败日志保留 Saved。渲染日志有 Non-Nanite VSM marking queue 溢出警告，尚需性能审查。
- 代表实拍和来源见[本批归档](Screenshots/2026-10-13-endfield-sdf-contact/README.md)。原有 598 项保护范围仅两个 Endfield shader 为本批有意修改，其余 596 项保持接手哈希；用户 Face、引擎和项目默认配置未改。未提交/推送，不归档 Saved、构建或测试角色资产。完整终末地目标仍未完成，真实 ramp/头发/眼睛/rim/描边/后处理继续保留在既定清单。

## 2026-10-13 — 重新核对 Claude 原会话，恢复完整终末地复刻范围

- 按用户要求读取本机 Claude Code 原会话，核对已定十项考虑清单；目标持续为本机真实终末地，自动 SDF 已获用户再次确认。修正交接与渲染文档，把原生 Toon 接入定位为基础设施，把球面法线 + 自动 SDF、真实 ramp、头发高光环、材质/眼部分路、深度 rim、底色驱动描边、打光与后处理恢复为完整实施范围。
- 只读核查当前源码：新 V2 没有消费 SDF/真实 ramp 或接深度 rim/眼部分层，旧烘焙工具也未完成自动绑定；不能宣称 SDF 已在当前 V2 出图中生效。不再因旧通用性约定排除用户批准的自动派生 SDF；仍保留单 base_color 兜底。
- 本批仅修正文档与任务范围，未修改 shader/材质/引擎/配置、未运行 UE、无新截图、未提交/推送；原会话提取和只读审查材料保留 Saved，不归档原始私人会话。

## 2026-10-13 — 终末地 V2 原生 Toon 接入与灰模修复（画质未验收）

- 定位灰模为 UE5.8 `PostEditChange(None)` 没有主动编译绘制 shader；新增显式预编译并恢复 success/finalized/shader_count 严格检查。修复探针多实验逗号解析，新增保存预设、渲染代理和角色切换/恢复验证。
- 新增 `MMDEndfieldToonPresets` 生成器，白名单保存三种原生 Toon 父材质、六个共享 Profile 与独立 `DA_Render_EndfieldV2`，全部 Profile 禁用 offset/hatching 贴图；球面法线默认关闭并仅影响有效头部范围。半透明接 Coverage Weight 与每像素前向光照。没有改引擎、用户 Face、旧 shader 或项目默认 Substrate 开关。
- 运行时按 Substrate 能力与新父材质选择原生/旧回退；MID 在复制源输入之前刷新 Profile。部位分类更改只重建仍由预设持有的那个槽，保留源快照和其他用户覆盖。新增字段缺省时，旧预设沿用原行为。
- UE5.8.3 / CL58210709 后台真实构建、十资产保存与最终 `verify2` 回读通过，三材质绘制 shader 为 21/40/29；回读没有写包。`p12` 原生 53 图 / 0 失败、`p11` 关闭 Substrate 回退 9 图 / 0 失败，三组各35槽无默认材质/代理回退；角色 Profile/粗糙度切换、贴图保留、其他槽保留和恢复全部通过。两个旧静态检查器及 diff 空白检查通过。
- 归档[四张本日实际引擎图与来源](Screenshots/2026-10-13-endfield-native-v2/README.md)：原生全景/脸/发与未采用的 UnifiedDiffuse=1 过暗对照。默认采用 UnifiedDiffuse=0；原有598个 Content/shader/Config 文件与接手时哈希相同，未还原既有工作区改动，未提交/推送。
- **限制**：鼻部灰点、天使环、布料层次和后处理尚未达标；本机 Toon 节点不消费自定义 Tangent，移除无效控制。天空/自阴影/场景遮挡响应明确，GI 变化接近时序噪声，不能宣称完整 Lumen GI 验证；主视图、Cook、打包及移动端未验证。首次 `verify` 的曲线临时句柄误报与 `p9` 的代理输出未初始化误报均保留原失败报告，修复后已重新验证；不把检查通过写成视觉验收。

## 2026-10-13 — 终末地预设接入真实引擎截图（旧 Unlit，已被用户否决）

- `MMDStagePresetsCommandlet.cpp` 新增只读开关 `-EndfieldCapture`：在既有七套预设与四套对比流程**之外**单开一条分支，加载 `/Ue5MMDTools/Stages/Presets/Endfield/DA_Render_Endfield` 与三套 `M_MMD_Endfield_*` 父材质，把它们并入原有 `CapturePreset(...)` 截图流程。**不改动** `Definitions[]`、`SourcePresetIndices`、`ReferenceFamilyFor` 与预设绑定校验，旧七套行为逐字不变（选独立分支而非追加条目，正是为了避开这些耦合）。
- 新增内容仅三处：`EndfieldCaptureDefinition` + 路径常量（匿名命名空间）、`EndfieldCaptureLoadBundle()`（只读加载并校验预设确实绑定新父材质）、`Main()` 内 4 段小改动（解析开关、编译等待队列并入新父材质、跳过旧循环与对比、单跑终末地捕获）。helper 一律带 `EndfieldCapture` 前缀以规避本模块 unity build 撞名史。
- 编译：`Result: Succeeded`（`Saved/EndfieldValidation/endfield_capture_build.log`，37.4s）。截图：12 张 PNG 全部产出且非空非黑，整组 `passed: true`。真实绑定已核对（`Hair01 → M_MMD_Endfield_Masked`、`Hair02 → M_MMD_Endfield_Opaque`），环境光响应 22.99 vs 全关 0.05，178 刚体 / 337 骨骼变化。归档[实拍截图与说明](Screenshots/2026-10-13-endfield-preset/README.md)。
- 回归：旧七套 + 四套对比 `-Screenshots` 实跑 **57/57 通过、11 组全过**（`Saved/EndfieldValidation/regress-seven-screenshots.json`）；`-Generate` 实跑 50/50。
- **限制**：本次 `-Generate` 会重写旧七套预设，其中 `SakuraTheater` 因共享 `References.Families[2]` 被终末地生成器改绑 `M_MMD_Endfield_*` 而一度失败，重跑 `-Generate` 后恢复（`DA_Render_Endfield.uasset` 前后逐字节一致，未被回归运行改动）。未修改 `Shaders/` 下任何 `.usf/.ush`，未改引擎文件，未提交/推送。

## 2026-10-12 — 终末地渲染重写与正式预设入库（未编译、未验收）

- 按用户要求复刻终末地人物渲染，**依据改用本机真实逆向数据**而非网上逐步复刻教程：`Saved/Phase2Reference/StaticProbe/CharacterShaderMetadata/` 的真实属性表（`HGRP/CharacterNPR` 256 项、`_Skin` 131、`_Hair` 115、`_Eye` 78）、`StaticProbe/EndfieldBytecodeSamples/` 反编译 HLSL，以及 `Tooling/EndfieldCharacterRendering-public-code/`（完整 URP 光照库 980 行）与 `Tooling/Endfield-MME-public-code/`。反编译 HLSL 的 DXC 重编译未通过，仅作结构参考，不称原版等价复刻。
- 新增 `Shaders/Core/TMMDEndfieldLighting.ush`（21 个成员函数）与 `Shaders/TMMDShader/TMMDEndfieldCharacter.usf`（64 个输出形参 / 57 个材质输入）。按真实做法实现：`sigmoidSharp` 硬阈值三段阴影取 min、脸部 SDF 方位角阈值（按光照侧镜像 U）、`GetEquirectTangent` 等距柱面切线各向异性、屏幕空间深度壳轮廓光、脸部球面法线高光、JGT 透散（默认关，与原版一致）。
- 两处有意不照抄参考工程：其 `DepthRim` 写作 `clamp(0.0, 5.0, x)`，HLSL 语义为 `clamp(x,min,max)`，该写法结果恒为 0，已按正确语义修正；场景深度改为材质侧显式 Texture 输入——引擎 `SceneTexturesStruct` 只在 translucent 基 pass 被 `#define` 重定向，opaque/masked 下直接调 `CalcSceneDepth` 无法编译。
- 新增脸部 SDF 自动烘焙（`Public/Editor/MMDEndfieldFaceSdfBaker.h`、对应 cpp、`-run=MMDEndfieldBakeSdf`）。从 LOD0 顶点法线/UV + 头部基烘出逐 texel 角度阈值，头部基优先取 `Head` 骨参考姿势、无骨骼退包围盒并在报告标注 `head_frame_source`，识别不到脸部 texel 时拒绝写空白图。用户确认"能自动化生成就没问题"，因此 SDF 成为可再生派生资产而非手绘配套贴图。
- 新增 `-run=MMDEndfieldPresets` 生成器（`MMDEndfieldPresetsCommandlet.cpp/.h`），从零构建 57 输入材质图，把三套父材质与预设**正式写入插件 Content**：`/Ue5MMDTools/Stages/Materials/Endfield/M_MMD_Endfield_{Opaque|Masked|Translucent}` 与 `/Ue5MMDTools/Stages/Presets/Endfield/DA_Render_Endfield`。与旧 `MMDEndfieldPhase2` 的区别是资产随插件分发、打开即可用，而非只留在 Saved 私有目录。写入范围严格限定四个白名单包。
- 通用性铁律保持：SDF/Ramp/场景深度均为可选输入并有开关（`UseSdfMap`/`UseRampMap`/`UseSceneDepthRim` 默认 0），未连接时分别回退半兰伯特硬化阴影、解析式两段 toon 曲线、几何菲涅耳轮廓，只连一张 base_color 仍可完整着色。`MMDToonLighting.ush`、`TMMDAnimeFace.usf`、`TMMDReferenceBRDF.ush` 等文件 SHA256 与冻结值一致，未修改；旧 Phase2 文件保留未删。
- 新增两个静态检查器（`Scripts/validate_endfield_shaders.py`、`Scripts/validate_endfield_sources.py`）与端到端脚本（`Scripts/Invoke-EndfieldPresets.ps1`）。检查器已捕获两个真实编译级错误：UE 自动采样器名为「输入名 + `Sampler`」（`light_data_texSampler`，写成 `_sampler` 会失败）；`UMaterialExpressionTextureObjectParameter::Texture` 是 `UTexture*` 而非 `UTexture2D*`。另做输入名/顺序逐一对照、白名单一致性、签名覆盖完整性检查。
- **限制（重要）**：沙箱为 Linux，UE 二进制为 Windows `.exe`（`Exec format error`，无 wine），**本批未编译、未运行、无截图**，全部结论仅来自静态检查——静态检查不证明可编译，更不证明画面达标。眼球分层（真实 `_EyeHighLight`/`_EyeScatteringColor`/视差）与 `EyeThrough`/`BrowOverlay`/`HairShadow`/描边未实现；参数取真实默认值，未针对插件 Miku 夹具调优。详细实现依据、取舍与未完成项见[终末地渲染记录](ENDFIELD_RENDERING.md)。
- 本批未修改引擎文件、未发布主 Content 资产、未运行旧全量 `MMDStagePresets -Generate`。仅提交源码、脚本与文档；不提交 Saved、构建产物与测试角色资产。另一个任务的 `MOBILE_MMD_EDITOR_ARCHITECTURE_TASKS.md` 不纳入本批提交。

## 2026-10-12 — 二期收尾与用户接手

- 更正规则修改范围：用户指的是本机 Codex 全局 `C:/Users/admin/.codex/AGENTS.md`，已撤销此前误改的 `MMD/AGENTS.md`，恢复项目原模型路由及截图归档约定。全局规则改为授权范围内自主完成普通远端操作，无额外 push 确认或强制个人分支；全局文件已本地备份，不纳入项目仓库。本次仅修改规则与记录，未改 shader 或运行 UE。
- 新增[交接说明](PHASE_TWO_HANDOFF.md)及[逐 shader 审计](PHASE_TWO_SHADER_AUDIT.json)。相对一期基线核对全部已跟踪 shader，既有改动仅 Reference BRDF/Character、GardenSurface、StageBackdrop 四个；新增两个 EndfieldPhase2 shader。明确 `TMMDReferenceBRDF.ush` 有修改，不能笼统声称所有 `.ush` 未动。
- `MMDToonLighting.ush`、Archived、MMDStandardCore、实验版 lighting 和用户 Face 均未修改；原文件 SHA256 与 10 月 11 日冻结值核对。旧主 691 文件及新四源码仍与最后真实验证的冻结值一致，未继续调 shader。
- 交接源码、研究/失败记录和代表截图；独立四资产仍留在私有验证工程，主 Content/DLL 未发布。文档说明编译与定向生成入口、共享变更影响及后续未完成项，当前画质仍未达标。另一个任务的 Mobile 文档不纳入提交。
- 10 月 12 日仅做收尾文件/文档/Git核对，没有新 UE 运行；所有实拍保持真实 10 月 11 日日期。按用户授权准备独立 Git 交接分支与 dry-run，实际推送须按本聊天 AGENTS.md 第 3 条确认后执行；不删除分支、不 force、不动 stash。

## 2026-10-11 — 独立 Hair/Cloth/Skin 实现与真实输入归因（画质未通过）

- 22:49–22:50:19 SGT 发带候选只在专属 `EvaluateHairBand` 加 shifted-normal 方位门控，保持灯光/输入/其他 shader 不变；Build/Generate/两组三视图成功，精确重写三parent，旧691/496/preset保持。归档[两张实际原图](Screenshots/2026-10-11-phase-two-endfield-hair-azimuth/README.md)；只略减部分亮区，长亮轨、灰脸基本不变，视觉目标未达，不称发带已修复。该门控仅减能，仍是艺术近似。
- 在两个专属 shader 中分离 Hair 宏观/镜面细法线、发流与双带偏移；Cloth 将 cavity 限于漫反射、明确 F0 上下界、独立三段受光与 GGX/纤维混合；Skin 使用归一包裹光而非仅改 toon 阈值。新直射响应继续乘真实灯辐射与 CSM，未改用户 Face 或共享 shader。详见[实现与实测记录](PHASE_TWO_ENDFIELD_DEDICATED.md)。
- 21:50 首次诊断宿主构建失败，保留失败证据后另开批次。21:54 私有 Build/Generate 成功，只重写三个专属 parent，preset 与旧 496 包不变；三实拍仅有小幅变化，实际游戏资源完整 map 九项检查失败，不记为通过。
- 查明 UE 游戏模式 shader job DDC 与完整 material-map 状态差异，Saved 宿主改为启动阶段完整编译；无引擎修改。22:32:39–22:34:04 后台 Build、Normal3、FlatHair3 均 exit 0，两组三视图检查通过，三个 parent/35 MID 完整 SM6 资源、四级阴影、156 物理步/178 刚体及最终 PP 读回通过。本批复用真实 Roles3 Generate，未写资产。
- [归档三张实际原图](Screenshots/2026-10-11-phase-two-endfield-input-attribution/README.md)：正常底图、平色 RGB 加原 Mip0 alpha 的发丝对照、正常衣料。底图手绘细亮纹确有贡献，但平色后程序性宽长亮轨仍在，不能将问题全归于底图；脸部灰带与衣料层次仍不合格。临时平色纹理只有单 mip，不能证明原压缩/mip链与逐LOD透明边缘等价。
- 旧主 691 文件、旧 Content 496、独立四资产按阶段哈希保护；本机少量截图和摘要，不归档测试角色、游戏资产、Saved 或二进制。没有前台、主Content/DLL发布、云上传、提交、推送或 Git ref/stash 操作。运行检查通过不等于目标画质通过。

## 2026-10-11 — 确认终末地人物方向与独立二期入口（画质未通过）

- 用户已明确回答「终末地人物方向」，更新[目标范围](PHASE_TWO_PRESET_SCOPE.md)与[独立预设记录](PHASE_TWO_ENDFIELD_DEDICATED.md)。新建独立 Character/BRDF shader 和 `MMDEndfieldPhase2` commandlet，严格只写三种新父材质与一个 EndfieldPhase2 预设。旧全量生成路线继续撤回，旧七预设、十二父材质及既有源码改动保留当前内容。
- 完成所有三处 Custom 的依赖隔离与同步签名、44/17 输入和环境接线校验、显式预设参数与全属性检查。新 shader 首轮只是机械隔离 Revision4，不能记作外观改善；用户 Face 和公共 Lighting 未动。
- 20:59:30 SGT Saved 脚本静态解析及路径核对通过；root 静态预检修正保留变量名冲突后，于 21:02:50 SGT 重新冻结输入。691 旧主文件、496 旧私有 Content、原宿主/九二进制与历史中断证据受保护；新四源码独立列出。
- 21:04:40–21:07:05 SGT 经共享门完成后台有限执行：Build/Generate 真退出成功，三 SM6 父类与四包保存通过；Capture3 实际三图，但父资源状态合并检查九项、cloth第四级中心深度检查一项失败，整个 batch exit 1。旧主保护文件、496旧私有Content哈希保持；本批未通过运行/画质验收，原失败回执保留。
- 归档[两张21:06:58实际诊断图](Screenshots/2026-10-11-phase-two-endfield-dedicated-baseline/README.md)，来源/时间/状态/大小/SHA256全部记录。鼻部灰块、宽纵向发条和衣物平板感仍在；用户明确指出结果不合格，后续转向真实 Hair/Cloth shader与材质数据流实现，不再把验证链当画质提升。没有主Content发布、主DLL更新、云上传、提交或推送。

## 2026-10-11 — 唯一专属预设范围核对与撤回后续生成

- 按用户最新要求，仅推进准确的独立参考预设；钟离/终末地转写歧义未解决，依赖目标的源码修改、生成和 UE 验证停止。新增[预设范围与已有改动](PHASE_TWO_PRESET_SCOPE.md)，列出七套真实资产、family/父类、参考角色证据、关键假设、最小验证及换路线条件。
- 主七预设和十二 Reference 父材质共十九文件哈希与 Revision4 主保护清单全部一致；主 Sakura 仍 Genshin，私有同名 Sakura 为 Endfield，不能自动覆盖。未找到钟离专属命名或角色绑定证据。
- 报告已有六处生产源码改动的实际影响，包括跨风格共享 shader 和全量 Generate 会把旧樱庭分配 family 2 的风险；保留所有现状和用户内容，不擅自回滚。
- WorkflowProbe1 私有宿主编译日志成功后等待编译器辅助进程；保存原批准文件并撤回 RootApproved。原会话随后 Ctrl+C 中断、exit 1，18:49:40 SGT 确认包装父子已退出、三个 VCTIP 保留，无 UE/编译子进程。Generate/Native2/Map1 未执行；Hair4/PointSpec 等 Saved 草案保持未批准。
- 本轮没有 MMD released 事件、完整 Build 回执或 batch summary，不记为有限批次通过。Component 于 18:48:44 取得同一锁、18:48:58 释放，证明互斥锁已可用，不声称另一任务验收成功。不为补齐日志重启批次；本机中断证据保存在 Saved，十九受保护主资产保持原状。
- 后续完整截图/录像仅本机保存，逐文件登记真实时间、项目/源码/UE 版本、范围、通过/失败/未执行、大小与 SHA256；历史实拍与生成式目标不充作新验证。本批没有新实拍或云文件上传。
- 没有前台操作、主 Content 发布、提交、推送或 Git 分支/stash 操作。旧 Genshin/旧 Sakura 绑定作为诊断事实，不自动作为应修复项。

## 2026-10-11 — 二期完整参考与实际消费链核对

- 新增[完整工作流核对](PHASE_TWO_WORKFLOW_AUDIT.md)，固定三个社区参考提交，审查输入、预处理、材质/pass、环境和最终后处理；区分实际启用能力与仅存在的属性。不移植专属 SDF、角色资产或缺明确许可的管线。
- 核实主 Sakura 预设仍指向历史 Genshin 父类，主 DLL 是历史构建；隔离预设与 shader 成功不能说明主工程已更新。旧主视图宿主加载地图后另建 native 舞台，也不能替代真实保存地图的消费验证。
- 核实两条编辑器预览都未自动应用舞台 Reference 预设；缩略 SceneCapture 被当前灯光 view extension 跳过，全局 preview light override 未绑定 world。记录为独立交付缺口，不以简单替换材质宣称预览已接通。
- 背景恢复候选保留人物/灯光不变，恢复建筑/水岸映射并单独合成月亮；新增私有 Native2 / Map1 协议，准备读取实际保存的舞台、镜头、35 MID、source signature 与最终 PP。18:03 SGT 私有宿主 C++ 构建日志成功；随后发生辅助进程等待。本批已在范围纠正后中断（详见上条），生成及新截图未执行，不记为视觉通过。
- 本批未打开前台、未提交或推送；主 Content 未覆盖。新实际渲染结果完成后再归档截图和结论。

## 2026-10-11 — 樱庭主视图材质、舞台候选与真实差异诊断

- 更新[樱庭目标与诊断](PHASE_TWO_SAKURA_RENDERING.md)，区分 B 樱庭水镜生成式目标、终末地人物方向和实际插件截图。当前 Revision4 **视觉未通过**，不以技术检查数量作为目标达成证据。
- family 2 Hair 新增独立双偏移正弦幂带、切向正交/退化兜底和灯循环前屏幕足迹；Skin 按几何夹角保留鼻部受光，并在 V2 黑鼻回退后提高有限平滑。Cloth 降低宽镜面占比，湿地修正显式粗糙度被默认值覆盖的问题；用户维护的 Face、引擎文件和 BaseColor 最小输入约束保持不变。
- 樱庭生成默认改 family 2，主光 −32°/48°、Key/Fill/Rim 3.8/0.28/0.9、Ambient 0.12，收窄描边并统一 FilmSlope 0.86。新预设只在私有工程生成，主插件原有 496 个 Content 文件未覆盖；未将未通过的资产推广到主工程。
- 舞台前庭候选换成 51 块错缝湿石；花簇总数 1260→884，保留下游随机布局；中部两扇纸墙改格栅；背景映射调整使月亮入画。实际出现远岸建筑/水岸丢失和灰石偏平，明确记录为构图/材质回退。
- UE 5.8.3 有效主视图批次完成于 14:57:30（修改前）、15:30:35（V2）和16:05:23（Revision4）SGT，每组17 PNG；Revision4 构建通过、生成50/50及23个SM6材质编译通过。实际 shader/资产队列归零、GPU灯光/四级联读回、178刚体顺序推进2.6秒；后台未打包，无前台。基线与V2同时改shader/灯光，不能称单变量A/B。
- 保留 V2 原生成批次因 AndroidFileServer 自动改写私有配置而失败的原报告；精确恢复后独立 Recover3 捕获通过，Revision4 禁用该自动写配置模块后守卫通过。早先 DDC、动画压缩、就绪等待等修复属于验证链工作，不能当成画质提升。
- [归档五张代表性实际主视图与一张原生成式目标](Screenshots/2026-10-11-phase-two-sakura-v2/README.md)，逐文件 SHA256 及真实来源存入清单。实拍显示发片白亮减少、鼻部黑块有所减轻；宽亮带、脸部层次和暖湿地反射仍不足，关闭自阴影后鼻侧灰块仍存在。
- 未执行的主/副发带偏移交换候选先保存到 Saved，再仅恢复其两常量及一行注释到已实测 Revision4 BRDF；背景替代和 Aux6/Revision5 也只保留草案。下一步改用固定镜头、灯位与镜面开关的有限对照，再决定算法或资产方向。源码、草案、构建产物和测试角色不归档入Git。本批未提交、推送或发布。
- 16:51 SGT 收尾只读复核：691个主保护文件、115个私有源输入、9个编译产物、88个私有shader均与Revision4冻结清单一致；47个本地文档链接及13张二期归档图哈希通过，Git diff空白检查通过。诊断归档期间没有新增UE运行。

## 2026-10-11 — GitHub 终末地解包方案复核

- 更新[公开参考与离线方法](PHASE_TWO_PUBLIC_REFERENCES.md)，固定 EndfieldStudio、Research Kit/AnimeStudio、Ruri 工具链的审查提交，区分容器读取、材质与编译程序恢复、独立材质重建及私服后端。
- 核对正式版 Shader 尾部解析差异：Variante 具有 LOD/Blob、HG type33/DXBC、参数及 descriptor 恢复路径，与本机既有 TypeTree 结果更匹配。仅源码审查，未重新运行导出，不宣称资源版本24577065完整兼容或原始 HLSL 恢复。
- 新确认 RuriRipperImporter 公开的终末地 Blender 材质库、Substance GLSL 与输入映射清单，补充此前只查到生成器描述的记录；同时记录作者列出的屏幕阴影、雾与管线功能缺失，不将生成物称作完整原作渲染。
- EndfieldUnpacker 当前 GitHub 访问返回 HTTP451，只取得搜索缓存的作者说明，保留为未核验线索。没有下载或运行新解包器、挂接游戏、启动 UE、修改 shader 或新增截图。本批验证为主仓库页面/代码/提交核对和文档链接检查；没有提交或推送。

## 2026-10-11 — 二期视觉验收纠正

- 用户指出当前画面明显不像终末地，接受此判断：上一批只做了小幅通用材质修正与运行验证，**未达到终末地外观目标**。47项通过、23个材质编译成功不能当成视觉验收。
- 当前四套 Reference 方向共用 `TMMDReferenceCharacter` 与 `TMMDReferenceBRDF`，由风格参数和材质角色调整；不是四款游戏人物 shader 的完整实现。Endfield 命名只标识目标方向，不作为复刻完成的证据。
- 复核实际 `stages.json` 和 `ReferenceFamilyFor`：已展示的 SakuraTheater 截图绑定 `reference_family=0`，即 Genshin 方向父材质；Endfield 为 `reference_family=2`，对应 IndustrialAnime。上一批虽然编译了四个方向的材质，但只捕获 SakuraTheater，没有独立验收 Endfield 画面。更正截图标签，保留真实历史图和来源。
- 实际看图记录：头发有大块浅色、沿发片延伸的高光；脸颊/额头明暗接近，鼻部体积不易读；布料响应宽而平，分材质层次不足。景深使近景手部、肩胸和部分衣物变软，现有图不能证明微法线或织纹改善。可能根因需在固定曝光、关闭景深的对照中验证，不能仅按截图推定。
- 后台浏览器已查看[官方庄方宜战斗演示](https://www.bilibili.com/video/BV1woQ3BvEq6/)的少量人物近景及展示/战斗片段，确认页面标题与发布账号；未下载或归档原视频，菜单显示自动 360P，压缩和特效干扰不适合微法线或定量像素对比。
- 2026-10-11 10:54:55–10:55:54 SGT 经共享门禁完成一次正确目标的后台捕获：实际 Reference_Endfield / family=2 与三种父材质核对通过，57 项运行检查、23 个 SM6 材质、11 组/52 张 PNG成功；景深与运动模糊以启动阶段真实 GetString 读回 0 确认。没有修改 shader 或主 Content，496 个主资产、88 个 shader 和184个输入源文件哈希前后未变。归档[两张实际 Endfield 方向问题基线](Screenshots/2026-10-11-phase-two-endfield-baseline/README.md)，来源为插件测试角色，非原作实拍。
- 对这组三张实际 Endfield 近景看图后，**仍判为未达到目标**：头发仍主要沿发片形成纵向亮条，衣物黑灰渐变宽而平，脸部层次不足。本批纠正验证对象与消除景深干扰，没有新增外观提升。SceneCapture 仍缺主视图自定义 CSM；使用兼容历史 DLL，未重编或打包。后续需要主视图自阴影、镜面/填光分离和局部衣料粗糙度对照，不用检查通过数量代替视觉结果。

## 2026-10-11 — 二期公开参考核对与首批通用材质修正

- 用户反馈工具检测后停止 RenderDoc 抓帧，转向[公开资料与离线方法](PHASE_TWO_PUBLIC_REFERENCES.md)。查到社区人物材质配方、描边分析、MME 独立复现及公开反编译后改写样本；区分作者旧报告、重建源码与原始数据，尚未取得本机人物 shader 与画面的可靠绑定。
- EndfieldStudio 源码构建及 VFS 列表实测成功，识别资源版本 `24577065`；随后定向读取 manifest、四类 CharacterNPR shader bundle，以及庄方宜 root 与七个材质 bundle。347,942 个 asset hash、254,722 个 bundle hash 和字典关联重放一致；索引 CRC 已检查，另记录副本 SHA256，不宣称逐 payload CRC 或当前 GameAssembly 认证。
- 按文件内实际 TypeTree 解析四类 Shader 元数据，并以 external CAB/pathID 精确核对七个 Material→Shader 引用。Prefab 52 个 renderer/55 个槽中仅 10 个槽解析到这七个材质，不称完整角色导出或当前帧绘制认证。审查发现第三方 RDEF reader 的 slot/count 字段错位，记录限制，不照搬未经复核的槽位输出。
- Hair 的 D3D11 目录与首代码段解压长度匹配，从中定向保留两个真实 Pixel DXBC，均成功离线反汇编与 HLSL 重建。各用独立 DXC 编译一次：242 通过，184 因 TEXCOORD1 语义重叠失败，保留实际结果。完整 HG 程序分组直接把 Blob184/242 与 LOD600 ForwardLit 及参数70/25关联，关键词和 Pixel stage 独立吻合；没有 RDEF，不能从反射恢复名称，也不声称原始 HLSL、当前帧变体或画面等价。
- 后续补查常态 Hair126、透明 Hair131 与 Cloth572/577：六份参数表覆盖全部 34/32/32/33/34/36 项 ASM 资源声明，无遗漏或冲突。确认 SplitNormalMap 的 RG/BA 分别重建表面/镜面法线，LineMap 只采 R 调整条带；常态与 dither 的遮罩方向不同。Hair 为偏移方向的正弦幂高光带，区别于现有双瓣 GGX。Cloth 从 MRO 贴图 G/A 驱动镜面与粗糙度，并乘 SpecRamp；存档 `_Specular=0` 不门控所选贴图变体。记录雨雪、环境反射、纹理像素与当前帧仍未证明的范围。追加样本只反汇编，本批未新增重建编译。
- 修正 Reference Hair 的双瓣各向异性高光对可选贴图强度的依赖，零细节强度仍保留几何发流；环境镜面系数统一按 Hair 角色处理。Reference Cloth 使用现有 `SoftSpecularStrength` 控制最多 30% 的中性宽 GGX 混合，宏观法线驱动，0 保留原 Cloth 路径。未修改用户维护的 Face、材质节点输入、已有粗糙度配置或主插件 Content。
- 2026-10-11 09:37:10 SGT 隔离工程实测：47 项通过/0 项失败、23 个 `PCD3D_SM6` 材质编译通过、12 张实际 PNG；日志 0 error/4 warning。178 个物理刚体有效，主 Content 496 个 SHA256 全部未变。归档[三张代表性实拍及来源](Screenshots/2026-10-11-phase-two-material-v1/README.md)。
- 默认画面变化很轻微，不宣称整体塑造感大幅改善。未实测所有可选贴图同时关闭；离屏自定义 CSM 走既有回退，未覆盖运行时 CSM 或打包。验证后核对引擎更新会话的哈希证据，确认 5.8.2/5.8.3 文件混合；该轮报告只作历史基线，本任务引擎进程已自然退出，当时后续发布复验等待修复，静态研究继续。没有提交或推送本批改动。
- 后续安装修复完成，按官方 manifest 独立复查16个关键文件 SHA1 全部一致，无 Pending/bps；范围为抽样关键文件，不是全引擎逐文件校验。2026-10-11 10:21–10:30 SGT 经共享门禁完成一次 UE **5.8.3/CL58210709** 离屏复测：47 项通过/0 失败，23 个 PCD3D_SM6 材质及12张实际 PNG通过，0 error/4 warning；引擎和子进程自然结束。主 Content 496 个文件、shader 88 个文件前后 SHA256 一致，含 Face。归档[两张新实拍及来源](Screenshots/2026-10-11-phase-two-material-v1-ue583/README.md)。
- 新引擎批次复测同一 MaterialV1 shader 实现，未额外更改外观。使用兼容的历史插件 DLL，未重新构建 C++、验证构建 SDK 或打包；离屏 CSM、全部可选贴图关闭等覆盖限制保留。跨版本像素差异不当成材质提升。只读审查记录后续 N/T 正交兜底、独立正弦幂带、几何镜面平滑的优先顺序，均未在本批实施。

## 2026-10-11 — 二期无账号离线 shader 可行性验证

- 新增[二期参考离线检查记录](PHASE_TWO_REFERENCE_PROBE.md)。用户没有游戏账号，暂停前台抓帧，改为只读检查本地终末地、鸣潮与无限暖暖客户端。
- 暖暖未加密 IoStore shader 容器成功列目录并过滤提取两个库头；解析内容库 7,245 个 shader 条目和 Global 库 6,733 个条目。六组压缩代码的 BLAKE3-160 哈希匹配；三个内容库样本组解压长度吻合，五个 DXBC 成功反汇编，一份重建 HLSL 经 DXC 重新编译成功（未验证与原程序画面等价）。
- 终末地裸 Unity 资源可列对象，但标准解析器未完整解析 Shader/Material；鸣潮抽检 Pak 未能列目录。尚未取得人物材质绑定或原始 HLSL，不把泛用样本声称为人物 shader。
- 本批仅新增研究摘要与记录；原始客户端数据、反汇编和临时工具保留在被 Git 忽略的 `Saved/Phase2Reference/`。未修改插件渲染、运行游戏、抓帧或新增引擎截图；不复用一期旧实拍作为本次验证。

## 2026-10-10 — 手机端完整编辑器架构任务

- 新增[手机端 MMD 完整编辑器架构与执行任务书](MOBILE_MMD_EDITOR_ARCHITECTURE_TASKS.md)，按用户确认的 Android 首发、iOS 第二阶段定义模型/材质深度编辑、物理、工程保存、PMX/VMD 写出与本机带音频视频导出。
- 基于当前源码记录 Editor 导入链、Windows Bullet 库、SM5 灯光与桌面阴影路径、SDEF/QDEF 近似等阻塞；给出 `TG/mobile-editor` 本地分支建议、模块与接口边界、Agent 工作包、阶段门禁及功能/性能/发布验收标准。
- 根据用户单人开发的实际情况，将默认流程简化为同目录开发、各工作包串行接手和小批次提交；独立worktree、并行写代码与PR/MR按需要采用，逻辑边界不要求一开始拆成全部物理模块。
- 验证范围：源码与官方移动文档核对、任务依赖审查、Markdown 本地链接与 Git diff 检查。性能数值为设计目标，尚无手机实测；本次仅修改文档，没有新建/切换/推送分支，没有执行构建、Cook、手机打包或真机渲染，不新增实拍截图。

## 2026-10-10 — 恢复一期提交与文档归档

- 将 `feature/ue5.8-mainline` 恢复到一期提交 `add91e1d`。逐一核对的 224 个一期文件均与原提交一致；恢复后工作区干净，原 GitHub Desktop 配置 stash 保留。
- 新增本修改记录、[一期截图归档](Screenshots/2026-10-09-phase-one/README.md)，并在项目约定中要求以后每批修改同步更新记录。
- 归档七张已有的引擎实拍：舞台全景、人物全景、脸部与衣物前后对照、关闭描边对照。保留原始 PNG，不对截图进行重绘或调色。
- 本次只整理 Git 状态、文档和截图，没有修改渲染代码或重新执行渲染。下方验证结果及归档截图来自 2026-10-09 的一期验证。

## 2026-10-09 — 一期舞台与通用角色渲染

提交：[`add91e1d`](https://github.com/treasureGrove/MMDUETools/commit/add91e1d49097d2b03b394a4d04971a78a84e6ef)。详细使用方式见 [STAGE_RENDER_PRESETS.md](STAGE_RENDER_PRESETS.md)。

### 舞台与预设

- 新增霓虹演唱会、月光水镜、樱庭水镜三套动态舞台蓝图和地图，以及七套灯光与渲染预设。
- 樱庭水镜加入亭阁、水岸、花簇、石灯、落花与涟漪动效；支持编辑器预览、手动时间和运行时播放。
- 提供原神、鸣潮、终末地和白银之城四个 Reference 风格参数方向，共 12 个角色父材质；作为后续依据实际参考继续调整的基础。

### 材质、法线和阴影

- 按皮肤、头发、布料、金属与眼球分别响应实际场景灯光、SkyLight SH 和天空镜面。原模型最少只需 BaseColor，不依赖特定 UV 布局或配套脸部 SDF 阴影图。
- 可选 V2 发丝法线、褶皱法线和布料数据图采用物体空间三向投影。布料宽褶皱塑造漫反射，细织纹进入镜面；主着色与天空反射共用细节结果。
- `HairDetailStrength` / `ClothDetailStrength` 默认 0.20 / 0.40。强度为 0 时跳过对应细节采样；头发还需将独立的 `HairShiftStrength` 设为 0 才完全回退基础响应。
- V2 使用独立资产名，仅迁移父材质中旧默认纹理的精确链接，保留 V1、自选纹理及实例覆盖。
- 加入双瓣各向异性发丝高光、角色主光自阴影与接收平面 PCF 修正，减少倾斜表面的自遮挡条纹。
- 加入可恢复的细描边，按材质角色选择颜色和宽度，保留 PMX 边线开关、透明度、EdgeSize 与顶点 EdgeScale；恢复时还原原始 overlay 和 bounds。

### 播放、导入与模块

- 默认播放启用 MMD Bullet 物理；一期测试角色成功初始化 178 个刚体。
- 分离 Runtime 与 Editor 依赖，补齐后台导入、材质、舞台和打包验证流程。
- 修复 PMX 法线保留，以及按实际三角形区域判定贴图透明度；已有模型需要重新导入才能获得这些导入修复。

### 验证结果

| 验证 | 一期结果 |
|---|---|
| UE 5.8 后台舞台检查 | 51 项通过，0 失败；PCD3D_SM6 |
| 舞台/角色材质编译 | 23 个材质检查全部通过 |
| 打包主视图 | 35 次 1280×720 捕获全部通过 |
| 运行时资源 | 七套预设、三套舞台蓝图和三张 Cook 地图通过 |
| 状态恢复 | 原材质、自阴影标签及描边 overlay/bounds 恢复通过 |

打包画面覆盖四个材质方向、细节开关、灯光分离、自阴影及描边开关。报告源为本地 `Saved/BackgroundValidation/SakuraDetailV5/stages.json` 和 `Saved/BackgroundValidation/RuntimePackageSakura/runtime-{smoke,visual}.json`；仓库仅归档必要截图和来源摘要。

### 当前限制

- 材质仍在插件 Custom 节点内自算光照，未新增引擎 GBuffer ShadingModel；角色不自动获得局部反射捕获、Lumen/SSR、引擎 AO 或点光阴影。
- 预设细描边仅在透视视图生效；正交视图关闭，以免描边外壳进入自阴影深度采集。原 PMX 世界空间描边仍可使用。
- 通用法线不会改变模型轮廓或产生真实衣物形变；较大骨骼变形可能使细节游移。实时物理任意跳帧和倒放不保证确定性，稳定成片需烘焙或顺序预滚。

### 实际画面

下图为打包版主视图实拍，捕获于 2026-10-09。完整前后对照见[一期截图归档](Screenshots/2026-10-09-phase-one/README.md)。

![一期角色近景](Screenshots/2026-10-09-phase-one/face_after.png)
