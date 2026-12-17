# 复现实验与校验

所有命令从仓库根目录运行。需要本地 Git 历史包含 01b88b7、e7439bd、195d424、8c2608f。各次构建从固定提交导出源码，不切换当前分支。报告和 CSV 是本次机器上的实测快照。

## 只核对已提交数据

要求 Python 3.10 以上和 Bash。保留 Python 断言，避免使用 -O。下面的命令从原始数据重新生成汇总表并校验，正常情况下汇总内容不变。无需 perf 权限。

```bash
bash lab/tool/suite.sh check
git diff --exit-code -- lab/results
```

检查项包括矩阵键及重复次数、计时段之和、内核的累计样本时长和校验和、扫描字数、迁移和回切边界、两种复用场景的序列与状态数、标定误差、折叠栈样本和 SVG 的一致性。原始数据的真实性需靠重新执行基准复核。

## 构建和正确性

Linux、GCC、CMake、pthread、glibc 和 util-linux 的 taskset。生产库仍使用 C++11，实验驱动使用 C++17。内存诊断依赖 glibc 的 malloc_usable_size 和 Linux 的 /proc/self/status。

```bash
bash lab/tool/history.sh
bash lab/tool/suite.sh build
```

- history.sh 针对四个提交分别运行 CTest、驱动的 --verify 和 65 批链式图跨版本重放。使用新生成的 build/lab_revs/提交号/build/driver，避免使用旧的预编译文件。
- suite.sh build 导出正式 A/B/C/D，D 的强制位图和向量构建、C/D 的路径探针，以及四个只开放容器读取的复用构建。输出放在 build/suite。随后运行手算 FIFO（0、1、2、4、3）、跨窗口多前驱、半完成窗口、回调结果和路径检查。
- [build_pool.py](tool/build_pool.py) 只修改导出的副本。Dbits 超窗即失败，Dvector 初始化及每次复位均禁用位图。inspect 版在持锁路径记录事件，memory 版只开放访问权限，正式版不加入这些探针。

## 重新采集

重跑会覆盖对应结果文件。可先在独立工作树中执行，便于保存和比较不同机器的快照。需要可采集用户态调用栈的 perf、Perl、Brendan Gregg 的 FlameGraph 和 Matplotlib。下列环境变量是本次使用的 CPU 列表，按本机允许的物理核调整。KERNEL_CPUS 使用逗号分隔的单核编号。

```bash
mkdir -p build
python3 -m venv build/env
source build/env/bin/activate
python3 -m pip install matplotlib
git clone https://github.com/brendangregg/FlameGraph.git build/FlameGraph
git -C build/FlameGraph checkout 41fee1f
export FG_DIR="$PWD/build/FlameGraph"
export KERNEL_CPUS=0,1,2,3,9 PROFILE_CPU=9 POOL_CPUS=4-8
export CAL_CPU=4 GRAIN_CPUS=0-8
perf stat -e cpu-clock:u true

# Lab 02
bash lab/tool/build_ab.sh
taskset -c "$POOL_CPUS" python3 lab/tool/exp1.py
CPUS="$POOL_CPUS" bash lab/tool/profile_ab.sh

# Lab 00、01 回归和 Lab 03–06 全量重跑，最后检查数据并绘图
bash lab/tool/suite.sh run
```

已有工具目录时可直接设置 FG_DIR。不同处理器的硬件事件支持存在差异。若不能采样，仍可按下表单独进行计时，不能把已有火焰图当作新一轮的数据。重跑后按新结果更新报告中的数字和极值链接。

|阶段|构建后可独立执行的命令|结果|
|---|---|---|
|单线程内核|python3 lab/tool/matrix.py|exp2/kernel.csv|
|固定路径与主矩阵|python3 lab/tool/measure.py full forced|exp2/forced.csv、exp3/rounds.csv|
|提示与尾延迟|python3 lab/tool/measure.py boundary trace|exp4/boundary.csv、trace.csv|
|标定与任务粒度|python3 lab/tool/measure.py grain|exp5/calibration.csv、grain.csv|
|诊断与多波复用|python3 lab/tool/diagnose.py paths memory|exp3/paths.csv、exp4/events.csv、exp5/memory.csv|
|汇总及交叉复验|python3 lab/tool/analyze.py initial refine|exp2、exp3 汇总及新种子数据|
|CPU 调用栈与硬件事件|python3 lab/tool/profiles.py kernels pools|各实验 profiles 目录|
|校验及绘图|bash lab/tool/suite.sh check 和 python3 lab/tool/charts.py|汇总表、曲线与尖峰图|

## 本次环境和统计口径

- AMD Ryzen AI 9 H 365，10 个物理核、20 个逻辑线程，L1d 总计 480 KiB、L1i 320 KiB、L2 10 MiB、L3 24 MiB。Linux 7.0.0-44-generic，GCC 15.2，编译参数为 -O3 -g -DNDEBUG -fno-omit-frame-pointer。perf 7.0.14，用户态 cpu-clock 999 Hz、帧指针展开。LLC 加载未命中事件不受支持，保留 .stat 中的原始标记。
- 内核按图分配 CPU 0、1、2、3、9，同一张图三个内核在同一核顺序执行。多个图可以并行。正式线程池主矩阵在 4–8 上执行，初扫部分与内核并行。路径探针在 0–3、9 上执行。粒度扫描统一允许 0–8，标定固定在 4。亲和性约束整个进程，未独占生产者核、固定频率或隔离系统负载。运行间波动可在各配置 IQR 中检查。
- 图按提交顺序编号。Lab 02 使用 JSON v1。后续驱动使用等价的前驱行文件，首行为 N，每行先给前驱数再列前驱编号。k 图取 min(i,k)，prop 取 max(1,floor(i/8))，保证每个非根节点都依赖根。种子 11、23、37、53、71，确定图 seed=0。受控模式在提交完成后打开根任务门闩。
- 线程池每配置一个独立进程，3 轮预热后 20 轮正式计时。主矩阵对每张图和提交模式打乱版本进程顺序。正式耗时含容量提示、提交和排空，排空段含开门动作。除复用实验外，轮间释放历史。IQR 用包含端点的线性插值法。内核每个样本重复完整生命周期直到累计至少 100 毫秒，按迭代数归一。内核峰值是诊断构建在一个生命周期内跟踪到的动态分配可用字节，排除输入图和参考 FIFO。
- 逐次提交计时、路径计数、迁移诊断与正式计时分场次运行。events.csv 中 k4 的 wave=2 表示紧接前一规模的 128 批无提示复用，n 和 hint 标记首波。half 的 wave 是独立重复编号。迁移峰值为旧位图块与重建期间新增容器堆峰值之和，不含进程其他存储。持锁时间从取得锁后到释放前。诊断计时包含计数和分配跟踪开销。
- 复用实验每配置一个完整序列，读取 RSS 和容器快照的成本在计时外，吞吐分母为各波 wall_ns 加 release_ns 之和。A、C 的 capacity_or_buckets 是哈希桶数，B、D 为向量容量。任务粒度使用串行标定的确定性整数循环，每个子任务写专属槽位，排空后逐项核对。空回调不写槽位。
- 火焰图按整进程的用户态样本计数，包含初始化、计时外工作与清理。各类别按调用栈中是否出现匹配符号计数，同一栈可参与多类。短函数内联、栈展开、调度和采样误差限制了精度。下载或在本地浏览器打开 SVG 可使用搜索和缩放。
