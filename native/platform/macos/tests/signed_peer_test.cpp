#include "../broker/signed_peer.hpp"
#include <cassert>
#include <iostream>

int main() {
    using voxmask::broker::SignedPeer;
    SignedPeer invalid("this is not a signing requirement");
    assert(!invalid.valid());
    audit_token_t audit{};
    mach_msg_type_number_t count = TASK_AUDIT_TOKEN_COUNT;
    assert(task_info(mach_task_self(), TASK_AUDIT_TOKEN,
                     reinterpret_cast<task_info_t>(&audit), &count) == KERN_SUCCESS);
    SecCodeRef self = nullptr;
    SecRequirementRef requirement = nullptr;
    CFStringRef text = nullptr;
    assert(SecCodeCopySelf(kSecCSDefaultFlags, &self) == errSecSuccess);
    assert(SecCodeCopyDesignatedRequirement(self, kSecCSDefaultFlags, &requirement) == errSecSuccess);
    assert(SecRequirementCopyString(requirement, kSecCSDefaultFlags, &text) == errSecSuccess);
    char buffer[8192]{};
    assert(CFStringGetCString(text, buffer, sizeof(buffer), kCFStringEncodingUTF8));
    SignedPeer matching(buffer);
    assert(matching.valid());
    assert(SignedPeer::authorize(audit, &matching));
    SignedPeer wrong("identifier \"local.voxmask.deliberately.wrong\"");
    assert(wrong.valid() && !SignedPeer::authorize(audit, &wrong));
    assert(!SignedPeer::authorize(audit, &invalid));
    assert(!SignedPeer::authorize(audit, nullptr));
    CFRelease(text); CFRelease(requirement); CFRelease(self);
    std::cout << "Signed peer: audit-token identity, matching requirement and fail-closed policy passed\n";
}
