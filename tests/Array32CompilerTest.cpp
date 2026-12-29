#include "molecular/Array32Compiler.h"
#include "molecular/Array32Logic.h"
#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <stdexcept>

using namespace mol::fpga;

namespace
{
void require(bool ok, const char *why)
{
    if (!ok)
        throw std::runtime_error(why);
}

template <class F> void rejected(F operation, const QString &message)
{
    try {
        operation();
    } catch (const std::runtime_error &error) {
        if (QString::fromUtf8(error.what()).contains(message, Qt::CaseInsensitive))
            return;
        throw;
    }
    throw std::runtime_error("Invalid compilation succeeded");
}

void run(const QString &root)
{
    auto read = [&](const QString &name) {
        QFile file(root + "/benchmarks/" + name + ".v");
        require(file.open(QIODevice::ReadOnly), "Missing Verilog fixture");
        return file.readAll();
    };
    auto check = [&](QString name, int count, int outputs, auto logic) {
        int last = -1;
        auto result = compileArray32(read(name), nullptr, [&](int p) {
            require(p >= last && p <= 100, "Non-monotonic FPGA progress");
            last = p;
        });
        require(last == 100 && result.exhaustive && result.vectors == (1 << count), "Insufficient frames");
        require(result.inputs.size() == count && result.outputs.size() == outputs, "Wrong I/O counts");
        require(result.luts > 0 && result.luts + result.relays <= 32 && result.switches > 0 &&
                    result.crossings >= result.simultaneous && result.bits.size() == 304 &&
                    !array32DelayMismatches(result.bits),
                "Invalid Array32 image");
        for (int word = 0; word < qMin(256, result.vectors); ++word) {
            const auto pin = [&](QString key) {
                const auto slot = result.inputs.indexOf(key);
                require(slot >= 0, "Wrong input binding");
                return (word >> slot) & 1;
            };
            const auto observed = evaluateArray32(result.bits, word) & ((1u << outputs) - 1);
            require(observed == quint32(logic(pin, word)), "Pin-level output mismatch");
        }
        return result;
    };
    const auto x = check("TOY/xor2_demo", 2, 1, [](auto bit, int) { return bit("a") ^ bit("b"); });
    require(x.luts == 1 && x.relays == 3 && x.switches == 30 && x.crossings == 10 && x.simultaneous == 1,
            "Unexpected physical XOR resource usage");
    check("TOY/HA", 2, 2, [](auto bit, int) { return bit("x") + bit("y"); });
    check("TOY/FA", 3, 2, [](auto bit, int) { return bit("x") + bit("y") + bit("cin"); });
    check("fontes18/c17", 5, 2, [](auto bit, int) {
        int e = !(bit("pi2") & bit("pi3"));
        return ((bit("pi0") & bit("pi2")) | (bit("pi1") & e)) + 2 * ((bit("pi1") | bit("pi4")) & e);
    });
    check("TOY/mux41", 6, 1, [](auto bit, int) { return bit(QString("in%1").arg(bit("s0") + 2 * bit("s1"))); });
    const auto parity =
        check("fontes18/parity", 16, 1, [](auto, int w) { return qPopulationCount(unsigned(w)) & 1; });
    require(parity.luts == 15 && parity.relays == 0, "Unbalanced parity tree");

    const auto source = read("TOY/xor2_demo");
    for (auto mode : {MappingMode::FixedOrder, MappingMode::LegalSearch})
        require(compileArray32(source, nullptr, {}, mode).vectors == 4, "Alternative mapping failed");
    const auto aliases =
        compileArray32("module t(input a,output x,y,z); assign x=a;assign y=1'b0;assign z=1'b1;endmodule");
    require((evaluateArray32(aliases.bits, 1) & 7) == 5, "Constant or relay output failed");
    const auto widths =
        compileArray32("module t(input a,output y,z); assign y=(~a==0), z=(~a==1'b0); endmodule");
    require(widths.exhaustive && widths.vectors == 2 && (evaluateArray32(widths.bits, 0) & 3) == 0 &&
                (evaluateArray32(widths.bits, 1) & 3) == 2,
            "Unsized zero must widen the complement before comparison");
    const auto wide =
        compileArray32("module t(input a,b,c,d,e,f,g,h,i,j,k,l,m,n,o,p,q,output z);assign z=a^q;endmodule");
    require(!wide.exhaustive && wide.vectors == 4096, "A sampled run was reported as exhaustive");
    rejected(
        [&] {
            compileArray32("module t(input a,b,c,d,e,f,g,h,i,output x,y,z,p,q,r,s,t,u);"
                           "assign x=a;assign y=b;assign z=c;assign p=d;assign q=e;"
                           "assign r=f;assign s=g;assign t=h;assign u=i;endmodule");
        },
        "bank");
    rejected([&] { compileArray32(QByteArray(1024 * 1024 + 1, ' ')); }, "1 MiB");
    std::atomic_bool cancel{false};
    rejected(
        [&] {
            compileArray32(source, &cancel, [&](int p) {
                if (p >= 10)
                    cancel.store(true);
            });
        },
        "cancel");
}
} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    try {
        run(app.arguments().value(1));
    } catch (const std::exception &e) {
        qCritical() << e.what();
        return 1;
    }
    return 0;
}
