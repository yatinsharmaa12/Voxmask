#pragma once

#include "producer_mailbox.hpp"
#include <array>
#include <cstdint>
#include <limits>

namespace voxmask {

// Control/transport worker only. HAL's real-time callback reads the mailbox.
// now_frame must come from the HAL clock, never from the producer message.
class ProducerSession final {
public:
    ProducerSession(ProducerMailbox& destination,
                    const std::array<uint8_t, 32>& expected_token) noexcept
        : mailbox(destination), token(expected_token) {}

    bool begin(const ProducerHello& hello) noexcept {
        if (hello.sample_rate != 48000 || !validator.establish(hello, token)) return false;
        next_frame = 0;
        return true;
    }

    ProducerResult receive(const ProducerBlock& block, uint64_t now_ns,
                           uint64_t now_frame) noexcept {
        auto result = validator.accept_block(block, now_ns);
        if (!result.accepted) {
            close(); // malformed or discontinuous producer fails silent
            return result;
        }
        if (now_frame > std::numeric_limits<uint64_t>::max() - 2 * lead_frames) {
            close();
            return {false, ProducerReject::bad_frames, block.epoch, block.sequence};
        }
        if (!next_frame || next_frame < now_frame + minimum_lead_frames)
            next_frame = now_frame + lead_frames;
        if (next_frame > std::numeric_limits<uint64_t>::max() - block.frames ||
            !mailbox.publish(block, next_frame, now_ns)) {
            close();
            return {false, ProducerReject::bad_frames, block.epoch, block.sequence};
        }
        next_frame += block.frames;
        return result;
    }

    void close() noexcept {
        const auto epoch = validator.current_epoch();
        validator.close(epoch);
        mailbox.close(epoch);
        next_frame = 0;
    }

    bool active() const noexcept { return validator.is_active(); }
    uint64_t current_epoch() const noexcept { return validator.current_epoch(); }
    uint64_t next_output_frame() const noexcept { return next_frame; }

private:
    static constexpr uint64_t lead_frames = 960; // 20 ms at 48 kHz
    static constexpr uint64_t minimum_lead_frames = 480;
    ProducerMailbox& mailbox;
    std::array<uint8_t, 32> token;
    ProducerValidator validator;
    uint64_t next_frame = 0;
};

} // namespace voxmask
