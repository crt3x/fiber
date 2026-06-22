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
  friend void job_wait_for_counter(JobCounter &counter);
  std::atomic<int> m_counter;
  void *m_continuation;
};

bool job_scheduler_init(size_t worker_thread_count);
void job_scheduler_shutdown();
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
