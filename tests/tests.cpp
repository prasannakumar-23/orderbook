#include "order_book.h"
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <new>
#include <random>
#include <vector>
using namespace ob;

static long g_allocs = 0;
void* operator new(size_t n) { ++g_allocs; void* p = std::malloc(n ? n : 1); if (!p) throw std::bad_alloc(); return p; }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

static int g_checks = 0, g_fail = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

struct Rec { std::vector<Trade> t; void operator()(const Trade& x) { t.push_back(x); } };

// ---- naive reference model: std::map of deques ----
struct Ref {
    struct R { uint32_t id, qty; };
    std::map<uint32_t, std::deque<R>> bids, asks;
    struct Info { bool live = false; Side side; uint32_t price; };
    std::vector<Info> info;
    explicit Ref(uint32_t n) : info(n) {}
    template <class S> Status add(uint32_t id, Side side, uint32_t price, uint32_t qty, S&& sink) {
        if (id >= info.size()) return Status::BadId;
        if (info[id].live) return Status::DuplicateId;
        if (price >= OrderBook::kPriceLevels) return Status::BadPrice;
        if (qty == 0) return Status::BadQty;
        auto& opp = side == Side::Buy ? asks : bids;
        while (qty > 0 && !opp.empty()) {
            auto it = side == Side::Buy ? opp.begin() : std::prev(opp.end());
            if (side == Side::Buy ? it->first > price : it->first < price) break;
            auto& q = it->second;
            while (qty > 0 && !q.empty()) {
                uint32_t f = std::min(qty, q.front().qty);
                sink(Trade{q.front().id, id, it->first, f});
                qty -= f; q.front().qty -= f;
                if (q.front().qty == 0) { info[q.front().id].live = false; q.pop_front(); }
            }
            if (q.empty()) opp.erase(it);
        }
        if (qty > 0) {
            (side == Side::Buy ? bids : asks)[price].push_back({id, qty});
            info[id] = {true, side, price};
        }
        return Status::Ok;
    }
    Status cancel(uint32_t id) {
        if (id >= info.size() || !info[id].live) return Status::UnknownId;
        auto& m = info[id].side == Side::Buy ? bids : asks;
        auto& q = m[info[id].price];
        for (auto it = q.begin(); it != q.end(); ++it) if (it->id == id) { q.erase(it); break; }
        if (q.empty()) m.erase(info[id].price);
        info[id].live = false;
        return Status::Ok;
    }
    Status reduce(uint32_t id, uint32_t nq) {
        if (id >= info.size() || !info[id].live) return Status::UnknownId;
        if (nq == 0) return cancel(id);
        auto& q = (info[id].side == Side::Buy ? bids : asks)[info[id].price];
        for (auto& r : q) if (r.id == id) { if (nq > r.qty) return Status::BadQty; r.qty = nq; return Status::Ok; }
        return Status::UnknownId;
    }
    template <class S> Status replace(uint32_t id, uint32_t np, uint32_t nq, S&& sink) {
        if (id >= info.size() || !info[id].live) return Status::UnknownId;
        if (np >= OrderBook::kPriceLevels) return Status::BadPrice;
        if (nq == 0) return Status::BadQty;
        Side s = info[id].side; cancel(id); return add(id, s, np, nq, sink);
    }
};

static bool sameDepth(const OrderBook& b, const Ref& r) {
    for (Side s : {Side::Buy, Side::Sell}) {
        Level a[8]; uint32_t n = b.depth(s, a, 8);
        const auto& m = s == Side::Buy ? r.bids : r.asks;
        uint32_t k = 0;
        auto emit = [&](uint32_t p, const std::deque<Ref::R>& q) {
            if (k >= n || a[k].price != p) return false;
            uint32_t tq = 0; for (auto& x : q) tq += x.qty;
            if (a[k].qty != tq || a[k].orders != q.size()) return false;
            ++k; return true;
        };
        uint32_t seen = 0;
        if (s == Side::Buy) { for (auto it = m.rbegin(); it != m.rend() && seen < 8; ++it, ++seen) if (!emit(it->first, it->second)) return false; }
        else { for (auto it = m.begin(); it != m.end() && seen < 8; ++it, ++seen) if (!emit(it->first, it->second)) return false; }
        if (k != n) return false;
    }
    return true;
}

