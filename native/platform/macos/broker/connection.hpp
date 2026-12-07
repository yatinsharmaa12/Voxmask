#pragma once
#include "../transport/mach_receiver.hpp"
#include <cstdlib>

namespace voxmask::broker {
constexpr mach_msg_id_t attach_id = 0x564d0201, attached_id = 0x564d0202;
using Authorize = bool (*)(audit_token_t, void*) noexcept;

class ReceiveRight {
public:
    ReceiveRight() = default;
    ReceiveRight(const ReceiveRight&) = delete;
    ReceiveRight& operator=(const ReceiveRight&) = delete;
    ~ReceiveRight() { reset(); }
    bool create() noexcept {
        reset();
        return mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port_) == KERN_SUCCESS;
    }
    void reset() noexcept {
        if (port_ != MACH_PORT_NULL) mach_port_mod_refs(mach_task_self(), port_, MACH_PORT_RIGHT_RECEIVE, -1);
        port_ = MACH_PORT_NULL;
    }
    mach_port_t get() const noexcept { return port_; }
private:
    mach_port_t port_ = MACH_PORT_NULL;
};

struct Request {
    mach_msg_header_t header{};
    mach_msg_body_t body{};
    mach_msg_port_descriptor_t audio{};
    std::array<uint8_t, 32> nonce{};
};
struct Reply {
    mach_msg_header_t header{};
    std::array<uint8_t, 32> nonce{}, token{};
    uint64_t epoch = 0;
};

// Fixed-sized receives with kernel audit trailers. Incoming rights are released
// even on authorization failure or malformed messages.
template<class T> struct Incoming {
    T message{};
    mach_msg_max_trailer_t trailer{};
    bool received = false;
    Incoming() = default;
    Incoming(const Incoming&) = delete;
    Incoming& operator=(const Incoming&) = delete;
    ~Incoming() { if (received) mach_msg_destroy(&message.header); }
    bool read(mach_port_t port, mach_msg_timeout_t timeout, audit_token_t& peer) noexcept {
        static_assert(sizeof(T) % 4 == 0);
        auto result = mach_msg(&message.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT |
            MACH_RCV_TRAILER_TYPE(MACH_MSG_TRAILER_FORMAT_0) |
            MACH_RCV_TRAILER_ELEMENTS(MACH_RCV_TRAILER_AUDIT), 0,
            sizeof(T) + sizeof(trailer), port, timeout, MACH_PORT_NULL);
        if (result != KERN_SUCCESS) return false;
        received = true;
        if (message.header.msgh_size != sizeof(T)) return false;
        mach_msg_audit_trailer_t audit{};
        std::memcpy(&audit, &trailer, sizeof(audit));
        if (audit.msgh_trailer_type != MACH_MSG_TRAILER_FORMAT_0 ||
            audit.msgh_trailer_size < sizeof(audit)) return false;
        peer = audit.msgh_audit;
        return true;
    }
};

struct ConsumerConnection {
    ReceiveRight audio;
    std::array<uint8_t, 32> token{};
    audit_token_t peer{};
    uint64_t epoch = 0;
};

