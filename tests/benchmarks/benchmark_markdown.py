"""Small Markdown tables shared by the benchmark drivers."""


def table(title, headings, rows, note=""):
    def cell(value):
        if value is None or value == "":
            return "—"
        if isinstance(value, float):
            return f"{value:.6g}"
        return " ".join(str(value).splitlines()).replace("|", r"\|")

    def line(values):
        return "| " + " | ".join(map(cell, values)) + " |"

    lines = [f"# {title}", "", line(headings), line(["---"] * len(headings))]
    lines.extend(line(row) for row in rows)
    if note:
        lines.extend(("", note))
    return "\n".join(lines) + "\n"
