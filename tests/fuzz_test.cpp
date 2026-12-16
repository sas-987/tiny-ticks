#include "ob/book.hpp"
#include "slow_book.hpp"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <random>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

#if defined(OB_SANITIZED) || defined(__SANITIZE_ADDRESS__)
constexpr bool kIsSanitizerBuild = true;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(undefined_behavior_sanitizer)
constexpr bool kIsSanitizerBuild = true;
#else
constexpr bool kIsSanitizerBuild = false;
#endif
#else
constexpr bool kIsSanitizerBuild = false;
#endif

static long env_or(const char* name, long def) {
    const char* v = std::getenv(name);
    return v ? std::strtol(v, nullptr, 10) : def;
}

constexpr ob::Price kMidPrice = 100;

struct FuzzStats {
    std::uint64_t trades{0};
    std::uint64_t partial_fills{0};
    std::uint64_t multi_level_sweeps{0};
    std::uint64_t stp_triggers{0};
    std::uint64_t fok_rejects{0};
    std::uint64_t fok_fills{0};
    std::uint64_t post_only_rejects{0};
    std::uint64_t modify_kept_priority{0};
    std::uint64_t modify_lost_priority{0};
    std::uint64_t cancel_unknown{0};
};

bool run_seed(std::uint64_t seed, std::uint64_t ops_per_seed, FuzzStats& stats) {
    std::vector<ob::Event> fast_events;
    std::vector<ob::Event> slow_events;
    fast_events.reserve(16);
    slow_events.reserve(16);

    ob::OrderBook fast([&](const ob::Event& ev) { fast_events.push_back(ev); });
    ob::ref::SlowBook slow([&](const ob::Event& ev) { slow_events.push_back(ev); });

    std::mt19937_64 rng(seed);
    std::uniform_int_distribution<int> op_dist(0, 99);
    std::uniform_int_distribution<int> side_dist(0, 1);
    std::uniform_int_distribution<int> tif_dist(0, 99);
    std::uniform_int_distribution<int> post_dist(0, 9);
    std::uniform_int_distribution<ob::AccountId> acct_dist(1, 4);
    std::uniform_int_distribution<int> band_dist(0, 9);
    std::uniform_int_distribution<ob::Price> core_offset(-4, 4);
    std::uniform_int_distribution<ob::Price> wide_offset(-10, 10);
    std::uniform_int_distribution<ob::Qty> qty_dist(1, 20);
    std::uniform_int_distribution<int> mod_kind_dist(0, 2);

    auto pick_price = [&]() -> ob::Price {
        return kMidPrice + ((band_dist(rng) < 8) ? core_offset(rng) : wide_offset(rng));
    };

    ob::OrderId next_id = 1;
    std::vector<ob::OrderId> ids;
    ids.reserve(4096);
    std::unordered_map<ob::OrderId, std::tuple<ob::Side, ob::Price, ob::Qty>> resting;

    for (std::uint64_t step = 0; step < ops_per_seed; ++step) {
        fast_events.clear();
        slow_events.clear();

        const int op = op_dist(rng);
        ob::Side op_side = ob::Side::Buy;
        ob::Price op_price = 0;
        ob::Qty op_qty = 0;
        ob::TimeInForce op_tif = ob::TimeInForce::GTC;
        bool is_market = false;
        bool is_cancel = false;
        std::optional<std::tuple<ob::Side, ob::Price, ob::Qty>> mod_before;

        if (op < 45 || ids.empty()) {
            const ob::OrderId id = next_id++;
            op_side = (side_dist(rng) == 0) ? ob::Side::Buy : ob::Side::Sell;
            op_price = pick_price();
            op_qty = qty_dist(rng);
            const ob::AccountId acct = acct_dist(rng);

            const int t = tif_dist(rng);
            if (t >= 60 && t < 80) {
                op_tif = ob::TimeInForce::IOC;
            } else if (t >= 80) {
                op_tif = ob::TimeInForce::FOK;
            }
            const bool post_only = (post_dist(rng) == 0);

            fast.add_limit(id, op_side, op_price, op_qty, op_tif, post_only, acct, step);
            slow.add_limit(id, op_side, op_price, op_qty, op_tif, post_only, acct, step);

            if (fast.has_order(id)) {
                ids.push_back(id);
                resting[id] = {op_side, op_price, 0};
            }
        } else if (op < 55) {
            is_market = true;
            const ob::OrderId id = next_id++;
            op_side = (side_dist(rng) == 0) ? ob::Side::Buy : ob::Side::Sell;
            op_qty = qty_dist(rng);
            const ob::AccountId acct = acct_dist(rng);

            fast.add_market(id, op_side, op_qty, acct, step);
            slow.add_market(id, op_side, op_qty, acct, step);
        } else if (op < 85) {
            is_cancel = true;
            ob::OrderId id = 0;
            if (op < 82 && !ids.empty()) {
                std::uniform_int_distribution<std::size_t> idx_dist(0, ids.size() - 1);
                const std::size_t idx = idx_dist(rng);
                id = ids[idx];
                ids[idx] = ids.back();
                ids.pop_back();
            } else {
                id = next_id + 100000;
            }
            fast.cancel(id);
            slow.cancel(id);
        } else {
            std::uniform_int_distribution<std::size_t> idx_dist(0, ids.size() - 1);
            const ob::OrderId id = (op == 99) ? (next_id + 100000) : ids[idx_dist(rng)];
            if (auto it = resting.find(id); it != resting.end()) {
                mod_before = it->second;
                op_side = std::get<0>(*mod_before);
            }
            const int kind = mod_kind_dist(rng);
            op_price = pick_price();
            op_qty = qty_dist(rng);
            if (kind == 0) {
                op_qty = std::uniform_int_distribution<ob::Qty>(1, 5)(rng);
            } else if (kind == 1) {
                op_qty = std::uniform_int_distribution<ob::Qty>(15, 30)(rng);
            }

            fast.modify(id, op_price, op_qty);
            slow.modify(id, op_price, op_qty);
        }

        if constexpr (kIsSanitizerBuild) {
            if (step % 100 == 0) {
                fast.check_invariants();
            }
        } else {
            fast.check_invariants();
        }

        if (fast_events != slow_events) {
            std::cerr << "FAIL seed=" << seed << " step=" << step
                      << ": event stream mismatch (fast=" << fast_events.size()
                      << ", slow=" << slow_events.size() << ")\n";
            return false;
        }
        if (fast.best_bid() != slow.best_bid() || fast.best_ask() != slow.best_ask()) {
            std::cerr << "FAIL seed=" << seed << " step=" << step
                      << ": best bid/ask mismatch\n";
            return false;
        }
        if (fast.depth(20) != slow.depth(20)) {
            std::cerr << "FAIL seed=" << seed << " step=" << step
                      << ": depth mismatch\n";
            return false;
        }
        if (fast.order_count() != slow.order_count()) {
            std::cerr << "FAIL seed=" << seed << " step=" << step
                      << ": order_count mismatch\n";
            return false;
        }

        // Update stats and resting map from fast_events
        ob::Qty traded_this_op = 0;
        ob::Price first_trade_px = 0;
        bool has_trade = false;
        bool multi_level = false;
        bool accepted = false;
        bool saw_canceled = false;

        for (const auto& ev : fast_events) {
            if (std::holds_alternative<ob::Accepted>(ev)) {
                accepted = true;
            } else if (const auto* rej = std::get_if<ob::Rejected>(&ev)) {
                if (rej->reason == ob::RejectReason::FokUnfillable) {
                    ++stats.fok_rejects;
                } else if (rej->reason == ob::RejectReason::PostOnlyWouldCross) {
                    ++stats.post_only_rejects;
                } else if (rej->reason == ob::RejectReason::OrderNotFound && is_cancel) {
                    ++stats.cancel_unknown;
                }
            } else if (const auto* tr = std::get_if<ob::Trade>(&ev)) {
                ++stats.trades;
                traded_this_op += tr->qty;
                if (!has_trade) {
                    has_trade = true;
                    first_trade_px = tr->price;
                } else if (tr->price != first_trade_px) {
                    multi_level = true;
                }
                if (auto it = resting.find(tr->maker_id); it != resting.end()) {
                    std::get<2>(it->second) -= tr->qty;
                    if (std::get<2>(it->second) == 0) {
                        resting.erase(it);
                    } else {
                        ++stats.partial_fills;
                    }
                }
            } else if (const auto* cxl = std::get_if<ob::Canceled>(&ev)) {
                saw_canceled = true;
                resting.erase(cxl->id);
            } else if (const auto* mod = std::get_if<ob::Modified>(&ev)) {
                if (mod_before.has_value()) {
                    const auto [_, old_px, old_rem] = *mod_before;
                    if (mod->price == old_px && mod->qty <= old_rem) {
                        ++stats.modify_kept_priority;
                    } else {
                        ++stats.modify_lost_priority;
                    }
                }
                if (fast.has_order(mod->id)) {
                    resting[mod->id] = {op_side, mod->price, mod->qty};
                } else {
                    resting.erase(mod->id);
                }
            }
        }

        // Record initial resting qty for newly accepted GTC orders
        for (const auto& ev : fast_events) {
            if (const auto* acc = std::get_if<ob::Accepted>(&ev)) {
                if (fast.has_order(acc->id)) {
                    resting[acc->id] = {op_side, op_price, op_qty - traded_this_op};
                }
            } else if (const auto* mod = std::get_if<ob::Modified>(&ev)) {
                if (fast.has_order(mod->id)) {
                    std::get<2>(resting[mod->id]) = mod->qty - traded_this_op;
                }
            }
        }

        if (multi_level) {
            ++stats.multi_level_sweeps;
        }
        if (traded_this_op > 0 && traded_this_op < op_qty) {
            ++stats.partial_fills;
        }
        if (op_tif == ob::TimeInForce::FOK && accepted && has_trade) {
            ++stats.fok_fills;
        }
        if (saw_canceled && !is_cancel) {
            const bool opp_crosses = is_market
                ? (op_side == ob::Side::Buy ? fast.best_ask().has_value() : fast.best_bid().has_value())
                : (op_side == ob::Side::Buy
                       ? (fast.best_ask().has_value() && op_price >= *fast.best_ask())
                       : (fast.best_bid().has_value() && op_price <= *fast.best_bid()));
            if (opp_crosses) {
                ++stats.stp_triggers;
            }
        }
    }

    return true;
}

}  // namespace

