#ifndef CONFIG_H
#define CONFIG_H

#include <Arduino.h>

// FW_VERSION is generated at build time by scripts/gen-version.sh from
// the current git tag (e.g. "0.5.0" for a tagged release, or
// "0.0.0-a3f8e2-dirty" for an untagged dev build). build.sh runs the
// generator on every compile. CI does the same in release.yml.
#include "src/build/version.h"

// Tariff schedule — up to 3 off-peak windows per day. Covers ones like
// Octopus Cosy (04–07, 13–16, 22–24) cleanly. A window with
// startHour == endHour is treated as disabled. Both ends are local
// hours 0–23; windows that wrap midnight are allowed (start > end).
#define TARIFF_WINDOW_MAX 3
struct TariffWindow {
    uint8_t startHour;   // 0-23
    uint8_t endHour;     // 0-23 (start == end → disabled)
};

// Feature flags. BLE is ON — passive scan + room-temp injection from
// supported sensors (Xiaomi LYWSD03MMC, Govee H5075). Pair via
// Settings → Sensors.
//
// Fits on the 4 MB Atom Lite (just) — costs ~253 KB of flash and the
// resulting OTA-flashable firmware.bin lands at ~98 % of the
// 1,966,080-byte min_spiffs partition. The release workflow has a
// guardrail (Guardrail — firmware.bin must fit the OTA partition)
// that hard-fails any build whose .bin exceeds the partition; that's
// the brick wall stopping a v0.8.9-style ship-broken release.
//
// To make room for BLE on this hardware we dropped the on-device
// /fsv reference page in v0.8.11 — the same content lives on the
// docs site at /heatsync/reference/fsv/ and the on-device route
// 302s there. The live FSV-VALUE API endpoints (/api/fsv/*) are
// unchanged.
//
// HEATSYNC_BLE_ENABLED — set 0 to disable the BLE scanner entirely.
//
// Why you'd disable: NimBLE permanently reserves ~25-30 KB of heap
// for its arena while running, which on the PICO-D4 pushes the
// largest-contiguous-block ceiling below what mbedTLS needs for TLS
// handshakes (~40 KB). Result: weather/carbon HTTPS fetches fail
// with MBEDTLS_ERR_SSL_ALLOC_FAILED (see ADR-001 — and the runtime
// /api/net/probe gave us a definitive measurement of this on
// 2026-05-25).
//
// On the AtomS3 (8 MB PSRAM) this constraint disappears entirely
// because mbedTLS allocates into PSRAM via CONFIG_MBEDTLS_DYNAMIC_BUFFER.
// At that point flip this back to 1 — BLE temp sensor injection
// becomes free again. Tracked in roadmap task #102.
//
// Until the AtomS3 lands, this is the practical knob: BLE OFF +
// HTTPS works, or BLE ON + HTTPS doesn't.
#ifndef HEATSYNC_BLE_ENABLED
#define HEATSYNC_BLE_ENABLED 1
#endif

// ─── Hardware ─────────────────────────────────────────────────────────────
// One firmware, built per board. The default is the M5Stack AtomS3 /
// AtomS3R + Atomic RS485 Base. HEATSYNC_BOARD_DEVBOARD selects the
// open-hardware HeatSync board (hardware/devboard/); build.sh sets it with
// `HEATSYNC_BOARD=devboard ./build.sh`, which also switches the compile
// target to an ESP32-S3 with 16 MB flash and 8 MB octal PSRAM.
//
// Each board defines the same set of pins:
//   STATUS_LED_PIN / STATUS_LED_COUNT  — WS2812-class status LED
//   BUTTON_PIN                         — active-low user/BOOT button
//   RS485_TX_PIN / RS485_RX_PIN        — F1/F2 transceiver
//   RS485_DE_PIN                       — its driver-enable, or -1 when the
//                                        transceiver switches direction itself
//   RS485_F3F4_TX_PIN / _RX_PIN        — the Grove / Port.A UART for F3/F4
#if defined(HEATSYNC_BOARD_DEVBOARD)

