#pragma once

#include "ob/types.hpp"

namespace ob {

struct Order {
    OrderId id{0};
    AccountId account_id{0};
    Side side{Side::Buy};
    Price price{0};
    Qty qty{0};
    Qty remaining{0};
    Timestamp timestamp{0};
    SeqNo seq{0};
};

}  // namespace ob
