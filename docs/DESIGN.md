# Design notes

Why each piece is built the way it is, what it costs, and what I would change for a real venue.

## What the book does

Limit orders only. An incoming order matches against the opposite side while prices cross, taking the best
price first and the oldest order first at each price (price-time priority). Whatever is left rests in the
book. Trades happen at the resting order's price. Operations: `add`, `cancel`, `reduce` (keeps queue
position), `replace` (cancel + add, loses position and can match). No market orders, no self-trade
prevention, no order types beyond plain limit.

## Data structure choices

| Need | Choice | Why | Cost |
|---|---|---|---|
| Find the level for a price | Flat array of 65,536 levels indexed by price tick | One memory access, no hashing, no tree walk, no allocation | Fixed price range. 2 sides x 65,536 x 16 B = 2 MB, which is more than L1 and mostly cold |
| Orders at one price, in time order | Doubly linked list threaded through the order array, stored as indices | Add at tail O(1), fill from head O(1), unlink from the middle O(1) on cancel | Pointer-chasing between orders; indices need no heap allocation |
| Find an order from its id | Pre-allocated array indexed by id | Cancel and reduce are one array access. `std::unordered_map` would hash and allocate | The caller must choose ids below the pool size |
| Best bid / best ask | Two-level bitmap: 1,024 words + 16 summary words per side | Finding the best price is a few `ctz`/`clz` instructions, not a tree traversal. Keeping the best price in a variable breaks when the best level empties and you need the next one | About 8.4 KB per side. Worst case when the book is sparse is scanning the 16 summary words |
| Memory | Everything sized in the constructor | No allocation on the hot path; the tests prove it with an `operator new` override | Memory is reserved up front whether or not it is used |
| Trade output | Template callback (`Sink`) | The caller decides where trades go; no `std::function`, no vector growth | Template code in a header |

### Why not the textbook design

The common design is `std::map<price, std::list<Order>>` plus `unordered_map<id, iterator>`. It is simpler and
supports any price range, and `bench` includes it as the baseline. Each add allocates a list node and a hash
node, which is where most of the time goes. I measured the difference instead of assuming it; numbers are in
the README.

## Things that are easy to get wrong, and how they are tested

- **Level emptied by a fill vs by a cancel.** Both must clear the bitmap bit. A stale bit makes `bestBid()`
  return a price with no orders. The differential test compares full depth after every operation.
- **Trade price.** Resting price, never the incoming price. A mutant for this is in the mutation check.
- **Queue order after `reduce` vs `replace`.** Unit tests pin both behaviours.
- **Bitmap word boundaries.** Prices 63/64 and 4095/4096 sit on word and summary-word boundaries and are used
  directly in tests.
- **Id reuse.** An id can be reused once its order is gone; tests cover it.

## Testing approach

1. Hand-written cases for each rule (priority, partial fills, multi-level sweeps, rejects).
2. A differential test: the same random operations go to this book and to a deliberately simple `std::map`
   reference; trades and the top of both sides must match after every single operation, and the book must
   never be crossed.
3. A zero-allocation test: 1,000,000 operations with a global `operator new` counter.
4. Mutation check (`./mutate.sh`): deliberate bugs are injected into the book and the tests must fail on each.
   A mutant that survives means a test is missing.
5. AddressSanitizer + UBSan (`make asan`).

## What I would change for production

- A price window that moves with the market (or an overflow map for far prices) instead of a fixed 65,536 ticks.
- Order ids assigned by the book, with a hash from the venue's id space.
- Persistence/journal and deterministic replay.
- Self-trade prevention, market/IOC/FOK orders, stop orders, auctions.
- Single-writer threading model and a lock-free input queue (see my feedhandler repo for that part).
