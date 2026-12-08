#pragma once
#include "hal_worker.hpp"
#include "signed_peer.hpp"
#include <servers/bootstrap.h>
#include <condition_variable>
#include <memory>
#include <chrono>

namespace voxmask::broker {
enum class LinkState { disabled, connecting, connected, waiting, stopped };

// All lookup, signing validation, connection and retry work runs off the HAL
// callback. The lookup returns an owned send right, released after attachment.
class Supervisor final {
public:
    using Lookup = mach_port_t (*)(void*) noexcept;
    Supervisor(ProducerMailbox& mailbox, HalWorker::Clock clock)
        : worker_(mailbox, clock) {}
    ~Supervisor() { stop(); }

    bool start(const char* requirement, Lookup lookup = system_lookup, void* context = nullptr) {
        std::lock_guard<std::mutex> lock(control_);
        stop_locked();
        state_.store(LinkState::disabled);
        if (!requirement || !*requirement || !lookup) return false;
        try {
            auto policy = std::make_unique<SignedPeer>(requirement);
            if (!policy->valid()) return false;
            stopping_.store(false);
            thread_ = std::thread([this, policy = std::move(policy), lookup, context] {
                while (!stopping_.load()) {
                    state_.store(LinkState::connecting);
                    const auto service = lookup(context);
                    bool attached = false;
                    if (service != MACH_PORT_NULL) {
                        if (!stopping_.load()) attached = worker_.start(service, SignedPeer::authorize, policy.get());
                        mach_port_deallocate(mach_task_self(), service);
                    }
                    const auto deadline = mach_transport::now_ns() + 500000000;
                    while (attached && !stopping_.load()) {
                        const auto event = worker_.event();
                        if (event == mach_transport::Event::hello || event == mach_transport::Event::audio)
                            state_.store(LinkState::connected);
                        else if (event != mach_transport::Event::idle || mach_transport::now_ns() >= deadline) break;
                        pause(std::chrono::milliseconds(10));
                    }
                    worker_.stop();
                    if (!stopping_.load()) {
                        state_.store(LinkState::waiting);
                        pause(std::chrono::milliseconds(1000));
                    }
                }
                worker_.stop();
                state_.store(LinkState::stopped);
            });
        } catch (...) {
            stopping_.store(true);
            state_.store(LinkState::disabled);
            return false;
        }
        return true;
    }
    void stop() {
        std::lock_guard<std::mutex> lock(control_);
        stop_locked();
    }
    LinkState state() const noexcept { return state_.load(); }
    static mach_port_t system_lookup(void*) noexcept {
        mach_port_t port = MACH_PORT_NULL;
        if (bootstrap_look_up(bootstrap_port, "local.voxmask.producer", &port) != KERN_SUCCESS)
            return MACH_PORT_NULL;
        return port;
    }
private:
    void pause(std::chrono::milliseconds duration) {
        std::unique_lock<std::mutex> lock(wait_mutex_);
        wake_.wait_for(lock, duration, [this] { return stopping_.load(); });
    }
    void stop_locked() {
        stopping_.store(true);
        wake_.notify_all();
        if (thread_.joinable()) thread_.join();
        worker_.stop();
        state_.store(LinkState::stopped);
    }
    HalWorker worker_;
    std::mutex control_, wait_mutex_;
    std::condition_variable wake_;
    std::thread thread_;
    std::atomic<bool> stopping_{true};
    std::atomic<LinkState> state_{LinkState::disabled};
};
} // namespace voxmask::broker
