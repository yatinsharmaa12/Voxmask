#include "../audio/producer_session.hpp"
#include <array>
#include <cassert>

int main() {
    voxmask::ProducerMailbox mailbox;
    std::array<uint8_t, 32> token{};
    token[0] = 71;
    voxmask::ProducerSession session(mailbox, token);
    voxmask::ProducerHello hello{};
    hello.epoch = 41;
    hello.capability_token[0] = 72;
    assert(!session.begin(hello));
    hello.capability_token = token;
    hello.sample_rate = 44100;
    assert(!session.begin(hello));
    hello.sample_rate = 48000;
    assert(session.begin(hello));

    voxmask::ProducerBlock block{};
    block.epoch = 41;
    block.frames = 480;
    block.capture_time_ns = 1'000'000'000;
    block.samples.fill(.5f);
    assert(session.receive(block, 1'010'000'000, 10'000).accepted);
    assert(session.next_output_frame() == 11'440);
    std::array<float, 480> out{};
    mailbox.read(10'960, out.size(), 1'010'000'000, out.data());
    for (float sample : out) assert(sample == .5f);
    block.sequence = 1;
    assert(session.receive(block, 1'020'000'000, 10'500).accepted);
    mailbox.read(11'440, out.size(), 1'020'000'000, out.data());
    for (float sample : out) assert(sample == .5f);

    // After a delayed producer, the next block starts with a fresh 20 ms lead.
    block.sequence = 2;
    assert(session.receive(block, 1'030'000'000, 30'000).accepted);
    assert(session.next_output_frame() == 31'440);
    mailbox.read(30'960, out.size(), 1'030'000'000, out.data());
    for (float sample : out) assert(sample == .5f);
    block.sequence = 4; // gap invalidates the entire session
    assert(!session.receive(block, 1'040'000'000, 30'480).accepted);
    assert(!session.active());
    mailbox.read(30'960, out.size(), 1'040'000'000, out.data());
    for (float sample : out) assert(sample == 0);
    assert(!session.begin(hello));

    // Placement may approach the integer limit even with a valid trusted clock.
    voxmask::ProducerMailbox edge_mailbox;
    voxmask::ProducerSession edge(edge_mailbox, token);
    assert(edge.begin(hello));
    block.sequence = 0;
    block.frames = 960;
    const auto now_frame = std::numeric_limits<uint64_t>::max() - 1920;
    assert(edge.receive(block, 1'010'000'000, now_frame).accepted);
    block.sequence++;
    assert(!edge.receive(block, 1'010'000'000, now_frame).accepted);
    assert(!edge.active());

    // A mailbox refusing publication must never be reported as successful.
    voxmask::ProducerMailbox closed_mailbox;
    closed_mailbox.close(hello.epoch);
    voxmask::ProducerSession closed(closed_mailbox, token);
    assert(closed.begin(hello));
    block.sequence = 0;
    assert(!closed.receive(block, 1'010'000'000, 1000).accepted);
    assert(!closed.active());
}
