# TaskScheduler

[DAG 调度性能报告](lab/results/report.md) · [实验概览](lab/README.md) · [复现与校验](lab/reproduce.md)

TaskScheduler 是一个基于 C++11 的批量任务调度库，提供串行执行、按调用创建线程、忙等待线程池和阻塞线程池四种实现，可用于学习任务调度机制、比较不同工作负载下的调度开销，以及执行具有批次依赖（DAG）的并行任务。

项目使用 CMake 构建，核心库仅依赖 C++ 标准库和系统线程库；测试入口使用 Python 标准库，无需安装第三方 Python 包。

## 调度器

所有实现均位于 `task_scheduler` 命名空间，通过 `Scheduler` 接口执行任务。

| 实现 | 测试命令中的名称 | 执行方式 | 同步执行 | 异步 DAG 依赖调度 |
| --- | --- | --- | --- | --- |
| `SequentialScheduler` | `sequential` | 在调用线程逐个执行子任务 | 支持 | 未实现 |
| `SpawnPerCallScheduler` | `spawn` | 每次调用创建线程，批次完成后回收 | 支持 | 未实现 |
| `BusyWaitThreadPoolScheduler` | `busy-wait` | 复用工作线程，通过轮询等待任务 | 支持 | 未实现 |
| `BlockingThreadPoolScheduler` | `blocking` | 复用工作线程，通过条件变量等待任务 | 支持 | 支持 |

构造函数的线程数参数 `num_threads` 可以省略，默认使用 `std::thread::hardware_concurrency()` 返回的硬件线程数减一，最少为 1；无法获取硬件线程数时使用 1。显式传入正整数时直接使用该值，不再减一。

```cpp
task_scheduler::BlockingThreadPoolScheduler automatic;  // 默认：硬件线程数减一
task_scheduler::BlockingThreadPoolScheduler fixed(4);   // 显式：4 个工作线程
```

## 构建

需要支持 C++11 的编译器、CMake 3.16 或更新版本，以及系统线程库。构建测试还需要 Python 3.8 或更新版本。

在项目根目录执行：

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

默认构建核心库 `task_scheduler` 和测试程序 `task_scheduler_tests`，并注册 CTest 测试。

