# iFCN

[简体中文](README.md) · **English** · [Release notes and source](https://github.com/li-yangshuai/iFCN/releases/latest) · [Interface guide](doc/README.md)

iFCN is a Qt desktop application for field-coupled nanocircuit design. Generate a layout from a Verilog netlist or edit QCA cells by hand, then run physical simulations, inspect waveforms and estimate power.

## Download and install

| System | Latest stable release | Installation |
| --- | --- | --- |
| Windows 10 or later · x64 | [Download installer](https://github.com/li-yangshuai/iFCN/releases/latest/download/iFCN-windows-x86_64-setup.exe) | Run the `.exe` and follow the prompts |
| Ubuntu 24.04 · amd64 | [Download DEB](https://github.com/li-yangshuai/iFCN/releases/latest/download/iFCN-ubuntu-24.04-amd64.deb) | In your download folder, run `sudo apt install ./iFCN-ubuntu-24.04-amd64.deb` |
| macOS 15 or later · Apple Silicon | [Download DMG](https://github.com/li-yangshuai/iFCN/releases/latest/download/iFCN-macos-arm64.dmg) | Open the disk image and drag `iFCN.app` to Applications |

The macOS package includes only the native algorithms. The Python backend for 2DDWave-LGD and LGD Max is separate. Apple has not notarized the app, so macOS may ask for approval on first launch.

Starting with **v0.10**, choose **Help → Check for Updates…** to check GitHub for stable releases. If an update is available for your system, save your work and click **Download and Install**. The installed app downloads the package, verifies its SHA-256 checksum and installs it automatically. Ubuntu requires system authorization. On macOS, you need write access to the installation folder. Portable builds require manual installation.

Choose **Help → Contact Us…** to report a bug or suggest a feature on [GitHub Issues](https://github.com/li-yangshuai/iFCN/issues). Reports become public when you submit them.

## Try XOR2

1. Open the [XOR2 netlist](benchmarks/TOY/xor2_demo.v) with **File → Open**. To edit the netlist, select **Verilog Source** in the left sidebar.
2. Choose **Place & Route → Combinational → Heuristic (GA+A\*)**, keep **Automatic** and **USE**, then click **Place & Route**. In **Circuit Structure**, switch between [Logic](doc/images/xor2-logic.png) and **Routed** to compare the input netlist with the layout.
3. You can also open the [completed XOR2 layout](results/Combinational/01-GA-USE/TOY/xor2_demo/GA-USE__TOY__xor2_demo.ifcn) directly. Choose **Simulation → Start Bistable Simulation** to view waveforms, then **Energy Analysis → Start Energy Analysis…** to inspect energy per cycle and average power. Each run opens its results and shows the file path in the status bar.

**Input vectors**  Press `Ctrl+F` to edit bits or paste binary vectors. Each column represents one cycle. Paste one vector per line. Choose Bistable or Coherence and press `Ctrl+Enter` to run. You can import named QCADesigner tables with all inputs active. Save an iFCN `.vt` file to reuse the vectors in another session.

**Simulation settings**  Choose **Simulation → Simulation Settings…** to adjust the bistable sample count, iteration limit and tolerance, or the coherence temperature and relaxation time. Energy analysis has separate temperature and relaxation settings. Both default to 1 K and 1 fs. Switch between bath energy bars and the residual plot, or choose **Open waveform** to inspect the signals.

![iFCN placement and routing interface with combinational algorithms](doc/images/layout-start.png)

## Circuits and results

- [benchmarks/](benchmarks/) contains 227 HDL inputs grouped by benchmark suite, with sources.
- [results/](results/) groups 379 layouts by circuit type, algorithm, suite and circuit. Each algorithm has a table of runs and waveform checks. Some outputs differ from expectations, and the sequential traces do not establish multi-cycle correctness.

<a id="quickstart"></a>
<details>
<summary>Build from source on Ubuntu 24.04</summary>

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

For 2DDWave-LGD or LGD Max, follow the [backend guide](src/layout/backend/README.md) to build the Python extension.

</details>

## References

Open **Help → Research Timeline…** to browse authors and contributions from newest to oldest, follow source links and copy citations or BibTeX.

| Method | Publication | DOI |
| --- | --- | --- |
| [Sequential circuits](src/layout/ifcn_paper_cyclic_pnr.cpp) | IJCTA, 2026 | [10.1002/cta.70724](https://doi.org/10.1002/cta.70724) |
| [Cell-level mapping](src/mapping/mapping.cpp) | International Journal of Electronics 113(8), 1492–1517, 2026 | [10.1080/00207217.2026.2630811](https://doi.org/10.1080/00207217.2026.2630811) |
| [iFCN](src/layout/algorithms/irregularLayout.cpp) | TCAS-I 73(2), 1196–1208, 2026 (online in 2025) | [10.1109/TCSI.2025.3599115](https://doi.org/10.1109/TCSI.2025.3599115) |
| [GA+A\*](src/layout/algorithms/genetic.cpp) | TCAS-I 69(11), 4619–4631, 2022 | [10.1109/TCSI.2022.3197450](https://doi.org/10.1109/TCSI.2022.3197450) |
| [Spars (iFCN predecessor)](https://wdzxy.hfut.edu.cn/2022/0828/c11308a282182/page.htm) | TCAS-II 68(4), 1233–1237, 2021 | [10.1109/TCSII.2020.3039532](https://doi.org/10.1109/TCSII.2020.3039532) |
| [Simulation object model](src/simulation/Model.hpp) | Electronics Letters 55(24), 1286–1288, 2019 | [10.1049/el.2019.1861](https://doi.org/10.1049/el.2019.1861) |
| [Energy analysis](src/power/EnergyAnalysis.hpp) | QCADesigner-E, 2018 | [10.1109/TCAD.2018.2789782](https://doi.org/10.1109/TCAD.2018.2789782) |

iFCN's original code uses the [MIT license](LICENSE). The combined GUI executable is distributed under [GPL-3.0-or-later](src/packaging/GPL-3.0.txt). See [third-party notices](NOTICE).
