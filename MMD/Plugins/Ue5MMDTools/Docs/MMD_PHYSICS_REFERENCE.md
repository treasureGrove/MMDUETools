# MMD 默认物理对照

物理以 MikuMikuDance 为目标，MikuMikuMoving 只参考编辑交互。性能调整应先复核同一模型、动作、初始姿势与输入时刻下的骨骼轨迹。禁止以减少碰撞、放宽关节或降低求解频率换取默认预览速度。

## 整段动作逐帧对照（2026-12-15）

**零容差回归未通过。** 使用 MikuMikuDance 9.32 x64 追踪模式和 UE 5.8.4 Win64 Development 单次播放。模型为 `StudioDancer-G.pmx`，动作是项目随附的 [mei_breath.vmd](../Resources/PreviewMotions/MMDAgent/mei_breath/mei_breath.vmd)。30 fps，含首尾第 0–75 帧。UE 导出 347 根骨骼，模型含 178 个刚体、157 个关节。逐帧比较 157 根受物理驱动骨骼相对父骨的位移和旋转，共 11,932 个样本。位置以每 PMX 单位 80 mm 换算，旋转使用归一化四元数最短角。结果不代表网格顶点、非物理骨、表情、画面或 GPU 性能。

| 对照 | 位移 P95（mm） | 位移最大（mm） | 旋转 P95（°） | 旋转最大（°） |
| --- | ---: | ---: | ---: | ---: |
| 修正前 UE 对原版 A | 10.546394 | 24.379938 | 6.575963 | 12.903162 |
| 第一轮 UE 对原版 A（motion04） | 0.174355 | 1.948325 | 0.508321 | 4.786899 |
| 首步锚点修正后对原版 A（motion07） | 0.172863 | 1.389551 | 0.508321 | 4.786899 |
| 加上胶囊惯量修正对原版 A（motion09） | 0.071045 | 1.470175 | 0.257347 | 4.764924 |
| 同一份 motion09 对原版 B | 0.070300 | 1.470295 | 0.252766 | 2.476338 |
| 当前 UE 从原始 VMD 临时导入后对原版 A（motion15） | 0.053580 | 1.155137 | 0.179949 | 4.769328 |
| 同一份 motion15 对原版 B | 0.051408 | 1.155040 | 0.174992 | 2.475700 |
| 原版 A 对原版 B | 0.023659 | 0.524055 | 0.070234 | 4.633647 |

- 原版 A、B 分别为本机 `dance_14.pmm` 和 `dance_15.pmm`。新建工程，启用追踪、地面和默认向下重力 9.8，加载同一个 PMX 和 VMD，执行一次初始化刚体位置。第 0 帧起每帧选择物理骨并登记，只用单帧前进，片尾另存为 PMM 2。A、B 的物理骨末帧关键帧分别与工程中的当前姿态相符。另一次只登记第 75 帧的控制样本与 A 的末帧也一致，该样本不参与整段统计。
- 修正前本机 `motion01.jsonl` 的帧记录与补齐物理骨标志的 `motion_driven.jsonl` 解码后完全相同。当前 UE 对 A 的位置和旋转中位数为 0.003817 mm 和 0.007307°。第 11 帧右 HB6 的位置差由 2.6754 mm 降至 0.0028 mm，第 57 帧前髪3 的角差由 9.5283° 降至 0.0195°。
- 第 25 帧右 HC22 是当前对 A、B 的最大位置差。原版两次在这里仅差 0.000114 mm。使用旧 UE 动作输入的独立 Bullet 回放中，修正胶囊惯量后右膝与右 HC22 的首次接触冲量从第 23 帧移至第 22 帧。临时按 PMX 单轴限位重算腿部姿态后，独立回放在第 24 帧检测到首次冲量。PMM 没有原版逐帧 IK 求解后膝关节姿态和接触冲量，原版接触时刻尚未确定。
- 第 65 帧左 HC7 的 UE 角差对 A 为 4.7693°，对 B 为 0.5893°，原版两次在这里相差 4.1813°。对 B 的最大角差出现在第 58 帧右 HB19。原版重复误差从第 12 帧出现，原因未定。保留全部样本和零门限，不用重复误差抵消 UE 误差。两份原版轨迹有不同的数值，同一份确定性轨迹无法同时逐值等于两者。
- PMX SHA-256 为 `8D9B01A43729230BA8CB164AE9BF857EB06702C1945D3F8D42BD1039BD5EBD16`。加载到原版的动作副本与项目 VMD 的 SHA-256 均为 `39B6CC68807EE72CB6FB4227EB1B4061CEF38AF4F80D2CBC39D3DB4E2B0EA779`。测试模型、原版程序、PMM 和逐帧输出仅保存在本机。

