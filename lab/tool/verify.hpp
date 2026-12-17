#pragma once
// Included after GateGuard and Scheduler in bench_driver.cpp.
namespace verification {
inline void require(bool ok) {
  if (!ok)
    throw std::logic_error("scheduler verification failed");
}
struct Checked : task_scheduler::Task {
  std::vector<Checked *> parents;
  std::atomic<unsigned> mask{0};
  bool fail = false;
  void executeTask(int i, int n) override {
    for (auto *p : parents)
      require(p->mask.load() == 7);
    require(n == 3 && i >= 0 && i < n);
    require(!(mask.fetch_or(1u << i) & (1u << i)));
    if (fail)
      throw std::runtime_error("expected callback failure");
  }
};
inline void topology(const std::vector<std::vector<int>> &preds, int workers) {
  std::vector<Checked> jobs(preds.size());
  Scheduler p(workers);
  for (size_t i = 0; i < jobs.size(); ++i) {
    for (int parent : preds[i])
      jobs[i].parents.push_back(&jobs.at(parent));
    require(p.submit(&jobs[i], 3, preds[i]) == static_cast<int>(i));
  }
  p.waitForAll();
  for (auto &job : jobs)
    require(job.mask == 7);
}
inline void run(int workers) {
  topology({{}, {0}, {0}, {1, 2}}, workers);
  std::vector<std::vector<int>> chain(70), fan(70);
  for (int i = 1; i < 70; ++i) {
    chain[i] = {i - 1};
    fan[i] = {0};
  }
  topology(chain, workers);
  topology(fan, workers);
  Checked root, zero, last;
  Scheduler p(workers);
  auto id = p.submit(&root, 3, {});
  last.parents = {&root};
  for (int i = 0; i < 70; ++i)
    id = p.submit(&zero, 0, {id});
  p.submit(&last, 3, {id});
  p.waitForAll();
  require(!zero.mask && last.mask == 7);
  Checked next;
  p.submit(&next, 3, {id});
  p.waitForAll();
  require(next.mask == 7);
  p.releaseHistory();
  bool rejected = false;
  try {
    p.submit(&zero, 0, {id});
  } catch (const std::invalid_argument &) {
    rejected = true;
  }
  require(rejected);
  startgate gate(0);
  rejected = false;
  try {
    GateGuard guard{&gate, &p};
    p.submit(&gate, 1, {});
    p.submit(&zero, 0, {-1});
  } catch (const std::invalid_argument &) {
    rejected = true;
  }
  require(rejected);
  Checked bad, child, other;
  bad.fail = true;
  id = p.submit(&bad, 3, {});
  p.submit(&child, 3, {id});
  p.submit(&other, 3, {});
  bool caught = false;
  try {
    p.waitForAll();
  } catch (const std::runtime_error &e) {
    caught = std::string(e.what()) == "expected callback failure";
  }
  require(caught && !child.mask && other.mask == 7);
}
} // namespace verification