inline bool connect(mach_port_t service, Authorize authorize, void* context,
                    ConsumerConnection& connection) noexcept {
    if (!authorize || connection.audio.get() != MACH_PORT_NULL) return false;
    ReceiveRight reply_port;
    if (!reply_port.create() || !connection.audio.create()) return false;
    Request request{};
    request.header.msgh_bits = MACH_MSGH_BITS_COMPLEX |
        MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE);
    request.header.msgh_remote_port = service;
    request.header.msgh_local_port = reply_port.get();
    request.header.msgh_id = attach_id;
    request.header.msgh_size = sizeof(request);
    request.body.msgh_descriptor_count = 1;
    request.audio.name = connection.audio.get();
    request.audio.disposition = MACH_MSG_TYPE_MAKE_SEND;
    request.audio.type = MACH_MSG_PORT_DESCRIPTOR;
    arc4random_buf(request.nonce.data(), request.nonce.size());
    auto result = mach_msg(&request.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT,
        sizeof(request), 0, MACH_PORT_NULL, 100, MACH_PORT_NULL);
    if (result != KERN_SUCCESS) {
        mach_msg_destroy(&request.header);
        connection.audio.reset();
        return false;
    }
    Incoming<Reply> reply;
    audit_token_t peer{};
    if (!reply.read(reply_port.get(), 200, peer) ||
        reply.message.header.msgh_id != attached_id ||
        (reply.message.header.msgh_bits & MACH_MSGH_BITS_COMPLEX) ||
        reply.message.header.msgh_remote_port != MACH_PORT_NULL ||
        reply.message.header.msgh_voucher_port != MACH_PORT_NULL ||
        reply.message.nonce != request.nonce || !reply.message.epoch ||
        !authorize(peer, context)) {
        connection.audio.reset();
        return false;
    }
    connection.token = reply.message.token;
    connection.epoch = reply.message.epoch;
    connection.peer = peer;
    return true;
}

struct ProducerConnection {
    mach_port_t audio = MACH_PORT_NULL;
    std::array<uint8_t, 32> token{};
    uint64_t epoch = 0;
    ProducerConnection() = default;
    ProducerConnection(const ProducerConnection&) = delete;
    ProducerConnection& operator=(const ProducerConnection&) = delete;
    ~ProducerConnection() { if (audio != MACH_PORT_NULL) mach_port_deallocate(mach_task_self(), audio); }
};

inline bool accept(mach_port_t service, Authorize authorize, void* context,
                   ProducerConnection& connection) noexcept {
    if (!authorize || connection.audio != MACH_PORT_NULL) return false;
    Incoming<Request> request;
    audit_token_t peer{};
    if (!request.read(service, 100, peer)) return false;
    auto& message = request.message;
    if (message.header.msgh_id != attach_id ||
        !(message.header.msgh_bits & MACH_MSGH_BITS_COMPLEX) ||
        MACH_MSGH_BITS_REMOTE(message.header.msgh_bits) != MACH_MSG_TYPE_PORT_SEND_ONCE ||
        message.header.msgh_remote_port == MACH_PORT_NULL ||
        message.header.msgh_voucher_port != MACH_PORT_NULL ||
        message.body.msgh_descriptor_count != 1 ||
        message.audio.type != MACH_MSG_PORT_DESCRIPTOR ||
        message.audio.disposition != MACH_MSG_TYPE_PORT_SEND ||
        message.audio.name == MACH_PORT_NULL || !authorize(peer, context)) return false;
    Reply reply{};
    reply.header.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND_ONCE, 0);
    reply.header.msgh_remote_port = message.header.msgh_remote_port;
    message.header.msgh_remote_port = MACH_PORT_NULL; // transferred to reply
    reply.header.msgh_id = attached_id;
    reply.header.msgh_size = sizeof(reply);
    reply.nonce = message.nonce;
    arc4random_buf(reply.token.data(), reply.token.size());
    do { arc4random_buf(&reply.epoch, sizeof(reply.epoch)); } while (!reply.epoch);
    auto result = mach_msg(&reply.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT,
        sizeof(reply), 0, MACH_PORT_NULL, 100, MACH_PORT_NULL);
    if (result != KERN_SUCCESS) { mach_msg_destroy(&reply.header); return false; }
    connection.audio = message.audio.name;
    message.audio.name = MACH_PORT_NULL; // transferred to connection
    connection.token = reply.token;
    connection.epoch = reply.epoch;
    return true;
}

inline bool begin(const ProducerConnection& connection) noexcept {
    ProducerHello hello{};
    hello.epoch = connection.epoch;
    hello.capability_token = connection.token;
    std::array<uint8_t, wire::hello_size> bytes{};
    return wire::encode_hello(hello, bytes.data(), bytes.size()) &&
        mach_transport::send(connection.audio, mach_transport::hello_id, bytes.data(), bytes.size()) == KERN_SUCCESS;
}
} // namespace voxmask::broker
