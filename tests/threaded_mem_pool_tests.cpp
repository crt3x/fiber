/*
Basic single-threaded functionality

Allocate one object, verify the returned pointer is non-null and correctly
aligned - DONE
Allocate and free repeatedly, verify the same slot is reused (LIFO property of
Treiber stack) - DONE
Allocate until a new page is triggered, verify the new page's
objects are also correctly aligned - DONE
Allocate beyond max capacity, verify nullptr is returned - DONE
Allocate all slots, free all slots, allocate all again — verify no slots are
lost - DONE

Multithreaded correctness - DONE
The core invariant to verify is that no two threads ever receive the same slot
simultaneously. The standard way to test this: cpp// N threads each allocate M
objects simultaneously
// Record all returned pointers/indices in a per-thread array
// After all threads finish, collect all pointers into a single set
// Assert that the set size equals N*M (no duplicates)
std::atomic<bool> start_flag = false;
for each thread:
    wait on start_flag
    for M iterations:
        ptr = pool.alloc()
        record ptr
start_flag = true
join all threads
assert all recorded pointers are unique

Multithreaded alloc/free interleaving
N threads continuously allocate and free in a loop for a fixed duration
Verify no pointer is ever returned twice while still allocated
Verify alignment on every returned pointer
Verify pool never leaks slots — after all threads finish, the number of
available slots should equal the initial count

Page growth under contention

Start with a pool sized for exactly one page
Launch more threads than slots on the first page simultaneously
Verify all threads eventually get a valid pointer
Verify the page table grew correctly and all pointers from the new page are
valid and aligned

Slot exhaustion and recovery

Fill the pool to max capacity across multiple threads
Verify subsequent allocs return nullptr
Free all slots from multiple threads simultaneously
Verify the pool is fully usable again afterward
*/
#include <algorithm>
#include <gtest/gtest.h>
#include <threaded_mem_pool.hpp>
#include <unordered_set>
#include <vector>

class PoolTest : public ::testing::Test {
protected:
  static constexpr size_t page_size = 2048;
  static constexpr size_t object_size = 256;
  static constexpr size_t object_align = 32;
  static constexpr size_t max_objects = 100;

  void SetUp() override {
    pool.initialize(page_size, object_size, object_align, max_objects);
  }

  void TearDown() override { pool.shutdown(); }

  ThreadedMemoryPool pool;
};

TEST_F(PoolTest, AllocsAreAligned) {
  for (size_t i = 0; i < max_objects; i++) {
    ThreadedMemoryPool::IndexType index = pool.alloc();
    ASSERT_NE(index, ThreadedMemoryPool::InvalidIndex);
    void *ptr = pool.get(index);
    ASSERT_NE(ptr, nullptr);
    ASSERT_EQ(reinterpret_cast<uintptr_t>(ptr) % object_align, 0);
  }
}

TEST_F(PoolTest, FillAndEmptyPool) {
  std::unordered_set<ThreadedMemoryPool::IndexType> allocated_indices;
  for (size_t i = 0; i < max_objects; i++) {
    ThreadedMemoryPool::IndexType index = pool.alloc();
    ASSERT_NE(index, ThreadedMemoryPool::InvalidIndex);
    void *ptr = pool.get(index);
    ASSERT_NE(ptr, nullptr);
    allocated_indices.insert(index);
  }
  ThreadedMemoryPool::IndexType index = pool.alloc();
  ASSERT_EQ(index, ThreadedMemoryPool::InvalidIndex);
  void *ptr = pool.get(index);
  ASSERT_EQ(ptr, nullptr);
  for (auto &index : allocated_indices) {
    pool.free(index);
  }
  std::unordered_set<ThreadedMemoryPool::IndexType> allocated_indices_2;
  for (size_t i = 0; i < max_objects; i++) {
    ThreadedMemoryPool::IndexType index = pool.alloc();
    ASSERT_NE(index, ThreadedMemoryPool::InvalidIndex);
    void *ptr = pool.get(index);
    ASSERT_NE(ptr, nullptr);
    allocated_indices_2.insert(index);
  }
  EXPECT_EQ(allocated_indices, allocated_indices_2);
}

TEST_F(PoolTest, RepeatedAllocsReuseAddress) {
  std::vector<ThreadedMemoryPool::IndexType> allocated_indices;
  for (size_t i = 0; i < max_objects; i++) {
    ThreadedMemoryPool::IndexType index = pool.alloc();
    ASSERT_NE(index, ThreadedMemoryPool::InvalidIndex);
    allocated_indices.push_back(index);
  }
  for (const auto &index : allocated_indices) {
    pool.free(index);
  }
  std::vector<ThreadedMemoryPool::IndexType> allocated_indices_2;
  for (size_t i = 0; i < max_objects; i++) {
    ThreadedMemoryPool::IndexType index = pool.alloc();
    ASSERT_NE(index, ThreadedMemoryPool::InvalidIndex);
    allocated_indices_2.push_back(index);
  }
  ASSERT_EQ(allocated_indices.size(), allocated_indices_2.size());
  for (size_t i = 0; i < allocated_indices.size(); i++) {
    EXPECT_EQ(allocated_indices[i],
              allocated_indices_2[allocated_indices.size() - 1 - i]);
  }
}

TEST_F(PoolTest, ConcurrentAllocsAreUnique) {
  size_t num_threads =
      std::min<size_t>(std::thread::hardware_concurrency(), max_objects);
  size_t allocs_per_thread = max_objects / num_threads;

  std::vector<std::vector<void *>> results(num_threads);
  std::atomic<bool> start{false};

  auto worker = [&](int tid) {
    while (!start.load(std::memory_order_acquire))
      ;
    for (size_t i = 0; i < allocs_per_thread; i++) {
      auto index = pool.alloc();
      ASSERT_LT(index, max_objects);
      *reinterpret_cast<int *>(pool.get(index)) += 2;
      results[tid].push_back(pool.get(index));
    }
  };

  std::vector<std::thread> threads;
  for (size_t i = 0; i < num_threads; i++)
    threads.emplace_back(worker, i);

  start.store(true, std::memory_order_release);
  for (auto &t : threads)
    t.join();

  std::unordered_set<void *> unique_ptrs;
  for (auto &thread_results : results)
    for (void *ptr : thread_results)
      unique_ptrs.insert(ptr);

  EXPECT_EQ(unique_ptrs.size(), num_threads * allocs_per_thread);
}
