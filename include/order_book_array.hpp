#pragma once
#include <vector>
#include <unordered_map>
#include <stdexcept>
#include <algorithm>
#include "order.hpp"

namespace me {

// --------------------------------------------------------------------------
// OrderBookArray
//
// Cache-friendly price-time-priority book.
//
// Design:
//  - Price levels live in a flat std::vector<PriceLevel> indexed directly
//    by (price - min_price). No tree traversal, no per-level heap node —
//    walking to an adjacent price level is just `index + 1`.
//  - Orders live in a single preallocated pool (std::vector<Slot>) and are
//    linked into their price level via an INTRUSIVE doubly linked list
//    (prev/next are indices into the same pool, not pointers into
//    separately-allocated nodes). Cancelling an order is O(1) once you
//    have its slot index — no scanning a deque.
//  - A free-list threaded through unused slots means steady-state order
//    traffic causes zero allocation after warm-up: adds/cancels reuse
//    pool slots instead of calling new/delete.
//  - best_bid / best_ask are tracked incrementally and only rescan
//    (walking array indices, still cache-friendly) when the current best
//    level empties out — amortized O(1) for typical order flow.
//  - Intended to run on a single writer thread (see spsc_queue.hpp for
//    how requests are fed to it from producer threads without locks).
//
// The price range is bounded up front ([min_price, max_price]) which is
// realistic for a matching engine on a single instrument with circuit
// breakers / limit-up-limit-down bands — it's what makes O(1) array
// indexing possible in the first place.
// --------------------------------------------------------------------------
class OrderBookArray {
public:
    OrderBookArray(Price min_price, Price max_price, std::size_t order_pool_reserve = 1u << 20)
        : min_price_(min_price), max_price_(max_price) {
        if (max_price_ <= min_price_) throw std::invalid_argument("max_price must be > min_price");
        levels_.resize(static_cast<std::size_t>(max_price_ - min_price_ + 1));
        slots_.reserve(order_pool_reserve);
        id_to_slot_.reserve(order_pool_reserve);
    }

    std::vector<Fill> add(OrderId id, Side side, Price price, Quantity qty, Sequence seq) {
        std::vector<Fill> fills;
        fills.reserve(4);
        Quantity remaining = qty;

        if (side == Side::Buy) {
            remaining = match(side, price, id, remaining, fills);
            if (remaining > 0) insert(id, side, price, remaining, seq);
        } else {
            remaining = match(side, price, id, remaining, fills);
            if (remaining > 0) insert(id, side, price, remaining, seq);
        }
        return fills;
    }

    bool cancel(OrderId id) {
        auto it = id_to_slot_.find(id);
        if (it == id_to_slot_.end()) return false;
        std::uint32_t slot_idx = it->second;
        remove_slot(slot_idx);
        id_to_slot_.erase(it);
        return true;
    }

    bool best_bid(Price& out) const {
        if (best_bid_idx_ < 0) return false;
        out = index_to_price(best_bid_idx_);
        return true;
    }
    bool best_ask(Price& out) const {
        if (best_ask_idx_ < 0) return false;
        out = index_to_price(best_ask_idx_);
        return true;
    }
    std::size_t order_count() const { return id_to_slot_.size(); }

private:
    struct Slot {
        OrderId  id   = 0;
        Side     side = Side::Buy;
        Quantity qty  = 0;
        Sequence seq  = 0;
        std::int32_t price_idx = -1;
        std::int32_t prev = -1; // intrusive list within the price level
        std::int32_t next = -1;
    };

    struct PriceLevel {
        std::int32_t head = -1; // oldest order (front of time priority)
        std::int32_t tail = -1; // newest order
        std::uint32_t count = 0;
    };

    Price min_price_, max_price_;
    std::vector<PriceLevel> levels_;
    std::vector<Slot> slots_;
    std::vector<std::uint32_t> free_list_;
    std::unordered_map<OrderId, std::uint32_t> id_to_slot_;

    std::int32_t best_bid_idx_ = -1; // highest occupied bid index
    std::int32_t best_ask_idx_ = -1; // lowest occupied ask index

    std::int32_t price_to_index(Price p) const {
        return static_cast<std::int32_t>(p - min_price_);
    }
    Price index_to_price(std::int32_t idx) const {
        return min_price_ + static_cast<Price>(idx);
    }

    std::uint32_t alloc_slot() {
        if (!free_list_.empty()) {
            std::uint32_t idx = free_list_.back();
            free_list_.pop_back();
            return idx;
        }
        slots_.emplace_back();
        return static_cast<std::uint32_t>(slots_.size() - 1);
    }

