#include "task_scheduler/thread_pools.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>
#ifdef _MSC_VER
#include <intrin.h>
#endif

namespace task_scheduler {

namespace {

inline std::size_t ctz64(std::uint64_t value) {
#if defined(_MSC_VER) && defined(_M_X64)
    unsigned long index = 0;
    _BitScanForward64(&index, value);
    return static_cast<std::size_t>(index);
#elif defined(__GNUC__) || defined(__clang__)
    return static_cast<std::size_t>(__builtin_ctzll(value));
#else
    std::size_t index = 0;
    while ((value & std::uint64_t(1)) == 0) {
        value >>= 1;
        ++index;
    }
    return index;
#endif
}

int checkedThreadCount(int num_threads) {
    if (num_threads < 1) {
        throw std::invalid_argument("worker thread count must be positive");
    }
    return num_threads;
}

void validateTask(Task* work, int num_total_tasks) {
    if (num_total_tasks < 0) {
        throw std::invalid_argument("task count must not be negative");
    }
    if (num_total_tasks > 0 && work == nullptr) {
        throw std::invalid_argument("nonempty batches require a task");
    }
}

void joinThreads(std::vector<std::thread>& threads) {
    for (auto& thread : threads) {
        if (thread.joinable()) thread.join();
    }
}

class ThreadJoiner {
   public:
    explicit ThreadJoiner(std::vector<std::thread>& threads) : threads_(threads) {}
    ~ThreadJoiner() { joinThreads(threads_); }

    ThreadJoiner(const ThreadJoiner&) = delete;
    ThreadJoiner& operator=(const ThreadJoiner&) = delete;

