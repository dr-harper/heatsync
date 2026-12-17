#include "src/nasa/samsung_error_codes.h"
#include <Arduino.h>
#include <pgmspace.h>

// Source: Samsung EHS/DVM-S service manuals (E-series AE080/AE120,
// R32 R290 variants) cross-referenced with the community-maintained
// error code list at heat-pump-fault-codes.com and the
// samsung-heat-pump-monitor project's tables. Descriptions are
// homeowner-oriented: what's broken, not the raw diagnostic
// nomenclature. For deep engineering context, look up the number in
// the OEM manual — this table gives an owner enough to know whether
// to reset, wait, or call an engineer.
//
// Kept alphabetically-in-groups: E1xx = communication, E2xx = sensor,
// E4xx = compressor/refrigerant, E5xx = fan/EEV/pressure,
// E6xx = water side + defrost, E9xx = phase / power supply.

struct ErrorEntry {
    int          code;
    const char *description;   // PROGMEM
};

// PROGMEM literal — the pointer array itself lives in PROGMEM_LATE,
// but the ErrorEntry.description strings are already flash-resident
// due to the compiler placing string literals in .rodata.
static const ErrorEntry ERROR_TABLE[] PROGMEM = {
    // ─── Communication (E1xx) ───────────────────────────────────────
    { 101, "Indoor–outdoor communication failed" },
    { 102, "Communication error between indoor units" },
    { 108, "Repeated address on the F1/F2 bus" },
    { 121, "Indoor room-temperature sensor open/short" },
    { 122, "Indoor evap-in sensor open/short" },
    { 123, "Indoor evap-out sensor open/short" },
    { 128, "Indoor coil sensor open/short" },
    { 154, "Indoor fan feedback lost" },
    { 162, "Indoor EEPROM error" },
    { 163, "Indoor–wired-remote communication failed" },

    // ─── Sensor / thermistor (E2xx) ─────────────────────────────────
    { 201, "Outdoor–indoor communication lost (long)" },
    { 202, "Outdoor–indoor communication tracking error" },
    { 221, "Outdoor air-temperature sensor open/short" },
    { 231, "Cond-out sensor open/short" },
    { 237, "Cond-in sensor open/short" },
    { 251, "Discharge sensor open/short" },
    { 257, "Suction sensor open/short" },
    { 266, "Compressor top (dome) sensor open/short" },

    // ─── Compressor / refrigerant (E4xx) ────────────────────────────
    { 403, "Compressor overload / soft-start failure" },
    { 407, "Compressor lock — restart blocked" },
    { 416, "Compressor discharge temperature too high (>135 °C)" },
    { 428, "Compressor low compression ratio (possible refrigerant leak)" },
    { 440, "Heating operation locked out by high outdoor temp" },
    { 441, "Cooling operation locked out by low outdoor temp" },
    { 442, "Refrigerant charge insufficient" },
    { 445, "Compressor discharge sensor detached" },
    { 451, "Compressor inverter over-current" },
    { 452, "Compressor start-up failure" },
    { 455, "Outdoor fan motor stuck" },
    { 456, "Outdoor fan feedback lost" },
    { 458, "Outdoor fan over-current" },
    { 461, "Compressor lock detected" },
    { 462, "Total-current overload (system draw exceeded limit)" },
    { 463, "Discharge temp sensor short — refrigerant leak likely" },
    { 464, "Compressor IPM over-current" },
    { 465, "Compressor over-voltage" },
    { 466, "DC-link voltage out of range" },
    { 467, "Compressor rotation feedback missing" },
    { 468, "Current sensor failure" },
    { 469, "DC-link voltage sensor failure" },
    { 470, "Outdoor EEPROM error" },
    { 471, "OTP write failure" },
    { 474, "IPM temperature sensor open/short" },
    { 475, "Outdoor fan 2 motor stuck" },
    { 484, "PFC over-current" },
    { 485, "Input current sensor error" },
    { 488, "IPM overheat protection" },

    // ─── Fan / EEV / pressure (E5xx) ────────────────────────────────
    { 500, "Compressor overheat — dome exceeded protection threshold" },
    { 554, "Refrigerant leak detected (low pressure)" },
    { 556, "Cooling mode capacity mismatch — indoor unit too small" },

    // ─── Water side / defrost / DHW (E6xx) ──────────────────────────
    { 601, "Tracking communication error (repeat)" },
    { 604, "Repeated outdoor units at same address" },
    { 618, "Flow sensor reading zero — pump off or blocked" },
    { 621, "Water-outlet sensor open/short" },
    { 653, "Water-inlet sensor open/short" },
    { 654, "DHW-tank sensor open/short" },
    { 655, "Mixing-valve sensor open/short" },
    { 656, "Zone 2 water-outlet sensor open/short" },
    { 657, "Solar sensor open/short" },
    { 658, "Buffer-tank sensor open/short" },
    { 662, "Water flow rate too low (pump / valve / air lock)" },
    { 663, "Water flow rate too high" },
    { 664, "Flow-switch open — no water movement" },
    { 671, "Backup heater 1 relay stuck / thermostat trip" },
    { 672, "Backup heater 2 relay stuck / thermostat trip" },
    { 673, "Booster (DHW) heater relay stuck / thermostat trip" },
    { 674, "Water pump 1 error" },
    { 675, "Water pump 2 error" },
    { 683, "Anti-freeze protection triggered" },
    { 684, "Water-inlet temperature too low — anti-freeze" },
    { 685, "Water-outlet temperature too low — anti-freeze" },
    { 686, "3-way valve stuck (heat vs DHW)" },
    { 687, "Mixing valve error" },

    // ─── Phase / power supply (E9xx) ────────────────────────────────
    { 901, "Reverse-phase / phase-loss on 3-phase supply" },
    { 902, "Under-voltage on AC input" },
    { 903, "Over-voltage on AC input" },
    { 904, "AC-input current imbalance" },
    { 905, "Phase-A current sensor failure" },
    { 906, "Phase-B current sensor failure" },
    { 907, "Phase-C current sensor failure" },
};

static constexpr size_t ERROR_TABLE_N = sizeof(ERROR_TABLE) / sizeof(ERROR_TABLE[0]);

const char *samsungErrorDescription(int code) {
    // Linear scan — table is ~80 entries and this is only called on
    // fault edges (roughly once per fault event), so O(N) is fine.
    // Sort by code + binary_search if it ever grows past a few
    // hundred entries or becomes hot.
    for (size_t i = 0; i < ERROR_TABLE_N; i++) {
        int c = pgm_read_dword(&ERROR_TABLE[i].code);
        if (c == code) {
            return (const char *)pgm_read_ptr(&ERROR_TABLE[i].description);
        }
    }
    return nullptr;
}

size_t samsungErrorTableSize() { return ERROR_TABLE_N; }
