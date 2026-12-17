# TaskScheduler

C++11 批量任务调度器。支持串行执行、按批创建线程、忙等待线程池和阻塞线程池。阻塞线程池还支持异步提交有依赖的批次（DAG）。批内的子任务可以并行执行，批次之间由依赖关系决定执行顺序。

[调度实现](src/thread_pools.cpp) · [正确性测试](tests/README.md) · [四方案实验](lab/README.md) · [完整报告](lab/results/report.md) · [复现步骤](lab/reproduce.md)

## 1. 从纯哈希版开始

阻塞线程池要回答两个问题。一个子任务执行完，怎么找到它所属的批次？整个批次完成后，又该通知哪些后继？

最初的实现用 `unordered_map<TaskId, BatchState>` 查找批次，每个批次用 `vector<TaskId>` 保存后继。提交时把新批次登记到未完成的前驱上，完成时沿后继表递减前驱计数。**最后一个前驱完成后，就绪批次才会入队。** 成功完成的批次随即从哈希表删除，长期复用线程池也无需一直保存成功记录。

代价出现在短任务上。提交线程和工作线程共用 `task_mutex`，查表、插入状态、扩容后继表都发生在锁内。对 1,024 批、4 个工作线程的随机图（`k=4`）用 Linux `perf` 采样，[基线火焰图](lab/results/exp1/flamegraphs/A_1024_k4_w4.svg)中 29.2% 的用户态样本包含哈希表符号，27.9% 包含分配或释放符号。两类调用栈可以重叠。

## 2. 小规模图用位图，大窗口保留回退路径

批次 ID 连续递增，可以直接用偏移量定位状态。如果窗口足够小，还能给每个前驱分配一行位图。登记一条依赖只需置一位，前驱完成时枚举置位即可找到后继，省去了逐行扩容。

先用连续位图做原型。在 Intel i5-14600KF / WSL2 上，固定 4 个工作线程、4,096 批、每批一个零负载任务，测得以下端到端中位耗时。

| 拓扑 | 边数 | 哈希表 + 邻接表 | 位图原型 | 耗时变化 |
| --- | ---: | ---: | ---: | ---: |
| 随机 DAG，平均入度约 4 | 16,374 | 54.53 ms | 19.74 ms | **降低 63.8%** |
| 链式 DAG | 4,095 | 2.45 ms | 3.10 ms | **增加 26.4%** |

[原型结果](data/dag_perf_report.md)说明了为什么要限制位图规模。链上每个批次最多只有一个后继，位图仍要清零和扫描许多空字。随着批次数增加，完整位矩阵的空间按平方增长。[原始数据](data/e2e_results.csv)中，8,192 批的链上位图已耗时 8.22 ms，哈希版为 3.97 ms。

于是把位图限制在 **4,096 个槽位**内，每 64 批按需分配一块。窗口装满后，下次提交将未完成和异常批次迁回哈希表。窗口无错排空后，再从位图开始。这样既能处理未知长度的输入，也保留了小图的低开销路径。

## 3. 四种 DAG 存储方案放在一起比较

原型同时省掉了哈希查找和后继表扩容。**如果只去掉哈希表，还需要位图吗？如果保留位图，超窗后还值得切回哈希表吗？** 为回答这两个问题，在同一个阻塞线程池的四个版本上重放相同的图。

| 方案 | 窗口内如何查批次、存后继 | 规模增大后如何处理 |
| --- | --- | --- |
| **A · 纯哈希** | 哈希查找 + 向量邻接表 | 沿用哈希表，成功完成即删除状态 |
| **B · 纯向量** | ID 直接索引 + 向量邻接表 | 向量持续增长，显式释放历史槽位 |
| **C · 位图 → 哈希表** | ID 直接索引 + 分块位图 | 仅迁移未完成或出错的批次，恢复哈希查找 |
| **D · 位图 → 向量**（当前） | ID 直接索引 + 分块位图 | 复制整个窗口的状态，为未完成批次重建邻接表，保留直接索引 |

以下为 AMD Ryzen AI 9 H 365 上的[四版本对照实验](lab/README.md)。4 个工作线程，每批一个空任务，无容量提示。**自然提交**允许工作线程边提交边执行，**受控提交**让根任务等到整张图提交完才运行，确保大图触发迁移。

