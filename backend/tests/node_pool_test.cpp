// Phase 2D - NodePool / PoolAllocator (ADR 0014).

#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <set>
#include <vector>

#include <gtest/gtest.h>

#include "mercury/matching_engine.hpp"
#include "mercury/node_pool.hpp"
#include "mercury/order.hpp"
#include "mercury/order_book.hpp"
#include "mercury/types.hpp"

namespace {

using mercury::NodePool;
using mercury::NodePools;
using mercury::PoolAllocator;

TEST(NodePoolTest, BlocksAreDistinctAlignedAndCounted) {
  NodePool pool{48, 8};
  std::set<void*> seen;
  std::vector<void*> blocks;
  for (int i = 0; i < 1'000; ++i) { // spans several chunks
    void* p = pool.allocate();
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(p) % 8, 0U);
    EXPECT_TRUE(seen.insert(p).second) << "block handed out twice";
    blocks.push_back(p);
  }
  EXPECT_EQ(pool.live_blocks(), 1'000U);
  for (void* p : blocks) {
    pool.deallocate(p);
  }
  EXPECT_EQ(pool.live_blocks(), 0U);
}

TEST(NodePoolTest, FreedBlocksAreReusedLifoWithoutGrowing) {
  NodePool pool{32, 8};
  void* a = pool.allocate();
  void* b = pool.allocate();
  const std::size_t reserved = pool.reserved_bytes();
  pool.deallocate(a);
  pool.deallocate(b);
  EXPECT_EQ(pool.allocate(), b); // most recently freed first (cache-hot)
  EXPECT_EQ(pool.allocate(), a);
  EXPECT_EQ(pool.reserved_bytes(), reserved);
}

TEST(NodePoolTest, SteadyStateChurnDoesNotReserveMoreMemory) {
  NodePool pool{48, 8};
  std::vector<void*> live;
  for (int i = 0; i < 500; ++i)
    live.push_back(pool.allocate());
  const std::size_t reserved = pool.reserved_bytes();
  for (int round = 0; round < 10'000; ++round) {
    pool.deallocate(live.back());
    live.pop_back();
    live.push_back(pool.allocate());
  }
  EXPECT_EQ(pool.reserved_bytes(), reserved);
  for (void* p : live)
    pool.deallocate(p);
}

TEST(NodePoolTest, TinyBlocksStillHoldAFreeListLink) {
  NodePool pool{1, 1};
  EXPECT_GE(pool.block_size(), sizeof(void*));
  void* p = pool.allocate();
  pool.deallocate(p);
  EXPECT_EQ(pool.allocate(), p);
}

TEST(PoolAllocatorTest, DefaultConstructedFallsBackToStdAllocator) {
  std::list<int, PoolAllocator<int>> list;
  for (int i = 0; i < 100; ++i)
    list.push_back(i);
  EXPECT_EQ(list.size(), 100U);
  EXPECT_EQ(list.front(), 0);
}

TEST(PoolAllocatorTest, ContainersDrawFromAndReturnToThePools) {
  NodePools pools;
  {
    std::map<int, int, std::less<int>, PoolAllocator<std::pair<const int, int>>> map{
        PoolAllocator<std::pair<const int, int>>{pools}};
    for (int i = 0; i < 1'000; ++i)
      map.emplace(i, i);
    EXPECT_EQ(pools.live_blocks(), 1'000U);
    for (int i = 0; i < 1'000; i += 2)
      map.erase(i);
    EXPECT_EQ(pools.live_blocks(), 500U);
  }
  EXPECT_EQ(pools.live_blocks(), 0U);
}

TEST(PoolAllocatorTest, EqualityFollowsThePoolSet) {
  NodePools a;
  NodePools b;
  EXPECT_TRUE(PoolAllocator<int>{a} == PoolAllocator<double>{a});
  EXPECT_FALSE(PoolAllocator<int>{a} == PoolAllocator<int>{b});
  EXPECT_TRUE(PoolAllocator<int>{} == PoolAllocator<int>{});
}

TEST(PooledOrderBookTest, EveryNodeIsReturnedWhenTheBookEmpties) {
  constexpr mercury::InstrumentId kInstrument{1};
  mercury::MatchingEngine engine{kInstrument};
  std::uint64_t id = 1;
  // Rest 2,000 orders across 200 levels per side...
  for (int i = 0; i < 1'000; ++i) {
    (void)engine.process(mercury::Order{mercury::OrderId{id++}, kInstrument, mercury::Side::Buy,
                                        mercury::Price{1'000 - i % 200}, mercury::Quantity{10}});
    (void)engine.process(mercury::Order{mercury::OrderId{id++}, kInstrument, mercury::Side::Sell,
                                        mercury::Price{1'001 + i % 200}, mercury::Quantity{10}});
  }
  EXPECT_GT(engine.book().pooled_nodes(), 0U);
  // ...then sweep both sides completely.
  (void)engine.process(mercury::Order{mercury::OrderId{id++}, kInstrument, mercury::Side::Buy,
                                      mercury::Price{5'000}, mercury::Quantity{10'000}});
  (void)engine.process(mercury::Order{mercury::OrderId{id++}, kInstrument, mercury::Side::Sell,
                                      mercury::Price{1}, mercury::Quantity{10'000}});
  EXPECT_TRUE(engine.book().empty());
  EXPECT_EQ(engine.book().pooled_nodes(), 0U);
}

TEST(PooledOrderBookTest, MoveConstructedBookKeepsWorking) {
  constexpr mercury::InstrumentId kInstrument{1};
  mercury::OrderBook source{kInstrument};
  source.add_order(mercury::Order{mercury::OrderId{1}, kInstrument, mercury::Side::Buy,
                                  mercury::Price{100}, mercury::Quantity{5}});
  mercury::OrderBook moved{std::move(source)};
  moved.add_order(mercury::Order{mercury::OrderId{2}, kInstrument, mercury::Side::Buy,
                                 mercury::Price{101}, mercury::Quantity{5}});
  EXPECT_EQ(moved.order_count(), 2U);
  EXPECT_EQ(moved.best_bid(), mercury::Price{101});
}

static_assert(!std::is_copy_constructible_v<mercury::OrderBook>);
static_assert(std::is_nothrow_move_constructible_v<mercury::OrderBook>);
static_assert(!std::is_move_assignable_v<mercury::OrderBook>);

} // namespace