   private:
    std::vector<std::thread>& threads_;
};

}  // namespace

int Scheduler::defaultThreadCount() {
    const unsigned int hardware_threads = std::thread::hardware_concurrency();
    return hardware_threads > 1 ? static_cast<int>(hardware_threads - 1) : 1;
}

const char* SequentialScheduler::name() const noexcept {
    return "SequentialScheduler";
}

SequentialScheduler::SequentialScheduler(int num_threads) {
    checkedThreadCount(num_threads);
}

void SequentialScheduler::execute(Task* work, int num_total_tasks) {
    validateTask(work, num_total_tasks);
    for (int i = 0; i < num_total_tasks; i++) {
        work->executeTask(i, num_total_tasks);
    }
}

TaskId SequentialScheduler::submit(Task*, int, const std::vector<TaskId>&) {
    throw std::logic_error("SequentialScheduler does not support asynchronous submission");
}

void SequentialScheduler::waitForAll() { return; }

const char* SpawnPerCallScheduler::name() const noexcept {
    return "SpawnPerCallScheduler";
}

SpawnPerCallScheduler::SpawnPerCallScheduler(int num_threads)
    : num_threads(checkedThreadCount(num_threads)) {}

void SpawnPerCallScheduler::execute(Task* work, int num_total_tasks) {
    validateTask(work, num_total_tasks);
    const int maxThread = std::min(num_total_tasks, num_threads);
    std::vector<std::thread> threads;
    threads.reserve(maxThread);

    curTask = 0;
    task_exception = nullptr;
    {
        ThreadJoiner joiner(threads);
        for (int i = 0; i < maxThread; i++) {
            threads.emplace_back(&SpawnPerCallScheduler::workerLoop, this,
                                 work, num_total_tasks);
        }
    }
    if (task_exception) std::rethrow_exception(task_exception);
}

void SpawnPerCallScheduler::workerLoop(Task* work, int num_total_tasks) {
    while (true) {
        TaskId task_id;
        {
            std::lock_guard<std::mutex> lock(task_id_mutex);
            if (curTask >= num_total_tasks) return;
            task_id = curTask++;
        }
        try {
            work->executeTask(task_id, num_total_tasks);
        } catch (...) {
            std::lock_guard<std::mutex> lock(task_id_mutex);
            if (!task_exception) task_exception = std::current_exception();
        }
    }
}

TaskId SpawnPerCallScheduler::submit(
    Task*, int, const std::vector<TaskId>&) {
    throw std::logic_error("SpawnPerCallScheduler does not support asynchronous submission");
}

void SpawnPerCallScheduler::waitForAll() { return; }

const char* BusyWaitThreadPoolScheduler::name() const noexcept {
    return "BusyWaitThreadPoolScheduler";
}

BusyWaitThreadPoolScheduler::BusyWaitThreadPoolScheduler(
    int num_threads)
    : work_queues_mutexs(checkedThreadCount(num_threads)),
      num_threads(num_threads),
      threads_(this->num_threads),
      work_queues(this->num_threads) {
    try {
        for (int i = 0; i < this->num_threads; i++) {
            threads_[i] = std::thread(&BusyWaitThreadPoolScheduler::workerLoop,
                                      this, i);
        }
    } catch (...) {
        stopWorkers();
        throw;
    }
}

void BusyWaitThreadPoolScheduler::workerLoop(int idx) {
    WorkItem task;
    while (true) {
        {
            std::lock_guard<std::mutex> lock(work_queues_mutexs[idx]);
            task = work_queues[idx];
        }
        if (task.work == nullptr && task.num_total_tasks == -1) break;
        if (task.work == nullptr && task.num_total_tasks == 0) continue;

        TaskId task_id;
        do {
            {
                std::lock_guard<std::mutex> lock(task_id_mutex);
                if (curTask >= task.num_total_tasks) break;
                task_id = curTask++;
            }
            try {
                task.work->executeTask(task_id, task.num_total_tasks);
            } catch (...) {
                std::lock_guard<std::mutex> lock(finish_mutex);
                if (!task_exception) task_exception = std::current_exception();
            }
        } while (true);

        {
            std::lock_guard<std::mutex> lock(work_queues_mutexs[idx]);
            work_queues[idx].work = nullptr;
            work_queues[idx].num_total_tasks = 0;
        }
        {
            std::lock_guard<std::mutex> lock(finish_mutex);
            finish_count++;
        }
    }
}

BusyWaitThreadPoolScheduler::~BusyWaitThreadPoolScheduler() {
    stopWorkers();
}

void BusyWaitThreadPoolScheduler::stopWorkers() {
    for (int i = 0; i < num_threads; i++) {
        {
            std::lock_guard<std::mutex> lock(work_queues_mutexs[i]);
            work_queues[i] = WorkItem{nullptr, -1};
        }
    }
    joinThreads(threads_);
}

void BusyWaitThreadPoolScheduler::execute(Task* work,
    int num_total_tasks) {
    validateTask(work, num_total_tasks);
    int maxThread = std::min(num_total_tasks, num_threads);
    {
        std::lock_guard<std::mutex> lock(task_id_mutex);
        curTask = 0;
    }
    {
        std::lock_guard<std::mutex> lock(finish_mutex);
        finish_count = 0;
        task_exception = nullptr;
    }
    {
        for (int i = 0; i < maxThread; i++) {
            {
                std::lock_guard<std::mutex> lock(work_queues_mutexs[i]);
                work_queues[i] = WorkItem{work, num_total_tasks};
            }
        }
    }
    std::exception_ptr error;
    while (true) {
        {
            std::lock_guard<std::mutex> lock(finish_mutex);
            if (finish_count >= maxThread) {
                error = task_exception;
                break;
            }
        }
    }
    if (error) std::rethrow_exception(error);
}

void BusyWaitThreadPoolScheduler::waitForAll() { return; }

TaskId BusyWaitThreadPoolScheduler::submit(
    Task*, int, const std::vector<TaskId>&) {
    throw std::logic_error("BusyWaitThreadPoolScheduler does not support asynchronous submission");
}

constexpr std::size_t BlockingThreadPoolScheduler::kBitmaskHintThreshold;
constexpr std::size_t BlockingThreadPoolScheduler::kBitmaskBatchLimit;
constexpr std::size_t BlockingThreadPoolScheduler::kBitmaskChunkSize;
constexpr std::size_t BlockingThreadPoolScheduler::kBitmaskWords;

const char* BlockingThreadPoolScheduler::name() const noexcept {
    return "BlockingThreadPoolScheduler";
}

BlockingThreadPoolScheduler::BlockingThreadPoolScheduler(int num_threads)
    : num_threads(checkedThreadCount(num_threads)),
      threads_(this->num_threads) {
    try {
        for (int i = 0; i < this->num_threads; i++) {
            threads_[i] = std::thread(&BlockingThreadPoolScheduler::workerLoop, this);
        }
    } catch (...) {
        stopWorkers();
        throw;
    }
}

void BlockingThreadPoolScheduler::workerLoop() {
    while (true) {
        WorkItem task;
        {
            std::unique_lock<std::mutex> lock(task_mutex);
            ++idle_workers;
            work_cv.wait(lock, [this] { return stopping || !task_queue.empty(); });
            --idle_workers;
            if (stopping && task_queue.empty()) return;
            task = task_queue.front();
            task_queue.pop_front();
        }

        std::exception_ptr error;
        try {
            task.work->executeTask(task.task_idx, task.num_total_tasks);
        } catch (...) {
            error = std::current_exception();
        }

        std::size_t wake_count;
        bool finished;
        {
            std::lock_guard<std::mutex> lock(task_mutex);
            const auto previous_size = task_queue.size();
            if (use_bitmask) {
                const std::size_t slot =
                    static_cast<std::size_t>(task.task_id - bitmask_base_task_id);
                auto& batch = bitmaskState(slot);
                if (error) {
                    if (!batch.error) batch.error = error;
                    if (!task_exception) task_exception = error;
                    bitmask_has_error = true;
                    error = nullptr;
                }
                if (--batch.remaining == 0) completeBatchBitmask(slot);
            } else {
                auto& batch = task_states.at(task.task_id);
                if (error) {
                    if (!batch.error) batch.error = error;
                    if (!task_exception) task_exception = error;
                    error = nullptr;
                }
                if (--batch.remaining == 0) completeBatchMap(task.task_id);
            }
            wake_count = std::min(idle_workers, task_queue.size() - previous_size);
            finished = pending_batch_count == 0;
        }
        notifyWorkers(wake_count);
        if (finished) finished_task_cv.notify_all();
    }
}

BlockingThreadPoolScheduler::~BlockingThreadPoolScheduler() {
    waitUntilIdle();
    stopWorkers();
}

void BlockingThreadPoolScheduler::stopWorkers() {
    {
        std::lock_guard<std::mutex> lock(task_mutex);
        stopping = true;
    }
    work_cv.notify_all();
    joinThreads(threads_);
}

void BlockingThreadPoolScheduler::notifyWorkers(std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) work_cv.notify_one();
}