static void unitTests() {
    { // price-time priority and trade price at maker price
        OrderBook b(16); Rec r;
        b.add(1, Side::Sell, 100, 5, r); b.add(2, Side::Sell, 100, 5, r); b.add(3, Side::Sell, 101, 5, r);
        b.add(4, Side::Buy, 101, 12, r);
        CHECK(r.t.size() == 3);
        CHECK(r.t[0].maker == 1 && r.t[0].qty == 5 && r.t[0].price == 100);
        CHECK(r.t[1].maker == 2 && r.t[1].qty == 5 && r.t[1].price == 100);
        CHECK(r.t[2].maker == 3 && r.t[2].qty == 2 && r.t[2].price == 101);
        CHECK(b.remaining(3) == 3 && !b.isLive(4));
    }
    { // resting does not cross; best prices
        OrderBook b(16); Rec r;
        b.add(1, Side::Buy, 99, 5, r); b.add(2, Side::Sell, 101, 5, r); b.add(3, Side::Buy, 100, 1, r);
        CHECK(r.t.empty() && b.bestBid() == 100 && b.bestAsk() == 101);
    }
    { // reduce keeps priority, replace loses it
        OrderBook b(16); Rec r;
        b.add(1, Side::Buy, 100, 10, r); b.add(2, Side::Buy, 100, 10, r);
        CHECK(b.reduce(1, 4) == Status::Ok);
        b.add(3, Side::Sell, 100, 4, r);
        CHECK(r.t.size() == 1 && r.t[0].maker == 1);
        OrderBook c(16); Rec r2;
        c.add(1, Side::Buy, 100, 10, r2); c.add(2, Side::Buy, 100, 10, r2);
        c.replace(1, 100, 10, r2);
        c.add(3, Side::Sell, 100, 4, r2);
        CHECK(r2.t.size() == 1 && r2.t[0].maker == 2);
        CHECK(c.reduce(2, 99) == Status::BadQty);
    }
    { // cancel and rejects
        OrderBook b(4); Rec r;
        CHECK(b.add(9, Side::Buy, 1, 1, r) == Status::BadId);
        CHECK(b.add(0, Side::Buy, 70000, 1, r) == Status::BadPrice);
        CHECK(b.add(0, Side::Buy, OrderBook::kPriceLevels, 1, r) == Status::BadPrice);  // first invalid tick
        CHECK(b.add(0, Side::Buy, OrderBook::kPriceLevels - 1, 1, r) == Status::Ok);    // last valid tick
        CHECK(b.replace(0, OrderBook::kPriceLevels, 1, r) == Status::BadPrice);
        CHECK(b.cancel(0) == Status::Ok);
        CHECK(b.add(0, Side::Buy, 5, 0, r) == Status::BadQty);
        CHECK(b.add(0, Side::Buy, 5, 3, r) == Status::Ok);
        CHECK(b.add(0, Side::Buy, 5, 3, r) == Status::DuplicateId);
        CHECK(b.cancel(1) == Status::UnknownId);
        CHECK(b.cancel(0) == Status::Ok && !b.hasBid());
        CHECK(b.add(0, Side::Sell, 5, 3, r) == Status::Ok);  // id reuse
    }
    { // depth view, 5 levels, best first, across bitmap word boundaries
        OrderBook b(64); Rec r;
        uint32_t px[] = {10, 63, 64, 4095, 4096, 65535};
        for (uint32_t i = 0; i < 6; ++i) b.add(i, Side::Buy, px[i], i + 1, r);
        Level d[5]; uint32_t n = b.depth(Side::Buy, d, 5);
        CHECK(n == 5 && d[0].price == 65535 && d[1].price == 4096 && d[4].price == 63);
        OrderBook a(64);
        uint32_t ap[] = {65535, 4196, 4195, 164, 163, 120, 105};
        for (uint32_t i = 0; i < 7; ++i) a.add(10 + i, Side::Sell, ap[i], 1 + i, r);
        a.add(30, Side::Sell, 163, 9, r);  // second order at an existing level
        n = a.depth(Side::Sell, d, 5);
        CHECK(n == 5 && d[0].price == 105 && d[1].price == 120 && d[2].price == 163 && d[4].price == 4195);
        CHECK(d[2].qty == 14 && d[2].orders == 2 && d[1].qty == 6 && d[1].orders == 1);
        CHECK(a.depth(Side::Sell, d, 0) == 0);
    }
}

