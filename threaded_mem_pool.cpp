#include "threaded_mem_pool.hpp"
#include <algorithm>

ThreadedMemoryPool::ThreadedMemoryPool()
    : m_freelist_head(InvalidIndex), m_freelist(nullptr), m_pages(nullptr),
      m_max_pages(0), m_page_count(0), m_grow_lock(false), m_page_size(0),
      m_objects_per_page(0), m_object_size(0), m_object_alignment(0),
      m_max_objects(0) {}

bool ThreadedMemoryPool::initialize(size_t page_size, size_t object_size,
                                    size_t object_alignment,
                                    size_t max_objects) {
  // Alignment must be a power of 2
  if ((object_alignment & (object_alignment - 1)) != 0)
    return false;
  // Bound checks
  if (page_size < object_size)
    return false;
  if (max_objects == 0)
    return false;

  shutdown();

  // malloc guarantees addresses aligned to max_align_t. In the worst case, we
  // will have to align up to object_alignment
  size_t max_page_padding = 0;
  if (object_alignment > alignof(max_align_t))
    max_page_padding = object_alignment - alignof(max_align_t);

  m_objects_per_page = (page_size - max_page_padding) / object_size;
  m_max_pages = (max_objects + m_objects_per_page - 1) / m_objects_per_page;

  m_page_size = page_size;
  m_page_count = 0;
  m_object_size = object_size;
  m_object_alignment = object_alignment;
  m_grow_lock = false;
  m_max_objects = max_objects;

  // The freelist is not resizable, allocate enough for the maximum capacity
  m_freelist = new ThreadedMemoryPool::IndexType[max_objects];
  if (!m_freelist)
    return false;
  m_pages = new Page[m_max_pages];
  if (!m_pages)
    return false;

  return true;
}

void ThreadedMemoryPool::shutdown() {
  // Free the freelist and all allocated pages
  if (m_freelist) {
    delete[] m_freelist;
    m_freelist = nullptr;
  }
  if (m_pages) {
    for (size_t i = 0; i < m_page_count; i++)
      delete[] m_pages[i].mem;
    delete[] m_pages;
    m_pages = nullptr;
  }
}

ThreadedMemoryPool::IndexType ThreadedMemoryPool::alloc() {
  std::optional<ThreadedMemoryPool::IndexType> index;
  do {
    // Pull an index from the freelist
    index = freelist_pop();
    if (!index) {
      // Try to acquire the grow lock
      bool locked = m_grow_lock.load(std::memory_order::relaxed);
      if (!locked && m_grow_lock.compare_exchange_weak(
                         locked, !locked, std::memory_order::acquire,
                         std::memory_order::relaxed)) {
        // Allocate a new page
        if (m_page_count >= m_max_pages)
          return InvalidIndex;
        std::byte *new_page = new std::byte[m_page_size];
        // Pad up to the required alignment
        uintptr_t new_page_data_addr =
            (reinterpret_cast<uintptr_t>(new_page) + (m_object_alignment - 1)) &
            ~(m_object_alignment - 1);

        size_t page_index = m_page_count;

        // Update the page table
        m_pages[m_page_count++] = {
            .mem = new_page,
            .data = reinterpret_cast<std::byte *>(new_page_data_addr)};

        // Push the new objects into the freelist
        size_t base_index = page_index * m_objects_per_page;
        size_t object_count =
            std::min(m_objects_per_page, m_max_objects - base_index);
        for (uint32_t i = 0; i < object_count; i++) {
          freelist_push(base_index + i);
        }

        // Release the lock
        m_grow_lock.store(false, std::memory_order::release);
      }
      // If we fail to lock, some other thread is growing the pool, spin until
      // we get a free index
    }
  } while (!index);

  return *index;
}

void *ThreadedMemoryPool::get(uint32_t index) {
  if (index == InvalidIndex)
    return nullptr;
  size_t page_index = index / m_objects_per_page;
  size_t object_index = index % m_objects_per_page;
  return m_pages[page_index].data + object_index * m_object_size;
}

void ThreadedMemoryPool::free(uint32_t index) { freelist_push(index); }

ThreadedMemoryPool::TaggedPtr
ThreadedMemoryPool::make_tagged_ptr(uint32_t tag, uint32_t index) {
  return (static_cast<uint64_t>(tag) << 32) | index;
}

uint32_t ThreadedMemoryPool::get_tagged_ptr_tag(TaggedPtr ptr) {
  return (ptr >> 32);
}

uint32_t ThreadedMemoryPool::get_tagged_ptr_index(TaggedPtr ptr) {
  return ptr & 0x00000000FFFFFFFF;
}

// Add an element to the head of the free list
void ThreadedMemoryPool::freelist_push(ThreadedMemoryPool::IndexType index) {
  TaggedPtr old_head;
  TaggedPtr new_head;
  do {
    old_head = m_freelist_head.load(std::memory_order::relaxed);
    m_freelist[index] = get_tagged_ptr_index(old_head);
    new_head = make_tagged_ptr(get_tagged_ptr_tag(old_head), index);
  } while (!m_freelist_head.compare_exchange_weak(old_head, new_head,
                                                  std::memory_order::release,
                                                  std::memory_order::relaxed));
}

// Pop an element from the head of the free list
std::optional<ThreadedMemoryPool::IndexType>
ThreadedMemoryPool::freelist_pop() {
  TaggedPtr old_head;
  TaggedPtr new_head;
  ThreadedMemoryPool::IndexType index;
  do {
    old_head = m_freelist_head.load(std::memory_order::acquire);
    index = get_tagged_ptr_index(old_head);
    if (index == InvalidIndex)
      return {};
    // ABA problem:
    // T1 -> pops X
    // T2 -> pops X, pops Y, pushes X
    // If T2 completes those operations in between T1 computing new_head and
    // CASing head, the CAS will succeed, since head will still contain
    // X. However, the new_head value computed by T1 is now stale and points to
    // Y, even though T2 already popped Y. The list becomes corrupted. To
    // prevent it, the upper bits of head are used as a tag, which is
    // incremented by one on every pop. This makes T1's CAS on head fail if
    // any pops have happened in between computing new_head and CASing, even
    // if head is the same as before. The only instance where this may be
    // insufficient is if the tag overflows back to the same value, which
    // would require 2^32 pops to happen between T1 computing new_head and
    // performing the CAS, which is practically impossible
    new_head =
        make_tagged_ptr(get_tagged_ptr_tag(old_head) + 1, m_freelist[index]);
  } while (!m_freelist_head.compare_exchange_weak(old_head, new_head,
                                                  std::memory_order::relaxed,
                                                  std::memory_order::relaxed));
  return index;
}
