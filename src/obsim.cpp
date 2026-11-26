// obsim: `bench` compares the flat book with a textbook std::map book; `trace` writes the replay-page JSON.
#include "order_book.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <list>
#include <map>
#include <new>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>
using namespace ob;

static long g_allocs = 0;
void* operator new(size_t n) { ++g_allocs; void* p = std::malloc(n ? n : 1); if (!p) throw std::bad_alloc(); return p; }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

// ---- the textbook design: std::map of price -> std::list of orders, plus a hash map id -> list node ----
struct NaiveBook {
    struct O { uint32_t id, qty; };
    std::map<uint32_t, std::list<O>> bids, asks;
    struct Loc { Side side; uint32_t price; std::list<O>::iterator it; };
    std::unordered_map<uint32_t, Loc> idx;
    template <class S> void add(uint32_t id, Side side, uint32_t price, uint32_t qty, S&& sink) {
        if (idx.count(id) || qty == 0) return;
        if (side == Side::Buy) {
            while (qty && !asks.empty() && asks.begin()->first <= price) match(asks, asks.begin(), id, qty, sink);
            if (qty) rest(bids, id, side, price, qty);
        } else {
            while (qty && !bids.empty() && std::prev(bids.end())->first >= price) match(bids, std::prev(bids.end()), id, qty, sink);
            if (qty) rest(asks, id, side, price, qty);
        }
    }
    void cancel(uint32_t id) {
        auto f = idx.find(id); if (f == idx.end()) return;
        auto& m = f->second.side == Side::Buy ? bids : asks;
        auto lv = m.find(f->second.price);
        lv->second.erase(f->second.it);
        if (lv->second.empty()) m.erase(lv);
        idx.erase(f);
    }
    template <class S> void replace(uint32_t id, uint32_t price, uint32_t qty, S&& sink) {
        auto f = idx.find(id); if (f == idx.end()) return;
        Side s = f->second.side; cancel(id); add(id, s, price, qty, sink);
    }
private:
    template <class M, class S> void match(M& m, typename M::iterator lv, uint32_t taker, uint32_t& qty, S& sink) {
        auto& q = lv->second;
        while (qty && !q.empty()) {
            uint32_t f = std::min(qty, q.front().qty);
            sink(Trade{q.front().id, taker, lv->first, f});
            qty -= f; q.front().qty -= f;
            if (!q.front().qty) { idx.erase(q.front().id); q.pop_front(); }
        }
        if (q.empty()) m.erase(lv);
    }
    template <class M> void rest(M& m, uint32_t id, Side side, uint32_t price, uint32_t qty) {
        auto& q = m[price]; q.push_back({id, qty});
        idx[id] = {side, price, std::prev(q.end())};
    }
};

struct Op { uint8_t kind; uint32_t id, price, qty; Side side; };  // 0 add, 1 cancel, 2 replace
static std::vector<Op> makeOps(size_t n, uint64_t seed, uint32_t spread) {
    std::mt19937_64 rng(seed); std::vector<Op> v; v.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        uint32_t k = rng() % 10;
        v.push_back({static_cast<uint8_t>(k < 6 ? 0 : k < 8 ? 1 : 2), static_cast<uint32_t>(rng() % 65536),
                     32768 - spread + static_cast<uint32_t>(rng() % (2 * spread + 1)), 1 + static_cast<uint32_t>(rng() % 20),
                     rng() & 1 ? Side::Buy : Side::Sell});
    }
    return v;
}
template <class B> static double run(B& b, const std::vector<Op>& ops, long& trades) {
    trades = 0; auto sink = [&](const Trade&) { ++trades; };
    auto t0 = std::chrono::steady_clock::now();
    for (const Op& o : ops) {
        if (o.kind == 0) b.add(o.id, o.side, o.price, o.qty, sink);
        else if (o.kind == 1) b.cancel(o.id);
        else b.replace(o.id, o.price, o.qty, sink);
    }
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}
static double median(std::vector<double> v) { std::sort(v.begin(), v.end()); return v[v.size() / 2]; }

static int bench(int argc, char** argv) {
    size_t N = 2000000; int reps = 7;
    for (int i = 2; i + 1 < argc; i += 2) { if (!strcmp(argv[i], "--ops")) N = std::stoul(argv[i + 1]); if (!strcmp(argv[i], "--reps")) reps = std::stoi(argv[i + 1]); }
    std::printf("workload: %zu ops (60%% add, 20%% cancel, 20%% replace), ids 0..65535, %d runs each, median reported\n", N, reps);
    for (uint32_t spread : {10u, 50u, 500u}) {
        auto ops = makeOps(N, 11, spread);
        std::vector<double> tf, tn; tf.reserve(reps); tn.reserve(reps); long trF = 0, trN = 0; long aF = 0, aN = 0;
        for (int r = 0; r < reps; ++r) {
            { OrderBook b(65536); long a0 = g_allocs; tf.push_back(run(b, ops, trF)); aF = g_allocs - a0; }
            { NaiveBook b; long a0 = g_allocs; tn.push_back(run(b, ops, trN)); aN = g_allocs - a0; }
        }
        double f = median(tf), n = median(tn);
        std::printf("price band +/-%-4u  flat book %6.1f ns/op (%5.2f Mops/s, %ld allocs)   std::map book %6.1f ns/op (%5.2f Mops/s, %ld allocs)   speedup %.1fx   trades %ld/%ld %s\n",
                    spread, f / N * 1e9, N / f / 1e6, aF, n / N * 1e9, N / n / 1e6, aN, n / f, trF, trN, trF == trN ? "(equal)" : "(MISMATCH)");
    }
    return 0;
}

