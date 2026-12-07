# Nano 2.0.31 cache/buffer candidate

Derived from 2.0.30 (7fb164d0066a94253757a24e26038ae63d83dbbf). Runtime tuning schema and NVS unchanged. No AI planner, scene composition, packet format, BLE timing, OTA partition, provisioning, or secrets changes.

- Two content-addressed verified cache slots in existing LittleFS; reclaim older slot first when necessary. Cache hit rehashes and validates packet structure once. New downloads validate SHA-256 and packet structure before promotion, with one bounded retry; transient empty reads are bounded.
- Eliminate duplicate preflight parse of a freshly verified asset. Explicit 4 KiB stdio read-ahead requested, fallback to libc buffering if unavailable.
- Single-owner HTTPS handle borrowed from bridge for asset GET when HTTPS is active, returned only after complete verified response, discarded on error; WSS mode still releases WSS before one-shot asset TLS, avoiding a second TLS session. Reuse is opportunistic, not guaranteed by the peer.
- Adaptive BLE pacing uses configured packetBurst as ceiling; halves on transient queue congestion, recovers one packet per 64 successful writes; reports congestion and effective burst.
- No concurrent download/playback or unverified protocol changes. No performance claims until physical tests.
- Preserve 2.0.25 and 2.0.30 signed packages; rollback after successful OTA may require higher-version signed rebuild. Existing tuning stored in NVS.
