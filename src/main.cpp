#include "ob/book.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

const char* reject_reason_str(ob::RejectReason reason) {
    switch (reason) {
        case ob::RejectReason::DuplicateOrderId:
            return "DUP_ID";
        case ob::RejectReason::InvalidQty:
            return "BAD_QTY";
        case ob::RejectReason::InvalidPrice:
            return "BAD_PRICE";
        case ob::RejectReason::OrderNotFound:
            return "UNKNOWN_ID";
        case ob::RejectReason::PostOnlyWouldCross:
            return "POST_ONLY_WOULD_CROSS";
        case ob::RejectReason::FokUnfillable:
            return "FOK_UNFILLABLE";
        default:
            return "REJECTED";
    }
}

const char* cancel_reason_str(ob::CancelReason reason) {
    switch (reason) {
        case ob::CancelReason::User:
            return "USER";
        case ob::CancelReason::IocRemainder:
            return "IOC_REMAINDER";
        case ob::CancelReason::MarketRemainder:
            return "MARKET_REMAINDER";
        case ob::CancelReason::Stp:
            return "STP";
        default:
            return "CANCELED";
    }
}

void print_event(const ob::Event& ev) {
    std::visit(
        [](auto&& e) {
            using T = std::decay_t<decltype(e)>;
            if constexpr (std::is_same_v<T, ob::Accepted>) {
                std::cout << e.seq << ",ACCEPTED," << e.id << "\n";
            } else if constexpr (std::is_same_v<T, ob::Rejected>) {
                std::cout << e.seq << ",REJECTED," << e.id << "," << reject_reason_str(e.reason) << "\n";
            } else if constexpr (std::is_same_v<T, ob::Trade>) {
                std::cout << e.seq << ",TRADE," << e.maker_id << "," << e.taker_id << "," << e.price << "," << e.qty << "\n";
            } else if constexpr (std::is_same_v<T, ob::Canceled>) {
                std::cout << e.seq << ",CANCELED," << e.id << "," << cancel_reason_str(e.reason) << "\n";
            } else if constexpr (std::is_same_v<T, ob::Modified>) {
                std::cout << e.seq << ",MODIFIED," << e.id << "," << e.price << "," << e.qty << "\n";
            }
        },
        ev);
}

std::vector<std::string> split_csv_line(const std::string& line) {
    std::vector<std::string> tokens;
    std::stringstream ss(line);
    std::string token;
    while (std::getline(ss, token, ',')) {
        tokens.push_back(token);
    }
    if (!line.empty() && line.back() == ',') {
        tokens.push_back("");
    }
    return tokens;
}

bool parse_uint64(const std::string& s, std::uint64_t& val) {
    if (s.empty()) return false;
    char* end = nullptr;
    val = std::strtoull(s.c_str(), &end, 10);
    return end != nullptr && *end == '\0';
}

bool parse_int64(const std::string& s, std::int64_t& val) {
    if (s.empty()) return false;
    char* end = nullptr;
    val = std::strtoll(s.c_str(), &end, 10);
    return end != nullptr && *end == '\0';
}

[[noreturn]] void error_exit(std::size_t line_num, const std::string& msg) {
    std::cerr << "line " << line_num << ": " << msg << "\n";
    std::exit(EXIT_FAILURE);
}

}  // namespace

