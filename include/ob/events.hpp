#pragma once

#include "ob/types.hpp"

#include <functional>
#include <variant>

namespace ob {

struct Accepted {
    OrderId id{0};
    SeqNo seq{0};

    bool operator==(const Accepted&) const = default;
};

struct Rejected {
    OrderId id{0};
    RejectReason reason{RejectReason::None};
    SeqNo seq{0};

    bool operator==(const Rejected&) const = default;
};

struct Trade {
    OrderId maker_id{0};
    OrderId taker_id{0};
    Price price{0};
    Qty qty{0};
    SeqNo seq{0};

    bool operator==(const Trade&) const = default;
};

struct Canceled {
    OrderId id{0};
    Qty remaining{0};
    SeqNo seq{0};
    CancelReason reason{CancelReason::User};

    bool operator==(const Canceled&) const = default;
};

struct Modified {
    OrderId id{0};
    Price price{0};
    Qty qty{0};
    SeqNo seq{0};

    bool operator==(const Modified&) const = default;
};

using Event = std::variant<Accepted, Rejected, Trade, Canceled, Modified>;
using EventCallback = std::function<void(const Event&)>;

}  // namespace ob
