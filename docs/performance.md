# Performance

Rules for changing the core: **measure first** (a benchmark or counter that shows the cost), **never change wire bytes** (golden
fixtures stay byte-identical, the interop suite stays green), and **keep an optimization only if it wins**.

Run the benchmarks with `cmake --preset bench && cmake --build --preset bench && build/bench/tests/bench/wiistero_bench` (or
`-DWIISTERO_BUILD_BENCH=ON`). [`tests/bench/bench.cpp`](../tests/bench/bench.cpp) holds them; every optimization below has a line there.

## Optimizations done

Measured on a Windows x86-64 host (MinGW GCC 13.1, `-O3`); console CPUs are slower, so the absolute gain there is larger. The
benchmark is host-only: the console figures have not been measured.

| Item | Before | After | How |
| --- | --- | --- | --- |
| **PBKDF2-HMAC-SHA256** (Trystero password rooms: 600 000 iterations) | 0.495 s | 0.272 s (**1.8x faster**) | the HMAC key schedule is done once: the SHA-256 states after the ipad/opad blocks are cloned per iteration, so an iteration costs 2 compressions instead of 4 (`src/crypto/crypto.cpp`). Output is byte-identical to the generic algorithm (unit test `pbkdf2_matches_the_generic_implementation`, plus the interop password-room scenarios against Trystero) |
| **Idle worker pass** (`Engine::runOnce`, runs at least every 5 ms for the life of a client, on every platform) | 459 ns and **9 heap allocations** per pass | 83 ns and **0 allocations** per pass | timers are partitioned in place into a reused scratch buffer, the ticker list is copied only when it changes (version counter), the task batch buffer is reused (`src/core/engine.cpp`). Unit test `engine_runs_tickers_and_timers_across_changes` |

On a console, 1.8x on PBKDF2 turns a password-room join of roughly 30 s (Dolphin, measured earlier) into roughly 17 s; treat that as
an estimate until it is measured on hardware.

## Backlog (not done yet)

Ordered by expected value; each needs its benchmark first.

1. Event-driven wait instead of the fixed 5 ms poll (needs a readiness hook in the Platform SPI; falls back to the timed wait).
2. Cheaper event hand-off to the game thread (bounded ring of small events instead of `std::function` in a mutex-protected deque).
3. Zero-copy payload paths and pooled frame buffers for chunked transfers.
4. In-place JSON parsing for fixed-shape signaling messages; reusable serialization buffers.
5. Hardware acceleration per platform module through its mbedTLS config (AES-NI / ARMv8 crypto on hosted and mobile; p256m on small CPUs).
6. Cheaper WebSocket framing (word-wise masking, buffer reuse, batched writes).
7. Allocation hygiene (`reserve`, small flat containers for peers/actions, `string_view` ids).
8. Build-level wins (LTO/PGO for hosted packs; `-Os` for consoles) after measuring per toolchain.
9. Connection-setup latency, only where the observable wire exchange stays Trystero-compatible.

## Guardrails

* The wire format is the contract: `tests/fixtures/` (golden vectors generated from the real Trystero packages) and the interop suite
  must pass for every change in `src/`.
* The pack's `lite` profile is today's feature set. New features are compiled in only when asked for and do nothing until the game
  uses them, so constrained platforms pay nothing.
