from matrix import build, results, graphs, graph, table, output, seeds
import random, sys, itertools, os

rng = random.Random(1123)
cpus = os.getenv("POOL_CPUS", "4-8")


def command(
    v,
    g,
    mode="controlled",
    workers=4,
    rounds=20,
    tasks=1,
    loops=0,
    hint=0,
    release=1,
    kind="time",
):
    return [
        "taskset",
        "-c",
        cpus,
        build / v / "bench",
        kind,
        graph(*g),
        mode,
        workers,
        rounds,
        tasks,
        loops,
        hint,
        release,
    ]


def run(file, jobs):
    with file.open("w", buffering=1) as out:
        write = table(
            out,
            "n family seed mode workers tasks us hint version round reserve_ns submit_ns drain_ns wall_ns",
        )
        for g, mode, w, t, u, h, vs in jobs:
            for v in rng.sample(vs, len(vs)):
                lines = output(*command(v, g, mode, w, 20, t, loops[u], h))
                if len(lines) != 20:
                    raise ValueError(g)
                for line in lines:
                    write([*g, mode, w, t, u, h, v, *line.split(",")])


loops = {0: 0}


def grain():
    global cpus
    cpus = os.getenv("GRAIN_CPUS", "0-8")
    with (results / "exp5/calibration.csv").open("w") as out:
        write = table(out, "target_ns loops measured_ns checksum")
        for line in output(
            "taskset", "-c", os.getenv("CAL_CPU", "4"), build / "D/bench", "calibrate"
        ):
            row = line.split(",")
            if abs(float(row[2]) / int(row[0]) - 1) > 0.10:
                raise ValueError("recalibrate")
            loops[int(row[0]) // 1000] = int(row[1])
            write(row)
    points = (
        [(4, 1, u) for u in (0, 1, 10, 100)]
        + [(w, 1, 1) for w in (1, 2, 8)]
        + [(4, t, 1) for t in (4, 16)]
    )
    run(
        results / "exp5/grain.csv",
        (
            (g, "natural", w, t, u, 0, "BD")
            for g in graphs([1024, 8192], [16])
            if g[1] != "fanout"
            for w, t, u in points
        ),
    )


def full():
    run(
        results / "exp3/rounds.csv",
        (
            (g, m, 4, 1, 0, 0, "ABCD")
            for g in graphs([64, 256, 1024, 2048, 4096, 8192], [4, 32], True)
            for m in ["natural", "controlled"]
        ),
    )


def forced():
    run(
        results / "exp2/forced.csv",
        (
            (g, "controlled", w, 1, 0, 0, ["Dbits", "Dvector"])
            for g in graphs([256, 2048, 4096], [4, 32])
            if g[1] != "fanout"
            for w in (1, 4)
        ),
    )


sizes = [63, 64, 65, 2559, 2560, 2561, 4095, 4096, 4097, 8192]


def boundary():
    run(
        results / "exp4/boundary.csv",
        (
            ((n, "k4", s), "controlled", 4, 1, 0, h, "CD")
            for n, s, h in itertools.product(sizes, seeds, [0, 1])
        ),
    )


def trace():
    with (results / "exp4/trace.csv").open("w") as out:
        write = table(out, "n seed hint version submit ns")
        for n, s, h, v in itertools.product([4097, 8192], seeds, [0, 1], "CD"):
            for line in output(
                *command(v, (n, "k4", s), rounds=1, kind="trace", hint=h)
            ):
                write([n, s, h, v, *line.split(",")])


if __name__ == "__main__":
    for key in sys.argv[1:]:
        print(key, flush=True)
        dict(full=full, forced=forced, grain=grain, boundary=boundary, trace=trace)[
            key
        ]()
