# Lock-Free Limit Order Book / Matching Engine - August 2026

A price-time-priority limit order book in C++20, built to answer one
question honestly: **can this implementation reason correctly about
matching semantics *and* about latency at the same time?**

It contains two order book implementations that support the identical
interface — `add`, `cancel`, `best_bid`, `best_ask` — so they can be
benchmarked head-to-head on identical synthetic order flow:

| Implementation | Structure | Purpose |
|---|---|---|
| `OrderBookMap` | `std::map<Price, std::deque<Order>>` | Correctness baseline. Every price level and every order is a separate heap allocation / tree node. |
| `OrderBookArray` | flat `std::vector` of price levels + a preallocated order pool linked via an **intrusive doubly linked list** | Cache-friendly. O(1) price-level access by index, O(1) cancel by slot index, zero steady-state allocation. |

A single-writer-thread architecture is provided via `SpscQueue<T>`, a
lock-free single-producer/single-consumer ring buffer: producer (gateway)
threads push order requests without ever taking a lock, and the one
matching thread drains them. Correctness doesn't depend on locking
because there is never more than one writer to book state.

## Why two implementations

Anyone can write a matching engine that's *correct*. The interesting
systems question is what it costs to make one *fast* — and whether you
can prove the fast one is still correct. `tests/test_order_book.cpp`
runs identical randomized order flow through both books and asserts
they produce byte-identical fills and top-of-book at every step, so the
performance story in the benchmark isn't undermined by a subtly
different (and subtly wrong) fast path.

## Layout

```
include/
  order.hpp            Order, Fill, Side, request/id types
  order_book_map.hpp    Baseline: std::map + std::deque book
  order_book_array.hpp  Cache-friendly: array + intrusive-list book
  spsc_queue.hpp         Lock-free SPSC ring buffer
src/main.cpp             Minimal runnable demo (add/cancel/cross)
bench/benchmark.cpp        Throughput + p50/p99/p999 latency harness
tests/test_order_book.cpp  Map vs array equivalence + unit tests
tests/test_spsc_queue.cpp  Concurrency test for the SPSC queue
```

## Build & run

Requires only a C++20 compiler (no external dependencies).

```bash
make            # builds demo, bench_run, and both test binaries, runs tests
./bin/demo      # walks through add/cancel/cross with printed fills
./bin/bench_run 1000000   # 1,000,000 synthetic ops through both books
```

Or with CMake:

```bash
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build .
ctest
```

## Sample benchmark output

Measured on this machine (`g++ -O3 -march=native`, 300k synthetic ops —
70% adds near the touch, 30% cancels of live orders, ~15% of adds
marketable enough to cross and generate fills):

```
implementation                      ops        ops/sec    mean_ns     p50_ns     p99_ns    p999_ns
----------------------------------------------------------------------------------------------------------------
std::map book (baseline)         300000        1921914        487        179       3706       9122
array/intrusive-list book        300000        5929035        144        101        527       2426
```

The array book gives up nothing on correctness (see the equivalence
tests) but roughly **3x the throughput** and a **~4x tighter p99 /
p999**, which is exactly where a `std::map`'s red-black tree rebalancing
and per-node allocation shows up under load. Numbers will vary by
machine — run `./bin/bench_run` yourself and paste fresh numbers before
using this in an interview.

## Design notes / what's deliberately simplified

- **Price is a bounded integer tick range**, not an arbitrary float —
  this is what makes O(1) array indexing possible for `OrderBookArray`,
  and mirrors how a real venue enforces limit-up/limit-down bands per
  instrument.
- **Single instrument.** Multi-symbol support would just be N of these
  behind a symbol router.
- **No modify-in-place ("cancel-replace")** — only add/cancel, since
  that's what actually determines matching-priority semantics; a
  cancel-replace is trivially a cancel followed by an add with a new
  sequence number (loses time priority, which is the correct behavior).
- **The SPSC queue is single-producer/single-consumer.** A real gateway
  fan-in would use one SPSC queue per producer thread with the matching
  thread polling all of them round-robin (still zero contention, since
  each queue only ever has one producer and one consumer) rather than a
  single MPSC structure — noted in `spsc_queue.hpp`.
