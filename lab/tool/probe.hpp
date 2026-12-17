#pragma once
#include <chrono>
#include <iostream>
inline long long tick() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
struct Probe {
  size_t window = 0, pending = 0, bitmap = 0, fallback = 0, migrations = 0,
         edges = 0, copied = 0, rebuilt = 0, bytes = 0, trigger = 0;
  long long migration_ns = 0, lock_ns = 0;
  void print() {
    for (auto x : {window, pending, bitmap, fallback, migrations, edges, copied,
                   rebuilt, bytes, trigger})
      std::cout << ',' << x;
    std::cout << ',' << migration_ns << ',' << lock_ns;
  }
};
inline Probe probe;
