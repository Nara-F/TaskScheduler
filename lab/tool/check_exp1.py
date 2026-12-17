"""Validate Lab 02 artifacts and print Markdown tables from the repository root."""
import csv
import itertools
import re
import xml.etree.ElementTree as ET
from pathlib import Path
from statistics import median, quantiles

out = Path("lab/results/exp1")
graphs = [("chain", "0", "0"), ("fanout", "0", "0")]
graphs.extend(itertools.product(["random_k"], ["4", "32"], "11 23 37 53 71".split()))
groups = list(itertools.product(["natural", "controlled"], ["1", "4"]))
expected = {(n, *graph, *group) for n, graph, group in
            itertools.product(["256", "1024", "4096"], graphs, groups)}
with (out / "rounds.csv").open() as f:
    rows = list(csv.reader(f))[1:]
raw = {tuple(row[:7]): list(map(int, row[7:])) for row in rows}
assert len(raw) == len(rows) == 288
with (out / "ab_baseline.csv").open() as f:
    data = list(csv.DictReader(f))
for row in data:
    key = tuple(list(row.values())[:6])
    expected.remove(key)
    for version in "AB":
        times = raw[key + (version,)]
        assert len(times) == 20 and min(times) > 0
        q1, _, q3 = quantiles(times, method="inclusive")
        assert median(times) == float(row[version + "_ns"])
        assert q3 - q1 == float(row[version + "_iqr_ns"])
    a = float(row["A_ns"])
    assert a / 1e6 == float(row["A_ms"])
    assert a / int(row["n"]) == float(row["A_ns_per_batch"])
    assert round(a / float(row["B_ns"]), 5) == float(row["A_over_B"])
assert not expected

print("|模式|线程|A 中位 ms|A 中位 ns/batch|A/B 中位数|")
print("|---|---:|---:|---:|---:|")
for mode, workers in groups + [("全部", "全部")]:
    selected = [r for r in data if mode == "全部" or (r["mode"], r["workers"]) == (mode, workers)]
    values = [median(float(r[k]) for r in selected) for k in ("A_ms", "A_ns_per_batch", "A_over_B")]
    print(f"|{mode}|{workers}|{values[0]:.3f}|{values[1]:.1f}|{values[2]:.3f}|")

print("\n|配置|样本数|哈希表|分配与释放|同步|")
print("|---|---:|---:|---:|---:|")
patterns = [r"_Hashtable|unordered_map", r"malloc|free|operator new|operator delete",
            r"pthread_mutex|pthread_cond|futex"]
for case, version in itertools.product(["1024_k4_w4", "4096_chain_w1"], "AB"):
    name = f"{version}_{case}"
    svg = out / "flamegraphs" / (name + ".svg")
    assert ET.parse(svg).find(".//{*}script") is not None
    stacks = [line.rsplit(" ", 1) for line in (out / "stacks" / f"{name}.folded").read_text().splitlines()]
    total = sum(int(count) for _, count in stacks)
    assert total > 0
    hits = [sum(int(count) for stack, count in stacks if re.search(p, stack)) for p in patterns]
    print(f"|[{name}]({svg.relative_to(out)})|{total}|" + "".join(f"{hit/total:.1%}|" for hit in hits))
