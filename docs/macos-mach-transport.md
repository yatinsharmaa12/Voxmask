# macOS Mach transport — isolated adapter

The next prototype increment implements a bounded Mach sender and receiver worker
in `native/platform/macos/transport/mach_receiver.hpp`. It carries synthetic audio
between separate processes in tests. It does not register a system service, open
audio devices, modify the installed driver, or connect the raw capture harness.

## Receiver contract

- A trusted supervisor supplies a private receive port, expected child PID/effective
  UID, and a 32-byte capability token. Message payloads cannot choose these values.
- The receiver requests a kernel audit trailer, checks PID/effective UID on every
  message, and pins the complete audit token after hello, including PID version.
  The capability token is checked by the existing producer validator.
- A local Mach envelope uses version-specific message IDs for hello, audio, and
  close. Payload length must exactly match the bounded message size. Payloads retain
  the explicit little-endian producer wire format; Mach envelope fields are native.
- Complex messages, reply rights, vouchers, missing/invalid trailers, unexpected
  message IDs, and malformed data terminate the session. Received Mach resources
  are destroyed on every successfully received message, including rejected ones.
- Sends and receive polls wait at most 10 ms in the kernel. The worker must poll
  continuously; none of these operations belongs in the real-time callback.
- A 100 ms lease begins at hello and renews only on accepted audio. Producer loss
  or a stall closes the mailbox on the next poll. OS scheduling can delay that poll;
  the mailbox's independent 250 ms source-age limit still applies to every read.
- Close, validation failure, transport error, lease expiry, and receiver destruction
  close the session. A terminal receiver cannot restart. Reconnection requires a
  new receiver/session, new epoch, and authorized port handoff.
- The receiver borrows its receive right. Its owner must keep the right alive until
  destruction, then release/drain it. One worker owns each receiver and mailbox
  writer. HAL readers only access the existing bounded mailbox.

The frame position supplied to `poll` comes from the consumer's trusted clock,
never from a producer message. Current tests supply a synthetic timeline; real HAL
clock integration and end-to-end latency remain unmeasured.

## Verification

Run from the project root on macOS:

```sh
bash tools/test-macos-transport.sh address,undefined
bash tools/test-macos-transport.sh thread
```

Both configurations passed on the development arm64 Mac. Tests fork a child and
pass a private send right using that isolated test process's bootstrap-port
inheritance, restoring the parent immediately. No global bootstrap service is
registered. The child sends only generated constant PCM and exits without recording.

Ten scenarios cover normal close, abrupt producer exit without close, incorrect
capability token, incorrect expected PID, sequence gap, stale capture time,
non-finite samples, truncated payload, repeated hello, and oversized message.
Two mailbox reads receive the same samples before failure; subsequent reads are
all zero. Terminal receivers refuse further work. The full prototype verification
script includes both transport sanitizer runs; CMake also registers the test on
Apple platforms, but CMake is unavailable on this development host.

## Next integration gate

Update — 8 December 2026: the [broker-to-HAL test path](macos-broker-hal.md) now
passes authenticated port handoff, signing-policy, actual callback PCM,
reconnection, and broker-loss checks. The deployment gates below still apply to
the production service and installed audio host.

The current expected-child identity is suitable for the isolated supervisor test;
it is not signed application authorization. Before connecting the HAL, implement
the broker and launchd service lifecycle, signed-code policy, protected capability
provisioning, receive-right ownership, and reconnect behavior. Then validate actual
audio-host sandbox access, producer crash/restart, concurrent OS readers, and clock
mapping using synthetic markers. The production bundle remains silent.

The installed SDK's `AudioServerPlugIn.h` documents the Mach-service access
allowlist. Kernel audit-trailer definitions are also available in
[Apple's Mach message header](https://github.com/apple/darwin-xnu/blob/main/osfmk/mach/message.h).
