# ADR-007 — Inject BLE-sourced room temperature via an F3/F4 MITM splice

**Status:** proposed (2026-05-30; revised 2026-05-31 with hardware-safety
finding) — depends on a second RS485 transceiver on F3/F4 wired in
series between the MWR-WW10N wired remote and the hydro unit. The
first M5 Atomic RS485 adapter stays on F1/F2 for the existing sniffer +
control plane.

## ⚠ Hardware safety — F3/F4 carries 12V DC

**F3/F4 is electrically not the same bus as F1/F2.** The wired remote
is bus-powered: Samsung sends a continuous 12V DC supply down F3/F4 to
power the MWR-WW10N, with the RS485 communication signal modulated on
top. (Service manual page 2-4: "Power input: 12VDC".)

Consequence: connecting a bare SP485-class transceiver (the M5 Atom
Tail485 we tried first, or any non-isolated TTL-to-RS485 module) is
destructive. The protection diodes on the chip's A/B pins conduct
through 12V continuously and the silicon cooks within seconds — strong
burning smell, immediate damage. Confirmed empirically 2026-05-31.

**F3/F4 wiring requires one of:**

1. **RECOMMENDED — M5Stack Isolated RS485 Unit** (SKU U094, ~£15). Uses
   the CA-IS3082W chip with 5 kV galvanic isolation and ±60 V common-
   mode tolerance built into the silicon. Grove HY2.0-4P connector —
   plugs into the Atom S3 Lite's Grove port the same way the Tail485
   did. Same UART pins, same firmware, just safe. **This is what we
   use both for Phase 0 listen-only and Phase 3+ MITM transmit** —
   one part covers the whole roadmap.
2. **Cheap "just sniff" alternative**: 470 nF non-polarised film caps
   (50 V+) in series with each of A and B between the bus and a bare
   Tail485. Blocks the DC offset; passes the AC differential signal.
   **Unsuitable for transmit** — common-mode transients still couple
   through. Useful only if you want to validate the sniffer with parts
   you already own before ordering the U094.
3. **Bus-tap power** — buck-convert F3/F4's 12 V to feed a custom
   adapter directly off the bus (the wired remote does exactly this).
   Elegant for a permanent install with the smallest possible footprint
   but out of scope for now.

**Implementation note for the U094 (verify on arrival):** unlike the
Tail485 (which used SP485EEN's transmit-detect auto-direction), the
CA-IS3082W has a separate DE/RE direction pin. M5's unit typically
exposes this on the Grove TX line or hard-wires it low for RX-only
mode. For Phase 0 listen-only, DE tied low is exactly the desired
behaviour. For Phase 3 MITM transmit, the bridge module will need
to drive a GPIO high before TX and low after — ~5 lines of firmware,
not a structural change.

Before reconnecting any new adapter, measure F3/F4 voltage with a
multimeter on DC mode. 12 V is typical for residential EHS; some
larger DVM-S installs run 24 V which changes the capacitor voltage
rating required.

## Context

We want HeatSync's BLE thermometer (BTHome v2 broadcasters paired in
`src/ble/`) to be the room-temperature source the heat pump treats as
authoritative — for both load compensation and (optionally) pure
room-thermostat behaviour. The user's install has:

- A Samsung MWR-WW10N wired remote on F3/F4 — bus master, broadcasts
  `0x4203 TEMP_ROOM` from its built-in NTC at the wall location.
- HeatSync on F1/F2 as a class-`0x80` (JIGTester) peer.

### Empirical findings that shaped this ADR (2026-05-30)

I worked through three plausible paths and ruled two out by testing:

**Tested and rejected — Option A: bus-master on F3/F4 as class-0x50.**
RS485 F3/F4 is half-duplex; two class-0x50 masters broadcasting in
overlapping windows cause frame collisions for both. NASA has no
arbitration mechanism. The real wired remote would lose control of
the IDU. Even in a "wait for quiet gaps and slip a frame in" variant,
the IDU's cache for `0x4203` has one slot — whichever broadcast lands
last wins, and we'd race the real remote forever.

**Tested and rejected — Option B: F1/F2 class-0x80 writes to `0x4203`.**
This is what `src/ble/room_temp_injector.cpp` currently does (when
enabled). I probed it 2026-05-30 via `/api/bus/probe`:

- Baseline: IDU broadcasting `0x4203 = 308` (its own internal sensor).
- Wrote `0x4203 = 200` from class-0x80. Probe reported `ok:true` (bytes
  on the wire), `echoed:false` (no IDU acknowledgment in 10 s).
