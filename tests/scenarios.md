# Hand-Derived Golden Scenarios

Each scenario below is derived by hand from the matching-engine rules before running code, then verified against both `ob::OrderBook` and `ob::ref::SlowBook` in `tests/scenarios_test.cpp`.

Sequence numbers (`seq`) start at `1` for each fresh book and increment by `1` for every emitted event (`Accepted`, `Rejected`, `Trade`, `Canceled`, `Modified`).

---

### Scenario 1: Resting Limit Orders & Price Priority
- **Actions:**
  1. `add_limit(1, Buy, 100, 10)`
  2. `add_limit(2, Buy, 102, 5)`
  3. `add_limit(3, Sell, 105, 8)`
  4. `add_limit(4, Sell, 104, 4)`
- **Expected Events:**
  1. `Accepted{id=1, seq=1}`
  2. `Accepted{id=2, seq=2}`
  3. `Accepted{id=3, seq=3}`
  4. `Accepted{id=4, seq=4}`
- **Final Book State:**
  - `best_bid`: `102`, `best_ask`: `104`, `order_count`: `4`
  - `bids`: `[{102, 5, 1}, {100, 10, 1}]`
  - `asks`: `[{104, 4, 1}, {105, 8, 1}]`

---

### Scenario 2: FIFO Time Priority at Same Price Level
- **Actions:**
  1. `add_limit(1, Sell, 100, 5)`
  2. `add_limit(2, Sell, 100, 5)`
  3. `add_limit(3, Buy, 100, 7)`
- **Expected Events:**
  1. `Accepted{id=1, seq=1}`
  2. `Accepted{id=2, seq=2}`
  3. `Accepted{id=3, seq=3}`
  4. `Trade{maker=1, taker=3, price=100, qty=5, seq=4}` (oldest maker fills first)
  5. `Trade{maker=2, taker=3, price=100, qty=2, seq=5}`
- **Final Book State:**
  - `best_bid`: `none`, `best_ask`: `100`, `order_count`: `1`
  - `bids`: `[]`, `asks`: `[{100, 3, 1}]` (order 2 remains with qty 3)

---

### Scenario 3: Partial Fill & Resting Remainder (GTC)
- **Actions:**
  1. `add_limit(1, Sell, 100, 4)`
  2. `add_limit(2, Buy, 101, 10, GTC)`
