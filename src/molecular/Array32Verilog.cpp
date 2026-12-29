#include "Array32Verilog.h"

#include <QHash>
#include <QSet>
#include <QVarLengthArray>
#include <algorithm>
#include <stdexcept>
#include <tuple>

namespace mol::fpga
{
namespace
{
[[noreturn]] void fail(const QString &reason)
{
    throw std::runtime_error(reason.toStdString());
}

// Keep the original operations for an independent check of the programmed
// fabric. Named nets can reference later declarations and assignments.
enum Op { Input, Literal, Alias, Invert, And, Or, Xor, Mux };
struct Expr {
    Op op;
    int a, b = -1, c = -1;
};

struct Circuit {
    QVector<Expr> nodes;
    QVector<int> order, outputs;

    void sort()
    {
        QVector<QVector<int>> users(nodes.size());
        QVector<int> pending(nodes.size());
        for (int i = 0; i < nodes.size(); ++i) {
            const auto &e = nodes[i];
            if (e.op != Input && e.op != Literal) {
                for (const int dep : {e.a, e.b, e.c}) {
                    if (dep < 0)
                        continue;
                    users[dep].append(i);
                    ++pending[i];
                }
            }
            if (!pending[i])
                order.append(i);
        }
        for (int i = 0; i < order.size(); ++i)
            for (int user : users[order[i]])
                if (!--pending[user])
                    order.append(user);
        if (order.size() != nodes.size())
            fail("Combinational feedback in the Verilog source.");
    }

    quint32 operator()(quint32 word) const
    {
        QVarLengthArray<quint8, 256> v(nodes.size());
        for (int i : order) {
            const auto &e = nodes[i];
            switch (e.op) {
            case Input: v[i] = (word >> e.a) & 1u; break;
            case Literal: v[i] = e.a; break;
            case Alias: v[i] = v[e.a]; break;
            case Invert: v[i] = !v[e.a]; break;
            case And: v[i] = v[e.a] & v[e.b]; break;
            case Or: v[i] = v[e.a] | v[e.b]; break;
            case Xor: v[i] = v[e.a] ^ v[e.b]; break;
            case Mux: v[i] = v[e.a] ? v[e.b] : v[e.c]; break;
            }
        }
        quint32 result = 0;
        for (int i = 0; i < outputs.size(); ++i)
            result |= quint32(v[outputs[i]]) << i;
        return result;
    }
};

const QHash<QByteArray, Op> primitives = {
    {"and", And}, {"nand", And}, {"or", Or}, {"nor", Or},
    {"xor", Xor}, {"xnor", Xor}, {"buf", Alias}, {"not", Invert}};
const QHash<QByteArray, int> precedence = {
    {"||", 1}, {"&&", 2}, {"|", 3}, {"^", 4}, {"~^", 4}, {"^~", 4}, {"&", 5}, {"==", 6}, {"!=", 6}};

bool letter(char ch)
{
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_';
}
bool digit(char ch)
{
    return ch >= '0' && ch <= '9';
}

class Reader
{
    const QByteArray &source;
    int offset = 0, line = 1;
    QByteArray token;
    Circuit circuit;
    struct Net {
        int id;
        QByteArray kind;
        bool read = false;
    };
    QHash<QByteArray, Net> nets;
    QSet<QByteArray> instances;

    [[noreturn]] void error(const QString &reason) const
    {
        fail(QString("Verilog line %1: %2").arg(line).arg(reason));
    }

