#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <condition_variable>
#include <deque>
#include <exception>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "task_scheduler/scheduler.hpp"

namespace task_scheduler {

class SequentialScheduler final : public Scheduler {
   public:
    explicit SequentialScheduler(int num_threads = defaultThreadCount());
    ~SequentialScheduler() override = default;
    const char* name() const noexcept override;
    void execute(Task* work, int num_total_tasks) override;
    TaskId submit(Task* work, int num_total_tasks,
                  const std::vector<TaskId>& deps) override;
    void waitForAll() override;
};

class SpawnPerCallScheduler final : public Scheduler {
   public:
    explicit SpawnPerCallScheduler(int num_threads = defaultThreadCount());
    ~SpawnPerCallScheduler() override = default;
    const char* name() const noexcept override;
    void execute(Task* work, int num_total_tasks) override;
    TaskId submit(Task* work, int num_total_tasks,
                  const std::vector<TaskId>& deps) override;
    void waitForAll() override;

   private:
    void workerLoop(Task* work, int num_total_tasks);

    const int num_threads;
    std::mutex task_id_mutex;
    TaskId curTask = 0;
    std::exception_ptr task_exception;
};

class BusyWaitThreadPoolScheduler final : public Scheduler {
   public:
    explicit BusyWaitThreadPoolScheduler(int num_threads = defaultThreadCount());
    ~BusyWaitThreadPoolScheduler() override;
    const char* name() const noexcept override;
    void execute(Task* work, int num_total_tasks) override;
    TaskId submit(Task* work, int num_total_tasks,
                  const std::vector<TaskId>& deps) override;
    void waitForAll() override;

   private:
    void workerLoop(int worker_index);
    void stopWorkers();

    std::vector<std::mutex> work_queues_mutexs;
    std::mutex task_id_mutex;
    std::mutex finish_mutex;
    int finish_count = 0;
    std::exception_ptr task_exception;
    TaskId curTask = 0;
    struct WorkItem {
        Task* work;
        int num_total_tasks;
    };
    const int num_threads;
    std::vector<std::thread> threads_;
    std::vector<WorkItem> work_queues;

   public:
    // Read-only compatibility view for worker inspection.
    const std::vector<std::thread>& threads = threads_;
};

class BlockingThreadPoolScheduler final : public Scheduler {
   public:
    explicit BlockingThreadPoolScheduler(int num_threads = defaultThreadCount());
    ~BlockingThreadPoolScheduler() override;
    const char* name() const noexcept override;
    void execute(Task* work, int num_total_tasks) override;
    TaskId submit(Task* work, int num_total_tasks,
                  const std::vector<TaskId>& deps) override;
    void waitForAll() override;

    // Hint the expected batch count for the upcoming wave.
    // When no bitmask batches are active and expected_batches exceeds the
    // bitmask hint threshold (2560), switches directly to vector tracking.
    void reserveBatches(std::size_t expected_batches);

    // Wait for completion, then release retained state and invalidate all old IDs.
    // Unreported task errors are thrown before any history is released.
    void releaseHistory();

   private:
    static constexpr std::size_t kBitmaskHintThreshold = 2560;
    static constexpr std::size_t kBitmaskBatchLimit = 4096;
    static constexpr std::size_t kBitmaskChunkSize = 64;
    static constexpr std::size_t kBitmaskWords = kBitmaskBatchLimit / kBitmaskChunkSize;

    struct WorkItem {
        Task* work;
        int task_idx;
        int num_total_tasks;
        TaskId task_id;
    };
    struct BitmaskBatchState {
        Task* work = nullptr;
        int num_total_tasks = 0;
        int remaining = 0;
        int unresolved_dependencies = 0;
        bool complete = false;
        int next_completed = -1;
        std::exception_ptr error;
    };
    struct BitmaskChunk {
        BitmaskBatchState states[kBitmaskChunkSize];
        std::uint64_t succ[kBitmaskChunkSize * kBitmaskWords] = {};
    };
    struct BatchState {
        Task* work;
        int num_total_tasks;
        int remaining;
        std::size_t unresolved_dependencies = 0;
        bool complete = false;
        TaskId next_completed = -1;
        std::vector<TaskId> successors;
        std::exception_ptr error;

        BatchState(Task* task, int count)
            : work(task), num_total_tasks(count), remaining(count) {}
    };

    // Dependency and queue updates require task_mutex to be held.
    BitmaskBatchState& bitmaskState(std::size_t slot) noexcept {
        return bitmask_chunks[slot >> 6]->states[slot & 63];
    }
    std::uint64_t* bitmaskSuccRow(std::size_t slot) noexcept {
        return &bitmask_chunks[slot >> 6]->succ[(slot & 63) * kBitmaskWords];
    }
    BatchState& batchState(TaskId task_id) noexcept {
        return task_states[task_id - batch_base_task_id];
    }
    void enqueueBatch(Task* work, int num_total_tasks, TaskId task_id);
    void completeBatchBitmask(std::size_t slot);
    void completeBatchVector(TaskId task_id);
    void migrateBitmaskToVector(std::size_t expected_batches);
    void notifyWorkers(std::size_t count);
    void workerLoop();
    void stopWorkers();
    void waitUntilIdle();

    const int num_threads;
    TaskId curTask = 0;
    TaskId first_valid_task_id = 0;
    // Valid IDs below the current window belong to successful batches.
    TaskId batch_base_task_id = 0;
    std::mutex task_mutex;
    // Use chunked bitmask successor tracking up to kBitmaskBatchLimit batches
    // per active window, then migrate active batches into task_states.
    bool use_bitmask = true;
    bool has_batch_error = false;
    std::size_t bitmask_count = 0;
    std::array<std::unique_ptr<BitmaskChunk>, kBitmaskWords> bitmask_chunks;
    // Contiguous adjacency rows indexed by (TaskId - batch_base_task_id).
    // Empty in bitmask mode. Completed rows keep their slots until the window resets.
    std::vector<BatchState> task_states;
    std::deque<WorkItem> task_queue;
    std::condition_variable work_cv;
    std::size_t idle_workers = 0;
    bool stopping = false;
    std::vector<std::thread> threads_;

    // Every accepted batch remains pending until its dependencies and tasks finish.
    std::size_t pending_batch_count = 0;
    std::exception_ptr task_exception;
    std::condition_variable finished_task_cv;

   public:
    // Read-only compatibility view for worker inspection.
    const std::vector<std::thread>& threads = threads_;
};

}  // namespace task_scheduler