只构建核心库：

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build --parallel
```

## 任务与接口

一个 `Task` 对象描述一批共享回调的子任务。调度器对批次中的每个子任务调用一次：

```cpp
void executeTask(int task_id, int num_total_tasks);
```

`task_id` 是批内索引，范围为 `[0, num_total_tasks)`；`num_total_tasks` 是该批次的子任务总数。它们与用于批次依赖的 `TaskId` 是不同概念。

| 接口 | 所属类 | 含义 |
| --- | --- | --- |
| `execute(work, num_total_tasks)` | `Scheduler` | 执行一批任务并等待完成 |
| `submit(work, num_total_tasks, deps)` | `Scheduler` | 提交一批异步任务，返回该批次的 `TaskId`；仅阻塞线程池实现 |
| `waitForAll()` | `Scheduler` | 在阻塞线程池中等待所有已提交任务完成并重抛首个未报告异常；其余实现为空操作 |
| `name()` | `Scheduler` | 返回调度器名称 |
| `reserveBatches(expected_batches)` | `BlockingThreadPoolScheduler` | 提示即将提交的批次数；`> 2560` 时直切哈希表并预留桶，`<= 2560` 时预分配位掩码分块 |
| `releaseHistory()` | `BlockingThreadPoolScheduler` | 等待全部完成并抛出未报告异常，随后释放保留状态并使所有旧 `TaskId` 失效 |

`deps` 包含当前批次的前驱批次 ID。当前批次必须等所有前驱的全部子任务完成后才能开始执行；没有依赖时传入 `{}`。按拓扑顺序提交批次，依赖 ID 使用同一调度器此前 `submit()` 返回且未被 `releaseHistory()` 释放的值。

### 阻塞线程池的混合 DAG 依赖调度机制

`BlockingThreadPoolScheduler` 结合了 **分块位掩码快路径** 与 **哈希表邻接表回退路径**（选型依据见 [DAG 依赖图性能实测报告](data/dag_perf_report.md)）：

- **中小规模快路径（分块 `bitmask_succ`）**：按 64 批为一块（`BitmaskChunk`）按需惰性分配，零搬迁拷贝、自动去重重复依赖；完成时仅扫描 `[slot >> 6, active_words)` 有效字区间，并通过侵入式链表迭代传播空批次与异常（零递归、零临时堆分配）。
- **容量提示软阈值（`2560`）与流式硬迁移上限（`4096`）**：
  - 调用方已知本次将提交大规模批次时，可先调用 `reserveBatches(n)`：`n > 2560` 时直接切换至 `unordered_map` 并预留桶，避免先建位图再迁移；`n <= 2560` 时预分配位图分块。
  - 未调用提示进行流式 `submit()` 时，在 `4096` 批以内保留在位掩码路径；触及第 `4097` 批时，在 `task_mutex` 保护下将未完成及带异常的批次原子迁移至 `unordered_map` 并释放全部位图块（具备强异常安全保证）。
- **空闲归零 O(1) 自动回切**：当所有已提交批次均无错完成（`pending_batch_count == 0` 且无残留异常记录）时，推进内部位掩码窗口起点并自动回切至位掩码快路径，长期复用调度器且不调用 `releaseHistory()` 也能持续受益，同时保持对旧 `TaskId` 的完整校验语义。

### 使用约定

- 线程数为正整数，子任务数量为非负整数。零任务批次不会调用回调；在阻塞线程池中，它仍会等待自身依赖完成，并可作为其他批次的前驱。
- 调度器通过指针访问任务，不接管 `Task` 对象的所有权。任务对象及其引用的数据必须存活到任务完成。
- 同一批次的多个回调可能并行执行，批内执行顺序不确定。回调应通过独立的数据分区或适当的同步机制避免数据竞争。
- 异步任务提交后，在读取结果、销毁任务对象或销毁调度器之前调用 `waitForAll()`。
- `BlockingThreadPoolScheduler::execute()` 内部调用 `submit()` 和 `waitForAll()`，因此也会等待该调度器此前提交的其他未完成任务。

## 使用示例

下面先同步地将数组元素乘以 2，再提交两个具有依赖关系的异步批次，依次乘以 3 和 5。每个子任务负责一个数组元素，最终所有元素均为 30。

保存为 `main.cpp`：

```cpp
#include <iostream>
#include <vector>

#include "task_scheduler/thread_pools.hpp"

class MultiplyTask : public task_scheduler::Task {
public:
    MultiplyTask(std::vector<int>& values, int factor)
        : values_(values), factor_(factor) {}

    void executeTask(int task_id, int num_total_tasks) override {
        (void)num_total_tasks;
        values_[task_id] *= factor_;
    }

private:
    std::vector<int>& values_;
    int factor_;
};

int main() {
    std::vector<int> values(1000, 1);
    const int count = static_cast<int>(values.size());

    MultiplyTask times_two(values, 2);
    task_scheduler::SpawnPerCallScheduler sync_scheduler(4);
    sync_scheduler.execute(&times_two, count);

    MultiplyTask times_three(values, 3);
    MultiplyTask times_five(values, 5);
    task_scheduler::BlockingThreadPoolScheduler async_scheduler(4);
    async_scheduler.reserveBatches(2);

    const auto first = async_scheduler.submit(&times_three, count, {});
    async_scheduler.submit(&times_five, count, {first});
    async_scheduler.waitForAll();

    for (int value : values) {
        if (value != 30) return 1;
    }
    std::cout << "All values are 30\n";
}
```

### 在 CMake 项目中使用

将本项目放在使用方项目的 `external/TaskScheduler` 目录下，通过 `add_subdirectory()` 引入并链接导出的别名目标：

```cmake
cmake_minimum_required(VERSION 3.16)
project(TaskSchedulerExample LANGUAGES CXX)