void BlockingThreadPoolScheduler::enqueueBatch(
    Task* work, int num_total_tasks, TaskId task_id) {
    const auto previous_size = task_queue.size();
    try {
        for (int i = 0; i < num_total_tasks; ++i) {
            task_queue.push_back(WorkItem{work, i, num_total_tasks, task_id});
        }
    } catch (...) {
        while (task_queue.size() > previous_size) task_queue.pop_back();
        throw;
    }
}

void BlockingThreadPoolScheduler::completeBatchBitmask(std::size_t start_slot) {
    // Link newly completed batches through their own state to avoid recursion
    // and allocations when propagating long chains of empty or failed batches.
    const std::size_t active_words = (bitmask_count + 63) >> 6;
    int current = static_cast<int>(start_slot);
    int tail = current;
    bitmaskState(start_slot).next_completed = -1;
    while (current != -1) {
        const std::size_t cur_slot = static_cast<std::size_t>(current);
        auto& batch = bitmaskState(cur_slot);
        batch.complete = true;
        --pending_batch_count;
        if (batch.error) {
            bitmask_has_error = true;
            if (!task_exception) task_exception = batch.error;
        }

        std::uint64_t* row = bitmaskSuccRow(cur_slot);
        for (std::size_t w = cur_slot >> 6; w < active_words; ++w) {
            std::uint64_t bits = row[w];
            if (bits == 0) continue;
            row[w] = 0;
            const std::size_t base = w << 6;
            while (bits != 0) {
                const std::size_t succ_slot = base + ctz64(bits);
                bits &= (bits - 1);
                auto& successor = bitmaskState(succ_slot);
                if (batch.error && !successor.error) successor.error = batch.error;
                if (--successor.unresolved_dependencies != 0) continue;

                if (successor.num_total_tasks > 0 && !successor.error) {
                    try {
                        enqueueBatch(successor.work, successor.num_total_tasks,
                                     bitmask_base_task_id + static_cast<TaskId>(succ_slot));
                        continue;
                    } catch (...) {
                        successor.error = std::current_exception();
                    }
                }
                successor.remaining = 0;
                successor.next_completed = -1;
                bitmaskState(static_cast<std::size_t>(tail)).next_completed =
                    static_cast<int>(succ_slot);
                tail = static_cast<int>(succ_slot);
            }
        }
        const int next = batch.next_completed;
        batch.next_completed = -1;
        batch.work = nullptr;
        current = next;
    }
    if (pending_batch_count == 0 && !bitmask_has_error) {
        bitmask_base_task_id = curTask;
        bitmask_count = 0;
    }
}

