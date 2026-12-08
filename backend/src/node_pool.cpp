#include "mercury/node_pool.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <memory>
#include <new>

namespace mercury {

namespace {

constexpr std::size_t kMaxChunkBlocks = 8192;

[[nodiscard]] constexpr std::size_t round_up(std::size_t n, std::size_t align) noexcept {
  return (n + align - 1) / align * align;
}

} // namespace

NodePool::NodePool(std::size_t block_size, std::size_t block_align)
    : block_size_{round_up(std::max(block_size, sizeof(FreeBlock)),
                           std::max(block_align, alignof(FreeBlock)))},
      block_align_{std::max(block_align, alignof(FreeBlock))} {
  // Chunks come from new std::byte[], which is aligned to
  // __STDCPP_DEFAULT_NEW_ALIGNMENT__; every container node in the book is
  // well within that.
  assert(block_align_ <= __STDCPP_DEFAULT_NEW_ALIGNMENT__);
}

void NodePool::grow() {
  const std::size_t bytes = block_size_ * next_chunk_blocks_;
  // new std::byte[n] (default-initialised), not make_unique<std::byte[]>(n):
  // the latter value-initialises, i.e. memsets every chunk to zero - up to
  // 384 KiB of pointless writes per growth, measured as a 4.6x regression on
  // the empty-book benchmark before this was changed.
  chunks_.push_back(std::unique_ptr<std::byte[]>(new std::byte[bytes]));
  cursor_ = chunks_.back().get();
  end_ = cursor_ + bytes;
  reserved_ += bytes;
  next_chunk_blocks_ = std::min(next_chunk_blocks_ * 2, kMaxChunkBlocks);
}

void* NodePool::allocate() {
  ++live_;
  if (free_ != nullptr) {
    FreeBlock* block = free_;
    free_ = block->next;
    return block;
  }
  if (cursor_ == end_) {
    try {
      grow();
    } catch (...) {
      --live_;
      throw;
    }
  }
  void* block = cursor_;
  cursor_ += block_size_;
  return block;
}

void NodePool::deallocate(void* block) noexcept {
  assert(block != nullptr);
  assert(live_ > 0);
  --live_;
  free_ = ::new (block) FreeBlock{free_};
}

NodePool& NodePools::for_node(std::size_t size, std::size_t align) {
  for (const auto& pool : pools_) {
    if (pool->block_size() >= size && pool->block_size() - size < align &&
        pool->block_align() >= align) {
      return *pool;
    }
  }
  pools_.push_back(std::make_unique<NodePool>(size, align));
  return *pools_.back();
}

std::size_t NodePools::live_blocks() const noexcept {
  std::size_t live = 0;
  for (const auto& pool : pools_) {
    live += pool->live_blocks();
  }
  return live;
}

} // namespace mercury
