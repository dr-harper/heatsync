#!/usr/bin/env python3
"""
Generate docs/nasa-codes.md from a NASATypes register table.

The canonical register list comes from betaphi/NASAKit
(https://github.com/betaphi/NASAKit) — ~425 entries reverse-engineered from
Samsung firmware. A snapshot is committed to this repo as
`scripts/nasa-types-source.json`. To refresh:

    curl -s https://raw.githubusercontent.com/betaphi/NASAKit/main/Sources/NASAKit/Resources/NASATypes.json \\
      -o scripts/nasa-types-source.json

Then regenerate the doc:

    python3 scripts/generate-nasa-codes.py > docs/nasa-codes.md

The script cross-references the register list against:
  • src/nasa/protocol_nasa.h           — what upstream's parser names
  • ha_bridge.cpp::set_custom_sensor   — what HeatSync surfaces in /api/live
to annotate each row with a coverage column.
"""

import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# ─── Coverage detection (live by reading source) ──────────────────────────

OUR_ENUM = set()
with (ROOT / "src/nasa/protocol_nasa.h").open() as f:
    for line in f:
        m = re.search(r"\b\w+\s*=\s*0x([0-9a-fA-F]+)", line)
        if m:
            OUR_ENUM.add(int(m.group(1), 16))

OUR_CUSTOM = set()
with (ROOT / "src/ha/ha_bridge.cpp").open() as f:
    in_custom = False
    for line in f:
        if "set_custom_sensor" in line and "switch" not in line:
            continue
        if "set_custom_sensor" in line:
            in_custom = True
        if in_custom:
            m = re.search(r"case\s+0x([0-9a-fA-F]+)\s*:", line)
            if m:
                OUR_CUSTOM.add(int(m.group(1), 16))
            if line.strip() == "}":
                in_custom = False

# ─── Categorisation ───────────────────────────────────────────────────────

CATEGORIES = [
    ("Indoor — power & mode",
     r"^(ENUM_in_operation_|ENUM_in_alt_mode|ENUM_in_operation_automatic_cleaning|"
     r"ENUM_in_state_humidity_percent)"),
    ("Indoor — fan & louver",
     r"^(ENUM_in_fan_|ENUM_in_louver_)"),
    ("Indoor — temperatures (room, setpoint, evaporator)",
     r"^(VAR_in_temp_(target|room|eva|outdoor)_f|VAR_in_temp_target_f)"),
    ("Indoor — heating water loop",
     r"^(VAR_in_temp_water_(in|out|outlet)|"
     r"ENUM_IN_(STATE_WATER_PUMP|WATERPUMP_PWM|3WAY_VALVE|SOLAR_PUMP|"
     r"WATER_VALVE|STATE_FLOW_CHECK|2WAY_VALVE)|"
     r"VAR_IN_FLOW_SENSOR|VAR_IN_MODULATING_VALVE|VAR_IN_TEMP_MIXING_VALVE)"),
    ("Indoor — hot water (DHW)",
     r"^(ENUM_in_water_heater|VAR_in_temp_water_(heater|tank)_)"),
    ("Indoor — refrigerant + EEV",
     r"^(VAR_in_eev|VAR_in_temp_discharge|VAR_IN_FAN_CURRENT_RPM)"),
    ("Indoor — water-law / FSV (heating curve)",
     r"^(VAR_IN_FSV|VAR_IN_TEMP_WATER_LAW)"),
    ("Indoor — system",
     r"^(VAR_in_error|VAR_in_address|VAR_in_install|VAR_in_capacity|"
     r"LVAR_In_|VAR_in_eev_dist|VAR_in_temp_water_law)"),
    ("Outdoor — power & state",
     r"^(ENUM_out_state|ENUM_out_op|VAR_out_state|VAR_OUT_STATE_COMP)"),
    ("Outdoor — compressor",
     r"^(ENUM_out_load_comp|VAR_out_control_(order_cfreq|target_cfreq|cfreq)|"
     r"VAR_out_install_Comp|LVAR_out_load_comp)"),
    ("Outdoor — EEV",
     r"^(ENUM_out_load_outeev|VAR_out_load_(outeev|evieev|evi_sol)|"
     r"VAR_OUT_LOAD_(OUTEEV|MCU)|VAR_OUT_SUB_COND_EEV|VAR_out_mcu_)"),
    ("Outdoor — fan",
     r"^(VAR_out_load_fanrpm|ENUM_out_load_fan)"),
    ("Outdoor — temperatures (discharge, suction, condenser)",
     r"^(VAR_out_sensor_(discharge|suction|liquid|condout|airout|sat_temp)|"
     r"VAR_OUT_SENSOR_(SUCTION|TOTAL)|VAR_OUT_LOAD_FLUX|VAR_out_control_target_discharge)"),
    ("Outdoor — electrical (power, current, voltage, energy)",
     r"^(LVAR_out_(power|control_watt)|VAR_out_(power|control_current|control_volt|"
     r"sensor_voltage)|LVAR_OUT_CONTROL|VAR_OUT_CONTROL_(ORDER_HZ|INVERTER))"),
    ("Outdoor — defrost",
     r"^(ENUM_in_state_defrost|ENUM_out_(deice|defrost)|LVAR_out_load_defrost)"),
    ("Outdoor — valves (4-way, hot gas, etc.)",
     r"^(ENUM_out_(load_4way|load_hotgas|load_liquid|load_a2a|state_accum|"
     r"load_evi_bypass)|VAR_out_oil_bypass|VAR_OUT_LOAD_(EVI_SOL|FLUX))"),
]

