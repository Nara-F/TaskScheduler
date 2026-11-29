# TaskScheduler DAG 依赖图性能实测报告：现行实现 vs `bitmask_succ`

## 1. 实验环境与对比对象

- **硬件平台**：Intel Core i5-14600KF（10 核 20 线程，单核 **L1d 48 KiB**，单核 **L2 2 MiB**，共享 **L3 24 MiB**）
- **操作系统与编译**：Ubuntu 24.04.4 LTS on WSL2 (`6.6.114.1-microsoft-standard-WSL2`)，`g++ -O2 -g -fno-omit-frame-pointer -std=c++11 -pthread`
- **性能剖析工具**：Linux `perf 6.8.12`（`perf record -e cpu-clock:u -F 999 -g --call-graph fp`，999 Hz 采样）+ 官方 **FlameGraph**（`stackcollapse-perf.pl` + `flamegraph.pl`）

### 对比实现
1. **现行实现（`kahn_umap` / `BlockingThreadPoolScheduler`）**：对应 [thread_pools.cpp](file:///home/naraf/code/TaskScheduler/src/thread_pools.cpp#L323-L423)，使用 `std::unordered_map<TaskId, BatchState>` + `std::vector<TaskId> successors` + 动态入度计数 `unresolved_dependencies`，批次无错完成后立即 `erase`。
2. **位掩码方案（`bitmask_succ`）**：连续扁平出边位矩阵 `uint64_t[N * ceil(N/64)]` + 整数入度计数，批次完成时通过 `__builtin_ctzll` 扫描出边位图扣减后继入度。

### 工作负载与原始数据
- **规模**：`N ∈ {32, 64, 128, 256, 320, 512, 640, 1024, 1280, 2048, 2560, 4096, 5120, 8192}`
- **拓扑**：`chain`（链式，入度 1）、`sparse4`（随机 DAG，平均入度 4）、`sparse16`（随机 DAG，平均入度 16）、`dense20`（随机 DAG，边概率 `0.2`，与 `tests/run_tests.py` 默认一致）
- **原始数据**：[kernel_results.csv](./kernel_results.csv)（纯依赖调度内核）、[e2e_results.csv](./e2e_results.csv)（4 线程端到端线程池，`weight=0, tasks_per_batch=1`）

---

## 2. 全规模基准测试结果

### 2.1 纯 DAG 依赖调度内核中位耗时（ms，加速比 = 现行 / `bitmask_succ`）

#### A. 极稀疏链式图 `chain` (`E = N - 1`)

| `N` | 出边位图大小 | 现行 `kahn_umap` (ms) | `bitmask_succ` (ms) | 加速比 |
| ---: | ---: | ---: | ---: | ---: |
| 64 | 512 B | 0.00224 | **0.00046** | **4.87x** |
| 256 | 8 KiB | 0.01027 | **0.00150** | **6.85x** |
| 512 | 32 KiB | 0.02278 | **0.00330** | **6.90x** |
| 1024 | 128 KiB | 0.04541 | **0.01337** | **3.40x** |
| **1280** | **200 KiB** | 0.05909 | **0.02106** | **2.81x** |
| **2048** | **512 KiB** | 0.08834 | **0.05146** | **1.72x** |
| **2560** | **800 KiB** | 0.12020 | **0.07160** | **1.68x** |
| **4096** | **2.0 MiB (L2 满)** | 0.18072 | **0.17620** | **1.03x（临界点）** |
| **5120** | **3.1 MiB (出 L2)** | **0.24193** | 0.29942 | **0.81x（反超）** |
| 8192 | 8.0 MiB | **0.36342** | 0.66622 | **0.55x（退化）** |

#### B. 常见稀疏图 `sparse4` (平均入度 `4`) 与中等稀疏 `sparse16` (平均入度 `16`)

| `N` | `sparse4` 现行 | `sparse4` `bitmask_succ` | 加速比 | `sparse16` 现行 | `sparse16` `bitmask_succ` | 加速比 |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 64 | 0.00398 | **0.00039** | 10.21x | 0.00816 | **0.00105** | 7.77x |
| 256 | 0.02315 | **0.00225** | 10.29x | 0.05369 | **0.00506** | 10.61x |
| 512 | 0.07314 | **0.00641** | 11.41x | 0.13311 | **0.01409** | 9.45x |
| 1024 | 0.16956 | **0.02666** | 6.36x | 0.28655 | **0.06621** | 4.33x |
| **1280** | 0.22458 | **0.04641** | **4.84x** | 0.36527 | **0.10807** | **3.38x** |
| **2048** | 0.34454 | **0.11220** | **3.07x** | 0.59881 | **0.23677** | **2.53x** |
| **2560** | 0.43087 | **0.14930** | **2.89x** | 0.78156 | **0.31998** | **2.44x** |
| **4096** | 0.82492 | **0.31610** | **2.61x** | 1.29315 | **0.65339** | **1.98x** |
| **5120** | 0.91365 | **0.47333** | **1.93x** | 1.56040 | **0.96021** | **1.63x** |
| 8192 | 1.49381 | **1.23147** | **1.21x** | 2.55102 | **2.26096** | **1.13x** |

#### C. 稠密图 `dense20` (`p = 0.2`)

| `N` | 边数 `E` | 现行 `kahn_umap` (ms) | `bitmask_succ` (ms) | 加速比 |
| ---: | ---: | ---: | ---: | ---: |
| 256 | 6,631 | 0.07445 | **0.00752** | 9.90x |
| 1024 | 105,215 | 0.83449 | **0.17460** | 4.78x |
| **1280** | 164,309 | 1.18333 | **0.24257** | **4.88x** |
| **2560** | 655,394 | 4.33471 | **1.11300** | **3.89x** |
| 4096 | 1,676,950 | 11.25770 | **3.59747** | 3.13x |
| 5120 | 2,620,694 | 17.44144 | **5.72013** | 3.05x |
| 8192 | 6,709,596 | 55.89249 | **33.40744** | 1.67x |

### 2.2 端到端 4 线程线程池对比（`weight=0, tasks_per_batch=1`，中位耗时 ms）

| `N` | `chain` 现行 | `chain` `bitmask_succ` | `sparse4` 现行 | `sparse4` `bitmask_succ` | `sparse16` 现行 | `sparse16` `bitmask_succ` | `dense20` 现行 | `dense20` `bitmask_succ` |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 256 | **0.2520** | 0.2643 | 2.9071 | **0.1287** | 0.5039 | **0.1518** | **2.5439** | 2.9077 |
| 1024 | 0.9610 | **0.6721** | 12.4915 | **0.3946** | 5.5655 | **0.6670** | 10.1432 | **5.8292** |
| **1280** | 0.7769 | **0.7122** | 15.2909 | **4.6595** | 9.6412 | **0.7717** | 15.2584 | **4.7872** |
| **2048** | 1.1799 | **1.1657** | 23.3334 | **0.8512** | 21.7017 | **1.3709** | 26.3089 | **4.5987** |
| **2560** | 1.8433 | **1.6527** | 31.4621 | **1.2075** | 28.5937 | **1.7306** | 33.5794 | **7.8673** |
| **4096** | **2.4502** | 3.0964 *(反超)* | 54.5290 | **19.7438** | 49.6296 | **10.9576** | 55.6374 | **14.8683** |
| **5120** | **3.4977** | 3.9307 | 64.2754 | **60.7376** *(L2 悬崖)* | 57.3894 | **20.2299** | 67.0616 | **19.6997** |
| 8192 | **3.9671** | 8.2210 *(慢 2.07x)* | 105.1814 | **94.5246** | 97.2541 | **85.0971** | 118.9690 | **42.8875** |

---

## 3. Linux `perf`（999 Hz）+ 官方 FlameGraph 热点剖析

### 3.1 `N = 1280, sparse4`（内核，位图 `200 KiB ⊂ 2 MiB L2`）

- 现行实现：[flamegraph_kernel_umap_1280_sparse4.svg](./flamegraph_kernel_umap_1280_sparse4.svg)（1,398 samples）
- `bitmask_succ`：[flamegraph_kernel_bitmask_1280_sparse4.svg](./flamegraph_kernel_bitmask_1280_sparse4.svg)（1,310 samples）
- **热点对比**：
  - 现行 `kahn_umap`（`0.2246 ms`）：`std::_Hashtable::find` **30.19%** + `malloc` **10.80%** + `vector::_M_realloc_insert` **6.87%** + `cfree` **2.43%** + `operator new` **1.00%**；核心函数本体仅 **24.25%**。
  - `bitmask_succ`（`0.0464 ms`，快 **4.84x**）：核心位扫描 **94.81%**，`libc memset` 清零仅 **4.73%**，零堆分配与哈希开销。

### 3.2 `N = 2560, sparse4`（内核，位图 `800 KiB ⊂ 2 MiB L2`）

- 现行实现：[flamegraph_kernel_umap_2560_sparse4.svg](./flamegraph_kernel_umap_2560_sparse4.svg)（1,395 samples）
- `bitmask_succ`：[flamegraph_kernel_bitmask_2560_sparse4.svg](./flamegraph_kernel_bitmask_2560_sparse4.svg)（1,402 samples）
- **热点对比**：
  - 现行 `kahn_umap`（`0.4309 ms`）：随规模翻倍，`std::_Hashtable::find` 升至 **35.70%**，`malloc` **9.03%** + `_M_realloc_insert` **8.17%** + `cfree` **2.58%**，核心本体仅 **22.15%**。
  - `bitmask_succ`（`0.1493 ms`，仍快 **2.89x**）：核心位扫描 **94.01%**，`libc memset` 清零仅 **5.92%**，仍在 2 MiB L2 Cache 内高效运行。

### 3.3 `N = 5120, chain`（内核，位图 `3.125 MiB > 2 MiB L2`，现行实现反超）

- 现行实现：[flamegraph_kernel_umap_5120_chain.svg](./flamegraph_kernel_umap_5120_chain.svg)（1,534 samples）
- `bitmask_succ`：[flamegraph_kernel_bitmask_5120_chain.svg](./flamegraph_kernel_bitmask_5120_chain.svg)（1,475 samples）
- **热点对比**：
  - 现行 `kahn_umap`（`0.2419 ms`，**反超 `bitmask_succ` 1.24x**）：总操作量严格线性 `O(V + E)`，核心本体 **26.14%**、`_Hashtable::find` **20.53%**、`malloc`/`cfree`/`_M_realloc_insert` 共 **10.75%**。
  - `bitmask_succ`（`0.2994 ms`）：位图达到 `3.125 MiB` **溢出单核 2 MiB L2 Cache**，`libc memset` 清零占比从 `4.73%` 飙升至 **22.51%**，其余 **76.81%** 耗在 L3 带宽上空扫 `409,600` 个 `uint64_t`（其中 **98.75%** 为 0）。

### 3.4 `N = 1280, sparse4`（4 线程端到端线程池）

- 现行实现：[flamegraph_e2e_current_1280_sparse4.svg](./flamegraph_e2e_current_1280_sparse4.svg)（258 user samples / ~1.5s）
- `bitmask_succ`：[flamegraph_e2e_bitmask_1280_sparse4.svg](./flamegraph_e2e_bitmask_1280_sparse4.svg)（1,389 user samples / ~1.4s）
- **热点对比**：
  - 现行 `BlockingThreadPoolScheduler`：主线程在持有 `task_mutex` 时做 `unordered_map` 查表与堆分配，临界区过长诱发严重 futex 锁护航（1.5 秒仅采到 258 个用户态样本，绝大部分时间阻塞在内核等待；用户态采样中 `pthread_cond_wait` 及内部等待 >**35%**、`pthread_cond_signal` **9.30%**、`_Hashtable::find` **8.91%**）。
  - `bitmask_succ`：临界区内仅做位运算，1.4 秒采到 1,389 个有效用户态样本，核心逻辑 `completeBatchLocked`（**20.37%**）+ `workerLoop`（**12.38%**）+ `submit`（**3.17%**），`pthread_cond_wait` 降至 **6.12%**。

---