| 提交方式 | 批数 | A 纯哈希 | B 纯向量 | C 位图 → 哈希表 | D 位图 → 向量 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 自然 | 1,024 | 1.918 | 1.266 | 1.046 | 1.062 |
| 自然 | 4,096 | 6.435 | 4.838 | 4.003 | 4.066 |
| 自然 | 8,192 | 10.316 | 7.191 | 7.069 | 6.968 |
| 受控 | 1,024 | 1.847 | 1.051 | 0.803 | 0.794 |
| 受控 | 4,096 | 6.483 | 4.439 | 4.013 | 4.324 |
| 受控 | 8,192 | 8.584 | 5.341 | 8.803 | 5.406 |

单位为 ms，越小越好。每个配置预热 3 轮，测量 20 轮取中位数，再对同规模的图和种子取中位数。加速比先在同一配置内计算，再跨配置取中位数。[自然提交数据](lab/results/exp3/natural.csv) · [受控提交数据](lab/results/exp3/controlled.csv)

- **A 与 B，去掉哈希查找。** 两者都存邻接表。B 在表中六组场景都更快，但也保留了更多历史状态。进一步用[单线程内核](lab/results/exp2/summary.csv)固定传播顺序，125 组图中单独改为直接索引的中位加速比为 **2.435×**，再换位图为 **1.064×**。
- **B 与 D，判断位图何时值得用。** 受控提交下，1,024 批时 B/D 为 **1.322×**，8,192 批时降到 **0.933×**。小窗口内 D 占优，大窗口里 B 省去了一次整窗迁移。
- **C 与 D，选择超窗后的存储。** 两者在窗口内使用相同的位图。受控提交 8,192 批时，C 回到哈希表，D 继续直接索引，C/D 为 **1.472×**。自然提交时，前驱可能提前完成，部分窗口甚至不触发迁移，C/D 缩小到 **1.015×**。

## 4. 为什么当前实现选 D

D 在小窗口内保留位图，超窗后仍能按 ID 直接访问状态，无错排空后自动复用窗口。相比之下，B 需要调用方决定何时释放历史。对于规模未知且严格限制单次提交延迟的场景，B 仍值得考虑，因为 D 的迁移集中发生在一次 `submit()` 中。

### 第 4,097 次提交的代价

[当前实现](include/task_scheduler/thread_pools.hpp)按 `TaskId - batch_base_task_id` 定位状态，每 64 批分配一块，每行用 4,096 位表示后继。一个窗口从上次无错排空后开始，已完成的槽位也计入窗口大小。

- **流式提交**时，同一窗口的第 4,097 批触发锁内迁移。迁移期间其他线程要等待这把锁。
- **已知规模**时，在空窗口调用 `reserveBatches(n)`。当 `n > 2560` 时直接预留向量，否则按需预分配位图块。窗口已在使用位图时，按剩余的 4,096 槽容量判断。
- **无错排空**后，窗口起点前移，下一波重新使用位图。之前成功的批次 ID 仍可引用，显式调用 `releaseHistory()` 才会使旧 ID 失效。

在 4 线程、8,192 批、每批一个空任务的受控随机图（`k=4`）上，先挡住根任务，等提交完再放行，保证窗口无法提前排空。

| 当前实现 | 单次提交 p99 | 单次提交最大值 | 整图耗时 |
| --- | ---: | ---: | ---: |
| 无提示 | 0.402 µs | **724.531 µs** | 4.996 ms |
| 提前调用 `reserveBatches(8192)` | 1.172 µs | **7.154 µs** | 4.554 ms |

一次迁移只占 8,192 次提交中的一次，p99 看不到这个尖峰。容量提示降低了最大延迟，p99 反而升高。各列为 5 个种子的中位数，[逐次延迟](lab/results/exp4/latency.csv)与[含提示成本的整图耗时](lab/results/exp4/hints.csv)分开测量。更多拓扑、任务粒度和内存复用结果见[实验报告](lab/results/report.md)。

## 阻塞线程池如何推进 DAG

1. **提交**。调用方按拓扑顺序提交。调度器把新批次登记到尚未完成的前驱上，用 `unresolved_dependencies` 记录还需等待的依赖数。
2. **执行**。就绪批次的子任务进入共享队列。工作线程在锁内取任务，在锁外运行回调，返回后递减该批次的 `remaining`。
3. **传播**。最后一个子任务完成时，遍历后继并递减依赖计数。计数归零且没有错误的非空批次入队。空批次和继承了错误的批次跳过回调，沿批次状态中的链表迭代传播，长链无需递归。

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
