// Include before Qt headers: the parser uses "emit" for its expression visitor.
#include "parsing/scalarExpression.h"
#include "ui/widgets/CircuitSchematicView.h"
#include <map>
#include <sstream>

// This preview is only a logic graph. No coordinates, routes or clock phases
// from it are ever passed to the physical mapper, export or simulation.
bool CircuitSchematicView::previewSource(const QString &text)
{
    using namespace ifcn::verilog;
    clearCircuit();
    // Keep live editing responsive. Large designs get the actual routed
    // schematic after placement, as do RTL inputs handled by the RTL backend.
    if (text.size() > 65536 || text.count(';') > 512 || text.count('~') > 512 ||
        text.count('(') > 512 || text.count('&') + text.count('|') + text.count('^') > 512)
        return false;
    try {
        std::istringstream input(text.toStdString());
        const auto module = readScalarModule(input);
        if (module.outputs.empty() || module.assignments.empty()) return false;
        QVector<NodeRecord> nodes;
        QVector<EdgeRecord> edges;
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
            nodes[b].gridPos.rx() = qMax(nodes[b].gridPos.x(), nodes[a].gridPos.x() + 1);
            edges.append({a, b, {}});
        };
        for (const auto &name : module.inputs) dag.addNode(name, "input");
        for (const auto &assignment : module.assignments)
            lowerScalarAssignment(assignment.first, assignment.second, dag);
        for (const auto &name : module.outputs) {
            if (!dag.nodeExists(name)) return false;
            const int from = indices.at(name);
            if (nodes[from].type == "wire") {
                nodes[from].type = "output";
            } else {
                const int id = nodes.size();
                nodes.append({id, QString::fromStdString(name), "output", {nodes[from].gridPos.x() + 1, 0}});
                edges.append({from, id, {}});
            }
        }
        if (nodes.size() > 512) return false;
        // Stack logic levels down the tall side pane. Use intermediate grid
        // coordinates for half-column alignment and vertical pin direction.
        QVector<int> counts(nodes.size());
        for (auto &node : nodes) node.gridPos.ry() = 2 * counts[node.gridPos.x()]++;
        for (auto &node : nodes) {
            const int level = node.gridPos.x();
            node.gridPos = {node.gridPos.y() - counts[level] + 1, level * 2};
        }
        for (auto &edge : edges) {
            const auto a = nodes[edge.source].gridPos;
            const auto b = nodes[edge.sink].gridPos;
            edge.routePath = {a, a + QPoint(0, 1)};
            // Bypass intervening gate rows when a signal skips levels.
            int span = 0;
            for (int level = a.y() / 2 + 1; level < b.y() / 2; ++level)
                span = qMax(span, counts[level]);
            if (span > 0 && qAbs(a.x()) < span) {
                const int side = a.x() + b.x() < 0 ? -span : span;
                edge.routePath << QPoint(side, a.y() + 1) << QPoint(side, b.y() - 1);
            } else if (span > 0) {
                edge.routePath << QPoint(a.x(), b.y() - 1);
            }
            edge.routePath << b - QPoint(0, 1) << b;
        }
        setCircuit(QString::fromStdString(module.name), nodes, edges, {}, true);
        return true;
    } catch (const std::exception &) {
        // Incomplete editor buffers are normal while typing.
        return false;
    }
}