// ─── HeatSync board, rev A (hardware/devboard/) ─────────────────────────────
// ESP32-S3-WROOM-1-N16R8. GPIO35–37 belong to the module's octal PSRAM,
// hence the LED and button sit on different pins from the Atom.
#define STATUS_LED_PIN   4    // WS2812C-2020 via a 33R series resistor
#define STATUS_LED_COUNT 1
#define BUTTON_PIN       0    // BOOT button, 10K external pull-up, active low
// THVD1450 on F1/F2: not auto-direction. GPIO7 drives DE and ~RE together
// (10K pull-down holds it in receive through boot); the bus UART runs in
// RS-485 half-duplex mode, raising it only while bytes are on the wire.
#define RS485_TX_PIN     6
#define RS485_RX_PIN     5
#define RS485_DE_PIN     7
// Grove port, in M5's Port.A pin order: pin 3 = GPIO13, pin 4 = GPIO14.
// With the U094 isolated RS-485 unit, pin 4 carries the unit's TX, so we
// receive on GPIO14 (see the cable-convention note below).
#define RS485_F3F4_RX_PIN   14
#define RS485_F3F4_TX_PIN   13

#else

// ─── Hardware: M5Stack ATOM S3 Lite + Atomic RS485 Base ────────────────────
// ATOM S3 Lite internals (ESP32-S3FN8, 8 MB flash, native USB-CDC).
// Pins verified against:
//   - M5AtomS3 library src/utility/LedDisplay.cpp → LED on G35
//   - M5Unified src/utility/Pin.hpp board_M5AtomS3Lite case → button on G41
// (Atom Lite legacy: LED on G27, button on G39 — kept here for grep history.)
#define STATUS_LED_PIN   35   // Single onboard WS2812C RGB
#define STATUS_LED_COUNT 1
#define BUTTON_PIN       41   // Onboard button, active low

// Atomic RS485 Base — same physical bottom socket as the Atom Lite, but
// the Atom socket position that was G19/G22 on the Lite maps to G6/G5
// on the S3 (verified against Sleeper85/esphome-yambms ESPHome config,
// which uses the same M5 Atomic RS485 base on an Atom S3).
// (Atom Lite legacy: TX=G19, RX=G22.)
// The Atomic RS485's MAX13487-style transceiver handles DE/RE itself.
#define RS485_TX_PIN     6
#define RS485_RX_PIN     5
#define RS485_DE_PIN     -1     // none: the base's transceiver switches itself
#define RS485_F3F4_RX_PIN   2   // GPIO2 — Port.A pin 4 — unit's TX (we listen here)
#define RS485_F3F4_TX_PIN   1   // GPIO1 — Port.A pin 3 — unit's RX (we'd send here)

#endif

#define RS485_BAUD       9600   // Samsung F1/F2 NASA bus, 9600 8E1
#define RS485_UART_NUM   2      // UART2 (same as Atom Lite). UART0 is the
                                // boot console / USB-CDC; UART1/2 are free
                                // on both ESP32 and ESP32-S3.

// Second RS485 transceiver — for F3/F4 (wired-remote bus).
// Phase 0: LISTEN-ONLY. HeatSync passively sniffs the bus between the
// wired remote (MWR-WW10N, class 0x50 master) and the IDU without ever
// transmitting. See ADR-007 for the spoofing roadmap.
//
// ⚠ HARDWARE SAFETY — READ BEFORE WIRING ⚠
// F3/F4 IS NOT THE SAME AS F1/F2. The wired remote is BUS-POWERED:
// Samsung sends 12V DC continuously on F3/F4 (confirmed on the
// MWR-WW10N service manual page 2-4, "Power input: 12VDC") on top of
// the differential RS485 signal. A bare SP485-class transceiver on
// the Grove port (M5 Atom Tail485 etc.) WILL be destroyed by sustained
// 12V on its A/B inputs — the protection diodes conduct, the chip
// heats up, you smell electronics burning within seconds. Confirmed
// the hard way on 2026-05-31; logged in ADR-007.
//
// Required between HeatSync and F3/F4:
//   • RECOMMENDED: M5Stack Isolated RS485 Unit (SKU U094, ~£15) — uses
//     a CA-IS3082W with 5 kV galvanic isolation built in, plugs into the
//     same Grove port as the Tail485 did. Drop-in replacement.
//   • Cheap alternative for listen-only only: 470 nF film caps in series
//     with each of A and B. Blocks the DC offset; common-mode glitches
//     can still couple through so unsuitable for transmit.
//
// Measure F3/F4 voltage with a multimeter on DC mode FIRST. 12V is
// typical for residential EHS; some larger DVM-S installs use 24V.
//
// Pins (set per board above) match the M5 RS-485 ISO Unit (U094) Grove
// cable convention when connected to AtomS3R Port.A:
//   • Cable pin 3 = unit's UART_RX (where the unit listens) → host G1
//   • Cable pin 4 = unit's UART_TX (what the unit emits)    → host G2
// So the HOST receives on G2 (the unit's TX line) and would transmit on
// G1 if we ever enabled writes. The 2026-06-23 silent-F3F4 incident
// was these two reversed — `bytesRx` stuck at 1 because we were
// listening on the unit's RX (silent input) instead of its TX.
#define RS485_F3F4_UART_NUM 1   // UART1 (UART2 = F1/F2, UART0 = USB-CDC)