void BlockingThreadPoolScheduler::completeBatchMap(TaskId task_id) {
    // Link newly completed batches through their own state to avoid recursion
    // and allocations when propagating long chains of empty or failed batches.
    TaskId current = task_id;
    TaskId tail = task_id;
    task_states.at(current).next_completed = -1;
    while (current != -1) {
        auto& batch = task_states.at(current);
        batch.complete = true;
        --pending_batch_count;
        if (batch.error && !task_exception) task_exception = batch.error;

        for (TaskId successor_id : batch.successors) {
            auto& successor = task_states.at(successor_id);
            if (batch.error && !successor.error) successor.error = batch.error;
            if (--successor.unresolved_dependencies != 0) continue;

            if (successor.num_total_tasks > 0 && !successor.error) {
                try {
                    enqueueBatch(successor.work, successor.num_total_tasks, successor_id);
                    continue;
                } catch (...) {
                    successor.error = std::current_exception();
                }
            }
            successor.remaining = 0;
            successor.next_completed = -1;
            task_states.at(tail).next_completed = successor_id;
            tail = successor_id;
        }
        const TaskId completed_id = current;
        current = batch.next_completed;
        batch.next_completed = -1;
        batch.work = nullptr;
        std::vector<TaskId>().swap(batch.successors);
        if (!batch.error) task_states.erase(completed_id);
    }
    // Automatically return to bitmask mode once all batches complete without error.
    if (pending_batch_count == 0 && task_states.empty()) {
        bitmask_base_task_id = curTask;
        bitmask_count = 0;
        bitmask_has_error = false;
        use_bitmask = true;
    }
}

void BlockingThreadPoolScheduler::migrateBitmaskToMap() {
    const std::size_t count = bitmask_count;
    const std::size_t active_words = (count + 63) >> 6;
    std::unordered_map<TaskId, BatchState> migrated;
    for (std::size_t slot = 0; slot < count; ++slot) {
        const auto& src = bitmaskState(slot);
        if (src.complete && !src.error) continue;

        const TaskId id = bitmask_base_task_id + static_cast<TaskId>(slot);
        auto inserted = migrated.emplace(id, BatchState(src.work, src.num_total_tasks));
        auto& dst = inserted.first->second;
        dst.remaining = src.remaining;
        dst.unresolved_dependencies =
            static_cast<std::size_t>(src.unresolved_dependencies);
        dst.complete = src.complete;
        dst.error = src.error;

        if (!src.complete) {
            const std::uint64_t* row = bitmaskSuccRow(slot);
            for (std::size_t w = slot >> 6; w < active_words; ++w) {
                std::uint64_t bits = row[w];
                if (bits == 0) continue;
                const std::size_t base = w << 6;
                while (bits != 0) {
                    const std::size_t succ_slot = base + ctz64(bits);
                    bits &= (bits - 1);
                    dst.successors.push_back(
                        bitmask_base_task_id + static_cast<TaskId>(succ_slot));
                }
            }
        }
    }
    task_states.swap(migrated);
    use_bitmask = false;
    bitmask_count = 0;
    bitmask_has_error = false;
    for (auto& chunk : bitmask_chunks) chunk.reset();
}

