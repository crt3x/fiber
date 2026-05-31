#pragma once

#include <cstddef>

struct Fiber;

Fiber *convert_thread_to_fiber();
void convert_fiber_to_thread();
Fiber *create_fiber(void (*func)(), size_t stack_size);
void destroy_fiber(Fiber *fiber);
void switch_to_fiber(Fiber *fiber);

void run_job_scheduler();
void schedule_job(void (*func)(void *), void *arg, size_t arg_size,
                  size_t stack_size);

template <typename Callable> void schedule_job(Callable &c) {
  schedule_job([](void *arg) { (*reinterpret_cast<Callable *>(arg))(); },
               reinterpret_cast<void *>(&c), sizeof(Callable), 8192);
}

void job_yield();