int main() {
    const long ops   = env_or("OB_FUZZ_OPS",   1'000'000);
    const long seeds = env_or("OB_FUZZ_SEEDS", 20);
    const auto num_seeds = static_cast<std::uint64_t>(seeds > 0 ? seeds : 1);
    const auto ops_per_seed = static_cast<std::uint64_t>(ops > 0 ? ops : 1);

    const auto start = std::chrono::steady_clock::now();
    FuzzStats stats;

    for (std::uint64_t seed = 1; seed <= num_seeds; ++seed) {
        if (!run_seed(seed, ops_per_seed, stats)) {
            return EXIT_FAILURE;
        }
        std::cout << "Seed " << seed << "/" << num_seeds
                  << " passed (" << ops_per_seed << " ops)." << std::endl;
    }

    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();

    std::cout << "\nAll " << num_seeds << " seeds passed ("
              << (num_seeds * ops_per_seed) << " total ops in " << elapsed_ms << " ms).\n"
              << "Coverage counters:\n"
              << "  trades:               " << stats.trades << "\n"
              << "  partial_fills:        " << stats.partial_fills << "\n"
              << "  multi_level_sweeps:   " << stats.multi_level_sweeps << "\n"
              << "  stp_triggers:         " << stats.stp_triggers << "\n"
              << "  fok_rejects:          " << stats.fok_rejects << "\n"
              << "  fok_fills:            " << stats.fok_fills << "\n"
              << "  post_only_rejects:    " << stats.post_only_rejects << "\n"
              << "  modify_kept_priority: " << stats.modify_kept_priority << "\n"
              << "  modify_lost_priority: " << stats.modify_lost_priority << "\n"
              << "  cancel_unknown:       " << stats.cancel_unknown << "\n";
    return EXIT_SUCCESS;
}
