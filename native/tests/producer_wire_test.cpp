#include "../audio/producer_wire.hpp"
#include <array>
#include <cassert>
#include <cstring>
#include <limits>

int main() {
    using namespace voxmask;
    ProducerHello hello{};
    hello.epoch = 0x0102030405060708ULL;
    hello.capability_token[0] = 0x5a;
    std::array<uint8_t, wire::hello_size> hb{};
    assert(wire::encode_hello(hello, hb.data(), hb.size()));
    assert(hb[16] == 8 && hb[23] == 1 && hb[24] == 0x5a);
    ProducerHello decoded_hello{};
    assert(!wire::decode_hello(hb.data(), hb.size() - 1, decoded_hello));
    assert(wire::decode_hello(hb.data(), hb.size(), decoded_hello));
    assert(decoded_hello.epoch == hello.epoch && decoded_hello.capability_token == hello.capability_token);

    ProducerBlock block{};
    block.frames = 2;
    block.epoch = hello.epoch;
    block.sequence = 9;
    block.capture_time_ns = 12345;
    block.samples[0] = -.5f;
    block.samples[1] = .25f;
    std::array<uint8_t, wire::max_block_size> bytes{};
    const auto size = wire::encode_block(block, bytes.data(), bytes.size());
    assert(size == wire::block_header_size + 8);
    ProducerBlock decoded{};
    assert(!wire::decode_block(bytes.data(), size - 1, decoded));
    assert(!wire::decode_block(bytes.data(), size + 1, decoded));
    assert(wire::decode_block(bytes.data(), size, decoded));
    assert(decoded.frames == 2 && decoded.sequence == 9 && decoded.samples[0] == -.5f && decoded.samples[1] == .25f);
    bytes[8] = 0xff; // untrusted oversized frame count
    assert(!wire::decode_block(bytes.data(), size, decoded));
    block.frames = producer_max_frames + 1;
    assert(wire::encode_block(block, bytes.data(), bytes.size()) == 0);
}
