#pragma once

#include <atomic>
#include <cstddef>

class AtomicMpmcQueue {
  using T = int;

public:
  AtomicMpmcQueue() : m_max_capacity(0), m_head(0), m_tail(0) {}
  ~AtomicMpmcQueue();

  bool initialize(size_t max_capacity) {
    shutdown();
    m_max_capacity = max_capacity;
    m_head = 0;
    m_tail = 0;
    m_elements = new Element[max_capacity];
    for (size_t i = 0; i < max_capacity; i++)
      m_elements[i].order = i;
    return true;
  }

  void shutdown() {
    if (m_elements) {
      delete[] m_elements;
      m_elements = nullptr;
    }
  }

  bool push(const T &obj) {
    while (true) {
      size_t tail = m_tail.load(std::memory_order::relaxed);
      Element &element = m_elements[tail % m_max_capacity];
      size_t order = element.order.load(std::memory_order::acquire);

      // If the tail does not match the order on its corresponding entry, it
      // means the queue is full
      if (tail != order)
        return false;

      // Increment the tail by one to secure the spot on the queue. Relaxed
      // ordering is enough because synchronization is achieved through the
      // element's order
      if (!m_tail.compare_exchange_weak(tail, tail + 1,
                                        std::memory_order::relaxed))
        continue;

      // If we get here, we have secured the spot and we can modify it freely.
      // Write the data, and increment the order by one. Release ordering
      // synchronizes with popping threads, making sure that the written value
      // is fully visible when popped
      element.obj = obj;
      element.order.fetch_add(1, std::memory_order::release);

      return true;
    }
  }

  bool pop(T &out) {
    while (true) {
      size_t head = m_head.load(std::memory_order::relaxed);
      Element &element = m_elements[head % m_max_capacity];
      size_t order = element.order.load(std::memory_order::acquire);

      // If the order is not head + 1, then the queue is empty
      if (head + 1 != order)
        return false;

      // Increment the head to claim this spot from other popping threads
      if (!m_head.compare_exchange_weak(head, head + 1,
                                        std::memory_order::relaxed))
        continue;

      // At this point, we have claimed this spot and we can read from it. We
      // then increment the order by the capacity, marking it as free for when
      // the queue's tail modulo capacity wraps around. Release ordering
      // synchronizes with pushing threads, preventing them from writing until
      // the current thread has finished reading
      out = element.obj;
      element.order.fetch_add(m_max_capacity, std::memory_order::release);

      return true;
    }
  }

private:
  size_t m_max_capacity;
  struct Element {
    T obj;
    std::atomic<size_t> order;
  } *m_elements;

  std::atomic<size_t> m_head;
  std::atomic<size_t> m_tail;
};
