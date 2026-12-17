# Vendored NASA protocol parser

Source: <https://github.com/omerfaruk-aran/esphome_samsung_hvac_bus>
Commit: `677c1d4889d5c6698cd55b6770d9b555a47d89c6`
Licence: MIT — Copyright (c) 2024 Ömer Faruk Aran

## What's vendored

| File | Status |
|------|--------|
| `protocol.h` | One include swap (`esphome/core/optional.h` → `compat.h`) + `room_temp`, `water_law_offset`, the anti-legionella cluster (`disinfection_enabled` / `_day` / `_hour` / `_target_c` / `_duration_min`), and the heating-curve cluster (`heating_curve_amb_max` / `_amb_min` / `_wl1_flow_max` / `_wl1_flow_min` / `_wl2_flow_max` / `_wl2_flow_min`) added to `ProtocolRequest` |
| `protocol.cpp` | Rewritten NASA-only — non-NASA dispatch removed |
| `protocol_nasa.h` | Verbatim |
| `protocol_nasa.cpp` | Includes adjusted (ESPHome → `compat.h`) + small blocks added for `room_temp`, `water_law_offset`, anti-legionella, and heating-curve writes (queue copy + packet build for VAR_in_temp_room_f, VAR_IN_TEMP_WATER_LAW_TARGET_F, FSV3041-3045 + FSV2011/2012/2021/2022/2031/2032 raw register numbers) |
| `conversions.h` / `.cpp` | ESPHome `climate::` glue stripped — we map directly in `ha_bridge.cpp` |
| `util.h` / `.cpp` | Verbatim + one added `#include <cstdint>` in `util.h`. Upstream relies on it being transitively included by whatever TU pulls `compat.h` in first (every other vendored file does); when `util.cpp` is compiled standalone (host test harness, `test/Makefile`'s `EXTRA_SRCS_test_nasa_util`/`test_frame_rewriter`), nothing provides `uint8_t`/`uint16_t` on libstdc++. Re-add this line if you rebase and upstream still doesn't include it directly. |
| `compat.h` | Local shim providing `optional<T>` alias, log macros, debug stubs |

## What's not vendored

- `samsung_ac.cpp` / `samsung_ac.h` / `samsung_ac_device.{h,cpp}` — ESPHome component glue; replaced by our `ha_bridge`
- `protocol_non_nasa.{h,cpp}` — NASA-only project
- `log.{h,cpp}` — replaced by `compat.h`
- `debug_mqtt.{h,cpp}` — replaced by stubs; sniffer wired separately in phase 11

## Rebasing on upstream

```bash
COMMIT=$(gh api repos/omerfaruk-aran/esphome_samsung_hvac_bus/commits/main --jq '.sha')
for f in protocol.h protocol_nasa.h protocol_nasa.cpp conversions.h conversions.cpp util.h util.cpp; do
  gh api repos/omerfaruk-aran/esphome_samsung_hvac_bus/contents/components/samsung_ac/$f --jq '.content' | base64 -d > /tmp/$f
done
diff -u /tmp/protocol_nasa.cpp src/nasa/protocol_nasa.cpp
# Reapply our include edits to the new version, then update this file's commit SHA.
```
