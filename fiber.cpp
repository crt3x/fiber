#include "fiber.hpp"
#include "threaded_mem_pool.hpp"
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <queue>
#include <thread>

#ifdef __SANITIZE_THREAD__
#include <sanitizer/tsan_interface.h>
#endif

#if defined(__x86_64__) || defined(_M_X64)
struct Context {
  uint64_t rbx = 0;
  uint64_t rbp = 0;
  uint64_t r12 = 0;
  uint64_t r13 = 0;
  uint64_t r14 = 0;
  uint64_t r15 = 0;
  uint64_t rip = 0;
  uint64_t rsp = 0;
};
#else
#error "Unsupported architecture"
#endif

struct Fiber {
  char *stack = nullptr;
#ifdef __SANITIZE_THREAD__
  void *tsan_fiber = nullptr;
#endif
  Context context;
};

struct Job {
  Fiber fiber;
  void (*func)(void *) = nullptr;
  alignas(std::max_align_t) std::byte arg[32];
  bool completed = false;
  size_t stack_size = 0;
  JobCounter *notify_counter = nullptr;
};

struct {
  std::vector<std::thread> worker_threads;
  std::atomic<bool> stop;
  ThreadedObjectPool<Job> job_pool;
  std::mutex ready_queue_mutex;
  std::queue<ThreadedObjectPool<Job>::Object> ready_queue;
  std::atomic<size_t> job_count = 0;
} static g_sched;

struct {
  size_t thread_index = 0;
  ThreadedObjectPool<Job>::Object job;
  JobCounter *wait_counter = nullptr;
  Fiber scheduler_fiber;
} static thread_local g_worker_thread_state;

// Platform-specific implementation of context switching
extern "C" void switch_context(Context *from, const Context *to);

static void switch_fiber(Fiber *from, const Fiber *to) {
#ifdef __SANITIZE_THREAD__
  __tsan_switch_to_fiber(to->tsan_fiber, 0);
#endif
  switch_context(&from->context, &to->context);
}

JobCounter::JobCounter() : m_counter(1), m_continuation(nullptr) {}

void JobCounter::increment() {
  // Use relaxed ordering, since we only require the increment to be atomic and
  // we don't care if the job starts running before it happens
  m_counter.fetch_add(1, std::memory_order::relaxed);
}

void JobCounter::decrement() {
  // Use acquire-relese ordering so that all writes from this job are visible
  // to the dependent job
  if (m_counter.fetch_sub(1, std::memory_order::acq_rel) == 1) {
    auto lock = std::unique_lock(g_sched.ready_queue_mutex);
    g_sched.ready_queue.push(
        *reinterpret_cast<ThreadedObjectPool<Job>::Object *>(m_continuation));
  }
}

static void job_main() {
  Job &job = g_worker_thread_state.job.get();
  job.func(job.arg);
  job.completed = true;
  if (job.notify_counter)
    job.notify_counter->decrement();
  switch_fiber(&job.fiber, &g_worker_thread_state.scheduler_fiber);
}

bool job_scheduler_init(size_t worker_thread_count) {
  if (!g_sched.job_pool.initialize(1024, 4096))
    return false;

  // Launch worker threads
  for (size_t i = 0; i < worker_thread_count; i++) {
    g_sched.worker_threads.emplace_back([i]() {
      // Start at 1 so that index 0 is left for the main thread
      g_worker_thread_state.thread_index = i + 1;
      run_job_scheduler();
    });
  }
  return true;
}

void job_scheduler_shutdown() {
  // Signal worker threads to finish and wait for them
  g_sched.stop.store(true, std::memory_order::release);
  for (auto &t : g_sched.worker_threads)
    t.join();
  g_sched.job_pool.shutdown();
};

