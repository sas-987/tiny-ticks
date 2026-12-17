#pragma once

#include "ob/events.hpp"
#include "ob/order.hpp"
#include "ob/types.hpp"

#include <algorithm>
#include <cstddef>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace ob::ref {

// Naive reference order book using std::map<Price, std::deque<Order>> per side.
// Correctness is the only goal; no optimizations.
class SlowBook {
public:
    using BidMap = std::map<Price, std::deque<Order>, std::greater<Price>>;
    using AskMap = std::map<Price, std::deque<Order>, std::less<Price>>;

    explicit SlowBook(EventCallback on_event = {}) : on_event_(std::move(on_event)) {}

    void set_event_callback(EventCallback on_event) { on_event_ = std::move(on_event); }

    void add_limit(
        OrderId id,
        Side side,
        Price price,
        Qty qty,
        TimeInForce tif = TimeInForce::GTC,
        bool post_only = false,
        AccountId account_id = 0,
        Timestamp ts = 0) {
        if (qty == 0) {
            emit(Rejected{id, RejectReason::InvalidQty, next_seq_++});
            return;
        }
        if (price <= 0) {
            emit(Rejected{id, RejectReason::InvalidPrice, next_seq_++});
            return;
        }
        if (has_order(id)) {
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
                Order resting{
                    .id = id,
                    .account_id = account_id,
                    .side = side,
                    .price = price,
                    .qty = qty,
                    .remaining = res.remaining,
                    .timestamp = ts,
                    .seq = accept_seq,
                };
                if (side == Side::Buy) {
                    bids_[price].push_back(resting);
                } else {
                    asks_[price].push_back(resting);
                }
            } else {
                emit(Canceled{id, res.remaining, next_seq_++, CancelReason::IocRemainder});
            }
        }
    }

    void add_market(
        OrderId id,
        Side side,
        Qty qty,
        AccountId account_id = 0,
        Timestamp ts = 0) {
        (void)ts;
        if (qty == 0) {
            emit(Rejected{id, RejectReason::InvalidQty, next_seq_++});
            return;
        }
        if (has_order(id)) {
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

    void cancel(OrderId id) {
        if (auto* ord = find_and_erase_in(bids_, id, false)) {
            const Qty rem = ord->remaining;
            find_and_erase_in(bids_, id, true);
            emit(Canceled{id, rem, next_seq_++, CancelReason::User});
            return;
        }
        if (auto* ord = find_and_erase_in(asks_, id, false)) {
            const Qty rem = ord->remaining;
            find_and_erase_in(asks_, id, true);
            emit(Canceled{id, rem, next_seq_++, CancelReason::User});
            return;
        }
        emit(Rejected{id, RejectReason::OrderNotFound, next_seq_++});
    }

    void modify(OrderId id, Price new_price, Qty new_qty) {
        Order* existing = find_and_erase_in(bids_, id, false);
        const bool in_bids = (existing != nullptr);
        if (!existing) {
            existing = find_and_erase_in(asks_, id, false);
        }
        if (!existing) {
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

        if (new_price == existing->price && new_qty <= existing->remaining) {
            existing->remaining = new_qty;
            emit(Modified{id, new_price, new_qty, next_seq_++});
            return;
        }

        const Side side = existing->side;
        const AccountId account_id = existing->account_id;
        const Timestamp ts = existing->timestamp;
        if (in_bids) {
            find_and_erase_in(bids_, id, true);
        } else {
            find_and_erase_in(asks_, id, true);
        }

        const SeqNo mod_seq = next_seq_++;
        emit(Modified{id, new_price, new_qty, mod_seq});

        const MatchResult res = (side == Side::Buy)
            ? match_book(asks_, id, account_id, new_price, new_qty, [](Price buy_px, Price ask_px) { return buy_px >= ask_px; })
            : match_book(bids_, id, account_id, new_price, new_qty, [](Price sell_px, Price bid_px) { return sell_px <= bid_px; });

        if (res.stp_canceled) {
            return;
        }

        if (res.remaining > 0) {
            Order resting{
                .id = id,
                .account_id = account_id,
                .side = side,
                .price = new_price,
                .qty = new_qty,
                .remaining = res.remaining,
                .timestamp = ts,
                .seq = mod_seq,
            };
            if (side == Side::Buy) {
                bids_[new_price].push_back(resting);
            } else {
                asks_[new_price].push_back(resting);
            }
        }
    }

    [[nodiscard]] std::optional<Price> best_bid() const {
        if (bids_.empty()) {
            return std::nullopt;
        }
        return bids_.begin()->first;
    }

    [[nodiscard]] std::optional<Price> best_ask() const {
        if (asks_.empty()) {
            return std::nullopt;
        }
        return asks_.begin()->first;
    }

    [[nodiscard]] std::vector<LevelSummary> depth(Side side, std::size_t n) const {
        std::vector<LevelSummary> out;
        if (n == 0) {
            return out;
        }
        if (side == Side::Buy) {
            for (const auto& [price, q] : bids_) {
                Qty total = 0;
                for (const auto& ord : q) {
                    total += ord.remaining;
                }
                out.push_back(LevelSummary{price, total, q.size()});
                if (out.size() >= n) {
                    break;
                }
            }
        } else {
            for (const auto& [price, q] : asks_) {
                Qty total = 0;
                for (const auto& ord : q) {
                    total += ord.remaining;
                }
                out.push_back(LevelSummary{price, total, q.size()});
                if (out.size() >= n) {
                    break;
                }
            }
        }
        return out;
    }

    [[nodiscard]] BookDepth depth(std::size_t n) const {
        return BookDepth{
            .bids = depth(Side::Buy, n),
            .asks = depth(Side::Sell, n),
        };
    }

    [[nodiscard]] std::size_t order_count() const {
        std::size_t count = 0;
        for (const auto& [_, q] : bids_) {
            count += q.size();
        }
        for (const auto& [_, q] : asks_) {
            count += q.size();
        }
        return count;
    }

    [[nodiscard]] bool has_order(OrderId id) const {
        return contains_in(bids_, id) || contains_in(asks_, id);
    }

    [[nodiscard]] const BidMap& bids() const noexcept { return bids_; }
    [[nodiscard]] const AskMap& asks() const noexcept { return asks_; }

private:
    struct MatchResult {
        Qty remaining{0};
        bool stp_canceled{false};
    };

    void emit(const Event& ev) const {
        if (on_event_) {
            on_event_(ev);
        }
    }

    template <typename Map>
    static bool contains_in(const Map& book, OrderId id) {
        for (const auto& [_, q] : book) {
            for (const auto& ord : q) {
                if (ord.id == id) {
                    return true;
                }
            }
        }
        return false;
    }

    template <typename Map>
    static Order* find_and_erase_in(Map& book, OrderId id, bool erase_if_found) {
        for (auto map_it = book.begin(); map_it != book.end(); ++map_it) {
            auto& q = map_it->second;
            for (auto q_it = q.begin(); q_it != q.end(); ++q_it) {
                if (q_it->id == id) {
                    if (!erase_if_found) {
                        return &(*q_it);
                    }
                    q.erase(q_it);
                    if (q.empty()) {
                        book.erase(map_it);
                    }
                    return nullptr;
                }
            }
        }
        return nullptr;
    }

    template <typename OppositeMap, typename CrossPred>
    bool can_fill_fok(
        const OppositeMap& opp,
        Price taker_price,
        Qty qty,
        AccountId taker_account,
        CrossPred crosses) const {
        Qty needed = qty;
        for (const auto& [level_price, q] : opp) {
            if (!crosses(taker_price, level_price)) {
                break;
            }
            for (const auto& ord : q) {
                if (taker_account != 0 && ord.account_id == taker_account) {
                    return false;
                }
                if (ord.remaining >= needed) {
                    return true;
                }
                needed -= ord.remaining;
            }
        }
        return false;
    }

    template <typename OppositeMap, typename CrossPred>
    MatchResult match_book(
        OppositeMap& opp,
        OrderId taker_id,
        AccountId taker_account,
        Price taker_price,
        Qty qty,
        CrossPred crosses) {
        MatchResult result{.remaining = qty, .stp_canceled = false};
        while (result.remaining > 0 && !opp.empty()) {
            auto level_it = opp.begin();
            if (!crosses(taker_price, level_it->first)) {
                break;
            }
            auto& q = level_it->second;
            while (result.remaining > 0 && !q.empty()) {
                Order& maker = q.front();
                if (taker_account != 0 && maker.account_id == taker_account) {
                    emit(Canceled{taker_id, result.remaining, next_seq_++, CancelReason::Stp});
                    result.stp_canceled = true;
                    return result;
                }

                const Qty fill = std::min(result.remaining, maker.remaining);
                result.remaining -= fill;
                maker.remaining -= fill;

                emit(Trade{
                    .maker_id = maker.id,
                    .taker_id = taker_id,
                    .price = maker.price,
                    .qty = fill,
                    .seq = next_seq_++,
                });

                if (maker.remaining == 0) {
                    q.pop_front();
                }
            }
            if (q.empty()) {
                opp.erase(level_it);
            }
        }
        return result;
    }

    BidMap bids_;
    AskMap asks_;
    SeqNo next_seq_{1};
    EventCallback on_event_;
};

}  // namespace ob::ref
