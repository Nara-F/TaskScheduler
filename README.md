# TaskScheduler

C++11 批量任务调度器。四种执行策略共用一套任务接口，阻塞线程池还支持异步提交有依赖的批次（DAG）。每个批次可以拆成多个并行子任务，**最后一个前驱完成后，后继批次才有资格运行**。

[调度实现](src/thread_pools.cpp) · [正确性测试](tests/README.md) · [性能实验](lab/README.md) · [完整报告](lab/results/report.md) · [复现步骤](lab/reproduce.md)

## 一张随机图和一条链

每批只做一个零负载任务时，调度器本身要花多少时间？早期版本在同一把锁下查哈希表、登记后继、更新就绪队列。用 Linux `perf` 和火焰图定位到哈希查找与内存分配后，先用连续位图替换哈希索引和后继邻接表，得到了方向相反的两个结果。

| 4 个工作线程，4,096 批 | 边数 | 哈希表 + 邻接表 | 位图原型 | 耗时变化 |
| --- | ---: | ---: | ---: | ---: |
| 随机 DAG，平均入度约 4 | 16,374 | 54.53 ms | 19.74 ms | **降低 63.8%** |
| 链式 DAG | 4,095 | 2.45 ms | 3.10 ms | **增加 26.4%** |

表中为 Intel i5-14600KF / WSL2 上的端到端中位耗时，变化率按[原始记录](data/e2e_results.csv)计算。[原型实验](data/dag_perf_report.md)同时改变了两种数据结构，单看这组结果无法判断位图贡献了多少。

### 把索引和后继存储拆开测

后续在 AMD Ryzen AI 9 H 365 上，用同一套 FIFO 规则逐项替换数据结构。下表为 [125 组单线程内核实验](lab/results/exp2/summary.csv)中，逐图计算「改动前耗时 / 改动后耗时」后取的中位数。

| 只改一处 | 保持不变 | 耗时比 |
| --- | --- | ---: |
| 哈希查找 → 连续批次 ID 直接索引 | 后继邻接表 | **2.435×** |
| 后继邻接表 → 分块位图 | 直接索引 | **1.064×** |

**直接索引的收益更稳定。** 链上每个批次最多只有一个后继，位图仍要扫描大片空字。4,096 批的链上，扫描的 64 位字中有 96.92% 为零。边更密集时，位图能省下邻接表反复扩容的成本。内核实验只测建图、完成传播和复位，线程池还要承担同步与唤醒开销。

## 阻塞线程池如何推进 DAG

1. **提交**。调用方按拓扑顺序提交。调度器把新批次登记到尚未完成的前驱上，用 `unresolved_dependencies` 记录还需等待的依赖数。
2. **执行**。就绪批次的子任务进入共享队列。工作线程在锁内取任务，在锁外运行回调，返回后递减该批次的 `remaining`。
3. **传播**。最后一个子任务完成时，遍历后继并递减依赖计数。计数归零且没有错误的非空批次入队。空批次和继承了错误的批次跳过回调，沿批次状态中的链表迭代传播，长链无需递归。

### 为什么第 4,097 次提交值得单独测

[当前实现](include/task_scheduler/thread_pools.hpp)按 `TaskId - batch_base_task_id` 定位状态，每 64 批分配一块，每行用 4,096 位表示后继。一个窗口从上次无错排空后开始，已完成的槽位也计入窗口大小。