add_subdirectory(external/TaskScheduler)
add_executable(example main.cpp)
target_link_libraries(example PRIVATE TaskScheduler::task_scheduler)
```

目标会传递头文件路径、C++11 要求和线程库依赖。可以用以下命令构建并运行示例：

```sh
cmake -S . -B build -DBUILD_TESTING=OFF
cmake --build build --parallel
./build/example
```

## 测试与性能测量

统一测试入口为 `tests/run_tests.py`，负责选择用例、生成工作负载、校验依赖图、重放配置和控制进程超时。任务计算与调度由 C++ 测试程序完成。

```sh
# 查看内置用例。
python3 tests/run_tests.py list

# 用四种调度器运行指定同步用例。
python3 tests/run_tests.py builtin --scheduler all \
    --case simple_test_sync super_light --threads 4 --iterations 3

# 生成可复现的随机 DAG 和子任务工作量。
python3 tests/run_tests.py custom --scheduler all \
    --batches 30 --tasks-per-batch 32 --weight-range 100 50000 \
    --dag random --seed 42 --save-config /tmp/workload.json

# 在阻塞线程池中重放配置。
python3 tests/run_tests.py custom --config /tmp/workload.json \
    --scheduler blocking --threads 8 --iterations 3
```

`--weight` 和 `--weight-range` 表示每个子任务的整数 CPU 循环次数。自定义工作负载支持独立批次、链、扇入、扇出、菱形、树、随机 DAG 和自定义依赖边，也支持零任务批次。

自定义测试默认让 `blocking` 使用异步 DAG 调度，其余实现按拓扑顺序逐批同步执行。可通过 `--mode sync` 统一使用同步模式。输出包含执行模式、最短耗时 `min_ms` 和中位耗时 `median_ms`。测试参数、配置格式、计时范围和校验方式见 [测试说明](tests/README.md)。

## 性能基线与 `perf` + FlameGraph 剖析

以下基线统一在 **Intel Core i5-14600KF**（10 核 20 线程，单核 L1d 48 KiB / L2 2 MiB / 共享 L3 24 MiB）、Ubuntu 24.04 LTS（WSL2）、`g++ 13.3.0` Release 构建下测得，显式传入 **4 个工作线程**，每组顺序运行 **7 次**取中位数（单位：ms）；全部 16 组“场景 × 调度器”组合均通过正确性校验，原始输出见 [data/baseline_results.txt](data/baseline_results.txt)。

火焰图使用 Linux `perf 6.8.12`（`perf record -e cpu-clock:u -F 999 -g --call-graph fp`）与 Brendan Gregg 官方 `FlameGraph`（`stackcollapse-perf.pl` + `flamegraph.pl`）采集生成，全部保存于 `data/` 目录。

执行耗时包含任务提交、调度、回调计算及回调内部校验、等待完成；不包含调度器构造与析构、工作负载准备、串行参考计算和执行后的结果校验。空闲资源指标另行测量。

先在项目根目录构建基线测试程序：

```sh
cmake -S . -B build/baseline -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_TESTING=ON -DCMAKE_CXX_STANDARD=11 -DCMAKE_CXX_EXTENSIONS=OFF
cmake --build build/baseline --parallel 4
```

### 1. 串行：极轻任务，消除调度与唤醒开销

64 批，每批 64 个子任务，`weight=0`，按链式依赖同步执行。

| 指标 | sequential | spawn | busy-wait | blocking |
| --- | ---: | ---: | ---: | ---: |
| 执行耗时 (ms) | **0.045** | 7.258 | 1.411 | 2.950 |

- **`perf` 热点解读**（[flamegraph_baseline_s1_blocking.svg](data/flamegraph_baseline_s1_blocking.svg)）：当单任务几乎无计算量时，`blocking` 用户态采样中 **`pthread_cond_signal` 占 50.0%**，绝大多数墙钟时间耗在条件变量休眠与内核 futex 唤醒切换上；`sequential` 直接循环调用回调，快 **65 倍**。

```sh
python3 tests/run_tests.py custom --binary build/baseline/task_scheduler_tests \
    --scheduler all --threads 4 --iterations 7 --mode sync \
    --batches 64 --tasks-per-batch 64 --weight 0 --dag chain
