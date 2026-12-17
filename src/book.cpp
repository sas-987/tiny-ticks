#include "ob/book.hpp"

#include <algorithm>
#include <cassert>
#include <unordered_set>
#include <utility>

namespace ob {

void OrderBook::Level::push_back(OrderNode* node) {
    node->prev = tail;
    node->next = nullptr;
    if (tail != nullptr) {
        tail->next = node;
    } else {
        head = node;
    }
    tail = node;
    total_qty += node->order.remaining;
    ++count;
}

void OrderBook::Level::unlink(OrderNode* node) {
    if (node->prev != nullptr) {
        node->prev->next = node->next;
    } else {
        head = node->next;
    }
    if (node->next != nullptr) {
        node->next->prev = node->prev;
    } else {
        tail = node->prev;
    }
    node->prev = nullptr;
    node->next = nullptr;
    total_qty -= node->order.remaining;
    --count;
}

OrderBook::OrderBook(EventCallback on_event) : on_event_(std::move(on_event)) {}

void OrderBook::set_event_callback(EventCallback on_event) {
    on_event_ = std::move(on_event);
}

OrderBook::OrderNode* OrderBook::allocate_node(const Order& order) {
    OrderNode* node = nullptr;
    if (!free_list_.empty()) {
        node = free_list_.back();
        free_list_.pop_back();
    } else {
        node_storage_.emplace_back();
        node = &node_storage_.back();
    }
    node->order = order;
    node->prev = nullptr;
    node->next = nullptr;
    return node;
}

void OrderBook::free_node(OrderNode* node) {
    node->prev = nullptr;
    node->next = nullptr;
    free_list_.push_back(node);
}

void OrderBook::emit(const Event& ev) const {
    if (on_event_) {
        on_event_(ev);
    }
}

template <typename OppositeMap, typename CrossPred>
bool OrderBook::can_fill_fok(
    const OppositeMap& opp,
    Price taker_price,
    Qty qty,
    AccountId taker_account,
    CrossPred crosses) const {
    Qty needed = qty;
    for (const auto& [level_price, level] : opp) {
        if (!crosses(taker_price, level_price)) {
            break;
        }
        for (const OrderNode* node = level.head; node != nullptr; node = node->next) {
            if (taker_account != 0 && node->order.account_id == taker_account) {
                return false;
            }
            if (node->order.remaining >= needed) {
                return true;
            }
            needed -= node->order.remaining;
        }
    }
    return false;
}

template <typename OppositeMap, typename CrossPred>
OrderBook::MatchResult OrderBook::match_book(
    OppositeMap& opp,
    OrderId taker_id,
    AccountId taker_account,
    Price taker_price,
    Qty qty,
    CrossPred crosses) {
    MatchResult result{.remaining = qty, .stp_canceled = false};

    while (result.remaining > 0 && !opp.empty()) {
        auto level_it = opp.begin();
        const Price level_price = level_it->first;
        if (!crosses(taker_price, level_price)) {
            break;
        }

        Level& level = level_it->second;
        while (result.remaining > 0 && level.head != nullptr) {
            OrderNode* maker_node = level.head;
            Order& maker = maker_node->order;

            if (taker_account != 0 && maker.account_id == taker_account) {
                emit(Canceled{taker_id, result.remaining, next_seq_++, CancelReason::Stp});
                result.stp_canceled = true;
                return result;
            }

            const Qty fill = std::min(result.remaining, maker.remaining);
            result.remaining -= fill;
            maker.remaining -= fill;
            level.total_qty -= fill;

            emit(Trade{
                .maker_id = maker.id,
                .taker_id = taker_id,
                .price = level_price,
                .qty = fill,
                .seq = next_seq_++,
            });

            if (maker.remaining == 0) {
                level.unlink(maker_node);
                index_.erase(maker.id);
                free_node(maker_node);
            }
        }

        if (level.empty()) {
            opp.erase(level_it);
        }
    }

    return result;
}

void OrderBook::rest_order(const Order& order) {
    OrderNode* node = allocate_node(order);
    index_.emplace(order.id, node);
    if (order.side == Side::Buy) {
        bids_[order.price].push_back(node);
    } else {
        asks_[order.price].push_back(node);
    }
}

void OrderBook::remove_resting_node(OrderNode* node) {
    const Side side = node->order.side;
    const Price price = node->order.price;

    if (side == Side::Buy) {
        auto it = bids_.find(price);
        if (it != bids_.end()) {
            it->second.unlink(node);
            if (it->second.empty()) {
                bids_.erase(it);
            }
        }
    } else {
        auto it = asks_.find(price);
        if (it != asks_.end()) {
            it->second.unlink(node);
            if (it->second.empty()) {
                asks_.erase(it);
            }
        }
    }

    index_.erase(node->order.id);
    free_node(node);
}

void OrderBook::add_limit(
    OrderId id,
    Side side,
    Price price,
    Qty qty,
    TimeInForce tif,
    bool post_only,
    AccountId account_id,
    Timestamp ts) {
    if (qty == 0) {
        emit(Rejected{id, RejectReason::InvalidQty, next_seq_++});
        return;
    }
    if (price <= 0) {
        emit(Rejected{id, RejectReason::InvalidPrice, next_seq_++});
        return;
    }
    if (index_.contains(id)) {
        emit(Rejected{id, RejectReason::DuplicateOrderId, next_seq_++});
        return;
    }

    auto buy_cross = [](Price buy_px, Price ask_px) { return buy_px >= ask_px; };
    auto sell_cross = [](Price sell_px, Price bid_px) { return sell_px <= bid_px; };

    if (post_only) {
        const bool would_cross = (side == Side::Buy)
            ? (!asks_.empty() && buy_cross(price, asks_.begin()->first))
            : (!bids_.empty() && sell_cross(price, bids_.begin()->first));
        if (would_cross) {
            emit(Rejected{id, RejectReason::PostOnlyWouldCross, next_seq_++});
            return;
        }
    }

    if (tif == TimeInForce::FOK) {
        const bool fillable = (side == Side::Buy)
            ? can_fill_fok(asks_, price, qty, account_id, buy_cross)
            : can_fill_fok(bids_, price, qty, account_id, sell_cross);
        if (!fillable) {
            emit(Rejected{id, RejectReason::FokUnfillable, next_seq_++});
            return;
        }
    }

    const SeqNo accept_seq = next_seq_++;
    emit(Accepted{id, accept_seq});

    const MatchResult res = (side == Side::Buy)
        ? match_book(asks_, id, account_id, price, qty, buy_cross)
        : match_book(bids_, id, account_id, price, qty, sell_cross);

    if (res.stp_canceled) {
        return;
    }

    if (res.remaining > 0) {
        if (tif == TimeInForce::GTC) {
            rest_order(Order{
                .id = id,
                .account_id = account_id,
                .side = side,
                .price = price,
                .qty = qty,
                .remaining = res.remaining,
                .timestamp = ts,
                .seq = accept_seq,
            });
        } else {
            emit(Canceled{id, res.remaining, next_seq_++, CancelReason::IocRemainder});
        }
    }
}

void OrderBook::add_market(
    OrderId id,
    Side side,
    Qty qty,
    AccountId account_id,
    Timestamp ts) {
    (void)ts;
    if (qty == 0) {
        emit(Rejected{id, RejectReason::InvalidQty, next_seq_++});
        return;
    }
    if (index_.contains(id)) {
        emit(Rejected{id, RejectReason::DuplicateOrderId, next_seq_++});
        return;
    }

    const SeqNo accept_seq = next_seq_++;
    emit(Accepted{id, accept_seq});

    const MatchResult res = (side == Side::Buy)
        ? match_book(asks_, id, account_id, 0, qty, [](Price, Price) { return true; })
        : match_book(bids_, id, account_id, 0, qty, [](Price, Price) { return true; });

    if (res.stp_canceled) {
        return;
    }

    if (res.remaining > 0) {
        emit(Canceled{id, res.remaining, next_seq_++, CancelReason::MarketRemainder});
    }
}

void OrderBook::cancel(OrderId id) {
    auto it = index_.find(id);
    if (it == index_.end()) {
        emit(Rejected{id, RejectReason::OrderNotFound, next_seq_++});
        return;
    }

    OrderNode* node = it->second;
    const Qty rem = node->order.remaining;
    remove_resting_node(node);
    emit(Canceled{id, rem, next_seq_++, CancelReason::User});
}

void OrderBook::modify(OrderId id, Price new_price, Qty new_qty) {
    auto it = index_.find(id);
    if (it == index_.end()) {
        emit(Rejected{id, RejectReason::OrderNotFound, next_seq_++});
        return;
    }
    if (new_qty == 0) {
        cancel(id);
        return;
    }
    if (new_price <= 0) {
        emit(Rejected{id, RejectReason::InvalidPrice, next_seq_++});
        return;
    }

    OrderNode* node = it->second;
    if (new_price == node->order.price && new_qty <= node->order.remaining) {
        const Qty delta = node->order.remaining - new_qty;
        node->order.remaining = new_qty;
        if (node->order.side == Side::Buy) {
            bids_.at(new_price).total_qty -= delta;
        } else {
            asks_.at(new_price).total_qty -= delta;
        }
        emit(Modified{id, new_price, new_qty, next_seq_++});
        return;
    }

    const Side side = node->order.side;
    const AccountId account_id = node->order.account_id;
    const Timestamp ts = node->order.timestamp;
    remove_resting_node(node);

    const SeqNo mod_seq = next_seq_++;
    emit(Modified{id, new_price, new_qty, mod_seq});

    const MatchResult res = (side == Side::Buy)
        ? match_book(asks_, id, account_id, new_price, new_qty, [](Price buy_px, Price ask_px) { return buy_px >= ask_px; })
        : match_book(bids_, id, account_id, new_price, new_qty, [](Price sell_px, Price bid_px) { return sell_px <= bid_px; });

    if (res.stp_canceled) {
        return;
    }

    if (res.remaining > 0) {
        rest_order(Order{
            .id = id,
            .account_id = account_id,
            .side = side,
            .price = new_price,
            .qty = new_qty,
            .remaining = res.remaining,
            .timestamp = ts,
            .seq = mod_seq,
        });
    }
}

std::optional<Price> OrderBook::best_bid() const {
    if (bids_.empty()) {
        return std::nullopt;
    }
    return bids_.begin()->first;
}

std::optional<Price> OrderBook::best_ask() const {
    if (asks_.empty()) {
        return std::nullopt;
    }
    return asks_.begin()->first;
}

std::vector<LevelSummary> OrderBook::depth(Side side, std::size_t n) const {
    std::vector<LevelSummary> out;
    if (n == 0) {
        return out;
    }

    if (side == Side::Buy) {
        out.reserve(std::min(n, bids_.size()));
        for (const auto& [price, level] : bids_) {
            out.push_back(LevelSummary{price, level.total_qty, level.count});
            if (out.size() >= n) {
                break;
            }
        }
    } else {
        out.reserve(std::min(n, asks_.size()));
        for (const auto& [price, level] : asks_) {
            out.push_back(LevelSummary{price, level.total_qty, level.count});
            if (out.size() >= n) {
                break;
            }
        }
    }
    return out;
}

BookDepth OrderBook::depth(std::size_t n) const {
    return BookDepth{
        .bids = depth(Side::Buy, n),
        .asks = depth(Side::Sell, n),
    };
}

std::size_t OrderBook::order_count() const noexcept {
    return index_.size();
}

bool OrderBook::has_order(OrderId id) const {
    return index_.contains(id);
}

void OrderBook::check_invariants() const {
#ifndef NDEBUG
    if (!bids_.empty() && !asks_.empty()) {
        assert(bids_.begin()->first < asks_.begin()->first && "best_bid must be < best_ask");
    }

    std::unordered_set<OrderId> seen_ids;
    seen_ids.reserve(index_.size());

    auto check_side = [&](const auto& book, Side expected_side) {
        for (const auto& [level_price, level] : book) {
            assert(!level.empty() && "empty price level remained in book");
            assert(level.head != nullptr && level.tail != nullptr);
            assert(level.head->prev == nullptr);
            assert(level.tail->next == nullptr);

            Qty sum_qty = 0;
            std::size_t count = 0;
            const OrderNode* prev = nullptr;
            for (const OrderNode* node = level.head; node != nullptr; node = node->next) {
                assert(node->prev == prev);
                assert(node->order.side == expected_side);
                assert(node->order.price == level_price);
                assert(node->order.remaining > 0 && "resting order has remaining == 0");

                const auto idx_it = index_.find(node->order.id);
                assert(idx_it != index_.end() && "resting order missing from cancel index");
                assert(idx_it->second == node && "cancel index points to wrong node");

                const bool inserted = seen_ids.insert(node->order.id).second;
                assert(inserted && "order ID appears in multiple levels");

                sum_qty += node->order.remaining;
                ++count;
                prev = node;
            }

            assert(prev == level.tail);
            assert(count == level.count);
            assert(sum_qty == level.total_qty && "level total_qty mismatch");
        }
    };

    check_side(bids_, Side::Buy);
    check_side(asks_, Side::Sell);

    assert(seen_ids.size() == index_.size() && "cancel index contains order not in any level");
#endif
}

}  // namespace ob