// F3/F4 NASA "Local Layer" bus baud rate — 2400 8E1, NOT 9600.
// F1/F2 (the Set Layer between ODU and IDU) runs at 9600 on newer NASA
// systems, but F3/F4 (the Local Layer for wired remotes like MWR-WW10N)
// has historically run at 2400. Sampling F3/F4 at 9600 produces ~4×
// the real byte rate as garbage — the UART times its samples 4× too
// fast per real symbol. Confirmed empirically 2026-06-23 (~900 B/s
// observed at 9600 = exactly 4× the expected 240 B/s at 2400, all
// discards). Sources: DannyDeGaspari/Samsung-HVAC-buscontrol,
// zegelin/samsung-hvac-mtqq.
#define RS485_F3F4_BAUD     2400

// ─── Network ───────────────────────────────────────────────────────────────
#define MDNS_HOSTNAME    "heatsync"        // http://heatsync.local
#define AP_NAME          "HeatSync-Setup"
#define AP_PASS          "heatsync"

// ─── Web auth ──────────────────────────────────────────────────────────────
#define DEFAULT_AUTH_PASS "heatsync"

// ─── Runtime configuration (persisted to NVS) ─────────────────────────────
// Each build phase appends fields here. Preferences returns defaults for
// missing keys so phase upgrades preserve existing state.
struct HvacConfig {
    // Web UI auth
    char authPassword[32];

    // Friendly device name (used in mDNS, MQTT client id, HA discovery)
    char deviceName[32];

    // User-facing label for the heated space (e.g. "Living room",
    // "Upstairs"). Shown as the title of the heating hero on the home
    // page. Default "Living room" — the typical install.
    char zoneLabel[24];

    // MQTT broker (phase 4)
    char     mqttHost[48];        // empty string disables MQTT
    uint16_t mqttPort;            // default 1883
    char     mqttUser[32];        // empty = anonymous
    char     mqttPass[48];
    char     mqttTopicPrefix[24]; // default "samsung"
    char     haDiscoveryPrefix[24]; // default "homeassistant"
    bool     haEnabled;           // master toggle for HA auto-discovery
    // Optional device tag — appended to "heatsync" in HA discovery topic
    // segments + entity unique_ids when running multiple HeatSyncs against
    // one broker. Empty (default) → topics use plain "heatsync_<addr>".
    // Set, e.g. "upstairs" → topics use "heatsync_upstairs_<addr>".
    // Sanitised to alnum + "_" at use time (see src/ha/controller_id.h).
    char     mqttDeviceTag[16];   // default empty

    // Bus writes (phase 6) — explicit opt-in so a freshly-flashed controller
    // never transmits unexpectedly on someone else's bus.
    bool     writesEnabled;

    // Onboarding state (phase 7) — false on first boot routes the user to
    // the wizard; set true after they finish or skip it explicitly.
    bool     onboarded;

    // Room-temp injection (phase 9) — opt-in. Requires writesEnabled too.
    bool     roomTempInject;

    // Loop antifreeze concentration. Used by the calorimetric thermal-power
    // calc: a 30 % propylene-glycol mix drops Cp by ~12 % and bumps density
    // slightly, so the W per (L/min · K) constant has to shift too. Stored
    // as percent (0/10/20/30/40 are the supported steps); 0 = pure water.
    // Defaults to 0 so existing installs keep their current numbers
    // unchanged until the user opts in.
    uint8_t  glycolPercent;          // 0 (pure water) — 40 (max supported)

