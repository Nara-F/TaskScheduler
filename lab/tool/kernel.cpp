#include "heap.hpp"
#include <bits/stdc++.h>
using namespace std;
using Clock = chrono::steady_clock;
using Graph = vector<vector<int>>;
struct Block {
  uint64_t bits[64][64];
};
struct Slot {
  int remaining = 0;
  vector<int> next;
};
struct Stats {
  long long build = 0, propagate = 0, reset = 0, words = 0, empty = 0;
  uint64_t hash = 0;
  long long total() const { return build + propagate + reset; }
};
template <int mode, bool diagnostic = false>
__attribute__((noinline)) void cycle(const Graph &g, Stats &s,
                                     const vector<int> &reference) {
  const int n = g.size(), base = 123;
  int edges = 0, seen = 0;
  uint64_t hash = 0;
  auto start = Clock::now();
  Clock::time_point built, done;
  {
    vector<Slot> slots(n);
    unordered_map<int, int> index;
    vector<int> fifo;
    fifo.reserve(n);
    vector<unique_ptr<Block>> blocks;
    auto lookup = [&](int id) {
      if constexpr (mode == 1)
        return index.at(id);
      else
        return id - base;
    };
    for (int i = 0; i < n; ++i) {
      if constexpr (mode == 1)
        index.emplace(i + base, i);
      if constexpr (mode == 3)
        if (i % 64 == 0)
          blocks.emplace_back(make_unique<Block>());
      slots[i].remaining = g[i].size();
      edges += slots[i].remaining;
      if (!slots[i].remaining)
        fifo.push_back(i + base);
      for (int p : g[i]) {
        int j = lookup(p + base);
        if constexpr (mode == 3)
          blocks[j / 64]->bits[j % 64][i / 64] |= 1ULL << (i % 64);
        else
          slots[j].next.push_back(i + base);
      }
    }
    built = Clock::now();
    auto visit = [&](int id) {
      ++seen;
      if (--slots[lookup(id)].remaining == 0)
        fifo.push_back(id);
    };
    for (size_t k = 0; k < fifo.size(); ++k) {
      int i = lookup(fifo[k]);
      hash = hash * 1000003 + i + 1;
      if constexpr (mode == 3) {
        auto row = blocks[i / 64]->bits[i % 64];
        for (int w = i / 64; w < (n + 63) / 64; ++w) {
          uint64_t bits = row[w];
          if constexpr (diagnostic) {
            s.words++;
            s.empty += !bits;
          }
          if (!bits)
            continue;
          row[w] = 0;
          while (bits) {
            visit(base + w * 64 + __builtin_ctzll(bits));
            bits &= bits - 1;
          }
        }
      } else
        for (int id : slots[i].next)
          visit(id);
    }
    done = Clock::now();
    if (fifo.size() != g.size() || seen != edges)
      throw logic_error("DAG count");
    if constexpr (diagnostic)
      if (fifo != reference)
        throw logic_error("FIFO");
  }
  auto end = Clock::now();
  s.build += (built - start).count();
  s.propagate += (done - built).count();
  s.reset += (end - done).count();
  s.hash += hash;
}
template <int M> void run(const Graph &g, int rounds) {
  vector<vector<int>> succ(g.size());
  vector<int> ref, degree;
  for (int i = 0; i < (int)g.size(); i++) {
    degree.push_back(g[i].size());
    if (!degree.back())
      ref.push_back(i + 123);
    for (int p : g[i])
      succ[p].push_back(i);
  }
  for (size_t i = 0; i < ref.size(); i++)
    for (int v : succ[ref[i] - 123])
      if (!--degree[v])
        ref.push_back(v + 123);
  Stats d;
#ifdef COUNT_HEAP
  tracking = true;
  cycle<M, true>(g, d, ref);
  tracking = false;
  if (allocated)
    throw logic_error("leak");
  cout << peak << ',' << d.words << ',' << d.empty << ',' << d.hash << endl;
#else
  cycle<M, true>(g, d, ref);
  for (int r = -3; r < rounds; r++) {
    Stats s;
    long long count = 0;
    do {
      cycle<M>(g, s, ref);
      ++count;
    } while (s.total() < 100000000);
    if (s.hash != d.hash * count)
      throw logic_error("checksum");
    if (r >= 0)
      cout << count << ',' << s.build << ',' << s.propagate << ',' << s.reset
           << ',' << s.hash << '\n';
  }
#endif
}
int main(int argc, char **argv) {
  if (argc != 4)
    return 1;
  ifstream f(argv[1]);
  int n;
  if (!(f >> n) || n < 1 || n > 4096)
    return 2;
  Graph g(n);
  for (int i = 0; i < n; i++) {
    int k;
    if (!(f >> k) || k < 0 || k > i)
      return 3;
    g[i].resize(k);
    for (int &v : g[i])
      if (!(f >> v) || v < 0 || v >= i)
        return 4;
  }
  int rounds = stoi(argv[3]);
  switch (stoi(argv[2])) {
  case 1:
    run<1>(g, rounds);
    break;
  case 2:
    run<2>(g, rounds);
    break;
  case 3:
    run<3>(g, rounds);
    break;
  default:
    return 5;
  }
}
