# shared/

Contracts that both the on-device firmware and any HeatSync cloud/report
component must agree on. Change one side without changing the other and
CI will fail — that's the point of this directory.

## `schemas/` — JSON Schema definitions

The device emits its telemetry archives as **JSONL** — one JSON object
per line. The first line is always an **envelope** describing the
archive; every subsequent line is either a **sample** (a time-series
datapoint) or an **event** (a discrete state change).

| Schema                     | Applies to             | Emitted by                     | Consumed by                                |
| -------------------------- | ---------------------- | ------------------------------ | ------------------------------------------ |
| `archive-envelope-v1.json` | First line of archive  | `GET /api/export/session`      | `cloud/ingest` HMAC verify + record parse  |
| `sample-v1.json`           | Records with `kind=sample` | PSRAM telemetry ring dump  | `cloud/ingest` → BigQuery `telemetry` table |
| `event-v1.json`            | Records with `kind=event`  | PSRAM `state_timeline` dump | `cloud/ingest` → BigQuery `events` table   |

### Archive shape on the wire

Gzipped body from the device. Uncompressed line-by-line it looks like:

```jsonl
{"kind":"envelope","schema_version":1,"device_id":"a1b2c3d4e5f6","firmware":{"version":"0.9.1-157-gbf2a711"},"generated_at":1720095000,"window_start":1720091400,"window_end":1720095000,"record_count":184,"hmac":"…64 hex chars…"}
{"kind":"sample","t":1720091400,"m":"room_temp","v":21.4,"a":"10.00.00"}
{"kind":"sample","t":1720091400,"m":"flow_actual","v":45.2,"a":"20.00.00"}
{"kind":"sample","t":1720091460,"m":"live_cop","v":3.42,"r":"min"}
{"kind":"event","t":1720092108,"y":"compressor_on","p":{"freq_hz":38},"a":"20.00.00"}
{"kind":"event","t":1720092720,"y":"defrost_start","a":"20.00.00"}
…
```

### Sample metric units

The `m` field is a stable enum. Cloud queries assume the following units:

| Metric                       | Unit             | Source register / derivation             |
| ---------------------------- | ---------------- | ---------------------------------------- |
| `room_temp`, `target_temp`   | °C               | Bus registers `0x4203`, `0x4201`         |
| `outdoor_temp`               | °C               | `0x8204`                                 |
| `flow_actual`, `water_inlet` | °C               | `0x4238`, `0x4236`                       |
| `tank_temp`                  | °C               | `0x4237`                                 |
| `flow_target`, `dhw_target`  | °C               | `0x4247`, `0x4235`                       |
| `water_law_target`, `_offset`| °C               | `0x427F`, `0x4248`                       |
| `flow_rate`                  | L/min            | `0x42E9`                                 |
| `dt_water`                   | K                | `flow_actual − water_inlet` derived      |
| `power_w`                    | W                | outdoor `0x8413`                         |
| `energy_kwh_total`           | kWh (lifetime)   | outdoor `0x8414`, monotonic              |
| `energy_generated_kwh_total` | kWh (lifetime)   | indoor `0x4427`, monotonic               |
| `thermal_w`                  | W                | `flow_rate × dt_water × Cp` derived      |
| `live_cop`                   | dimensionless    | `thermal_w / (power_w + indoor_power_w)` |
| `capacity_used_pct`          | %                | `0x4204` derived                          |
| `capacity_request_pct`       | %                | `0x4211`                                 |
| `indoor_power_w`             | W                | `0x4284` (silent on E-series)            |
| `comp_freq_hz`               | Hz               | `0x8236`                                 |
| `comp_freq_target_hz`        | Hz               | `0x8237`                                 |
| `fan_rpm`                    | rpm              | `0x823D`                                 |
| `eev_main`, `eev_indoor`     | steps            | `0x8229`, `0x4217`                       |
| `discharge_temp`, `suction_temp` | °C           | `0x420B`, `0x821A`                       |
| `high_sat_temp`, `low_sat_temp`  | °C           | `0x829F`, `0x82A0`                       |
| `dome_temp`                  | °C               | `0x8280`                                 |
| `eva_in`, `eva_out`          | °C               | Indoor evaporator sensors                |
| `odu_mode`                   | enum int         | Outdoor mode state                        |
| `heat_cool`                  | enum int         | Heat/cool selection                       |
| `chip_temp_c`                | °C               | ESP32 on-die sensor (delta-only)         |
| `heap_free_bytes`            | bytes            | ESP.getFreeHeap()                        |
| `wifi_rssi_dbm`              | dBm              | WiFi.RSSI()                              |
| `bus_pps`                    | packets/s        | Bus decode rate                           |

### Event payload shapes

The `p` field on each event is documented here rather than typed in the
schema. Consumers should treat unknown keys as opaque.

| `y`                     | `p` shape                                                    |
| ----------------------- | ------------------------------------------------------------ |
| `compressor_on`         | `{ "freq_hz": number }`                                      |
| `compressor_off`        | none                                                         |
| `defrost_start`         | none                                                         |
| `defrost_end`           | `{ "duration_sec": integer }`                                |
| `backup_heater_on/off`  | none                                                         |
| `booster_heater_on/off` | none                                                         |
| `dhw_boost_start/end`   | `{ "target_c": number }`                                     |
| `fault_raised`          | `{ "code": integer, "prev_code": integer, "description": string }` |
| `fault_cleared`         | `{ "code": integer }`                                        |
| `mode_change`           | `{ "from": string, "to": string }`                           |
| `reboot`                | `{ "reason": string, "uptime_sec": integer }`                |
| `safe_mode_entered`     | `{ "counter": integer }`                                     |

## HMAC signing

Every archive envelope carries an `hmac` field that must match:

```
hex(HMAC_SHA256(key = device_identity_key,
                message = concat(record_lines, sep="\n")))
```

Where `record_lines` is every line **after** the envelope, in emission
order, unmodified. The envelope itself is not part of the HMAC input —
if it were, the device would need two passes over the records (once to
count, once to sign, once to emit).

The device identity key is 32 bytes of random material minted at first
provision and stored in NVS under `dev_hmac`. Never transmitted;
verified server-side against the copy the cloud received during
pairing.

## Versioning

- **Additive changes** (new metric enum value, new event type, new
  optional field) are minor; existing consumers keep parsing.
- **Removals or renames** are a v2 bump — new envelope carries
  `schema_version: 2`, cloud runs both parsers during migration
  window.
- Bump strategy: cloud accepts N-1 and N in parallel for 90 days.

## Why JSON Schema

Not TypeScript, not protobuf. Two reasons:

1. **Device generator is Arduino C++.** A JSON emitter is 30 lines;
   a protobuf runtime is 30 KB. Wire cost matters.
2. **Consumers are polyglot.** Python ingest, Node web app, sqlite
   for local dev — JSON Schema gets validators in every one for free.

The trade-off: schema validation in the device is _write-only_. The
device asserts structure at compile time via a small codegen step
(see `scripts/verify-schema-against-emitter.py` — TODO); the cloud
validates on ingest.