    // DHW schedule — two-tier hot-water management. During the
    // "preferred" window, heat to Full target. Outside it, only heat
    // to Mid if the tank drops below Hard limit. What counts as
    // "preferred" depends on dhwSchedMode:
    //   0 = TARIFF     — preferred = off-peak windows (tariffWindows[])
    //   1 = CARBON     — preferred = daily greenest 3 h window from the
    //                    carbon-intensity forecast. Requires the carbon
    //                    tracker to be enabled.
    //   2 = EFFICIENCY — preferred = warmest forecast hour ± reheat/2
    //   3 = COMBO      — preferred = warmest *off-peak* hour
    //   4 = AGILE      — preferred = cheapest N×30-min block from the
    //                    Octopus half-hourly price cache (Agile / Tracker)
    bool     dhwSchedEnabled;        // master toggle
    uint8_t  dhwSchedMode;           // 0 TARIFF, 1 CARBON, 2 EFFICIENCY, 3 COMBO, 4 AGILE
    float    dhwSchedFullTarget;     // °C, e.g. 55.0
    float    dhwSchedMidTarget;      // °C, e.g. 45.0
    float    dhwSchedHardLimit;      // °C, e.g. 40.0

    // Cylinder volume in litres. 0 = let the dhw_model module learn it
    // from observed heat-up cycles. Non-zero = trust the user, the
    // EFFICIENCY-mode reheat-duration estimate uses this directly.
    // Range 50–500 (small electric cylinders up to large megaflo unvented).
    uint16_t dhwTankVolumeL;         // default 0 = auto-learn

    // Preferred WiFi AP BSSID — when set, the firmware locks the
    // STA connection to this exact MAC instead of letting the ESP32
    // driver pick any AP advertising the saved SSID. Solves the
    // "mesh latched onto the far pod" symptom — the user picks the
    // closest AP from a scan on /config/device-info and we pin to it.
    //
    // Format: "AA:BB:CC:DD:EE:FF" or empty string for "auto-pick
    // strongest". 18 chars = 17 + NUL.
    char     preferredBssid[18];     // default "" = auto

    // Octopus Energy account credentials — used by the
    // /config/data-sources page to auto-detect the user's tariff
    // (Go, Cosy, Flux, etc.) and populate tariffWindows[] from the
    // live unit-rate response. Read-only access; the API key gives
    // visibility into the user's tariff + meter but no write access.
    // Lookups are user-triggered (not periodic), so the values just
    // sit here until they click "Look up" on the UI. The key is
    // masked in /api/config GET responses — never returned raw.
    char     octopusApiKey[40];       // "sk_live_..." (~32 chars), or ""
    char     octopusAccountNumber[12];// "A-XXXXXXXX" (10 chars), or ""

    // Persisted by the Octopus lookup so the Agile scheduler knows
    // which tariff to fetch rates for on each refresh. Set by the
    // /api/octopus/lookup handler when the detected product slug is
    // AGILE-* or TRACKER-* (half-hourly products); empty otherwise.
    char     octopusTariffCode[40];   // "E-1R-AGILE-FLEX-22-11-25-A", or ""
    bool     octopusHalfHourly;       // true → DHW mode 4 (Agile) is usable

    // Up to 3 off-peak windows — the single source of truth for "is
    // electricity cheap right now". Designed to cover multi-window
    // tariffs like Octopus Cosy. Hour 0-23 each end; start==end
    // means the window is disabled. Start > end wraps midnight.
    TariffWindow tariffWindows[TARIFF_WINDOW_MAX];

    // Load compensation — proportional shift of the water-law offset
    // based on the room-temperature error. Modelled on Vaillant's
    // "Active" mode: offset_term = Kp · (target − actual), clamped to
    // ±5 °C, slew-limited per tick. Off-peak boost will plug in as
    // another additive term on the same final offset.
    bool     loadCompEnabled;
    float    loadCompKp;             // °C flow per °C room error, default 2.0
    float    loadCompKd;             // °C flow per (°C/hour room slope), default 1.0

    // Off-peak tariff boost — additive bump to the water-law offset
    // during the off-peak window (reuses dhwSchedOffPeak* hours so
    // both DHW and heating share a single tariff schedule).
    bool     loadCompTariffBoost;
    float    loadCompTariffAmount;   // °C, default +5.0

    // Heating night-time uplift — during the shared off-peak window,
    // optionally shift the room target by this many °C. Positive
    // values pre-heat on cheap rates ("uplift"), negative values are
    // a night setback. Reuses dhwSchedOffPeakStart/End so there's
    // only one off-peak window to configure across the whole system.
    bool     heatNightEnabled;       // default false
    float    heatNightOffset;        // °C, signed, default +1.0