void BlockingThreadPoolScheduler::reserveBatches(std::size_t expected_batches) {
    if (expected_batches == 0) return;
    std::array<std::unique_ptr<BitmaskChunk>, kBitmaskWords> released_chunks;
    std::lock_guard<std::mutex> lock(task_mutex);
    if (use_bitmask) {
        if (bitmask_count == 0) {
            if (expected_batches > kBitmaskHintThreshold) {
                task_states.reserve(expected_batches);
                released_chunks.swap(bitmask_chunks);
                use_bitmask = false;
                bitmask_has_error = false;
                return;
            }
            const std::size_t needed_chunks =
                (expected_batches + kBitmaskChunkSize - 1) / kBitmaskChunkSize;
            for (std::size_t c = 0; c < needed_chunks; ++c) {
                if (!bitmask_chunks[c]) {
                    bitmask_chunks[c].reset(new BitmaskChunk());
                }
            }
            return;
        }
        if (expected_batches > kBitmaskBatchLimit - bitmask_count) {
            migrateBitmaskToMap();
            task_states.reserve(task_states.size() + expected_batches);
            return;
        }
        const std::size_t needed_chunks =
            (bitmask_count + expected_batches + kBitmaskChunkSize - 1) / kBitmaskChunkSize;
        for (std::size_t c = 0; c < needed_chunks; ++c) {
            if (!bitmask_chunks[c]) {
                bitmask_chunks[c].reset(new BitmaskChunk());
            }
        }
        return;
    }
    task_states.reserve(task_states.size() + expected_batches);
}

void BlockingThreadPoolScheduler::execute(Task* work, int num_total_tasks) {
    submit(work, num_total_tasks, {});
    waitForAll();
}

