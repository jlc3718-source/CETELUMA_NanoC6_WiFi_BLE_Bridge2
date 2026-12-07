# Nano 2.0.31 cache/buffer candidate

Derived from 2.0.30 (7fb164d0066a94253757a24e26038ae63d83dbbf). Runtime tuning schema and NVS unchanged. No AI planner, scene composition, packet format, BLE timing, OTA partition, provisioning, or secrets changes.

- Two content-addressed verified cache slots in existing LittleFS; reclaim older slot first when necessary. Cache hit rehashes and validates packet structure once. New downloads validate SHA-256 and packet structure before promotion, with one bounded retry; transient empty reads are bounded.
- Eliminate duplicate preflight parse of a freshly verified asset. Explicit 4 KiB stdio read-ahead requested, fallback to libc buffering if unavailable.
- No concurrent download/playback, persistent asset TLS, adaptive BLE pacing or protocol changes in this candidate. These require separate testing. No performance claims until physical tests.
- Preserve 2.0.25 and 2.0.30 signed packages; rollback after successful OTA may require higher-version signed rebuild. Existing tuning stored in NVS.