// ---- trace for the replay page ----
static std::string esc(const std::string& s) { std::string o; for (char c : s) { if (c == '"' || c == '\\') o += '\\'; o += c; } return o; }
static void depthJson(const OrderBook& b, Side s) {
    Level d[5]; uint32_t n = b.depth(s, d, 5);
    std::printf("[");
    for (uint32_t i = 0; i < n; ++i) std::printf("%s[%u,%u,%u]", i ? "," : "", d[i].price, d[i].qty, d[i].orders);
    std::printf("]");
}
struct Step {
    OrderBook& b; bool first = true;
    template <class F> void go(const std::string& text, const std::string& note, F&& f) {
        std::vector<Trade> t;
        Status st = f([&](const Trade& x) { t.push_back(x); });
        static const char* names[] = {"Ok", "BadId", "DuplicateId", "BadPrice", "BadQty", "UnknownId"};
        std::printf("%s{\"op\":\"%s\",\"status\":\"%s\",\"note\":\"%s\",\"trades\":[", first ? "" : ",\n", esc(text).c_str(), names[static_cast<int>(st)], esc(note).c_str());
        for (size_t i = 0; i < t.size(); ++i) std::printf("%s{\"maker\":%u,\"taker\":%u,\"price\":%u,\"qty\":%u}", i ? "," : "", t[i].maker, t[i].taker, t[i].price, t[i].qty);
        std::printf("],\"bids\":"); depthJson(b, Side::Buy); std::printf(",\"asks\":"); depthJson(b, Side::Sell); std::printf("}");
        first = false;
    }
};
static int trace() {
    OrderBook book(64); Step s{book};
    auto add = [&](uint32_t id, Side sd, uint32_t px, uint32_t q, const char* note) {
        char buf[96]; std::snprintf(buf, sizeof buf, "%s #%u  %u @ %u", sd == Side::Buy ? "BUY" : "SELL", id, q, px);
        s.go(buf, note, [&](auto&& sink) { return book.add(id, sd, px, q, sink); });
    };
    std::printf("{\"events\":[\n");
    add(1, Side::Buy, 99, 10, "Nothing on the other side, so the order rests on the bid side.");
    add(2, Side::Buy, 99, 5, "Same price as #1. It joins the queue behind #1: first in, first filled.");
    add(3, Side::Buy, 98, 8, "A lower price makes a new level. The book is sorted by price, best first.");
    add(4, Side::Sell, 101, 7, "Asks rest above the best bid, so the book is not crossed.");
    add(5, Side::Sell, 102, 6, "A second ask level.");
    add(6, Side::Sell, 101, 4, "Joins #4 at 101, behind it in the queue.");
    add(7, Side::Buy, 101, 3, "Buy at 101 meets the best ask at 101. It fills 3 from #4, the oldest order there, at the resting order's price.");
    add(8, Side::Buy, 102, 12, "A larger buy walks the asks: the rest of #4 first, then #6, then it takes from #5 at 102. Price is better first, then oldest first.");
    add(9, Side::Sell, 99, 12, "A sell at 99 crosses the bids. #1 is oldest at 99 so it fills first, then #2. Trades happen at 99, the resting price.");
    s.go("CANCEL #3", "Cancel removes the order. Its level disappears when it was the only order there.", [&](auto&&) { return book.cancel(3); });
    add(10, Side::Buy, 100, 9, "New bid at 100 becomes the best bid.");
    add(11, Side::Buy, 100, 6, "Second order at 100, behind #10.");
    s.go("REDUCE #10 to 4", "Lowering quantity keeps the order's place in the queue.", [&](auto&&) { return book.reduce(10, 4); });
    s.go("REPLACE #10 -> 4 @ 100", "Replace is cancel plus a new add: it goes to the back of the queue and loses its place.", [&](auto&& sink) { return book.replace(10, 100, 4, sink); });
    add(12, Side::Sell, 100, 5, "A sell at 100: #11 is now ahead of #10, so #11 fills first.");
    add(11, Side::Buy, 97, 1, "Rejected: id 11 is still live.");
    add(13, Side::Sell, 70000, 1, "Rejected: price is outside the 0..65535 tick range.");
    add(14, Side::Sell, 98, 20, "A big sell sweeps every bid it can reach, then rests the leftover as an ask.");
    s.go("CANCEL #99", "Unknown ids are rejected, nothing changes.", [&](auto&&) { return book.cancel(99); });
    std::printf("\n]}\n");
    return 0;
}

int main(int argc, char** argv) {
    if (argc > 1 && !strcmp(argv[1], "bench")) return bench(argc, argv);
    if (argc > 1 && !strcmp(argv[1], "trace")) return trace();
    std::fprintf(stderr, "usage: obsim bench [--ops N] [--reps R] | obsim trace\n");
    return 1;
}