- **Expected Events:**
  1. `Accepted{id=1, seq=1}`
  2. `Accepted{id=2, seq=2}`
  3. `Trade{maker=1, taker=2, price=100, qty=4, seq=3}` (executes at maker's resting price 100)
- **Final Book State:**
  - `best_bid`: `101`, `best_ask`: `none`, `order_count`: `1`
  - `bids`: `[{101, 6, 1}]`, `asks`: `[]`

---

### Scenario 4: Multi-Level Sweep
- **Actions:**
  1. `add_limit(1, Sell, 100, 3)`
  2. `add_limit(2, Sell, 101, 4)`
  3. `add_limit(3, Sell, 103, 5)`
  4. `add_limit(4, Buy, 102, 10)`
- **Expected Events:**
  1. `Accepted{id=1, seq=1}`
  2. `Accepted{id=2, seq=2}`
  3. `Accepted{id=3, seq=3}`
  4. `Accepted{id=4, seq=4}`
  5. `Trade{maker=1, taker=4, price=100, qty=3, seq=5}`
  6. `Trade{maker=2, taker=4, price=101, qty=4, seq=6}`
  (Stops before 103 since 102 < 103; remaining 3 rests at 102)
- **Final Book State:**
  - `best_bid`: `102`, `best_ask`: `103`, `order_count`: `2`
  - `bids`: `[{102, 3, 1}]`, `asks`: `[{103, 5, 1}]`

---

### Scenario 5: Market Order Full Fill
- **Actions:**
  1. `add_limit(1, Buy, 100, 4)`
  2. `add_limit(2, Buy, 99, 6)`
  3. `add_market(3, Sell, 8)`
- **Expected Events:**
  1. `Accepted{id=1, seq=1}`
  2. `Accepted{id=2, seq=2}`
  3. `Accepted{id=3, seq=3}`
  4. `Trade{maker=1, taker=3, price=100, qty=4, seq=4}`
  5. `Trade{maker=2, taker=3, price=99, qty=4, seq=5}`
- **Final Book State:**
  - `best_bid`: `99`, `best_ask`: `none`, `order_count`: `1`
  - `bids`: `[{99, 2, 1}]`, `asks`: `[]`

---

### Scenario 6: Market Order with Unfilled Remainder
- **Actions:**
  1. `add_limit(1, Sell, 100, 3)`
  2. `add_market(2, Buy, 5)`
- **Expected Events:**
  1. `Accepted{id=1, seq=1}`
  2. `Accepted{id=2, seq=2}`
  3. `Trade{maker=1, taker=2, price=100, qty=3, seq=3}`
  4. `Canceled{id=2, remaining=2, seq=4}` (unfilled market remainder is canceled, never rests)
- **Final Book State:**
  - `best_bid`: `none`, `best_ask`: `none`, `order_count`: `0`
  - `bids`: `[]`, `asks`: `[]`

---

### Scenario 7: Cancel Resting Order & Cancel Unknown Order
- **Actions:**
  1. `add_limit(1, Buy, 100, 5)`
  2. `cancel(1)`
  3. `cancel(999)`
- **Expected Events:**
  1. `Accepted{id=1, seq=1}`
  2. `Canceled{id=1, remaining=5, seq=2}`
  3. `Rejected{id=999, reason=OrderNotFound, seq=3}`
- **Final Book State:**
  - `best_bid`: `none`, `best_ask`: `none`, `order_count`: `0`
  - `bids`: `[]`, `asks`: `[]`

---

### Scenario 8: Modify Qty Down at Same Price (Keeps FIFO Priority)
- **Actions:**
  1. `add_limit(1, Buy, 100, 10)`
  2. `add_limit(2, Buy, 100, 10)`
  3. `modify(1, 100, 4)` (reduce qty -> keeps front-of-queue priority)
  4. `add_limit(3, Sell, 100, 6)`
- **Expected Events:**
  1. `Accepted{id=1, seq=1}`
  2. `Accepted{id=2, seq=2}`
  3. `Modified{id=1, price=100, qty=4, seq=3}`
  4. `Accepted{id=3, seq=4}`
  5. `Trade{maker=1, taker=3, price=100, qty=4, seq=5}` (order 1 still fills first)
  6. `Trade{maker=2, taker=3, price=100, qty=2, seq=6}`
- **Final Book State:**
  - `best_bid`: `100`, `best_ask`: `none`, `order_count`: `1`
  - `bids`: `[{100, 8, 1}]`, `asks`: `[]`

---

### Scenario 9: Modify Qty Up at Same Price (Loses FIFO Priority)
- **Actions:**
  1. `add_limit(1, Buy, 100, 5)`
  2. `add_limit(2, Buy, 100, 5)`
  3. `modify(1, 100, 8)` (increase qty -> moves to back of queue)
  4. `add_limit(3, Sell, 100, 5)`
- **Expected Events:**
  1. `Accepted{id=1, seq=1}`
  2. `Accepted{id=2, seq=2}`
  3. `Modified{id=1, price=100, qty=8, seq=3}`
  4. `Accepted{id=3, seq=4}`
  5. `Trade{maker=2, taker=3, price=100, qty=5, seq=5}` (order 2 now fills first)
- **Final Book State:**
  - `best_bid`: `100`, `best_ask`: `none`, `order_count`: `1`
  - `bids`: `[{100, 8, 1}]`, `asks`: `[]`

---

### Scenario 10: Modify Price Crossing the Spread
- **Actions:**
  1. `add_limit(1, Sell, 102, 4)`
  2. `add_limit(2, Buy, 100, 6)`
  3. `modify(2, 102, 6)` (new price crosses ask 102 -> acts as taker then rests remainder)
- **Expected Events:**
  1. `Accepted{id=1, seq=1}`
  2. `Accepted{id=2, seq=2}`
  3. `Modified{id=2, price=102, qty=6, seq=3}`
  4. `Trade{maker=1, taker=2, price=102, qty=4, seq=4}`
- **Final Book State:**
  - `best_bid`: `102`, `best_ask`: `none`, `order_count`: `1`
  - `bids`: `[{102, 2, 1}]`, `asks`: `[]`

---

### Scenario 11: IOC Partial Fill & Cancel Remainder
- **Actions:**
  1. `add_limit(1, Sell, 100, 4)`
  2. `add_limit(2, Sell, 102, 5)`
  3. `add_limit(3, Buy, 100, 10, IOC)`
- **Expected Events:**
  1. `Accepted{id=1, seq=1}`
  2. `Accepted{id=2, seq=2}`
  3. `Accepted{id=3, seq=3}`
  4. `Trade{maker=1, taker=3, price=100, qty=4, seq=4}`
  5. `Canceled{id=3, remaining=6, seq=5}`
- **Final Book State:**
  - `best_bid`: `none`, `best_ask`: `102`, `order_count`: `1`
  - `bids`: `[]`, `asks`: `[{102, 5, 1}]`

---

### Scenario 12: FOK Unfillable vs FOK Fillable
- **Actions:**
  1. `add_limit(1, Sell, 100, 4)`
  2. `add_limit(2, Sell, 102, 10)`
  3. `add_limit(3, Buy, 101, 6, FOK)` (only 4 available <= 101 -> rejected with 0 trades)
  4. `add_limit(4, Buy, 102, 6, FOK)` (4 + 10 >= 6 -> accepted and filled)
- **Expected Events:**
  1. `Accepted{id=1, seq=1}`
  2. `Accepted{id=2, seq=2}`
  3. `Rejected{id=3, reason=FokUnfillable, seq=3}`
  4. `Accepted{id=4, seq=4}`
  5. `Trade{maker=1, taker=4, price=100, qty=4, seq=5}`
  6. `Trade{maker=2, taker=4, price=102, qty=2, seq=6}`
- **Final Book State:**
  - `best_bid`: `none`, `best_ask`: `102`, `order_count`: `1`
  - `bids`: `[]`, `asks`: `[{102, 8, 1}]`

---

### Scenario 13: Post-Only Accepted vs Rejected
- **Actions:**
  1. `add_limit(1, Sell, 100, 5)`
  2. `add_limit(2, Buy, 100, 5, GTC, post_only=true)` (would cross -> rejected)
  3. `add_limit(3, Buy, 99, 5, GTC, post_only=true)` (does not cross -> accepted and rests)
- **Expected Events:**
  1. `Accepted{id=1, seq=1}`
  2. `Rejected{id=2, reason=PostOnlyWouldCross, seq=2}`
  3. `Accepted{id=3, seq=3}`
- **Final Book State:**
  - `best_bid`: `99`, `best_ask`: `100`, `order_count`: `2`
  - `bids`: `[{99, 5, 1}]`, `asks`: `[{100, 5, 1}]`

---

### Scenario 14: Self-Trade Prevention (STP), FOK+STP, & Duplicate/Invalid IDs
- **Actions:**
  1. `add_limit(1, Sell, 100, 4, GTC, false, account=42)`
  2. `add_limit(2, Sell, 100, 5, GTC, false, account=99)`
  3. `add_limit(1, Buy, 99, 1)` (duplicate resting ID -> rejected)
  4. `add_limit(9, Buy, 0, 1)` (invalid price -> rejected)
  5. `add_limit(10, Buy, 99, 0)` (invalid qty -> rejected)
  6. `add_limit(3, Buy, 100, 8, FOK, false, account=99)` (hits own order 2 before reaching 8 -> rejected as `FokUnfillable`)
  7. `add_limit(4, Buy, 100, 10, GTC, false, account=99)` (fills 4 vs acct 42, then hits acct 99 -> taker canceled with remaining 6)
- **Expected Events:**
  1. `Accepted{id=1, seq=1}`
  2. `Accepted{id=2, seq=2}`
  3. `Rejected{id=1, reason=DuplicateOrderId, seq=3}`
  4. `Rejected{id=9, reason=InvalidPrice, seq=4}`
  5. `Rejected{id=10, reason=InvalidQty, seq=5}`
  6. `Rejected{id=3, reason=FokUnfillable, seq=6}`
  7. `Accepted{id=4, seq=7}`
  8. `Trade{maker=1, taker=4, price=100, qty=4, seq=8}`
  9. `Canceled{id=4, remaining=6, seq=9}`
- **Final Book State:**
  - `best_bid`: `none`, `best_ask`: `100`, `order_count`: `1`
  - `bids`: `[]`, `asks`: `[{100, 5, 1}]` (order 2 untouched)
