#pragma once

#include <cstdint>
#include <vector>

namespace ob {

using Price = std::int64_t;  // Price in ticks (never floating point)
using Qty = std::uint64_t;
using OrderId = std::uint64_t;
using AccountId = std::uint64_t;
using Timestamp = std::uint64_t;
using SeqNo = std::uint64_t;

enum class Side : std::uint8_t {
    Buy,
    Sell,
};

enum class TimeInForce : std::uint8_t {
    GTC,
    IOC,
    FOK,
};

enum class RejectReason : std::uint8_t {
    None,
    InvalidPrice,
    InvalidQty,
    DuplicateOrderId,
    OrderNotFound,
    FokUnfillable,
    PostOnlyWouldCross,
};

enum class CancelReason : std::uint8_t {
    User,
    IocRemainder,
    MarketRemainder,
    Stp,
};

struct LevelSummary {
    Price price{0};
    Qty total_qty{0};
    std::size_t order_count{0};

    bool operator==(const LevelSummary&) const = default;
};

struct BookDepth {
    std::vector<LevelSummary> bids;
    std::vector<LevelSummary> asks;

    bool operator==(const BookDepth&) const = default;
};

}  // namespace ob
