"""Human-readable views of the paired and portfolio tables."""

import xlsxwriter as xl
from collect import read

W = xl.Workbook("TopoWave.xlsx")
W.set_properties(
    {
        "title": "TopoWave | 2DDWave 全集测试",
        "comments": "Numeric data originate in layouts.csv, comparison.csv and timings.csv.",
    }
)


def fmt(**kw):
    return W.add_format(dict(font_name="Microsoft YaHei", font_size=10, valign="vcenter", **kw))


title = fmt(bold=True, bg_color="#122B43", font_color="white", align="left", indent=1)
note = fmt(bg_color="#E9F1F7", font_color="#24405A", align="left", indent=1)
hdr = fmt(bold=True, bg_color="#205A75", font_color="white", align="center")
style = {}


def form(kind, i):
    key = (kind, i % 2)
    if key not in style:
        color = "#0F6952" if kind == "%" else "#192D40"
        style[key] = fmt(
            bg_color=["#FFFFFF", "#F2F6FA"][i % 2],
            font_color=color,
            num_format={
                "n": "#,##0",
                "%": "0.00%;[Red](0.00%);0.00%",
                "s": "0.0000",
                "x": '0.00"×"',
            }.get(kind, "General"),
            align="right" if kind != "t" else "left",
            indent=1,
        )
    return style[key]


def sheet(name, desc, columns, rows, fix=2):
    ws = W.add_worksheet(name)
    ws.hide_gridlines(2)
    ws.set_zoom(85)
    ws.set_tab_color("#19846F" if name in ["超限十例", "同批计时", "推荐版图"] else "#23577B")
    ws.set_row(0, 30)
    ws.set_row(1, 26)
    ws.set_row(2, 25)
    ws.merge_range(
        0, 0, 0, len(columns) - 1, "TopoWave     /     " + name + "     ·     2DDWave", title
    )
    ws.merge_range(1, 0, 1, len(columns) - 1, desc, note)
    ws.freeze_panes(3, fix)
    for j, (key, label, k, w) in enumerate(columns):
        ws.set_column(j, j, w)
        ws.write(2, j, label, hdr)
    for i, x in enumerate(rows):
        ws.set_row(i + 3, 20)
        for j, (key, label, k, w) in enumerate(columns):
            v = x[key]
            if v != "" and k != "t":
                v = float(v) / (100 if k == "%" else 1)
            ws.write(i + 3, j, v, form(k, i))
    ws.autofilter(2, 0, len(rows) + 2, len(columns) - 1)
    ws.repeat_rows(0, 2)
    ws.set_landscape()
    ws.fit_to_pages(1, 0)
    return ws


goals = {"area": "面积优先", "cross": "交叉优先", "balance": "均衡"}


def localized(rows):
    for x in rows:
        x["objective"] = goals[x["objective"]]
    return rows


def cols(s):
    return [(a, b, c, int(d)) for a, b, c, d in (x.split(":") for x in s.split())]


first = cols("case:电路:t:26 objective:目标:t:13 nodes:节点数:n:13")
size = cols("width:宽:n:11 height:高:n:11 area:面积（tile）:n:19")
paired = (
    first
    + size
    + cols(
        "reduction_area_pct:面积降幅:%:14 crossings:交叉:n:16 reduction_crossings_pct:交叉降幅:%:14 wire_length:线长（tile）:n:19 critical_path:CP（tile）:n:15 template_cells:模板元胞:n:20 ref_area:参考面积:n:19 ref_crossings:参考交叉:n:17 ref_id:参考编号:n:12 hybrid_id:选中编号:n:12 checks:通过项:n:11 hybrid_file:压缩路径:t:46"
    )
)
pairs = localized(read("comparison.csv"))
sheet(
    "超限十例",
    "同一稀疏求解器下，64 个混合候选对照 4 个 CPU 起点。正值表示降幅。均衡方案限制面积不超过 CPU 面积优先解。",
    paired,
    localized(read("large10.csv")),
)
sheet(
    "同批计时",
    "同一批 64 个候选，预热后三轮中位数。含 CUDA 传输和分配，仅计试排。",
    cols(
        "name:电路:t:20 n:节点数:n:13 candidates:候选:n:10 repetitions:轮数:n:10 cpu1_median_s:单线程（s）:s:17 cpu8_median_s:8线程（s）:s:17 gpu_median_s:GPU（s）:s:16 speedup_vs_cpu8:对8线程:x:15 speedup_vs_cpu1:对单线程:x:15"
    ),
    read("timings.csv"),
    1,
)
sheet(
    "推荐版图",
    "可交付版图索引。previous 指上轮，sparse64 指本轮。每行来自同一份完整解，元胞来源 native 为原生实测、template 为模板计数。",
    first
    + cols("origin:版本:t:17")
    + size
    + cols(
        "crossings:交叉:n:16 wire_length:线长（tile）:n:18 critical_path:CP:n:14 cells:元胞:n:18 cell_source:元胞来源:t:16 area_cap:面积上限:n:18 original_goal:原目标:t:14 route:路径:t:75"
    ),
    localized(read("recommended.csv")),
)
sheet(
    "组合电路",
    "190 个原始组合输入，三个目标。参考组和混合组使用不同的候选集。",
    paired,
    [x for x in pairs if x["group"] != "cut33"],
)
sheet(
    "时序切分", "33 个切分样例仅验证组合部分。", paired, [x for x in pairs if x["group"] == "cut33"]
)
sheet(
    "上轮对照",
    "仅在同一份 HDL、同一目标下比较上轮 GPU 与本轮混合搜索。两轮候选预算不同。",
    first
    + cols(
        "previous_gpu_area:上轮面积:n:17 area:本轮面积:n:17 reduction_vs_previous_area_pct:面积降幅:%:15 previous_gpu_crossings:上轮交叉:n:17 crossings:本轮交叉:n:17 reduction_vs_previous_crossings_pct:交叉降幅:%:15"
    ),
    [x for x in pairs if x["group"] == "other180"],
)
sheet(
    "映射与检查",
    "原生元胞列留空表示仅完成模板计数。同一版图可由多个目标选中。",
    first
    + cols(
        "method:方法:t:16 candidate:编号:n:10 template_cells:模板元胞:n:20 native_cells:原生元胞:n:19 checks:通过项:n:10 archive_path:归档路径:t:52"
    ),
    localized(read("layouts.csv")),
)
sheet(
    "文件清单",
    "227 份 HDL，时序切分不增加源文件数量。最后一列为此前闭环测试状态。",
    cols(
        "case:电路:t:32 category:类别:t:18 group:本次分组:t:18 nodes:节点:n:14 result:本次结果:t:30 checks:检查项:n:12 candidates:候选数:n:11 source:原始路径:t:68 earlier_sequential:已有时序记录:t:28"
    ),
    read("coverage.csv"),
)
W.close()
