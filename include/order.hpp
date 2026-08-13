#pragma once
#include <cstdint>
#include <cstddef>

namespace me {

using OrderId   = std::uint64_t;
using Price     = std::int64_t;   // integer ticks, avoids float compare issues
using Quantity  = std::uint64_t;
using Sequence  = std::uint64_t;  // monotonic arrival sequence -> time priority

enum class Side : std::uint8_t { Buy = 0, Sell = 1 };

enum class RequestType : std::uint8_t { Add = 0, Cancel = 1 };

// A resting/incoming order. Kept POD-ish and small so it packs well
// into cache lines when stored in a pool/array rather than individually
// heap-allocated (see OrderBookArray).
struct Order {
    OrderId  id       = 0;
    Side     side     = Side::Buy;
    Price    price    = 0;
    Quantity qty      = 0;      // remaining quantity
    Sequence seq      = 0;      // arrival order, used for time priority
};

// A single request submitted to the engine. This is the payload pushed
// through the SPSC/MPSC queue into the single matching thread.
struct OrderRequest {
    RequestType type = RequestType::Add;
    OrderId     id    = 0;      // order id (new id for Add, target id for Cancel)
    Side        side  = Side::Buy;
    Price       price = 0;
    Quantity    qty   = 0;
};

// Emitted by the book on every match. Benchmarks/tests can ignore these;
// a real venue would fan them out to a market-data / drop-copy feed.
struct Fill {
    OrderId  resting_id  = 0;
    OrderId  incoming_id = 0;
    Price    price       = 0;
    Quantity qty         = 0;
};

} // namespace me
