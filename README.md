# iFCN

**简体中文** · [English](README.en.md) · [发行说明与源码](https://github.com/li-yangshuai/iFCN/releases/latest) · [界面指南](doc/README.md)

iFCN 是一款基于 Qt 的场耦合纳米电路设计工具。你可以从 Verilog 网表自动布局布线，也可以手工编辑 QCA 元胞版图，再运行物理仿真、查看波形和估算功耗。

## 下载与安装

| 系统 | 最新稳定版 | 安装方式 |
| --- | --- | --- |
| Windows 10 及以上 · x64 | [下载安装程序](https://github.com/li-yangshuai/iFCN/releases/latest/download/iFCN-windows-x86_64-setup.exe) | 运行 `.exe`，按提示安装 |
| Ubuntu 24.04 · amd64 | [下载 DEB](https://github.com/li-yangshuai/iFCN/releases/latest/download/iFCN-ubuntu-24.04-amd64.deb) | 在下载目录运行 `sudo apt install ./iFCN-ubuntu-24.04-amd64.deb` |
| macOS 15 及以上 · Apple Silicon | [下载 DMG](https://github.com/li-yangshuai/iFCN/releases/latest/download/iFCN-macos-arm64.dmg) | 打开磁盘映像，将 `iFCN.app` 拖入 Applications |

macOS 版仅含原生算法，未捆绑 2DDWave-LGD 和 LGD Max 所需的 Python 后端。应用未经 Apple 公证，首次打开时系统可能要求确认。

从 **v0.10** 起，选择 **Help → Check for Updates…** 可检查 GitHub 上的新稳定版。若有适合本机的更新，先保存电路，再点击 **Download and Install**。安装版会自动下载、校验 SHA-256 并安装。Ubuntu 需要系统授权，macOS 需要安装目录的写入权限。便携版需手动完成安装。

通过 **Help → Contact Us…** 可在 [GitHub Issues](https://github.com/li-yangshuai/iFCN/issues) 上反馈问题或提出建议。内容提交后会公开。

## 试跑 XOR2

1. 用 **File → Open** 打开 [XOR2 网表](benchmarks/TOY/xor2_demo.v)。需要编辑源码时，点击左侧的 **Verilog Source**。
2. 选择 **Place & Route → Combinational → Heuristic (GA+A\*)**，保留 **Automatic** 和 **USE**，点击 **Place & Route**。在 **Circuit Structure** 中切换 [Logic](doc/images/xor2-logic.png) 和 **Routed**，对照网表原理图和布线图。
3. 也可直接打开[现成的 XOR2 版图](results/Combinational/01-GA-USE/TOY/xor2_demo/GA-USE__TOY__xor2_demo.ifcn)。用 **Simulation → Start Bistable Simulation** 查看波形，再用 **Energy Analysis → Start Energy Analysis…** 查看逐周期能量与平均功率。两项运行完成后都会自动弹出结果窗口，状态栏显示文件路径。

**指定输入向量**　用 `Ctrl+F` 打开输入向量表，单击位值或粘贴二进制序列。表中每列是一个周期，粘贴时每行一组。选择双稳态或相干仿真，按 `Ctrl+Enter` 直接运行。支持导入带信号名且所有输入均启用的 QCADesigner 向量表。跨会话复用请另存为 iFCN 的 `.vt` 文件。

**仿真设置**　从 **Simulation → Simulation Settings…** 调节双稳态采样点数、迭代上限和收敛容差，或设置相干仿真的温度与弛豫时间。功耗分析单独设置这两个参数，默认同为 1 K 和 1 fs。功耗结果可切换热浴能量柱状图与残差折线图，点击 **Open waveform** 查看信号波形。

![iFCN 布局布线界面和组合电路算法](doc/images/layout-start.png)

## 电路与结果

- [benchmarks/](benchmarks/) 收录 227 份 HDL 输入，按测试集分类，并列出来源。
- [results/](results/) 按电路类型、算法、测试集和电路保存 379 份版图。各算法的表格列出运行结果及波形检查情况。部分输出与预期不符，时序电路采样也不足以验证多周期行为。

<a id="quickstart"></a>
<details>
<summary>在 Ubuntu 24.04 上从源码编译</summary>

```bash
sudo apt update
sudo apt install -y build-essential cmake git pkg-config qtbase5-dev libqt5svg5-dev \
  libboost-all-dev graphviz libgraphviz-dev python3-dev python3-venv
git clone https://github.com/li-yangshuai/iFCN.git
cd iFCN
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DIFCN_BUILD_TESTS=OFF
cmake --build build -j2
./build/fcnx_gui
```

如需 2DDWave-LGD 或 LGD Max，请按[后端说明](src/layout/backend/README.md)编译 Python 扩展。

</details>

## 参考文献

打开 **帮助 → 研究时间线…**（**Help → Research Timeline…**），从新到旧查看各项工作的作者、贡献和源码，复制引用或 BibTeX。

| 方法 | 论文 | DOI |
| --- | --- | --- |
| [时序电路](src/layout/ifcn_paper_cyclic_pnr.cpp) | IJCTA, 2026 | [10.1002/cta.70724](https://doi.org/10.1002/cta.70724) |
| [元胞级映射](src/mapping/mapping.cpp) | International Journal of Electronics 113(8), 1492–1517, 2026 | [10.1080/00207217.2026.2630811](https://doi.org/10.1080/00207217.2026.2630811) |
| [iFCN](src/layout/algorithms/irregularLayout.cpp) | TCAS-I 73(2), 1196–1208, 2026（2025 年在线发表） | [10.1109/TCSI.2025.3599115](https://doi.org/10.1109/TCSI.2025.3599115) |
| [GA+A\*](src/layout/algorithms/genetic.cpp) | TCAS-I 69(11), 4619–4631, 2022 | [10.1109/TCSI.2022.3197450](https://doi.org/10.1109/TCSI.2022.3197450) |
| [Spars（iFCN 前身）](https://wdzxy.hfut.edu.cn/2022/0828/c11308a282182/page.htm) | TCAS-II 68(4), 1233–1237, 2021 | [10.1109/TCSII.2020.3039532](https://doi.org/10.1109/TCSII.2020.3039532) |
| [仿真对象模型](src/simulation/Model.hpp) | Electronics Letters 55(24), 1286–1288, 2019 | [10.1049/el.2019.1861](https://doi.org/10.1049/el.2019.1861) |
| [功耗分析](src/power/EnergyAnalysis.hpp) | QCADesigner-E, 2018 | [10.1109/TCAD.2018.2789782](https://doi.org/10.1109/TCAD.2018.2789782) |

iFCN 原创源码采用 [MIT 许可证](LICENSE)，完整图形界面程序按 [GPL-3.0-or-later](src/packaging/GPL-3.0.txt) 分发。另见[第三方声明](NOTICE)。
