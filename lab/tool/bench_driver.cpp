#include "json.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "task_scheduler/thread_pools.hpp"

using nlohmann::json;
enum class submitMode { controlled, natural };

template <typename T> inline void __no_optimize__(T const &value) {
  asm volatile("" : : "r,m"(value) : "memory");
}

class testTask : public task_scheduler::Task {
public:
  testTask(size_t work_load) : work_load_(work_load) {}

  void executeTask(int task_id, int num_total_tasks) override {
    uint64_t foo = task_id;
    for (size_t i = 0; i < work_load_; i++) {
      foo ^= foo >> 12;
      foo ^= foo << 25;
      foo ^= foo >> 27;
      foo *= UINT64_C(2685821657736338717);
      __no_optimize__(foo);
    }
  }

private:
  size_t work_load_;
};

class startgate : public task_scheduler::Task {
private:
  std::mutex mtx;
  std::size_t work_load_;
  std::condition_variable cv;
  bool unlocked = false;

public:
  startgate(std::size_t work_load) : work_load_(work_load) {}
  void executeTask(int task_id, int num_total_tasks) override {
    {
      std::unique_lock<std::mutex> gateLock(mtx);
      cv.wait(gateLock, [&]() { return unlocked; });
    }
    uint64_t foo = task_id;
    for (size_t i = 0; i < work_load_; i++) {
      foo ^= foo >> 12;
      foo ^= foo << 25;
      foo ^= foo >> 27;
      foo *= UINT64_C(2685821657736338717);
      __no_optimize__(foo);
    }
  }
  void unlock() {
    {
      std::lock_guard<std::mutex> lock(mtx);
      unlocked = true;
    }
    cv.notify_all();
  }
};

struct GateGuard {
  startgate *gate = nullptr;
  task_scheduler::BlockingThreadPoolScheduler *sched = nullptr;

  ~GateGuard() {
    if (gate)
      gate->unlock();
    if (sched) {
      try {
        sched->waitForAll();
      } catch (...) {
      }
    }
  }
};

struct Arg {
  std::string path = ".";
  submitMode mode = submitMode::natural; // onlyfor bitgraph
  int worker_count = 2;
  int tasks_per_batch = 1;
  std::size_t work_load = 0;
  std::size_t warm_up_rounds = 3;
  std::size_t formal_rounds = 20;
  bool hint = false;
  bool is_verify = false; // verify mode
  bool help = false;
};

struct GraphData {
  int num_batches = 0;
  int num_edges = 0;
  std::vector<std::vector<int>> preds;
  std::vector<int> task_per_batch;
};

void print_help() {
  std::cout
      << "Usage: " << "./bench_X" << " [options]\n\n"
      << "Options:\n"
      << "  --path, --p <file>          Path to JSON v1 workload file\n"
      << "  --mode, --m <mode>          Submit mode: natural (1) | "
         "controlled "
         "(0)\n"
      << "  --worker, --w <n>           Number of worker threads [default: "
         "2]\n"
      << "  --hint, --h                 Call reserveBatches before "
         "submitting\n"
      << "  --workload, --wl <n>        Work per subtask [default: 0]\n"
      << "  --tasks, --t <n>            Subtasks per batch [default: 1]\n"
      << "  --warmuprounds, --wr <n>    Warmup rounds [default: 3]\n"
      << "  --rounds, --r <n>           Formal rounds [default: 20]\n"
      << "  --verify, --v               Run verification mode\n"
      << "  --help                      Show this help message and exit\n";
}

Arg parse_argv(const std::vector<std::string> &vargv_) {
  Arg arg;
  auto f = [&](int &i) {
    if (i + 1 >= vargv_.size())
      throw std::invalid_argument("mssing value for" + vargv_[i]);
    i++;
    return vargv_[i];
  };
  for (auto i = 0; i < vargv_.size(); i++) {
    auto k = vargv_[i];
    if (k == "--help") {
      arg.help = true;
      return arg;
    } else if (k == "--graph" || k == "--path" || k == "--p") {
      auto v = f(i);
      arg.path = v;
    } else if (k == "--mode" || k == "--m") {
      auto v = f(i);
      if (v != "natural" && v != "controlled" && v != "1" && v != "0") {
        throw std::invalid_argument("invalid argument");
      }
      if (v == "natural" || v == "1") {
        arg.mode = submitMode::natural;
      } else {
        arg.mode = submitMode::controlled;
      }
    } else if (k == "--workers" || k == "--worker" || k == "--w") {
      auto v = f(i);
      arg.worker_count = std::stoi(v);
    } else if (k == "--hint" || k == "--h") {
      arg.hint = true;
    } else if (k == "--workload" || k == "--wl") {
      auto v = f(i);
      arg.work_load = std::stoi(v);
    } else if (k == "--tasks" || k == "--t") {
      auto v = f(i);
      arg.tasks_per_batch = std::stoi(v);
    } else if (k == "--warmup" || k == "--warmuprounds" || k == "--wr") {
      auto v = f(i);
      arg.warm_up_rounds = std::stoi(v);
    } else if (k == "--rounds" || k == "--r") {
      auto v = f(i);
      arg.formal_rounds = std::stoi(v);
      if (arg.formal_rounds <= 0) {
        throw std::logic_error("Rounds must be more than 0");
      }
    } else if (k == "--verify" || k == "--verified" || k == "--v") {
      arg.is_verify = true;
    } else {
      print_help();
      throw std::invalid_argument("invalid argument");
    }
  }
  return arg;
}

