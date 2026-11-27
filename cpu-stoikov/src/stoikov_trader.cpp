// CPU contestant running the Avellaneda-Stoikov + Cont-Stoikov-Talreja market maker.
//
//   stoikov_trader --name cpu --exchange 127.0.0.1:9000 --params ../output/fpga_vectors/stream_in.hex
//                  [--qty 100] [--duration 70] [--delay-ns 0] [--no-mm] [--timing-every 1]
//                  [--core N] [--rt PRIO] [--mlock] [--busy-poll US] [--kernel-ts]   (latency tuning, Linux)
//
// Per market update (Tob 0x10; 0x11 only refreshes the book, as the race rules require):
//   inv  = position / qty in lots
//   quote_core(best bid, best ask, bid qty, ask qty, inv)  -> desired bid / ask (-1 = don't quote)
//   per side: an order already resting at the desired price is kept (queue priority); otherwise the
//   resting order is cancelled and a post-only GTC order is placed at the desired price.
//   Cancels and new orders go out in ONE send_batch (sendmmsg on Linux).
// Stale quote (Flash 0x12): one IOC on the opposite side immediately, before anything else.
//
// quote_core is the FPGA engine's datapath (fpga/hls/quote_engine.cpp, included below so the compiler
// can inline it), so this contestant and the FPGA compute bit-identical quotes from the same parameters.
//
// After the orders for an update are handed to the kernel, a 32-byte Timing message reports where the
// time went (kernel rx -> input ready, compute, -> sent, total). It goes out after the orders, so it
// never delays them, and the exchange never uses it for judging (see matching-engine/include/proto.hpp).
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <string>

#include "net.hpp"
#include "proto.hpp"
#include "util.hpp"
#include "stoikov.hpp"
#include "quote_engine.cpp"   // unity build: lets quote_core inline into the hot path

using namespace proto;

namespace {

volatile std::sig_atomic_t g_stop = 0;
void on_signal(int) { g_stop = 1; }

struct SideState { uint32_t coid = 0, px = 0, left = 0; bool live = false; };

struct Config {
    std::string name = "cpu-stoikov", host = "127.0.0.1", params = "../output/fpga_vectors/stream_in.hex";
    uint16_t port = 9000;
    uint64_t delay_ns = 0;
    uint32_t qty = 100, timing_every = 1;
    double duration = 70;
    int core = -1, rt = 0, busy_poll = 0;
    bool mlock = false, kernel_ts = false, no_mm = false;
};

class Trader {
public:
    Trader(const Config& c, const stoikov::Model& m) : c_(c), m_(m), ex_(util::make_addr(c.host, c.port)) {
        fd_ = util::udp_socket("0.0.0.0", 0, 4 << 20, c.busy_poll);
        connected_ = net::connect_udp(fd_, ex_);
        if (c.kernel_ts && !net::enable_rx_timestamps(fd_))
            std::fprintf(stderr, "%s: kernel timestamps unavailable\n", c.name.c_str());
    }

    bool login(double timeout_s = 60.0) {
        Hello h{};
        h.type = MSG_HELLO;
        h.len = MSG_SIZE;
        h.md_port = util::bound_port(fd_);
        std::memcpy(h.name, c_.name.data(), std::min(c_.name.size(), sizeof(h.name)));
        const uint64_t until = util::now_ns() + uint64_t(timeout_s * 1e9);
        uint64_t next_send = 0;
        while (util::now_ns() < until && !g_stop) {
            if (util::now_ns() >= next_send) {
                const void* p = &h;
                net::send_batch(fd_, &p, sizeof(h), 1, connected_ ? nullptr : &ex_);
                next_send = util::now_ns() + 200000000ull;
            }
            ExecReport r;
            if (::recv(fd_, &r, sizeof(r), MSG_DONTWAIT) == ssize_t(sizeof(r)) && r.type == MSG_HELLO_ACK) {
                std::printf("%s: registered as contestant %u\n", c_.name.c_str(), r.reason);
                std::fflush(stdout);
                return true;
            }
        }
        return false;
    }

