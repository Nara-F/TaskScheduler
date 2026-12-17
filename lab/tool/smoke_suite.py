"""Fast checks on freshly compiled binaries. No benchmark CSV writes."""

from matrix import build, output
from measure import command
from diagnose import special


def test():
    # 0 -> 1,2 ; 1 -> 4 ; 2 -> 3. FIFO differs from numerical order.
    path = build / "fifo.txt"
    path.write_text("5\n0\n1 0\n1 0\n1 2\n1 1\n")
    expected = 0
    for i in (0, 1, 2, 4, 3):
        expected = (expected * 1000003 + i + 1) % 2**64
    for m in [1, 2, 3]:
        diag = output(build / "heap", path, m, 1)[0].split(",")
        assert int(diag[-1]) == expected
        count, a, b, c, total = map(
            int, output(build / "kernel", path, m, 1)[0].split(",")
        )
        assert total == expected * count % 2**64 and a + b + c >= 100000000
    for v in ["A", "B", "C", "D", "Dbits", "Dvector"]:
        for g in [(64, "chain", 0), (256, "k32", 23), (4096, "k4", 11)]:
            output(*command(v, g, kind="verify"))
        assert len(output(*command(v, (64, "k4", 11), rounds=2))) == 2
    for v in "CD":
        for name, kind in [("cross", "verify"), ("half", "checkhalf")]:
            output(*command(v, special(name), kind=kind))
        for n, h in [(64, 0), (65, 0), (2560, 1), (2561, 1), (4096, 0), (4097, 0)]:
            row = list(
                map(
                    int,
                    output(
                        *command(
                            v + "inspect", (n, "k4", 11), kind="diag", rounds=1, hint=h
                        )
                    )[0].split(","),
                )
            )
            assert row[5] == (0 if n == 2561 else min(n, 4096))
            assert row[7] == int(n == 4097)
        assert len(output(*command(v, (1024, "k16", 11), "natural", 4, 1, 4, 200))) == 1
    print("FIFO, dependency ordering, migration and callback checks passed")


if __name__ == "__main__":
    test()
