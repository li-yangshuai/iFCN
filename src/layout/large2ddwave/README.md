# iFCN 大规模 2DDWave 布局布线

这里有两个入口。桌面端对单个电路生成可编辑的版图。论文第三章 F 节的稀疏求解器用于大网表实验，按线段保存结果。两条路径共用网表解析、起点构造和门级检查，各自保留搜索预算、数值范围和输出格式。

| 用途 | 入口 | 搜索与输出 |
| --- | --- | --- |
| iFCN 桌面与命令行 | [large_2ddwave.py](../backend/src/algorithm/main/large_2ddwave.py) → [RankOptimizer.cpp](RankOptimizer.cpp) | 显式扇出后最多 8,255 个节点。支持 initial、area、cross、balance，按需调用 CUDA 精修。输出常规 iFCN 版图。 |
| 论文稀疏实验 | [运行说明](../../../tests/benchmarks/large_2ddwave_sparse/README.md) → [solve.cpp](../../../tests/benchmarks/large_2ddwave_sparse/solve.cpp) | 4 个起点、每个 16 个候选。GPU 批量试排，CPU 复算、压缩和选解。解析上限为 1,000,000 个节点，论文最大实测为 580,667 个节点。 |

## 对照论文读代码

| 内容 | 对应实现 |
| --- | --- |
| A 节的输入对齐与端口，D 节的起点 | [large_wave_plan.py](../backend/src/algorithm/src/large_wave_plan.py) 保留 ALAP 排序、端口和连线编号。[WaveOrders.h](WaveOrders.h) 执行两次反向 DFS，用反转数选择两个深度加权起点，并构造反向优先起点。稀疏版用 128 位整数计算深度得分。 |
| B 节的交叉更新 | [RankMoves.h](RankMoves.h) 维护桌面端的交叉计数。[Candidates.cpp](sparse/Candidates.cpp) 直接计算相邻换序的交叉增量，避免先枚举全部线对。 |
| C 节的轨道分配 | [TrackPacking.h](TrackPacking.h) 处理输入同步、试排和压缩。[Packing.cpp](sparse/Packing.cpp) 用区间最大值查询分配轨道，在压缩后按列扫描复核交叉。 |
| E 节的搜索与桌面端的关系 | [LegacySearch.h](LegacySearch.h) 保留未指定目标时的兼容搜索。显式目标由 [ObjectiveSearch.h](ObjectiveSearch.h) 和 [CrossingRefinement.h](CrossingRefinement.h) 处理。论文的三阶段 SA 由论文实验工程的 `crossing_optimization/plan.py` 调度，不能从桌面默认目标复现其预算。 |
| F 节的稀疏并行搜索 | [Seed.cpp](sparse/Seed.cpp) 读取并检查种子和端口组。[SparseSearch.h](sparse/SparseSearch.h) 定义网表、候选和评分接口。[trial_gpu.cu](sparse/trial_gpu.cu) 并行试排。[Selection.cpp](sparse/Selection.cpp) 筛选候选并按面积、交叉或均衡目标选解。 |

桌面端的 [CudaRefinement.h](CudaRefinement.h) 和 [CudaPacking.cu](CudaPacking.cu) 只在启用 CUDA 的可执行文件中使用。稀疏实验使用独立内核，面积、线长和交叉数均按 64 位整数处理。

## 复核结果

在配置好 iFCN 的仓库根目录运行。第一组检查无需 GPU，第二组需要已有的 CUDA 和 iFCN Python 环境。

```bash
cmake --build build --target large_2ddwave_sparse_tests
ctest --test-dir build -R '^large_2ddwave_sparse_regression$' --output-on-failure

runner=tests/benchmarks/large_2ddwave_sparse
out=$(mktemp -d)
bash "$runner/reproduce.sh" "$out/smoke" smoke
cat "$out/smoke/results/too_large/selected.csv"
```

在论文的 `IWLS93/too_large` 输入中，均衡解应为候选 25，尺寸 9,016 × 8,686，面积 78,312,976，交叉数 6,248,022。比较时要用同一份输入和端口。计时受机器负载影响，回归检查只比较候选评分、选解和坐标文件。

稀疏实验的 `.layout` 记录节点坐标和出线方向，`.route` 记录线段。使用 [check.py](../../../tests/benchmarks/large_2ddwave_sparse/check.py) 做门级检查或受限展开。对于超大电路，请保留线段表示。