    // Virtual setpoint (src/heat/virtual_setpoint.h) — control the room
    // a reference sensor is in, not the wired controller's own sensor.
    // Every room-target writer (slider, HA, schedule, boost, away) sets
    // vsDesiredC; the unit is given vsDesiredC + (controller − reference).
    bool     vsEnabled;              // default false
    float    vsDesiredC;             // wanted in the reference room, NAN = adopt the unit's
    float    vsMaxOffsetC;           // most the offset may reach, °C, default 5.0 (1..8)
    uint8_t  vsSource;               // 0 freshest, 1 BLE only, 2 MQTT/HTTP only
    char     vsMqttTopic[64];        // extra topic to read (bare number or JSON "temperature"), "" = none

    // Tariff rates for the cost display. Pence per kWh, separate
    // for peak and off-peak windows. Off-peak hours are inherited
    // from dhwSchedOffPeakStart/End — one truth across the codebase.
    float    tariffPeakPence;        // default 30.0
    float    tariffOffPeakPence;     // default 8.0

    // Backup + booster heater nameplate power in kW. Samsung EHS
    // installers typically wire 3, 6, or 9 kW inline backup elements
    // (defaults to 6 kW as most common on domestic AE080 / AE120
    // units) and a 3 kW booster inside the DHW tank for legionella
    // cycles. Used by the accumulator to estimate kWh burned per
    // switch-on cycle (state we don't get from the bus directly).
    float    backupHeaterKw;         // default 6.0
    float    boosterHeaterKw;        // default 3.0

    // Away mode — quick "I'm out" toggle that drops the room target
    // by awaySetbackC. awayPriorTarget remembers the pre-away value
    // for a clean restore. Persisted so an unexpected reboot
    // doesn't strand the user in an Away state.
    bool     awayActive;
    float    awaySetbackC;           // default 3.0
    float    awayPriorTarget;        // pre-away target (°C)

    // Boost — short timed overrides on heating and DHW. priorTarget
    // is stashed at activation, untilEpoch tells the boost ticker
    // when to restore.
    bool     boostHeatingActive;
    float    boostHeatingPriorTarget;
    uint32_t boostHeatingUntilEpoch;
    bool     boostDhwActive;
    float    boostDhwPriorTarget;
    uint32_t boostDhwUntilEpoch;

    // Weather (Open-Meteo) — lat/lon in decimal degrees. NaN-equivalent
    // sentinel 1000.0 means "not set" (real coordinates are ±90 / ±180).
    // Fetched + cached in src/net/weather.cpp; surfaced on the dashboard.
    float    weatherLat;             // default 1000 (unset)
    float    weatherLon;             // default 1000 (unset)
    char     weatherPlace[40];       // human-readable label, e.g. "London, UK"

    // In-app update channel + behaviour. Default: auto-check on,
    // auto-install off (user-prompted). Window applies only when
    // auto-install is enabled — install starts only when the local
    // hour falls in [startHour, endHour). Defaults to 02:00-05:00.
    bool     updateAutoCheck;         // default true
    bool     updateAutoInstall;       // default false (prompted)
    uint8_t  updateWindowStartHour;   // 0-23, default 2
    uint8_t  updateWindowEndHour;     // 0-23, default 5
    char     updateChannel[16];       // "stable" / "beta", default "stable"

    // UK National Grid carbon-intensity tracker. Off by default — opt-in
    // via /config. Postcode is resolved once from weatherLat/Lon via
    // postcodes.io and cached here so we don't hit the geocoder on
    // every fetch.
    bool     carbonEnabled;           // default false
    char     carbonPostcode[8];       // outward code, e.g. "SO51"

    // ─── On-device display customisation (ADR-009) ─────────────────
    // Which of the four cycle pages are enabled. Disabling a page
    // makes the button-press cycle skip it. All four default-on; the
    // user opts out of pages that don't apply to their setup (no DHW
    // entity → hide DHW, no tariff config → hide Energy, etc.).
    bool     displayShowGlance;     // default true
    bool     displayShowDhw;        // default true
    bool     displayShowEnergy;     // default true
    bool     displayShowSystem;     // default true

