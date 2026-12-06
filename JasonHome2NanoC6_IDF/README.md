# Jason Home 2 NanoC6 — native ESP-IDF candidate

## 2.0.23 bridge-recovery candidate

This branch rebuilds the Nano runtime with the authenticated Oracle bridge enabled.
The signed endpoint manifest selects the canonical server base
`https://141.148.12.165/jason-home-2`.

The Nano starts its authenticated `POST /api/curtain-bridge/sync` loop after home
Wi-Fi and saved bridge credentials are available. It does not call
`/api/curtain-bridge/bootstrap`; that route is absent from the current Jason
Home 2 server source. The status changes to verified only after the sync route
returns valid JSON, and queued acknowledgments remain queued when sync fails.
A stale endpoint returned during credential rotation is replaced by the signed
endpoint from discovery.

This is a prerelease candidate. Its build does not change the OTA channel and
does not flash a Nano. Physical command-acknowledgment and playback acceptance
are still required before activating it on the production device.

## BLE behavior retained from the native migration

The user-proven reference is the phone's original Bluetooth HCI capture:
DN5E58, MTU 512, SmartDawn custom service
`00000074-1972-1925-3022-077119514e44`, GATT write
`01020074-1972-1925-3022-077119514e44`, notification
`01010074-1972-1925-3022-077119514e44`; read requests
`205 → 167 → 2904`; five native effect-list replies with
`20+20+20+20+8 = 88` entries.

The runtime preserves existing NVS and LittleFS credentials and does not erase
or format saved data. Wi-Fi recovery remains available even if BLE or Oracle
transport fails. Signed A/B firmware updates remain manually activated.

## Acceptance before OTA activation

1. Confirm stable BLE connection and all 88 distinct catalog IDs on the Nano.
2. Confirm an authenticated sync reaches the server and an applied GATT command
   returns to the server as an acknowledgment.
3. Confirm curtain animation streaming and playback behavior on the physical
   ESP32-C6.
4. Preserve the current verified restore path until those checks pass.

## Build

The candidate is built by
`.github/workflows/jh2-nano-223-build-bridge-recovery.yml` with ESP-IDF 5.5.1
for ESP32-C6. The workflow creates a signed prerelease package only; it leaves
`jh2-nanoc6-ota/latest.json` unchanged.