    void next()
    {
        const auto at = [&](int d = 0) { return offset + d < source.size() ? source[offset + d] : '\0'; };
        for (;;) {
            if (offset == source.size()) {
                token.clear();
                return;
            }
            if (at() == '/' && at(1) == '/') {
                while (offset < source.size() && at() != '\n')
                    ++offset;
            } else if (at() == '/' && at(1) == '*') {
                offset += 2;
                while (at() != '*' || at(1) != '/') {
                    if (offset >= source.size())
                        error("Unterminated block comment.");
                    line += at() == '\n';
                    ++offset;
                }
                offset += 2;
            } else if (at() == ' ' || at() == '\t' || at() == '\r' || at() == '\n' || at() == '\f') {
                line += at() == '\n';
                ++offset;
            } else {
                break;
            }
        }

        const int start = offset;
        if (letter(at())) {
            while (letter(at()) || digit(at()) || at() == '$')
                ++offset;
        } else if (digit(at()) || at() == '\'') {
            while (digit(at()) || at() == '\'' || letter(at()))
                ++offset;
        } else if (at() && QByteArray("(),;=~!&^|?:").contains(at())) {
            offset += offset + 1 < source.size() && precedence.contains(source.mid(offset, 2)) ? 2 : 1;
        } else {
            error("Unsupported syntax. Use scalar combinational Verilog.");
        }
        token = source.mid(start, offset - start);
    }

    bool take(const QByteArray &s)
    {
        if (token != s)
            return false;
        next();
        return true;
    }

    void expect(const QByteArray &s)
    {
        if (!take(s))
            error(QString("Expected '%1', got '%2'.").arg(QString::fromLatin1(s), QString::fromLatin1(token.left(48))));
    }

    QByteArray identifier()
    {
        static const QSet<QByteArray> reserved{
            "module", "endmodule", "wire", "input", "output", "assign", "logic", "reg", "inout",
            "always", "always_comb", "always_ff", "initial", "if", "else", "begin", "end", "generate",
            "endgenerate", "parameter", "localparam", "signed", "unsigned", "integer", "case", "endcase",
            "function", "endfunction", "task", "endtask", "tri", "supply0", "supply1", "for", "genvar"};
        if (token.isEmpty() || !letter(token[0]) || reserved.contains(token) || primitives.contains(token))
            error("Expected a scalar identifier.");
        const auto name = token;
        next();
        return name;
    }

    QByteArray declaredName(bool maySpecifyType)
    {
        if (!maySpecifyType || take("logic"))
            return identifier();
        // "bit" can also be an ordinary Verilog name. A SystemVerilog
        // data type must be followed by a separate signal identifier.
        const auto name = identifier();
        if (name == "bit" && !token.isEmpty() && letter(token[0]))
            return identifier();
        return name;
    }

    int add(Expr e)
    {
        circuit.nodes.append(e);
        return circuit.nodes.size() - 1;
    }

    Net &net(const QByteArray &name)
    {
        if (!nets.contains(name))
            nets.insert(name, {add({Alias, -1}), {}});
        return nets[name];
    }

    void declare(const QByteArray &name, const QByteArray &kind)
    {
        auto &n = net(name);
        if (!n.kind.isEmpty() || instances.contains(name))
            error("Duplicate declaration of " + QString::fromLatin1(name));
        n.kind = kind;
    }

    void drive(const QByteArray &name, int expr)
    {
        const int target = net(name).id;
        if (circuit.nodes[target].a >= 0)
            error("Multiple drivers for " + QString::fromLatin1(name));
        circuit.nodes[target].a = expr;
    }

    // Unsized decimal 0 and 1 introduce a 32-bit context. With scalar
    // unsigned nets and only bitwise operations and selects, bits 31:1
    // are always identical. Keep their shared expression even on a narrow
    // operand because a comparison can widen it before applying ~.
    // The first two node IDs are constants, so Zero is also the extension
    // of every scalar net (including a previously assigned wire).
    static constexpr int Zero = 0, One = 1;
    struct Value {
        int low, high = Zero;
        bool wide = false;
    };

    int invert(int bit)
    {
        return bit <= One ? bit ^ 1 : add({Invert, bit});
    }

    int truth(Value value)
    {
        return value.wide && value.high != Zero ? add({Or, value.low, value.high}) : value.low;
    }

    Value bitwise(Op op, Value left, Value right)
    {
        const int a = left.high, b = right.high;
        // Avoid building an extra constant subgraph for ordinary scalar RTL.
        const int high = a <= One && b <= One ? (op == And ? a & b : op == Or ? a | b : a ^ b)
                                              : add({op, a, b});
        return {add({op, left.low, right.low}), high, left.wide || right.wide};
    }

