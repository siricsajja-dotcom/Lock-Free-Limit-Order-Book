// Benchmark harness: naive std::map order book vs cache-friendly array/
// intrusive-list order book. Measures per-operation latency distribution
// (p50/p99/p999) and aggregate throughput under a synthetic order flow
// meant to look roughly like a liquid single-instrument book: mostly
// adds close to the touch, a steady stream of cancels, occasional
// aggressive orders that cross the spread and generate fills.
//
// Build (no external deps):
//   g++ -O3 -march=native -std=c++20 -Iinclude bench/benchmark.cpp -o bench_run
// or:
//   make bench

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <random>
#include <vector>
#include <string>

#include "order.hpp"
#include "order_book_map.hpp"
#include "order_book_array.hpp"

using Clock = std::chrono::steady_clock;

struct LatencyStats {
    double p50_ns = 0, p99_ns = 0, p999_ns = 0, mean_ns = 0, max_ns = 0;
    std::uint64_t ops = 0;
    double ops_per_sec = 0;
};

static LatencyStats summarize(std::vector<std::int64_t>& samples_ns, double wall_seconds) {
    LatencyStats st;
    st.ops = samples_ns.size();
    if (st.ops == 0) return st;
    std::sort(samples_ns.begin(), samples_ns.end());
    auto pct = [&](double p) -> double {
        std::size_t idx = static_cast<std::size_t>(p * (samples_ns.size() - 1));
        return static_cast<double>(samples_ns[idx]);
    };
    st.p50_ns  = pct(0.50);
    st.p99_ns  = pct(0.99);
    st.p999_ns = pct(0.999);
    st.max_ns  = static_cast<double>(samples_ns.back());
    double sum = 0;
    for (auto v : samples_ns) sum += static_cast<double>(v);
    st.mean_ns = sum / static_cast<double>(samples_ns.size());
    st.ops_per_sec = wall_seconds > 0 ? static_cast<double>(st.ops) / wall_seconds : 0;
    return st;
}

// Pre-generate a deterministic sequence of operations so both books see
// EXACTLY the same order flow (fair comparison, reproducible run-to-run).
enum class OpKind { Add, Cancel };
struct Op {
    OpKind kind;
    me::OrderId id;
    me::Side side;
    me::Price price;
    me::Quantity qty;
};

static std::vector<Op> generate_flow(std::size_t n_ops, me::Price mid, std::uint32_t seed) {
    std::mt19937_64 rng(seed);
    std::normal_distribution<double> price_offset(0.0, 25.0); // ticks from mid
    std::uniform_int_distribution<me::Quantity> qty_dist(1, 500);
    std::uniform_real_distribution<double> action_roll(0.0, 1.0);
    std::uniform_int_distribution<std::size_t> pick_live(0, 1 << 20);

    std::vector<Op> ops;
    ops.reserve(n_ops);
    std::vector<me::OrderId> live_ids;
    live_ids.reserve(n_ops);
    me::OrderId next_id = 1;

    for (std::size_t i = 0; i < n_ops; ++i) {
        double roll = action_roll(rng);
        // ~70% adds, ~30% cancels of a currently-live order (once any exist)
        if (roll < 0.70 || live_ids.empty()) {
            me::Side side = (action_roll(rng) < 0.5) ? me::Side::Buy : me::Side::Sell;
            double offset = price_offset(rng);
            // Occasionally send a marketable/crossing order to force matches.
            bool aggressive = action_roll(rng) < 0.15;
            me::Price price = side == me::Side::Buy
                ? mid + static_cast<me::Price>(aggressive ? std::abs(offset) : -std::abs(offset))
                : mid - static_cast<me::Price>(aggressive ? std::abs(offset) : -std::abs(offset));
            me::OrderId id = next_id++;
            ops.push_back(Op{OpKind::Add, id, side, price, qty_dist(rng)});
            live_ids.push_back(id);
        } else {
            std::size_t idx = pick_live(rng) % live_ids.size();
            me::OrderId id = live_ids[idx];
            live_ids[idx] = live_ids.back();
            live_ids.pop_back();
            ops.push_back(Op{OpKind::Cancel, id, me::Side::Buy, 0, 0});
        }
    }
    return ops;
}

template <typename Book>
LatencyStats run_bench(Book& book, const std::vector<Op>& ops) {
    std::vector<std::int64_t> samples;
    samples.reserve(ops.size());
    me::Sequence seq = 0;

    auto wall_start = Clock::now();
    for (const auto& op : ops) {
        auto t0 = Clock::now();
        if (op.kind == OpKind::Add) {
            auto fills = book.add(op.id, op.side, op.price, op.qty, seq++);
            asm volatile("" : : "g"(fills.size()) : "memory"); // prevent over-optimization
        } else {
            bool ok = book.cancel(op.id);
            asm volatile("" : : "g"(ok) : "memory");
        }
        auto t1 = Clock::now();
        samples.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
    }
    auto wall_end = Clock::now();
    double wall_seconds = std::chrono::duration<double>(wall_end - wall_start).count();
    return summarize(samples, wall_seconds);
}

static void print_row(const std::string& name, const LatencyStats& st) {
    std::printf("%-28s %10llu %14.0f %10.0f %10.0f %10.0f %10.0f\n",
                name.c_str(),
                static_cast<unsigned long long>(st.ops),
                st.ops_per_sec,
                st.mean_ns,
                st.p50_ns,
                st.p99_ns,
                st.p999_ns);
}

int main(int argc, char** argv) {
    std::size_t n_ops = 1'000'000;
    if (argc > 1) n_ops = static_cast<std::size_t>(std::stoull(argv[1]));

    const me::Price mid = 100'000; // e.g. $100.000 in tenths-of-a-mil ticks
    const me::Price min_price = mid - 5'000;
    const me::Price max_price = mid + 5'000;

    std::printf("Generating %zu synthetic ops...\n", n_ops);
    auto ops = generate_flow(n_ops, mid, /*seed=*/42);

    std::printf("\n%-28s %10s %14s %10s %10s %10s %10s\n",
                "implementation", "ops", "ops/sec", "mean_ns", "p50_ns", "p99_ns", "p999_ns");
    std::printf("%s\n", std::string(112, '-').c_str());

    {
        me::OrderBookMap book;
        auto st = run_bench(book, ops);
        print_row("std::map book (baseline)", st);
    }
    {
        me::OrderBookArray book(min_price, max_price, n_ops);
        auto st = run_bench(book, ops);
        print_row("array/intrusive-list book", st);
    }

    std::printf("\nNote: run with -O3 (see Makefile) for representative numbers;\n"
                "debug builds will show ~10-50x higher latency on both books.\n");
    return 0;
}
