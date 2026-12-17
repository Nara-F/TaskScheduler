"""Patch only exported C/D diagnostic copies. Keep every insertion inside task_mutex."""


def inject(cpp, v):
    def replace(old, new, count=1):
        nonlocal cpp
        if cpp.count(old) != count:
            raise ValueError((old, cpp.count(old)))
        cpp = cpp.replace(old, new)

    begin = cpp.index("TaskId BlockingThreadPoolScheduler::submit(")
    prefix, cpp = cpp[:begin], cpp[begin:]
    lock = "std::unique_lock<std::mutex> lock(task_mutex);"
    cpp = cpp.replace(
        lock, lock + "\n    const auto acquired=tick(); bool moving=false;", 1
    )
    replace(
        "++batch.unresolved_dependencies;",
        "++batch.unresolved_dependencies; ++probe.edges;",
        2,
    )
    replace(
        "++pending_batch_count;",
        """++pending_batch_count;
    probe.pending=std::max(probe.pending,pending_batch_count);
    if(use_bitmask){++probe.bitmap;probe.window=std::max(probe.window,bitmask_count);}
    else ++probe.fallback;""",
        2,
    )
    call = "migrateBitmaskToMap();" if v == "C" else "migrateBitmaskToVector(1);"
    replace(
        call,
        """moving=true; ++probe.migrations;
    probe.trigger=probe.bitmap+probe.fallback+1;
    const auto started=tick();
    allocated=peak=0; tracking=true;
    """
        + call
        + """
    probe.migration_ns+=tick()-started;""",
    )
    replace(
        "lock.unlock();", "if(moving)probe.lock_ns+=tick()-acquired; lock.unlock();", 2
    )
    cpp = prefix + cpp
    replace(
        "dst.remaining = src.remaining;",
        "++probe.copied; dst.remaining = src.remaining;",
    )
    replace("dst.successors.push_back(", "++probe.rebuilt; dst.successors.push_back(")
    # End tracking before freeing old chunks. Count the live old blocks separately.
    marker = "task_states.swap(migrated);" if v == "C" else "use_bitmask = false;"
    replace(
        marker,
        """if(tracking){
    tracking=false;
    size_t bytes=peak;
    for(auto& chunk:bitmask_chunks)if(chunk)bytes+=malloc_usable_size(chunk.get());
    probe.bytes=std::max(probe.bytes,bytes);
    }
    """ + marker,
    )
    return '#include "probe.hpp"\n#define COUNT_HEAP\n#include "heap.hpp"\n' + cpp