GraphData parse_json_to_graphdata(const json &js, const Arg arg) {
  GraphData graphdata;
  std::vector<std::vector<std::size_t>> weights = js["weights"];
  std::vector<std::array<int, 2>> edges = js["edges"];
  std::vector<int> order = js["order"];

  graphdata.num_batches = order.size();
  graphdata.num_edges = edges.size();
  graphdata.task_per_batch.resize(graphdata.num_batches, arg.tasks_per_batch);
  graphdata.preds.resize(graphdata.num_batches);

  std::unordered_map<int, int> pos;
  for (int i = 0; i < order.size(); i++) {
    pos[order[i]] = i;
  }

  for (auto &g : edges) {
    auto s = pos.at(g[0]), t = pos.at(g[1]);
    if (s >= t) {
      throw std::logic_error("starting point of edge is behind ending point!");
    }
    graphdata.preds[t].push_back(s);
  }
  return graphdata;
}

using Clock = std::chrono::steady_clock;
using Scheduler = task_scheduler::BlockingThreadPoolScheduler;
using TaskId = task_scheduler::TaskId;

struct RoundTiming {
  Clock::time_point t0, t1, t2, t3;
  std::optional<Clock::time_point> tg;
};

// Only the C and D schedulers support capacity hints.
template <typename Pool>
auto reserveIfSupported(Pool &pool, size_t count, int)
    -> decltype(pool.reserveBatches(count), void()) {
  pool.reserveBatches(count);
}

template <typename Pool> void reserveIfSupported(Pool &, size_t, long) {
  throw std::invalid_argument(
      "--hint requires a scheduler with reserveBatches");
}

RoundTiming executeOneRound(testTask &task, startgate *gate,
                            const GraphData &graph, Scheduler &sched, bool hint,
                            TaskId firstId) {
  if (graph.num_batches > std::numeric_limits<TaskId>::max() - firstId)
    throw std::overflow_error("task ID space exhausted");

  auto deps = graph.preds;
  for (auto &batch : deps)
    for (auto &id : batch)
      id += firstId;
  std::vector<TaskId> ids(graph.num_batches);

  RoundTiming time;
  GateGuard guard{gate, &sched};
  time.t0 = Clock::now();
  if (hint)
    reserveIfSupported(sched, graph.num_batches, 0);
  time.t1 = hint ? Clock::now() : time.t0;

  for (int i = 0; i < graph.num_batches; ++i) {
    task_scheduler::Task *work = &task;
    if (gate && i == 0)
      work = gate;
    ids[i] = sched.submit(work, graph.task_per_batch[i], deps[i]);
  }
  time.t2 = Clock::now();
  if (gate) {
    time.tg = Clock::now();
    gate->unlock();
  }
  sched.waitForAll();
  guard.sched = nullptr;
  time.t3 = Clock::now();

  sched.releaseHistory();
  for (int i = 0; i < graph.num_batches; ++i)
    if (ids[i] != firstId + i)
      throw std::logic_error("unexpected batch ID");
  return time;
}

#include "verify.hpp"

void execute(Arg &arg) {
  if (arg.is_verify) {
    verification::run(arg.worker_count);
    std::cout << "Verification passed\n";
    return;
  }
  json js;
  std::ifstream path(arg.path);
  if (!path.is_open())
    throw std::runtime_error("failed to open: " + arg.path);
  js = json::parse(path);
  GraphData graphdata = parse_json_to_graphdata(js, arg);

  if (graphdata.num_batches == 0)
    throw std::invalid_argument("empty workload");

  testTask task(arg.work_load);
  Scheduler sched(arg.worker_count);
  TaskId firstId = 0;
  auto runRound = [&]() {
    std::optional<startgate> gate;
    if (arg.mode == submitMode::controlled)
      gate.emplace(arg.work_load);
    auto time = executeOneRound(task, gate ? &*gate : nullptr, graphdata, sched,
                                arg.hint, firstId);
    firstId += graphdata.num_batches;
    return time;
  };

  for (size_t r = 0; r < arg.warm_up_rounds; ++r)
    runRound();

  auto ns = [](Clock::duration d) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(d).count();
  };
  long long totalTime = 0;
  std::cout << "round,wall_ns,reserve_ns,submit_ns,drain_ns\n";
  for (size_t r = 0; r < arg.formal_rounds; ++r) {
    const auto t = runRound();
    const auto wall = ns(t.t3 - t.t0);
    totalTime += wall;
    std::cout << r + 1 << ',' << wall << ',' << ns(t.t1 - t.t0) << ','
              << ns(t.t2 - t.t1) << ',' << ns(t.t3 - t.tg.value_or(t.t2))
              << '\n';
  }
  std::cout << "Avg Time:" << totalTime / arg.formal_rounds << "ns\n";
}

int main(int argc, char **argv) {
  std::vector<std::string> vargv_(argv + 1, argv + argc);
  Arg arg = parse_argv(vargv_);
  if (arg.help || argc == 1) {
    print_help();
    return 0;
  }

  execute(arg);
}