    Value expression(int minimum = 0, int depth = 0)
    {
        if (depth > 128)
            error("The expression is nested too deeply.");
        Value left;
        if (take("(")) {
            left = expression(0, depth + 1);
            expect(")");
        } else if (take("~")) {
            const auto value = expression(7, depth + 1);
            left = {invert(value.low), invert(value.high), value.wide};
        } else if (take("!")) {
            left = {invert(truth(expression(7, depth + 1)))};
        } else if (!token.isEmpty() && (digit(token[0]) || token[0] == '\'')) {
            const auto literal = token.toLower();
            if (literal.size() > 1 && !(literal.size() == 2 && literal[0] == '\'') &&
                !(literal.size() == 4 && literal.startsWith("1'") && QByteArray("bodh").contains(literal[2])))
                error("Only single-bit constants are supported.");
            const char value = literal.back();
            if (value != '0' && value != '1')
                error("Expected binary 0 or 1.");
            // SystemVerilog '1 fills the context width. 1'b1 is zero-extended.
            left = {value - '0', literal == "'1" ? One : Zero, literal.size() == 1};
            next();
        } else {
            auto &n = net(identifier());
            n.read = true;
            left = {n.id};
        }
        while (precedence.value(token, -1) >= minimum) {
            const auto op = token;
            next();
            const auto right = expression(precedence[op] + 1, depth + 1);
            if (op == "&&" || op == "||") {
                left = {add({op == "&&" ? And : Or, truth(left), truth(right)})};
            } else if (op == "==" || op == "!=") {
                const int different = truth(bitwise(Xor, left, right));
                left = {op == "==" ? invert(different) : different};
            } else {
                left = bitwise(op == "&" ? And : op == "|" ? Or : Xor, left, right);
                if (op == "~^" || op == "^~")
                    left = {invert(left.low), invert(left.high), left.wide};
            }
        }
        if (!minimum && take("?")) {
            const int select = truth(left);
            const auto yes = expression(0, depth + 1);
            expect(":");
            const auto no = expression(0, depth + 1);
            const int high = yes.high == no.high ? yes.high : add({Mux, select, yes.high, no.high});
            left = {add({Mux, select, yes.low, no.low}), high, yes.wide || no.wide};
        }
        return left;
    }

    void primitive()
    {
        const auto kind = token;
        const auto op = primitives[kind];
        next();
        do {
            if (token != "(") {
                const auto instance = identifier();
                if (instances.contains(instance) || nets.contains(instance))
                    error("Duplicate instance name.");
                instances.insert(instance);
            }
            expect("(");
            const auto dest = identifier();
            expect(",");
            int value = expression().low;
            if (op == Invert || op == Alias) {
                value = add({op, value});
            } else {
                expect(",");
                do {
                    value = add({op, value, expression().low});
                } while (take(","));
                if (kind == "nand" || kind == "nor" || kind == "xnor")
                    value = add({Invert, value});
            }
            expect(")");
            drive(dest, value);
        } while (take(","));
    }

public:
    explicit Reader(const QByteArray &text) : source(text)
    {
        add({Literal, Zero});
        add({Literal, One});
    }

