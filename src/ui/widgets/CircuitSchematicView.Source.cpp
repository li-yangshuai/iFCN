// Include before Qt headers: the parser uses "emit" for its expression visitor.
#include "parsing/scalarExpression.h"
#include "ui/widgets/CircuitSchematicView.h"
#include <algorithm>
#include <map>
#include <set>
#include <sstream>

namespace {
void arrangeLogicGraph(QVector<CircuitSchematicView::NodeRecord> &nodes,
                       QVector<CircuitSchematicView::EdgeRecord> &edges)
{
    // The parser visits drivers first, so x already holds each gate's logic depth.
    int last = 0;
    for (const auto &node : nodes) last = qMax(last, node.gridPos.x());
    QVector<QVector<int>> columns(last + 1), parents(nodes.size()), children(nodes.size());
    for (const auto &node : nodes)
        columns[node.type == "output" ? last : node.gridPos.x()].append(node.index);
    for (const auto &edge : edges) {
        parents[edge.sink].append(edge.source);
        children[edge.source].append(edge.sink);
    }

    // Order neighboring columns by the average row of connected gates.
    // Stable ties preserve the parser's order for symmetric subcircuits.
    QVector<double> row(nodes.size());
    for (int direction : {1, -1, 1}) {
        const auto &neighbors = direction > 0 ? parents : children;
        for (int level = direction > 0 ? 0 : last; level >= 0 && level <= last; level += direction) {
            auto &column = columns[level];
            for (int id : column) {
                if (neighbors[id].isEmpty()) continue;
                double sum = 0;
                for (int other : neighbors[id]) sum += nodes[other].gridPos.y();
                row[id] = sum / neighbors[id].size();
            }
            std::stable_sort(column.begin(), column.end(), [&](int a, int b) { return row[a] < row[b]; });
            for (int i = 0; i < column.size(); ++i)
                nodes[column[i]].gridPos = {level * 2, 2 * i - column.size() + 1};
        }
    }

    // Leave one channel between levels for bends. Longer wires bypass gates
    // above or below every intervening column and enter the destination at left.
    for (auto &edge : edges) {
        const auto a = nodes[edge.source].gridPos;
        const auto b = nodes[edge.sink].gridPos;
        const QPoint out = a + QPoint(1, 0), in = b - QPoint(1, 0);
        edge.routePath = {a, out};
        int span = 0;
        for (int level = a.x() / 2 + 1; level < b.x() / 2; ++level)
            span = qMax(span, columns[level].size());
        if (span > 0) {
            const int lane = qAbs(a.y()) >= span ? a.y() : (a.y() + b.y() < 0 ? -span : span);
            edge.routePath << QPoint(out.x(), lane) << QPoint(in.x(), lane);
        }
        edge.routePath << in << b;
    }
}
}

// This preview is only a logic graph. No coordinates, routes or clock phases
// from it are ever passed to the physical mapper, export or simulation.
bool CircuitSchematicView::previewSource(const QString &text, bool submitted)
{
    using namespace ifcn::verilog;
    clearCircuit();
    // Live edits retrigger this work. A submitted netlist is parsed just once,
    // including the actual register-cut netlist produced by RTL synthesis.
    const int budget = submitted ? 1024 : 512;
    const int maxNodes = submitted ? 2048 : 512;
    if (text.size() > budget * 128 || text.count(';') > budget || text.count('~') > budget ||
        text.count('(') > budget || text.count('&') + text.count('|') + text.count('^') > budget)
        return false;
    try {
        std::istringstream input(text.toStdString());
        const auto module = readScalarModule(input);
        if (module.outputs.empty() || module.assignments.empty()) return false;
        QVector<NodeRecord> nodes;
        QVector<EdgeRecord> edges;
        std::set<std::pair<int, int>> connections;
        std::map<std::string, int> indices;
        ScalarDagAdapter dag;
        dag.nodeExists = [&](const auto &name) { return indices.count(name) != 0; };
        dag.nameReserved = [&](const auto &name) {
            return dag.nodeExists(name) || module.wires.count(name) || module.outputs.count(name);
        };
        dag.isPrimaryOutput = [&](const auto &name) { return module.outputs.count(name) != 0; };
        dag.addNode = [&](const auto &name, const auto &type) {
            const int id = nodes.size();
            if (indices.emplace(name, id).second)
                nodes.append({id, QString::fromStdString(name), QString::fromStdString(type), {}});
        };
        dag.addEdge = [&](const auto &from, const auto &to) {
            const int a = indices.at(from), b = indices.at(to);
            // Separate assignments can share the same literal inverter.
            if (!connections.emplace(a, b).second) return;
            nodes[b].gridPos.rx() = qMax(nodes[b].gridPos.x(), nodes[a].gridPos.x() + 1);
            edges.append({a, b, {}});
        };
        for (const auto &name : module.inputs) dag.addNode(name, "input");
        for (const auto &assignment : module.assignments) {
            // Retain the preview's per-assignment XOR budget after parsing.
            std::vector<Expression> pending{assignment.second};
            int xorCount = 0;
            while (!pending.empty()) {
                const auto term = pending.back();
                pending.pop_back();
                if (term->kind == ExpressionKind::Xor && ++xorCount > 10) return false;
                pending.insert(pending.end(), term->operands.begin(), term->operands.end());
            }
            lowerScalarAssignment(assignment.first, assignment.second, dag);
            if (nodes.size() > maxNodes) return false;
        }
        QVector<bool> drivesLogic(nodes.size());
        for (const auto &edge : edges) drivesLogic[edge.source] = true;
        for (const auto &name : module.outputs) {
            if (!dag.nodeExists(name)) return false;
            const int from = indices.at(name);
            // An output also used as an internal net needs a separate port.
            if (nodes[from].type == "wire" && !drivesLogic[from]) {
                nodes[from].type = "output";
            } else {
                const int id = nodes.size();
                nodes.append({id, QString::fromStdString(name), "output", {nodes[from].gridPos.x() + 1, 0}});
                edges.append({from, id, {}});
            }
        }
        if (nodes.size() > maxNodes) return false;
        arrangeLogicGraph(nodes, edges);
        setCircuit(QString::fromStdString(module.name), nodes, edges, {}, true);
        return true;
    } catch (const std::exception &) {
        // Incomplete editor buffers are normal while typing.
        return false;
    }
}
