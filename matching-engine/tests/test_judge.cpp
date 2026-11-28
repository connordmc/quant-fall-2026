// Unit tests for include/judge.hpp: race judging and the self-reported timing join.
#include <cstdint>
#include <memory>

#include "check.hpp"
#include "judge.hpp"

using judge::Judge;
using judge::Lane;
using judge::TimingStatus;

namespace {

// Lanes are ~1.5 MB each: keep them on the heap.
struct Fixture {
    Judge j;
    std::unique_ptr<Lane> a = std::make_unique<Lane>(), b = std::make_unique<Lane>(), c = std::make_unique<Lane>();
};

proto::Timing timing(uint32_t seq, uint32_t total) {
    proto::Timing m{};
    m.type = proto::MSG_TIMING;
    m.len = proto::MSG_SIZE;
    m.trigger_seq = seq;
    m.total_ns = total;
    return m;
}

void earliest_arrival_wins_quote_race() {
    Fixture f;
    const uint32_t s = f.j.open(false);
    Judge::sent(*f.a, s, 100);
    Judge::sent(*f.b, s, 110);              // B was sent the update later...
    const auto ra = f.j.react(1, *f.a, s, 200);
    const auto rb = f.j.react(2, *f.b, s, 205);
    CHECK(ra.counted && ra.has_latency && ra.latency_ns == 100);
    CHECK(!ra.in_race && ra.new_race_winner == 0);       // alone so far: no race yet
    CHECK(rb.counted && rb.latency_ns == 95);            // ...and reacted faster, but arrived later
    CHECK(rb.in_race && rb.new_race_winner == 1);        // the race is scored now, A wins by arrival
    CHECK(f.j.info(s)->first == 1 && f.j.info(s)->raced);
}

void only_first_message_counts() {
    Fixture f;
    const uint32_t s = f.j.open(false);
    Judge::sent(*f.a, s, 100);
    CHECK(f.j.react(1, *f.a, s, 150).counted);
    const auto again = f.j.react(1, *f.a, s, 160);       // its cancel after the new order, same trigger
    CHECK(!again.counted && !again.has_latency);
    CHECK(f.a->reaction_ns[s % judge::RING] == 50);      // the first reaction is kept
}

void third_reactor_joins_without_rescoring() {
    Fixture f;
    const uint32_t s = f.j.open(false);
    for (Lane* l : {f.a.get(), f.b.get(), f.c.get()}) Judge::sent(*l, s, 0);
    f.j.react(2, *f.b, s, 10);
    CHECK(f.j.react(1, *f.a, s, 20).new_race_winner == 2);
    const auto rc = f.j.react(3, *f.c, s, 30);
    CHECK(rc.in_race && rc.new_race_winner == 0);        // races counted once, won once
}

void out_of_window_seqs_ignored() {
    Fixture f;
    const uint32_t s1 = f.j.open(false);
    Judge::sent(*f.a, s1, 1);
    CHECK(!f.j.react(1, *f.a, 0, 5).counted);            // seq 0 is "no trigger"
    CHECK(!f.j.react(1, *f.a, s1 + 1, 5).counted);       // not issued yet
    for (uint32_t k = 0; k < judge::RING; ++k) f.j.open(false);
    CHECK(f.j.info(s1) == nullptr);                      // more than RING updates ago
    CHECK(!f.j.react(1, *f.a, s1, 5).counted);
    CHECK(!f.j.react(0, *f.a, f.j.seq(), 5).counted);    // id 0 is not a contestant
    CHECK(!f.j.react(judge::MAX_ID + 1, *f.a, f.j.seq(), 5).counted);
}

void flash_records_first_but_no_quote_race() {
    Fixture f;
    const uint32_t s = f.j.open(true);
    CHECK(f.j.is_flash(s) && !f.j.is_flash(s + 1));
    Judge::sent(*f.a, s, 0);
    Judge::sent(*f.b, s, 0);
    const auto rb = f.j.react(2, *f.b, s, 7);
    const auto ra = f.j.react(1, *f.a, s, 9);
    CHECK(rb.flash && ra.flash && rb.latency_ns == 7 && ra.latency_ns == 9);
    CHECK(!ra.in_race && ra.new_race_winner == 0);       // the fill decides stale-quote winners
    CHECK(f.j.info(s)->first == 2);
}

void no_latency_for_updates_never_sent() {
    Fixture f;
    const uint32_t s = f.j.open(false);
    Judge::sent(*f.a, s, 100);
    // same ring slot one lap later, never sent to A (e.g. A wasn't registered yet)
    for (uint32_t k = 0; k < judge::RING; ++k) f.j.open(false);
    const uint32_t later = s + judge::RING;
    CHECK(later % judge::RING == s % judge::RING);
    const auto r = f.j.react(1, *f.a, later, 500);
    CHECK(r.counted && !r.has_latency);                  // stale send time from the old lap is not used
    // arrival before the send time (clock mix-up) is not a latency either
    const uint32_t s2 = f.j.open(false);
    Judge::sent(*f.b, s2, 1000);
    CHECK(!f.j.react(2, *f.b, s2, 900).has_latency);
}

void timing_join_ok_invalid_unmatched() {
    Fixture f;
    const uint32_t s = f.j.open(false);
    Judge::sent(*f.a, s, 1000);
    f.j.react(1, *f.a, s, 1000 + 40000);                 // exchange measured 40 us
    auto ok = f.j.join(1, *f.a, timing(s, 6000));        // contestant spent 6 us
    CHECK(ok.status == TimingStatus::OK && ok.reaction_ns == 40000 && ok.network_ns == 34000);
    CHECK(ok.first && !ok.flash);
    auto eq = f.j.join(1, *f.a, timing(s, 40000));       // equal is allowed (zero network)
    CHECK(eq.status == TimingStatus::OK && eq.network_ns == 0);
    auto bad = f.j.join(1, *f.a, timing(s, 40001));      // longer than the exchange saw: impossible
    CHECK(bad.status == TimingStatus::INVALID && bad.network_ns == -1);
    CHECK(f.j.join(1, *f.a, timing(0, 1)).status == TimingStatus::UNMATCHED);
    CHECK(f.j.join(1, *f.a, timing(s + 1, 1)).status == TimingStatus::UNMATCHED);
    CHECK(f.j.join(2, *f.b, timing(s, 1)).status == TimingStatus::UNMATCHED);   // B never reacted
}

void timing_join_flash_and_second_place() {
    Fixture f;
    const uint32_t s = f.j.open(true);
    Judge::sent(*f.a, s, 0);
    Judge::sent(*f.b, s, 0);
    f.j.react(1, *f.a, s, 10);
    f.j.react(2, *f.b, s, 20);
    const auto jb = f.j.join(2, *f.b, timing(s, 5));
    CHECK(jb.status == TimingStatus::OK && jb.flash && !jb.first && jb.network_ns == 15);
}

void timing_unmatched_after_slot_reused() {
    Fixture f;
    const uint32_t s = f.j.open(false);
    Judge::sent(*f.a, s, 0);
    f.j.react(1, *f.a, s, 100);
    for (uint32_t k = 0; k < judge::RING; ++k) f.j.open(false);
    const uint32_t later = s + judge::RING;
    Judge::sent(*f.a, later, 0);
    f.j.react(1, *f.a, later, 300);                      // overwrites the slot
    CHECK(f.j.join(1, *f.a, timing(s, 1)).status == TimingStatus::UNMATCHED);
    CHECK(f.j.join(1, *f.a, timing(later, 1)).reaction_ns == 300);
}

void reaction_without_latency_cannot_be_joined() {
    Fixture f;
    const uint32_t s = f.j.open(false);                  // never sent to A
    CHECK(f.j.react(1, *f.a, s, 100).counted);
    CHECK(f.j.join(1, *f.a, timing(s, 1)).status == TimingStatus::UNMATCHED);
}

}  // namespace

int main() {
    RUN(earliest_arrival_wins_quote_race);
    RUN(only_first_message_counts);
    RUN(third_reactor_joins_without_rescoring);
    RUN(out_of_window_seqs_ignored);
    RUN(flash_records_first_but_no_quote_race);
    RUN(no_latency_for_updates_never_sent);
    RUN(timing_join_ok_invalid_unmatched);
    RUN(timing_join_flash_and_second_place);
    RUN(timing_unmatched_after_slot_reused);
    RUN(reaction_without_latency_cannot_be_joined);
    std::printf("all judge tests passed\n");
    return 0;
}
