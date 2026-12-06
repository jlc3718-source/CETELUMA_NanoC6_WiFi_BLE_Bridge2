# Nano 2.0.25 candidate — reversible optimization
Base: dbdba635909e9df97ebb806a0fc3bb01e049eb82 (2.0.24).
User scope: Nano only, no Eufy BLE needed. Server Eufy Wi-Fi remains untouched.

## Changes
- Remove Eufy BLE implementation from compilation and main task/scan/status hooks. Explicitly reject obsolete Eufy commands with a truthful failed ACK and advertise unsupported capability. Retain source modules in repository for reversal. NimBLE max connections 2 -> 1, retain proven MTU and RX buffers.
- Remove old HCI diagnostic wrapper from compilation and link flags. Keep all native safety guards and raw receipt counters.
- Catalog completeness checks presence of IDs 0..87, not equality of total count. Report separate expected-range, additional and total entries, and list additional IDs/CIDs/slots/types without deletion. Existing native upload protection and test CID 83928 remain unchanged; 83929 display-only query now matches literal 83929. Actual factory/custom identity must be verified on device (prior guard treats 87+ as potential custom).
- Split delivered history overwrite count from possibly undelivered notice drops; retain ring for local upload consumers. Mark delivered only after successful sync.
- Reduce BLE PHY readback to once per minute or link change; remove duplicate filesystem capacity query; cache persisted auto-OTA flag after initial read. Keep full status payload and fast polling for compatibility with server's replace-not-merge status contract.
- Use 4096-byte initial JSON print buffer, ACK batch must be contiguous prefix to avoid clearing unsent acknowledgments.
- Add heap, largest free block, minimum heap, bridge stack high-water, asset stack high-water, frame overrun, BLE timing, asset failure and sync latency telemetry.
- Signed endpoint rediscovery 60 seconds -> 5 minutes after valid cached endpoint; preserve 10-second discovery when unprovisioned.
- Cache replacement stages and validates new asset SHA-256 and packet structure before atomic rename if partition space allows both. If insufficient space, previous cache must be evicted; log this. Sidecar separately staged; if metadata commit fails, do not trust stale digest. No partition edits.
- Frame pacing uses monotonic deadline and nonzero tick sleep, prevents drift from rounded short sleeps. No change to supported speed range.
- Pending OTA prefers successful server sync + curtain connection after 60 seconds. Allows offline confirmation at 180 seconds to preserve local recovery. Maintain signed manifest/image verification and factory rescue.
- Clean up visible old version/server wording. Keep compatibility aliases, compile-disabled acceptance gate, recovery UI, and legacy wire/storage identifiers deliberately.
- No server code changes, no Eufy Wi-Fi changes, no credential or catalog deletion, no partition change.

## Reversal
Known-good signed 2.0.24 image SHA256 ce4f8fcd44628e9ab73ff373b7a7cc27cde0d40a77eef111689e16beaea5caf4.
Server copy: /srv/jh2-rebuild-input-20261206/nano-2.0.25-optimization/2.0.24-signed/.
Source reversal: use immutable base commit above, or revert individual commits on this candidate branch. Do not force-push the previous release branch. Before activation, retain approved symlink 2.0.24. Once confirmed, signed OTA requires a higher version; rebuild original source as a new signed higher-version rollback if needed. Do not expect changing the approved symlink to downgrade a healthy newer Nano.
Build candidate only; no automatic activation. Verify binary size and product marker, signed manifest, device boot, Wi-Fi, server sync, 88-ID coverage/additional slots, manual power, playback, brightness, speed, reconnection, and cache failure cases before approval. No stack reductions until telemetry measured. Hardware behavior is untested until candidate is actually installed.