OTHER_LABEL = "Other / uncategorised"


def categorise(protocol_id: str) -> str:
    for label, pattern in CATEGORIES:
        if re.search(pattern, protocol_id, re.I):
            return label
    return OTHER_LABEL


# ─── Render ───────────────────────────────────────────────────────────────

def type_for(payload: dict) -> str:
    if "enumeration" in payload:
        return "enum"
    if "unsignedVariable" in payload:
        info = payload["unsignedVariable"]
        d = info.get("divideBy")
        return f"uvar /{d}" if d and d != 1 else "uvar"
    if "signedVariable" in payload:
        info = payload["signedVariable"]
        d = info.get("divideBy")
        return f"svar /{d}" if d and d != 1 else "svar"
    if "longVariable" in payload:
        return "lvar"
    if "structure" in payload:
        return "struct"
    return "?"


def coverage(idx: int) -> str:
    if idx in OUR_ENUM:
        return "✅ named"
    if idx in OUR_CUSTOM:
        return "✅ custom"
    return "—"


def main():
    default = Path(__file__).resolve().parent / "nasa-types-source.json"
    src = Path(sys.argv[1]) if len(sys.argv) > 1 else default
    if not src.exists():
        sys.stderr.write(f"Source not found: {src}\n"
                         "Pass a path or refresh `scripts/nasa-types-source.json`.\n")
        sys.exit(1)
    data = json.load(open(src))

    buckets: dict[str, list] = {}
    for entry in data:
        try:
            idx = int(entry["index"], 16)
        except ValueError:
            continue
        cat = categorise(entry["protocolId"])
        buckets.setdefault(cat, []).append((idx, entry))

    out = []
    out.append("# Samsung NASA register reference")
    out.append("")
    out.append("Every Samsung HVAC variable on the F1/F2 NASA bus is addressed by a "
               "16-bit *message number*. This page catalogues the ones we know about, "
               "grouped by subsystem, with HeatSync's coverage marked.")
    out.append("")
    out.append("**Coverage column legend:**")
    out.append("- ✅ **named** — has a dedicated `MessageTarget` callback in the "
               "upstream NASA parser and surfaces via `/api/live`")
    out.append("- ✅ **custom** — captured via our `set_custom_sensor` switch in `ha_bridge.cpp`")
    out.append("- — — not currently decoded by HeatSync (still visible in `/sniffer` "
               "when broadcast)")
    out.append("")
    out.append("Generated from `betaphi/NASAKit/Sources/NASAKit/Resources/NASATypes.json` "
               f"by `scripts/generate-nasa-codes.py`. {len(data)} registers in source; "
               "any not listed here are very low-level (UART debug, factory test, etc.).")
    out.append("")
    out.append("**Address conventions:** `kk.cc.aa` where `kk` is the address class — "
               "indoor `0x20`, outdoor `0x10`, wired remote `0x50`. Messages prefixed "
               "`in_` are about the indoor unit; `out_` about the outdoor unit.")
    out.append("")
    out.append("**Type legend:** `enum` = single-byte enumerated value, `uvar`/`svar` "
               "= 16-bit unsigned/signed integer, `lvar` = 32-bit, `/N` = divide raw "
               "value by N for engineering units (e.g. `svar /10` for °C).")
    out.append("")
    out.append("---")
    out.append("")

    for cat, _ in CATEGORIES + [(OTHER_LABEL, None)]:
        if cat not in buckets:
            continue
        rows = sorted(buckets[cat])
        out.append(f"## {cat}")
        out.append("")
        out.append("| msg | name | type | covered |")
        out.append("|---|---|---|---|")
        for idx, e in rows:
            t = type_for(e["payloadTypeInfo"])
            cov = coverage(idx)
            out.append(f"| `0x{idx:04X}` | `{e['protocolId']}` | {t} | {cov} |")
        out.append("")

    # Footer summary
    total = sum(len(b) for b in buckets.values())
    covered_named = sum(1 for b in buckets.values() for _, e
                        in b if int(e['index'], 16) in OUR_ENUM)
    covered_custom = sum(1 for b in buckets.values() for _, e
                         in b if int(e['index'], 16) in OUR_CUSTOM)
    out.append("---")
    out.append("")
    out.append(f"**Summary:** {covered_named + covered_custom} of {total} listed registers "
               f"are currently decoded by HeatSync "
               f"({covered_named} via dedicated callbacks, {covered_custom} via custom-sensor "
               f"capture). The rest are observable in `/sniffer` when broadcast and can be "
               f"added by extending `ha_bridge.cpp::set_custom_sensor`.")
    out.append("")

    print("\n".join(out))


if __name__ == "__main__":
    main()
