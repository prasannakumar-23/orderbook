// Limit order book: price-time priority, integer ticks, no allocation after construction.
#pragma once
#include <cstdint>
#include <vector>

namespace ob {

enum class Side : uint8_t { Buy = 0, Sell = 1 };
enum class Status : uint8_t { Ok, BadId, DuplicateId, BadPrice, BadQty, UnknownId };

struct Trade {
    uint32_t maker, taker;  // order ids
    uint32_t price;         // always the resting (maker) order's price
    uint32_t qty;
};

struct Level { uint32_t price, qty, orders; };

constexpr uint32_t kNil = 0xFFFFFFFFu;

class OrderBook {
public:
    static constexpr uint32_t kPriceLevels = 1u << 16;  // prices are ticks in [0, 65536)
    explicit OrderBook(uint32_t maxOrders)
        : orders_(maxOrders), levels_{std::vector<LevelData>(kPriceLevels), std::vector<LevelData>(kPriceLevels)} {}

    // Order ids are caller-chosen integers in [0, maxOrders). An id can be reused after the order is gone.
    template <class Sink>
    Status add(uint32_t id, Side side, uint32_t price, uint32_t qty, Sink&& onTrade) {
        if (id >= orders_.size()) return Status::BadId;
        if (orders_[id].live) return Status::DuplicateId;
        if (price >= kPriceLevels) return Status::BadPrice;
        if (qty == 0) return Status::BadQty;
        const int opp = 1 - static_cast<int>(side);
        // match against the opposite side while prices cross
        while (qty > 0 && bits_[opp].any()) {
            const uint32_t best = side == Side::Buy ? bits_[opp].lowest() : bits_[opp].highest();
            if (side == Side::Buy ? best > price : best < price) break;
            LevelData& lv = levels_[opp][best];
            while (qty > 0 && lv.head != kNil) {
                Order& maker = orders_[lv.head];
                const uint32_t fill = qty < maker.qty ? qty : maker.qty;
                onTrade(Trade{lv.head, id, best, fill});
                qty -= fill; maker.qty -= fill; lv.qty -= fill;
                if (maker.qty == 0) unlink(lv.head, opp, best);
            }
        }
        if (qty > 0) rest(id, side, price, qty);
        return Status::Ok;
    }

    Status cancel(uint32_t id) {
        if (id >= orders_.size() || !orders_[id].live) return Status::UnknownId;
        const Order& o = orders_[id];
        levels_[o.side][o.price].qty -= o.qty;
        unlink(id, o.side, o.price);
        return Status::Ok;
    }

    // Lower the quantity of a resting order; keeps its place in the queue. 0 cancels it.
    Status reduce(uint32_t id, uint32_t newQty) {
        if (id >= orders_.size() || !orders_[id].live) return Status::UnknownId;
        Order& o = orders_[id];
        if (newQty == 0) return cancel(id);
        if (newQty > o.qty) return Status::BadQty;
        levels_[o.side][o.price].qty -= (o.qty - newQty);
        o.qty = newQty;
        return Status::Ok;
    }

    // Cancel and re-add under the same id: loses time priority and may match.
    template <class Sink>
    Status replace(uint32_t id, uint32_t newPrice, uint32_t newQty, Sink&& onTrade) {
        if (id >= orders_.size() || !orders_[id].live) return Status::UnknownId;
        if (newPrice >= kPriceLevels) return Status::BadPrice;
        if (newQty == 0) return Status::BadQty;
        const Side side = static_cast<Side>(orders_[id].side);
        cancel(id);
        return add(id, side, newPrice, newQty, onTrade);
    }

    bool hasBid() const { return bits_[0].any(); }
    bool hasAsk() const { return bits_[1].any(); }
    uint32_t bestBid() const { return bits_[0].highest(); }
    uint32_t bestAsk() const { return bits_[1].lowest(); }
    bool isLive(uint32_t id) const { return id < orders_.size() && orders_[id].live; }
    uint32_t remaining(uint32_t id) const { return isLive(id) ? orders_[id].qty : 0; }

