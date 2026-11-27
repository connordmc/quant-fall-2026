# Unit tests and benchmarking: plan

Owner: Connor, with Micah/Lucas for the CPU contestant's tests and Laptop 2 runs.
Goal: every claim in the demo ("same model", "fair setup", "X wins by Y µs", "N cycles every time") is backed by a test
that passes or a benchmark that is repeatable.

Status key: ✅ exists and passes · ☐ to do

---

## Part 1: Unit tests

### 1.1 What exists today

| suite | command | covers | status |
|---|---|---|---|
| matching engine | `make -C matching-engine test` | price-time priority, resting remainders, post-only and IOC, cancel/reduce, best price, background vs contestant priority, flat-map vs reference book, random book invariants, reconciliation counts, histogram percentiles (10 tests) | ✅ |
| replay correctness | `make -C matching-engine verify` | full INTC day replayed with no contestants = LOBSTER's top of book, 100.0000% | ✅ |
| CPU model parity | `make -C cpu-stoikov check` | `quote_core` on the CPU = Python golden model on 100,000 INTC updates; inventory rounding rule | ✅ |
| FPGA C simulation | `make -C fpga/hls csim` | the HLS engine = golden model on the same vectors | ✅ |
| Python model | `cpu-stoikov/model/.venv/bin/python -m pytest -q cpu-stoikov/model/tests` | LOBSTER I/O, calibration recovers known parameters, P_up table, A-S skew, fixed vs float, gate, backtest accounting (11 pass, 1 skipped: hftbacktest not installed) | ✅ |

**Gap:** judging, the `Timing` join, the latency slider, and the CPU contestant's order management are only checked by running
races. They live inside `exchange.cpp` / `stoikov_trader.cpp` next to sockets, so they can't be unit-tested yet.

### 1.2 New unit tests

| # | test file | what to refactor first | cases |
|---|---|---|---|
| U1 | `matching-engine/tests/test_proto.cpp` | none | `offsetof` of every field equals the offset documented in `proto.hpp` / README (the FPGA parser hard-codes these); each message is 32 bytes; write a golden hex dump of one of each message to `tests/fixtures/messages.hex` for the FPGA board testbench to reuse |
| U2 | `matching-engine/tests/test_judge.cpp` | move `judge()`, `on_timing()`, `SeqInfo` and the per-contestant reaction/timing state out of `exchange.cpp` into `include/judge.hpp` (no sockets, time passed in) | earliest arrival wins a quote race; only a contestant's first message per seq counts; a race needs ≥ 2 reactors; old seqs (> RING behind) ignored; flash: `first` set for the earliest arrival; reaction = arrival − send time per contestant (rotating send order) |
| U3 | (same file) | same | `Timing` join: valid report → `network = reaction − total`; `total > reaction` → `invalid`, not added; unknown seq → `unmatched`; a Timing for a seq overwritten in the ring → `unmatched`; `reset_stats` clears all timing state |
| U4 | `matching-engine/tests/test_hold.cpp` | move the slider hold queue (`receive` / `release_held`) into `include/hold.hpp` | messages from one contestant keep their order when the delay changes mid-stream; release order across contestants is by release time; the arrival time used for judging is the release time; a `Timing` is held with the orders it follows |
| U5 | `cpu-stoikov/tests/test_orders.cpp` | move `plan()` + `on_report()` + `SideState` from `stoikov_trader.cpp` into `OrderManager` in `include/stoikov.hpp` (no sockets; outputs into a buffer) | order at desired price is kept (no messages); new price → cancel + new; desired = −1 → cancel only; partial fill keeps the order live; full fill / reject / cancelled clear it; reports for stale coids are ignored; coid wraps past 4096 safely; position and `inv_lots` update from fills |
| U6 | `cpu-stoikov/tests/test_snipe.cpp` | same refactor | flash SELL → IOC BUY at the flash price and qty, `trigger_seq` = flash seq; ignores inventory limits |
| U7 | `fpga/probe/tb_latency_probe.v` | n/a (new RTL) | see `fpga/PLAN.md` section 4: known delay D → `LAST_LAT == D`, back-pressure, back-to-back packets at II=1, histogram/min/max, config packets ignored |
| U8 | `fpga/hls` cosim | n/a | `COSIM=1 make -C fpga/hls hls` on 2k vectors: RTL = C model, latency min = max |

