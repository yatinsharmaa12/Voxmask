#pragma once

#include "../../../audio/producer_session.hpp"
#include "../../../audio/producer_wire.hpp"
#include <mach/mach.h>
#include <bsm/libbsm.h>
#include <time.h>
#include <cstddef>

namespace voxmask::mach_transport {

// Worker-thread transport only. No part of this API belongs in a HAL callback.
constexpr mach_msg_id_t hello_id = 0x564d0101;
constexpr mach_msg_id_t audio_id = 0x564d0102;
constexpr mach_msg_id_t close_id = 0x564d0103;
constexpr uint64_t lease_ns = 100000000;
struct Message {
    mach_msg_header_t header{};
    uint32_t length = 0;
    std::array<uint8_t, wire::max_block_size> payload{};
};
constexpr size_t prefix_size = offsetof(Message, payload);
constexpr size_t message_size = prefix_size + wire::max_block_size;
static_assert(message_size % 4 == 0);

inline uint64_t now_ns() noexcept { return clock_gettime_nsec_np(CLOCK_MONOTONIC); }

// The caller owns a send right. Sends are bounded, including when the queue is full.
inline kern_return_t send(mach_port_t port, mach_msg_id_t kind,
                          const uint8_t* bytes, size_t size) noexcept {
    if (size > wire::max_block_size || size % 4 || (size && !bytes))
        return KERN_INVALID_ARGUMENT;
    Message message{};
    message.header.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0);
    message.header.msgh_remote_port = port;
    message.header.msgh_id = kind;
    message.header.msgh_size = static_cast<mach_msg_size_t>(prefix_size + size);
    message.length = static_cast<uint32_t>(size);
    if (size) std::memcpy(message.payload.data(), bytes, size);
    return mach_msg(&message.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT,
                    message.header.msgh_size, 0, MACH_PORT_NULL, 10, MACH_PORT_NULL);
}

enum class Event { idle, hello, audio, closed, rejected, expired, transport_error };

// One receiver worker per session. The supervisor supplies the expected child's
// PID/UID and private capability; never derive these from message payloads.
// Production broker code must additionally establish signed-code authorization.
// The receive right is borrowed and must outlive this object.
class Receiver final {
public:
    Receiver(mach_port_t port, ProducerMailbox& mailbox,
             const std::array<uint8_t, 32>& token, pid_t pid, uid_t uid) noexcept
        : port_(port), session_(mailbox, token), pid_(pid), uid_(uid) {}
    Receiver(mach_port_t port, ProducerMailbox& mailbox,
             const std::array<uint8_t, 32>& token, audit_token_t peer, uint64_t expected_epoch = 0) noexcept
        : Receiver(port, mailbox, token, audit_token_to_pid(peer), audit_token_to_euid(peer)) {
        peer_ = peer;
        peer_pinned_ = true;
        expected_epoch_ = expected_epoch;
    }
    Receiver(const Receiver&) = delete;
    Receiver& operator=(const Receiver&) = delete;
    ~Receiver() { session_.close(); }

    Event poll(uint64_t trusted_hal_frame) noexcept {
        if (terminal_) return Event::closed;
        if (expired(now_ns())) return finish(Event::expired);
        // Extra space is for the kernel trailer, never producer-owned payload.
        alignas(mach_msg_header_t) std::array<uint8_t,
            message_size + sizeof(mach_msg_max_trailer_t)> buffer{};
        auto* header = reinterpret_cast<mach_msg_header_t*>(buffer.data());
        const auto result = mach_msg(header,
            MACH_RCV_MSG | MACH_RCV_TIMEOUT |
            MACH_RCV_TRAILER_TYPE(MACH_MSG_TRAILER_FORMAT_0) |
            MACH_RCV_TRAILER_ELEMENTS(MACH_RCV_TRAILER_AUDIT),
            0, static_cast<mach_msg_size_t>(buffer.size()), port_, 10, MACH_PORT_NULL);
        const auto now = now_ns();
        if (result == MACH_RCV_TIMED_OUT)
            return expired(now) ? finish(Event::expired) : Event::idle;
        if (result != MACH_MSG_SUCCESS) return finish(Event::transport_error);

        // Even rejected complex messages can carry rights/mappings. Always destroy
        // received resources after handling, including on a malformed envelope.
        struct Cleanup {
            mach_msg_header_t* header;
            ~Cleanup() { mach_msg_destroy(header); }
        } cleanup{header};
        if (expired(now)) return finish(Event::expired);
        if ((header->msgh_bits & MACH_MSGH_BITS_COMPLEX) ||
            header->msgh_remote_port != MACH_PORT_NULL ||
            header->msgh_voucher_port != MACH_PORT_NULL ||
            header->msgh_size < prefix_size || header->msgh_size > message_size)
            return finish(Event::rejected);
        const size_t trailer_offset = (size_t(header->msgh_size) + 3) & ~size_t(3);
        mach_msg_audit_trailer_t trailer{};
        if (trailer_offset + sizeof(trailer) > buffer.size()) return finish(Event::rejected);
        std::memcpy(&trailer, buffer.data() + trailer_offset, sizeof(trailer));
        if (trailer.msgh_trailer_type != MACH_MSG_TRAILER_FORMAT_0 ||
            trailer.msgh_trailer_size < sizeof(trailer) || pid_ <= 0 ||
            audit_token_to_pid(trailer.msgh_audit) != pid_ ||
            audit_token_to_euid(trailer.msgh_audit) != uid_)
            return finish(Event::rejected);
        if (peer_pinned_ && std::memcmp(&peer_, &trailer.msgh_audit, sizeof(peer_)))
            return finish(Event::rejected); // includes PID version, prevents reuse
        uint32_t length;
        std::memcpy(&length, buffer.data() + sizeof(mach_msg_header_t), sizeof(length));
        if (length != header->msgh_size - prefix_size) return finish(Event::rejected);
        const auto* payload = buffer.data() + prefix_size;
        if (header->msgh_id == hello_id && !bound_) {
            ProducerHello hello{};
            if (!wire::decode_hello(payload, length, hello) ||
                (expected_epoch_ && hello.epoch != expected_epoch_) || !session_.begin(hello))
                return finish(Event::rejected);
            peer_ = trailer.msgh_audit;
            peer_pinned_ = true;
            bound_ = true;
            last_audio_ns_ = now;
            return Event::hello;
        }
        if (!bound_) return finish(Event::rejected);
        if (header->msgh_id == close_id && length == 0) return finish(Event::closed);
        if (header->msgh_id != audio_id) return finish(Event::rejected);
        ProducerBlock block{};
        if (!wire::decode_block(payload, length, block) ||
            !session_.receive(block, now, trusted_hal_frame).accepted)
            return finish(Event::rejected);
        last_audio_ns_ = now;
        return Event::audio;
    }

    uint64_t next_output_frame() const noexcept { return session_.next_output_frame(); }

private:
    bool expired(uint64_t now) const noexcept {
        return bound_ && (now < last_audio_ns_ || now - last_audio_ns_ >= lease_ns);
    }
    Event finish(Event event) noexcept {
        session_.close();
        terminal_ = true;
        return event;
    }
    mach_port_t port_;
    ProducerSession session_;
    pid_t pid_;
    uid_t uid_;
    audit_token_t peer_{};
    uint64_t last_audio_ns_ = 0;
    uint64_t expected_epoch_ = 0;
    bool bound_ = false, terminal_ = false, peer_pinned_ = false;
};

} // namespace voxmask::mach_transport
