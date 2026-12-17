#include "ob/book.hpp"
#include "slow_book.hpp"

#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <vector>

namespace {

int g_failures = 0;

struct ExpectedState {
    std::optional<ob::Price> best_bid;
    std::optional<ob::Price> best_ask;
    std::size_t order_count{0};
    ob::BookDepth depth;
};

template <typename Book, typename Fn>
void run_on_book(
    const char* scenario_name,
    const char* book_name,
    Fn&& actions,
    const std::vector<ob::Event>& expected_events,
    const ExpectedState& expected_state) {
    std::vector<ob::Event> events;
    Book book([&](const ob::Event& ev) { events.push_back(ev); });
    actions(book);

    auto fail = [&](const char* what) {
        std::cerr << "FAIL [" << scenario_name << "] on " << book_name << ": " << what << "\n";
        ++g_failures;
    };

    if (events != expected_events) {
        fail("event stream mismatch");
        std::cerr << "  expected " << expected_events.size() << " events, got " << events.size() << "\n";
    }
    if (book.best_bid() != expected_state.best_bid) {
        fail("best_bid mismatch");
    }
    if (book.best_ask() != expected_state.best_ask) {
        fail("best_ask mismatch");
    }
    if (book.order_count() != expected_state.order_count) {
        fail("order_count mismatch");
    }
    if (book.depth(20) != expected_state.depth) {
        fail("depth mismatch");
    }
}

template <typename Fn>
void check_scenario(
    const char* name,
    Fn&& actions,
    const std::vector<ob::Event>& expected_events,
    const ExpectedState& expected_state) {
    run_on_book<ob::OrderBook>(name, "OrderBook", actions, expected_events, expected_state);
    run_on_book<ob::ref::SlowBook>(name, "SlowBook", actions, expected_events, expected_state);
}

void scenario_01_resting_and_price_priority() {
    check_scenario(
        "01_resting_and_price_priority",
        [](auto& b) {
            b.add_limit(1, ob::Side::Buy, 100, 10);
            b.add_limit(2, ob::Side::Buy, 102, 5);
            b.add_limit(3, ob::Side::Sell, 105, 8);
            b.add_limit(4, ob::Side::Sell, 104, 4);
        },
        {
            ob::Accepted{1, 1},
            ob::Accepted{2, 2},
            ob::Accepted{3, 3},
            ob::Accepted{4, 4},
        },
        ExpectedState{
            .best_bid = 102,
            .best_ask = 104,
            .order_count = 4,
            .depth = ob::BookDepth{
                .bids = {{102, 5, 1}, {100, 10, 1}},
                .asks = {{104, 4, 1}, {105, 8, 1}},
            },
        });
}

void scenario_02_fifo_time_priority() {
    check_scenario(
        "02_fifo_time_priority",
        [](auto& b) {
            b.add_limit(1, ob::Side::Sell, 100, 5);
            b.add_limit(2, ob::Side::Sell, 100, 5);
            b.add_limit(3, ob::Side::Buy, 100, 7);
        },
        {
            ob::Accepted{1, 1},
            ob::Accepted{2, 2},
            ob::Accepted{3, 3},
            ob::Trade{1, 3, 100, 5, 4},
            ob::Trade{2, 3, 100, 2, 5},
        },
        ExpectedState{
            .best_bid = std::nullopt,
            .best_ask = 100,
            .order_count = 1,
            .depth = ob::BookDepth{
                .bids = {},
                .asks = {{100, 3, 1}},
            },
        });
}

void scenario_03_partial_fill_and_rest() {
    check_scenario(
        "03_partial_fill_and_rest",
        [](auto& b) {
            b.add_limit(1, ob::Side::Sell, 100, 4);
            b.add_limit(2, ob::Side::Buy, 101, 10, ob::TimeInForce::GTC);
        },
        {
            ob::Accepted{1, 1},
            ob::Accepted{2, 2},
            ob::Trade{1, 2, 100, 4, 3},
        },
        ExpectedState{
            .best_bid = 101,
            .best_ask = std::nullopt,
            .order_count = 1,
            .depth = ob::BookDepth{
                .bids = {{101, 6, 1}},
                .asks = {},
            },
        });
}

void scenario_04_multi_level_sweep() {
    check_scenario(
        "04_multi_level_sweep",
        [](auto& b) {
            b.add_limit(1, ob::Side::Sell, 100, 3);
            b.add_limit(2, ob::Side::Sell, 101, 4);
            b.add_limit(3, ob::Side::Sell, 103, 5);
            b.add_limit(4, ob::Side::Buy, 102, 10);
        },
        {
            ob::Accepted{1, 1},
            ob::Accepted{2, 2},
            ob::Accepted{3, 3},
            ob::Accepted{4, 4},
            ob::Trade{1, 4, 100, 3, 5},
            ob::Trade{2, 4, 101, 4, 6},
        },
        ExpectedState{
            .best_bid = 102,
            .best_ask = 103,
            .order_count = 2,
            .depth = ob::BookDepth{
                .bids = {{102, 3, 1}},
                .asks = {{103, 5, 1}},
            },
        });
}

void scenario_05_market_order_full_fill() {
    check_scenario(
        "05_market_order_full_fill",
        [](auto& b) {
            b.add_limit(1, ob::Side::Buy, 100, 4);
            b.add_limit(2, ob::Side::Buy, 99, 6);
            b.add_market(3, ob::Side::Sell, 8);
        },
        {
            ob::Accepted{1, 1},
            ob::Accepted{2, 2},
            ob::Accepted{3, 3},
            ob::Trade{1, 3, 100, 4, 4},
            ob::Trade{2, 3, 99, 4, 5},
        },
        ExpectedState{
            .best_bid = 99,
            .best_ask = std::nullopt,
            .order_count = 1,
            .depth = ob::BookDepth{
                .bids = {{99, 2, 1}},
                .asks = {},
            },
        });
}

void scenario_06_market_order_remainder() {
    check_scenario(
        "06_market_order_remainder",
        [](auto& b) {
            b.add_limit(1, ob::Side::Sell, 100, 3);
            b.add_market(2, ob::Side::Buy, 5);
        },
        {
            ob::Accepted{1, 1},
            ob::Accepted{2, 2},
            ob::Trade{1, 2, 100, 3, 3},
            ob::Canceled{2, 2, 4, ob::CancelReason::MarketRemainder},
        },
        ExpectedState{
            .best_bid = std::nullopt,
            .best_ask = std::nullopt,
            .order_count = 0,
            .depth = ob::BookDepth{},
        });
}

void scenario_07_cancel_resting_and_unknown() {
    check_scenario(
        "07_cancel_resting_and_unknown",
        [](auto& b) {
            b.add_limit(1, ob::Side::Buy, 100, 5);
            b.cancel(1);
            b.cancel(999);
        },
        {
            ob::Accepted{1, 1},
            ob::Canceled{1, 5, 2, ob::CancelReason::User},
            ob::Rejected{999, ob::RejectReason::OrderNotFound, 3},
        },
        ExpectedState{
            .best_bid = std::nullopt,
            .best_ask = std::nullopt,
            .order_count = 0,
            .depth = ob::BookDepth{},
        });
}

void scenario_08_modify_qty_down_keeps_priority() {
    check_scenario(
        "08_modify_qty_down_keeps_priority",
        [](auto& b) {
            b.add_limit(1, ob::Side::Buy, 100, 10);
            b.add_limit(2, ob::Side::Buy, 100, 10);
            b.modify(1, 100, 4);
            b.add_limit(3, ob::Side::Sell, 100, 6);
        },
        {
            ob::Accepted{1, 1},
            ob::Accepted{2, 2},
            ob::Modified{1, 100, 4, 3},
            ob::Accepted{3, 4},
            ob::Trade{1, 3, 100, 4, 5},
            ob::Trade{2, 3, 100, 2, 6},
        },
        ExpectedState{
            .best_bid = 100,
            .best_ask = std::nullopt,
            .order_count = 1,
            .depth = ob::BookDepth{
                .bids = {{100, 8, 1}},
                .asks = {},
            },
        });
}

void scenario_09_modify_qty_up_loses_priority() {
    check_scenario(
        "09_modify_qty_up_loses_priority",
        [](auto& b) {
            b.add_limit(1, ob::Side::Buy, 100, 5);
            b.add_limit(2, ob::Side::Buy, 100, 5);
            b.modify(1, 100, 8);
            b.add_limit(3, ob::Side::Sell, 100, 5);
        },
        {
            ob::Accepted{1, 1},
            ob::Accepted{2, 2},
            ob::Modified{1, 100, 8, 3},
            ob::Accepted{3, 4},
            ob::Trade{2, 3, 100, 5, 5},
        },
        ExpectedState{
            .best_bid = 100,
            .best_ask = std::nullopt,
            .order_count = 1,
            .depth = ob::BookDepth{
                .bids = {{100, 8, 1}},
                .asks = {},
            },
        });
}

void scenario_10_modify_price_crosses() {
    check_scenario(
        "10_modify_price_crosses",
        [](auto& b) {
            b.add_limit(1, ob::Side::Sell, 102, 4);
            b.add_limit(2, ob::Side::Buy, 100, 6);
            b.modify(2, 102, 6);
        },
        {
            ob::Accepted{1, 1},
            ob::Accepted{2, 2},
            ob::Modified{2, 102, 6, 3},
            ob::Trade{1, 2, 102, 4, 4},
        },
        ExpectedState{
            .best_bid = 102,
            .best_ask = std::nullopt,
            .order_count = 1,
            .depth = ob::BookDepth{
                .bids = {{102, 2, 1}},
                .asks = {},
            },
        });
}

void scenario_11_ioc_partial_and_cancel() {
    check_scenario(
        "11_ioc_partial_and_cancel",
        [](auto& b) {
            b.add_limit(1, ob::Side::Sell, 100, 4);
            b.add_limit(2, ob::Side::Sell, 102, 5);
            b.add_limit(3, ob::Side::Buy, 100, 10, ob::TimeInForce::IOC);
        },
        {
            ob::Accepted{1, 1},
            ob::Accepted{2, 2},
            ob::Accepted{3, 3},
            ob::Trade{1, 3, 100, 4, 4},
            ob::Canceled{3, 6, 5, ob::CancelReason::IocRemainder},
        },
        ExpectedState{
            .best_bid = std::nullopt,
            .best_ask = 102,
            .order_count = 1,
            .depth = ob::BookDepth{
                .bids = {},
                .asks = {{102, 5, 1}},
            },
        });
}

void scenario_12_fok_unfillable_and_fillable() {
    check_scenario(
        "12_fok_unfillable_and_fillable",
        [](auto& b) {
            b.add_limit(1, ob::Side::Sell, 100, 4);
            b.add_limit(2, ob::Side::Sell, 102, 10);
            b.add_limit(3, ob::Side::Buy, 101, 6, ob::TimeInForce::FOK);
            b.add_limit(4, ob::Side::Buy, 102, 6, ob::TimeInForce::FOK);
        },
        {
            ob::Accepted{1, 1},
            ob::Accepted{2, 2},
            ob::Rejected{3, ob::RejectReason::FokUnfillable, 3},
            ob::Accepted{4, 4},
            ob::Trade{1, 4, 100, 4, 5},
            ob::Trade{2, 4, 102, 2, 6},
        },
        ExpectedState{
            .best_bid = std::nullopt,
            .best_ask = 102,
            .order_count = 1,
            .depth = ob::BookDepth{
                .bids = {},
                .asks = {{102, 8, 1}},
            },
        });
}

void scenario_13_post_only() {
    check_scenario(
        "13_post_only",
        [](auto& b) {
            b.add_limit(1, ob::Side::Sell, 100, 5);
            b.add_limit(2, ob::Side::Buy, 100, 5, ob::TimeInForce::GTC, true);
            b.add_limit(3, ob::Side::Buy, 99, 5, ob::TimeInForce::GTC, true);
        },
        {
            ob::Accepted{1, 1},
            ob::Rejected{2, ob::RejectReason::PostOnlyWouldCross, 2},
            ob::Accepted{3, 3},
        },
        ExpectedState{
            .best_bid = 99,
            .best_ask = 100,
            .order_count = 2,
            .depth = ob::BookDepth{
                .bids = {{99, 5, 1}},
                .asks = {{100, 5, 1}},
            },
        });
}

void scenario_14_stp_fok_and_rejects() {
    check_scenario(
        "14_stp_fok_and_rejects",
        [](auto& b) {
            b.add_limit(1, ob::Side::Sell, 100, 4, ob::TimeInForce::GTC, false, 42);
            b.add_limit(2, ob::Side::Sell, 100, 5, ob::TimeInForce::GTC, false, 99);
            b.add_limit(1, ob::Side::Buy, 99, 1);
            b.add_limit(9, ob::Side::Buy, 0, 1);
            b.add_limit(10, ob::Side::Buy, 99, 0);
            b.add_limit(3, ob::Side::Buy, 100, 8, ob::TimeInForce::FOK, false, 99);
            b.add_limit(4, ob::Side::Buy, 100, 10, ob::TimeInForce::GTC, false, 99);
        },
        {
            ob::Accepted{1, 1},
            ob::Accepted{2, 2},
            ob::Rejected{1, ob::RejectReason::DuplicateOrderId, 3},
            ob::Rejected{9, ob::RejectReason::InvalidPrice, 4},
            ob::Rejected{10, ob::RejectReason::InvalidQty, 5},
            ob::Rejected{3, ob::RejectReason::FokUnfillable, 6},
            ob::Accepted{4, 7},
            ob::Trade{1, 4, 100, 4, 8},
            ob::Canceled{4, 6, 9, ob::CancelReason::Stp},
        },
        ExpectedState{
            .best_bid = std::nullopt,
            .best_ask = 100,
            .order_count = 1,
            .depth = ob::BookDepth{
                .bids = {},
                .asks = {{100, 5, 1}},
            },
        });
}

}  // namespace

int main() {
    scenario_01_resting_and_price_priority();
    scenario_02_fifo_time_priority();
    scenario_03_partial_fill_and_rest();
    scenario_04_multi_level_sweep();
    scenario_05_market_order_full_fill();
    scenario_06_market_order_remainder();
    scenario_07_cancel_resting_and_unknown();
    scenario_08_modify_qty_down_keeps_priority();
    scenario_09_modify_qty_up_loses_priority();
    scenario_10_modify_price_crosses();
    scenario_11_ioc_partial_and_cancel();
    scenario_12_fok_unfillable_and_fillable();
    scenario_13_post_only();
    scenario_14_stp_fok_and_rejects();

    if (g_failures == 0) {
        std::cout << "All 14 golden scenarios passed on both OrderBook and SlowBook.\n";
        return EXIT_SUCCESS;
    }
    std::cerr << g_failures << " golden scenario assertion(s) failed.\n";
    return EXIT_FAILURE;
}