    Circuit read(ArrayNetlist &result)
    {
        if (source.size() > 1024 * 1024)
            fail("Array32 accepts Verilog files up to 1 MiB.");
        if (source.startsWith("\xef\xbb\xbf"))
            offset = 3;
        next();
        expect("module");
        identifier();
        expect("(");
        const bool ansi = token == "input" || token == "output";
        QVector<QByteArray> ports;
        QByteArray direction;
        do {
            const bool newDirection = ansi && (token == "input" || token == "output");
            if (newDirection) {
                direction = token;
                next();
                take("wire");
            }
            const auto name = declaredName(newDirection);
            if (ports.contains(name))
                error("Duplicate port.");
            if (ports.size() >= 64)
                error("Array32 supports at most 32 inputs and 32 outputs.");
            ports.append(name);
            if (ansi)
                declare(name, direction);
        } while (take(","));
        expect(")");
        expect(";");
        while (!take("endmodule")) {
            if (take("assign")) {
                do {
                    const auto dest = identifier();
                    expect("=");
                    drive(dest, expression().low);
                } while (take(","));
            } else if (primitives.contains(token)) {
                primitive();
            } else if (token == "input" || token == "output" || token == "wire" || token == "logic" ||
                       token == "bit") {
                const auto kind = token;
                next();
                const bool port = kind == "input" || kind == "output";
                if (port && ansi)
                    error("Do not mix ANSI and classic port declarations.");
                if (port)
                    take("wire");
                bool maySpecifyType = port || kind == "wire";
                do {
                    const auto name = declaredName(maySpecifyType);
                    maySpecifyType = false;
                    declare(name, kind);
                    if (kind == "wire" && take("="))
                        drive(name, expression().low);
                } while (take(","));
            } else {
                error("Expected a scalar declaration, assign, gate primitive or endmodule.");
            }
            expect(";");
        }
        if (!token.isEmpty())
            error("Only one module is supported.");

        for (const auto &name : ports) {
            auto &n = net(name);
            if (n.kind == "input") {
                if (circuit.nodes[n.id].a != -1)
                    error("An input cannot be driven internally.");
                circuit.nodes[n.id] = {Input, result.inputs.size()};
                result.inputs.append(QString::fromLatin1(name));
            } else if (n.kind == "output") {
                circuit.outputs.append(n.id);
                result.outputs.append(QString::fromLatin1(name));
            } else {
                error("Missing port declaration for " + QString::fromLatin1(name));
            }
        }
        if (result.inputs.size() > 32 || result.outputs.size() > 32 || result.outputs.isEmpty())
            error("Array32 supports up to 32 inputs and requires 1 to 32 outputs.");
        for (auto it = nets.cbegin(); it != nets.cend(); ++it) {
            const auto &n = it.value();
            if (n.kind.isEmpty())
                error("Undeclared net " + QString::fromLatin1(it.key()));
            if ((n.kind == "input" || n.kind == "output") && !ports.contains(it.key()))
                error("Port not in the module header: " + QString::fromLatin1(it.key()));
            if (circuit.nodes[n.id].a < 0) {
                if (n.read || n.kind == "output")
                    error("Undriven net " + QString::fromLatin1(it.key()));
                circuit.nodes[n.id] = {Literal, 0}; // Unused wire.
            }
        }
        circuit.sort();
        return std::move(circuit);
    }
};

// Evaluate a LUT on four rows in parallel. A is the low-order address bit.
constexpr int colA = 0xa, colB = 0xc;
int compose(int truth, int a, int b)
{
    int result = 0;
    for (int row = 0; row < 4; ++row)
        if (truth & (1 << row))
            result |= (row & 1 ? a : ~a) & (row & 2 ? b : ~b);
    return result & 15;
}

// An internal literal is twice its node index plus the complement flag.
// Node zero is false. A node stores only positive fanins, and its truth
// table absorbs any inversions. Complementary functions share one node.
class Mapper
{
    struct Node {
        int a = 0, b = 0, truth = 0, depth = 0, cost = 0;
    };
    QVector<Node> nodes;
    QHash<quint64, int> unique;

