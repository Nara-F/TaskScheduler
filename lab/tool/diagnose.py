from measure import command, sizes
from matrix import build, results, table, output, seeds, graphs, graph
import sys, itertools


def special(name):
    path = build / f"4097_{name}_0.txt"
    with path.open("w") as out:
        print(4097, file=out)
        for i in range(4097):
            if name == "half":
                ps = [] if i <= 2048 else [0]
            elif i == 4096:
                ps = [9, 4094]
            elif i == 4095:
                ps = [10, 4094]
            else:
                ps = [i - 1] if i else []
            print(len(ps), *ps, file=out)
    return (4097, name, 0)


def paths():
    for name in ["cross", "half"]:
        g = special(name)
        for v in "CD":
            output(*command(v, g, kind="verify" if name == "cross" else "checkhalf"))
    for v in ["A", "B", "C", "D", "Dbits", "Dvector"]:
        for g in [(64, "chain", 0), (256, "k32", 23), (4096, "k4", 11)]:
            output(*command(v, g, kind="verify"))
    header = "n family seed mode version hint wave input_edges reserved_chunks wall_ns peak_window_slots peak_pending bitmask_submits fallback_submits migration_count registered_edges copied rebuilt peak_bytes trigger migration_ns lock_ns states capacity_or_buckets chunks"
    with (results / "exp3/paths.csv").open("w") as out, (
        results / "exp4/events.csv"
    ).open("w") as events:
        write = table(out, header)
        event = table(events, header)
        for v in "CD":
            for g in graphs([64, 256, 1024, 2048, 4096, 8192], [4, 32], True):
                for mode in ("natural", "controlled"):
                    line = output(
                        *command(v + "inspect", g, mode, rounds=1, kind="diag")
                    )[0]
                    write([*g, mode, v, 0, 1, *line.split(",")])
            for n, s, h in itertools.product(sizes, seeds, [0, 1]):
                g = n, "k4", s
                lines = output(
                    *command(
                        v + "inspect", g, rounds=2, kind="diag", hint=h, release=0
                    ),
                    graph(128, "k4", s),
                )
                for i, line in enumerate(lines):
                    event([*g, "controlled", v, h, i + 1, *line.split(",")])
            for i in range(20):
                line = output(
                    *command(
                        v + "inspect", special("half"), rounds=1, kind="half", release=0
                    )
                )[0]
                event([4097, "half", 0, "controlled", v, 0, i + 1, *line.split(",")])


def memory():
    with (results / "exp5/memory.csv").open("w") as out:
        write = table(
            out,
            "version scenario seed release wave n wall_ns states capacity_or_buckets chunks hwm_kib rss_kib release_ns after_states after_capacity_or_buckets after_chunks after_hwm_kib after_rss_kib",
        )
        for v, scenario, release, s in itertools.product(
            "ABCD", ["steady", "pulse"], [0, 1], seeds
        ):
            steady = scenario == "steady"
            args = command(
                v + "memory",
                (64 if steady else 128, "k4", s),
                rounds=1000 if steady else 150,
                kind="memory",
                release=release,
            )
            if not steady:
                args.append(graph(8192, "k4", s))
            for line in output(*args):
                write([v, scenario, s, release, *line.split(",")])


if __name__ == "__main__":
    for arg in sys.argv[1:]:
        dict(paths=paths, memory=memory)[arg]()
