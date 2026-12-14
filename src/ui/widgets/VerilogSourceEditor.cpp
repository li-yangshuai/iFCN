#include "VerilogSourceEditor.h"
#include "ui/UiScale.h"

#include <QPainter>
#include <QRegularExpression>
#include <QSet>
#include <QSyntaxHighlighter>
#include <QTextBlock>
#include <QWheelEvent>

namespace {
class VerilogHighlighter final : public QSyntaxHighlighter
{
public:
    explicit VerilogHighlighter(QTextDocument *document) : QSyntaxHighlighter(document)
    {
        UiScale::onChanged(this, [this] {
            const bool dark = UiScale::isDark();
            const QColor nextKeyword(dark ? "#c678dd" : "#0000ff");
            if (keyword == nextKeyword) return;
            keyword = nextKeyword;
            control = QColor(dark ? "#e06c75" : "#af00db");
            comment = QColor(dark ? "#858d9e" : "#008000");
            number = QColor(dark ? "#d19a66" : "#098658");
            string = QColor(dark ? "#98c379" : "#a31515");
            directive = QColor(dark ? "#e5c07b" : "#795e26");
            port = QColor(dark ? "#56b6c2" : "#267f99");
            operation = QColor(dark ? "#e06c75" : "#af00db");
            declaration = QColor(dark ? "#61afef" : "#795e26");
            rehighlight();
        });
    }

protected:
    void highlightBlock(const QString &text) override
    {
        static const QSet<QString> keywords {
            "always", "always_comb", "always_ff", "always_latch", "and", "assign", "automatic",
            "buf", "bufif0", "bufif1", "cell", "cmos", "config", "endconfig", "const",
            "deassign", "defparam", "design", "edge", "enum", "event", "final", "force",
            "function", "endfunction", "genvar", "highz0", "highz1", "incdir", "include",
            "initial", "inout", "input", "instance", "int", "integer", "interface", "endinterface",
            "large", "liblist", "library", "localparam", "logic", "macromodule", "medium",
            "module", "endmodule", "nand", "negedge", "nmos", "nor", "noshowcancelled", "not",
            "notif0", "notif1", "or", "output", "package", "endpackage", "parameter", "pmos",
            "posedge", "primitive", "endprimitive", "pull0", "pull1", "pulldown", "pullup",
            "pulsestyle_ondetect", "pulsestyle_onevent", "rcmos", "real", "realtime", "reg",
            "release", "rnmos", "rpmos", "rtran", "rtranif0", "rtranif1", "scalared",
            "showcancelled", "signed", "small", "specify", "endspecify", "specparam", "static",
            "strong0", "strong1", "struct", "supply0", "supply1", "table", "endtable", "task",
            "endtask", "time", "tran", "tranif0", "tranif1", "tri", "tri0", "tri1", "triand",
            "trior", "trireg", "typedef", "unsigned", "use", "uwire", "var", "vectored",
            "wand", "weak0", "weak1", "wire", "wor", "xnor", "xor"
        };
        static const QSet<QString> flow {
            "begin", "end", "case", "casex", "casez", "default", "disable", "endcase", "else",
            "for", "forever", "fork", "generate", "endgenerate", "if", "ifnone", "join",
            "repeat", "return", "wait", "while"
        };
        // Match whole tokens from left to right so comment markers in strings and
        // escaped identifiers cannot affect the highlighting of subsequent lines.
        static const QRegularExpression tokens(QStringLiteral(R"verilog(
                \\\S+
              | //.* | /\*.*?(?:\*/|$)
              | "(?:[^"\\]|\\.)*"?
              | [`$][A-Za-z_][A-Za-z_0-9$]*
              | (?:\d[\d_]*)?'[sS]?[bBoOdDhH]\s*[\da-fA-FxXzZ_?]+ | '[01xXzZ]
              | \d[\d_]*(?:\.\d[\d_]*)?(?:[eE][+-]?\d[\d_]*)?
              | [A-Za-z_][A-Za-z_0-9$]*
              | [=~!+*%&|^?:<>-]
            )verilog"), QRegularExpression::ExtendedPatternSyntaxOption);

        constexpr int inComment = 1;
        setCurrentBlockState(0);
        int offset = 0;
        if (previousBlockState() == inComment) {
            const int end = text.indexOf("*/");
            if (end < 0) {
                setFormat(0, text.size(), comment);
                setCurrentBlockState(inComment);
                return;
            }
            offset = end + 2;
            setFormat(0, offset, comment);
        }
        bool expectName = false;
        auto matches = tokens.globalMatch(text, offset);
        while (matches.hasNext()) {
            const auto match = matches.next();
            const QString token = match.captured();
            const auto first = token.front();
            QColor color;
            if (first == '/') {
                color = comment;
                if (token.startsWith("/*") && (token.size() < 4 || !token.endsWith("*/")))
                    setCurrentBlockState(inComment);
            } else if (first == '"') color = string;
            else if (first.isDigit() || first == '\'') color = number;
            else if (first == '$' || first == '`') color = directive;
            else if (token == "input" || token == "output" || token == "inout"
                     || token == "wire" || token == "reg" || token == "logic") color = port;
            else if (token == "assign" || QStringLiteral("=~!+*%&|^?:<>-").contains(first)) color = operation;
            else if (keywords.contains(token)) color = keyword;
            else if (expectName) color = declaration;
            else if (flow.contains(token)) color = control;
            expectName = token == "module" || token == "function" || token == "task";
            if (color.isValid()) setFormat(match.capturedStart(), token.size(), color);
        }
    }

private:
    QColor keyword, control, comment, number, string, directive, port, operation, declaration;
};
}

