#ifndef MERCURY_NODE_POOL_HPP
#define MERCURY_NODE_POOL_HPP

#include <cstddef>
#include <memory>
#include <new>
#include <vector>

namespace mercury {

/// Fixed-size block allocator for container nodes.
///
/// Blocks are carved from geometrically growing chunks (64 blocks, then 128,
/// ... capped at 8192) and recycled through an intrusive LIFO free list, so in
/// steady state allocate() and deallocate() are a handful of instructions with
/// no call into the system allocator. Memory is returned to the system only
/// when the pool is destroyed. LIFO reuse also keeps recently freed - and
/// therefore cache-hot - nodes at the front of the line.
///
/// Single-threaded by design: the matching core is single-threaded
/// (ADR 0010), so the pool carries no atomics or locks.
///
/// See docs/decisions/0014-node-pool-allocator.md for the profile that
/// motivated this and the before/after benchmarks.
class NodePool {
public:
  NodePool(std::size_t block_size, std::size_t block_align);

  NodePool(const NodePool&) = delete;
  NodePool& operator=(const NodePool&) = delete;
  NodePool(NodePool&&) = delete;
  NodePool& operator=(NodePool&&) = delete;
  ~NodePool() = default;

  [[nodiscard]] void* allocate();
  void deallocate(void* block) noexcept;

  [[nodiscard]] std::size_t block_size() const noexcept { return block_size_; }
  [[nodiscard]] std::size_t block_align() const noexcept { return block_align_; }
  /// Blocks handed out and not yet returned (for tests).
  [[nodiscard]] std::size_t live_blocks() const noexcept { return live_; }
  /// Total bytes reserved from the system allocator (for tests).
  [[nodiscard]] std::size_t reserved_bytes() const noexcept { return reserved_; }

private:
  struct FreeBlock {
    FreeBlock* next;
  };

  void grow();

  std::size_t block_size_;
  std::size_t block_align_;
  std::size_t next_chunk_blocks_ = 64;
  std::vector<std::unique_ptr<std::byte[]>> chunks_;
  std::byte* cursor_ = nullptr; // bump pointer into the newest chunk
  std::byte* end_ = nullptr;
  FreeBlock* free_ = nullptr;
  std::size_t live_ = 0;
  std::size_t reserved_ = 0;
};

/// The set of NodePools behind one OrderBook: one pool per distinct node
/// (size, alignment). A book needs three - list nodes, level-map nodes and
/// location-index nodes - so lookup is a short linear scan done once per
/// allocator rebind, never per allocation.
class NodePools {
public:
  NodePools() = default;
  NodePools(const NodePools&) = delete;
  NodePools& operator=(const NodePools&) = delete;
  NodePools(NodePools&&) = delete;
  NodePools& operator=(NodePools&&) = delete;
  ~NodePools() = default;

  [[nodiscard]] NodePool& for_node(std::size_t size, std::size_t align);
  [[nodiscard]] std::size_t live_blocks() const noexcept;

private:
  std::vector<std::unique_ptr<NodePool>> pools_;
};

/// Standard-conforming, stateful allocator that serves single-object
/// allocations (container nodes) from a NodePool and forwards anything else
/// to std::allocator. A default-constructed PoolAllocator has no pools and
/// behaves exactly like std::allocator, so pooled containers remain usable on
/// their own (e.g. a standalone PriceLevel in tests).
///
/// Two allocators compare equal iff they draw from the same NodePools, which
/// is what std::list::splice and container move-assignment require.
template <typename T> class PoolAllocator {
public:
  using value_type = T;

  PoolAllocator() noexcept = default;
  explicit PoolAllocator(NodePools& pools)
      : pools_{&pools}, pool_{&pools.for_node(sizeof(T), alignof(T))} {}

  // Rebinding (e.g. list<Order> -> list node) resolves the target pool once.
  template <typename U>
  PoolAllocator(const PoolAllocator<U>& other) // NOLINT(google-explicit-constructor)
      : pools_{other.pools()},
        pool_{other.pools() != nullptr ? &other.pools()->for_node(sizeof(T), alignof(T))
                                       : nullptr} {}

  [[nodiscard]] T* allocate(std::size_t n) {
    if (pool_ != nullptr && n == 1) {
      return static_cast<T*>(pool_->allocate());
    }
    return std::allocator<T>{}.allocate(n);
  }

  void deallocate(T* p, std::size_t n) noexcept {
    if (pool_ != nullptr && n == 1) {
      pool_->deallocate(p);
      return;
    }
    std::allocator<T>{}.deallocate(p, n);
  }

  [[nodiscard]] NodePools* pools() const noexcept { return pools_; }

  template <typename U>
  [[nodiscard]] friend bool operator==(const PoolAllocator& a, const PoolAllocator<U>& b) noexcept {
    return a.pools_ == b.pools();
  }

  // Containers keep their allocator on copy/move/swap; a copied book shares
  // nothing with its source because OrderBook is not copyable at all.
  using propagate_on_container_copy_assignment = std::false_type;
  using propagate_on_container_move_assignment = std::true_type;
  using propagate_on_container_swap = std::true_type;

private:
  NodePools* pools_ = nullptr;
  NodePool* pool_ = nullptr;
};

} // namespace mercury

#endif // MERCURY_NODE_POOL_HPP
