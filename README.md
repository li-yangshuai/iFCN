# iFCN

**简体中文** · [English](README.en.md) · [发行说明与源码](https://github.com/li-yangshuai/iFCN/releases/latest) · [界面指南](doc/README.md)

iFCN 是基于 Qt 的场耦合纳米电路设计工具。在首页选择 **FCN**，可搭建 QCA 元胞电路、对 Verilog 网表进行布局布线、仿真与功耗分析。选择 **MolFCN**，可设计 SIM(7) 分子电路，并用原生 DB17 求解器或 PULSE 仿真。通过 **File → Start Page** 返回首页，或在 **Edit → Preferences…**（`Ctrl+,`）设置主题、语言和界面缩放。

**2DDWave-LGD Large** 可为大规模组合电路生成初始版图，并提供四种优化模式。[用 c432 试跑](#大规模组合电路布局布线)。

## 下载与安装

| 系统 | 最新稳定版 | 安装方式 |
| --- | --- | --- |
| Windows 10 及以上 · x64 | [下载安装程序](https://github.com/li-yangshuai/iFCN/releases/latest/download/iFCN-windows-x86_64-setup.exe) | 运行 `.exe`，按提示安装 |
| Ubuntu 24.04 · amd64 | [下载 DEB](https://github.com/li-yangshuai/iFCN/releases/latest/download/iFCN-ubuntu-24.04-amd64.deb) | 在下载目录运行 `sudo apt install ./iFCN-ubuntu-24.04-amd64.deb` |
| macOS 15 及以上 · Apple Silicon | [下载 DMG](https://github.com/li-yangshuai/iFCN/releases/latest/download/iFCN-macos-arm64.dmg) | 打开磁盘映像，将 `iFCN.app` 拖入 Applications |

macOS 版未捆绑 2DDWave-LGD 系列所需的 Python 后端。应用未经 Apple 公证，首次打开时系统可能要求确认。

**后台运行**　在支持系统托盘的桌面上，关闭主窗口或运行中的 PULSE 仿真窗口，iFCN 会静默收起到托盘，保留当前设计并继续计算。任务完成或停止时仍会通知。点击托盘图标恢复窗口，右键选择“退出 iFCN”可退出程序。退出前请先完成或取消正在运行的任务。在 **编辑 → 偏好设置… → 窗口行为** 中可以关闭此功能。无系统托盘时，关闭主窗口仍会按正常流程退出。

**版本提醒**　iFCN 默认在启动后通过 GitHub 后台检查稳定版，每 24 小时最多自动检查一次。发现新版本时弹出提醒，检查失败时保持静默。在 **Edit → Preferences… → Updates** 中可关闭自动检查，或随时从 **Help → Check for Updates…** 手动检查。

升级前请保存电路。点击 **Download and Install** 后，安装版会下载更新、校验 SHA-256 并安装。Ubuntu 需要系统授权，macOS 需要安装目录的写入权限。便携版需手动安装。

**模块栏字号**　在 **编辑 → 偏好设置 → 外观** 中可将 QCA 和 MolFCN 的模块栏字号从默认的 10 px 调大到 16 px。点击“应用”或“确定”即可保存。此选项只影响左侧“模块”页内的文字。

**画布预览**　在 QCA 和 MolFCN 画布右上角选择 **自动**，滚轮缩小到合适比例时显示逻辑门，放大后显示元胞。点 **元胞** 或 **逻辑门** 可固定当前标签页的预览方式，滚轮仍可缩放。小窗口可通过下拉按钮或 **视图 → 预览** 切换。切换预览不改变左侧编辑工具或电路数据。未识别为模块的部分仍显示元胞。

**反馈建议**　在 **帮助 → 联系我们** 中可提交 [GitHub Issue](https://github.com/li-yangshuai/iFCN/issues)，也可点击底部的[邮箱地址](mailto:2023010123@mail.hfut.edu.cn)写邮件，或选择“复制邮箱”。

## ChatFCN 设计助手

在 **FCN**、**MolFCN** 或 **32 路分子 FPGA** 中，选择 **工具 → ChatFCN** 或点击工具栏的对话图标，即可展开右侧整高栏。拖动分隔线调整宽度。每个设计标签页单独保留对话和草稿，收起侧栏后可继续。点击右上角的 **模型设置** 图标，填写兼容 Chat Completions 的完整接口地址、模型 ID 和服务要求的 API Key。远程地址使用 HTTPS，本机回环地址也支持 HTTP。

**模型与隐私**　可输入新模型 ID，或从对话输入框左下角的模型列表切换已用模型。所有标签页共享当前模型。应用在本机记住最近 12 个服务地址，每个地址最多 12 个模型名。API Key 只在本次进程内存中保留，仅用于向指定地址认证。改地址或重启后需重新输入。同一服务内换模型可以沿用密钥。默认只发送问题与系统提示，发送前可选择附加草稿、实验摘要或最近三轮对话。

可用 `fcnx_gui --chatfcn` 直接打开侧栏。从本机密钥管理器启动时，可指定 `IFCN_CHATFCN_ENDPOINT` 和 `IFCN_CHATFCN_MODEL`，使用 `--chatfcn-key-stdin` 从管道读入一行密钥。此模式拒绝在终端直接输入密钥，启动时不会自动向模型发送消息。

**分子电路**　在 MolFCN 的对话首页点击 **本地检查当前设计**，可查看 SIM(7) 单元、端口、时钟延迟和最多 8 组数字逻辑预览。运行原生 DB17 仿真后，在 **本地实验** 中点击 **检查当前设计**，可查看保持采样步、负载、残差及与数字逻辑不一致的首个样本。要与 SCERPA 4 对比，请在 PULSE 仿真窗口切换运行模式。Array32 页面可检查静态输入输出、LUT 输入延迟和已有编译验证结果。

在 **电路草稿** 中点击 **新标签页布线** 或 **新标签页编译**，分别调用 SIM(7) 路由器（8 秒搜索预算）或 Array32 内置编译流程。原标签页保留。**准备模型分析** 会勾选当前设计的摘要，点击 **发送** 才会提交。摘要不含文件路径、完整位流或原始波形。设计改变后，旧摘要不能再附加。

**QCA 离线试跑**　无需配置模型。在对话首页点击 **本地试跑 XOR2** 即可查看真值表。要比较两份电路，打开 **电路草稿**，选择“一位全加器”，点击 **锁定参考**，改选“多数门全加器”，点击 **检查逻辑**。在 **本地实验** 中选择算法或“两种算法对比”，运行布局和双稳态仿真。点击 **准备模型分析** 可预填诊断问题，核对后再发送。候选源码和版图均可在新标签页打开。

草稿逻辑检查支持单模块标量组合 Verilog，真值表最多 8 个输入，QCA 物理实验最多 3 个输入。需 Python 3.10+（可用 `IFCN_CHATFCN_PYTHON` 指定），物理实验还需构建 `ifcn_combinational_pnr`、`ifcn_physical_benchmark` 与 `ifcn_energy_analysis`。草稿逻辑检查和 QCA 物理实验会在本机应用数据目录的 `ChatFCN` 子目录保存源码和实验产物，点击 **结果目录** 可查看和管理。双稳态结果仅覆盖所列慢输入保持区，能耗为预览估算。

## 手工搭建 QCA 电路

从首页进入 **FCN → QCA Canvas**，在左侧 **Tiles** 选择逻辑门或导线，单击放入 5×5 时钟区。用 `R` 旋转、`F` 镜像、`Esc` 结束放置。勾选 **I/O pins** 可直接仿真单个门，拼接多个模块时关闭它，另用 **Input** 和 **Output** 指定电路端口。切回 **Cells** 可微调元胞，保存为 `.qca`。

手工放置元胞后，从左侧 **时钟** 或工具栏 **时钟区域** 的下拉菜单选择时钟方案。如果已有元胞的相位与方案不同，弹窗会显示受影响的元胞数量。选择 **同步相位**，按每个元胞所在的时钟区域更新相位，包括隐藏图层。选择 **保留相位**，只应用时钟方案。按 `Ctrl+Z` 可一次撤销本次操作。

在 **自动** 预览下，把 QCA 画布缩放到 80% 左右，就能看到门名和连线方向。蓝色箭头表示输入，橙色箭头表示输出。门名下的 `3 → 1` 表示三路输入、一路输出。选择 **元胞** 预览即可在同一倍率下检查单个元胞。旧版图若缺少门类型声明且形状有歧义，会保留元胞图。

映射后的 `.ifcn` 版图中，只有跨层走线从主层走线上方经过时，门级预览才标记 `CROSS`。同一时钟区内分开的走线按元胞位置绘制，同一侧的双箭头表示两条走线并排通过。右侧布局信息按跨层线段计数，可能与标有 `CROSS` 的时钟区数量不同。

**版图信息** 顶部的 **节点数** 包含输入和扇出节点，**逻辑门数** 统计与门、或门、多数门和非门。导出规则 2DDWave、USE 或 RES 版图时，`.ifcn` 只保存一个完整的时钟周期矩阵。非规则时钟仍按块保存。新版可读取旧文件，使用旧版软件的协作者需要更新后才能打开周期矩阵文件。

## 大规模组合电路布局布线

在 **FCN** 中打开 [c432.v](benchmarks/ISCAS85/c432.v)，选择 **布局布线 → 组合电路 → 2DDWave-LGD Large**。该模式在布线前规划行列顺序与端口，让所有输入同步启动。支持单比特信号组成的组合网表，解析后最多 8,255 个节点，包含输入和扇出。

iFCN 在布线、时钟和器件映射检查通过后打开初始版图。可保留初始版图，或在右侧 **版图信息** 中选择一种模式，点击 **优化** 在后台搜索。侧栏折叠时，从 **布局布线 → 优化目标** 选择。

| 优化模式 | 选择依据 |
| --- | --- |
| **交叉优先** | 优先减少交叉，交叉数相同时选面积更小的版图。 |
| **面积优先** | 优先缩小面积，面积相同时选交叉更少的版图。 |
| **均衡** | 在面积上限内减少交叉。默认上限为 CPU 面积优先方案的面积，由程序自动计算。 |
| **高质量（SA）** | 在 CPU 上运行三阶段模拟退火，综合优化面积、交叉数和线长，可能需要几分钟。 |

**均衡** 可将面积上限放宽 0% 到 100%。例如，CPU 面积优先方案占用 10,000 个时钟格，增幅设为 5% 时最多允许 10,500 格。

前三种模式的 **候选评估设备** 默认为 **自动**。解析出至少 256 个节点时，自动模式尝试用 CUDA 在 CPU 搜索后并行评估更多候选版图。节点较少或 CUDA 不可用时，自动模式使用 CPU。**CPU** 跳过额外搜索，**GPU** 在 CUDA 不可用时提示错误并保留当前版图。初始布局、校验和元胞映射均由 CPU 完成。

发行包未捆绑 Large 的 CUDA 求解器。要启用 **GPU**，请[从源码构建求解器](src/layout/backend/README.md#optional-cuda-refinement)（`-DIFCN_LARGE_CUDA=ON`）。Windows 版自带的 PULSE GPU 后端仅用于分子仿真。

对比栏显示实际评估设备，以及相对初始版图的面积和交叉数变化。使用 GPU 时，悬停可查看显卡型号及额外搜索是否改善了结果。iFCN 在 `<电路名>_large_2ddwave` 目录中为初始版图和每组优化设置分别保存 `.ifcn` 版图与 JSON 报告。在同一会话中选择已保存的方案并点 **查看**，即可在校验后重新打开。修改网表或另存到新路径后，请重新运行布局布线。物理仿真需单独运行。

启动页的 8,201 个节点来自 [EPFL 的 bar 电路](benchmarks/EPFL/bar.v)实测。超过 50 万个元胞时，软件默认打开只读门级预览，可缩放和切换优化方案。

小型电路可选 **2DDWave-LGD**，在保持输入同步的前提下压缩行列。两种方法分别保存结果。旧版 **LGD Max** 文件仍可打开，若“输入同步”显示“未对齐”，该版图仅供检查几何布局。

## 试跑 XOR2

1. 用 **File → Open** 打开 [XOR2 网表](benchmarks/TOY/xor2_demo.v)。需要编辑源码时，点击左侧的 **Verilog Source**。
2. 选择 **Place & Route → Combinational → Heuristic (GA+A\*)**，保留 **Automatic** 和 **USE**，点击 **Place & Route**。在 **Circuit Structure** 中切换 [Logic](doc/images/xor2-logic.png) 和 **Routed**，对照网表原理图和布线图。
3. 也可直接打开[现成的 XOR2 版图](results/Combinational/01-GA-USE/TOY/xor2_demo/GA-USE__TOY__xor2_demo.ifcn)。用 **Simulation → Start Bistable Simulation** 查看波形，再用 **Energy Analysis → Start Energy Analysis…** 查看逐周期能量与平均功率。两项运行完成后都会自动弹出结果窗口，状态栏显示文件路径。

**指定输入向量**　用 `Ctrl+F` 打开输入向量表，单击位值或粘贴二进制序列。表中每列是一个周期，粘贴时每行一组。选择双稳态或相干仿真，按 `Ctrl+Enter` 直接运行。支持导入带信号名且所有输入均启用的 QCADesigner 向量表。跨会话复用请另存为 iFCN 的 `.vt` 文件。

**仿真设置**　从 **Simulation → Simulation Settings…** 调节双稳态采样点数、迭代上限和收敛容差，或设置相干仿真的温度与弛豫时间。功耗分析单独设置这两个参数，默认同为 1 K 和 1 fs。功耗结果可切换热浴能量柱状图与残差折线图，点击 **Open waveform** 查看信号波形。

![iFCN 布局布线界面和组合电路算法](doc/images/layout-start-zh.png)

## 分子电路设计与 PULSE 仿真

1. 用 **New MolFCN Design** 新建版图，选择 **AND**，在画布上放置一个门。保存为 `.molfcn` 可保留版图、输入向量和仿真设置。用 **File → Open** 导入 `.qll`，用 **File → Export QLL Geometry…** 导出版图。
2. 若未配置本地模型，桌面版首次运行 PULSE 或原生 DB17 仿真时会通过 HTTPS 从都灵理工大学团队在 GitHub 上的 [SCERPA 仓库](https://github.com/vlsi-nanocomputing/SCERPA/tree/f2e21800bc2ea3571901d20fae467e22d909a36c/Database/17.ideal_zwitterionic)下载 `info.txt`、`ck1.txt` 和 `ck3.txt`（共约 7 KB）。iFCN 校验各文件的 SHA-256 值后在本地缓存，后续可离线仿真。下载时不会上传版图或输入向量。

   首次仿真需离线运行时，请提前解压 [SCERPA 4](https://github.com/vlsi-nanocomputing/SCERPA/archive/f2e21800bc2ea3571901d20fae467e22d909a36c.zip)，在 **File → Molecular Models…** 中选择根目录、`Database` 或 `17.ideal_zwitterionic`，或用 `IFCN_SCERPA_ROOT` 设置默认路径。自动下载或校验失败时，也可在弹出的对话框中选择本地目录。

3. 打开 **Simulation → Molecular Simulation…**（`F5`），编辑向量、输出负载和采样步。所有输入每周期同步更新一次。按顺序输入 `00`、`01`、`10`、`11`，单个 AND 门延迟一拍，预期读数为 `0 0 0 1`。DB17 采用准静态模型，每周期 28 步，步数不代表物理时间。两路探针判值不一致时显示 `X`。

### 逐格设计分子电路

从 **MolFCN → 元胞** 选择相位 0–3 或常量 C0、C1。单击空位放置，单击已有的有源元胞可改相位。按 `Esc` 后可拖动元胞，按 `Delete` 删除。输入、输出端口各占两个相邻位置，移动和删除时成对操作。也可以先从 **模块** 放置 SIM(7) 模板，再切换到 **元胞** 细调。

打开[手绘双排导线](doc/examples/manual-wire.molfcn)即可试跑。每排有 8 个有源元胞，每两个相邻元胞共用一个相位。输入 A 接相位 0，输出 Y 接相位 3。按 `F5`，确认 Y 延迟为 1 个周期。输入依次为 `0`、`1` 时，Y 应在一拍后依次读出 `0`、`1`。

自定义几何需要在 `F5` 中设置各输出延迟。PULSE 支持左、右侧输出。上、下侧输出可用 `F5` 运行原生 DB17 仿真。

### 运行 PULSE

[PULSE](src/molecular/pulse/) 是 iFCN 的分子电路求解器。发行包内置 CPU 动态库 `ifcn_pulse`，使用双精度 [FFTW 3](https://www.fftw.org/download.html)（[GPL-2.0-or-later](https://www.fftw.org/doc/License-and-Copyright.html)）。请先确认 Python 环境可用。

| 平台 | PULSE 运行环境 |
| --- | --- |
| Windows x64 | 安装包和便携 ZIP 均自带 Python、NumPy、预编译的 PULSE GPU 动态库和 cuFFT。使用 GPU 需要支持协作启动、计算能力达到 8.0 或更高的 NVIDIA 显卡和兼容驱动，无需另装 CUDA Toolkit 或编译器。 |
| Ubuntu 24.04 | 使用上面的 `apt install` 命令安装 DEB，系统会一并安装 Python、NumPy 和 FFTW 运行库。启用 GPU 还需兼容的 NVIDIA 显卡和驱动、`nvcc`、cuFFT 和主机 C++ 编译器。 |
| macOS | 仅支持 CPU。自行安装 Python 3.10 或更高版本及 NumPy。启动程序前将 `IFCN_MOLECULAR_PYTHON` 设为该解释器的绝对路径。 |

在 MolFCN 编辑器中选择 **仿真 → PULSE 仿真…**，或点击工具栏的 **PULSE**。模式下拉框默认为 **仅运行 PULSE**。选择当前设计或预设电路，点击 **运行仿真**。当前设计需为平面版图，输入向量为二进制，各输出延迟相同，每条输出通道设置 4 个负载位点。`F5` 仍运行原生 DB17 求解器。

在 Windows 和 Linux 上，**PULSE 计算设备** 可选 **自动**、**CPU** 或 **GPU**。默认的 **自动** 模式在分子数达到 3,000 时优先使用 GPU。想用 GPU 测试 NAND2 等小电路，请手动选择 **GPU**。若 CUDA 不可用，iFCN 会切换到 CPU 并在状态栏提示。设备选择仅影响 PULSE 的建模与求解，SCERPA 仍使用 CPU。

若有效输出仅占部分周期，单独运行 PULSE 后会优先显示 **有效输出**。在表格中选择一个采样点，可在下图查看附近三个周期的波形。点击 **完整波形** 可查看流水线填充过程。两种视图均保留原始步号，导出 CSV 时包含完整波形。

### 对照 SCERPA 与内部诊断

在同一窗口的模式下拉框中选择 **PULSE 与 SCERPA 4 对比**，选定 Wire、INV、AND2 或 NAND2，点击 **运行仿真**。默认现场计算 PULSE，并与随包保存的 SCERPA 4 参考电压对照。可导出两排探针的电压、逐步差值和截图。如需 **现场重算 SCERPA 4**，请在 Linux 上安装 GNU Octave 8.4.0，并在 **File → Molecular Models…** 中选择上述完整 SCERPA 4 解压目录（含 `SCERPA.m`）。将 `octave-cli` 加入 `PATH`，或用 `IFCN_OCTAVE` 指定其路径。

对于 8 位加法器等大电路，选择 **FFT 内部算法诊断** 可将 PULSE 与全场 FFT 对照。在 **大电路耗时对比** 中可查看 C17 和各加法器的[预存报告](src/molecular/pulse/runs/large/)。超时或超出内存上限时，报告记录的是停止时间。

使用相关方法和数据时，请引用 Ardesi 等关于 [SCERPA 算法](https://doi.org/10.1109/TCAD.2019.2960360)、[时钟仿真](https://doi.org/10.1109/TVLSI.2020.3045198)和 [DB17 电荷模型](https://doi.org/10.3390/electronics11020276)的论文。

### 交换块与布局布线

**可编程交换块**　通过 **MolFCN → 2×2 Switch** 打开示例。在 **Simulation → Digital Verification…** 选择直通、交换或广播，用 **Use These Vectors** 将配置送入分子仿真。两个输出均延迟 8 个周期。数字验证无需外部模型数据。

**32 路分子 FPGA**　在首页选择 **MolFCN → 32-lane FPGA**，或从 SIM(7) 工具栏的 FPGA 下拉菜单打开 32 路阵列。阵列在新标签页中打开，右侧可载入 12 个预设。在 **Logic Design** 中点击 LUT 编辑真值表，从输出端拖线到下一级输入。搭建普通二输入门时，A0 和 A1 接同一信号，B 接另一个信号。点击 PI 切换电平，PO 显示静态逻辑结果。

**可选的 16 路阵列**　将 `IFCN_MOLFCN_ROOT` 设为包含 `fpga_fabric/interactive_view.py` 的 MolFCN 工程目录，可用 `IFCN_FABRIC_PYTHON` 指定已安装该工程依赖的 Python。源码构建也会查找相邻的 `../molfcn`。缺少外部工具时，FPGA 主按钮直接打开内置的 32 路编辑器。

切换到 **SIM(7) Layout** 可查看原始四级阵列，双击定位模块，放大后右键切换配置端口。保存为 `.molfcn` 可保留 1,216 位配置和输入值。`.hex` 只含配置，QLL 只含固定几何。阵列验证采用数字模型，尚不支持全阵列 DB17 瞬态计算。

| FPGA 工具 | 用途 |
|---|---|
| **Compile Verilog…** | 导入[标量组合逻辑](benchmarks/fontes18/c17.v)，生成 32 路配置。按第 `k + 5288` 周期回读，最多 16 个输入时穷举，更多输入时抽测 4,096 帧。用 **Port Map…** 核对引脚。 |
| **Tools → Mapping Strategy** | 选择固定顺序、合法布局搜索或交叉优化。安装 Yosys 和 ABC 后可启用论文的综合流程。 |
| **Tools → Plan Multipass Execution…** | 为新电路规划分区、检查位置和主机输入输出，估算配置与数据传输量。仅生成计划。 |
| **Array Experiments…** | 对比 12 个预设的延迟配平效果，或重放 2,048 路阵列的 20 个单遍和 9 个多遍实验。调整批量大小可比较传输量。选 **Remap baseline** 可基于单遍布局重新布线，**Copy Markdown** 可复制实验表格。 |

编译失败或取消时保留当前设计。**View → Show Unused Connections** 可显示未参与输出计算的连线。实验重放使用归档配置和参考逻辑，无需连接 FPGA 板卡。

**自动布局布线**　用 **Tools → Place & Route…** 选择内置电路或[小型单模块标量组合网表](benchmarks/TOY/xor2_demo.v)。通过端口、周期对齐和真值表检查后，版图才会更新。可通过撤销恢复原设计。分子波形需另行仿真。

发行包内置 SIM(7) 布局布线工具。直接从源码运行时，可在 Python 3.10 及以上环境中执行 `python -m pip install "ortools>=9.12,<10"`，从该环境启动 iFCN。也可用 `IFCN_MOLECULAR_PYTHON` 指定解释器。

## 电路与结果

- [benchmarks/](benchmarks/) 收录 227 份 HDL 输入，按测试集分类，并列出来源。
- [results/](results/) 按电路类型、算法、测试集和电路保存 379 份 FCN 版图。各算法的表格列出运行结果及波形检查情况。部分输出与预期不符，时序电路采样也不足以验证多周期行为。
- [PULSE 实验电路](results/PULSE/) 收录 52 份 QLL 版图、[输入与采样设置](results/PULSE/stimuli.json)和[八个电路的读数](results/PULSE/table_I/readouts.tsv)。打开 QLL 只导入几何与时钟信息，复现实验还需对应的输入向量和探针设置。

<a id="quickstart"></a>
<details>
<summary>在 Ubuntu 24.04 上从源码编译</summary>

```bash
sudo apt update
sudo apt install -y build-essential cmake git pkg-config qtbase5-dev libqt5svg5-dev \
  libboost-all-dev graphviz libgraphviz-dev python3-dev python3-venv python3-numpy libfftw3-dev
git clone https://github.com/li-yangshuai/iFCN.git
cd iFCN
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DIFCN_BUILD_TESTS=OFF -DIFCN_REQUIRE_PULSE_LIBRARY=ON
cmake --build build -j2
./build/fcnx_gui
```

如需 2DDWave-LGD 或 2DDWave-LGD Large，请按[后端说明](src/layout/backend/README.md)编译 Python 扩展和布局布线工具。

</details>

## 参考文献

打开 **帮助 → 研究时间线…**（**Help → Research Timeline…**），按工作区查找论文。**QCA** 页收录 iFCN 布局布线、元胞映射等工作，**分子 FCN** 页收录 SCERPA 及 DB17 模型相关论文。各页按首次发表时间从新到旧排列，可复制引用或 BibTeX，也可打开原文和相关源码。

| 方法 | 论文 | DOI |
| --- | --- | --- |
| [时序电路](src/layout/ifcn_paper_cyclic_pnr.cpp) | IJCTA, 2026 | [10.1002/cta.70724](https://doi.org/10.1002/cta.70724) |
| [元胞级映射](src/mapping/mapping.cpp) | International Journal of Electronics 113(8), 1492–1517, 2026 | [10.1080/00207217.2026.2630811](https://doi.org/10.1080/00207217.2026.2630811) |
| [iFCN](src/layout/algorithms/irregularLayout.cpp) | TCAS-I 73(2), 1196–1208, 2026（2025 年在线发表） | [10.1109/TCSI.2025.3599115](https://doi.org/10.1109/TCSI.2025.3599115) |
| [GA+A\*](src/layout/algorithms/genetic.cpp) | TCAS-I 69(11), 4619–4631, 2022 | [10.1109/TCSI.2022.3197450](https://doi.org/10.1109/TCSI.2022.3197450) |
| [SCERPA DB17](https://github.com/vlsi-nanocomputing/SCERPA/tree/f2e21800bc2ea3571901d20fae467e22d909a36c/Database/17.ideal_zwitterionic) | Y. Ardesi et al., Electronics 11(2), 276, 2022 | [10.3390/electronics11020276](https://doi.org/10.3390/electronics11020276) |
| [Spars（iFCN 前身）](https://wdzxy.hfut.edu.cn/2022/0828/c11308a282182/page.htm) | TCAS-II 68(4), 1233–1237, 2021 | [10.1109/TCSII.2020.3039532](https://doi.org/10.1109/TCSII.2020.3039532) |
| [Clocked SCERPA](https://github.com/vlsi-nanocomputing/SCERPA) | Y. Ardesi et al., TVLSI 29(3), 558–567, 2021 | [10.1109/TVLSI.2020.3045198](https://doi.org/10.1109/TVLSI.2020.3045198) |
| [SCERPA](https://github.com/vlsi-nanocomputing/SCERPA) | Y. Ardesi et al., TCAD 39(10), 2749–2760, 2020 | [10.1109/TCAD.2019.2960360](https://doi.org/10.1109/TCAD.2019.2960360) |
| [仿真对象模型](src/simulation/Model.hpp) | Electronics Letters 55(24), 1286–1288, 2019 | [10.1049/el.2019.1861](https://doi.org/10.1049/el.2019.1861) |
| [功耗分析](src/power/EnergyAnalysis.hpp) | QCADesigner-E, 2018 | [10.1109/TCAD.2018.2789782](https://doi.org/10.1109/TCAD.2018.2789782) |

iFCN 原创源码采用 [MIT 许可证](LICENSE)，完整图形界面程序按 [GPL-3.0-or-later](src/packaging/GPL-3.0.txt) 分发。另见[第三方声明](NOTICE)。
