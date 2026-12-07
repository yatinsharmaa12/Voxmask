#include "../broker/connection.hpp"
#include <CoreAudio/AudioServerPlugIn.h>
#include <dlfcn.h>
#include <cassert>
#include <iostream>
#include <thread>
#include <chrono>
#include <sys/wait.h>
#include <unistd.h>
#include <signal.h>

using namespace voxmask;
struct Peer { pid_t pid; uid_t uid; bool checked = false; };
bool authorize(audit_token_t peer, void* context) noexcept {
    auto* expected = static_cast<Peer*>(context);
    expected->checked = true;
    return audit_token_to_pid(peer) == expected->pid && audit_token_to_euid(peer) == expected->uid;
}
enum class Scenario { close, crash, reject_consumer, reject_broker, stop, unload };

void serve(mach_port_t service, pid_t parent, Scenario scenario) {
    Peer expected{scenario == Scenario::reject_consumer ? getpid() : parent, geteuid()};
    for (unsigned attempt = 0; attempt < (scenario == Scenario::close ? 2u : 1u); ++attempt) {
        broker::ProducerConnection connection;
        const auto deadline = mach_transport::now_ns() + 3000000000ULL;
        while (!broker::accept(service, authorize, &expected, connection)) {
            if (scenario == Scenario::reject_consumer && expected.checked) _exit(0);
            assert(mach_transport::now_ns() < deadline);
        }
        if (scenario == Scenario::reject_broker) _exit(0);
        assert(broker::begin(connection));
        for (uint64_t sequence = 0; sequence < 30; ++sequence) {
            ProducerBlock block{};
            block.epoch = connection.epoch;
            block.sequence = sequence;
            block.frames = 480;
            block.capture_time_ns = mach_transport::now_ns();
            block.samples.fill(.25f);
            std::array<uint8_t, wire::max_block_size> bytes{};
            auto size = wire::encode_block(block, bytes.data(), bytes.size());
            auto sent = mach_transport::send(connection.audio, mach_transport::audio_id, bytes.data(), size);
            if (sent != KERN_SUCCESS) {
                assert(scenario == Scenario::stop || scenario == Scenario::unload);
                _exit(0);
            }
            usleep(10000);
        }
        assert(mach_transport::send(connection.audio, mach_transport::close_id, nullptr, 0) == KERN_SUCCESS);
    }
    _exit(0);
}

