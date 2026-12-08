#include "../broker/supervisor.hpp"
#include <cassert>
#include <iostream>
#include <string>
#include <unistd.h>

using namespace voxmask;
uint64_t clock_frame() noexcept { return 10000; }
struct LookupState { mach_port_t port; std::atomic<unsigned> calls{0}; unsigned missing = 0; };
mach_port_t lookup(void* context) noexcept {
    auto& state = *static_cast<LookupState*>(context);
    if (state.calls.fetch_add(1) < state.missing || state.port == MACH_PORT_NULL) return MACH_PORT_NULL;
    if (mach_port_mod_refs(mach_task_self(), state.port, MACH_PORT_RIGHT_SEND, 1) != KERN_SUCCESS)
        return MACH_PORT_NULL;
    return state.port;
}
bool authorize_self(audit_token_t peer, void*) noexcept {
    return audit_token_to_pid(peer) == getpid() && audit_token_to_euid(peer) == geteuid();
}
template<class Predicate> void until(Predicate predicate) {
    auto deadline = mach_transport::now_ns() + 5000000000ULL;
    while (!predicate()) {
        assert(mach_transport::now_ns() < deadline);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
std::string self_requirement() {
    SecCodeRef code = nullptr; SecRequirementRef requirement = nullptr; CFStringRef text = nullptr;
    assert(SecCodeCopySelf(kSecCSDefaultFlags, &code) == errSecSuccess);
    assert(SecCodeCopyDesignatedRequirement(code, kSecCSDefaultFlags, &requirement) == errSecSuccess);
    assert(SecRequirementCopyString(requirement, kSecCSDefaultFlags, &text) == errSecSuccess);
    char bytes[8192]{};
    assert(CFStringGetCString(text, bytes, sizeof(bytes), kCFStringEncodingUTF8));
    CFRelease(text); CFRelease(requirement); CFRelease(code);
    return bytes;
}
void exercise(const char* requirement, bool reject) {
    broker::ReceiveRight service;
    assert(service.create());
    assert(mach_port_insert_right(mach_task_self(), service.get(), service.get(), MACH_MSG_TYPE_MAKE_SEND) == KERN_SUCCESS);
    LookupState state{service.get()};
    state.missing = reject ? 0 : 2;
    std::atomic<unsigned> release{0}, replied{0};
    std::thread server([&] {
        uint64_t prior_epoch = 0;
        for (unsigned stage = 1; stage <= (reject ? 1u : 2u); ++stage) {
            broker::ProducerConnection connection;
            until([&] { return broker::accept(service.get(), authorize_self, nullptr, connection); });
            assert(connection.epoch && connection.epoch != prior_epoch);
            prior_epoch = connection.epoch;
            replied.store(stage);
            if (reject) return;
            assert(broker::begin(connection));
            ProducerBlock block{};
            block.epoch = connection.epoch;
            block.frames = 480;
            block.capture_time_ns = mach_transport::now_ns();
            block.samples.fill(.25f * stage);
            std::array<uint8_t, wire::max_block_size> bytes{};
            auto size = wire::encode_block(block, bytes.data(), bytes.size());
            assert(mach_transport::send(connection.audio, mach_transport::audio_id, bytes.data(), size) == KERN_SUCCESS);
            until([&] { return release.load() >= stage; });
            auto result = mach_transport::send(connection.audio, mach_transport::close_id, nullptr, 0);
            if (stage == 1) assert(result == KERN_SUCCESS);
        }
    });
    ProducerMailbox mailbox;
    broker::Supervisor supervisor(mailbox, clock_frame);
    assert(supervisor.start(requirement, lookup, &state));
    std::array<float, 480> samples{};
    if (reject) {
        until([&] { return replied.load() && supervisor.state() == broker::LinkState::waiting; });
    } else {
        for (unsigned stage = 1; stage <= 2; ++stage) {
            until([&] {
                mailbox.read(10960, samples.size(), mach_transport::now_ns(), samples.data());
                return samples[0] == .25f * stage;
            });
            for (auto value : samples) assert(value == .25f * stage);
            if (stage == 2) supervisor.stop();
            release.store(stage);
        }
        assert(state.calls.load() >= 4);
    }
    supervisor.stop();
    server.join();
    mailbox.read(10960, samples.size(), mach_transport::now_ns(), samples.data());
    for (auto value : samples) assert(value == 0);
    assert(supervisor.state() == broker::LinkState::stopped);
    assert(mach_port_deallocate(mach_task_self(), service.get()) == KERN_SUCCESS);
}
int main() {
    auto requirement = self_requirement();
    ProducerMailbox mailbox;
    broker::Supervisor supervisor(mailbox, clock_frame);
    LookupState missing{MACH_PORT_NULL};
    assert(!supervisor.start("", lookup, &missing));
    assert(!supervisor.start("not a requirement", lookup, &missing));
    assert(missing.calls.load() == 0 && supervisor.state() == broker::LinkState::disabled);
    assert(supervisor.start(requirement.c_str(), lookup, &missing));
    until([&] { return missing.calls.load() > 0; });
    supervisor.stop(); // wakes the retry wait rather than waiting one second
    assert(supervisor.state() == broker::LinkState::stopped);
    exercise(requirement.c_str(), false);
    exercise("identifier \"local.voxmask.untrusted\"", true);
    std::cout << "Supervisor: disabled policy, missing service, signed attachment, retry, fresh epoch and stop silence passed\n";
}