    int combine(int left, int right, int truth)
    {
        int a = left >> 1, b = right >> 1;
        const bool swap = a > b;
        if (swap)
            std::swap(a, b);
        truth = compose(truth, (swap ? colB : colA) ^ (left & 1 ? 15 : 0),
                        (swap ? colA : colB) ^ (right & 1 ? 15 : 0));
        for (;;) {
            if (a == b || a == 0)
                truth = compose(truth, a == 0 ? 0 : colB, colB);
            switch (truth) {
            case 0: return 0;
            case 15: return 1;
            case colA: case 15 ^ colA: return 2 * a + (truth & 1);
            case colB: case 15 ^ colB: return 2 * b + (truth & 1);
            }

            // Enumerate the nontrivial two-leaf cuts. Expand the later
            // fanin if the earlier one is a leaf or uses the same leaves.
            // This folds reconvergent AND/INV implementations of XOR.
            const auto &x = nodes[a];
            const auto &y = nodes[b];
            if (!y.depth)
                break;
            int mask;
            if (a == y.a)
                mask = colA;
            else if (a == y.b)
                mask = colB;
            else if (x.a == y.a && x.b == y.b)
                mask = x.truth;
            else
                break;
            truth = compose(truth, mask, y.truth);
            a = y.a;
            b = y.b;
        }

        const int inverted = truth & 1;
        if (inverted)
            truth ^= 15;
        const quint64 key = (quint64(a) << 34) | (quint64(b) << 4) | quint64(truth);
        int id = unique.value(key, 0);
        if (!id) {
            id = nodes.size();
            // Saturate the tree cost when a shared subgraph fans out repeatedly.
            nodes.append({a, b, truth, 1 + std::max(nodes[a].depth, nodes[b].depth),
                          std::min(1000000, nodes[a].cost + nodes[b].cost + 1)});
            unique.insert(key, id);
        }
        return 2 * id + inverted;
    }

    bool cheaper(int left, int right) const
    {
        const auto &x = nodes[left >> 1];
        const auto &y = nodes[right >> 1];
        return std::tie(x.depth, x.cost) < std::tie(y.depth, y.cost);
    }

    // Long associative chains need not consume a bank per operator.
    int balance(int root)
    {
        const int op = nodes[root >> 1].truth;
        if (op != 6 && op != 8 && op != 14)
            return root;
        QVector<int> pending{root & ~1}, terms;
        while (!pending.isEmpty()) {
            const int id = pending.takeLast();
            const auto &n = nodes[id >> 1];
            if (n.truth == op) {
                pending << 2 * n.a << 2 * n.b;
            } else {
                terms << id;
            }
            if (pending.size() + terms.size() > 32)
                return root;
        }
        while (terms.size() > 1) {
            int count = 0;
            for (int i = 0; i < terms.size(); i += 2)
                terms[count++] = i + 1 == terms.size() ? terms[i] : combine(terms[i], terms[i + 1], op);
            terms.resize(count);
        }
        const int alternative = terms.first() ^ (root & 1);
        return cheaper(alternative, root) ? alternative : root;
    }

    // For small designs one 64-bit word holds an entire truth table.
    // Compare different Shannon splits, sharing equal cofactors and folding
    // complementary branches into XORs. No input vector is approximated.
    QHash<quint64, int> memo;
    QVector<quint64> variables;
    int decompose(quint64 f)
    {
        if (f == 0 || f == ~quint64(0))
            return int(f != 0);
        if (memo.contains(f))
            return memo.value(f);
        int best = -1;
        for (int i = 0; i < variables.size(); ++i) {
            const int step = 1 << i;
            const auto mask = variables[i];
            const auto lo = (f & ~mask) | ((f & ~mask) << step);
            const auto hi = (f & mask) | ((f & mask) >> step);
            if (lo == hi)
                continue;
            const int x = 2 * (i + 1), a = decompose(lo), b = decompose(hi);
            const int candidate = hi == ~lo ? combine(x, a, 6)
                                            : combine(combine(x ^ 1, a, 8), combine(x, b, 8), 14);
            if (best < 0 || cheaper(candidate, best))
                best = candidate;
        }
        memo.insert(f, best);
        return best;
    }

