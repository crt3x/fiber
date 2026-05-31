#include "fiber.hpp"
#include <print>

/*
Fiber *main_fiber = nullptr;

void fiber_func() {
  std::println("{}, {}: {}", __FILE__, __FUNCTION__, __LINE__);
  switch_to_fiber(main_fiber);
  std::println("{}, {}: {}", __FILE__, __FUNCTION__, __LINE__);
  switch_to_fiber(main_fiber);
}

int main() {
  std::println("Starting");
  main_fiber = convert_thread_to_fiber();
  Fiber *f = create_fiber(fiber_func, 8192);
  std::println("Switching to fiber");
  std::println("{}, {}: {}", __FILE__, __FUNCTION__, __LINE__);
  switch_to_fiber(f);
  std::println("Back from fiber");
  std::println("{}, {}: {}", __FILE__, __FUNCTION__, __LINE__);
  switch_to_fiber(f);
  std::println("Back from fiber once more");
  std::println("{}, {}: {}", __FILE__, __FUNCTION__, __LINE__);
  convert_fiber_to_thread();

  return 0;
}
*/

void job1() {
  std::println("This is job 1");
  job_yield();
  std::println("This is job 1 again");
  job_yield();
  std::println("This is the end of job 1");
}

void job2() {
  std::println("This is job 2");
  job_yield();
  std::println("This is job 2 again");
  job_yield();
  std::println("This is the end of job 2");
}

int main() {
  for (size_t i = 0; i < 10; i++) {
    auto j = [var = i]() {
      std::println("This is job {}", var);
      job_yield();
      std::println("This is job {} again", var);
      job_yield();
      std::println("This is the end of job {}", var);
    };
    schedule_job(j);
  }

  run_job_scheduler();
  return 0;
}