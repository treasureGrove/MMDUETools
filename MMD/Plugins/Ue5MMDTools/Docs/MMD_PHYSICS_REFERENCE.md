# MMD 默认物理对照

物理以 MikuMikuDance 为目标，MikuMikuMoving 只参考编辑交互。性能调整应先复核同一模型、动作、初始姿势与输入时刻下的骨骼轨迹。禁止以减少碰撞、放宽关节或降低求解频率换取默认预览速度。

## 已核对的输入

2026-12-15 检查了 [VPVP](https://sites.google.com/view/vpvp/) 提供的 [MikuMikuDance 9.32 x64 日文包](https://drive.google.com/uc?id=1Iucxu0tDsD05Siyv8VBGgm9vjD-f-RhM&export=download) 内的说明、模型和示例工程。没有运行原版程序采集动态轨迹。发布包 SHA-256 为 `7EDCCD3A29FAE3BFD217B2E75E526D13AC844828C7DBC927E959E3EECEE29874`。

- 刚体方向用随包 `巡音ルカ.pmd` 的 `左モミアゲ` 胶囊核对。将局部负 Y 按 `Ry * Rx * Rz` 旋转后与骨段同向。插件先在模型空间按弧度合成，再按骨骼坐标映射为 UE 四元数 `(x,-z,y,w)`。PMX 刚体的交叉参考见 [Saba](https://github.com/benikabocha/saba/blob/master/src/Saba/Model/MMD/MMDPhysics.cpp#L510-L552)。
- 刚体、关节和辅助线共用变换。[nanoem](https://github.com/hkrn/nanoem/blob/main/nanoem/ext/physics_bullet.cc#L137-L149) 和 [Babylon-MMD](https://github.com/noname0310/babylon-mmd/blob/main/src/Runtime/Physics/mmdAmmoPhysics.ts#L869-L876) 也对刚体和关节使用同一顺序。Saba 的关节顺序有差异，原版多轴关节仍需单独核对。
- 解析和保存路径原样保留 PMX 尺寸。盒体 XYZ 是三轴半长，直接换算单位后传给 Bullet。见 [nanoem 的碰撞体构造](https://github.com/hkrn/nanoem/blob/main/nanoem/ext/physics_bullet.cc#L425-L440) 及 Saba。球体 X 为半径，胶囊 Y 为柱高。线性与角阻尼保留合法端点 1，未启用额外阻尼。
- 随包 `readme.txt` 第 335–346 行说明追踪模式每次前进一帧演算 1/30 秒，改变观察角度时保持姿态，跳帧会初始化。此处的 1/30 秒描述外部时间推进，无法推断内部子步。插件的始终模拟选项仍会在暂停时求解。

## 插件侧回归

UE 5.8.4 Win64 Development，2026-12-15。运行 `Ue5MMDTools.Studio.Physics`，连同 `Physics.OptionalData`、`Creation.CameraTiming` 与 `Rendering.HeadMaterialFilter` 共 11 项通过。源码见 [MMDStudioPhysicsTests.cpp](../Source/Ue5MMDToolsEditor/Private/Tests/MMDStudioPhysicsTests.cpp)。

| 用例 | 检查内容 |
| --- | --- |
| PMXAxes | 三个单轴、复合旋转和随包胶囊骨段方向 |
| PMXContacts | 半长为 (4,2,3) 的盒体上放半径 1 的球。原姿态、绕 X 和绕 Z 各转 90° 时，球心高度由修正前的 16、24、16 cm 改为 24、32、40 cm。另查双向碰撞掩码及胶囊柱高 |
| PMXJointAxis | 只开放局部 X 位移，绕 Z 转动后应沿竖直方向滑动到 80 cm 限位。观察 60 步，锁定轴残差容差 0.01 cm |
| PMXAdvance | 同一段自由落体按 30 与 60 Hz 输入的等时位置、零时间求值、阻尼上限与擦碰后残余转速 |
| Work | 指定 `-MMDStudioPhysicsPerf=骨骼网格对象路径 -MMDStudioPhysicsAnim=同骨架动画对象路径` 时，实测暂停 120 次更新保持所有骨骼姿态，恢复复用同一物理世界并推进一次 |

本机 `StudioDancer_G`（347 骨、178 刚体、157 关节）与 `mei_breath` 两条路径各 360 帧。修正后组件空间与播放器姿态 CRC32 分别为 `fc42f869` 和 `6b4a61d3`。几何和阻尼输入已改变，[此前的校验值](Screenshots/2026-12-15-studio-physics/README.md) 仅适用于修正前的输入。这些值用于本机回归，无法证明与原版轨迹一致。

## 待原版逐帧核对

三个随包 PMM 样例的重力数值为 9.8，方向为 (0,-1,0)。数值本身不能确定游戏单位倍率。插件保留每 PMX 单位 8 cm、9.8 m/s²、固定步长 1/60 秒、最多 4 子步、工作台默认关闭地面及现有预热设置。上述数值属于当前插件配置。

对照时先用无阻尼自由落体测量相同时刻的高度，再用只屏蔽第 16 组的刚体确认地面开关和掩码。对模式 2 使用带偏心刚体与父骨转动的动作，分别记录骨骼原点和方向。最后单独对照复合旋转关节、弹簧回正和相连体碰撞。保留相同 PMX、VMD、起始帧与预热条件，分别记录原版与插件的逐帧误差，再决定是否改动求解参数。
