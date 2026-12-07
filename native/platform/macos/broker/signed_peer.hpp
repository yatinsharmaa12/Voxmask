#pragma once
#include "connection.hpp"
#include <Security/Security.h>

namespace voxmask::broker {
// Control plane only: Security.framework may allocate and block.
class SignedPeer final {
public:
    explicit SignedPeer(const char* requirement) noexcept {
        if (!requirement || !*requirement) return;
        auto text = CFStringCreateWithCString(nullptr, requirement, kCFStringEncodingUTF8);
        if (!text) return;
        SecRequirementCreateWithString(text, kSecCSDefaultFlags, &requirement_);
        CFRelease(text);
    }
    SignedPeer(const SignedPeer&) = delete;
    SignedPeer& operator=(const SignedPeer&) = delete;
    ~SignedPeer() { if (requirement_) CFRelease(requirement_); }
    bool valid() const noexcept { return requirement_ != nullptr; }
    static bool authorize(audit_token_t audit, void* context) noexcept {
        auto* self = static_cast<SignedPeer*>(context);
        if (!self || !self->requirement_) return false;
        auto token = CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(&audit), sizeof(audit));
        if (!token) return false;
        const void* keys[] = {kSecGuestAttributeAudit};
        const void* values[] = {token};
        auto attributes = CFDictionaryCreate(nullptr, keys, values, 1,
            &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        SecCodeRef code = nullptr;
        const bool accepted = attributes &&
            SecCodeCopyGuestWithAttributes(nullptr, attributes, kSecCSDefaultFlags, &code) == errSecSuccess &&
            SecCodeCheckValidity(code, kSecCSStrictValidate, self->requirement_) == errSecSuccess;
        if (code) CFRelease(code);
        if (attributes) CFRelease(attributes);
        CFRelease(token);
        return accepted;
    }
private:
    SecRequirementRef requirement_ = nullptr;
};
} // namespace voxmask::broker