static long g_diffOps = 0, g_diffTrades = 0;
static void differential(uint64_t seed, int ops, uint32_t maxId, uint32_t mid, uint32_t spread) {
    OrderBook b(maxId); Ref ref(maxId); std::mt19937_64 rng(seed);
    for (int i = 0; i < ops; ++i) {
        uint32_t id = rng() % maxId, kind = rng() % 10, nq = rng() % 22;
        Side side = rng() & 1 ? Side::Buy : Side::Sell;
        uint32_t px = mid - spread + rng() % (2 * spread + 1), qty = 1 + rng() % 20;
        if (rng() % 500 == 0) px = rng() % OrderBook::kPriceLevels;  // occasional far price
        Rec a, c; Status sa, sc;
        if (kind < 5) { sa = b.add(id, side, px, qty, a); sc = ref.add(id, side, px, qty, c); }
        else if (kind < 7) { sa = b.cancel(id); sc = ref.cancel(id); }
        else if (kind < 8) { sa = b.reduce(id, nq); sc = ref.reduce(id, nq); }
        else { sa = b.replace(id, px, nq, a); sc = ref.replace(id, px, nq, c); }
        bool same = sa == sc && a.t.size() == c.t.size();
        for (size_t k = 0; same && k < a.t.size(); ++k)
            same = a.t[k].maker == c.t[k].maker && a.t[k].taker == c.t[k].taker && a.t[k].price == c.t[k].price && a.t[k].qty == c.t[k].qty;
        ++g_checks; ++g_diffOps; g_diffTrades += a.t.size();
        if (!same || !sameDepth(b, ref)) { ++g_fail; std::printf("DIVERGED seed=%llu op=%d\n", (unsigned long long)seed, i); return; }
        if (b.hasBid() && b.hasAsk() && b.bestBid() >= b.bestAsk()) { ++g_fail; std::printf("CROSSED seed=%llu op=%d\n", (unsigned long long)seed, i); return; }
    }
}

static void allocTest() {
    OrderBook b(1 << 16);
    Rec warm; warm.t.reserve(1 << 20);
    long before = g_allocs;
    std::mt19937_64 rng(7);
    long trades = 0;
    auto sink = [&](const Trade&) { ++trades; };
    for (int i = 0; i < 1000000; ++i) {
        uint32_t id = rng() % 65536, k = rng() % 10;
        if (k < 6) b.add(id, rng() & 1 ? Side::Buy : Side::Sell, 32768 - 50 + rng() % 101, 1 + rng() % 20, sink);
        else if (k < 8) b.cancel(id);
        else b.replace(id, 32768 - 50 + rng() % 101, 1 + rng() % 20, sink);
    }
    CHECK(g_allocs == before);
    std::printf("allocations during 1,000,000 ops: %ld (%ld trades)\n", g_allocs - before, trades);
}

int main() {
    unitTests();
    for (uint64_t seed = 1; seed <= 40; ++seed) differential(seed, 50000, 64 + seed * 7, 32768, 3 + seed % 40);
    differential(99, 300000, 4096, 32768, 20);
    std::printf("differential: %ld ops, %ld trades compared against the reference model\n", g_diffOps, g_diffTrades);
    allocTest();
    std::printf("%d checks, %d failed\n", g_checks, g_fail);
    return g_fail != 0;
}
