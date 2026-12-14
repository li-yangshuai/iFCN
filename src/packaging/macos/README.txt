iFCN for macOS 15 or later — Apple Silicon (arm64)

Drag iFCN.app to Applications, then launch it. Qt, Graphviz, and their native
runtime dependencies are included. You can run iFCN without Homebrew.
This build has an ad-hoc integrity signature only. It is not signed with an
Apple Developer ID or notarized. macOS may require approval in System Settings
> Privacy & Security when opening an app downloaded from the Internet.

Choose Help > Check for Updates to install a newer release. Save your circuits
outside the app bundle. The updater verifies the disk image and replaces the
app after it closes. If you cannot write to the installation folder, install
the downloaded disk image manually.

In Finder, right-click iFCN.app and select Show Package Contents. Open a
layout from Contents/Resources/results with File > Open. The interface guide
is in Contents/Resources/doc. Check the project repository for the full
simulation results. Some combinational outputs differ from the expected
values, and sequential traces only show sampled behavior.

This package includes heuristic and random-clock placement and routing, editing,
mapping, compaction, simulation, visualization, and native command-line tools.
To report mapping metrics, run the command below.

  /Applications/iFCN.app/Contents/Resources/bin/ifcn_mapping_metrics circuit.ifcn

The optional classical Python 2DDWave backend and the external Yosys/Z3 RTL
toolchain are not embedded in this macOS package. Build the Python backend from
the matching source release using the instructions in README.en.md. Native
algorithms and viewing the supplied fixed-clock/sequential examples work without
Python, Yosys, or Z3.

macOS 15 及更新版本，Apple Silicon（arm64）

将 iFCN.app 拖入 Applications 后启动。Qt、Graphviz 与本地运行库已包含，
目标机器无需安装 Homebrew。本包仅有本地完整性签名，没有 Apple Developer ID
签名或公证；首次运行时，系统可能要求在“系统设置 > 隐私与安全性”批准打开。

在 Finder 中右键 iFCN.app，选择“显示包内容”。通过 File > Open 打开
Contents/Resources/results 中的版图。界面说明位于 Contents/Resources/doc。
完整仿真结果见项目仓库。部分组合电路输出与预期不符，时序波形仅供采样参考。

本包包含本地启发式与不规则时钟布局布线、编辑、映射、收缩、仿真及命令行工具。
可选经典 Python 2DDWave 后端、外部 Yosys/Z3 工具链需按同版本源码说明另行安装；
本地算法以及查看固定时钟、时序示例不依赖这些工具。
