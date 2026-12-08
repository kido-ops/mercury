// mercury_sim_run - drive the simulator from the command line.
//
//   mercury_sim_run [steps=200000] [seed=42]
//
// Prints the tape hash (compare it with the browser build: they must match)
// plus simple throughput figures. This is the only Mercury component that
// reads a wall clock; the simulator itself never does.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "mercury/sim/simulator.hpp"

int main(int argc, char** argv) {
  const std::uint64_t steps = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 200'000;
  mercury::sim::Params params;
  if (argc > 2) {
    params.seed = std::strtoull(argv[2], nullptr, 10);
  }

  mercury::sim::Simulator sim{params};
  const auto start = std::chrono::steady_clock::now();
  sim.run(steps);
  const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;

  const double secs = elapsed.count();
  const auto orders = static_cast<double>(sim.orders_submitted());
  std::printf("steps           %llu\n", static_cast<unsigned long long>(steps));
  std::printf("seed            %llu\n", static_cast<unsigned long long>(params.seed));
  std::printf("tape hash       %016llx\n", static_cast<unsigned long long>(sim.tape_hash()));
  std::printf("orders          %llu\n", static_cast<unsigned long long>(sim.orders_submitted()));
  std::printf("cancels         %llu\n", static_cast<unsigned long long>(sim.cancels()));
  std::printf("executions      %llu\n", static_cast<unsigned long long>(sim.executions()));
  std::printf("volume          %lld lots\n", static_cast<long long>(sim.volume()));
  std::printf("resting orders  %zu\n", sim.engine().book().order_count());
  std::printf("final mid       %.2f  (value %.2f)\n", sim.reference_price() / 100.0,
              sim.value() / 100.0);
  std::printf("wall time       %.3f s\n", secs);
  std::printf("throughput      %.2f M orders/s, %.0f ns/order (incl. agent logic)\n",
              orders / secs / 1e6, secs * 1e9 / orders);
  for (const auto& agent : sim.agents()) {
    const double pnl = static_cast<double>(agent.cash) +
                       static_cast<double>(agent.inventory) * sim.reference_price();
    std::printf("  %-12s %-13s pnl %12.2f  inv %6lld  vol %9lld\n", agent.name.c_str(),
                mercury::sim::to_string(agent.kind), pnl / 100.0,
                static_cast<long long>(agent.inventory), static_cast<long long>(agent.volume));
  }
  return 0;
}
