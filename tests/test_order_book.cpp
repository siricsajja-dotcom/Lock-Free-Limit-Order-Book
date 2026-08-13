// Minimal header-only test harness (no external test framework dependency,
// keeps the project buildable with nothing but a C++ compiler).
//
// Strategy: run the SAME randomized order flow through both OrderBookMap
// and OrderBookArray and assert they produce identical fills and identical
// top-of-book at every step. This is the property that actually matters —
// the two implementations must be observably indistinguishable to anyone
// trading against them, even though their internals are completely
// different (tree+deque vs flat array+intrusive list).
#include <cassert>
#include <cstdio>
#include <random>
#include <vector>
#include <string>

#include "order.hpp"
#include "order_book_map.hpp"
#include "order_book_array.hpp"

using namespace me;

static int g_failures = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        g_failures++; \
    } \
} while (0)

static bool fills_equal(const std::vector<Fill>& a, const std::vector<Fill>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].resting_id != b[i].resting_id) return false;
        if (a[i].incoming_id != b[i].incoming_id) return false;
        if (a[i].price != b[i].price) return false;
        if (a[i].qty != b[i].qty) return false;
    }
    return true;
}

static void test_basic_cross() {
    OrderBookMap m;
    OrderBookArray a(9'000, 11'000);
    Sequence seq = 0;

    auto f1m = m.add(1, Side::Sell, 10'000, 100, seq);
    auto f1a = a.add(1, Side::Sell, 10'000, 100, seq++);
    CHECK(fills_equal(f1m, f1a));
    CHECK(f1m.empty());

    auto f2m = m.add(2, Side::Buy, 10'005, 40, seq);
    auto f2a = a.add(2, Side::Buy, 10'005, 40, seq++);
    CHECK(fills_equal(f2m, f2a));
    CHECK(f2m.size() == 1);
    CHECK(f2m[0].qty == 40);
    CHECK(f2m[0].price == 10'000); // trades at resting price

    Price bm, ba;
    CHECK(m.best_ask(bm) && a.best_ask(ba) && bm == ba && bm == 10'000);
}

static void test_partial_fill_then_rest() {
    OrderBookMap m;
    OrderBookArray a(9'000, 11'000);
    Sequence seq = 0;

    m.add(1, Side::Sell, 10'000, 10, seq);
    a.add(1, Side::Sell, 10'000, 10, seq++);

    auto fm = m.add(2, Side::Buy, 10'000, 25, seq);
    auto fa = a.add(2, Side::Buy, 10'000, 25, seq++);
    CHECK(fills_equal(fm, fa));
    CHECK(fm.size() == 1 && fm[0].qty == 10);

    // remaining 15 of order 2 should now rest as the best bid
    Price bm, ba;
    CHECK(m.best_bid(bm) && a.best_bid(ba) && bm == ba && bm == 10'000);
    CHECK(m.order_count() == a.order_count());
}

static void test_time_priority() {
    OrderBookMap m;
    OrderBookArray a(9'000, 11'000);
    Sequence seq = 0;

    m.add(1, Side::Sell, 10'000, 5, seq);
    a.add(1, Side::Sell, 10'000, 5, seq++);
    m.add(2, Side::Sell, 10'000, 5, seq);
    a.add(2, Side::Sell, 10'000, 5, seq++);

    // incoming buy for 6 should fill 5 from order 1 (older) then 1 from order 2
    auto fm = m.add(3, Side::Buy, 10'000, 6, seq);
    auto fa = a.add(3, Side::Buy, 10'000, 6, seq++);
    CHECK(fills_equal(fm, fa));
    CHECK(fm.size() == 2);
    CHECK(fm[0].resting_id == 1 && fm[0].qty == 5);
    CHECK(fm[1].resting_id == 2 && fm[1].qty == 1);
}

static void test_cancel() {
    OrderBookMap m;
    OrderBookArray a(9'000, 11'000);
    Sequence seq = 0;

    m.add(1, Side::Buy, 9'950, 10, seq);
    a.add(1, Side::Buy, 9'950, 10, seq++);
    CHECK(m.cancel(1) == a.cancel(1));
    CHECK(m.cancel(1) == a.cancel(1)); // second cancel of same id -> both false
    Price bm; Price ba;
    CHECK(m.best_bid(bm) == false && a.best_bid(ba) == false);
}

static void test_randomized_equivalence(std::uint32_t seed, int n_ops) {
    OrderBookMap m;
    OrderBookArray a(90'000, 110'000, static_cast<std::size_t>(n_ops));
    std::mt19937_64 rng(seed);
    std::normal_distribution<double> off(0.0, 20.0);
    std::uniform_int_distribution<Quantity> qty_dist(1, 200);
    std::uniform_real_distribution<double> roll(0.0, 1.0);
    std::vector<OrderId> live;
    OrderId next_id = 1;
    Sequence seq = 0;

    for (int i = 0; i < n_ops; ++i) {
        if (roll(rng) < 0.7 || live.empty()) {
            Side side = roll(rng) < 0.5 ? Side::Buy : Side::Sell;
            Price price = 100'000 + static_cast<Price>(off(rng));
            OrderId id = next_id++;
            Quantity q = qty_dist(rng);
            auto fm = m.add(id, side, price, q, seq);
            auto fa = a.add(id, side, price, q, seq++);
            CHECK(fills_equal(fm, fa));
            live.push_back(id);
        } else {
            std::uniform_int_distribution<std::size_t> pick(0, live.size() - 1);
            std::size_t idx = pick(rng);
            OrderId id = live[idx];
            live[idx] = live.back();
            live.pop_back();
            CHECK(m.cancel(id) == a.cancel(id));
        }
        Price bm, ba;
        bool hm = m.best_bid(bm), ha = a.best_bid(ba);
        CHECK(hm == ha);
        if (hm) CHECK(bm == ba);
        bool hm2 = m.best_ask(bm), ha2 = a.best_ask(ba);
        CHECK(hm2 == ha2);
        if (hm2) CHECK(bm == ba);
    }
    CHECK(m.order_count() == a.order_count());
}

int main() {
    test_basic_cross();
    test_partial_fill_then_rest();
    test_time_priority();
    test_cancel();
    test_randomized_equivalence(1, 20'000);
    test_randomized_equivalence(2, 20'000);

    if (g_failures == 0) {
        std::printf("All tests passed.\n");
        return 0;
    }
    std::printf("%d test(s) FAILED.\n", g_failures);
    return 1;
}