    void run() {
        const uint64_t end = util::now_ns() + uint64_t(c_.duration * 1e9);
        Tob latest{};
        while (!g_stop) {
            const int n = rx_.recv_batch(fd_, buf_, net::MAX_BATCH);
            if (n > 0) {
                const uint64_t t_user = util::now_ns();
                uint64_t t_in = 0;
                bool act = false;
                for (int i = 0; i < n; ++i) {
                    if (buf_[i].len != ssize_t(MSG_SIZE)) continue;
                    uint16_t type;
                    std::memcpy(&type, buf_[i].buf, sizeof(type));
                    if (type == MSG_FLASH) {                 // stale quote: fire first, think later
                        Flash f;
                        std::memcpy(&f, buf_[i].buf, sizeof(f));
                        snipe(f, buf_[i].kernel_ts ? buf_[i].kernel_ts : t_user);
                        continue;
                    }
                    if (type >= MSG_ACK) {
                        ExecReport r;
                        std::memcpy(&r, buf_[i].buf, sizeof(r));
                        on_report(r);
                        continue;
                    }
                    Tob t;
                    std::memcpy(&t, buf_[i].buf, sizeof(t));
                    if ((t.type != MSG_TOB && t.type != MSG_TOB_CONTESTANT) || t.seq < latest.seq) continue;
                    latest = t;
                    if (t.type == MSG_TOB) {
                        act = true;
                        t_in = buf_[i].kernel_ts ? buf_[i].kernel_ts : t_user;
                    }
                }
                if (act && !c_.no_mm) {
                    ++md_count_;
                    on_tob(latest, t_in);
                }
            }
            if (((++loops_) & 0xFFF) == 0 && util::now_ns() >= end) break;
        }
        report();
    }

private:
    // ---- hot path ------------------------------------------------------------------------------
    void on_tob(const Tob& t, uint64_t t_in) {
        if (t.bid == NO_PRICE || t.ask == NO_PRICE || t.ask <= t.bid) return;
        const int32_t inv = stoikov::inv_lots(position_, c_.qty);
        const uint64_t t0 = util::now_ns();
        const Quote q = quote_core(int32_t(t.bid), int32_t(t.ask), stoikov::clamp_qty(t.bid_qty),
                                   stoikov::clamp_qty(t.ask_qty), inv, m_.p, m_.lut);
        const uint64_t t1 = util::now_ns();
        compute_.add(t1 - t0);
        ++quotes_;
        n_out_ = 0;
        plan(bid_, SIDE_BUY, q.bid > 0 ? uint32_t(q.bid) : 0, t.seq);
        plan(ask_, SIDE_SELL, q.ask > 0 ? uint32_t(q.ask) : 0, t.seq);
        if (!n_out_) return;
        util::spin_ns(c_.delay_ns);
        const uint64_t t_out = util::now_ns();
        const void* ptrs[4];
        for (int i = 0; i < n_out_; ++i) {
            std::memcpy(out_[i] + 24, &t_out, sizeof(t_out));    // client_ts at offset 24 in NewOrder and Cancel
            ptrs[i] = out_[i];
        }
        net::send_batch(fd_, ptrs, MSG_SIZE, n_out_, connected_ ? nullptr : &ex_);
        const uint64_t t_sent = util::now_ns();
        t2t_.add(t_sent - t_in);
        if (t_in != t0) in_.add(t0 - t_in);
        out_h_.add(t_sent - t1);
        send_timing(t.seq, t0 - t_in, t1 - t0, t_sent - t1, t_sent - t_in);
    }

    // Keep an order already at the desired price (its queue position is the point); otherwise cancel it
    // and post a new post-only order at the desired price.
    void plan(SideState& s, uint8_t side, uint32_t desired, uint32_t seq) {
        if (s.live && desired && s.px == desired) return;
        if (s.live) {
            Cancel x{};
            x.type = MSG_CANCEL; x.len = MSG_SIZE; x.client_order_id = s.coid; x.trigger_seq = seq;
            std::memcpy(out_[n_out_++], &x, MSG_SIZE);
            ++cancels_;
            s.live = false;
        }
        if (!desired) return;
        s = SideState{++next_coid_, desired, c_.qty, true};
        side_of_[s.coid & 4095] = side;
        NewOrder o{};
        o.type = MSG_NEW; o.len = MSG_SIZE; o.client_order_id = s.coid; o.trigger_seq = seq;
        o.price = desired; o.qty = c_.qty; o.side = side; o.tif = TIF_GTC; o.post_only = 1;
        std::memcpy(out_[n_out_++], &o, MSG_SIZE);
        ++orders_;
    }