```

### 2. 按调用创建线程：间歇并行，空闲时释放资源

每次执行一批 8 个子任务，`weight=500000`；批次结束后保持调度器存活，调用线程休眠 250 毫秒，测量空闲资源。

| 调度器 | 批次执行耗时 (ms) | 空闲时保留的工作线程数 | 空闲区间 CPU 时间 (ms) |
| --- | ---: | ---: | ---: |
| sequential | 6.851 | 0 | 0.025 |
| **spawn** | **1.973** | **0** | **0.024** |
| busy-wait | 1.813 | 4 | 1012.073 |
| blocking | 2.028 | 4 | 0.024 |

- **`perf` 热点解读**（[flamegraph_baseline_s2_busywait_idle.svg](data/flamegraph_baseline_s2_busywait_idle.svg)）：`busy-wait` 在 250 ms 空闲窗口内持续消耗 4 个核心，火焰图中 **96.75%** CPU 全部烧在 `BusyWaitThreadPoolScheduler::workerLoop` 反复执行 `pthread_mutex_lock`（52.85%）与 `pthread_mutex_unlock`（42.18%）的空转轮询上，累计吃掉 `1012 ms` 进程 CPU 时间；`spawn` 执行完即回收线程，`blocking` 通过条件变量休眠，两者空闲 CPU 均仅 `0.024 ms`。

```sh
python3 tests/run_tests.py idle --binary build/baseline/task_scheduler_tests \
    --scheduler all --threads 4 --iterations 7 --idle-ms 250
```

### 3. 忙等待线程池：连续短批次，微秒级响应

256 批，每批 4 个子任务，`weight=10000`，按链式依赖同步执行。

| 指标 | sequential | spawn | busy-wait | blocking |
| --- | ---: | ---: | ---: | ---: |
| 执行耗时 (ms) | 17.681 | 27.670 | **5.653** | 15.721 |

- **`perf` 热点解读**：对比 [flamegraph_baseline_s3_busywait.svg](data/flamegraph_baseline_s3_busywait.svg) 与 [flamegraph_baseline_s3_blocking.svg](data/flamegraph_baseline_s3_blocking.svg)，`busy-wait` 工作线程持续热轮询，新批次到达后免去条件变量阻塞与内核调度延迟，总耗时比 `blocking` 快 **2.78 倍**（代价是空闲时持续占核）。

```sh
python3 tests/run_tests.py custom --binary build/baseline/task_scheduler_tests \
    --scheduler all --threads 4 --iterations 7 --mode sync \
    --batches 256 --tasks-per-batch 4 --weight 10000 --dag chain
```

### 4. 阻塞线程池：宽依赖图，跨批次并行

64 批，每批只有 1 个子任务，`weight=1000000`。使用扇出依赖：第 0 批完成后，其余 63 批均可独立执行。

| 指标 | sequential（同步） | spawn（同步） | busy-wait（同步） | blocking（异步） |
| --- | ---: | ---: | ---: | ---: |
| 执行耗时 (ms) | 111.218 | 116.652 | 111.309 | **29.817** |

- **`perf` 热点解读**（[flamegraph_baseline_s4_blocking_async.svg](data/flamegraph_baseline_s4_blocking_async.svg)）：同步接口每批仅 1 个子任务无法利用多核，耗时均在 `111~117 ms`；`blocking` 一次提交整张 DAG，火焰图显示几乎 **100%** CPU 均投入有效计算（调度开销 `< 0.1%`），4 线程加速比达 **3.73x**。

```sh
python3 tests/run_tests.py custom --binary build/baseline/task_scheduler_tests \
    --scheduler all --threads 4 --iterations 7 --mode auto \
    --batches 64 --tasks-per-batch 1 --weight 1000000 --dag fan-out