void run_job_scheduler() {
#ifdef __SANITIZE_THREAD__
  g_worker_thread_state.scheduler_fiber.tsan_fiber = __tsan_get_current_fiber();
#endif
  while (!g_sched.stop.load(std::memory_order::relaxed)) {
    // Try to pop a job from the ready queue
    auto lock = std::unique_lock(g_sched.ready_queue_mutex);
    if (g_sched.ready_queue.empty()) {
      // The main thread exits once we run out of jobs
      if (g_worker_thread_state.thread_index == 0 &&
          g_sched.job_count.load(std::memory_order::relaxed) == 0)
        break;
      continue;
    }
    g_worker_thread_state.job = g_sched.ready_queue.front();
    g_sched.ready_queue.pop();
    lock.unlock();

    Job &job = g_worker_thread_state.job.get();
    // If the job's fiber has not been initialized, do it
    if (!job.fiber.stack) {
#ifdef __SANITIZE_THREAD__
      job.fiber.tsan_fiber = __tsan_create_fiber(0);
#endif
      char *stack = new char[job.stack_size];
      if (!stack)
        return;
      job.fiber.stack = stack;
      // Set up the stack according to the ABI
      // - x86_64 SysV ABI:
      //   - The stack grows downwards, so RSP starts at the highest stack
      //     address
      //   - When CALL is executed, the stack must be 16 bytes aligned, then
      //     CALL pushes 8 bytes onto it
      job.fiber.context.rsp =
          reinterpret_cast<uint64_t>(stack + job.stack_size - 1);
      job.fiber.context.rsp = (job.fiber.context.rsp & 0xFFFFFFFFFFFFFFF0) - 8;
      job.fiber.context.rip = reinterpret_cast<uint64_t>(job_main);
    }

    // Run the job's fiber
    switch_fiber(&g_worker_thread_state.scheduler_fiber, &job.fiber);

    // If the job has run to completion, free its fiber
    if (job.completed) {
#ifdef __SANITIZE_THREAD__
      __tsan_destroy_fiber(job.fiber.tsan_fiber);
#endif
      delete[] job.fiber.stack;
      g_sched.job_pool.free(g_worker_thread_state.job);
      g_sched.job_count.fetch_sub(1, std::memory_order::relaxed);
    }
    // If the job yielded and is waiting on a counter, decrement the counter,
    // since it is now safe to enqueue the job again
    else if (g_worker_thread_state.wait_counter) {
      g_worker_thread_state.wait_counter->decrement();
      g_worker_thread_state.wait_counter = nullptr;
    }
    // If the job yielded but is not waiting on a counter, enqueue it again
    else {
      auto lock = std::unique_lock(g_sched.ready_queue_mutex);
      g_sched.ready_queue.push(g_worker_thread_state.job);
    }
  }
}

void schedule_job(void (*func)(void *), void *arg, size_t arg_size,
                  size_t stack_size, JobCounter *notify_counter) {
  auto j = g_sched.job_pool.alloc();
  Job &job = j.get();
  job = {.fiber = {},
         .func = func,
         .arg = {},
         .completed = false,
         .stack_size = stack_size,
         .notify_counter = notify_counter};
  memcpy(job.arg, arg, arg_size);
  if (notify_counter)
    notify_counter->increment();
  g_sched.job_count.fetch_add(1, std::memory_order::relaxed);
  auto lock = std::unique_lock(g_sched.ready_queue_mutex);
  g_sched.ready_queue.push(j);
}

void job_yield() {
  switch_fiber(&g_worker_thread_state.job.get().fiber,
               &g_worker_thread_state.scheduler_fiber);
}

void job_wait_for_counter(JobCounter &counter) {
  // Store the continuation on the current job's stack and
  // point the counter to it, then switch to the scheduler fiber. Pointing the
  // counter directly to thread local storage is incorrect, since the scheduler
  // will overwrite it with whatever job this thread executes next
  auto this_job = g_worker_thread_state.job;
  counter.m_continuation = &this_job;
  g_worker_thread_state.wait_counter = &counter;
  switch_fiber(&g_worker_thread_state.job.get().fiber,
               &g_worker_thread_state.scheduler_fiber);
}
