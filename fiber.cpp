#include "fiber.hpp"
#include <cstdint>
#include <cstring>
#include <limits>
#include <queue>
#include <vector>

struct Fiber {
  uint64_t rbx = 0;
  uint64_t rbp = 0;
  uint64_t r12 = 0;
  uint64_t r13 = 0;
  uint64_t r14 = 0;
  uint64_t r15 = 0;
  uint64_t rip = 0;
  uint64_t rsp = 0;
  char *stack = nullptr;
};

struct Job {
  Fiber fiber;
  void (*func)(void *) = nullptr;
  alignas(std::max_align_t) std::byte arg[32];
  size_t next_free_index = 0;
  bool completed = false;
  size_t stack_size = 0;
  JobCounter *notify_counter = nullptr;
};

struct JobScheduler {
  std::vector<Job> jobs;
  size_t first_free_job_index = 0;
  std::queue<size_t> ready_queue;
  size_t job_count = 0;
} static g_sched;

// The fiber being run by the current thread
static thread_local Fiber *g_fiber = nullptr;
static thread_local size_t g_job_index = std::numeric_limits<size_t>::max();
static thread_local JobCounter *g_wait_counter = nullptr;
static thread_local Fiber g_scheduler_fiber;

// Platform-specific implementation of context switching
extern "C" void switch_fiber_impl(Fiber *from, const Fiber *to);

JobCounter::JobCounter() : m_counter(1), m_job_index(g_job_index) {}

void JobCounter::increment() {
  // Use relaxed ordering, since we only require the increment to be atomic and
  // we don't care if the job starts running before it happens
  m_counter.fetch_add(1, std::memory_order::relaxed);
}

void JobCounter::decrement() {
  // Use acquire-relese ordering so that all writes from this job are visible
  // to the dependent job
  if (m_counter.fetch_sub(1, std::memory_order::acq_rel) == 1) {
    g_sched.ready_queue.push(m_job_index);
  }
}

Fiber *convert_thread_to_fiber() {
  if (!g_fiber)
    g_fiber = new Fiber;
  return g_fiber;
}

void convert_fiber_to_thread() {
  if (g_fiber) {
    delete g_fiber;
    g_fiber = nullptr;
  }
}

Fiber *create_fiber(void (*func)(), size_t stack_size) {
  if (!func)
    return nullptr;
  char *stack = new char[stack_size];
  if (!stack)
    return nullptr;
  Fiber *fiber = new Fiber;
  fiber->stack = stack;
  fiber->rsp = reinterpret_cast<uint64_t>(stack + stack_size - 1);
  // Make sure the stack is aligned according to the ABI: when CALL is executed,
  // it must be 16 bytes aligned, then CALL pushes 8 bytes onto it
  fiber->rsp = (fiber->rsp & 0xFFFFFFFFFFFFFF00) - 8;
  fiber->rip = reinterpret_cast<uint64_t>(func);
  return fiber;
}

void destroy_fiber(Fiber *fiber) {
  if (fiber) {
    if (fiber->stack)
      delete[] fiber->stack;
    delete fiber;
  }
}

void switch_to_fiber(Fiber *fiber) {
  if (!g_fiber || !fiber)
    return;
  Fiber *old_fiber = g_fiber;
  g_fiber = fiber;
  switch_fiber_impl(old_fiber, fiber);
}

static void job_main() {
  Job *job = &g_sched.jobs[g_job_index];
  job->func(job->arg);
  // Refresh the pointer, since it may have gone stale
  job = &g_sched.jobs[g_job_index];
  job->completed = true;
  if (job->notify_counter)
    job->notify_counter->decrement();
  switch_fiber_impl(&job->fiber, &g_scheduler_fiber);
}

void run_job_scheduler() {
  while (g_sched.job_count > 0) {
    while (g_sched.ready_queue.empty()) {
    }
    // Get the first task in the ready queue
    g_job_index = g_sched.ready_queue.front();
    g_sched.ready_queue.pop();
    Job *job = &g_sched.jobs[g_job_index];

    // If the job's fiber has not been initialized, do it
    if (!job->fiber.stack) {
      char *stack = new char[job->stack_size];
      if (!stack)
        return;
      job->fiber.stack = stack;
      job->fiber.rsp = reinterpret_cast<uint64_t>(stack + job->stack_size - 1);
      // Make sure the stack is aligned according to the ABI: when CALL is
      // executed, it must be 16 bytes aligned, then CALL pushes 8 bytes onto it
      job->fiber.rsp = (job->fiber.rsp & 0xFFFFFFFFFFFFFF00) - 8;
      job->fiber.rip = reinterpret_cast<uint64_t>(job_main);
    }

    // Run the job's fiber
    switch_fiber_impl(&g_scheduler_fiber, &job->fiber);

    // Refresh the job pointer, since it may have gone stale
    job = &g_sched.jobs[g_job_index];

    // If the job has run to completion, free its fiber
    if (job->completed) {
      delete[] job->fiber.stack;
      job->next_free_index = g_sched.first_free_job_index;
      g_sched.first_free_job_index = g_job_index;
      g_sched.job_count--;
    }
    // If the job yielded and is waiting on a counter, decrement the counter,
    // since it is now safe to enqueue the job again
    else if (g_wait_counter) {
      g_wait_counter->decrement();
      g_wait_counter = nullptr;
    }
    // If the job yielded but is not waiting on a counter, enqueue it again
    else
      g_sched.ready_queue.push(g_job_index);
  }
}

void schedule_job(void (*func)(void *), void *arg, size_t arg_size,
                  size_t stack_size, JobCounter *notify_counter) {
  Job j = {.fiber = {},
           .func = func,
           .arg = {},
           .completed = false,
           .stack_size = stack_size,
           .notify_counter = notify_counter};
  memcpy(j.arg, arg, arg_size);
  if (notify_counter)
    notify_counter->increment();
  g_sched.job_count++;
  g_sched.jobs.push_back(j);
  g_sched.ready_queue.push(g_sched.jobs.size() - 1);
}

void job_yield() {
  switch_fiber_impl(&g_sched.jobs[g_job_index].fiber, &g_scheduler_fiber);
}

void job_wait_for_counter(JobCounter &counter) {
  g_wait_counter = &counter;
  switch_fiber_impl(&g_sched.jobs[g_job_index].fiber, &g_scheduler_fiber);
}