VerilogSourceEditor::VerilogSourceEditor(QWidget *parent)
    : QPlainTextEdit(parent), lineNumbers(new QWidget(this))
{
    lineNumbers->setObjectName("verilogLineNumbers");
    lineNumbers->installEventFilter(this);
    new VerilogHighlighter(document());
    connect(this, &QPlainTextEdit::blockCountChanged, this, &VerilogSourceEditor::updateGutter);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, &VerilogSourceEditor::highlightCurrentLine);
    connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect &rect, int dy) {
        if (dy) lineNumbers->scroll(0, dy);
        else lineNumbers->update(0, rect.y(), lineNumbers->width(), rect.height());
    });
    UiScale::onChanged(this, [this] {
        setWorkspaceScale(UiScale::workspacePercent(window()->width()));
        highlightCurrentLine();
    });
}

void VerilogSourceEditor::setWorkspaceScale(int scale)
{
    workspaceScale = scale;
    auto code = UiScale::codeFont(11, scale);
    code.setPointSizeF(qMax(1.0, code.pointSizeF() + extraPoints));
    setFont(code);
    updateGutter();
}

void VerilogSourceEditor::updateGutter()
{
    const int digits = qMax(2, QString::number(blockCount()).size());
    const int width = digits * fontMetrics().horizontalAdvance('9') + UiScale::px(22, workspaceScale);
    if (viewportMargins().left() != width) setViewportMargins(width, 0, 0, 0);
    const auto area = viewport()->geometry();
    lineNumbers->setGeometry(area.left() - width, area.top(), width, area.height());
    lineNumbers->update();
}

void VerilogSourceEditor::paintLineNumbers()
{
    QPainter painter(lineNumbers);
    const bool dark = UiScale::isDark();
    const QColor active(dark ? "#d7dae0" : "#252526");
    const QColor inactive(dark ? "#7f848e" : "#737373");
    painter.fillRect(lineNumbers->rect(), palette().base());
    painter.setFont(font());
    const int current = textCursor().blockNumber();
    for (auto block = firstVisibleBlock(); block.isValid(); block = block.next()) {
        const auto rect = blockBoundingGeometry(block).translated(contentOffset());
        if (rect.top() >= lineNumbers->height()) break;
        if (!block.isVisible() || rect.bottom() < 0) continue;
        painter.setPen(block.blockNumber() == current ? active : inactive);
        painter.drawText(0, qRound(rect.top()), lineNumbers->width() - UiScale::px(8, workspaceScale),
                         fontMetrics().height(), Qt::AlignRight | Qt::AlignVCenter,
                         QString::number(block.blockNumber() + 1));
    }
}

void VerilogSourceEditor::highlightCurrentLine()
{
    QTextEdit::ExtraSelection line;
    line.format.setBackground(QColor(UiScale::isDark() ? "#383e4a" : "#f1f5fa"));
    line.format.setProperty(QTextFormat::FullWidthSelection, true);
    line.cursor = textCursor();
    line.cursor.clearSelection();
    setExtraSelections({line});
    lineNumbers->update();
}

bool VerilogSourceEditor::eventFilter(QObject *object, QEvent *event)
{
    if (object == lineNumbers && event->type() == QEvent::Paint) {
        paintLineNumbers();
        return true;
    }
    return QPlainTextEdit::eventFilter(object, event);
}

void VerilogSourceEditor::resizeEvent(QResizeEvent *event)
{
    QPlainTextEdit::resizeEvent(event);
    updateGutter();
}

void VerilogSourceEditor::changeEvent(QEvent *event)
{
    QPlainTextEdit::changeEvent(event);
    if (event->type() == QEvent::FontChange) updateGutter();
}

void VerilogSourceEditor::wheelEvent(QWheelEvent *event)
{
    if (!event->modifiers().testFlag(Qt::ControlModifier))
        return QPlainTextEdit::wheelEvent(event);
    const int delta = event->angleDelta().y();
    if (delta) {
        zoomIn(delta > 0 ? 1 : -1);
        extraPoints = font().pointSizeF() - UiScale::codeFont(11, workspaceScale).pointSizeF();
    }
    event->accept();
}
