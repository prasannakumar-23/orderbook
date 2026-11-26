# orderbook

A small limit order book in C++17: price-time priority matching, `add` / `cancel` / `reduce` / `replace`,
no heap allocation after construction. About 200 lines in one header.

**Replay page:** step through a recorded run, order by order (`docs/index.html`). It is a recording, not a live server.

## Build and run

```
make            # builds obsim and tests_bin
make check      # unit tests, differential test, zero-allocation test
make asan       # same tests under AddressSanitizer + UBSan
./mutate.sh     # injects 19 deliberate bugs; the tests must fail on each
make bench      # flat book vs a textbook std::map book
make trace      # regenerates docs/trace.json for the replay page
```

## How it works

A flat array of price levels, a linked list of orders at each level, and a two-level bitmap to find the best
price. Why each choice was made, and what it costs, is in [docs/DESIGN.md](docs/DESIGN.md).

## What is verified

- Hand-written tests for price-time priority, partial fills, multi-level sweeps, reduce vs replace, rejects, id reuse.
- Differential test: 2.3 million random operations run against a simple `std::map` reference. Trades and book depth must match after every operation, and the book must never be crossed.
- Zero heap allocations across 1,000,000 operations (global `operator new` counter).
- Mutation check: 19/19 deliberate bugs caught. The first run caught 17; the other two exposed a script typo and a missing test for the exact edge price (65,536), which is now covered.
- Clean under AddressSanitizer and UBSan.

## Benchmark

`make bench` runs 2,000,000 random operations (60% add, 20% cancel, 20% replace) through this book and through a
textbook `std::map<price, std::list<order>>` + `unordered_map` book, with identical results (same trade count).

Sandbox run (shared 2-vCPU Linux VM, so indicative only):

| price band | flat book | std::map book | speedup |
|---|---|---|---|
| +/-10 ticks | 37.7 ns/op | 86.5 ns/op | 2.3x |
| +/-50 ticks | 37.6 ns/op | 97.0 ns/op | 2.6x |
| +/-500 ticks | 38.7 ns/op | 108.9 ns/op | 2.8x |

The flat book makes 0 allocations in the run; the map book makes about 1.5 million. Run it on your own machine
for numbers that mean something for you.

## Limits

- Limit orders only: no market, IOC, FOK, stop or iceberg orders; no self-trade prevention.
- Prices are integer ticks in [0, 65536). A real book would use a moving window or overflow structure.
- Order ids are caller-chosen and must be below the pool size.
- Single-threaded. No persistence, no journal, no network layer.
- The "ns/op" figures are averages over a whole run, not per-operation latency percentiles.

## License

MIT