    void simplify(QVector<int> &roots, int inputs)
    {
        for (int &root : roots)
            root = balance(root);
        if (inputs > 6 || std::none_of(roots.begin(), roots.end(), [&](int id) {
                return nodes[id >> 1].depth > 3;
            }))
            return;
        QVector<quint64> tables(nodes.size());
        for (int i = 0; i < inputs; ++i) {
            for (int row = 0; row < 64; ++row)
                if (row & (1 << i))
                    tables[i + 1] |= quint64(1) << row;
            variables.append(tables[i + 1]);
        }
        for (int i = inputs + 1; i < nodes.size(); ++i) {
            const auto &n = nodes[i];
            const auto a = tables[n.a], b = tables[n.b];
            // The normalised node always returns zero on row 00.
            tables[i] = (n.truth & 2 ? a & ~b : 0) | (n.truth & 4 ? ~a & b : 0) |
                        (n.truth & 8 ? a & b : 0);
        }
        for (int &root : roots) {
            if (nodes[root >> 1].depth <= 3)
                continue;
            const auto f = tables[root >> 1];
            const int alternative = balance(decompose(root & 1 ? ~f : f));
            if (cheaper(alternative, root))
                root = alternative;
        }
    }

    void emitNetwork(ArrayNetlist &result, const QVector<int> &roots) const
    {
        const int inputs = result.inputs.size();
        QVector<int> needed(nodes.size()), ids(nodes.size(), -1), complement(nodes.size(), -1);
        for (int root : roots)
            needed[root >> 1] |= 1 << (root & 1);
        // Remove nodes bypassed by cuts. If only the negative polarity
        // reaches an output, generate it directly and adjust its consumers.
        for (int i = nodes.size() - 1; i > inputs; --i)
            if (needed[i])
                for (int source : {nodes[i].a, nodes[i].b})
                    if (!needed[source])
                        needed[source] = 1;
        auto gate = [&](int a, int b, int truth) {
            const int id = inputs + result.gates.size();
            result.gates.append({a, b, truth});
            return id;
        };
        for (int i = 1; i <= inputs; ++i) {
            ids[i] = i - 1;
            if (needed[i] & 2)
                complement[i] = gate(i - 1, i - 1, 5);
        }
        for (int i = inputs + 1; i < nodes.size(); ++i) {
            if (!needed[i])
                continue;
            const auto &n = nodes[i];
            const int truth = compose(n.truth, colA ^ (ids[n.a] < 0 ? 15 : 0),
                                      colB ^ (ids[n.b] < 0 ? 15 : 0));
            const int a = ids[n.a] >= 0 ? ids[n.a] : complement[n.a];
            const int b = ids[n.b] >= 0 ? ids[n.b] : complement[n.b];
            if (needed[i] & 1)
                ids[i] = gate(a, b, truth);
            if (needed[i] & 2)
                complement[i] = gate(a, b, truth ^ 15);
        }
        for (int root : roots)
            result.sinks.append(root < 2 ? -1 - root : (root & 1 ? complement : ids)[root >> 1]);
    }

public:
    void map(const Circuit &circuit, ArrayNetlist &result)
    {
        nodes.resize(1 + result.inputs.size());
        QVector<int> v(circuit.nodes.size());
        for (int i : circuit.order) {
            const auto &e = circuit.nodes[i];
            switch (e.op) {
            case Input: v[i] = 2 * (e.a + 1); break;
            case Literal: v[i] = e.a; break;
            case Alias: v[i] = v[e.a]; break;
            case Invert: v[i] = v[e.a] ^ 1; break;
            case And: v[i] = combine(v[e.a], v[e.b], 8); break;
            case Or: v[i] = combine(v[e.a], v[e.b], 14); break;
            case Xor: v[i] = combine(v[e.a], v[e.b], 6); break;
            case Mux: {
                const int yes = combine(v[e.a], v[e.b], 8);
                const int no = combine(v[e.a] ^ 1, v[e.c], 8);
                v[i] = combine(yes, no, 14);
                break;
            }
            }
        }
        QVector<int> roots;
        for (int out : circuit.outputs)
            roots.append(v[out]);
        simplify(roots, result.inputs.size());
        emitNetwork(result, roots);
    }
};
} // namespace

ArrayNetlist synthesizeArray32(const QByteArray &verilog)
{
    ArrayNetlist result;
    auto circuit = Reader(verilog).read(result);
    Mapper().map(circuit, result);
    result.reference = std::move(circuit);
    return result;
}
} // namespace mol::fpga