    // One IOC at the stale price, opposite side. No model is involved: the race is pure reaction time.
    void snipe(const Flash& f, uint64_t t_in) {
        const uint64_t t0 = util::now_ns();
        const uint32_t coid = ++next_coid_;
        const uint8_t side = f.side == SIDE_SELL ? SIDE_BUY : SIDE_SELL;
        side_of_[coid & 4095] = side;
        NewOrder o{};
        o.type = MSG_NEW; o.len = MSG_SIZE; o.client_order_id = coid; o.trigger_seq = f.seq;
        o.price = f.price; o.qty = f.qty; o.side = side; o.tif = TIF_IOC; o.post_only = 0;
        util::spin_ns(c_.delay_ns);
        o.client_ts = util::now_ns();
        const void* p = &o;
        net::send_batch(fd_, &p, MSG_SIZE, 1, connected_ ? nullptr : &ex_);
        const uint64_t t_sent = util::now_ns();
        snipe_t2t_.add(t_sent - t_in);
        ++snipes_;
        send_timing(f.seq, t0 - t_in, 0, t_sent - t0, t_sent - t_in);
    }

    void send_timing(uint32_t seq, uint64_t in_ns, uint64_t compute_ns, uint64_t out_ns, uint64_t total_ns) {
        if (!c_.timing_every || (++timing_n_ % c_.timing_every) != 0) return;
        auto u32 = [](uint64_t v) { return v > 0xFFFFFFFFull ? 0xFFFFFFFFu : uint32_t(v); };
        Timing m{MSG_TIMING, uint16_t(MSG_SIZE), seq, u32(in_ns), u32(compute_ns), u32(out_ns), u32(total_ns), 0, 0};
        const void* p = &m;
        net::send_batch(fd_, &p, MSG_SIZE, 1, connected_ ? nullptr : &ex_);
    }

    void on_report(const ExecReport& r) {
        const uint8_t side = side_of_[r.client_order_id & 4095];
        SideState& s = side == SIDE_BUY ? bid_ : ask_;
        const bool current = s.live && s.coid == r.client_order_id;
        switch (r.type) {
            case MSG_FILL:
                ++fills_;
                position_ += (side == SIDE_BUY ? 1 : -1) * int64_t(r.qty);
                if (current) { s.left = r.leaves; if (!r.leaves) s.live = false; }
                break;
            case MSG_REJECT:
                ++rejects_;
                if (current) s.live = false;
                break;
            case MSG_CANCELLED:
                if (current) s.live = false;
                break;
            default: break;
        }
    }

    void report() const {
        auto f = [](const util::Histogram& h, double p) { return util::fmt_ns(double(h.percentile(p))); };
        std::printf("%s: md %llu, quotes %llu, orders %llu, cancels %llu, rejects %llu, fills %llu, position %+lld\n",
                    c_.name.c_str(), (unsigned long long)md_count_, (unsigned long long)quotes_, (unsigned long long)orders_,
                    (unsigned long long)cancels_, (unsigned long long)rejects_, (unsigned long long)fills_, (long long)position_);
        std::printf("%s: compute (quote_core) p50 %s p99 %s p99.9 %s max %s\n", c_.name.c_str(), f(compute_, 50).c_str(),
                    f(compute_, 99).c_str(), f(compute_, 99.9).c_str(), util::fmt_ns(double(compute_.max())).c_str());
        std::printf("%s: tick-to-trade in process (%s -> orders handed to kernel): p50 %s p99 %s p99.9 %s (n=%llu)\n",
                    c_.name.c_str(), c_.kernel_ts ? "kernel rx timestamp" : "user rx", f(t2t_, 50).c_str(), f(t2t_, 99).c_str(),
                    f(t2t_, 99.9).c_str(), (unsigned long long)t2t_.count());
        std::printf("%s: stages p50: in %s, compute %s, out %s\n", c_.name.c_str(), f(in_, 50).c_str(), f(compute_, 50).c_str(),
                    f(out_h_, 50).c_str());
        if (snipes_)
            std::printf("%s: stale quotes answered %llu, tick-to-trade p50 %s p99 %s\n", c_.name.c_str(),
                        (unsigned long long)snipes_, f(snipe_t2t_, 50).c_str(), f(snipe_t2t_, 99).c_str());
    }

