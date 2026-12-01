# Anderson Lights development

Repository: `jlc3718-source/CETELUMA_NanoC6_WiFi_BLE_Bridge2`.
The canonical source is `firmware/`; the Android app displays its web UI.

## Fast delivery

The user requests minimal time from a change request to a finished BIN and
authorizes routine edits, commits, build branches, builds, artifact downloads,
publishing, signed OTA-channel advancement, and merging verified changes without
repeated confirmation. Make reasonable implementation choices. Deliver the finished
APP-only binary; do not stop after starting a build.

**Standard Anderson process:** once an authorized firmware/UI change starts, carry it straight through editing, focused validation, exact branch build, artifact verification, stable release publication, signed OTA-channel advancement, retention cleanup, merge to `main`, and delivery of the finished BIN without stopping for intermediate approval or status. Stop only for a genuine authorization, safety, or correctness blocker that requires the user.

1. Start from the latest `main` source. Reuse the current handoff and this file,
   and read only files relevant to the requested change. Put the requested change
   set together on one `codex/release-current` branch. Avoid reconstructing project history.
2. Keep changes focused. Run `python tools/release.py bump` once unless the user
   supplied a version, then `python tools/release.py prepare` plus focused checks
   for the changed behavior. Do not add unrelated refactors or dependency changes.
3. Push the exact change branch once the focused checks pass. Its push starts the
   cached GitHub Actions firmware build. Avoid duplicate builds and do not clear a
   working dependency/object cache.
4. Follow the build for the exact submitted revision. Verify the artifact manifest,
   version, SHA-256/digest, embedded UI/source provenance, and OTA-slot fit.
5. As soon as that exact branch build succeeds, download and give the user the
   verified APP-only BIN immediately. Do not wait for an identical `main` rebuild.
6. Unless the user explicitly says the build is test-only or must not be deployed,
   automatically publish every newly verified firmware BIN as the newest stable
   Anderson GitHub Release and then advance the signed `ota/latest.json` manifest to
   that exact release. Do not wait for a separate request to publish it. Verify the
   public release asset exists and matches the exact version, byte size, SHA-256, and
   build commit before signing or advancing the OTA manifest.
7. Retain exactly two Anderson firmware-build generations in GitHub Actions: the
   current successful firmware build plus the immediately previous successful
   firmware build. Delete older completed production firmware/release workflow runs; their associated
   artifacts are deleted with them. Keep separate Android and test workflow artifacts.
8. Retain exactly two stable Anderson GitHub Releases and BIN assets: the newest
   signed release plus one previous backup release. After a newer stable Anderson
   release is published, automatically delete older Anderson releases/assets while
   leaving Git tags/source history intact. The NanoC6 OTA slots likewise retain
   current firmware plus the immediately previous firmware.
9. Merge the verified change into `main` as part of the same task. If the merge
   changes firmware source, compiler inputs, generated UI inputs, dependencies, or
   other build inputs relative to the verified branch revision, rebuild and verify
   the resulting revision. Otherwise do not repeat an identical build.
10. Save the BIN as a user deliverable. Normal finished firmware is already published
    for automatic OTA installation; mention the manual Settings → Firmware Update path
    only as a recovery/fallback option. Keep completion brief.

Skip optional checks after the changed behavior, successful compile, correct
artifact, OTA fit, stable release publication, and signed OTA-channel advancement
have been established. Do not promise a fixed turnaround; change complexity and the
GitHub runner queue vary.

## Preserve these unless the user requests a change