- **流式提交**时，同一窗口的第 4,097 批触发锁内迁移。早期的[哈希回退版](https://github.com/Nara-F/TaskScheduler/tree/195d424019aeb1f4e84d04c1856faeafe2c74192)只迁移未完成或出错的批次。当前版本将整个窗口的状态复制到向量，只为未完成的批次重建后继邻接表，继续使用直接索引。
- **已知规模**时，在空窗口调用 `reserveBatches(n)`。当 `n > 2560` 时直接预留向量，否则按需预分配位图块。窗口已在使用位图时，按剩余的 4,096 槽容量判断。
- **无错排空**后，窗口起点前移，下一波重新使用位图。之前成功的批次 ID 仍可引用，显式调用 `releaseHistory()` 才会使旧 ID 失效。

在 4 线程、8,192 批、每批一个空任务的受控随机图（`k=4`）上，先挡住根任务，等提交完再放行，保证窗口无法提前排空。

| 当前实现 | 单次提交 p99 | 单次提交最大值 | 整图耗时 |
| --- | ---: | ---: | ---: |
| 无提示 | 0.402 µs | **724.531 µs** | 4.996 ms |
| 提前调用 `reserveBatches(8192)` | 1.172 µs | **7.154 µs** | 4.554 ms |

一次迁移只占 8,192 次提交中的一次，p99 看不到这个尖峰。容量提示降低了最大延迟，p99 反而升高。各列为 5 个种子的中位数，[逐次延迟](lab/results/exp4/latency.csv)与[含提示成本的整图耗时](lab/results/exp4/hints.csv)分开测量。更多拓扑、任务粒度和内存复用结果见[实验报告](lab/results/report.md)。

## 快速开始

需要 C++11 编译器、系统线程库和 CMake 3.16+。默认构建测试，还需 Python 3.8+。只构建库时加 `-DBUILD_TESTING=OFF`。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
(cd build && ctest --output-on-failure)
```

下面两个批次分别计算 `x + y` 和 `x + x`，第三批要等两边都完成才能读取中间结果。保存为 `main.cpp`。

```cpp
#include "task_scheduler/thread_pools.hpp"
#include <iostream>

struct Add : task_scheduler::Task {
    const int *a, *b;
    int *out;
    Add(const int *a, const int *b, int *out) : a(a), b(b), out(out) {}
    void executeTask(int i, int) override { out[i] = a[i] + b[i]; }
};

int main() {
    int x[] = {1, 2, 3}, y[] = {4, 5, 6};
    int left[3], right[3], result[3];
    Add sum(x, y, left), twice(x, x, right), join(left, right, result);
    task_scheduler::BlockingThreadPoolScheduler pool(4);
    auto a = pool.submit(&sum, 3, {});
    auto b = pool.submit(&twice, 3, {});
    pool.submit(&join, 3, {a, b});
    pool.waitForAll();
    for (int value : result) std::cout << value << '\n';  // 7, 11, 15
}
```

在 Linux 上从仓库根目录直接编译运行，或在自己的 CMake 项目中用 `add_subdirectory(external/TaskScheduler)` 引入并链接 `TaskScheduler::task_scheduler`。

```sh
g++ -std=c++11 -pthread -Iinclude main.cpp src/thread_pools.cpp -o example
./example
```

### 接口与并发约定

| 实现 | 测试参数 | 执行策略 |
| --- | --- | --- |
| `SequentialScheduler` | `sequential` | 调用线程逐个执行 |
| `SpawnPerCallScheduler` | `spawn` | 每次调用创建并回收线程 |
| `BusyWaitThreadPoolScheduler` | `busy-wait` | 常驻工作线程轮询新任务 |
| `BlockingThreadPoolScheduler` | `blocking` | 空闲时等待条件变量，支持跨批次并行 |

四种实现都支持同步 `execute(work, count)`。只有阻塞线程池支持异步 `submit()`，其 `execute()` 等价于提交无依赖批次后调用 `waitForAll()`，也会等待此前的工作。默认工作线程数为硬件并发数减一，至少为 1。参见[接口声明](include/task_scheduler/scheduler.hpp)和[四种策略的实测对照](tests/README.md#四种执行策略的取舍)。

- `TaskId` 标识整个批次，回调参数 `i` 是批内索引。依赖只能引用同一调度器已提交且未释放的 ID。零任务批次可以用作汇合点。
- 同一个调度器的接口调用由调用方串行化。任务和数据由调用方持有，须存活到执行结束。并发回调应写入独立位置或自行同步，回调内不能等待或销毁当前调度器。
- 回调抛错时，依赖它的批次跳过执行，独立分支继续。排空后 `waitForAll()` 重抛首个未报告的异常。错误记录会阻止自动复位。确认不再引用旧 ID 后可调用 `releaseHistory()` 清理，若有未报告错误，该调用会先抛出异常。

## 验证与重放

```sh
python3 tests/run_tests.py custom --scheduler all --batches 24 --tasks-per-batch 7 \
    --weight-range 0 2000 --dag random --seed 42 --iterations 2 --save-config build/dag.json
python3 tests/run_tests.py custom --config build/dag.json --scheduler blocking --threads 8 --iterations 3
```

配置固定依赖边、提交顺序和每个子任务的工作量，线程交错仍由运行时决定。[测试执行器](tests/test_runner.cpp)检查每个子任务恰好执行一次、前驱全部完成、结果与串行参考一致。[专项校验](lab/tool/verify.hpp)还覆盖空批次链、失效 ID 和异常传播。运行方法见[测试指南](tests/README.md)。
