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
    ol = Overlay(bit)                     # downloads the bitstream; PYNQ also sets PL0 from the .hwh, but on Kria
    print("loaded", bit)                  # it lands on 200 MHz (the firmware's IOPLL is 1000 MHz; error-log E9)
    print("IP blocks:", ", ".join(sorted(ol.ip_dict)))
    probe = MMIO(PROBE_BASE, 0x1000)
    clk_khz = probe.read(0x28)
    print(f"cycle counter: CLK_KHZ = {clk_khz} (the clock the bitstream met timing at); counter = {probe.read(0x04)}")
    clock_ok = set_pl_clock(clk_khz / 1000.0, probe)
    fifo = MMIO(FIFO_BASE, 0x1000)
    fifo.write(0x08, 0xA5)                # reset transmit FIFO
    print(f"AXI-Stream FIFO: transmit vacancy = {fifo.read(0x0C)} words")
    ok = 0 < clk_khz < 1_000_000 and fifo.read(0x0C) > 0
    print("OK" if ok and clock_ok else "FAIL: " + ("PL clock does not match CLK_KHZ" if ok else
                                                  "registers not where expected (check the address editor in Vivado)"))
    return 0 if ok and clock_ok else 1


def set_pl_clock(target_mhz: float, probe) -> bool:
    """Sets PL0 as close to target_mhz as the PS can make, never above it (above = past timing closure),
    then checks the fabric really runs there by timing the cycle counter against the ARM clock."""
    import time
    from pynq.ps import Clocks
    import warnings
    ask = target_mhz
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")              # PYNQ warns when it rounds to the closest divider
        for _ in range(8):
            Clocks.fclk0_mhz = ask
            got = Clocks.fclk0_mhz
            if got <= target_mhz * 1.0005:
                break
            ask = got * 0.9                          # it rounded up (e.g. 300 -> 333.3): ask for less
    print(f"PL clock 0: asked {target_mhz:.3f} MHz, set {got:.3f} MHz")
    time.sleep(0.05)                                 # let the new clock settle (first reading after a switch is off)
    c0, t0 = probe.read(0x04), time.perf_counter()
    time.sleep(1.0)
    c1, t1 = probe.read(0x04), time.perf_counter()
    measured = ((c1 - c0) & 0xFFFFFFFF) / (t1 - t0) / 1e6
    print(f"cycle counter measures {measured:.3f} MHz")
    if got > target_mhz * 1.0005:
        print("WARNING: could not get at or below the timing-closed clock")
        return False
    if abs(got - target_mhz) / target_mhz > 0.01 or abs(measured - target_mhz) / target_mhz > 0.01:
        print(f"WARNING: the fabric runs at {measured:.1f} MHz but the bitstream reports {target_mhz:.1f} MHz:"
              " ns figures would be wrong (rebuild with pl_mhz set to a clock this board can make)")
        return False
    return True


if __name__ == "__main__":
    raise SystemExit(main())