- Existing Wi-Fi defaults/connection behavior, BLE frames/GATT, and partition map.
- Shirley/Jason independent PINs, access rules, and protected recovery.
- Saved NVS key names and formats, events, colors, names, and effects.
- Supported user effects are Jump, Flash (existing Strobe engine), and Solid/Static. Breath is temporarily unavailable in every UI and runtime path; preserve its engine and enum ID for later restoration. Legacy Breath/Pulse and Strobe/Twinkle values map to Flash. Legacy Gradient ID 3 remains reserved; unrelated retired/unknown effects map to Jump.
- Software speeds `2000/1000/500/250/100 ms`; Solid holds the first palette color.
- Do not use an unconditional uptime-based maintenance reboot. Reboot at **00:00, 06:00, 12:00, and 18:00 local controller time** when the clock is valid. Each scheduled slot must fire at most once, initialize after boot/time-sync without immediately re-firing an already-passed slot, and defer while firmware update/reboot activity is active. System Monitor must show the next scheduled maintenance reboot and a live countdown. While saved Wi-Fi credentials exist and the controller is disconnected, retry the saved network every 30 seconds; if it remains continuously offline for 10 minutes despite retries, reboot as a last-resort recovery. Reset the offline watchdog immediately after reconnection.
- Successful Wi-Fi recovery must stop fallback AP mode and renew NTP/mDNS. Preserve saved credentials. Do not reboot repeatedly when no credentials are configured.
- v3.0.1 and later use the approved third-reference Anderson Home dashboard as the visual source of truth: integrated Anderson Home branding, dark translucent glass controls, prominent ON/OFF controls, monochrome brightness bar, effect/schedule cards, square dimensional favorite-color tiles, feature tiles, and floating bottom navigation. Do not restore the retired v3 hero/rainbow sprite. Do not regress to the generic logo-card/tab-bar layout unless the user explicitly requests it.
- Settings includes the v3.0.16 Live Color Tuning panel: an embedded RGB wheel with an exact live HEX/RGB readout, on-screen color preview, switchable live-to-lights updates, and an explicit Preview on Lights button. Tuning is temporary and must not silently save or rewrite event/theme colors.
- The Android APK is frozen; do not modify or rebuild it unless the user explicitly
  reverses that instruction. Normal Anderson changes belong in the firmware/web UI.
- The profile/login chooser must not show the emergency APP-only firmware recovery uploader; keep firmware recovery available through the existing backend/manual recovery paths only.

## Remote OTA behavior

- With saved Wi-Fi connected, current firmware checks and installs a verified newer release during boot, before loading the full dashboard or initializing BLE/event storage. The small boot status/recovery page stays responsive and feeds the watchdog while the existing bounded signed updater runs. Offline startup continues to normal Wi-Fi recovery; periodic checks run hourly, with bounded retry/backoff after failures.
- Three consecutive boots that fail to reach two minutes of normal operation enter minimal recovery mode, keeping Wi-Fi, signed updates, boot status, and the existing protected APP-only recovery uploader available without starting BLE or the full dashboard. A newer firmware version or a verified recovery upload resets the boot-attempt count. Normal logout revokes only its own session and does not reboot the controller.
- A newer release is installed automatically only after the existing ECDSA manifest
  verification, version/URL/size checks, exact streamed SHA-256 verification, and
  successful write to the inactive OTA slot. Downgrades remain blocked.
- Keep the manual `Check for Remote Update`, `Install Verified Remote Update`, and
  local APP-only upload controls as recovery/fallback paths unless explicitly changed.
- Publish the exact verified branch artifact before advancing the signed OTA manifest;
  never advertise a BIN in `latest.json` before that release asset exists.
- Built-in event palettes are editable through saved per-event overrides. The UI must
  allow visible removal as well as addition of colors while keeping at least one color;
  preserve event identity, ordering, schedules, and unrelated event settings.
- Color buttons, tiles, and previews use recognizable browser-facing named colors while **never changing** the separate calibrated LED RGB codes. Quick Colors must show each color name; screens must never render the raw calibrated RGB instead of a known name's display color.
- Built-in event scheduling has three selectable profiles: **1** = the 28 approved Scene Favorites using the basic/original color families, **9** = the expanded holiday calendar using the basic nine-color palette, and **16** = the expanded calendar using the expanded 16-color palette. Per-event edits use one persistent override slot and routine firmware upgrades must preserve those edits.
- The Favorites page shows a single full-area scene button for every favorite, highlighting the currently running scene. Manage membership through Events or Custom Shows; do not add toggle-shaped decorations or separate checkboxes to scene tiles. The approved built-in Scene Favorites list currently contains 28 entries and the **1** schedule mirrors that list.
- The current named palette is Red `#FF0000`, Orange `#FF0D00`, Pink `#FF0024`, Yellow `#E08700`, Green `#28FF00`, Cyan `#00BD4C`, Blue `#0D00FF`, Purple `#5B00E6`, White `#FFFFFA`, Teal `#00B4B4`, Sky Blue `#0096FF`, Amber Gold `#FFA000`, Lavender `#B464FF`, Navy Blue `#001478`, Burgundy `#87002D`, and Silver Gray `#A0A5AF`. Browser-facing swatches use recognizable reference colors while calibrated LED payload values remain separate. Existing named slots may be tuned/overwritten through Live Color Tuning; do not add or delete palette slots from the UI.
- Settings includes a separate **Backup & Restore** sub-tab. It backs up the user-selected categories automatically once per week and supports manual backup/restore. A failed backup must preserve the previous verified generation; restore must prevalidate the complete snapshot and retain a recoverable prior-state journal until commit.

