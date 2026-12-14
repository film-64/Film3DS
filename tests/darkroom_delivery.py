"""Check the Markdown queue without assuming that baseline claims are verified."""
from pathlib import Path
import re
from collections import Counter

path = Path(__file__).resolve().parents[1] / "docs/DARKROOM_DELIVERY_MATRIX.md"
text = path.read_text(encoding="utf-8")
tasks = re.findall(r"^- \[([ x])\] \*\*(\d{2}) (.+?)\*\* · P[012] · (\S+) · 基线「.+?」 · .+$", text, re.M)
assert [row[1] for row in tasks] == [f"{i:02}" for i in range(1, 63)], "missing, duplicated or reordered task"
assert len(set(row[2] for row in tasks)) == 62
records = {}
for line in text.splitlines():
    if re.match(r"^\| \d{2} ", line):
        key, *fields = [v.strip() for v in line.strip("|").split("|")]
        assert len(fields) == 4 and all(fields), line
        records[key] = fields
for mark, key, title, state in tasks:
    assert state in {"待处理", "进行中", "待验收", "待真机", "阻塞", "已验证"}, title
    assert (mark == "x") == (state == "已验证"), title
    if state in {"已验证", "阻塞", "进行中", "待真机"}:
        assert key in records, title
        assert re.search(r"\b[0-9a-f]{7,40}\b", records[key][-1]), title
print(len(tasks), dict(Counter(row[-1] for row in tasks)))