- Polled `0x4203` every 5 s for 60 s. Value stayed at `308` throughout.
  IDU samples ticked up (167 → 169) — IDU kept broadcasting *its own*
  reading, never our value.
- Repeated with `0x4203 = 350` (intentionally above the IDU's reading,
  to rule out clamping). Same result.

**Conclusion:** the IDU silently absorbs class-0x80 writes to `0x4203`
on this firmware (model code 115, FW 0.9.1). Same silent-reject
pattern ADR-006 identifies for FSV_2xxx. The bytes leave the wire,
nothing in the IDU's behaviour reflects them. `room_temp_injector.cpp`
is effectively non-functional on this hardware variant.

**Selected — Option C: MITM splice on F3/F4.** HeatSync sits
electrically between the wired remote and the IDU's F3/F4 terminals.
The remote's frames pass *through* HeatSync. We rewrite the payload of
`0x4203` (and possibly `0x4204 MOD_CURRENT_TEMP`) in flight, with our
BLE-sourced value, then forward to the IDU. Everything else passes
through unmodified. IDU's frames in the other direction pass
through unmodified too — so the remote's wall display stays in sync
with the IDU's view (and therefore with our injected value).

## Decision

HeatSync becomes a transparent man-in-the-middle on F3/F4, rewriting
only the `0x4203 / 0x4204` payloads when BLE has a fresh reading and
config opts in. Everything else is pass-through, including the
remote's commands to the IDU (mode changes, setpoint adjustments,
quiet-mode toggles) — they reach the IDU untouched.

### Why this shape

- **No bus collisions.** The remote still emits frames at its own
  cadence; we don't transmit alongside it. We *replace* one frame
  per cycle with a modified copy, and the IDU sees exactly one
  source.
- **No address-class spoofing.** The frame's source address remains
  the remote's. The IDU has no signal that anything changed.
- **Bidirectional display consistency.** The remote's wall display
  reflects whatever the IDU broadcasts as `0x4203`. The IDU's
  broadcasts contain the value *we* fed it. The display + the heat
  pump's behaviour + HA + HeatSync's dashboard all agree on the
  same number.
- **Fail-safe by default.** If HeatSync reboots, crashes, or its
  firmware doesn't recognise a frame, it just forwards bytes
  verbatim. The wired remote and IDU keep working with the remote's
  built-in sensor — same as if HeatSync weren't there.
- **Reversible.** Pull the splice and the remote reconnects to the
  IDU directly. No persistent state on either device changes.

### Hardware

The current single F3/F4 splice topology:

```
[MWR-WW10N] — F3 — — F4 — [Hydro IDU F3/F4 terminals]
```

becomes:

```
[MWR-WW10N] — F3 — — F4 — [HeatSync side-A xcvr]
                          [HeatSync side-B xcvr] — F3 — — F4 — [IDU]
```

HeatSync needs **two RS485 transceivers dedicated to F3/F4**, one for
each side of the splice. The existing F1/F2 transceiver (M5 Atomic
RS485 adapter on UART1) stays in place for the existing sniffer +
control path. So total transceiver count on the device goes to 3.

- **Side-A xcvr** (remote-facing). Reads frames the remote sends,
  forwards to IDU. ESP32-S3 UART2.
- **Side-B xcvr** (IDU-facing). Reads frames the IDU sends, forwards
  to remote. ESP32-S3 UART2 — wait, the S3 only has 3 hardware UARTs
  (UART0=USB, UART1=F1/F2, UART2=available). We can't dedicate one
  to each side.
  - **Resolution:** software-bridge both sides on UART2 with a
    transceiver pair sharing the UART RX/TX lines and using GPIO
    direction pins to select which transceiver is enabled at any
    given moment. RS485 transceivers have a `DE/RE` pin for exactly
    this. Listen on side-A → buffer frame → switch DE → transmit on
    side-B (or vice versa). Latency: a few hundred microseconds per
    frame; well within the bus's typical ~15 s cadence.
  - **Alternative:** software-UART on a third GPIO pair using
    `SoftwareSerial` or the RMT peripheral. Heavier on CPU; only if
    the shared-UART approach hits a wall.

- **Hardware bill:**
  - 2× MAX3485 or similar RS485 transceivers (~£1.50 each on
    perfboard), OR a second M5 Atomic RS485 adapter wired in custom
    mode, OR a dual-channel breakout (CJMCU-485 style, £3).
  - A short cable to splice into the existing F3/F4 run (the cable
    between the remote and the IDU). Two cuts on the existing wire
    + screw terminals on HeatSync's side. ~10 min of work at the
    wall plate.

### Firmware

A new module `src/bus/f3f4_bridge.{h,cpp}` with a small state
machine:

```
states:
  IDLE          → waiting for a frame on either side
  READING       → reading bytes from side X
  REWRITE_CHECK → frame complete, decide: forward as-is OR rewrite
  REWRITING     → modify payload, recompute CRC
  FORWARDING    → switch DE pins, push frame onto side Y
```

The rewriter only acts on frames matching:

- `msgNo == 0x4203` (TEMP_ROOM) or `0x4204` (MOD_CURRENT_TEMP)
- Source = the remote's address (sniffed at startup; the first
  class-0x50 source we observe sending these frames)
- Destination = the IDU's address (or broadcast)
- HeatSync config: `roomTempBridge = true`
- BLE sensor: fresh (age < 5 min) and within clamp range (5–35 °C)

For any other frame, the bridge is byte-perfect pass-through.

### Frame-rewrite mechanics

NASA frame layout (from `src/nasa/protocol_nasa.cpp`):

```
[start 0x32][len LSB][len MSB][...src/dst/msgNo...]
[payload N bytes][CRC LSB][CRC MSB][end 0x34]
```

For `0x4203` the payload is a 2-byte big-endian signed `int16` =
°C × 10. So:

```cpp
void rewriteRoomTempPayload(uint8_t *frame, int frameLen, float newC) {
    // Find the message-set offset (post header) — fixed by NASA
    // frame structure; see protocol_nasa.cpp parser.
    int payloadOffset = /* fixed for single-msg frames */;
    int16_t encoded = (int16_t)lroundf(newC * 10.0f);
    frame[payloadOffset + 0] = (encoded >> 8) & 0xFF;
    frame[payloadOffset + 1] = encoded & 0xFF;
    // Recompute the CRC over [src..payload-end]
    uint16_t crc = nasa_crc16(frame + 1, frameLen - 4);
    frame[frameLen - 3] = crc & 0xFF;
    frame[frameLen - 2] = (crc >> 8) & 0xFF;
}
```

(`nasa_crc16` already exists at `src/nasa/protocol_nasa.cpp:104`.)

### Safety rails

All current `room_temp_injector` rails carry over and apply at the
rewriter:

- **Clamp** 5–35 °C. If BLE reads outside this range, fall back to
  pass-through (don't rewrite).
- **Stale watchdog.** BLE > 5 min old → pass-through.
- **`writesEnabled` global** must be true.
- **New: pass-through panic mode.** If the rewriter encounters a
  parse error, malformed frame, or unexpected source address,
  forward the original bytes verbatim and log the incident.
  Never drop a frame.
- **New: heartbeat sentinel.** Side-A and side-B both have RX
  timeouts (e.g. 30 s with no traffic = something is wrong).
  When tripped, switch to full pass-through mode and surface a
  fault on `/diagnostics`.

### Sequencing

**Phase 0 — F3/F4 listen-only (already in progress).** The second
adapter as a pure F3/F4 sniffer. Builds confidence in HeatSync's
ability to decode F3/F4 frames before any rewriting is attempted.
Also captures the exact frame structure the MWR-WW10N uses, so the
rewriter's frame parser is built against real data.

**Phase 1 — Loopback rewriter on the workbench.** Two RS485
transceivers wired back-to-back through HeatSync, with a known
test frame replayed from a host script. Verify HeatSync can:
(a) parse the frame, (b) rewrite the `0x4203` payload, (c) recompute
CRC correctly (validated by the receiving end's CRC check), (d)
maintain pass-through for non-targeted frames.

**Phase 2 — In-line at the wall plate.** Splice into the existing
F3/F4 run. Initially: pass-through-only firmware (rewriter
disabled). Verify the remote + IDU keep working normally for 24 h.

**Phase 3 — Rewriter on.** Enable `roomTempBridge` config. Verify:
- The wall remote's display reflects our BLE reading (because the
  IDU's broadcasts back to the remote now contain our value).
- The heat pump's heating-curve / load-comp behaviour responds to
  the injected value (best tested with the heat pump powered on
  and a meaningful BLE-vs-IDU delta, e.g. BLE in a cold room while
  the wall remote is in a warm hallway).

**Phase 4 — Stretch: rewrite `0x420c INDOOR_OUTER_TEMP` too.** Same
mechanism, different msgNo. Lets us drive weather compensation
from a BLE outdoor sensor or Met Office API. Probe first to see if
the IDU acts on rewritten values for this register.

## Consequences

Positive:

- Solves the stated goal exactly: BLE temperature drives the heat
  pump's room-temp reading via a path the IDU genuinely acts on.
- Survives Samsung firmware updates — we're not exploiting any
  authentication or address-class gating; we're rewriting frames
  that already pass between two devices.
- Wall remote stays the user-visible control surface; its display
  reflects reality.
- The current F1/F2 setup is unchanged. If the bridge fails the
  failure mode is "behaves like before the splice."
- Frees ADR-006's "needs F3/F4 master role" caveats — the bridge
  could be extended to rewrite FSV_2xxx writes too, on the same
  principle.

Negative / risks:

- **Two new RS485 transceivers** + a wall-plate cable splice. Not
  purely-software. (The user explicitly preferred purely-bus; this
  is purely-bus in the *protocol* sense but still requires hardware
  changes at the bus level.)
- **Bridge latency.** Every F3/F4 frame now passes through
  HeatSync. Side-A → buffer → side-B has a few-hundred-µs
  overhead. F3/F4 cadence is ~15 s; latency is invisible. But if
  HeatSync's main loop ever stalls > 100 ms, frames could be
  dropped. Mitigation: bridge runs on a dedicated FreeRTOS task,
  not in `loop()`.
- **Single point of failure on F3/F4.** If HeatSync dies and its
  transceivers go high-impedance, the bus is broken. Mitigation:
  the transceiver pair should default to "transparent passthrough"
  (DE pins biased so both transceivers are in RX, RX bus connects
  directly to TX bus via diodes/buffers). If HeatSync is dead, the
  hardware short-circuits the splice.
- **Detection of the wired remote's source address** is implicit
  (first observed class-0x50 source). Spoofing risk: a malicious
  packet on F3/F4 with a fake class-0x50 source could re-bind our
  rewriter. F3/F4 is physically inside the customer's hydro unit
  cabinet, so this is a low-probability attack — but the rewriter
  should at minimum log when the source address it tracks changes.

## Open questions

1. **Hardware topology:** can the existing M5 Atomic RS485 adapter
   be re-used as one of the two F3/F4 transceivers, or do we need
   two fresh ones? The M5 adapter has its DE pin exposed for
   software control; if so, two of these wired correctly should
   work without custom hardware.
2. **Failsafe wiring:** what's the simplest way to ensure
   "HeatSync dead = F3/F4 still functional"? Likely option:
   two RS485 transceivers with their A/B lines tied together
   on both sides, normally in RX mode, default-to-passthrough
   when DE pins float.
3. **Frame parsing on F3/F4:** the existing decoder
   (`protocol_nasa.cpp`) is built for F1/F2 traffic where
   HeatSync is a peer. F3/F4 frames may use the same NASA
   framing but with different msgNo content (the wired remote
   sends a different mix than the IDU/ODU). Phase 0's
   listen-only mode is partly to answer this.
4. **Dual-MITM zone-2 path:** if the remote also broadcasts
   `0x42d4 TEMP_ROOM_ZONE2`, we could inject a second BLE
   sensor there too — synthetic zone-2 without buying the valve
   kit. Worth probing in Phase 0.

## Alternative kept on the shelf — NTC emulator on the remote's external input

Document the alternative because it doesn't require firmware
risk: drive a digital potentiometer into the MWR-WW10N's external
sensor input (page 17 of the user manual: *Indoor Zone Option →
Temperature Sensor Selection: External Temperature Sensor*). The
remote reads "its" sensor — actually our digipot — and broadcasts
on F3/F4 in its normal master role.

- **Pros:** simpler firmware (just I²C control of a digipot, no
  frame rewriting); uses Samsung's documented mechanism; no bus
  splice required.
- **Cons:** requires a digipot board + wiring to the remote's
  back PCB; needs Samsung's NTC curve to build the lookup table;
  user has to open the wall remote.
- **Decision:** kept as a fallback. If MITM hardware proves
  fiddlier than expected, the NTC path is the parachute.

## References

- [ADR-006](ADR-006-bus-register-writability.md) — empirical
  writability map; this ADR's empirical test added `0x4203` to
  the silently-rejected list.
- [`src/ble/room_temp_injector.{h,cpp}`](../../src/ble/room_temp_injector.h)
  — current F1/F2 write path; non-functional on this firmware;
  safety-rail logic reused by the bridge rewriter.
- [`src/nasa/protocol_nasa.cpp`](../../src/nasa/protocol_nasa.cpp)
  — NASA frame structure + `nasa_crc16` (line 104).
- MWR-WW10UN user manual (`webfetch-...4a7wgu.pdf` in session
  cache) — page 17 documents the external-sensor alternative; this
  ADR demotes it to a fallback.
- 70p4z/samsung-nasa-mqtt — register name reference.
- DannyDeGaspari/Samsung-HVAC-buscontrol — confirms wired remote
  is bus master on F3/F4 (older non-NASA protocol, same role).