int main(int argc, char* argv[]) {
    std::size_t depth_n = 0;
    std::string input_filename;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--depth") {
            if (i + 1 < argc) {
                depth_n = std::strtoul(argv[++i], nullptr, 10);
            } else {
                std::cerr << "Error: --depth requires a number\n";
                return EXIT_FAILURE;
            }
        } else if (input_filename.empty()) {
            input_filename = arg;
        } else {
            std::cerr << "Error: unexpected argument " << arg << "\n";
            return EXIT_FAILURE;
        }
    }

    std::istream* input_stream = &std::cin;
    std::ifstream file_stream;

    if (!input_filename.empty()) {
        file_stream.open(input_filename);
        if (!file_stream.is_open()) {
            std::cerr << "Error: cannot open file " << input_filename << "\n";
            return EXIT_FAILURE;
        }
        input_stream = &file_stream;
    }

    ob::OrderBook book([](const ob::Event& ev) { print_event(ev); });

    std::string line;
    std::size_t line_num = 0;
    bool header_parsed = false;

    while (std::getline(*input_stream, line)) {
        ++line_num;
        // Strip trailing CR if present (handles CRLF input on Linux/Windows)
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }

        // Ignore empty lines and comment lines starting with #
        if (line.empty() || line[0] == '#') {
            continue;
        }

        if (!header_parsed) {
            header_parsed = true;
            if (line != "op,id,account,side,type,tif,price,qty") {
                error_exit(line_num, "invalid header line");
            }
            continue;
        }

        auto tokens = split_csv_line(line);
        if (tokens.size() != 8) {
            error_exit(line_num, "expected 8 CSV columns");
        }

        const std::string& op = tokens[0];
        const std::string& id_str = tokens[1];
        const std::string& acct_str = tokens[2];
        const std::string& side_str = tokens[3];
        const std::string& type_str = tokens[4];
        const std::string& tif_str = tokens[5];
        const std::string& px_str = tokens[6];
        const std::string& qty_str = tokens[7];

        ob::OrderId id = 0;
        if (!parse_uint64(id_str, id)) {
            error_exit(line_num, "invalid order ID");
        }

        if (op == "add") {
            ob::AccountId acct = 0;
            if (!parse_uint64(acct_str, acct)) {
                error_exit(line_num, "invalid account ID");
            }

            ob::Side side;
            if (side_str == "B") {
                side = ob::Side::Buy;
            } else if (side_str == "S") {
                side = ob::Side::Sell;
            } else {
                error_exit(line_num, "invalid side (must be B or S)");
            }

            ob::Qty qty = 0;
            if (!parse_uint64(qty_str, qty)) {
                error_exit(line_num, "invalid qty");
            }

            if (type_str == "limit") {
                ob::Price px = 0;
                if (!parse_int64(px_str, px)) {
                    error_exit(line_num, "invalid price for limit order");
                }

                ob::TimeInForce tif = ob::TimeInForce::GTC;
                bool post_only = false;

                if (tif_str == "GTC") {
                    tif = ob::TimeInForce::GTC;
                } else if (tif_str == "IOC") {
                    tif = ob::TimeInForce::IOC;
                } else if (tif_str == "FOK") {
                    tif = ob::TimeInForce::FOK;
                } else if (tif_str == "POST") {
                    tif = ob::TimeInForce::GTC;
                    post_only = true;
                } else {
                    error_exit(line_num, "invalid TIF (must be GTC, IOC, FOK, or POST)");
                }

                book.add_limit(id, side, px, qty, tif, post_only, acct);
            } else if (type_str == "market") {
                book.add_market(id, side, qty, acct);
            } else {
                error_exit(line_num, "invalid order type (must be limit or market)");
            }
        } else if (op == "cancel") {
            book.cancel(id);
        } else if (op == "modify") {
            ob::Price px = 0;
            if (!parse_int64(px_str, px)) {
                error_exit(line_num, "invalid price for modify");
            }
            ob::Qty qty = 0;
            if (!parse_uint64(qty_str, qty)) {
                error_exit(line_num, "invalid qty for modify");
            }
            book.modify(id, px, qty);
        } else {
            error_exit(line_num, "invalid op (must be add, cancel, or modify)");
        }
    }

    if (depth_n > 0) {
        auto d = book.depth(depth_n);
        for (const auto& level : d.bids) {
            std::cout << "BID," << level.price << "," << level.total_qty << "\n";
        }
        for (const auto& level : d.asks) {
            std::cout << "ASK," << level.price << "," << level.total_qty << "\n";
        }
    }

    return EXIT_SUCCESS;
}
