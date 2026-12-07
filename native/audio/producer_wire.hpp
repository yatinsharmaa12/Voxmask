#pragma once

#include "producer_protocol.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace voxmask::wire {

constexpr size_t hello_size = 56;
constexpr size_t block_header_size = 40;
constexpr size_t max_block_size = block_header_size + 4 * producer_max_frames;

inline void put32(uint8_t *dst, uint32_t value) noexcept {
    for (unsigned i = 0; i < 4; ++i) dst[i] = uint8_t(value >> (8 * i));
}
inline void put64(uint8_t *dst, uint64_t value) noexcept {
    for (unsigned i = 0; i < 8; ++i) dst[i] = uint8_t(value >> (8 * i));
}
inline uint32_t get32(const uint8_t *src) noexcept {
    uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) value |= uint32_t(src[i]) << (8 * i);
    return value;
}
inline uint64_t get64(const uint8_t *src) noexcept {
    uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i) value |= uint64_t(src[i]) << (8 * i);
    return value;
}

inline bool encode_hello(const ProducerHello& hello, uint8_t *dst, size_t cap) noexcept {
    if (!dst || cap < hello_size) return false;
    put32(dst, hello.magic);
    put32(dst + 4, hello.abi);
    put32(dst + 8, hello.sample_rate);
    put32(dst + 12, hello.channels);
    put64(dst + 16, hello.epoch);
    std::memcpy(dst + 24, hello.capability_token.data(), 32);
    return true;
}
inline bool decode_hello(const uint8_t *src, size_t size, ProducerHello& hello) noexcept {
    if (!src || size != hello_size) return false;
    hello.magic = get32(src);
    hello.abi = get32(src + 4);
    hello.sample_rate = get32(src + 8);
    hello.channels = get32(src + 12);
    hello.epoch = get64(src + 16);
    std::memcpy(hello.capability_token.data(), src + 24, 32);
    return true;
}
inline size_t encode_block(const ProducerBlock& block, uint8_t *dst, size_t cap) noexcept {
    if (!dst || !block.frames || block.frames > producer_max_frames ||
        cap < block_header_size + size_t(block.frames) * 4) return 0;
    put32(dst, block.magic);
    put32(dst + 4, block.abi);
    put32(dst + 8, block.frames);
    put32(dst + 12, block.sample_rate);
    put64(dst + 16, block.epoch);
    put64(dst + 24, block.sequence);
    put64(dst + 32, block.capture_time_ns);
    for (uint32_t i = 0; i < block.frames; ++i) {
        uint32_t bits;
        std::memcpy(&bits, &block.samples[i], 4);
        put32(dst + block_header_size + size_t(i) * 4, bits);
    }
    return block_header_size + size_t(block.frames) * 4;
}
inline bool decode_block(const uint8_t *src, size_t size, ProducerBlock& block) noexcept {
    if (!src || size < block_header_size || size > max_block_size) return false;
    const uint32_t frames = get32(src + 8);
    if (!frames || frames > producer_max_frames || size != block_header_size + size_t(frames) * 4)
        return false;
    block.magic = get32(src);
    block.abi = get32(src + 4);
    block.frames = frames;
    block.sample_rate = get32(src + 12);
    block.epoch = get64(src + 16);
    block.sequence = get64(src + 24);
    block.capture_time_ns = get64(src + 32);
    for (uint32_t i = 0; i < frames; ++i) {
        uint32_t bits = get32(src + block_header_size + size_t(i) * 4);
        std::memcpy(&block.samples[i], &bits, 4);
    }
    return true;
}

} // namespace voxmask::wire
