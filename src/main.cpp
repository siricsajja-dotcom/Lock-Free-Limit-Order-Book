// Small runnable demo: submit a handful of orders through the array book
// and print resulting fills + top of book. Run `bench_run` for the actual
// throughput/latency benchmark comparing the two implementations.
#include <cstdio>
#include "order.hpp"
#include "order_book_array.hpp"

using namespace me;

static void print_fills(const std::vector<Fill>& fills) {
    for (const auto& f : fills) {
        std::printf("  FILL resting=%llu incoming=%llu price=%lld qty=%llu\n",
                    (unsigned long long)f.resting_id, (unsigned long long)f.incoming_id,
                    (long long)f.price, (unsigned long long)f.qty);
    }
}

static void print_top(OrderBookArray& book) {
    Price bid, ask;
    bool has_bid = book.best_bid(bid);
    bool has_ask = book.best_ask(ask);
    std::printf("  top of book: bid=%s ask=%s\n",
                has_bid ? std::to_string(bid).c_str() : "-",
                has_ask ? std::to_string(ask).c_str() : "-");
}

int main() {
    OrderBookArray book(/*min_price=*/9'000, /*max_price=*/11'000);
    
    Sequence seq = 0;

    std::printf("Add resting bid: id=1 BUY 100 @ 9990\n");
    print_fills(book.add(1, Side::Buy, 9990, 100, seq++));
    print_top(book);

    std::printf("Add resting ask: id=2 SELL 50 @ 10010\n");
    print_fills(book.add(2, Side::Sell, 10010, 50, seq++));
    print_top(book);

    std::printf("Add crossing buy: id=3 BUY 30 @ 10010 (should fill against id=2)\n");
    print_fills(book.add(3, Side::Buy, 10010, 30, seq++));
    print_top(book);

    std::printf("Cancel id=1\n");
    bool ok = book.cancel(1);
    std::printf("  cancel ok=%d\n", ok);
    print_top(book);

    std::printf("Remaining resting orders: %zu\n", book.order_count());
    return 0;
}