## Source map

- `firmware/web/index.html`: interface, previews, controls, profile UI.
- `firmware/src/main.cpp`: API routes, auth, NVS custom data, OTA, main loop.
- `firmware/src/RemoteUpdate.cpp`: signed remote-update discovery/download/install.
- `firmware/src/BleController.cpp`: dual-controller BLE and software effects.
- `firmware/src/AndersonDiagnostics.cpp`: opt-in bounded async HTTPS event uploading to the isolated Oracle diagnostics service; never add static credentials or hold up light control.
- `firmware/src/Scheduler.cpp`, `EventCatalog.cpp`: timing/event resolution and the single built-in event palette.
- `firmware/src/SettingsStore.cpp`: persistent device settings.
- `tools/release.py`, `.github/workflows/compile-anderson-home-multi.yml`: release path.
- `.github/scripts/anderson-retention.sh`, `.github/workflows/anderson-retention.yml`:
  current-plus-one build/release retention policy.

- Current event/palette behavior is defined by the 1/9/16 schedule profiles above, with Yellow calibrated to `#E08700`. Preserve the 16 named slots and the current color-correction table.

## Project identities and two-generation housekeeping (October 2026)

Canonical, separate products:

- **Anderson Home:** NanoC6 firmware and its Android shell. Production source on `main`, signed OTA channel on `ota`.
- **Jason Home 2:** Android package `com.jasonhome2.app`, its independent WebView/web application, plus its Oracle-hosted Eufy controller. Do not substitute any old Jason Home 5.x application/build.

For each project, retain exactly **newest verified complete release + the immediately previous verified complete release** in the user-facing release area. A complete release includes applicable source revision, tested installable artifact, checksum/manifest, deployment record, and a working rollback path. Never count an untested build or a documentation file as a validated version.

**Mandatory sequence on every new release:** build → automated tests → validate compiled binary/APK, app/signature and source SHA → publish the new release → verify its public artifact/installer and actual target behavior → back up live state and prove rollback → rotate: new current, former current as prior, delete the older third generation from active deliverables. If publication, health checking, rollback or backup fails, do not prune the existing verified generations.

The existing Anderson retention workflow limits its public firmware releases to the newest two and attempts to prune old successful workflow runs. Jason Home 2's equivalent publication and two-generation artifact rotation is **not yet fully implemented**; it must be completed rather than described as automatic until it is tested.

Project naming: new Jason Home 2-facing documents, Android UI, Oracle services, deployments, branches and release artifacts must identify **Jason Home 2**. Do not create new deployments under the old original Jason Home identity, or use Cloudflare as the name of Oracle hosting/controller components. Cloudflare may still be an actual external AI service, if configured, and must not be blindly deleted when required. Some legacy GitHub branch names, Docker/SQLite paths, nginx site names, service identifiers and environment keys remain active; migrate those with dual-read/compatibility and end-to-end tests before retiring their old names. **Do not globally search-and-replace**, which could break service access, credentials, OTA updates or database retention.

Oracle-hosted Jason Home 2 depends on private runtime state, including live SQLite DB, environment, credentials, nginx/TLS configuration and Android signing identity. An independently validated encrypted runtime snapshot and restored production service have not been established. Do not destroy, rename, wipe or redeploy the active Oracle instance until these safeguards are verified. The Oracle scheduler remains the sole authority; preserve its Eufy command mappings and current event schedules.

Git history and protected tags are historical source records; GitHub branches and workflow artifacts must be reviewed separately. Only delete a stale branch after verifying no active deployments, workflows, PRs, protected refs or unreleased changes depend on it. Keep unrelated Silverado/automations code and other projects out of this cleanup.

Treat this as an acceptance criterion for **all future** Anderson Home and Jason Home 2 builds; report separately what was published, what was physically verified and what remains uncleaned.

- v3.1.98 and later: Anderson diagnostic logging uses the direct GitHub Contents API to the private `jlc3718-source/anderson-home-diagnostics` repository. Do not add Oracle as a logger/relay or embed any GitHub token. Preserve gamma, BLE/WLED wire formats, scenes and schedules.