```

### 5. 异步 DAG 依赖调度专项剖析：哈希表 vs 分块位掩码

针对 `BlockingThreadPoolScheduler` 内部的依赖图维护（`N = 32 ~ 8192`，覆盖 `chain` / `sparse4` / `sparse16` / `dense20`），详细基准数据与 8 份 999 Hz 对比火焰图见 [data/dag_perf_report.md](data/dag_perf_report.md)（原始数据：[kernel_results.csv](data/kernel_results.csv)、[e2e_results.csv](data/e2e_results.csv)）：

| 规模与拓扑 | 纯哈希表 Kahn（原实现） | `bitmask_succ`（快路径） | 加速比 | 关键火焰图 |
| --- | ---: | ---: | ---: | --- |
| 内核 `sparse4, N=1280` | 0.2246 ms | **0.0464 ms** | **4.84x** | [umap](data/flamegraph_kernel_umap_1280_sparse4.svg) vs [bitmask](data/flamegraph_kernel_bitmask_1280_sparse4.svg) |
| 内核 `sparse4, N=2560` | 0.4309 ms | **0.1493 ms** | **2.89x** | [umap](data/flamegraph_kernel_umap_2560_sparse4.svg) vs [bitmask](data/flamegraph_kernel_bitmask_2560_sparse4.svg) |
| 内核 `chain, N=5120`（L2 溢出） | **0.2419 ms** | 0.2994 ms | 0.81x（哈希表反超） | [umap](data/flamegraph_kernel_umap_5120_chain.svg) vs [bitmask](data/flamegraph_kernel_bitmask_5120_chain.svg) |
| 4 线程 E2E `sparse4, N=1280` | 15.29 ms | **0.61 ms**（现分块实现） | **25x** | [current](data/flamegraph_e2e_current_1280_sparse4.svg) vs [bitmask](data/flamegraph_e2e_bitmask_1280_sparse4.svg) |

- **热点与临界点结论**：在 `N <= 2560`（位图 `<= 800 KiB` 稳居 2 MiB L2 Cache）内，原 `unordered_map` 实现约 55%~75% CPU 耗在 `_Hashtable::find` 与零散堆分配上，且在多线程锁内拉长临界区诱发 futex 护航；`bitmask_succ` 锁内仅做位运算，端到端收益显著。超过 `4096`（`2.0 MiB`）进入 `5120`（`3.1 MiB`）后位图溢出 L2，`memset` 占比飙升至 `22.5%` 且稀疏图空扫退化。因此本库采用 **`2560` 容量提示软阈值 + `4096` 流式自动迁移硬上限 + 空闲无错 O(1) 自动回切** 的混合架构。

## 项目结构

```text
TaskScheduler/
├── CMakeLists.txt                         # 库、测试程序及 CTest 配置
├── README.md                              # 项目文档、基线结果与架构说明
├── include/task_scheduler/
│   ├── scheduler.hpp                      # Task、TaskId 与 Scheduler 接口
│   └── thread_pools.hpp                   # 四种调度器的声明
├── src/
│   └── thread_pools.cpp                   # 调度器实现（含 2560/4096 混合 DAG 引擎）
├── data/
│   ├── baseline_results.txt               # README 四大基线场景原始输出
│   ├── dag_perf_report.md                 # DAG 依赖算法 perf + FlameGraph 专项报告
│   ├── kernel_results.csv                 # DAG 内核全规模扫描数据
│   ├── e2e_results.csv                    # 4 线程端到端全规模扫描数据
│   ├── flamegraph_baseline_*.svg          # 基线场景 999 Hz 交互式火焰图（5 份）
│   └── flamegraph_{kernel,e2e}_*.svg      # DAG 现行 vs bitmask 对比火焰图（8 份）
└── tests/
    ├── README.md                          # 测试使用说明
    ├── run_tests.py                       # 统一命令行入口
    ├── test_runner.cpp                    # C++ 执行器与自定义工作负载校验
    ├── builtin_cases.cpp                  # 内置任务与测试用例
    ├── test_cases.hpp                     # 内置用例注册接口
    ├── test_clock.hpp                     # 单调计时工具
    └── test_framework.py                  # Python 测试框架单元测试
```