    Config c_;
    stoikov::Model m_;
    sockaddr_in ex_;
    int fd_ = -1;
    bool connected_ = false;
    net::Receiver rx_;
    net::Rx buf_[net::MAX_BATCH];
    alignas(64) unsigned char out_[4][MSG_SIZE];
    int n_out_ = 0;
    uint64_t loops_ = 0, timing_n_ = 0;
    uint32_t next_coid_ = 0;
    SideState bid_, ask_;
    uint8_t side_of_[4096] = {};
    int64_t position_ = 0;
    uint64_t md_count_ = 0, quotes_ = 0, orders_ = 0, cancels_ = 0, rejects_ = 0, fills_ = 0, snipes_ = 0;
    util::Histogram compute_, t2t_, in_, out_h_, snipe_t2t_;
};

static_assert(offsetof(NewOrder, client_ts) == 24 && offsetof(Cancel, client_ts) == 24, "client_ts offset");

}  // namespace

int main(int argc, char** argv) {
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    Config c;
    for (int i = 1; i < argc; ++i) {
        std::string k = argv[i];
        auto v = [&]() -> std::string { if (i + 1 >= argc) { std::fprintf(stderr, "missing value for %s\n", k.c_str()); std::exit(2); } return argv[++i]; };
        if (k == "--name") c.name = v();
        else if (k == "--exchange") { const std::string s = v(); const auto p = s.find(':'); c.host = s.substr(0, p); c.port = uint16_t(std::atoi(s.c_str() + p + 1)); }
        else if (k == "--params") c.params = v();
        else if (k == "--delay-ns") c.delay_ns = std::strtoull(v().c_str(), nullptr, 10);
        else if (k == "--qty") c.qty = uint32_t(std::atoi(v().c_str()));
        else if (k == "--duration") c.duration = std::atof(v().c_str());
        else if (k == "--timing-every") c.timing_every = uint32_t(std::atoi(v().c_str()));
        else if (k == "--core") c.core = std::atoi(v().c_str());
        else if (k == "--rt") c.rt = std::atoi(v().c_str());
        else if (k == "--mlock") c.mlock = true;
        else if (k == "--busy-poll") c.busy_poll = std::atoi(v().c_str());
        else if (k == "--kernel-ts") c.kernel_ts = true;
        else if (k == "--no-mm") c.no_mm = true;
        else { std::fprintf(stderr, "unknown option %s\n", k.c_str()); return 2; }
    }
    if (!c.qty) { std::fprintf(stderr, "--qty must be > 0\n"); return 2; }
    try {
        const stoikov::Model m = stoikov::load_model(c.params);
        std::printf("%s: model C_INV %d C_HALF %d Q_RECIP %d MAX_POS %d lots (%u shares/lot), LUT %d entries\n",
                    c.name.c_str(), m.p.c_inv, m.p.c_half, m.p.q_recip, m.p.max_pos, c.qty, m.lut_entries);
        if (c.kernel_ts) util::use_realtime_clock(true);
        if (c.core >= 0) std::printf("%s: %s\n", c.name.c_str(), util::pin_to_core(c.core) ? ("pinned to core " + std::to_string(c.core)).c_str() : "core pinning unavailable (Linux only)");
        const std::string rt = util::realtime_setup(c.rt, c.mlock);
        if (!rt.empty()) std::printf("%s: %s\n", c.name.c_str(), rt.c_str());
        Trader t(c, m);
        if (!t.login()) { std::fprintf(stderr, "%s: no answer from exchange\n", c.name.c_str()); return 1; }
        t.run();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "stoikov_trader: %s\n", e.what());
        return 1;
    }
    return 0;
}
