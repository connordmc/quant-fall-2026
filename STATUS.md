# Status and what's left (2026-11-28)

## Done and verified on the Mac

* **Matching engine:** replay matches LOBSTER 100%; race judging, self-reported timing, latency slider, scoreboard with
  "where the time goes"; `serve.sh` for multi-machine races.
* **CPU Stoikov contestant:** bit-exact with the Python model (100k INTC updates), ~2 ns per quote; `contestant.sh` for any machine.
* **Shared contestant code:** socket loop, order manager, snipes and Timing reports are one implementation
  (`cpu-stoikov/include/contestant.hpp`) used by both the CPU trader and the FPGA board program.
* **FPGA board contestant** (`fpga/board/`): compiles; bit-exact through the HLS C model; races correctly against the CPU contestant.
* **Cycle counter RTL** (`fpga/probe/`): lint clean, testbench passes in Verilator.
* **KV260 build path written:** aarch64 container for the board program, Vivado container + scripts for HLS/bitstream,
  block design with the FIFO + probe, overlay loader. Step by step: [fpga/KV260_BUILD.md](fpga/KV260_BUILD.md).
* **Tests:** `make test` (6 unit suites + RTL sim), `make check` (+ bit-exact checks, Python tests), `make integration` (6 scripted races).
  Details: [TEST_AND_BENCHMARK_PLAN.md](TEST_AND_BENCHMARK_PLAN.md).

## Left that does NOT need the KV260

### Needs only laptops

| # | task | who | effort | doc |
|---|---|---|---|---|
| 1 | **Two-laptop scoreboard run** on real hardware (Ethernet or hotspot) | Connor + Lucas | 1 h | [TWO_CPU_TEST.md](TWO_CPU_TEST.md) |
| 2 | **Fairness check**: both contestants off the exchange machine, then swap cables (C1, C1s) | Connor + Lucas | 1 h + a switch | TEST_AND_BENCHMARK_PLAN 2.2 |
| 3 | ✅ **Bench tooling** written and tested (local, sweep, remote with rejoining contestants); per-message latency bench with no networking | Connor | done | TEST_AND_BENCHMARK_PLAN 2.3, 2.3b |
| 4 | Run C0 (local fairness) and C2 (handicap sweep) with the tooling: the calibration curve for the slides; `make -C fpga/board latency` on Laptop 2 | Connor | 2 h | 2.3b |
| 5 | **Laptop 2 on Linux + tuned** (`linux_tune.sh`, `--core --busy-poll --kernel-ts --mlock`), C5 tuned vs untuned | Micah / Lucas | half a day | cpu-stoikov/README |
| 6 | Scoreboard with 3 contestants (CPU, ARM-software, FPGA): check the layout | Connor | 30 min | matching-engine/PLAN 6.4 |
| 7 | Build the board program in the container: start Docker Desktop, `fpga/docker/build_board.sh` | Connor | 10 min | KV260_BUILD 1 |
| 8 | Demo script (`DEMO.md`), slides (sweep plot, compute histogram, breakdown), backup screen recording | everyone | 1 day | matching-engine/PLAN 7 |
| 9 | Optional: exchange on a Linux box (lower noise for everyone) | Connor | 2 h | matching-engine/PLAN 6.5 |

### Needs Vivado/Vitis on an x86 Linux machine, but not the board

| # | task | effort | doc |
|---|---|---|---|
| 10 | **Install Vivado/Vitis 2023.2** (the long pole: start it first) | half a day, mostly download | KV260_BUILD 2 |
| 11 | HLS synthesis: II = 1, fixed latency, timing estimate; **the first numbers for the latency report** | 1 h | KV260_BUILD 3 |
| 12 | C/RTL co-simulation on 2k vectors | 1 h | KV260_BUILD 3 |
| 13 | Probe testbench in xsim (already passes in Verilator) | 15 min | KV260_BUILD 3 |
| 14 | **Block design + bitstream**: first run of an untested Tcl, expect fixes; post-route timing | half a day | KV260_BUILD 3 |
| 15 | Fill the static half of `fpga/reports/latency_report.md` (csynth, cosim, WNS, utilization) | 1 h | fpga/PLAN 3 |
| 16 | Optional phase B: order manager + FILL packets in HLS | 2–3 days | fpga/PLAN 5 |

## Needs the KV260

| task | doc |
|---|---|
| Board setup: Kria Ubuntu + Kria-PYNQ, static IP | KV260_BUILD 4 |
| `load_overlay.py`, then `board_contestant --engine pl --selftest`: bit-exact on hardware, cycle-counter histogram, PS↔PL round trip | KV260_BUILD 5 |
| **Per-message FPGA latency with no networking**: `board_contestant --engine pl --latency-bench` (single + burst), plus `--engine sw` on the ARM | KV260_BUILD 5 |
| ILA cross-check of the cycle counter (one screenshot) | fpga/PLAN 4 |
| Races: CPU vs FPGA (C3), CPU vs ARM software (C4), 3 runs × 2 windows | TEST_AND_BENCHMARK_PLAN 2.2 |
| Fill the measured half of the latency report | fpga/PLAN 3 |

## Order I'd suggest

1. Today: start the Vivado install (#10) and Docker (#7); they run in the background.
2. Two-laptop run (#1) and the fairness check (#2) with Lucas.
3. Bench tooling (#3, #4) while Vivado installs.
4. HLS + bitstream (#11–#14), then the board.
5. Slides and rehearsals (#8) last, from the bench outputs.
