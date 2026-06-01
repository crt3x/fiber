#pragma once

#include <atomic>
#include <cstddef>

struct Fiber;

class JobCounter {
public:
  JobCounter();

  void increment();
  void decrement();

private:
  std::atomic<int> m_counter;
  size_t m_job_index;
};

Fiber *convert_thread_to_fiber();
void convert_fiber_to_thread();
Fiber *create_fiber(void (*func)(), size_t stack_size);
void destroy_fiber(Fiber *fiber);
void switch_to_fiber(Fiber *fiber);

void run_job_scheduler();
void schedule_job(void (*func)(void *), void *arg, size_t arg_size,
                  size_t stack_size, JobCounter *notify_counter);

template <typename Callable>
void schedule_job(Callable &c, JobCounter *counter = nullptr) {
  schedule_job([](void *arg) { (*reinterpret_cast<Callable *>(arg))(); },
               reinterpret_cast<void *>(&c), sizeof(Callable), 8192, counter);
}

void job_yield();
void job_wait_for_counter(JobCounter &counter);