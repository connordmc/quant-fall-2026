// Avellaneda-Stoikov + Cont-Stoikov-Talreja model for the CPU contestant.
//
// The quote itself is NOT reimplemented here: it is quote_core() from fpga/hls/quote_engine.cpp, the
// exact source the FPGA synthesizes (compiled for the CPU through fpga/hls/hls_compat.hpp). The model's
// parameters come from the same file the FPGA is configured from: the PARAM + LUT packets at the top of
// output/fpga_vectors/stream_in.hex (written by cpu-stoikov/model/scripts/export_fpga_vectors.py).
// Same source + same parameters = bit-identical quotes on both contestants.
#pragma once
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <string>

#include "quote_engine.hpp"

namespace stoikov {

constexpr int LUT_SIZE = 1 << (2 * QE_LUT_BITS);

struct Model {
    QuoteParams p{0, 0, 0, 0};
    int32_t lut[LUT_SIZE] = {};
    int lut_entries = 0;
    bool have_params = false;
};

// One hex line = `words` 32-bit words, most significant word first (hftmodel/fpga.py _hexline).
inline bool parse_hex_line(const std::string& line, int32_t* w, int words) {
    if (int(line.size()) < 8 * words) return false;
    for (int i = 0; i < words; ++i)
        w[words - 1 - i] = int32_t(uint32_t(std::stoul(line.substr(size_t(8 * i), 8), nullptr, 16)));
    return true;
}

// Reads the configuration packets (PARAM, LUT) from a stream_in.hex, stopping at the first BOOK packet.
inline Model load_model(const std::string& path) {
    std::ifstream f(path);
    if (!f) throw std::runtime_error("cannot open model parameters " + path +
                                     " (run cpu-stoikov/model/scripts/export_fpga_vectors.py first)");
    Model m;
    std::string line;
    int32_t w[8];
    while (std::getline(f, line)) {
        if (!parse_hex_line(line, w, 8)) continue;
        const int type = w[0] & 0xFF;
        if (type == QE_TYPE_BOOK) break;
        if (type == QE_TYPE_PARAM) {
            m.p = QuoteParams{w[1], w[2], w[3], w[4]};
            m.have_params = true;
        } else if (type == QE_TYPE_LUT) {
            m.lut[w[1] & (LUT_SIZE - 1)] = w[2];
            ++m.lut_entries;
        }
    }
    if (!m.have_params || m.lut_entries != LUT_SIZE)
        throw std::runtime_error(path + ": expected 1 PARAM and " + std::to_string(LUT_SIZE) + " LUT packets, got " +
                                 std::to_string(int(m.have_params)) + " and " + std::to_string(m.lut_entries));
    return m;
}

// Inventory in lots (the model's unit), rounded half away from zero. The FPGA board contestant must use
// the same rule, or the two contestants will quote differently with the same position.
inline int32_t inv_lots(int64_t position_shares, uint32_t lot) {
    const int64_t l = int64_t(lot);
    const int64_t r = position_shares >= 0 ? (position_shares + l / 2) / l : -((-position_shares + l / 2) / l);
    return int32_t(r);
}

inline int32_t clamp_qty(uint32_t q) { return q > uint32_t(INT32_MAX) ? INT32_MAX : int32_t(q); }

}  // namespace stoikov