    // Per-page headline-value choice. Each page renders one large
    // primary value at the top; this selects WHICH value. Codes
    // match the enums in src/ui/display_state.h.
    //
    //   displayHeadlineGlance: 0=room (default), 1=flow target,
    //                          2=flow actual, 3=outdoor
    //   displayHeadlineDhw   : 0=tank (default), 1=DHW target
    //   displayHeadlineEnergy: 0=instant kW (default), 1=today £,
    //                          2=today kWh
    //   displayHeadlineSystem: 0=IP (default), 1=uptime, 2=RSSI
    uint8_t  displayHeadlineGlance;
    uint8_t  displayHeadlineDhw;
    uint8_t  displayHeadlineEnergy;
    uint8_t  displayHeadlineSystem;

    // Backlight brightness 0–255. ~140 (55%) is the comfortable
    // indoor default; lower values trade legibility for less
    // self-heating (ADR-002 / ADR-003). Phase 5e's idle-dim path
    // will use this as the "awake" brightness and dim to ~30 after
    // 5 min of no input.
    uint8_t  displayBrightness;     // default 140

    // Schema version for the display config block above. Bump when
    // the meaning of displayHeadline* changes (e.g. inserting a new
    // option in the middle of the enum and shifting existing ones).
    // loadHvacConfig calls migrateDisplayConfigIfNeeded() to remap
    // stored values to the new layout. Currently at v1; v0 means
    // the field never existed (pre-NVS-versioning device) and we
    // treat the stored values as v1 if they look in-range.
    uint8_t  displayConfigVersion;  // default 1
};

// Daily-energy history. Seven-entry ring of (electric kWh consumed,
// thermal kWh produced) per local-time day. Computed from the lifetime
// counters the outdoor + indoor units broadcast; snapshot at midnight,
// delta, ring-push. Survives reboots via NVS.
//
// Layout choice: separate struct (rather than appending to HvacConfig)
// because it churns every day and we don't want to wear NVS on
// config-only writes.
#define DAILY_ENERGY_DAYS 30
struct DailyEnergyEntry {
    uint16_t yday;        // 0-365, local-time day-of-year (0xFFFF = empty)
    uint16_t year;        // full year, e.g. 2026
    float    kwhElec;     // electricity consumed that day
    float    kwhThermal;  // heat delivered that day
    uint16_t cycleCount;  // compressor starts that day (0xFFFF if not tracked)
    int16_t  outdoorAvgC10; // mean outdoor temp ×10 (−327..+327 °C, 0x8000 if n/a)
};
struct DailyEnergyHistory {
    DailyEnergyEntry days[DAILY_ENERGY_DAYS];
    float    baselineElec;       // lifetime counter snapshot at start of current day
    float    baselineThermal;
    uint16_t lastYday;
    uint16_t lastYear;
    uint8_t  head;               // ring head (next write position)
    // Today's running accumulators — reset at midnight rollover.
    uint16_t todayCycles;        // compressor starts so far today
    bool     prevCompOn;         // last sampled compOn (edge detection)
    uint32_t outdoorSumX10;      // sum of (outdoorTemp * 10) samples
    uint16_t outdoorSamples;     // count
};

// Heating schedule. Block-based weekly schedule for the room target.
// Each block fires when (today's day-of-week is in daysMask) and (now
// is between [start, end)). Blocks can overlap — the first matching
// enabled block wins, so list higher-priority blocks first.
//
// Stored as a single binary blob in NVS via initDefaultHeatSchedule /
// loadHeatSchedule / saveHeatSchedule (defined in persistence.cpp).
//
// daysMask bits, Mon = bit 0 … Sun = bit 6. 0x7F = every day.
#define HEAT_SCHEDULE_BLOCKS 12
struct HeatScheduleBlock {
    uint8_t  daysMask;     // bit 0 = Mon … bit 6 = Sun
    uint8_t  startHour;    // 0-23
    uint8_t  startMin;     // 0/15/30/45
    uint8_t  endHour;      // 0-23 (or 24 = midnight; we store as 0 and wrap)
    uint8_t  endMin;
    float    targetC;      // 14.0–32.0
    bool     enabled;
};
struct HeatSchedule {
    bool                heatScheduleEnabled;     // master toggle
    float               heatScheduleDefaultC;    // fallback when no block matches
    HeatScheduleBlock   blocks[HEAT_SCHEDULE_BLOCKS];
};

#endif // CONFIG_H
