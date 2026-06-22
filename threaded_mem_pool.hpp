#pragma once

#include <atomic>
#include <cstdlib>
#include <limits>
#include <optional>

class ThreadedMemoryPool {
  using TaggedPtr = uint64_t;

public:
  using IndexType = uint32_t;
  static constexpr IndexType InvalidIndex =
      std::numeric_limits<IndexType>::max();

  ThreadedMemoryPool();

  bool initialize(size_t page_size, size_t object_size, size_t object_alignment,
                  size_t max_objects);
  void shutdown();
  IndexType alloc();
  void *get(IndexType index);
  void free(IndexType index);

private:
  static TaggedPtr make_tagged_ptr(uint32_t tag, uint32_t index);
  static uint32_t get_tagged_ptr_tag(TaggedPtr ptr);
  static uint32_t get_tagged_ptr_index(TaggedPtr ptr);

  void freelist_push(IndexType index);
  std::optional<IndexType> freelist_pop();

  struct Page {
    std::byte *mem;
    std::byte *data;
  };

  std::atomic<TaggedPtr> m_freelist_head;
  IndexType *m_freelist;

  Page *m_pages;
  size_t m_max_pages;
  size_t m_page_count;
  std::atomic<bool> m_grow_lock;
  size_t m_page_size;
  size_t m_objects_per_page;
  size_t m_object_size;
  size_t m_object_alignment;
  size_t m_max_objects;
};

template <typename T> class ThreadedObjectPool {
public:
  class Object {
  public:
    Object() : m_index(ThreadedMemoryPool::InvalidIndex), m_obj(nullptr) {}
    T &get() { return *m_obj; }

    operator bool() { return m_obj != nullptr; }

  private:
    friend class ThreadedObjectPool;

    ThreadedMemoryPool::IndexType m_index;
    T *m_obj;
  };

  bool initialize(size_t page_size, size_t max_objects) {
    return m_pool.initialize(page_size, sizeof(T), alignof(T), max_objects);
  }

  void shutdown() { return m_pool.shutdown(); }

  Object alloc() {
    ThreadedMemoryPool::IndexType index = m_pool.alloc();
    Object obj;
    obj.m_index = index;
    obj.m_obj = reinterpret_cast<T *>(m_pool.get(index));
    return obj;
  }

  void free(Object &obj) {
    if (obj.m_obj) {
      m_pool.free(obj.m_index);
      obj.m_index = ThreadedMemoryPool::InvalidIndex;
      obj.m_obj = nullptr;
    }
  }

private:
  ThreadedMemoryPool m_pool;
};
