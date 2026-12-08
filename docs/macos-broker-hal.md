# Broker-to-HAL integration — 8 December 2026

Synthetic audio now travels from a separate broker process, through an authenticated
connection handshake and Mach receiver worker, into the actual HAL bundle's
`DoIOOperation` callback in an isolated host. The installed driver is unchanged.

## Implemented

- `broker/connection.hpp`: bounded attachment request/reply, private audio send-right
  handoff, random nonce, fresh 32-byte capability token and nonzero session epoch.
  Each side checks the other's kernel audit identity through a required policy.
  Rejected messages release their Mach rights. The consumer pins the broker's full
  audit token and negotiated epoch before accepting its first audio message.
- `broker/signed_peer.hpp`: a production policy implementation that resolves the
  running process by its audit token with Security.framework, then validates an
  explicit code-signing requirement. Missing, invalid, or mismatched policies fail
  closed. No PID-only production fallback is provided.
- `broker/hal_worker.hpp`: a control-plane handshake and native receiver thread.
  It uses the HAL clock for sample placement and the existing mailbox for callback
  reads. Stop joins the worker before releasing the receive right; unload stops it.
  Reconnection creates a new session and token/epoch without restarting the HAL.
- `broker/main.cpp`: a launchd check-in executable requiring an explicit consumer
  signing requirement. It currently acknowledges an authorized attachment and
  closes it silently: there is no converted-audio publisher yet. Synthetic PCM is
  compiled only into tests, not the service executable.
- `local.voxmask.producer.plist.in`: a review template for the named Mach service.
  Its executable, service account, and consumer requirement are intentionally
  unresolved. No installer loads this template.

Direct worker connection entry points are enabled only in the dedicated
`VOXMASK_HAL_BROKER_TESTING` bundle. The normal driver now includes a connection
supervisor, enabled only by an explicit build-time broker signing policy. The
default build performs no lookup and remains silent. Test injection symbols never
ship in the normal bundle. See [production connection configuration](macos-broker-configuration.md).

## Verified

Both AddressSanitizer/UndefinedBehaviorSanitizer and ThreadSanitizer runs pass:

- Consumer and broker reject unexpected process identities during attachment.
- Generated samples reach `DoIOOperation` for two independent clients, with buffer
  guards intact, using the HAL's monotonic clock mapping.
- Normal close and reconnection work with the same loaded HAL and mailbox.
- Killing the broker causes lease expiry and zero-valued callback output.
- Explicit stop and bundle unload shut down the worker and release the audio port.
- The signing policy accepts the test executable's designated requirement and
  rejects mismatched, malformed, and absent requirements.

The cross-process test uses explicit parent/child identities and private port
inheritance; the signing-policy test separately exercises real Security.framework
validation. These checks do not establish production authorization for an actual
Core Audio host or prove access through its sandbox.

```sh
bash tools/test-macos-broker.sh address,undefined
bash tools/test-macos-broker.sh thread
bash tools/build-macos-broker.sh
```

The standard `tools/verify-prototype.sh` includes these checks and builds
`bin/voxmask-broker`. CMake targets are registered too; CMake remains unavailable
on this development machine.

## Deployment gates

1. Select the actual signed broker identity and audio-host authorization policy.
   A code requirement for a test executable is not a production policy; an audio
   host's identity also needs review against the intended plug-in trust boundary.
2. Resolve the service domain and dedicated account, then generate an installable
   launchd configuration with absolute paths and controlled permissions. The
   service template does not grant sandbox access or install anything.
3. Qualify the implemented production HAL service lookup, policy configuration,
   and controlled reconnection inside the real AudioServerPlugIn host. Supervisor
   tests use a controlled resolver; installed sandbox access is not yet validated.
4. Implement a validated converted-audio publisher. The shipping broker is silent,
   and must never route the raw-monitor harness to the endpoint.
5. Review and test installation/rollback, then perform OS multi-client capture,
   crash/restart, and routing validation on the installed endpoint.

Reference: Apple's [code identity attributes](https://developer.apple.com/documentation/security/guest-attribute-dictionary-keys)
and [launchd service lifecycle](https://developer.apple.com/library/archive/documentation/MacOSX/Conceptual/BPSystemStartup/Chapters/CreatingLaunchdJobs.html).
