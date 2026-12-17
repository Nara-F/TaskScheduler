#include "probe.hpp"
#include "task_scheduler/thread_pools.hpp"
#include <bits/stdc++.h>
using namespace std;
using namespace task_scheduler;
using Pool = BlockingThreadPoolScheduler;
using Graph = vector<vector<int>>;
void check(bool good) {
  if (!good)
    throw logic_error("experiment invariant failed");
}
Graph load(const string &path) {
  ifstream file(path);
  int n;
  check(bool(file >> n) && n > 0);
  Graph g(n);
  for (int i = 0; i < n; i++) {
    int k;
    check(bool(file >> k) && k >= 0 && k <= i);
    g[i].resize(k);
    for (int &p : g[i])
      check(bool(file >> p) && p >= 0 && p < i);
  }
  return g;
}
__attribute__((noinline)) uint64_t compute(uint64_t value, int loops) {
  for (int j = 0; j < loops; ++j) {
    value ^= value >> 12;
    value ^= value << 25;
    value ^= value >> 27;
    value *= 2685821657736338717ULL;
  }
  return value;
}
struct Job : Task {
  int loops = 0;
  uint64_t *dst = nullptr;
  void executeTask(int i, int) override {
    if (loops)
      dst[i] = compute(1 + i, loops);
  }
};
struct Gate : Job {
  mutex m;
  condition_variable cv;
  bool open = false;
  void executeTask(int i, int n) override {
    unique_lock<mutex> l(m);
    cv.wait(l, [&] { return open; });
    l.unlock();
    Job::executeTask(i, n);
  }
  void unlock() {
    {
      lock_guard<mutex> l(m);
      open = true;
    }
    cv.notify_all();
  }
};
// Keep callbacks alive and release the root if a submission throws.
struct DrainOnError {
  Pool &pool;
  Gate &gate;
  bool armed = true;
  ~DrainOnError() {
    if (!armed)
      return;
    gate.unlock();
    try {
      pool.waitForAll();
    } catch (...) {
    }
  }
};
struct Verify : Task {
  vector<Verify> *all;
  const vector<int> *deps;
  atomic<int> done{0};
  void executeTask(int, int) override {
    for (int p : *deps)
      check((*all)[p].done == 1);
    check(done.fetch_add(1) == 0);
  }
};
struct Root : Gate {
  Verify *job;
  void executeTask(int i, int n) override {
    Gate::executeTask(i, n);
    job->executeTask(i, n);
  }
};
void verify(Pool &p, const Graph &g, bool half) {
  vector<Verify> jobs(g.size());
  Root gate;
  gate.job = &jobs[0];
  DrainOnError guard{p, gate};
  for (int i = 0; i < (int)g.size(); i++) {
    jobs[i].all = &jobs;
    jobs[i].deps = &g[i];
    bool zero = half && i > 0 && i <= 2048;
    check(
        p.submit(i ? static_cast<Task *>(&jobs[i]) : static_cast<Task *>(&gate),
                 !zero, g[i]) == i);
  }
  gate.unlock();
  p.waitForAll();
  guard.armed = false;
  for (int i = 0; i < (int)g.size(); i++)
    check(jobs[i].done == !(half && i > 0 && i <= 2048));
}
void state(Pool &p) {
#ifdef INSPECT
  lock_guard<mutex> l(p.task_mutex);
  cout << ',' << p.task_states.size();
#ifdef IS_MAP
  cout << ',' << p.task_states.bucket_count();
#else
  cout << ',' << p.task_states.capacity();
#endif
  int chunks = 0;
#ifdef HYBRID
  for (auto &b : p.bitmask_chunks)
    chunks += bool(b);
#endif
  cout << ',' << chunks;
#endif
}
void rss() {
  ifstream file("/proc/self/status");
  string line;
  long h = 0, r = 0;
  while (getline(file, line)) {
    if (line.find("VmHWM:") == 0)
      h = stol(line.substr(6));
    if (line.find("VmRSS:") == 0)
      r = stol(line.substr(6));
  }
  check(h && r);
  cout << ',' << h << ',' << r;
}
int main(int argc, char **argv) {
  if (argc == 2 && string(argv[1]) == "calibrate") {
    for (int target : {1000, 10000, 100000}) {
      int loops = target / 3;
      for (int round = 0; round < 6; round++) {
        int count = 20000000 / target;
        uint64_t sum = 0;
        auto start = tick();
        for (int i = 0; i < count; i++)
          sum += compute(i + 1, loops);
        double measured = double(tick() - start) / count;
        if (round == 5)
          cout << target << ',' << loops << ',' << measured << ',' << sum
               << '\n';
        else
          loops = max(1, int(double(loops) * target / measured + 0.5));
      }
    }
    return 0;
  }
  if (argc < 10)
    return 1;
  string kind = argv[1];
  Graph graph = load(argv[2]);
  bool controlled = string(argv[3]) == "controlled";
  int workers = stoi(argv[4]), rounds = stoi(argv[5]), tasks = stoi(argv[6]),
      loops = stoi(argv[7]);
  bool hint = stoi(argv[8]), release = stoi(argv[9]);
  check(rounds > 0 && workers > 0 && tasks > 0 && loops >= 0);
  check(!controlled || !loops);
  bool memory = kind == "memory", trace = kind == "trace",
       half = kind == "half", diag = kind == "diag";
  Pool p(workers);
  if (kind == "verify" || kind == "checkhalf") {
    verify(p, graph, kind == "checkhalf");
    return 0;
  }
  Graph large;
  if (argc > 10)
    large = load(argv[10]);
  int base = 0;
  vector<uint64_t> expected(tasks);
  for (int i = 0; i < tasks; i++)
    expected[i] = compute(i + 1, loops);
  for (int r = kind == "time" ? -3 : 0; r < rounds; ++r) {
    auto deps = (!large.empty() && r % 3 == 1) ? large : graph;
    if (diag && r > 0)
      hint = false;
    int n = deps.size();
    long edges = 0;
    for (auto &row : deps) {
      edges += row.size();
      for (auto &id : row)
        id += base;
    }
    vector<uint64_t> values(loops ? n * tasks : 0);
    vector<Job> jobs(loops ? n : 0);
    Job empty;
    Gate gate;
    for (int i = 0; loops && i < n; i++) {
      jobs[i].loops = loops;
      jobs[i].dst = &values[i * tasks];
    }
    vector<long long> lat(trace ? n : 0);
    vector<int> ids(n);
    DrainOnError guard{p, gate};
    probe = {};
    auto t0 = tick();
#ifdef HYBRID
    if (hint)
      p.reserveBatches(n);
#else
    check(!hint);
#endif
    auto t1 = hint ? tick() : t0;
    int reserved = 0;
#ifdef INSPECT
#ifdef HYBRID
    if (diag && hint)
      for (auto &b : p.bitmask_chunks)
        reserved += bool(b);
#endif
#endif
    for (int i = 0; i < n; i++) {
      Task *job = controlled && !i ? static_cast<Task *>(&gate)
                  : loops          ? &jobs[i]
                                   : &empty;
      auto start = trace ? tick() : 0;
      ids[i] = p.submit(job, (half && i > 0 && i <= 2048) ? 0 : tasks, deps[i]);
      if (trace)
        lat[i] = tick() - start;
    }
    auto t2 = tick();
    if (controlled)
      gate.unlock();
    p.waitForAll();
    auto t3 = tick();
    guard.armed = false;
    for (int i = 0; i < n; i++)
      check(ids[i] == base + i);
    base += n;
    for (int i = 0; loops && i < n * tasks; i++)
      check(values[i] == expected[i % tasks]);
    if (r >= 0) {
      if (trace) {
        for (int i = 0; i < n; i++)
          cout << i + 1 << ',' << lat[i] << '\n';
      } else if (memory) {
        cout << r + 1 << ',' << n << ',' << t3 - t0;
        state(p);
        rss();
      } else if (diag || half) {
        cout << edges << ',' << reserved << "," << t3 - t0;
        probe.print();
        state(p);
      } else
        cout << r << ',' << t1 - t0 << ',' << t2 - t1 << ',' << t3 - t2 << ','
             << t3 - t0;
    }
    auto before = tick();
    if (release)
      p.releaseHistory();
    auto elapsed = release ? tick() - before : 0;
    if (memory) {
      cout << ',' << elapsed;
      state(p);
      rss();
    }
    if (r >= 0 && !trace)
      cout << '\n';
  }
}
