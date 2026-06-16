#include "fiber.hpp"
#include <condition_variable>
#include <mutex>
#include <print>
#include <queue>
#include <thread>

#include "threaded_mem_pool.hpp"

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
  std::queue<int> request_queue;
  std::mutex queue_mutex;
  std::condition_variable queue_cv;
  bool quit;

  auto t = std::thread([&]() {
    while (true) {
      auto lock = std::unique_lock(queue_mutex);
      if (request_queue.empty()) {
        queue_cv.wait(lock, [&]() { return !request_queue.empty() || quit; });
      }
      if (quit)
        break;
      auto request = request_queue.front();
      request_queue.pop();
      lock.unlock();

      std::this_thread::sleep_for(std::chrono::seconds(5));
    }
  });

  auto job_that_makes_request_and_waits = []() {};

  auto job_that_waits_for_job = []() {
    std::println("This job waits for another job to do some work");
    JobCounter c;
    auto j = []() { std::println("This job does some work"); };
    for (int i = 0; i < 20; i++) {
      schedule_job(j, &c);
    }
    job_wait_for_counter(c);
    for (int i = 0; i < 20; i++) {
      schedule_job(j);
    }
    std::println("Work is now done, so the job resumes");
  };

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

  schedule_job(job_that_waits_for_job);

  run_job_scheduler();

  auto lock = std::unique_lock(queue_mutex);
  quit = true;
  lock.unlock();
  queue_cv.notify_one();
  t.join();

  ThreadedMemoryPool pool;
  if (!pool.initialize(4096, 256, 32, 8192))
    return -1;
  for (size_t i = 0; i < 8192; i++) {
    auto index = pool.alloc();
    if (index == ThreadedMemoryPool::InvalidIndex)
      throw;
    auto obj = pool.get(index);
  }
  pool.shutdown();

  return 0;
}