    // Top `n` price levels of one side, best first. Returns how many were written.
    uint32_t depth(Side side, Level* out, uint32_t n) const {
        const int s = static_cast<int>(side);
        uint32_t k = 0;
        if (!bits_[s].any()) return 0;
        uint32_t p = s == 0 ? bits_[s].highest() : bits_[s].lowest();
        while (k < n) {
            const LevelData& lv = levels_[s][p];
            out[k++] = Level{p, lv.qty, lv.count};
            if (!(s == 0 ? bits_[s].below(p, p) : bits_[s].above(p, p))) break;
        }
        return k;
    }

private:
    struct Order { uint32_t qty = 0, price = 0, prev = kNil, next = kNil; uint8_t side = 0; bool live = false; };
    struct LevelData { uint32_t head = kNil, tail = kNil, qty = 0, count = 0; };

    // two-level bitmap over 65536 prices: 1024 words + 16 summary words
    struct Bitmap {
        uint64_t l0[1024] = {};
        uint64_t l1[16] = {};
                bool any() const { for (auto w : l1) if (w) return true; return false; }
        void set(uint32_t p) { l0[p >> 6] |= 1ull << (p & 63); l1[p >> 12] |= 1ull << ((p >> 6) & 63); }
        void clear(uint32_t p) {
            l0[p >> 6] &= ~(1ull << (p & 63));
            if (!l0[p >> 6]) l1[p >> 12] &= ~(1ull << ((p >> 6) & 63));
        }
        uint32_t lowest() const {
            for (uint32_t i = 0; i < 16; ++i) if (l1[i]) {
                const uint32_t w = i * 64 + __builtin_ctzll(l1[i]);
                return w * 64 + __builtin_ctzll(l0[w]);
            }
            return 0;
        }
        uint32_t highest() const {
            for (int i = 15; i >= 0; --i) if (l1[i]) {
                const uint32_t w = i * 64 + 63 - __builtin_clzll(l1[i]);
                return w * 64 + 63 - __builtin_clzll(l0[w]);
            }
            return 0;
        }
        // next set price strictly below / above p;
        bool below(uint32_t& p, uint32_t) const {
            for (int64_t q = static_cast<int64_t>(p) - 1; q >= 0;) {
                const uint32_t w = static_cast<uint32_t>(q) >> 6;
                const uint64_t m = l0[w] & (~0ull >> (63 - (q & 63)));
                if (m) { p = w * 64 + 63 - __builtin_clzll(m); return true; }
                q = static_cast<int64_t>(w) * 64 - 1;
            }
            return false;
        }
        bool above(uint32_t& p, uint32_t) const {
            for (uint32_t q = p + 1; q < kPriceLevels;) {
                const uint32_t w = q >> 6;
                const uint64_t m = l0[w] & (~0ull << (q & 63));
                if (m) { p = w * 64 + __builtin_ctzll(m); return true; }
                q = (w + 1) * 64;
            }
            return false;
        }
    };

    void rest(uint32_t id, Side side, uint32_t price, uint32_t qty) {
        const int s = static_cast<int>(side);
        Order& o = orders_[id];
        o = Order{qty, price, kNil, kNil, static_cast<uint8_t>(s), true};
        LevelData& lv = levels_[s][price];
        if (lv.tail == kNil) { lv.head = id; bits_[s].set(price); }
        else { orders_[lv.tail].next = id; o.prev = lv.tail; }
        lv.tail = id; lv.qty += qty; lv.count++;
    }

    // remove an order from its level queue (caller already adjusted level qty)
    void unlink(uint32_t id, int s, uint32_t price) {
        Order& o = orders_[id];
        LevelData& lv = levels_[s][price];
        if (o.prev != kNil) orders_[o.prev].next = o.next; else lv.head = o.next;
        if (o.next != kNil) orders_[o.next].prev = o.prev; else lv.tail = o.prev;
        lv.count--;
        if (lv.head == kNil) bits_[s].clear(price);
        o.live = false;
    }

    std::vector<Order> orders_;
    std::vector<LevelData> levels_[2];
    Bitmap bits_[2];
};

}  // namespace ob
