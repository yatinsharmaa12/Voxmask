# Prototype delivery status

Scope agreed on 7 December 2026: complete the available audio prototype and
document the remaining release gates. This is not a completed voice-conversion app.

## Delivered capabilities

- Go CLI for explicit device enumeration, bounded capture diagnostics, and opt-in
  original-voice headphone monitoring.
- Native C++ callbacks, bounded queues, diagnostic worker, and fail-silent fault handling.
- Offline synthetic buffer diagnostic with numeric JSON output.
- Versioned producer codec, capability-token validator, single-use sessions, and
  bounded multi-reader mailbox. These are transport building blocks, not an
  authenticated cross-process connection.
- macOS silent HAL prototype, isolated synthetic producer tests, development
  bundle build/signing, and separate manual installation/removal tooling.
- Follow-up: isolated Mach cross-process sender/receiver with kernel audit-peer
  checks, capability validation, bounded messages, and producer-loss expiry; see
  [transport progress](macos-mach-transport.md). The installed HAL is not connected yet.
- Follow-up on 8 December: [broker-to-HAL integration](macos-broker-hal.md) passes
  in an isolated test host. A signed-peer policy and silent launchd broker executable
  build successfully; production configuration and installed-host wiring remain.
- Production HAL service lookup and reconnection are now implemented behind an
  explicit build-time signing policy. [Configuration tests](macos-broker-configuration.md)
  pass; service provisioning and installed-host qualification remain.
- A [development provisioning package](macos-provisioning.md) is staged with frozen
  broker/driver artifacts, signing policies, a launchd plist, integrity checks, and
  an installed-driver rollback snapshot. Installation remains explicitly unapproved
  and unperformed pending identity/account/sandbox review.
- One-command offline verification: `bash tools/verify-prototype.sh` from the project root.

Build outputs are `bin/voxmask-audio` and, on macOS,
`build/macos/VoxMaskSilent.driver`. Verification never opens a physical audio device,
installs a bundle, changes a default device, or restarts Core Audio. Go caches default
to `build/`; toolchain downloads and module network lookup are disabled.

## Completion fixes

Mailbox expiry now uses the original capture time, preventing transport delay from
extending the 250 ms age limit. Frame-range overflow is rejected on publication and
read. Sessions fail closed when mailbox publication fails, and a successfully
established validator cannot be reused after close. Reconnection requires a new
session and epoch. Regression tests cover each case.

Mailbox sample/timeline atomics are checked for lock-free support at compile time.
CMake test assertions stay enabled in Release configurations. The direct native
test runner also exercises invalid-version and null-handle C ABI calls.

## Verification — 7 December 2026

Verified on the development macOS arm64 host with Go 1.27.1 and Apple Clang:

- Go package tests, Go race detector, and `go vet`.
- CLI build and synthetic `buffer-check`: passed; 1,440,000 simulated frames,
  one intentional overflow, 8,160 expired frames, 480 zero-filled missing frames.
- Native tests with AddressSanitizer/UndefinedBehaviorSanitizer and ThreadSanitizer.
- Isolated HAL factory, properties, format, multi-client mailbox, silence, and clock
  tests under both sanitizer configurations.
- Development driver build, plist lint, signature verification, and absence of
  test injection symbols in the production bundle.

CMake/CTest was not run because CMake is not installed on this host. The direct
compiler runner covers the same native test sources. Historical installed-driver
evidence is in `M2-macos-virtual-microphone.md`; this delivery does not claim a new
installed-driver or physical-device qualification run.

## Remaining full-app release gates

| Area | Required evidence/work |
| --- | --- |
| Models | Two licensed synthetic presets, signed bundle provenance, offline inference, measured quality and speaker-identity evaluation |
| Media host | Separate supervised process, controller lease, model framing/resampling, clock drift handling, transformed-only monitoring |
| macOS transport | Isolated adapter and child-process fault tests pass; service broker, signed-code authorization, protected handoff, and real HAL end-to-end delivery remain |
| Desktop app | Session controller and Wails/React interface, settings, meters, errors, and explicit calling-app routing guidance |
| Hardware | Permission denial/revocation, headphones, USB/hotplug, suspend/resume, long runs, independent latency measurements |
| Endpoint | Actual OS simultaneous readers, calling-app compatibility, uninstall/reinstall, service restart and failure qualification |
| Distribution | Project license decision, signed/notarized installer, rollback, supported-OS matrix, software/model bill of materials |

The raw-monitor harness must not be wired to the virtual microphone as a conversion
feature. Windows and Linux production endpoints are outside this macOS prototype.