### 物理改动与单独验证

- Bullet 使用 PMX 模型单位计算形状、惯量和关节位移，面板重力仍用 m/s²。按线性阻尼的单步衰减补偿重力增量，使用旧式关节力臂并将关节限位回正参数设为 0.5。模式 2 保留骨骼局部平移，不逐帧重置刚体中心和速度。
- 每个固定步独立更新运动学速度，默认 1/60 秒，常规更新最多 4 个子步。加载动作时首姿势额外初始化一次。两条动作烘焙入口计入初始化并保留指定预热次数。已有烘焙没有改写，未做烘焙产物重导对照。
- 对 `Probe932` 按是否加载 VMD、是否执行初始化交叉测试。只放模型时第 0 帧竖直位移为零。其余三种组合第 0–3 帧均为 −0.0272226、−0.1633339、−0.4083338、−0.7622223 PMX 单位，符合一次启动步、之后每帧两步。此结论限于追踪模式。
- 新增阻尼 1 与 0.2 的自由落体、竖直限位 −1.5 的 13 帧回正、弹簧 0、0.5、5 的三组 12 帧摆锤对照。摆锤质量 0.02、力臂 0.8、阻尼 0.2、Z 轴限位 ±1 弧度，最大误差 0.00000285 PMX 单位和 0.00016786°。
- 动作的第一个固定步，若跟骨刚体与动态刚体的锚点仅有双精度舍入残差，零位移限位在 PMX 空间按单精度重建。位移弹簧与限位共用初始偏移。单独复现时，轴向差从 0 变为约 2.84×10⁻²¹ 就会让 Bullet 增加一行限位约束。对全部动态关节套用同一处理的试验使最大位置差增至 2.049 mm，已弃用。动态链内部、后续步、真实分离和非零限位保持普通路径。第 0 帧九根前髪对 A 的最大位置差从 1.948325 mm 降至 0.000182 mm，全部物理骨首帧仍有最大 0.903882 mm 差异。
- 按 [Bullet 2.82 胶囊惯量](https://github.com/bulletphysics/bullet3/blob/2.82/src/BulletCollision/CollisionShapes/btCapsuleShape.cpp) 和 [2.83.7 同一公式](https://github.com/bulletphysics/bullet3/blob/2.83.7/src/BulletCollision/CollisionShapes/btCapsuleShape.cpp) 计算惯量包围盒，各半轴包含 0.04 PMX 单位边距。碰撞半径、长度和碰撞过滤保持原值。此处以源码和回放验证兼容行为，未确认原版实际链接的 Bullet 版本。
- 物理绑定优先读取导入的 PMX 到 UE 骨骼映射。非叠加动作序列第一次收到非零时间增量时，先按推进前的姿态启动物理。导出用例逐根核对直接启动 1/30 秒与从第 0 帧连续播放到第 1 帧的物理骨变换。
- 使用模型数据的 VMD 导入路径现按 PMX 指定次数求解标准腿部 IK，范围 1–256。此前至少迭代 64 次，已读取的单轴限位未参与计算。样本的腿与脚尖分别指定 40 次与 3 次，膝盖只允许绕局部 X 轴转动。旧动作第 24 帧右膝局部 XYZ 欧拉角中 Z 轴约为 5.64°，新导入两侧膝盖的非 X 轴旋转分量均接近零。压缩后仍有约 0.002° 的 X 轴上限偏差。没有改写既有动画和物理缓存，旧动作须从原始 VMD 重新导入才会包含 IK 修正。未扩展多轴限位和缺少模型数据时的备用导入流程。
- UE 5.8.4 编译成功，最终两次独立进程各通过 20 项自动化，6 项 Python 单测通过。临时导入后等待动画编译完成再采样，消除了关闭物理时前两帧的跨进程差异。`motion15.jsonl` 和 `motion16.jsonl` 整份文件 SHA-256 均为 `5A7FDF2DF820ECA4858A961E8BD4B12E6312B5B8CB590B6B292796C48FA75E6B`。本机逐帧明细为 `Saved/StudioBuild/motion15-errors.csv`。自动化中的 MotionTrace 负责导出和检查输入，原版一致性由下面的独立比较器判定。

### 复测

[导出用例](../Source/Ue5MMDToolsEditor/Private/Tests/MMDStudioMotionTraceTests.cpp) 使用工作台播放器，分别关闭和开启物理，逐行记录组件空间姿态。给 UnrealEditor-Cmd 指定工程，附加以下参数，输出路径必须是尚不存在的绝对路径。省略 `-MMDMotionTrace` 时跳过导出。

```text
-RenderOffscreen -unattended -nosplash -nosound -ExecCmds="Automation RunTests Ue5MMDTools.Studio.Physics.MotionTrace" -TestExit="Automation Test Queue Empty" -MMDStudioPhysicsPerf=/Game/MMDModels/StudioDancer_G/Model/StudioDancer_G.StudioDancer_G -MMDStudioPhysicsAnim=/Game/MMDModels/StudioDancer_G/Animation/mei_breath.mei_breath -MMDMotionTrace="D:/projectGithub/MMDUETools/MMD/Saved/StudioBuild/new-trace.jsonl"
```

上面的命令读取已有动作资产，适用于复测 motion09。复测 motion15 时追加以下参数，优先从 VMD 构建临时动作，不保存到 Content。其他工作区需修改绝对路径。

```text
-MMDMotionVMD="D:/projectGithub/MMDUETools/MMD/Plugins/Ue5MMDTools/Resources/PreviewMotions/MMDAgent/mei_breath/mei_breath.vmd"
```

从工程目录运行[比较脚本](../Scripts/compare_mmd_motion.py)，更换轨迹和两份原版路径。逐骨明细按帧、PMX 索引排序，CSV 不覆盖已有文件。退出码 0 表示 UE 对首份原版符合门限，1 表示超差，2 表示输入或输出错误。`--repeat` 独立统计原版两次差异。骨名顺序、关键帧前后链接、时间、末帧姿态会检查，模型文件和动作文件的身份仍需另外核对。

```powershell
python -B -X utf8 Plugins/Ue5MMDTools/Scripts/compare_mmd_motion.py Saved/StudioBuild/new-trace.jsonl Saved/StudioBuild/dance_14.pmm --repeat Saved/StudioBuild/dance_15.pmm --csv Saved/StudioBuild/new-errors.csv
```

## 当日较早的 MMD 9.32 原版逐帧实测（2026-12-15）

新建工程默认勾选地面，重力面板显示 **9.80**，方向为 (0, −1, 0)。原版追踪模式下，无阻尼自由落体的加速度为 **98 PMX 单位/s²**。按本项目每 PMX 单位 8 cm 换算，对应 UE 向下 **784 cm/s²**，即以米为单位的 Bullet 世界中的 **7.84 m/s²**。这里的换算只针对已测的默认重力。

### 采集与读回

- 在隔离桌面后台运行 [VPVP](https://sites.google.com/view/vpvp/) 发布的 [MikuMikuDance 9.32 x64 日文版](https://drive.google.com/uc?id=1Iucxu0tDsD05Siyv8VBGgm9vjD-f-RhM&export=download)。程序使用本地微软 OpenMP 运行库，DXVK 3.2.1 仅用于显示。发布包 SHA-256 为 `7EDCCD3A29FAE3BFD217B2E75E526D13AC844828C7DBC927E959E3EECEE29874`。
- 先检查新建工程的环境设置，再手动切换到追踪模式。从第 0 帧开始，每次前进一帧，在采样帧登记骨骼并保存 PMM 2。未直接跳到目标帧。随包 `readme.txt` 第 335–346 行说明追踪每帧演算 1/30 秒，改变观察角度时保持姿态，跳帧会初始化。
- 依据 [PMM 2 骨骼帧格式](https://github.com/hkrn/nanoem/blob/main/nanoem/ext/document.c#L433-L445) 沿各骨关键帧链读取局部平移和四元数。三份文件的四根受测骨末帧均与独立保存的当前骨骼状态逐值相同。[工程字段](https://github.com/hkrn/nanoem/blob/main/nanoem/ext/document.c#L2730-L2759) 均为追踪模式 3，地面开启，重力 9.8，噪声关闭，无追加重力关键帧。重力旁的整数 10 表示噪声强度。样本均为本机临时文件，不随插件提交。

### A · 重力、地面和盒体

`Probe932.pmx` → `probeA.pmm`。质量 1、半径 0.45 的三个模式 1 球从 Y = 16 静止释放，阻尼、摩擦和弹性均为零。下表为原版登记的骨骼位移 ΔY，单位为 PMX 模型单位。球心高度等于 16 + ΔY。

| 帧 | Drop 地面球 | Filter 排除地面 | Ball 盒上球 |
| ---: | ---: | ---: | ---: |
| 1 | −0.081667 | −0.081667 | −0.081667 |
| 2 | −0.272223 | −0.272223 | −0.272223 |
| 3 | −0.571667 | −0.571667 | −0.571667 |
| 5 | −1.497223 | −1.497223 | −1.497223 |
| 10 | −5.716666 | −5.716666 | −5.716666 |
| 14 | −11.052223 | −11.052223 | −11.052223 |
| 15 | −12.658336 | −12.658336 | −11.783334 |
| 16 | −14.373336 | −14.373336 | −11.699334 |
| 17 | −16.197226 | −16.197226 | −11.645574 |
| 18 | −15.964224 | −18.130003 | −11.611167 |
| 20 | −15.719666 | −22.322229 | −11.575053 |
| 30 | −15.551955 | −49.816677 | −11.550288 |
| 45 | −15.550001 | −111.474998 | −11.550000 |
| 60 | −15.549999 | −197.633316 | −11.550000 |

- **重力**。取 Filter 第 0、5、10 帧的未舍入数据，按 `−36 × (Y₁₀ − 2Y₅ + Y₀)` 得到 97.999935 PMX 单位/s²。14 个采样点与静止起步、每帧两次 1/60 秒半隐式欧拉积分的 `ΔY(n) = −98 × n × (2n + 1) / 3600` 吻合，最大绝对误差小于 0.000018 PMX 单位。该结果支持此步进方案，无法据此确定实时播放的子步上限。
- **地面**。Drop 使用掩码 `0xffff`，落稳后的球心高度为 0.45。Filter 仅清除第 16 组的位，掩码为 `0x7fff`，持续下落。样本 C 用 `0x8000` 和 `0x0000` 分别复现接触和穿过，确认地面使用第 16 组（零基索引 15）。
- **盒体**。模式 0 盒体中心 (2, 2, 0)，三轴半长 (1.8, 2, 1)。Ball 从正上方下落，球心稳定在 Y = 4.45。第 15–18 帧穿透量每帧约缩减至前一帧的 0.64，复核时应同时比较接触过程和落稳位置。

### B、C · 模式 2 的骨骼位置对齐

- **B**。在 `ProbeOffset.pmx` 中，父骨 Root 原点为 (0, 12, 0)，Align 骨骼原点为 (6, 16, 0)，刚体中心沿 X 偏移 +1.5。Root 到第 20 帧沿 X 平移 +2，绕 Z 旋转 +45°。`probeB.pmm` 中 Align 在第 1、10、20、30、45 帧的局部平移均为 (0, 0, 0)，局部 Z 旋转依次约为 −2.250°、−22.500°、−45.004°、−45.009°、−45.016°。
- **C**。在 `ProbeParent.pmx` 中，Align 挂在模式 1 的 Drop 下，初始位置比父骨高 2，刚体中心沿 X 偏移 +1.5。`probeC.pmm` 第 1、5、10、20、30 帧与 A 的四根受测骨局部平移及四元数逐值一致。Align 保持局部平移为零，随物理父骨一起下落，骨骼原点始终比 Drop 高 2。

两个样本都支持保留模式 2 的骨骼局部平移，结合父骨求解后的姿态确定骨骼原点，并由物理提供旋转。这些记录只能观察骨骼输出，无法直接推断内部刚体的速度清零、位置修正顺序或约束求解细节。

### 验证范围

三个原版样本都没有关节。复合旋转关节、弹簧回正、相连体碰撞、非默认重力、多个刚体驱动同一骨骼及带动画局部平移的模式 2 仍需独立对照。追踪模式的结果不能直接推及实时播放、跳帧、预热或整条衣物链。

## 当日较早的 UE 与原版单体对照结果（2026-12-15）

UE 5.8.4 Win64 Development 构建成功。`Ue5MMDTools.Studio.Physics` 连同 `Physics.OptionalData`、`Creation.CameraTiming` 和 `Rendering.HeadMaterialFilter` 共 12 项自动化通过。[测试源码](../Source/Ue5MMDToolsEditor/Private/Tests/MMDStudioPhysicsTests.cpp)包含以下检查。

- `MMD932Trace` 在 UE 中按样本 A 的尺寸、位置、质量和掩码构造刚体，从静止开始每次推进 1/30 秒。以 PMM 读回值为参照，在表中 14 个采样帧检查竖直位移。最大绝对误差为 **0.00004179 PMX 单位**，按每单位 80 mm 换算约 **0.00334 mm**，低于测试容差 0.0001 PMX 单位。测试直接使用记录值，未经过 PMM 导入。
- `Work` 在真实骨架上将子刚体排在父刚体之前，验证偏心模式 2 子骨保持相对父骨的位置、旋转由物理控制。另在三骨链中验证无刚体的中间骨随物理父骨移动。这组测试核对样本 B、C 所体现的行为，未逐帧比较两份 PMM 的旋转误差。
- 配置与缓存测试核对了新配置、未配置角色、旧默认值的对象复制以及重力和地面变化后的缓存失效。固定步长仍为 1/60 秒，最多 4 子步，未调整关节和弹簧求解参数。

本机使用 `StudioDancer_G`（347 骨、178 刚体、157 关节）做回归。组件空间测试对初始姿态施加周期性平移，播放器加载 `mei_breath`。两条路径各运行 360 帧，耗时统计取后 300 帧，姿态校验覆盖全部 360 帧。

| 路径 | 中位数（ms） | P95（ms） | 姿态 CRC32 |
| --- | ---: | ---: | --- |
| 组件空间求解 | 0.4245 | 0.4864 | `24db0366` |
| 播放器更新与骨骼刷新 | 0.5483 | 0.6664 | `8f3adadf` |
| 跳转到起点后的首次更新（20 次） | 2.3420 | 2.7683 | `d7efe87b` |

计时仅覆盖表中调用。这一批次未覆盖整角色与原版逐帧比对，也未在 GTX 1060 上测量视口或材质切换耗时。

## 当日较早的静态核对（2026-12-15）

首次检查发布包时只读取了说明、模型和示例工程。三个随包 PMM 示例均记录了重力 9.8 和方向 (0, −1, 0)。上文的单位换算来自随后运行原版程序采集的轨迹。

- 刚体方向用随包 `巡音ルカ.pmd` 的 `左モミアゲ` 胶囊核对。将局部负 Y 按 `Ry * Rx * Rz` 旋转后与骨段同向。插件先在模型空间按弧度合成，再按骨骼坐标映射为 UE 四元数 `(x,-z,y,w)`。PMX 刚体的交叉参考见 [Saba](https://github.com/benikabocha/saba/blob/master/src/Saba/Model/MMD/MMDPhysics.cpp#L510-L552)。
- 刚体、关节和辅助线共用变换。[nanoem](https://github.com/hkrn/nanoem/blob/main/nanoem/ext/physics_bullet.cc#L137-L149) 和 [Babylon-MMD](https://github.com/noname0310/babylon-mmd/blob/main/src/Runtime/Physics/mmdAmmoPhysics.ts#L869-L876) 也对刚体和关节使用同一顺序。Saba 的关节顺序有差异，原版多轴关节仍需单独核对。
- 解析和保存路径原样保留 PMX 尺寸。盒体 XYZ 是三轴半长，直接换算单位后传给 Bullet。见 [nanoem 的碰撞体构造](https://github.com/hkrn/nanoem/blob/main/nanoem/ext/physics_bullet.cc#L425-L440) 及 Saba。球体 X 为半径，胶囊 Y 为柱高。线性与角阻尼保留合法端点 1，未启用额外阻尼。

## 当日较早的 UE 输入修正回归（8cac1127）

该版本使用 9.8 m/s² 和默认关闭的地面，固定步长 1/60 秒、最多 4 子步。以下结果仅记录原版动态采样之前的插件表现。

UE 5.8.4 Win64 Development，2026-12-15。运行 `Ue5MMDTools.Studio.Physics`，连同 `Physics.OptionalData`、`Creation.CameraTiming` 与 `Rendering.HeadMaterialFilter` 共 11 项通过。源码见 [MMDStudioPhysicsTests.cpp](../Source/Ue5MMDToolsEditor/Private/Tests/MMDStudioPhysicsTests.cpp)。

| 用例 | 检查内容 |
| --- | --- |
| PMXAxes | 三个单轴、复合旋转和随包胶囊骨段方向 |
| PMXContacts | 半长为 (4,2,3) 的盒体上放半径 1 的球。原姿态、绕 X 和绕 Z 各转 90° 时，球心高度由修正前的 16、24、16 cm 改为 24、32、40 cm。另查双向碰撞掩码及胶囊柱高 |
| PMXJointAxis | 只开放局部 X 位移，绕 Z 转动后应沿竖直方向滑动到 80 cm 限位。观察 60 步，锁定轴残差容差 0.01 cm |
| PMXAdvance | 同一段自由落体按 30 与 60 Hz 输入的等时位置、零时间求值、阻尼上限与擦碰后残余转速 |
| Work | 指定 `-MMDStudioPhysicsPerf=骨骼网格对象路径 -MMDStudioPhysicsAnim=同骨架动画对象路径` 时，实测暂停 120 次更新保持所有骨骼姿态，恢复复用同一物理世界并推进一次 |

本机 `StudioDancer_G`（347 骨、178 刚体、157 关节）与 `mei_breath` 两条路径各 360 帧。修正后组件空间与播放器姿态 CRC32 分别为 `fc42f869` 和 `6b4a61d3`。几何和阻尼输入已改变，[此前的校验值](Screenshots/2026-12-15-studio-physics/README.md) 仅适用于修正前的输入。这些值用于本机回归，无法证明与原版轨迹一致。
