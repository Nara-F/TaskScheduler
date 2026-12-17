"""Check coverage independently of the measured times. Run with Python assertions enabled."""

from itertools import product
from analyze import read, groups, med
from matrix import graphs, seeds
from measure import sizes


def exact(path, fields, expected):
    rows = read(path + ".csv")
    actual = [tuple(row[k] for k in fields.split()) for row in rows]
    required = {tuple(map(str, x)) for x in expected}
    assert len(actual) == len(required) and set(actual) == required, path


def check():
    if not __debug__:
        raise RuntimeError("Do not disable assertions")
    exact(
        "exp2/pool",
        "n family seed workers",
        (
            (*g, w)
            for g in graphs([256, 2048, 4096], [4, 32])
            if g[1] != "fanout"
            for w in [1, 4]
        ),
    )
    exact(
        "exp3/paths",
        "n family seed mode version",
        (
            (*g, m, v)
            for g in graphs([64, 256, 1024, 2048, 4096, 8192], [4, 32], True)
            for m, v in product(["natural", "controlled"], "CD")
        ),
    )
    refined = set()
    for m in ["natural", "controlled"]:
        for (family,), rows in groups(read("exp3/" + m + ".csv"), "family").items():
            points = sorted(
                (int(n), med(rs, "B_D")) for (n,), rs in groups(rows, "n").items()
            )
            for (a, x), (b, y) in zip(points, points[1:]):
                if min(x, y) <= 1 <= max(x, y):
                    for n in [a, (2 * a + b) // 3, (a + 2 * b) // 3, b]:
                        for s in (
                            [0] if family in ("chain", "fanout") else [101, 103, 107]
                        ):
                            refined.add((n, family, s, m))
    exact("exp3/crossings", "n family seed mode", refined)
    exact("exp4/hints", "n seed hint", product(sizes, seeds, [0, 1]))
    exact(
        "exp4/latency",
        "n seed hint version",
        product([4097, 8192], seeds, [0, 1], "CD"),
    )
    exact(
        "exp4/events",
        "n family seed hint version wave",
        list(product(sizes, ["k4"], seeds, [0, 1], "CD", [1, 2]))
        + list(product([4097], ["half"], [0], [0], "CD", range(1, 21))),
    )
    exact(
        "exp5/reuse",
        "version scenario seed release",
        product("ABCD", ["steady", "pulse"], seeds, [0, 1]),
    )
    points = (
        {(4, 1, u) for u in [0, 1, 10, 100]}
        | {(w, 1, 1) for w in [1, 2, 4, 8]}
        | {(4, t, 1) for t in [1, 4, 16]}
    )
    exact(
        "exp5/performance",
        "n family seed workers tasks us",
        (
            (*g, *point)
            for g in graphs([1024, 8192], [16])
            if g[1] != "fanout"
            for point in points
        ),
    )
    for r in read("exp2/kernel.csv"):
        n = int(r["n"])
        expected = (
            sum((n + 63) // 64 - i // 64 for i in range(n)) if r["mode"] == "3" else 0
        )
        assert 0 <= int(r["empty_words"]) <= int(r["scanned_words"]) == expected
        assert int(r["peak_bytes"]) > 0
    print("Matrix coverage and scan counts verified")


if __name__ == "__main__":
    check()