U2–U6 refactors are mechanical (the logic moves, the behaviour doesn't). After each refactor, rerun the integration tests in 1.3 to
confirm nothing changed. The FPGA board contestant then reuses `OrderManager` (U5) directly, so it gets the same tests for free.

### 1.3 Integration tests (scripted races, ~1 minute each)

`tests/integration.sh` at the repo root, run on one machine:

| # | race | pass if |
|---|---|---|
| I1 | two identical contestants, 60 s, stale quotes on | stale-quote win share's 95% CI contains 50%; `timing.invalid == 0` for both |
| I2 | B handicapped 20 µs (`B_DELAY_NS=20000`) | A wins > 95% of stale quotes; B's self-reported `out` p50 − A's is 20 ± 5 µs; both networks within 2× of each other |
| I3 | B handicapped 1 ms via the **scoreboard slider** (`curl /control?c=2&extra_us=1000`) | A wins > 95% after the change; B's `network` p50 grows by ≈ 1 ms while its `out` doesn't (the delay is at the exchange) |
| I4 | exchange with `--timing-log`, contestants with `--timing-every 0` | race works, panel empty, `timing.n == 0`, no crash |
| I5 | exchange stopped with SIGINT mid-run | `summary.json`, `timing.csv`, `exchange.log` all written and parseable |

Already done by hand once: I1 (189 / 215, two contestants over the LAN address), I2 (404 / 404), I5.

### 1.4 One command for everything

Root `Makefile` target `make check` runs: matching-engine `test` + `verify`, `cpu-stoikov check` + U5/U6, `fpga/hls csim`, pytest,
then `tests/integration.sh`. Expected time ~3 minutes on a laptop. Run it before every commit that touches `matching-engine/`,
`cpu-stoikov/` or `fpga/hls/`, and on Laptop 2 after every pull.

---

## Part 2: Benchmarking

### 2.1 What gets measured, at which level

| level | what | tool | status |
|---|---|---|---|
| B1 matching engine | messages/s, ns/message, p99, p99.9 | `make -C matching-engine bench` (26–28 M msg/s on an M1 in `hft-model`) | ✅ exists; rerun on this Mac and the exchange machine |
| B2 model compute, CPU | ns per `quote_core`, bulk-timed | `make -C cpu-stoikov check` (1.9–2.0 ns on this Mac) | ✅; run on Laptop 2 |
| B3 model compute, FPGA | cycles per update | csynth report, cosim report, probe registers on the board | ☐ `fpga/PLAN.md` sections 2–4 |
| B4 network floor | UDP round trip per link | `matching-engine/build/udp_pingpong --server` / `--client` | ✅ tool exists; ☐ run per link |
| B5 end to end | races won, reaction p50/p99/p99.9, where the time goes | races through `serve.sh` / `race_local.sh` + `analysis/compare.py` | ✅ single run; ☐ repeated runs + aggregation |

### 2.2 Race benchmark matrix

Fixed for every run so results compare: INTC 2012-06-21, `SPEED=10`, `DUR=120`, `SNIPE_MS=50` (~2,400 stale quotes per run,
enough for a ±2% CI), parameters `cpu-stoikov/params/INTC_2012-06-21.hex`. Two replay windows to show the result isn't
window-specific: `START=10:00:00` and `START=13:00:00`. **3 runs per configuration per window**, plus one warm-up run that is discarded.

| config | contestants | where | purpose |
|---|---|---|---|
| C0 | cpu vs cpu | one machine, loopback | baseline: the judging is fair (≈ 50/50) |
| C1 | cpu vs cpu | Laptop 2 + a third machine, both remote from the exchange | network setup is fair (≈ 50/50) |
| C1s | same as C1, **cables / switch ports swapped** | | rules out a port or cable bias |
| C2 | handicap sweep: B_DELAY_NS = 0, 1k, 2k, 5k, 10k, 20k, 50k, 100k | one machine | calibration curve: win share vs latency gap. Reading the CPU-vs-FPGA win share off it converts a win share into a µs difference |
| C3 | cpu (Laptop 2) vs fpga (KV260) | demo network | **the headline result** |
| C4 | cpu (Laptop 2) vs arm-only (KV260 running the CPU contestant in software) | demo network | shows what the fabric changes compared with the ARM alone |
| C5 | tuned vs untuned Laptop 2 (`FLAGS="--core 2 --busy-poll 50 --kernel-ts --mlock"`, Linux) | demo network | how much OS tuning buys, compared with the hardware difference |

### 2.3 Tools to write

| # | tool | does |
|---|---|---|
| T1 | `matching-engine/scripts/bench.sh` | takes a config name + env (names, START, runs), runs warm-up + N runs. Each run goes to `output/bench/<config>/<window>/run<k>/` with `meta.json`: git hash, OS, CPU model, compiler, all flags, start time, the machines' `udp_pingpong` floor. Then runs `compare.py` on each run |
| T2 | remote mode for T1 | `REMOTE=1`: start only the exchange and print the contestant commands (as `serve.sh` does); waits for them, then continues the loop. Contestants run with `DURATION` long enough for all runs |
| T3 | `matching-engine/analysis/aggregate.py` | reads every run of a config: mean ± sd across runs of win share, reaction p50/p99/p99.9 and each stage's p50, into `output/bench/summary.csv` and `summary.md` |
| T4 | sweep plot (in T3) | C2: stale-quote win share vs handicap, with the CI band. The FPGA result (C3) is drawn on it as a horizontal line, and where they cross gives the equivalent µs difference |

### 2.4 Procedure for every benchmark session

1. All machines on wall power, Wi-Fi off (if using Ethernet), other apps closed, notifications off.
2. `git pull && make check` on every machine; the same git hash everywhere (recorded in `meta.json`).
3. `udp_pingpong` on each link; write the floor into the session notes.
4. C0 then C1 + C1s first. **If C1 isn't ≈ 50/50 (CI contains 50%), stop and fix the setup before running C3.**
5. Then the configs for the session, 3 runs each per window.
6. Run `aggregate.py` and commit `output/bench/summary.md` (and only that; raw runs stay local) with the session date in the message.

### 2.5 Acceptance criteria

| claim in the demo | backed by | pass |
|---|---|---|
| same model on both | U-parity: `cpu-stoikov check` + `fpga/hls csim` + board PYNQ check | 0 mismatches each |
| the setup is fair | C0, C1, C1s | CI contains 50% in all three |
| who wins | C3, 3 runs × 2 windows | CI excludes 50% in all 6 runs, same winner each time |
| by how much | C2 sweep + C3 | stated as "equivalent to N µs of extra latency" with the run-to-run spread |
| where the time goes | `timing.csv` from C3 | `invalid == 0`; stage medians stable to ±20% across runs |
| FPGA compute is fixed | B3 | cosim min = max, probe histogram a single bin |

---

## Order of work

| # | step | owner |
|---|---|---|
| 1 | U1 (proto offsets + fixtures): quick, and unblocks the FPGA board contestant | Connor |
| 2 | U5/U6 refactor + tests (`OrderManager`): needed before the FPGA board contestant reuses it | Micah/Lucas |
| 3 | `tests/integration.sh` I1–I5 + root `make check` | Connor |
| 4 | T1–T3 bench tooling; run C0, C2 on one machine | Connor |
| 5 | U2–U4 refactor + tests | Connor |
| 6 | network session: B4, C1, C1s, C5 | Connor + Lucas |
| 7 | FPGA session: B3, C3, C4 | Connor |
| 8 | final aggregate tables + sweep plot for the slides | everyone |
