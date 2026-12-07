# Producer transport contract — M2 follow-up

The installed macOS endpoint is silent and system-visible. The source tree now has
the validation layer and a bounded mailbox read path in the AudioServerPlugIn.
The installed bundle has not been replaced. Cross-process producer transport is
still required before any application can send converted audio to the endpoint.

## Handshake

The producer sends a versioned `ProducerHello` containing the fixed magic, protocol
ABI, negotiated sample rate, mono channel count, nonzero session epoch and a
32-byte capability token. The consumer compares the token in constant time and
accepts only 44.1, 48 or 96 kHz mono. One validator accepts one epoch; a second
producer cannot replace it without a new consumer session.

The token is an authorization capability, not a password or a replacement for OS
peer identity. The eventual macOS transport must authenticate the process with a
Mach-service/XPC peer check and keep this token in protected session state. It must
not accept a token from an unauthenticated webpage or model bundle.

## Audio blocks

Each block carries ABI/magic, frame count, rate, epoch, sequence, and a monotonic
capture timestamp followed by up to 960 mono float frames. The validator accepts
only contiguous sequences beginning at zero. It rejects duplicates, gaps, wrong
epochs, future timestamps, data older than 250 ms, unsupported formats, oversized
blocks and non-finite samples. A rejected block never reaches the endpoint.

Close invalidates the epoch. The endpoint's default behavior for a closed producer,
missing block, stale block or validation error is zero-filled output. There is no
raw-input fallback.

A validator/session is single-use once its handshake succeeds, including after
close. A subsequent connection requires a new session object and fresh epoch.
The mailbox retains the original capture timestamp: publication cannot renew the
250 ms source-age allowance. Overflowing output-frame ranges are rejected, and
publication refusal closes the session instead of reporting successful delivery.

The wire format must be serialized explicitly as little-endian fixed-width fields;
the C++ structs are test representations, not a promise that padding can be sent
between processes. A real transport must frame messages, bound message size, reject
version changes, and authenticate the peer before accepting PCM.

## Current implementation and tests

`native/audio/producer_protocol.hpp` implements the handshake and block validator.
`native/tests/producer_protocol_test.cpp` covers bad tokens, repeated handshakes,
epochs, sequence gaps/duplicates, timestamp age, finite values, format limits and
close behavior. `native/audio/producer_mailbox.hpp` stores up to eight 960-frame
blocks keyed to HAL output sample positions. Readers fill gaps with silence and
discard blocks older than 250 ms. Its samples and metadata are atomic so concurrent
HAL clients and a writer have no C++ data race. The HAL callback neither locks nor
allocates. A test-only injection symbol proves that two clients receive the same
synthetic block and that closing an epoch returns silence. The production bundle
does not export this injection symbol.

`native/audio/producer_wire.hpp` now serializes hello and audio messages with
explicit little-endian fields, exact lengths and bounded sample counts.
`native/audio/producer_session.hpp` combines token/sequence validation with HAL
sample-time placement. It schedules accepted blocks 20 ms ahead of the trusted
HAL clock, advances contiguous blocks without a gap, and resets placement if the
producer falls more than 10 ms behind. These are initial scheduling rules, not
measured latency. A rejected block closes the session and silences the mailbox.
The isolated HAL test uses serialized messages and covers bad token, two readers,
normal close and missing sequence. Both native sanitizer suites pass.

The receiver and callback mailbox are ready for a transport adapter, not yet a
connected desktop producer. The next adapter should use a Mach service listed under
`AudioServerPlugIn_MachServices` in the plug-in bundle, authenticate the peer,
copy validated 48 kHz blocks into the mailbox with HAL sample-time alignment. The
adapter must be tested with producer crash, disconnect, token mismatch, stale output
and simultaneous clients before the silent endpoint can carry transformed audio.

The bundle declares `local.voxmask.producer` in its Info.plist. Declaration
alone does not publish a Mach port or authenticate a client. The SDK describes an
allowlist of services the plug-in may access, not permission to register a server
in the audio host. A broker/service lifecycle and plug-in connection are still
required. `DoIOOperation` must never send a Mach message, allocate, wait, or parse
untrusted variable-length data.

## Isolated Mach adapter

`native/platform/macos/transport/mach_receiver.hpp` now implements bounded
cross-process delivery into a `ProducerSession`. This adapter runs only in an
isolated test executable; it is not compiled into the HAL bundle. See
[the Mach adapter status](macos-mach-transport.md) for verified behavior and the
remaining service/identity integration gates.
