# ADR-006 — Bus register writability on F1/F2 (empirical map)

**Status:** accepted, empirical (2026-05-30 — single firmware variant, model code 115)

**Context:**

Samsung's NASA bus exposes ~100s of registers. The community-shared
register tables (70p4z, esphome_samsung_hvac_bus, OpenEnergyMonitor)
treat all of them as nominally writable via `nasa_forge()`. In
practice some firmware variants silently reject writes from non-master
peers on F1/F2 — the bytes leave the wire, the unit ignores them, no
error returned, no broadcast back to confirm.

Until 2026-05-30 we had no systematic way to tell "encoded and sent"
apart from "accepted and applied." The user's repeated observation
that heating-curve writes (FSV_2xxx) "don't actually work" was correct
but unverified.

The diagnostic endpoint `/api/bus/probe` (see also
`scripts/bus-probe.sh`) was built to answer this empirically. It
sends a single Read or Write for an arbitrary register and detects
acceptance via the sniffer's `samples` counter — every broadcast,
change-or-not, increments samples. If samples stays flat after a
write, the unit either rejected the write or doesn't broadcast that
register at all.

## Decision

We treat F1/F2 register writability as an **empirical per-family
property**, not a theoretical guarantee. Each FSV family has been
probed on the test unit (Samsung EHS, model code 115, the AE080/120
variant; pre-OTA firmware version 0.9.1) and classified:

| Family | Range | Read on F1/F2 | Write on F1/F2 | Production endpoint |
|---|---|---|---|---|
| Direct controls (power/mode/setpoints) | 0x4000–0x40FF + most 0x4200–0x4248 | yes | **yes** (verified by /api/live round-trip) | `/api/control/*` |
| Room temperature input | 0x4203 (TEMP_ROOM), 0x4204 (MOD_CURRENT_TEMP) | yes (IDU broadcasts its own sensor) | **silently rejected** (probed 2026-05-30: 200 and 350 written 30 s apart, IDU kept broadcasting its own ~308 value, no echo) | none — write path in `src/ble/room_temp_injector.cpp` is non-functional on this firmware; see ADR-007 |
| FSV_1xxx (user bounds) | 0x424A–0x4253 | yes (broadcast at boot) | **silently rejected** | (read-only; surfaced as `fsv*Min/Max` on /api/live) |
| FSV_2xxx (heating curve) | 0x4254–0x4259 | **no broadcast at all** (samples=0 after read request + 30 s) | unverifiable, presumed rejected | `/api/control/heating-curve` returns note about limitation |
| FSV_3xxx (DHW + disinfection + 3046) | 0x4099, 0x409A, 0x4269–0x426B, 0x42CE | yes | **yes** (samples 1→2 on probe write) | `/api/control/legionella` |
| FSV_4xxx (mixing valve, aux) | 0x4286–0x428A | no broadcast | unverifiable | none — not exposed |
| FSV_5xxx (installer bounds) | 0x4273–0x427C | yes (broadcast at boot) | **yes** (samples 1→2 on probe write) | none yet — candidate for follow-up |

## Why this matters

- The `/api/control/heating-curve` endpoint **encodes and sends
  correctly** but the heat pump silently rejects the write. We can't
  fix this on F1/F2; the work belongs in the F3/F4 master-role
  implementation. The endpoint's response now carries a `note` field
  explaining the limitation rather than claiming success.
- FSV_1xxx user-level bounds are useful **read** signals (we surface
  them to bound the dashboard sliders, see commit `3970aed`) but
  writes there will need F3/F4 too.
- FSV_5xxx writes are a candidate for surfacing as new controls —
  installer-level setpoint bounds that **are** accepted on F1/F2 but
  we don't yet expose. Future commit.
- FSV_4xxx (mixing valve, aux heater intervals) — same story as
  FSV_2xxx: the unit doesn't even respond to reads. Pending F3/F4.

## Test methodology

For any unverified register the bus-probe tool gives a single-call
answer:

```bash
# Read — does the unit broadcast it at all on F1/F2?
./scripts/bus-probe.sh f1 read 0xXXXX --confirm
# samples increments → readable; stays 0 → unit ignores the read

# Write — does samples bump after?
./scripts/bus-probe.sh f1 write 0xXXXX <same_value_as_read> int16x10 --confirm
# samples increments → write accepted (the unit re-broadcasts the
#                       confirmed value); stays flat → write rejected
```

Echoes can arrive up to ~30 s after the write (Samsung's broadcast
cadence is variable). The probe's default `waitMs=10000` is
conservative; bump to 20000 or 30000 for slow registers. Always
check the sniffer's `samples` post-hoc — the bool returned by the
probe within its window is a hint, not the truth.

## Consequences

- Stop adding F1/F2 write code for FSV_2xxx and FSV_4xxx families
  without running the probe first. They will silently fail.
- The F3/F4 second-bus work is the only path to unlock heating-curve
  + mixing-valve writes. Scope of F3/F4 implementation is narrower
  than originally framed ("multi-zone unlock") but more important
  than initially thought (the only path to a meaningful set of
  installer-level controls).
- Future-proofing: when the second RS485 adapter lands and the
  `/api/bus/probe?bus=f3` dispatch becomes real, re-run the probe
  sweep on FSV_2xxx and FSV_4xxx as a master-role peer. Expectation
  is they'll either:
    - work (master-role unlocks them — confirm and ship typed writes), OR
    - still fail (the installer PIN is also required — investigate
      Samsung's PIN protocol layer).