void run(const char* path, Scenario scenario) {
    broker::ReceiveRight rendezvous;
    assert(rendezvous.create());
    assert(mach_port_insert_right(mach_task_self(), rendezvous.get(), rendezvous.get(), MACH_MSG_TYPE_MAKE_SEND) == KERN_SUCCESS);
    mach_port_t original = MACH_PORT_NULL;
    assert(task_get_bootstrap_port(mach_task_self(), &original) == KERN_SUCCESS);
    assert(task_set_bootstrap_port(mach_task_self(), rendezvous.get()) == KERN_SUCCESS);
    const auto parent = getpid();
    auto child = fork();
    assert(child >= 0);
    if (!child) {
        mach_port_t inherited = MACH_PORT_NULL;
        assert(task_get_bootstrap_port(mach_task_self(), &inherited) == KERN_SUCCESS);
        broker::ReceiveRight service;
        assert(service.create());
        broker::Request handoff{};
        handoff.header.msgh_bits = MACH_MSGH_BITS_COMPLEX | MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0);
        handoff.header.msgh_remote_port = inherited;
        handoff.header.msgh_size = sizeof(handoff);
        handoff.header.msgh_id = broker::attach_id;
        handoff.body.msgh_descriptor_count = 1;
        handoff.audio.name = service.get();
        handoff.audio.disposition = MACH_MSG_TYPE_MAKE_SEND;
        handoff.audio.type = MACH_MSG_PORT_DESCRIPTOR;
        assert(mach_msg(&handoff.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof(handoff),
                        0, MACH_PORT_NULL, 100, MACH_PORT_NULL) == KERN_SUCCESS);
        serve(service.get(), parent, scenario);
        _exit(99);
    }
    assert(task_set_bootstrap_port(mach_task_self(), original) == KERN_SUCCESS);
    assert(mach_port_deallocate(mach_task_self(), original) == KERN_SUCCESS);
    broker::Incoming<broker::Request> handoff;
    audit_token_t peer{};
    assert(handoff.read(rendezvous.get(), 1000, peer));
    assert(audit_token_to_pid(peer) == child && audit_token_to_euid(peer) == geteuid());
    assert(handoff.message.body.msgh_descriptor_count == 1 &&
           handoff.message.audio.type == MACH_MSG_PORT_DESCRIPTOR &&
           handoff.message.audio.disposition == MACH_MSG_TYPE_PORT_SEND);
    const auto service = handoff.message.audio.name; // Incoming owns this send right
    assert(mach_port_deallocate(mach_task_self(), rendezvous.get()) == KERN_SUCCESS);

    void* bundle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!bundle) { std::cerr << dlerror() << '\n'; std::abort(); }
    using Factory = void* (*)(CFAllocatorRef, CFUUIDRef);
    auto factory = reinterpret_cast<Factory>(dlsym(bundle, "VoxMaskFactory"));
    auto driver = static_cast<AudioServerPlugInDriverRef>(factory(nullptr, kAudioServerPlugInTypeUUID));
    AudioServerPlugInHostInterface host{};
    assert((*driver)->Initialize(driver, &host) == noErr);
    using Connect = bool (*)(mach_port_t, pid_t, uid_t);
    auto connect = reinterpret_cast<Connect>(dlsym(bundle, "VoxMaskTestBrokerConnect"));
    auto stop = reinterpret_cast<void (*)()>(dlsym(bundle, "VoxMaskTestBrokerStop"));
    auto frame = reinterpret_cast<uint64_t (*)()>(dlsym(bundle, "VoxMaskTestBrokerFrame"));
    auto event = reinterpret_cast<uint32_t (*)()>(dlsym(bundle, "VoxMaskTestBrokerEvent"));
    assert(connect && stop && frame && event);
    for (unsigned attempt = 0; attempt < (scenario == Scenario::close ? 2u : 1u); ++attempt) {
        const bool connected = connect(service, scenario == Scenario::reject_broker ? getpid() : child, geteuid());
        if (scenario == Scenario::reject_broker || scenario == Scenario::reject_consumer) {
            assert(!connected);
        } else {
            assert(connected);
            auto deadline = mach_transport::now_ns() + 1000000000ULL;
            while (!frame()) {
                assert(mach_transport::now_ns() < deadline);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            const auto first_frame = frame() - 480;
            AudioServerPlugInIOCycleInfo cycle{};
            cycle.mInputTime.mFlags = kAudioTimeStampSampleTimeValid;
            cycle.mInputTime.mSampleTime = first_frame;
            std::array<float, 482> samples{};
            for (UInt32 client : {10u, 20u}) {
                samples.fill(.75f);
                assert((*driver)->DoIOOperation(driver, 2, 3, client,
                    kAudioServerPlugInIOOperationReadInput, 480, &cycle, samples.data() + 1, nullptr) == noErr);
                assert(samples.front() == .75f && samples.back() == .75f);
                for (size_t i = 1; i <= 480; ++i) assert(samples[i] == .25f);
            }
            if (scenario == Scenario::crash) assert(kill(child, SIGKILL) == 0);
            if (scenario == Scenario::stop) stop();
            if (scenario == Scenario::unload) {
                assert(dlclose(bundle) == 0); bundle = nullptr;
            } else {
                deadline = mach_transport::now_ns() + 1000000000ULL;
                while (event() != uint32_t(mach_transport::Event::closed) &&
                       event() != uint32_t(mach_transport::Event::expired)) {
                    assert(mach_transport::now_ns() < deadline);
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                cycle.mInputTime.mSampleTime = frame() - 480;
                samples.fill(.75f);
                assert((*driver)->DoIOOperation(driver, 2, 3, 10,
                    kAudioServerPlugInIOOperationReadInput, 480, &cycle, samples.data() + 1, nullptr) == noErr);
                for (size_t i = 1; i <= 480; ++i) assert(samples[i] == 0);
            }
        }
    }
    if (bundle) { stop(); assert(dlclose(bundle) == 0); }
    int status = 0;
    assert(waitpid(child, &status, 0) == child);
    if (scenario == Scenario::crash) assert(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
    else assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

int main(int argc, char** argv) {
    assert(argc == 2);
    for (auto scenario : {Scenario::close, Scenario::crash, Scenario::reject_consumer,
         Scenario::reject_broker, Scenario::stop, Scenario::unload}) run(argv[1], scenario);
    std::cout << "Broker/HAL: authenticated handoff, synthetic callback PCM, reconnect, disconnect, crash and unload passed\n";
}
