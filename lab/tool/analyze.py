import csv, sys
from collections import defaultdict
from statistics import median, quantiles
from matrix import results, table


def read(path):
    with (results / path).open() as f:
        return list(csv.DictReader(f))


def groups(rows, keys):
    data = defaultdict(list)
    for row in rows:
        data[tuple(row[k] for k in keys.split())].append(row)
    return data


def stats(values):
    q = quantiles(values, n=4, method="inclusive")
    return median(values), q[2] - q[0]


def med(rows, k):
    return median(float(row[k]) for row in rows)


def summarize(exp, src, dst, keys, versions, mode=None):
    rows = read(f"exp{exp}/{src}.csv")
    if mode:
        rows = [r for r in rows if r["mode"] == mode]
    metrics = ["wall", "reserve", "submit", "drain"]
    labels = ["ns", "iqr_ns", "reserve_ns", "submit_ns", "drain_ns"]
    ratios = (
        [("B", "D"), ("C", "D")] if src == "rounds" else [(versions[0], versions[1])]
    )
    with (results / f"exp{exp}/{dst}.csv").open("w") as f:
        write = table(
            f,
            keys
            + " "
            + " ".join(v + "_" + k for v in versions for k in labels)
            + " "
            + " ".join(a + "_" + b for a, b in ratios),
        )
        for key, rs in groups(rows, keys).items():
            wall = {}
            row = list(key)
            for v in versions:
                samples = [r for r in rs if r["version"] == v]
                assert sorted(int(r["round"]) for r in samples) == list(range(20))
                for r in samples:
                    assert (
                        int(r["wall_ns"])
                        == sum(int(r[k + "_ns"]) for k in metrics[1:])
                        > 0
                    )
                t, iqr = stats([int(r["wall_ns"]) for r in samples])
                wall[v] = t
                row.extend([t, iqr, *[med(samples, k + "_ns") for k in metrics[1:]]])
            write(row + [round(wall[a] / wall[b], 6) for a, b in ratios])


def kernel():
    keys = "n family seed"
    with (results / "exp2/summary.csv").open("w") as f:
        labels = "build_ns propagate_ns reset_ns total_ns iqr_ns peak_bytes".split()
        write = table(
            f,
            keys
            + " "
            + " ".join(f"M{i}_{l}" for i in [1, 2, 3] for l in labels)
            + " empty_rate M1_M2 M2_M3",
        )
        for key, rows in groups(read("exp2/kernel.csv"), keys).items():
            row = list(key)
            times = []
            assert len(set(r["checksum"] for r in rows)) == 1
            for m in "123":
                rs = [r for r in rows if r["mode"] == m]
                assert sorted(int(r["round"]) for r in rs) == list(range(20))
                values = []
                for r in rs:
                    n = int(r["iterations"])
                    assert int(r["checksum_sum"]) == int(r["checksum"]) * n % 2**64
                    parts = [
                        int(r[k + "_sum_ns"]) for k in ["build", "propagate", "reset"]
                    ]
                    assert sum(parts) >= 100000000
                    values.append([x / n for x in parts + [sum(parts)]])
                t, iqr = stats([v[-1] for v in values])
                times.append(t)
                row.extend(
                    [round(x, 2) for x in [*[median(v) for v in zip(*values)], iqr]]
                    + [rs[0]["peak_bytes"]]
                )
            write(
                row
                + [
                    round(int(rs[0]["empty_words"]) / int(rs[0]["scanned_words"]), 6),
                    round(times[0] / times[1], 6),
                    round(times[1] / times[2], 6),
                ]
            )


def initial():
    kernel()
    summarize(2, "forced", "pool", "n family seed workers", ["Dvector", "Dbits"])
    for mode in ["natural", "controlled"]:
        summarize(3, "rounds", mode, "n family seed", "ABCD", mode)


def refine():
    from measure import run

    jobs = set()
    for mode in ["natural", "controlled"]:
        for (family,), rs in groups(read(f"exp3/{mode}.csv"), "family").items():
            points = sorted(
                (int(n), med(series, "B_D")) for (n,), series in groups(rs, "n").items()
            )
            for (a, x), (b, y) in zip(points, points[1:]):
                if (x - 1) * (y - 1) > 0:
                    continue
                for n in [a, a + (b - a) // 3, a + 2 * (b - a) // 3, b]:
                    for s in (
                        [0] if family in ["chain", "fanout"] else [101, 103, 107]
                    ):
                        jobs.add(((n, family, s), mode, 4, 1, 0, 0, "BD"))
    run(results / "exp3/refine.csv", sorted(jobs))
    summarize(3, "refine", "crossings", "n family seed mode", "BD")


if __name__ == "__main__":
    for arg in sys.argv[1:]:
        dict(initial=initial, refine=refine)[arg]()
