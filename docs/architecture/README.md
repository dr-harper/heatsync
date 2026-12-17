# Architecture decisions

This folder is the durable record of *why* HeatSync is built the way
it is — the kind of decisions that would otherwise live as folklore
in commit messages and Slack history.

We follow the Michael Nygard ADR format, kept deliberately short:

```
# ADR-XXX: <one-line decision>
Status: accepted | superseded by ADR-YYY | deprecated
Date: YYYY-MM-DD

## Context
What forced the decision. Constraints we couldn't change.

## Decision
What we chose, in one or two paragraphs. Mention specifically what
we ruled out and why, so future readers don't have to re-relitigate.

## Consequences
What the world looks like as a result. Trade-offs we accepted.
What to watch out for. Migration paths if/when the decision changes.
```

## When to write a new ADR

Write one when a change meets at least one of:

- **Hardware constraint locked in.** "We can't add a feature because
  the heap can't fit it" / "the M5 Atom Lite has no PSRAM, so X is
  off the table" — the next contributor will hit the same wall.
- **Non-obvious from the code.** A clever-looking choice that has a
  specific reason. Example: `setCpuFrequencyMhz(80)` looks like a
  power-save tweak; without an ADR, someone will revert it.
- **Trade-off with multiple valid options.** When the chosen option
  isn't *clearly* best — like the two-token auth scheme, or the
  Settings IA split. Future-you will want to know which alternatives
  were considered.
- **Reversal is expensive.** NVS schema, MQTT topic format, HTTP
  API URLs. Anything where rollback breaks installed devices.

When **not** to:

- Routine bug fixes, refactors, dependency bumps, doc updates.
- "How do I run the tests?" — that's CLAUDE.md or README.
- The CHANGELOG already captures *what* changed; ADRs capture
  *why* the underlying design choice was made.

## Conventions

- **Numbering**: zero-padded sequential, `ADR-001`, `ADR-002`, …
  Never renumber, never delete — supersede by writing a new ADR
  that references the old one in its Status line.
- **Filenames**: `ADR-XXX-short-slug.md`. Slug = 3-6 words.
- **Status updates**: edit the old file's Status line when superseded.
- **Index below**: add a one-line entry. Sort by number.

## Index

| # | Status | Title |
|---|---|---|
| [ADR-001](ADR-001-heap-budget-and-https.md) | accepted (S3 Lite migrated 2026-05-29 — PSRAM section N/A) | Heap budget — HTTPS gates and the migration to Atom S3 Lite |
| [ADR-002](ADR-002-onboard-temp-sensor-calibration.md) | accepted (S3 sensor reads plausibly — provisional 2026-05-29) | On-die temp sensor is unreliable — baseline-capture for delta |
| [ADR-003](ADR-003-thermal-posture.md) | accepted (80 MHz reverted 2026-05-25; S3 carryover 2026-05-29) | Thermal posture — loop yield, low-duty BLE, WiFi sleep |
| [ADR-004](ADR-004-two-token-auth.md) | accepted | Two-token auth — web password and Bearer API token |
| [ADR-005](ADR-005-settings-information-architecture.md) | accepted | Settings IA — `/config/device`, `/config/energy`, `/config/integrations` |
| [ADR-006](ADR-006-bus-register-writability.md) | accepted (empirical, 2026-05-30; single firmware) | Bus register writability map — F1/F2 acceptance varies by FSV family; FSV_2xxx + FSV_4xxx need F3/F4 master role |
| [ADR-007](ADR-007-external-sensor-spoofing.md) | proposed (2026-05-30, MITM splice) | Rewrite `0x4203 TEMP_ROOM` in flight on an F3/F4 splice between the wired remote and the IDU; NTC-emulator alternative kept on the shelf |
| [ADR-008](ADR-008-atoms3r-migration.md) | phases 1, 2, 3a done. Phase 3b (OPI PSRAM) reverted 2026-06-05 — confirmed unsafe with WiFi+BT on Arduino-ESP32 3.3.9 regardless of SPIRAM_TRY setting. Real user-facing wins (CSS minify + MQTT timeout + 3.3.9 cache revert) shipped instead — `/style.css` from 30 s timeouts to 150 ms. Phase 5 (display state machine) split out into ADR-009 | AtomS3R migration — PSRAM unused for now, board still benefits from flash/display/WiFi side |
| [ADR-009](ADR-009-on-device-display-ux.md) | proposed (2026-06-06) — supersedes ADR-008 Phase 5 brief | On-device display as a glance surface, not a UI — priority state machine with 4 cycle pages and override states for OTA/Setup/SafeMode/Fault |
| [ADR-010](ADR-010-cloud-direction.md) | **retired — cloud removed** | Cloud direction — Google Cloud + Firebase, freemium, phase 1-6 roadmap |
| [ADR-011](ADR-011-cloud-phase-2.md) | **retired — cloud removed** | Cloud phase 2 topology — ingest MVP, service selection, GCS layout, Terraform state |
| [ADR-012](ADR-012-cloud-phase-3.md) | **retired — cloud removed** | Cloud phase 3 topology — Firebase Auth, pairing, web app skeleton |
| [ADR-013](ADR-013-unified-ui-and-security.md) | **partially retired — cloud removed; D5 (TLS CA bundle) still in effect** | Unified UI + per-device JWT + multi-user + rate limiting + CA bundle + GDPR retention |
