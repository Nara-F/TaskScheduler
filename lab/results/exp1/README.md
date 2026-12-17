# Lab 02 · A/B 基线

144 组配对中，直接索引版 B 相对哈希表版 A 的端到端加速比中位数为 **1.474×**。两组采样中，B 的哈希表相关栈占比均降到 0.0%，分配与释放占比也下降。两个版本的历史状态回收策略有差异，无法把全部收益单独归因于查表。

[逐轮 wall_ns](rounds.csv) · [各配置中位数、IQR 与加速比](ab_baseline.csv)

每个版本每个配置独立进程，预热 3 轮，正式 20 轮，每批一个零工作量任务，无容量提示。先算每组的中位耗时之比，再对配置取中位数。随机图每个种子独立计权。表内各列分别取中位数。

|模式|线程|A 中位 ms|A 中位 ns/batch|A/B 中位数|
|---|---:|---:|---:|---:|
|natural|1|0.861|845.7|1.459|
|natural|4|1.430|1383.4|1.368|
|controlled|1|0.490|485.8|1.617|
|controlled|4|1.260|1298.0|1.584|
|全部|全部|0.902|917.8|1.474|

|配置|样本数|哈希表|分配与释放|同步|
|---|---:|---:|---:|---:|
|[A_1024_k4_w4](flamegraphs/A_1024_k4_w4.svg)|2227|29.2%|27.9%|40.0%|
|[B_1024_k4_w4](flamegraphs/B_1024_k4_w4.svg)|1247|0.0%|17.2%|50.3%|
|[A_4096_chain_w1](flamegraphs/A_4096_chain_w1.svg)|3320|20.9%|59.9%|17.5%|
|[B_4096_chain_w1](flamegraphs/B_4096_chain_w1.svg)|3155|0.0%|40.9%|32.9%|

火焰图用浏览器打开可搜索、缩放。两组均为 natural，随机图种子 11。按整个进程用户态样本中包含相应符号的调用栈计数，每类每栈只计一次，类别间可重叠。包括计时外的依赖复制和历史清理。同步占比上升不能推断阻塞时间增加，睡眠时间不在样本内。具体匹配规则见 [校验脚本](../../tool/check_exp1.py)。

## 复现

AMD Ryzen AI 9 H 365，10 核 20 线程，L1d/L1i 合计分别为 480/320 KiB，L2 10 MiB，L3 24 MiB。生产者与工作线程共享 CPU 4–8。GCC 15.2.0，使用 -O3 -g -DNDEBUG -fno-omit-frame-pointer。采样使用 perf cpu-clock:u 999 Hz，限制为用户态调用栈。FlameGraph 版本 41fee1f。

从仓库根目录运行，按机器调整 CPU 列表。仅验证已提交数据可直接运行最后一行。

```bash
bash lab/tool/build_ab.sh
taskset -c 4-8 python3 lab/tool/exp1.py
git clone https://github.com/brendangregg/FlameGraph.git build/FlameGraph
git -C build/FlameGraph checkout 41fee1f
CPUS=4-8 bash lab/tool/profile_ab.sh
python3 lab/tool/check_exp1.py
```
