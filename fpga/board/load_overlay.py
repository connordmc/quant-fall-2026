#!/usr/bin/env python3
"""Programs the KV260 fabric with the quote-engine overlay and sets the PL clock (Kria-PYNQ).

    sudo -E python3 load_overlay.py overlay/quote_engine.bit        # .hwh must sit next to the .bit

The fabric stays programmed after this exits, so board_contestant can then use it through /dev/mem.
It prints the PL clock and checks that the cycle counter and the AXI-Stream FIFO answer at the
addresses board_contestant expects.
"""
import sys

from pynq import MMIO, Overlay

FIFO_BASE, PROBE_BASE = 0xA0000000, 0xA0010000


def main() -> int:
    bit = sys.argv[1] if len(sys.argv) > 1 else "overlay/quote_engine.bit"
    ol = Overlay(bit)                     # downloads the bitstream and sets PL clocks from the .hwh
    print("loaded", bit)
    print("IP blocks:", ", ".join(sorted(ol.ip_dict)))
    try:
        from pynq.ps import Clocks
        print(f"PL clock 0: {Clocks.fclk0_mhz:.3f} MHz")
    except Exception as e:                # older/newer PYNQ: not fatal
        print("could not read the PL clock:", e)
    probe = MMIO(PROBE_BASE, 0x1000)
    clk_khz = probe.read(0x28)
    print(f"cycle counter: CLK_KHZ = {clk_khz} (build-time value); counter = {probe.read(0x04)}")
    fifo = MMIO(FIFO_BASE, 0x1000)
    fifo.write(0x08, 0xA5)                # reset transmit FIFO
    print(f"AXI-Stream FIFO: transmit vacancy = {fifo.read(0x0C)} words")
    ok = 0 < clk_khz < 1_000_000 and fifo.read(0x0C) > 0
    print("OK" if ok else "FAIL: registers not where expected (check the address editor in Vivado)")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
