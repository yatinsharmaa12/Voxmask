#pragma once
#include "connection.hpp"
#include <thread>
#include <mutex>

namespace voxmask::broker {
// Control methods are serialized; reads of counters and mailbox are lock-free.
// stop() joins before destroying the receive right, including on bundle unload.
class HalWorker final {
public:
    using Clock = uint64_t (*)() noexcept;
    HalWorker(ProducerMailbox& mailbox, Clock clock) : mailbox_(mailbox), clock_(clock) {}
    ~HalWorker() { stop(); }
    bool start(mach_port_t service, Authorize authorize, void* context) {
        std::lock_guard<std::mutex> lock(control_);
        stop_locked();
        last_frame_.store(0);
        event_.store(mach_transport::Event::idle);
        if (!connect(service, authorize, context, connection_)) return false;
        stopping_.store(false);
        try {
            thread_ = std::thread([this] {
                mach_transport::Receiver receiver(connection_.audio.get(), mailbox_,
                    connection_.token, connection_.peer, connection_.epoch);
                while (!stopping_.load()) {
                    auto event = receiver.poll(clock_());
                    if (event == mach_transport::Event::audio)
                        last_frame_.store(receiver.next_output_frame(), std::memory_order_release);
                    if (event != mach_transport::Event::idle) event_.store(event);
                    if (event == mach_transport::Event::closed || event == mach_transport::Event::rejected ||
                        event == mach_transport::Event::expired || event == mach_transport::Event::transport_error) break;
                }
            });
        } catch (...) {
            connection_.audio.reset();
            return false;
        }
        return true;
    }
    void stop() {
        std::lock_guard<std::mutex> lock(control_);
        stop_locked();
    }
    uint64_t last_frame() const noexcept { return last_frame_.load(std::memory_order_acquire); }
    mach_transport::Event event() const noexcept { return event_.load(); }
private:
    void stop_locked() {
        stopping_.store(true);
        if (thread_.joinable()) thread_.join();
        connection_.audio.reset();
        event_.store(mach_transport::Event::closed);
    }
    ProducerMailbox& mailbox_;
    Clock clock_;
    ConsumerConnection connection_;
    std::mutex control_;
    std::thread thread_;
    std::atomic<bool> stopping_{true};
    std::atomic<uint64_t> last_frame_{0};
    std::atomic<mach_transport::Event> event_{mach_transport::Event::idle};
};
} // namespace voxmask::broker
