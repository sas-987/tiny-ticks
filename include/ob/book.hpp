#pragma once

#include "ob/events.hpp"
#include "ob/order.hpp"
#include "ob/types.hpp"

#include <cstddef>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

namespace ob {

class OrderBook {
public:
    explicit OrderBook(EventCallback on_event = {});

    void set_event_callback(EventCallback on_event);

    void add_limit(
        OrderId id,
        Side side,
        Price price,
        Qty qty,
        TimeInForce tif = TimeInForce::GTC,
        bool post_only = false,
        AccountId account_id = 0,
        Timestamp ts = 0);

    void add_market(
        OrderId id,
        Side side,
        Qty qty,
        AccountId account_id = 0,
        Timestamp ts = 0);

    void cancel(OrderId id);
    void modify(OrderId id, Price new_price, Qty new_qty);

    [[nodiscard]] std::optional<Price> best_bid() const;
    [[nodiscard]] std::optional<Price> best_ask() const;
    [[nodiscard]] std::vector<LevelSummary> depth(Side side, std::size_t n) const;
    [[nodiscard]] BookDepth depth(std::size_t n) const;

    [[nodiscard]] std::size_t order_count() const noexcept;
    [[nodiscard]] bool has_order(OrderId id) const;

    void check_invariants() const;

private:
    struct OrderNode {
        Order order{};
        OrderNode* prev{nullptr};
        OrderNode* next{nullptr};
    };

    using OrderHandle = OrderNode*;

    struct Level {
        OrderNode* head{nullptr};
        OrderNode* tail{nullptr};
        Qty total_qty{0};
        std::size_t count{0};

        void push_back(OrderNode* node);
        void unlink(OrderNode* node);
        [[nodiscard]] bool empty() const noexcept { return count == 0; }
    };

    struct MatchResult {
        Qty remaining{0};
        bool stp_canceled{false};
    };

    using BidMap = std::map<Price, Level, std::greater<Price>>;
    using AskMap = std::map<Price, Level, std::less<Price>>;

    OrderNode* allocate_node(const Order& order);
    void free_node(OrderNode* node);
    void emit(const Event& ev) const;

    template <typename OppositeMap, typename CrossPred>
    bool can_fill_fok(
        const OppositeMap& opp,
        Price taker_price,
        Qty qty,
        AccountId taker_account,
        CrossPred crosses) const;

    template <typename OppositeMap, typename CrossPred>
    MatchResult match_book(
        OppositeMap& opp,
        OrderId taker_id,
        AccountId taker_account,
        Price taker_price,
        Qty qty,
        CrossPred crosses);

    void rest_order(const Order& order);
    void remove_resting_node(OrderNode* node);

    BidMap bids_;
    AskMap asks_;
    std::unordered_map<OrderId, OrderHandle> index_;
    std::deque<OrderNode> node_storage_;
    std::vector<OrderNode*> free_list_;
    SeqNo next_seq_{1};
    EventCallback on_event_;
};

}  // namespace ob
