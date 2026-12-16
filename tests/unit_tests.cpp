#include "ob/book.hpp"

#include <cstdlib>
#include <iostream>
#include <vector>

namespace {

int g_failures = 0;

#define EXPECT_TRUE(cond)                                                                      \
    do {                                                                                       \
        if (!(cond)) {                                                                         \
            std::cerr << __FILE__ << ":" << __LINE__ << " EXPECT_TRUE failed: " #cond << "\n"; \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

#define EXPECT_EQ(a, b)                                                                            \
    do {                                                                                           \
        const auto lhs__ = (a);                                                                    \
        const auto rhs__ = (b);                                                                    \
        if (!(lhs__ == rhs__)) {                                                                   \
            std::cerr << __FILE__ << ":" << __LINE__ << " EXPECT_EQ failed: " #a " != " #b << "\n"; \
            ++g_failures;                                                                          \
        }                                                                                          \
    } while (false)

struct RecordedBook {
    std::vector<ob::Event> events;
    ob::OrderBook book{[this](const ob::Event& ev) { events.push_back(ev); }};
};

void test_limit_rest_and_best_bid_ask() {
    RecordedBook rb;
    rb.book.add_limit(1, ob::Side::Buy, 100, 10);
    rb.book.add_limit(2, ob::Side::Buy, 102, 5);
    rb.book.add_limit(3, ob::Side::Sell, 105, 8);
    rb.book.add_limit(4, ob::Side::Sell, 104, 4);

    EXPECT_EQ(rb.book.best_bid().value(), 102);
    EXPECT_EQ(rb.book.best_ask().value(), 104);
    EXPECT_EQ(rb.book.order_count(), 4ULL);

    const auto d = rb.book.depth(2);
    EXPECT_EQ(d.bids.size(), 2ULL);
    EXPECT_EQ(d.asks.size(), 2ULL);
    EXPECT_EQ(d.bids[0].price, 102);
    EXPECT_EQ(d.bids[1].price, 100);
    EXPECT_EQ(d.asks[0].price, 104);
    EXPECT_EQ(d.asks[1].price, 105);
}

void test_fifo_matching_and_sweep() {
    RecordedBook rb;
    rb.book.add_limit(1, ob::Side::Sell, 100, 5);
    rb.book.add_limit(2, ob::Side::Sell, 100, 5);
    rb.book.add_limit(3, ob::Side::Sell, 101, 4);
    rb.events.clear();

    rb.book.add_limit(4, ob::Side::Buy, 101, 12);

    EXPECT_EQ(rb.events.size(), 4ULL);
    EXPECT_TRUE(std::holds_alternative<ob::Accepted>(rb.events[0]));
    const auto* t1 = std::get_if<ob::Trade>(&rb.events[1]);
    const auto* t2 = std::get_if<ob::Trade>(&rb.events[2]);
    const auto* t3 = std::get_if<ob::Trade>(&rb.events[3]);
    EXPECT_TRUE(t1 && t2 && t3);
    if (t1 && t2 && t3) {
        EXPECT_EQ(t1->maker_id, 1ULL);
        EXPECT_EQ(t1->qty, 5ULL);
        EXPECT_EQ(t2->maker_id, 2ULL);
        EXPECT_EQ(t2->qty, 5ULL);
        EXPECT_EQ(t3->maker_id, 3ULL);
        EXPECT_EQ(t3->qty, 2ULL);
    }
    EXPECT_EQ(rb.book.best_ask().value(), 101);
    EXPECT_EQ(rb.book.order_count(), 1ULL);
}

void test_market_order() {
    RecordedBook rb;
    rb.book.add_limit(1, ob::Side::Sell, 100, 3);
    rb.events.clear();

    rb.book.add_market(2, ob::Side::Buy, 5);
    EXPECT_EQ(rb.events.size(), 3ULL);
    EXPECT_TRUE(std::holds_alternative<ob::Accepted>(rb.events[0]));
    EXPECT_TRUE(std::holds_alternative<ob::Trade>(rb.events[1]));
    const auto* cxl = std::get_if<ob::Canceled>(&rb.events[2]);
    EXPECT_TRUE(cxl != nullptr);
    if (cxl) {
        EXPECT_EQ(cxl->remaining, 2ULL);
    }
    EXPECT_TRUE(!rb.book.best_ask().has_value());
}

void test_cancel_and_modify() {
    RecordedBook rb;
    rb.book.add_limit(1, ob::Side::Buy, 100, 10);
    rb.book.add_limit(2, ob::Side::Buy, 100, 10);

    rb.book.modify(1, 100, 4);
    rb.events.clear();

    rb.book.add_limit(3, ob::Side::Sell, 100, 6);
    const auto* t1 = std::get_if<ob::Trade>(&rb.events[1]);
    const auto* t2 = std::get_if<ob::Trade>(&rb.events[2]);
    EXPECT_TRUE(t1 && t2);
    if (t1 && t2) {
        EXPECT_EQ(t1->maker_id, 1ULL);
        EXPECT_EQ(t1->qty, 4ULL);
        EXPECT_EQ(t2->maker_id, 2ULL);
        EXPECT_EQ(t2->qty, 2ULL);
    }

    rb.book.cancel(2);
    EXPECT_EQ(rb.book.order_count(), 0ULL);
    EXPECT_TRUE(!rb.book.best_bid().has_value());
}

void test_ioc() {
    RecordedBook rb;
    rb.book.add_limit(1, ob::Side::Sell, 100, 4);
    rb.book.add_limit(2, ob::Side::Sell, 102, 5);
    rb.events.clear();

    rb.book.add_limit(3, ob::Side::Buy, 100, 10, ob::TimeInForce::IOC);
    EXPECT_EQ(rb.events.size(), 3ULL);
    EXPECT_TRUE(std::holds_alternative<ob::Accepted>(rb.events[0]));
    EXPECT_EQ(std::get<ob::Trade>(rb.events[1]).qty, 4ULL);
    EXPECT_EQ(std::get<ob::Canceled>(rb.events[2]).remaining, 6ULL);
    EXPECT_EQ(rb.book.order_count(), 1ULL);
    EXPECT_EQ(rb.book.best_ask().value(), 102);
}

void test_fok() {
    RecordedBook rb;
    rb.book.add_limit(1, ob::Side::Sell, 100, 4);
    rb.book.add_limit(2, ob::Side::Sell, 102, 10);
    rb.events.clear();

    // Unfillable at price 101 (only 4 available, need 6) -> reject with no partial fills
    rb.book.add_limit(3, ob::Side::Buy, 101, 6, ob::TimeInForce::FOK);
    EXPECT_EQ(rb.events.size(), 1ULL);
    EXPECT_EQ(std::get<ob::Rejected>(rb.events[0]).reason, ob::RejectReason::FokUnfillable);
    EXPECT_EQ(rb.book.order_count(), 2ULL);
    EXPECT_EQ(rb.book.best_ask().value(), 100);

    // Fillable at price 102
    rb.events.clear();
    rb.book.add_limit(4, ob::Side::Buy, 102, 6, ob::TimeInForce::FOK);
    EXPECT_EQ(rb.events.size(), 3ULL);
    EXPECT_EQ(std::get<ob::Trade>(rb.events[1]).qty, 4ULL);
    EXPECT_EQ(std::get<ob::Trade>(rb.events[2]).qty, 2ULL);
    EXPECT_EQ(rb.book.order_count(), 1ULL);
}

void test_post_only() {
    RecordedBook rb;
    rb.book.add_limit(1, ob::Side::Sell, 100, 5);
    rb.events.clear();

    // Would cross -> rejected
    rb.book.add_limit(2, ob::Side::Buy, 100, 5, ob::TimeInForce::GTC, /*post_only=*/true);
    EXPECT_EQ(rb.events.size(), 1ULL);
    EXPECT_EQ(std::get<ob::Rejected>(rb.events[0]).reason, ob::RejectReason::PostOnlyWouldCross);
    EXPECT_EQ(rb.book.order_count(), 1ULL);

    // Does not cross -> accepted and rests
    rb.events.clear();
    rb.book.add_limit(3, ob::Side::Buy, 99, 5, ob::TimeInForce::GTC, /*post_only=*/true);
    EXPECT_EQ(rb.events.size(), 1ULL);
    EXPECT_TRUE(std::holds_alternative<ob::Accepted>(rb.events[0]));
    EXPECT_EQ(rb.book.best_bid().value(), 99);
}

void test_self_trade_prevention() {
    RecordedBook rb;
    rb.book.add_limit(1, ob::Side::Sell, 100, 4, ob::TimeInForce::GTC, false, /*account_id=*/42);
    rb.book.add_limit(2, ob::Side::Sell, 100, 5, ob::TimeInForce::GTC, false, /*account_id=*/99);
    rb.events.clear();

    // Taker from account 99: fills 4 against account 42, then hits account 99 -> taker canceled
    rb.book.add_limit(3, ob::Side::Buy, 100, 10, ob::TimeInForce::GTC, false, /*account_id=*/99);
    EXPECT_EQ(rb.events.size(), 3ULL);
    EXPECT_TRUE(std::holds_alternative<ob::Accepted>(rb.events[0]));
    EXPECT_EQ(std::get<ob::Trade>(rb.events[1]).maker_id, 1ULL);
    EXPECT_EQ(std::get<ob::Trade>(rb.events[1]).qty, 4ULL);
    const auto& cxl = std::get<ob::Canceled>(rb.events[2]);
    EXPECT_EQ(cxl.id, 3ULL);
    EXPECT_EQ(cxl.remaining, 6ULL);

    // Maker 2 must remain untouched on the book; taker 3 must not rest
    EXPECT_TRUE(rb.book.has_order(2));
    EXPECT_TRUE(!rb.book.has_order(3));
    EXPECT_EQ(rb.book.order_count(), 1ULL);
}

}  // namespace

int main() {
    test_limit_rest_and_best_bid_ask();
    test_fifo_matching_and_sweep();
    test_market_order();
    test_cancel_and_modify();
    test_ioc();
    test_fok();
    test_post_only();
    test_self_trade_prevention();

    if (g_failures == 0) {
        std::cout << "All unit tests passed.\n";
        return EXIT_SUCCESS;
    }
    std::cerr << g_failures << " unit test assertion(s) failed.\n";
    return EXIT_FAILURE;
}
