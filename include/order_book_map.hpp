#pragma once
#include <map>
#include <deque>
#include <unordered_map>
#include <vector>
#include <functional>
#include "order.hpp"

namespace me {

// --------------------------------------------------------------------------
// OrderBookMap
//
// The "obviously correct, obviously slow(er)" reference implementation.
// Price levels are held in a std::map (red-black tree) keyed by price;
// each level is a std::deque<Order> in arrival order (time priority).
// Cancellation is O(log n) to find the level, then O(k) to erase from
// the deque of k orders resting at that price.
//
// This exists purely as a correctness oracle and a benchmark baseline —
// every pointer-chasing map/deque node is a separate heap allocation,
// which is exactly the kind of cache-unfriendly layout the array/
// intrusive-list book (OrderBookArray) is built to avoid.
// --------------------------------------------------------------------------
class OrderBookMap {
public:
    // Bids: highest price first  -> descending map
    // Asks: lowest price first   -> ascending map
    using BidLevels = std::map<Price, std::deque<Order>, std::greater<Price>>;
    using AskLevels = std::map<Price, std::deque<Order>, std::less<Price>>;

    std::vector<Fill> add(OrderId id, Side side, Price price, Quantity qty, Sequence seq) {
        std::vector<Fill> fills;
        Order incoming{id, side, price, qty, seq};

        if (side == Side::Buy) {
            match_against(asks_, incoming, fills, /*is_buy=*/true);
            if (incoming.qty > 0) {
                bids_[incoming.price].push_back(incoming);
                index_[incoming.id] = {Side::Buy, incoming.price};
            }
        } else {
            match_against(bids_, incoming, fills, /*is_buy=*/false);
            if (incoming.qty > 0) {
                asks_[incoming.price].push_back(incoming);
                index_[incoming.id] = {Side::Sell, incoming.price};
            }
        }
        return fills;
    }

    bool cancel(OrderId id) {
        auto it = index_.find(id);
        if (it == index_.end()) return false;
        auto [side, price] = it->second;
        bool ok = false;
        if (side == Side::Buy) {
            ok = erase_from_level(bids_, price, id);
        } else {
            ok = erase_from_level(asks_, price, id);
        }
        index_.erase(it);
        return ok;
    }

    bool best_bid(Price& out) const {
        if (bids_.empty()) return false;
        out = bids_.begin()->first;
        return true;
    }
    bool best_ask(Price& out) const {
        if (asks_.empty()) return false;
        out = asks_.begin()->first;
        return true;
    }
    std::size_t order_count() const { return index_.size(); }

private:
    struct Loc { Side side; Price price; };

    BidLevels bids_;
    AskLevels asks_;
    std::unordered_map<OrderId, Loc> index_;

    template <typename LevelsMap>
    void match_against(LevelsMap& opposite, Order& incoming, std::vector<Fill>& fills, bool is_buy) {
        while (incoming.qty > 0 && !opposite.empty()) {
            auto lvl_it = opposite.begin();
            Price level_price = lvl_it->first;
            bool crosses = is_buy ? (incoming.price >= level_price)
                                   : (incoming.price <= level_price);
            if (!crosses) break;

            auto& dq = lvl_it->second;
            while (incoming.qty > 0 && !dq.empty()) {
                Order& resting = dq.front();
                Quantity traded = std::min(incoming.qty, resting.qty);
                fills.push_back(Fill{resting.id, incoming.id, level_price, traded});
                incoming.qty -= traded;
                resting.qty  -= traded;
                if (resting.qty == 0) {
                    index_.erase(resting.id);
                    dq.pop_front();
                }
            }
            if (dq.empty()) opposite.erase(lvl_it);
        }
    }

    template <typename LevelsMap>
    bool erase_from_level(LevelsMap& levels, Price price, OrderId id) {
        auto lvl_it = levels.find(price);
        if (lvl_it == levels.end()) return false;
        auto& dq = lvl_it->second;
        for (auto it = dq.begin(); it != dq.end(); ++it) {
            if (it->id == id) {
                dq.erase(it);
                if (dq.empty()) levels.erase(lvl_it);
                return true;
            }
        }
        return false;
    }
};

} // namespace me
