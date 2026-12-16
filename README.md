# tiny-ticks

![CI](https://github.com/sas-987/tiny-ticks/actions/workflows/ci.yml/badge.svg)

Limit order book and matching engine in C++20. Price-time priority,
limit/market/IOC/FOK/post-only orders, self-trade prevention.

## Build & Test

### Release / Debug
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

### Sanitizers (ASan + UBSan + LSan on Linux/macOS)
```bash
cmake -B build-san -DCMAKE_BUILD_TYPE=Debug -DOB_SANITIZE=ON
cmake --build build-san -j
OB_FUZZ_OPS=200000 OB_FUZZ_SEEDS=5 \
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
ctest --test-dir build-san --output-on-failure
```

## Rule Decisions

- **Market-order remainder reporting:** Market orders emit `Accepted`, any `Trade` events as they sweep the opposite side, and then `Canceled{id, remaining, seq}` for any unfilled remainder. Unfilled market quantity never rests on the book.
- **Duplicate Order IDs:** An active resting order ID cannot be reused; submitting `add_limit` or `add_market` with an ID currently in the book emits `Rejected{id, RejectReason::DuplicateOrderId, seq}` before any matching occurs. Once an order is completely filled or canceled, its ID is removed from the active index.
- **FOK with Self-Trade Prevention (STP):** FOK orders pre-check fillability (`can_fill_fok`). If the walk encounters a resting order with the same non-zero `account_id` before accumulating `qty`, the FOK check returns `false` and the order is rejected with `Rejected{id, RejectReason::FokUnfillable, seq}` and zero trades.
- **STP (cancel-newest / taker-cancel):** During matching, if a non-zero `account_id` matches a resting maker's `account_id`, the incoming taker's remaining quantity is canceled (`Canceled{taker_id, remaining, seq}`) and the resting maker remains untouched.
- **Modify priority:** Reducing `qty` at the same `price` preserves FIFO queue priority. Increasing `qty` or changing `price` removes the order and re-enters it (losing priority and matching immediately if the new price crosses). Modifying `new_qty == 0` cancels the order.
- **Post-Only:** Checked against the opposite best price before matching; if it would cross, the order is rejected with `PostOnlyWouldCross`.

## Tests
- `unit_tests` (`tests/unit_tests.cpp`): Targeted unit tests for matching, IOC, FOK, post-only, modify, and STP.
- `scenarios_test` (`tests/scenarios_test.cpp` & `tests/scenarios.md`): 14 hand-derived golden scenarios verified against both `OrderBook` and `SlowBook`.
- `fuzz_test` (`tests/fuzz_test.cpp`): Differential fuzzer comparing `OrderBook` vs `SlowBook` + invariant checks (`OB_FUZZ_OPS`, `OB_FUZZ_SEEDS`).