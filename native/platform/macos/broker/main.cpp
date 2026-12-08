// Development service skeleton: authenticates attachment and closes silently.
// No microphone, synthetic source, model, or external producer ingress ships here.
#include "signed_peer.hpp"
#include <servers/bootstrap.h>
#include <csignal>
#include <cstdio>

namespace { volatile sig_atomic_t stopping = 0; void stop(int) { stopping = 1; } }
int main(int argc, char** argv) {
    if (argc == 3 && !std::strcmp(argv[1], "--validate-requirement")) {
        voxmask::broker::SignedPeer policy(argv[2]);
        if (!policy.valid()) { std::fprintf(stderr, "Invalid signing requirement\n"); return 2; }
        std::puts("Signing requirement syntax is valid; identity authorization still requires review.");
        return 0;
    }
    if (argc != 3 || std::strcmp(argv[1], "--peer-requirement")) {
        std::fprintf(stderr, "Usage: voxmask-broker --peer-requirement '<designated consumer code requirement>'\n");
        return 2;
    }
    voxmask::broker::SignedPeer policy(argv[2]);
    if (!policy.valid()) { std::fprintf(stderr, "Invalid signing requirement\n"); return 2; }
    mach_port_t service = MACH_PORT_NULL;
    if (bootstrap_check_in(bootstrap_port, "local.voxmask.producer", &service) != KERN_SUCCESS) {
        std::fprintf(stderr, "No launchd service available; broker not started\n"); return 1;
    }
    std::signal(SIGTERM, stop);
    std::signal(SIGINT, stop);
    while (!stopping) {
        voxmask::broker::ProducerConnection connection;
        if (!voxmask::broker::accept(service, voxmask::broker::SignedPeer::authorize, &policy, connection)) continue;
        if (voxmask::broker::begin(connection))
            voxmask::mach_transport::send(connection.audio, voxmask::mach_transport::close_id, nullptr, 0);
    }
    mach_port_mod_refs(mach_task_self(), service, MACH_PORT_RIGHT_RECEIVE, -1);
    return 0;
}
