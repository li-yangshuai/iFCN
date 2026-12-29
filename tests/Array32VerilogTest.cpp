#include "molecular/Array32Verilog.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QVarLengthArray>
#include <algorithm>
#include <stdexcept>

using namespace mol::fpga;
namespace
{
void check(bool ok, const QString &reason)
{
    if (!ok)
        throw std::runtime_error(reason.toStdString());
}

void reject(const QByteArray &source)
{
    try {
        synthesizeArray32(source);
    } catch (const std::runtime_error &) {
        return;
    }
    throw std::runtime_error("Invalid Verilog was accepted: " + source.left(100).toStdString());
}

int depth(const ArrayNetlist &n)
{
    check(n.sinks.size() == n.outputs.size() && bool(n.reference), "Missing output or reference");
    QVector<int> levels(n.inputs.size(), 0);
    int maximum = 0;
    for (auto g : n.gates) {
        check(g.a >= 0 && g.b >= 0 && g.a < levels.size() && g.b < levels.size(),
              "Non-topological LUT input or unfolded constant");
        check(g.truth > 0 && g.truth < 15, "Constant or invalid LUT");
        const int level = 1 + std::max(levels.at(g.a), levels.at(g.b));
        maximum = std::max(level, maximum);
        levels.append(level);
    }
    for (int s : n.sinks)
        check(s >= -2 && s < levels.size(), "Bad sink ID");
    return maximum;
}

quint32 evaluate(const ArrayNetlist &n, quint32 word)
{
    QVarLengthArray<int, 64> v;
    for (int i = 0; i < n.inputs.size(); ++i)
        v.append((word >> i) & 1u);
    for (auto g : n.gates)
        v.append((g.truth >> (v[g.a] + 2 * v[g.b])) & 1);
    quint32 out = 0;
    for (int i = 0; i < n.sinks.size(); ++i) {
        const int s = n.sinks[i];
        out |= quint32(s < 0 ? -1 - s : v[s]) << i;
    }
    return out;
}

void exhaustive(const ArrayNetlist &n, std::function<quint32(quint32)> gold = {})
{
    depth(n);
    check(n.inputs.size() <= 16, "Too many inputs for exhaustive test");
    for (quint32 w = 0; w < (1u << n.inputs.size()); ++w) {
        const auto expected = n.reference(w);
        if (evaluate(n, w) != expected || (gold && gold(w) != expected))
            throw std::runtime_error("Logic mismatch at word " + std::to_string(w));
    }
}

void benchmarks(const QDir &root)
{
    const auto read = [&](const QString &name, int gates, int stages) {
        QFile file(root.filePath("benchmarks/" + name + ".v"));
        check(file.open(QIODevice::ReadOnly), file.errorString() + " " + name);
        auto n = synthesizeArray32(file.readAll());
        check(n.gates.size() <= gates && depth(n) <= stages, "Excessive size or depth: " + name);
        return n;
    };
    const auto parity = read("fontes18/parity", 15, 4);
    check(parity.gates.size() == 15 && depth(parity) == 4 && parity.inputs.size() == 16,
          "Expected a four-bank parity tree");
    for (auto g : parity.gates)
        check(g.truth == 6, "Parity cut did not reduce to XOR");
    exhaustive(parity, [](quint32 w) { return qPopulationCount(w) & 1u; });
    const auto fa = read("TOY/FA", 5, 3);
    check(fa.inputs == QStringList{"x", "y", "cin"} && fa.outputs == QStringList{"s", "cout"},
          "Full-adder port order");
    exhaustive(fa, [](quint32 w) { return qPopulationCount(w); });
    exhaustive(read("fontes18/c17", 6, 3), [](quint32 w) {
        const bool shared = (w & 12) != 12;
        const bool n9 = (w & 2) && shared;
        return quint32(n9 || (w & 5) == 5) | (quint32(n9 || ((w & 16) && shared)) << 1);
    });
    exhaustive(read("TOY/mux41", 9, 4), [](quint32 w) { return (w >> (w >> 4)) & 1u; });
    exhaustive(read("MAJ/mux41", 9, 4));
    exhaustive(read("fontes18/1bitAdderMaj", 5, 3), [](quint32 w) { return (0x8eu >> w) & 1u; });
    exhaustive(read("fontes18/xor5Maj", 4, 3));
}

void expressions()
{
    auto n = synthesizeArray32(R"(
        module m(z, b, w, a, y, c);
          output y, z, w; input a,b,c;
          wire t, k;
          assign z = t ? ~a : b ^ c, w = t, y = !k || a && b;
          nand gate1(t, a, b, c);
          xnor (k, b, c);
        endmodule)");
    check(n.inputs == QStringList{"b", "a", "c"} && n.outputs == QStringList{"z", "w", "y"},
          "Classic module header order");
    exhaustive(n, [](quint32 bits) {
        const bool b = bits & 1, a = bits & 2, c = bits & 4;
        const bool t = !(a && b && c);
        return quint32(t ? !a : b != c) | (quint32(t) << 1) | (quint32((b != c) || (a && b)) << 2);
    });
    n = synthesizeArray32(R"(
        module demo(input wire a, b, output logic p, q, r, t, u, v);
          wire keep = 1'b1 & a;
          assign p = keep, q = ~a, r = ~q, t = a & ~a;
          assign u = 1'h1 | b, v = (a ^~ b) ? a : ~b;
        endmodule)");
    check(n.sinks[0] == 0 && n.sinks[2] == 0 && n.sinks[3] == -1 && n.sinks[4] == -2,
          "Literal or alias folding failed");
    check(n.gates.size() == 1 && n.gates.first().truth == 5, "Unnecessary gate or missing inversion");
    exhaustive(n);
    exhaustive(synthesizeArray32(
        "module c(output a,b); assign a = 1'b0, b = 1; endmodule"), [](quint32) { return 2u; });
    for (const auto *source : {
             "module m(input bit a, b, output bit y); assign y=a^b; endmodule",
             "module m(a,b,y); input bit a,b; output bit y; bit t; assign t=a^b, y=t; endmodule",
             "module m(input bit, b, output y); assign y=bit^b; endmodule",
             "module m(a,b,bit); input a,b; output bit; assign bit=a^b; endmodule"})
        exhaustive(synthesizeArray32(source), [](quint32 w) { return qPopulationCount(w) & 1u; });
    // Unsized decimals widen bitwise operations through a comparison or
    // conditional branch. Assignment to inv truncates before its comparison.
    exhaustive(synthesizeArray32(R"(
        module widths(input a, b, output y,z,p,q,r,s,t,u,v,w,x);
          wire inv = ~a;
          assign y=(~a==0), z=(~a==1'b0), p=(inv==0), q=!(~1);
          assign r=(~1&&b), s=(~1||b), t=((a ? ~b : 1'b0)==0);
          assign u=(a ? ~b : 1) ? b : a, v=('1==1), w=(~a==~0), x=((a ^~ b)!=1);
        endmodule)"), [](quint32 word) {
        // Icarus Verilog -g2012, indexed by {b,a}, packed as {x,w,v,u,t,s,r,q,p,z,y}.
        constexpr quint32 expected[] = {0x660, 0x426, 0x6f0, 0x4b6};
        return expected[word];
    });
    // Complementary outputs and their consumers must remain distinct.
    exhaustive(synthesizeArray32(
        "module g(input a,b,c, output x,y,z,r); wire p; and(p,a,b); "
        "assign x=p,y=~p,z=c|p,r=~p&c; endmodule"));
    exhaustive(synthesizeArray32(
        "module g(input a,b,c,output x,y,z); nor(x,a,b); buf(y,x); assign z=c&~x; endmodule"));
    exhaustive(synthesizeArray32(
        "module g(input a,b,c,output y); assign y=a?b?1'b1:c:b?c:a; endmodule"));
    QByteArray inputs, outputs, assigns;
    for (int i = 0; i < 32; ++i) {
        const QByteArray k = QByteArray::number(i);
        inputs += (i ? ",a" : "a") + k;
        outputs += ",y" + k;
        assigns += "assign y" + k + "=a" + k + ";";
    }
    const auto wide = synthesizeArray32("module m(" + inputs + outputs + "); input " + inputs +
                                        ";output " + outputs.mid(1) + ";" + assigns + "endmodule");
    check(wide.gates.isEmpty() && wide.inputs.size() == 32 && wide.outputs.size() == 32 &&
              wide.reference(0x80000147u) == 0x80000147u && evaluate(wide, 0xffffffffu) == 0xffffffffu,
          "32-bit boundary or alias failure");
    reject("module m(input " + inputs + ",extra,output y);assign y=extra;endmodule");
    reject("module m(input x,output extra" + outputs + ");assign extra=x;endmodule");
    QByteArray chain = inputs.left(inputs.indexOf(",a16")).replace(',', '^');
    const auto tree = synthesizeArray32("module m(input " + inputs.left(inputs.indexOf(",a16")) +
                                        ",output y);assign y=" + chain + ";endmodule");
    check(tree.gates.size() == 15 && depth(tree) == 4, "Linear XOR chain was not balanced");
    exhaustive(tree, [](quint32 w) { return qPopulationCount(w) & 1u; });
}

void errors()
{
    for (const auto *body : {
             "assign y = z;", "assign a = 1'b0; assign y = a;", "wire x; assign y = x;",
             "wire x; assign x=~y; assign y=a&x;", "assign y=y & 1'b0;",
             "assign y=a; wire unused; assign unused=~unused;", "assign y=a; buf (y,a);",
             "assign y=1'bx;", "assign y=2'b01;", "assign y=a[0];", "assign y=$system(a);",
             "always @(a) y=a;", "assign y=a; /*", "assign y=a; endmodule module bad();",
             "wire x, x; assign y=a;", "and (y,a);", "not (y,a,a);", "assign y=;",""})
        reject("module m(input a,output y); " + QByteArray(body) + " endmodule");
    reject("module m(a, a, y); input a; output y; assign y=a; endmodule");
    reject("module m(a, y); input a; output z; assign z=a; endmodule");
    reject("module m(input [0:0] a, output y); assign y=a; endmodule");
    reject("module m(input a,output y); assign y=" + QByteArray(1000, '~') + "a;endmodule");
    reject(QByteArray(1024 * 1024 + 1, ' '));
}
} // namespace

int main(int argc, char **argv)
{
    try {
        check(argc == 2, "Expected repository root");
        benchmarks(QDir(QString::fromLocal8Bit(argv[1])));
        expressions();
        errors();
        qInfo() << "Array32 Verilog parser, reduction, LUT2 mapping and truth tables passed";
    } catch (const std::exception &e) {
        qCritical() << e.what();
        return 1;
    }
}
