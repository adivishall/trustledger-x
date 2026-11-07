#!/usr/bin/env python3
"""Convert PROJECT_SUMMARY.md into a formatted Word (.docx) document."""
import re
import sys

from docx import Document
from docx.enum.text import WD_ALIGN_PARAGRAPH
from docx.oxml.ns import qn
from docx.shared import Pt, RGBColor, Inches

SRC = "PROJECT_SUMMARY.md"
DST = "PROJECT_SUMMARY.docx"

INLINE = re.compile(r"(\*\*.+?\*\*|`[^`]+`|\*[^*]+\*)")


def add_inline(par, text):
    """Render **bold**, `code`, and *italic* runs."""
    for piece in INLINE.split(text):
        if not piece:
            continue
        if piece.startswith("**") and piece.endswith("**") and len(piece) > 4:
            run = par.add_run(piece[2:-2])
            run.bold = True
        elif piece.startswith("`") and piece.endswith("`") and len(piece) > 2:
            run = par.add_run(piece[1:-1])
            run.font.name = "Consolas"
            run.font.size = Pt(9.5)
            run.font.color.rgb = RGBColor(0xB0, 0x30, 0x30)
            shd = run._element.get_or_add_rPr()
            el = shd.makeelement(qn("w:shd"), {qn("w:val"): "clear", qn("w:fill"): "F2F2F2"})
            shd.append(el)
        elif piece.startswith("*") and piece.endswith("*") and len(piece) > 2:
            run = par.add_run(piece[1:-1])
            run.italic = True
        else:
            par.add_run(piece)


def split_cells(raw):
    """Split a pipe-table row, ignoring pipes inside `code spans`."""
    cells, buf, in_code = [], [], False
    for ch in raw.strip("|"):
        if ch == "`":
            in_code = not in_code
        if ch == "|" and not in_code:
            cells.append("".join(buf).strip())
            buf = []
        else:
            buf.append(ch)
    cells.append("".join(buf).strip())
    return cells


def strip_inline(text):
    """Remove markdown emphasis markers from heading text."""
    return re.sub(r"(`|\*\*|\*)([^`]*)\1", r"\2", text).strip()


def parse_table(lines, i):
    """Return (rows, next_index) for a pipe table starting at lines[i]."""
    rows = []
    while i < len(lines) and lines[i].strip().startswith("|"):
        raw = lines[i].strip()
        if re.match(r"^\|[\s:|-]+\|$", raw):  # separator row
            i += 1
            continue
        rows.append(split_cells(raw))
        i += 1
    return rows, i


def main():
    with open(SRC, encoding="utf-8") as fh:
        lines = fh.read().split("\n")

    doc = Document()
    style = doc.styles["Normal"]
    style.font.name = "Calibri"
    style.font.size = Pt(10.5)
    for name, size, color in (("Title", 26, "1F3864"), ("Heading 1", 17, "1F3864"),
                              ("Heading 2", 14, "2E5395"), ("Heading 3", 12, "2E5395")):
        st = doc.styles[name]
        st.font.name = "Calibri"
        st.font.size = Pt(size)
        st.font.color.rgb = RGBColor.from_string(color)
        st.font.bold = True

    i = 0
    n = len(lines)
    while i < n:
        line = lines[i]
        stripped = line.strip()

        # fenced code block
        if stripped.startswith("```"):
            i += 1
            block = []
            while i < n and not lines[i].strip().startswith("```"):
                block.append(lines[i])
                i += 1
            i += 1
            if block:
                p = doc.add_paragraph()
                p.paragraph_format.left_indent = Inches(0.25)
                p.paragraph_format.space_before = Pt(6)
                p.paragraph_format.space_after = Pt(6)
                run = p.add_run("\n".join(block))
                run.font.name = "Consolas"
                run.font.size = Pt(9)
                rpr = run._element.get_or_add_rPr()
                rpr.append(rpr.makeelement(qn("w:shd"),
                                           {qn("w:val"): "clear", qn("w:fill"): "F6F8FA"}))
            continue

        # horizontal rule
        if stripped in ("---", "***"):
            p = doc.add_paragraph()
            p.paragraph_format.space_before = Pt(2)
            p.paragraph_format.space_after = Pt(2)
            pPr = p._element.get_or_add_pPr()
            bdr = pPr.makeelement(qn("w:pBdr"), {})
            bottom = bdr.makeelement(qn("w:bottom"),
                                     {qn("w:val"): "single", qn("w:sz"): "6",
                                      qn("w:color"): "BFBFBF"})
            bdr.append(bottom)
            pPr.append(bdr)
            i += 1
            continue

        # headings
        m = re.match(r"^(#{1,4})\s+(.*)$", stripped)
        if m:
            level, text = len(m.group(1)), strip_inline(m.group(2))
            if level == 1:
                doc.add_heading(text, level=0)
            else:
                doc.add_heading(text, level=level - 1)
            i += 1
            continue

        # table
        if stripped.startswith("|") and i + 1 < n and lines[i + 1].strip().startswith("|"):
            rows, i = parse_table(lines, i)
            if rows:
                cols = max(len(r) for r in rows)
                table = doc.add_table(rows=0, cols=cols)
                table.style = "Light Grid Accent 1"
                for r, row in enumerate(rows):
                    cells = table.add_row().cells
                    for c in range(cols):
                        text = row[c] if c < len(row) else ""
                        para = cells[c].paragraphs[0]
                        add_inline(para, text)
                        for run in para.runs:
                            run.font.size = Pt(9.5)
                            if r == 0:
                                run.bold = True
                doc.add_paragraph()
            continue

        # bullets
        m = re.match(r"^(\s*)[-*]\s+(.*)$", line)
        if m:
            indent = len(m.group(1))
            para = doc.add_paragraph(style="List Bullet" if indent < 2 else "List Bullet 2")
            add_inline(para, m.group(2))
            i += 1
            continue

        # numbered list
        m = re.match(r"^(\s*)(\d+)\.\s+(.*)$", line)
        if m:
            para = doc.add_paragraph(style="List Number")
            add_inline(para, m.group(3))
            i += 1
            continue

        # blank
        if not stripped:
            i += 1
            continue

        # plain paragraph (merge continuation lines)
        para = doc.add_paragraph()
        add_inline(para, stripped)
        i += 1

    # footer note
    doc.save(DST)
    print(f"wrote {DST}")


if __name__ == "__main__":
    sys.exit(main())