    void insert(OrderId id, Side side, Price price, Quantity qty, Sequence seq) {
        std::int32_t idx = price_to_index(price);
        std::uint32_t slot_idx = alloc_slot();
        Slot& s = slots_[slot_idx];
        s = Slot{id, side, qty, seq, idx, -1, -1};

        PriceLevel& lvl = levels_[idx];
        if (lvl.tail == -1) {
            lvl.head = lvl.tail = static_cast<std::int32_t>(slot_idx);
        } else {
            slots_[lvl.tail].next = static_cast<std::int32_t>(slot_idx);
            s.prev = lvl.tail;
            lvl.tail = static_cast<std::int32_t>(slot_idx);
        }
        lvl.count++;
        id_to_slot_[id] = slot_idx;

        if (side == Side::Buy) {
            if (best_bid_idx_ < 0 || idx > best_bid_idx_) best_bid_idx_ = idx;
        } else {
            if (best_ask_idx_ < 0 || idx < best_ask_idx_) best_ask_idx_ = idx;
        }
    }

    // Unlink a slot from its price level's intrusive list and return it to
    // the free list. Does NOT touch id_to_slot_ (caller's job).
    void remove_slot(std::uint32_t slot_idx) {
        Slot& s = slots_[slot_idx];
        PriceLevel& lvl = levels_[s.price_idx];

        if (s.prev != -1) slots_[s.prev].next = s.next; else lvl.head = s.next;
        if (s.next != -1) slots_[s.next].prev = s.prev; else lvl.tail = s.prev;
        lvl.count--;

        bool level_now_empty = (lvl.count == 0);
        Side side = s.side;
        std::int32_t idx = s.price_idx;

        free_list_.push_back(slot_idx);

        if (level_now_empty) {
            if (side == Side::Buy && idx == best_bid_idx_) {
                rescan_best_bid();
            } else if (side == Side::Sell && idx == best_ask_idx_) {
                rescan_best_ask();
            }
        }
    }

    void rescan_best_bid() {
        for (std::int32_t i = best_bid_idx_ - 1; i >= 0; --i) {
            if (levels_[i].count > 0) { best_bid_idx_ = i; return; }
        }
        best_bid_idx_ = -1;
    }
    void rescan_best_ask() {
        std::int32_t n = static_cast<std::int32_t>(levels_.size());
        for (std::int32_t i = best_ask_idx_ + 1; i < n; ++i) {
            if (levels_[i].count > 0) { best_ask_idx_ = i; return; }
        }
        best_ask_idx_ = -1;
    }

    // Walk the opposite side from best price outward, filling `incoming`
    // (identified only by id/qty here) at each resting order's price,
    // in strict time priority within a level (oldest first == head first).
    Quantity match(Side incoming_side, Price incoming_price, OrderId incoming_id,
                   Quantity remaining, std::vector<Fill>& fills) {
        if (incoming_side == Side::Buy) {
            while (remaining > 0 && best_ask_idx_ >= 0 && incoming_price >= index_to_price(best_ask_idx_)) {
                remaining = drain_level(best_ask_idx_, incoming_id, remaining, fills);
                if (levels_[best_ask_idx_].count == 0) rescan_best_ask();
            }
        } else {
            while (remaining > 0 && best_bid_idx_ >= 0 && incoming_price <= index_to_price(best_bid_idx_)) {
                remaining = drain_level(best_bid_idx_, incoming_id, remaining, fills);
                if (levels_[best_bid_idx_].count == 0) rescan_best_bid();
            }
        }
        return remaining;
    }

    Quantity drain_level(std::int32_t level_idx, OrderId incoming_id, Quantity remaining, std::vector<Fill>& fills) {
        PriceLevel& lvl = levels_[level_idx];
        Price px = index_to_price(level_idx);
        while (remaining > 0 && lvl.head != -1) {
            std::int32_t head_idx = lvl.head;
            Slot& resting = slots_[head_idx];
            Quantity traded = std::min(remaining, resting.qty);
            fills.push_back(Fill{resting.id, incoming_id, px, traded});
            remaining -= traded;
            resting.qty -= traded;
            if (resting.qty == 0) {
                OrderId done_id = resting.id;
                id_to_slot_.erase(done_id);
                remove_slot(static_cast<std::uint32_t>(head_idx));
            }
        }
        return remaining;
    }
};

} // namespace me
