# Local development provisioning — 8 December 2026

A verified review package is staged at
`build/provisioning/local-review-2026-12-08`. Nothing was installed, no account was
created, and no audio service was restarted.

## Local findings

- The signing-identity check, repeated outside the sandbox, reported zero valid
  code-signing identities. This package uses an exact code-hash pin for its frozen
  ad-hoc broker, not a Developer ID release identity.
- Device enumeration confirmed the previously installed `VoxMask Prototype (Silent)`
  input alongside the built-in devices. Enumeration did not capture or play audio.
- The process check showed `/usr/sbin/coreaudiod` running as UID 202. Its signature
  verified outside the sandbox and its designated requirement is
  `identifier "com.apple.audio.coreaudiod" and anchor apple`.
- This is a **candidate consumer policy**. Process enumeration does not prove where
  the VoxMask bundle is mapped, and authenticating Apple's host does not identify
  a particular plug-in within that host. Both points remain installation gates.
- `_voxmask` is proposed as a dedicated non-root service account. No UID was
  allocated and no account existence or privilege assumption is made by staging.

## Package contents

- `bin/voxmask-broker`: frozen broker whose code hash is embedded in the staged HAL.
- `HAL/VoxMaskSilent.driver`: configured, ad-hoc signed development bundle.
- `policies/`: broker and candidate consumer requirements plus compiled-policy evidence.
- `launchd/local.voxmask.producer.plist`: concrete proposed system-domain service
  configuration, using an argument array and the proposed `_voxmask` account.
- `rollback/VoxMaskSilent.driver`: signature-verified snapshot of the installed
  bundle, copied without changing its source. Recheck current installed state
  before using this snapshot for a future rollback.
- `manifest.json`: destination paths, unresolved gates, and SHA-256 inventory.
- `REVIEW.txt`: package limits and review notes.

The proposed broker path is `/Library/Application Support/VoxMask/Prototype/voxmask-broker`;
the launchd plist would live in `/Library/LaunchDaemons`. These are proposals only.
The plist cannot be loaded successfully until its executable and service account
are provisioned. The existing driver would need a reviewed replacement procedure.

## Reproduce and verify

```sh
python3 -m unittest discover -s tools/tests -p 'test_*.py'
python3 tools/prepare-macos-provisioning.py prepare --development \
  --output build/provisioning/NEW-DIRECTORY \
  --consumer /usr/sbin/coreaudiod --service-account _voxmask
python3 tools/prepare-macos-provisioning.py verify \
  build/provisioning/local-review-2026-12-08
```

The preparation tool refuses existing output directories. It freezes the broker
before building the configured HAL, then rebuilds the workspace's default HAL
with lookup disabled. It verifies package signatures, the broker's exact code-hash
requirement, plist structure, and file inventory. Missing, extra, changed, or
symlinked payloads are rejected. System signature validation may require execution
outside a restricted sandbox; no verification bypass is implemented.

Nine provisioning tests passed, including integrity changes, path traversal,
symlink rejection, account constraints, overwrite refusal, and rollback snapshots.
The staged bundle signatures and plist syntax also passed. Manifest hashes detect
accidental alteration; an unsigned manifest is not protection against someone who
can replace both the payload and manifest.

## Installation gates

The manifest intentionally reports `ready_to_install: false`. Before installation:

1. Confirm the process that loads VoxMask and review the candidate host policy's
   authorization scope. Do not broaden it to all Apple-signed processes.
2. Review and provision a dedicated account, verifying its nonzero UID, group,
   disabled login, and filesystem privileges; do not reuse `_coreaudiod`.
3. Confirm system-domain Mach-service visibility and actual audio-host sandbox access.
4. Review root-owned, non-writable deployment paths, the existing-driver backup,
   atomic replacement, service activation, and rollback while audio is idle.

The broker still closes authorized attachments silently. Installing this package
would not add voice conversion or route physical microphone audio.

Apple documents the [HAL Mach-service allowlist](https://developer.apple.com/library/archive/qa/qa1811/_index.html)
and [launchd service/account configuration](https://developer.apple.com/library/archive/documentation/MacOSX/Conceptual/BPSystemStartup/Chapters/CreatingLaunchdJobs.html).
