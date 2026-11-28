// Moving one quote-engine packet into the fabric and its answer back out.
//
//   AxisFifoTransport  the real path on the KV260: AXI4-Stream FIFO IP (axi_fifo_mm_s, PG080) driven by
//                      memory-mapped register writes/reads. 8 words in (256-bit BOOK/PARAM/LUT packet),
//                      4 words out (128-bit answer). Width converters in the block design join/split the
//                      32-bit FIFO stream into the engine's 256/128-bit packets (word 0 = bits 31:0).
//   HlsModelTransport  the same packets through the HLS C model (quote_engine() from fpga/hls), so the
//                      packing code is tested on any machine without the board.
//   Probe              the cycle counter (fpga/probe/latency_probe.v): engine-only latency per packet.
//
// Register maps: AXI4-Stream FIFO per AMD PG080 (AXI4-Lite data interface); probe per fpga/PLAN.md s.4.
#pragma once
#include <cstdint>
#include <stdexcept>

#include "mmio.hpp"
#include "quote_engine.hpp"

namespace board {

// ---- AXI4-Stream FIFO (axi_fifo_mm_s) -----------------------------------------------------------
class AxisFifoTransport {
public:
    // Register offsets (PG080, "Register Space")
    static constexpr uint32_t ISR = 0x00, IER = 0x04, TDFR = 0x08, TDFV = 0x0C, TDFD = 0x10, TLR = 0x14;
    static constexpr uint32_t RDFR = 0x18, RDFO = 0x1C, RDFD = 0x20, RLR = 0x24, SRR = 0x28;
    static constexpr uint32_t RESET_KEY = 0xA5;

    AxisFifoTransport(uint64_t base, const std::string& dev = "/dev/mem", uint32_t spin_limit = 1u << 20)
        : io_(base, 0x1000, dev), spin_limit_(spin_limit) {
        io_.wr(TDFR, RESET_KEY);          // reset both FIFOs, clear interrupts, no interrupts used
        io_.wr(RDFR, RESET_KEY);
        io_.wr(ISR, 0xFFFFFFFFu);
        io_.wr(IER, 0);
        if (io_.rd(TDFV) < 8) throw std::runtime_error("AXI-Stream FIFO: transmit FIFO too small or not present at this address");
    }

    // One packet in, one packet out. Returns false on timeout or a malformed answer.
    bool xfer(const uint32_t in[8], uint32_t out[4]) {
        for (int i = 0; i < 8; ++i) io_.wr(TDFD, in[i]);
        io_.wr(TLR, 32);                  // bytes: starts the transmit, TLAST on the last beat
        uint32_t n = 0;
        while (io_.rd(RDFO) == 0)
            if (++n > spin_limit_) return false;
        const uint32_t bytes = io_.rd(RLR) & 0x7FFFFFu;     // must be read before RDFD
        if (bytes != 16) {                // drain whatever arrived, then report
            for (uint32_t i = 0; i < (bytes + 3) / 4; ++i) (void)io_.rd(RDFD);
            return false;
        }
        for (int i = 0; i < 4; ++i) out[i] = io_.rd(RDFD);
        return true;
    }

    const char* name() const { return "fpga (AXI-Stream FIFO)"; }

private:
    Mmio io_;
    uint32_t spin_limit_;
};

// ---- the HLS C model, same packets ---------------------------------------------------------------
class HlsModelTransport {
public:
    bool xfer(const uint32_t in[8], uint32_t out[4]) {
        pkt_in_t p;
        for (int k = 0; k < 8; ++k) set_w(p.data, k, int32_t(in[k]));
        p.last = true;
        s_in_.write(p);
        quote_engine(s_in_, s_out_);      // ap_ctrl_none engine: one call = one packet
        const pkt_out_t o = s_out_.read();
        for (int k = 0; k < 4; ++k) out[k] = uint32_t(get_w(o.data, k));
        return true;
    }
    const char* name() const { return "fpga C model"; }

private:
    hls::stream<pkt_in_t> s_in_;
    hls::stream<pkt_out_t> s_out_;
};

// ---- cycle counter (fpga/probe/latency_probe.v) --------------------------------------------------
class Probe {
public:
    static constexpr uint32_t CTRL = 0x00, CNT_LO = 0x04, CNT_HI = 0x08, LAST_LAT = 0x0C, LAST_SEQ = 0x10, COUNT = 0x14;
    static constexpr uint32_t MIN = 0x18, MAX = 0x1C, SUM_LO = 0x20, SUM_HI = 0x24, CLK_KHZ = 0x28, HIST = 0x80;
    static constexpr int HIST_BINS = 33;   // 0..31 cycles, bin 32 = 32 or more
    static constexpr uint32_t CTRL_CLEAR = 1, CTRL_ENABLE = 2;

    Probe(uint64_t base, const std::string& dev = "/dev/mem") : io_(base, 0x1000, dev) {
        clk_khz_ = io_.rd(CLK_KHZ);
        if (clk_khz_ == 0 || clk_khz_ > 1000000) throw std::runtime_error("cycle counter not found (CLK_KHZ = " + std::to_string(clk_khz_) + ")");
        clear();
    }
    void clear() { io_.wr(CTRL, CTRL_CLEAR | CTRL_ENABLE); io_.wr(CTRL, CTRL_ENABLE); }
    uint32_t clk_khz() const { return clk_khz_; }
    uint32_t last_seq() const { return io_.rd(LAST_SEQ); }
    uint32_t last_lat() const { return io_.rd(LAST_LAT); }
    uint32_t count() const { return io_.rd(COUNT); }
    uint32_t min() const { return io_.rd(MIN); }
    uint32_t max() const { return io_.rd(MAX); }
    uint64_t sum() const { const uint64_t lo = io_.rd(SUM_LO); return lo | (uint64_t(io_.rd(SUM_HI)) << 32); }
    uint32_t hist(int bin) const { return io_.rd(HIST + 4u * uint32_t(bin)); }
    uint64_t counter() const { const uint64_t lo = io_.rd(CNT_LO); return lo | (uint64_t(io_.rd(CNT_HI)) << 32); }   // LO latches HI

private:
    Mmio io_;
    uint32_t clk_khz_ = 0;
};

}  // namespace board