TaskId BlockingThreadPoolScheduler::submit(
    Task* work, int num_total_tasks, const std::vector<TaskId>& deps) {
    validateTask(work, num_total_tasks);
    std::unique_lock<std::mutex> lock(task_mutex);
    for (TaskId dep : deps) {
        if (dep < first_valid_task_id || dep >= curTask) {
            throw std::invalid_argument("dependencies must name previously submitted, unreleased batches");
        }
    }
    if (curTask == std::numeric_limits<TaskId>::max()) {
        throw std::overflow_error("task ID space exhausted");
    }

    const TaskId task_id = curTask;
    const auto previous_size = task_queue.size();

    if (use_bitmask) {
        const std::size_t slot = static_cast<std::size_t>(task_id - bitmask_base_task_id);
        if (slot < kBitmaskBatchLimit) {
            const std::size_t w_idx = slot >> 6;
            if (!bitmask_chunks[w_idx]) {
                bitmask_chunks[w_idx].reset(new BitmaskChunk());
            }
            auto& batch = bitmaskState(slot);
            batch.work = work;
            batch.num_total_tasks = num_total_tasks;
            batch.remaining = num_total_tasks;
            batch.unresolved_dependencies = 0;
            batch.complete = false;
            batch.next_completed = -1;
            batch.error = nullptr;

            const std::uint64_t bit = std::uint64_t(1) << (slot & 63);
            for (TaskId dep : deps) {
                if (dep < bitmask_base_task_id) continue;
                const std::size_t dep_slot =
                    static_cast<std::size_t>(dep - bitmask_base_task_id);
                const auto& predecessor = bitmaskState(dep_slot);
                if (predecessor.complete) {
                    if (!batch.error) batch.error = predecessor.error;
                } else {
                    std::uint64_t& word = bitmaskSuccRow(dep_slot)[w_idx];
                    if ((word & bit) == 0) {
                        word |= bit;
                        ++batch.unresolved_dependencies;
                    }
                }
            }
            if (batch.unresolved_dependencies == 0 && num_total_tasks > 0 && !batch.error) {
                try {
                    enqueueBatch(work, num_total_tasks, task_id);
                } catch (...) {
                    batch = BitmaskBatchState();
                    throw;
                }
            }
            ++bitmask_count;
            ++curTask;
            ++pending_batch_count;
            if (batch.unresolved_dependencies == 0 && (num_total_tasks == 0 || batch.error)) {
                completeBatchBitmask(slot);
            }
            const auto wake_count = std::min(idle_workers, task_queue.size() - previous_size);
            const bool finished = pending_batch_count == 0;
            lock.unlock();
            notifyWorkers(wake_count);
            if (finished) finished_task_cv.notify_all();
            return task_id;
        }
        migrateBitmaskToMap();
    }

    const auto inserted = task_states.emplace(task_id, BatchState(work, num_total_tasks));
    auto& batch = inserted.first->second;
    std::size_t processed_dependencies = 0;
    try {
        for (TaskId dep : deps) {
            const auto predecessor = task_states.find(dep);
            if (predecessor != task_states.end()) {
                if (predecessor->second.complete) {
                    if (!batch.error) batch.error = predecessor->second.error;
                } else {
                    predecessor->second.successors.push_back(task_id);
                    ++batch.unresolved_dependencies;
                }
            }
            ++processed_dependencies;
        }
        if (batch.unresolved_dependencies == 0 && num_total_tasks > 0 && !batch.error) {
            enqueueBatch(work, num_total_tasks, task_id);
        }
    } catch (...) {
        for (std::size_t i = 0; i < processed_dependencies; ++i) {
            const auto predecessor = task_states.find(deps[i]);
            if (predecessor != task_states.end() && !predecessor->second.complete) {
                predecessor->second.successors.pop_back();
            }
        }
        task_states.erase(task_id);
        throw;
    }

    ++curTask;
    ++pending_batch_count;
    if (batch.unresolved_dependencies == 0 && (num_total_tasks == 0 || batch.error)) {
        completeBatchMap(task_id);
    }
    const auto wake_count = std::min(idle_workers, task_queue.size() - previous_size);
    const bool finished = pending_batch_count == 0;
    lock.unlock();
    notifyWorkers(wake_count);
    if (finished) finished_task_cv.notify_all();
    return task_id;
}

void BlockingThreadPoolScheduler::waitForAll() {
    std::exception_ptr error;
    {
        std::unique_lock<std::mutex> lock(task_mutex);
        finished_task_cv.wait(lock, [this] { return pending_batch_count == 0; });
        error = task_exception;
        task_exception = nullptr;
    }
    if (error) std::rethrow_exception(error);
}

void BlockingThreadPoolScheduler::waitUntilIdle() {
    std::unique_lock<std::mutex> lock(task_mutex);
    finished_task_cv.wait(lock, [this] { return pending_batch_count == 0; });
}

void BlockingThreadPoolScheduler::releaseHistory() {
    waitForAll();
    std::unordered_map<TaskId, BatchState> released_states;
    std::array<std::unique_ptr<BitmaskChunk>, kBitmaskWords> released_chunks;
    {
        std::lock_guard<std::mutex> lock(task_mutex);
        released_states.swap(task_states);
        released_chunks.swap(bitmask_chunks);
        bitmask_count = 0;
        bitmask_has_error = false;
        first_valid_task_id = curTask;
        bitmask_base_task_id = curTask;
        use_bitmask = true;
    }
}

}  // namespace task_scheduler
