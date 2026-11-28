# CPU vs FPGA market-making race

Two machines run the same Avellaneda-Stoikov + Cont-Stoikov-Talreja market maker and race each other on a live
replay of a real NASDAQ day. The exchange judges who reacts first on its own clock. Each contestant also reports
where its time went (receive, compute, send), so the demo shows both who won and why.

```
                 matching-engine/  (Laptop 1: exchange + scoreboard)
                    ▲  UDP, 32-byte messages  ▲
        cpu-stoikov/ (Laptop 2)          fpga/ (KV260: ARM + quote engine in fabric)
```

| folder | what | plan / docs |
|---|---|---|
| [matching-engine/](matching-engine/) | C++ exchange: LOBSTER replay, price-time matching, race judging, self-reported timing, live scoreboard, results analysis | [PLAN.md](matching-engine/PLAN.md), [README.md](matching-engine/README.md) |
| [cpu-stoikov/](cpu-stoikov/) | CPU contestant running the model, plus the Python model (calibration, parameter export) | [README.md](cpu-stoikov/README.md) |
| [fpga/](fpga/) | HLS quote engine, Vivado block design, cycle counter, board contestant | [PLAN.md](fpga/PLAN.md), [README.md](fpga/README.md) |

* **Two machines, two CPU contestants, live scoreboard:** [TWO_CPU_TEST.md](TWO_CPU_TEST.md)
* **Unit tests and benchmarking plan:** [TEST_AND_BENCHMARK_PLAN.md](TEST_AND_BENCHMARK_PLAN.md). Run them: `make test`, `make check`, `make integration`
* **Building for and running on the KV260:** [fpga/KV260_BUILD.md](fpga/KV260_BUILD.md)
* **What's done and what's left:** [STATUS.md](STATUS.md)

**Same model on both sides, by construction.** The CPU contestant compiles `fpga/hls/quote_engine.cpp`, the
file the FPGA synthesizes. Both load the same parameters: `cpu-stoikov/params/INTC_2012-06-21.hex` (committed; identical to the config packets at the top of the
FPGA's `stream_in.hex`). Both are checked
bit for bit against the Python golden model on 100,000 real INTC book updates.

## Quick start (one machine, macOS or Linux)

```bash
# 1. Python model + data (Python 3.11-3.13; numba doesn't support 3.15 yet)
cd cpu-stoikov/model
python3.11 -m venv .venv && .venv/bin/pip install -e '.[dev]'
scripts/download_lobster_sample.sh INTC MSFT AAPL 10          # -> data/lobster/ at the repo root

# 2. calibrate on INTC, export parameters + test vectors, run both bit-exact checks (FPGA csim + CPU)
.venv/bin/python scripts/export_fpga_vectors.py --data ../../data/lobster --ticker INTC
cd ../..

# 3. matching engine checks
make -C matching-engine test verify

# 4. local race with the scoreboard at http://localhost:8080, then the results table and plots
cpu-stoikov/scripts/race_local.sh
cpu-stoikov/model/.venv/bin/python matching-engine/analysis/compare.py output/race_local
```

Outputs (gitignored) go to `output/`, data to `data/`.
