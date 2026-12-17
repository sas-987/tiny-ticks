# tiny-ticks

![CI](https://github.com/sas-987/tiny-ticks/actions/workflows/ci.yml/badge.svg)

A high-performance, deterministic Limit Order Book and Matching Engine written in C++20. Implements price-time (FIFO) priority, multi-level matching, time-in-force conditions (GTC, IOC, FOK, Post-Only), Self-Trade Prevention (STP), and a CSV-driven CLI with golden regression testing.

---

## Architecture

The matching engine (`ob::OrderBook`) is designed for predictable cache-friendly performance, zero allocations on the hot path during steady state, and guaranteed pointer stability:

- **Price Level Index:** Price levels are indexed via ordered maps (`std::map<Price, Level, std::greater<Price>>` for bids and `std::less<Price>` for asks). Finding the best bid or ask is an $O(1)$ lookup at the map root/begin.
- **Intrusive Doubly Linked Lists:** Each price level maintains an intrusive FIFO queue of `OrderNode` pointers (`head` and `tail`). Appending an order and unlinking an order are strictly $O(1)$ operations with zero pointer allocation.
- **Fast Order Index:** An `std::unordered_map<OrderId, OrderNode*>` maps active order IDs to their intrusive list nodes, enabling $O(1)$ average-time cancellation and lookup without scanning price levels.
- **Preallocated Memory Pool:** Order nodes are owned inside a chunked pool (`std::deque<OrderNode> node_storage_`) paired with a recycled `std::vector<OrderNode*> free_list_`. When orders are canceled or filled, their nodes return to the free list, preventing heap fragmentation and preserving pointer validity.
- **Differential Reference Book (`SlowBook`):** A naive, independent implementation (`std::map<Price, std::deque<Order>>`) used exclusively in differential fuzz testing to verify behavioral equivalence.

---

## Complexity Table

| Operation | Best / Average | Worst Case | Notes |
|---|---|---|---|
| **Add Limit (Resting)** | $O(\log P)$ | $O(\log P)$ | Locate or insert price level ($P$ = unique price levels), $O(1)$ intrusive append & hash insert |
| **Add Limit (Crossing $M$ trades, $K$ levels)** | $O(K + M)$ | $O(K + M + \log P)$ | Sweeps $K$ levels and $M$ orders; $O(\log P)$ if an unfilled GTC remainder rests |
| **Add Market ($M$ trades, $K$ levels)** | $O(K + M)$ | $O(K + M)$ | Sweeps opposite book until filled or exhausted; remainder is canceled |
| **Cancel** | $O(1)$ | $O(\log P)$ | $O(1)$ hash lookup + $O(1)$ intrusive unlink; $O(\log P)$ only when erasing an empty price level |
| **Modify (Decrease Qty)** | $O(1)$ | $O(1)$ | Hash lookup + in-place reduction; preserves FIFO queue priority |
| **Modify (Increase Qty / Change Price)** | $O(1) + \text{Add}$ | $O(\log P) + \text{Add}$ | Unlinks from current level, loses priority, matches or rests at new price |
| **Best Bid / Best Ask** | $O(1)$ | $O(1)$ | Iterator peek at map begin |
| **Depth ($N$ levels)** | $O(N)$ | $O(N)$ | Linear traversal of top $N$ price levels |

---

## Rules & Rule Decisions

### Order Types & Time-in-Force
1. **Limit (GTC):** Matches against opposite eligible orders. Any unfilled remainder rests on the book at the specified price level.
2. **Immediate-or-Cancel (IOC):** Matches immediately against crossing resting liquidity. Any unfilled remainder is immediately canceled with reason `IOC_REMAINDER`.
3. **Fill-or-Kill (FOK):** Requires full execution against existing resting orders. A pre-flight simulation (`can_fill_fok`) walks the opposite book:
   - If available quantity $\ge$ order quantity (without self-trade conflicts), it is accepted and executed.
   - If unfillable, it is rejected immediately with `FOK_UNFILLABLE` without partial execution or side effects.
4. **Post-Only:** Guaranteed maker order. If its price would immediately cross the opposite spread, the order is rejected with `POST_ONLY_WOULD_CROSS`.
5. **Market:** Aggressive taker order that sweeps available opposite depth. Unfilled quantity is canceled with `MARKET_REMAINDER` and never rests on the book.

### Priority & Modifying Orders
- **Price-Time Priority:** Higher bids and lower asks match first. Within the same price level, earlier timestamps/sequence numbers have execution priority.
- **Execution Price:** Trades always execute at the resting maker's price.
- **Modify Priority:**
  - Reducing quantity (`new_qty <= remaining`) at the same price retains the order's position in the FIFO queue.
  - Increasing quantity or changing price unlinks the order and re-enters it as a new order, losing priority.
  - Modifying quantity to `0` cancels the order.

### Self-Trade Prevention (STP)
- Uses **Cancel-Newest (Taker-Cancel)**.
- If an incoming taker order encounters a resting maker with the same non-zero `account_id`, the taker's remaining quantity is immediately canceled with reason `STP`.
- The resting maker remains untouched on the book.
- For **FOK** orders, if a resting order with the same `account_id` is encountered during the pre-flight walk before satisfying total quantity, the order is deemed unfillable and rejected with `FOK_UNFILLABLE`.

### ID & Validation Rules
- **Duplicate IDs:** Active resting order IDs cannot be reused. Submitting an order with an ID currently in the book is rejected with `DUP_ID`. Once an order is fully filled or canceled, its ID is freed from the index.
- **Validation:** Price must be $> 0$ (for limit orders) and Quantity must be $> 0$. Otherwise, rejected with `BAD_PRICE` or `BAD_QTY`.

---

## Command-Line Interface (`ob_cli`)

The `ob_cli` tool processes an input CSV stream of order actions and prints deterministic event streams and optional book depth.

### CSV Input Format
```csv
op,id,account,side,type,tif,price,qty
add,1,1,S,limit,GTC,101,10
add,2,2,B,limit,GTC,103,4
modify,1,,,,,102,6
cancel,1,,,,,,
```

- First line must be the exact header: `op,id,account,side,type,tif,price,qty`.
- Lines starting with `#` and blank lines are ignored.
- All 7 commas must be present on every row. Unused columns for that op are left empty.

### Event Output Format
Every event produces exactly one deterministic line with a monotonically increasing global sequence number:
- `seq,ACCEPTED,id`
- `seq,REJECTED,id,reason`
  - Reason codes: `DUP_ID`, `BAD_QTY`, `BAD_PRICE`, `UNKNOWN_ID`, `POST_ONLY_WOULD_CROSS`, `FOK_UNFILLABLE`
- `seq,TRADE,maker_id,taker_id,price,qty`
- `seq,CANCELED,id,reason`
  - Reason codes: `USER`, `IOC_REMAINDER`, `MARKET_REMAINDER`, `STP`
- `seq,MODIFIED,id,price,qty`

### Depth Output (`--depth N`)
When `--depth N` is passed, the top $N$ levels are printed after all events:
```text
BID,price,qty
ASK,price,qty
```

---

## Verification & Testing

Every build is validated across multiple layers of testing:

1. **Unit Tests (`unit_tests`):** Targeted tests for core matching, multi-level sweeps, IOC, FOK, STP, post-only, and order modifications.
2. **Hand-Derived Golden Scenarios (`scenarios_test` & `tests/scenarios.md`):** 14 hand-calculated golden scenarios executed against both `OrderBook` and `SlowBook` to prevent shared rule misinterpretations.
3. **End-to-End CLI Golden Tests (`golden_s1` .. `golden_s14`):** Real CSV files in `tests/golden/sN.csv` processed by `ob_cli` and verified against hand-written `.expected` files using `tests/run_golden.cmake` via CTest.
4. **Differential Fuzzing (`fuzz_test`):** Randomized stress fuzzer comparing millions of chaotic operations against `SlowBook`, validating identical event streams, top-of-book, depth, and internal list/index invariants (`check_invariants()`).
5. **Sanitizers (ASan + UBSan + LSan):** Automated CI runs with AddressSanitizer and UndefinedBehaviorSanitizer to catch memory leaks, buffer overruns, use-after-free, and undefined behavior.

---

## Build & Run

### Normal Build (Debug / Release)
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

### Sanitizer Build (Linux/macOS)
```bash
cmake -B build-san -DCMAKE_BUILD_TYPE=Debug -DOB_SANITIZE=ON
cmake --build build-san -j
OB_FUZZ_OPS=200000 OB_FUZZ_SEEDS=5 \
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
ctest --test-dir build-san --output-on-failure
```

### CLI Usage Example
```bash
./build/ob_cli tests/golden/s1.csv --depth 5
```

---

## Limitations & Future Work

- **Single-Threaded:** Designed as a single-threaded deterministic matching core. Concurrent ingress queues, lock-free ring buffers, and thread-safe dispatching are targeted for Phase 2.
- **In-Memory Only:** No write-ahead log (WAL) or snapshot persistence is included in Phase 1.
- **Fixed-Point Tick Units:** Prices and quantities use integer ticks (`int64_t` price, `uint64_t` qty); floating-point math is strictly avoided to prevent precision loss.
