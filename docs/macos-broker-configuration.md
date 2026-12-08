# Production connection configuration — 8 December 2026

The normal HAL source now includes a broker connection supervisor. It remains
disabled by default. No driver or service was installed or restarted for this work.

## Behavior

Initialization sets the HAL clock once. When an explicit broker signing requirement
is compiled into the bundle, a native supervisor thread looks up the fixed allowlisted
`local.voxmask.producer` service and attaches through the existing authenticated
handshake. The broker's kernel audit identity must satisfy that code requirement.
The signed identity and negotiated epoch are pinned by the audio receiver.

An absent or syntactically invalid requirement disables lookup entirely. Missing
services, rejected identities, failed attachment, and disconnected producers leave
the mailbox silent. The supervisor closes each old session and waits one second
before retrying; each successful attachment uses a new token and epoch. A connection
that never delivers hello is closed after a 500 ms setup deadline. Normal producer
loss uses the receiver's existing 100 ms lease and the mailbox's 250 ms source-age
limit. These are application limits, not guarantees of OS scheduling latency.

Lookup, signing validation, handshake, receiver polling, and retry waits stay off
the HAL audio callback. Stop wakes a retry wait, joins the threads, silences the
mailbox, then releases the receive right. OS lookup/signing calls may still delay
control-plane shutdown; the audio callback independently rejects expired samples.
Repeated initialization with the same host does not reset the running clock.

## Build configuration

The default remains the development silent bundle:

```sh
bash tools/build-macos-hal.sh
```

After choosing and reviewing the real broker's designated signing requirement,
place its text in a local UTF-8 file and build explicitly:

```sh
bash tools/build-macos-hal.sh --broker-requirement /absolute/path/broker-requirement.txt
```

The builder accepts at most 8,192 bytes, rejects empty/NUL-containing input, checks
the requirement syntax with Security.framework, and embeds the policy as a C++
string in the binary before signing. Syntax validity does not establish that a
policy is appropriately restrictive. The policy is not loaded from an environment
variable or mutable user file by the audio host.

Each invocation regenerates `build/macos/broker-config.h`; running the default
command again clears a previously configured policy. The bundle remains ad-hoc
signed for development. Neither build command installs it, registers launchd jobs,
changes audio defaults, or starts capture.

The broker's `--peer-requirement` is a separate policy authorizing the consumer
audio host. Both directions need reviewed identities. The current broker service
still closes authorized attachments silently because converted-audio publishing
is not implemented.

## Verification

Supervisor tests pass under AddressSanitizer/UndefinedBehaviorSanitizer and
ThreadSanitizer. They cover disabled/invalid policy without lookup, missing-service
retries, arrival of a service, signed broker acceptance, rejection of a mismatched
signature requirement, reconnect with fresh epochs, stop during a retry wait,
and mailbox silence after stopping an active connection.

Build checks also passed for an explicit test policy and for rejection of invalid
policy text. A subsequent default build confirmed that the generated policy was
empty. The test policy was never installed or used to connect to a system service.

These tests use a controlled resolver and private Mach ports. They do not verify
real launchd domain visibility, audio-host sandbox access, or production certificate
policies. The next deployment step is to resolve the service account/domain and
review both signing identities, then prepare an installable configuration and
qualify the opted-in bundle in the actual audio host. No AI model or microphone
publisher is connected yet.
