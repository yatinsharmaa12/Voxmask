#include "../transport/mach_receiver.hpp"
#include <cassert>
#include <cstdlib>
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>

using namespace voxmask;
using namespace voxmask::mach_transport;

enum class Scenario { close, crash, token, peer, sequence, stale, nan, truncated, replay, oversized };

// This isolated executable passes a private send right through the task's
// private bootstrap-port inheritance. It restores the parent immediately and
// never registers a global bootstrap service or changes another process.
void child(Scenario scenario, std::array<uint8_t, 32> token) {
    mach_port_t port = MACH_PORT_NULL;
    assert(task_get_bootstrap_port(mach_task_self(), &port) == KERN_SUCCESS);
    assert(port != MACH_PORT_NULL);
    ProducerHello hello{};
    hello.epoch = 42;
    hello.capability_token = token;
    if (scenario == Scenario::token) hello.capability_token[0] ^= 1;
    std::array<uint8_t, wire::hello_size> hello_bytes{};
    assert(wire::encode_hello(hello, hello_bytes.data(), hello_bytes.size()));
    assert(send(port, hello_id, hello_bytes.data(), hello_bytes.size()) == KERN_SUCCESS);
    if (scenario == Scenario::token || scenario == Scenario::peer) _exit(0);
    ProducerBlock block{};
    block.epoch = 42;
    block.frames = 480;
    block.capture_time_ns = now_ns();
    block.samples.fill(.25f);
    std::array<uint8_t, wire::max_block_size> bytes{};
    auto size = wire::encode_block(block, bytes.data(), bytes.size());
    assert(send(port, audio_id, bytes.data(), size) == KERN_SUCCESS);
    switch (scenario) {
    case Scenario::close:
        assert(send(port, close_id, nullptr, 0) == KERN_SUCCESS); break;
    case Scenario::crash:
        _exit(0); // abrupt process loss without a close message
    case Scenario::replay:
        assert(send(port, hello_id, hello_bytes.data(), hello_bytes.size()) == KERN_SUCCESS); break;
    case Scenario::oversized: {
        struct Large { mach_msg_header_t h{}; uint8_t payload[8192]{}; } large;
        large.h.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0);
        large.h.msgh_remote_port = port;
        large.h.msgh_id = audio_id;
        large.h.msgh_size = sizeof(large);
        assert(mach_msg(&large.h, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof(large),
                        0, MACH_PORT_NULL, 100, MACH_PORT_NULL) == KERN_SUCCESS);
        break;
    }
    default:
        block.sequence = scenario == Scenario::sequence ? 2 : 1;
        if (scenario == Scenario::stale) block.capture_time_ns -= 300000000;
        if (scenario == Scenario::nan) block.samples[0] = std::numeric_limits<float>::quiet_NaN();
        size = wire::encode_block(block, bytes.data(), bytes.size());
        if (scenario == Scenario::truncated) size -= 4;
        assert(send(port, audio_id, bytes.data(), size) == KERN_SUCCESS);
    }
    _exit(0);
}

void run(Scenario scenario) {
    mach_port_t port = MACH_PORT_NULL;
    assert(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port) == KERN_SUCCESS);
    assert(mach_port_insert_right(mach_task_self(), port, port, MACH_MSG_TYPE_MAKE_SEND) == KERN_SUCCESS);
    mach_port_t original = MACH_PORT_NULL;
    assert(task_get_bootstrap_port(mach_task_self(), &original) == KERN_SUCCESS);
    assert(task_set_bootstrap_port(mach_task_self(), port) == KERN_SUCCESS);
    std::array<uint8_t, 32> token{};
    arc4random_buf(token.data(), token.size());
    const pid_t pid = fork();
    assert(pid >= 0);
    if (!pid) child(scenario, token);
    assert(task_set_bootstrap_port(mach_task_self(), original) == KERN_SUCCESS);
    assert(mach_port_deallocate(mach_task_self(), original) == KERN_SUCCESS);
    ProducerMailbox mailbox;
    {
        Receiver receiver(port, mailbox, token,
                          scenario == Scenario::peer ? getpid() : pid, geteuid());
        auto next = [&] {
            const auto deadline = now_ns() + 3000000000ULL;
            Event event;
            do {
                event = receiver.poll(10000);
                assert(now_ns() < deadline);
            } while (event == Event::idle);
            return event;
        };
        std::array<float, 480> out{};
        if (scenario == Scenario::token || scenario == Scenario::peer) {
            assert(next() == Event::rejected);
        } else {
            assert(next() == Event::hello);
            assert(next() == Event::audio);
            assert(receiver.next_output_frame() == 11440);
            // Independent consumers receive the same timeline, not FIFO consumption.
            for (int client = 0; client < 2; ++client) {
                mailbox.read(10960, out.size(), now_ns(), out.data());
                for (auto sample : out) assert(sample == .25f);
            }
            const auto final = next();
            if (scenario == Scenario::close) assert(final == Event::closed);
            else if (scenario == Scenario::crash) assert(final == Event::expired);
            else if (scenario == Scenario::oversized) assert(final == Event::transport_error);
            else assert(final == Event::rejected);
        }
        mailbox.read(10960, out.size(), now_ns(), out.data());
        for (auto sample : out) assert(sample == 0);
        assert(receiver.poll(10000) == Event::closed);
    }
    int status = 0;
    assert(waitpid(pid, &status, 0) == pid);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    assert(mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_RECEIVE, -1) == KERN_SUCCESS);
    assert(mach_port_deallocate(mach_task_self(), port) == KERN_SUCCESS);
}

int main() {
    for (auto scenario : {Scenario::close, Scenario::crash, Scenario::token,
         Scenario::peer, Scenario::sequence, Scenario::stale, Scenario::nan,
         Scenario::truncated, Scenario::replay, Scenario::oversized}) run(scenario);
    std::cout << "Mach transport: cross-process PCM, audit identity, token, framing, "
                 "sequence, age, finite data, close, producer loss and two readers passed\n";
}
