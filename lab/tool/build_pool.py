from matrix import build
import subprocess, sys

revs = dict(A="01b88b7", B="e7439bd", C="195d424", D="8c2608f")


def compile_one(label):
    v = label[0]
    d = build / label
    d.mkdir(exist_ok=True, parents=True)
    subprocess.run(
        ["tar", "-xC", d],
        input=subprocess.check_output(["git", "archive", revs[v], "src", "include"]),
        check=True,
    )
    header = d / "include/task_scheduler/thread_pools.hpp"
    source = d / "src/thread_pools.cpp"
    h = header.read_text()
    cpp = source.read_text()
    flags = [
        "-std=c++17",
        "-O3",
        "-g",
        "-DNDEBUG",
        "-pthread",
        "-fno-omit-frame-pointer",
        "-Ilab/tool",
        "-I" + str(d / "include"),
    ]
    if v in "CD":
        flags.append("-DHYBRID")
    if v in "AC":
        flags.append("-DIS_MAP")
    if label == "Dvector":
        h = h.replace("bool use_bitmask = true", "bool use_bitmask = false")
        cpp = cpp.replace("use_bitmask = true;", "use_bitmask = false;")
    if label == "Dbits":
        cpp = cpp.replace(
            "migrateBitmaskToVector(1);", 'throw std::logic_error("window exceeded");'
        )
    if label.endswith(("inspect", "memory")):
        flags.append("-DINSPECT")
        h = h.replace("private:", "public:")
        if v in "CD" and label.endswith("inspect"):
            from instrument import inject

            cpp = inject(cpp, v)
    header.write_text(h)
    source.write_text(cpp)
    subprocess.run(
        ["g++", *flags, "lab/tool/pool.cpp", source, "-o", d / "bench"], check=True
    )


if __name__ == "__main__":
    for name in sys.argv[1:]:
        compile_one(name)
