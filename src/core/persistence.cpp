#include "src/core/persistence.h"
#include "src/hw/event_log.h"
#include <Preferences.h>

#define NVS_NAMESPACE "heatsync"

// Display-config schema version. Bump when the meaning of any
// displayHeadline* enum value changes (e.g. reordering options).
// Defensive vs. an upgrade silently misreading a user's saved
// preference. See migrateDisplayConfigIfNeeded() below.
static constexpr uint8_t DISPLAY_CONFIG_CURRENT_VERSION = 1;

// NVS writes are bounded by SPI flash erase/write cycles (~10-100 ms each)
// but a misbehaving NVS state can occasionally take seconds. Wrap the
// main saves with timing logs so we can rule them in/out as wedge causes.
static void logSaveDuration(const char *tag, uint32_t start) {
    uint32_t dur = millis() - start;
    if (dur >= 2000)     EVT_W("nvs · %s save %lu ms (slow)", tag, (unsigned long)dur);
    else if (dur >= 200) EVT_I("nvs · %s save %lu ms",        tag, (unsigned long)dur);
}

static void copyStr(char *dst, const char *src, size_t dstSize) {
    strncpy(dst, src, dstSize - 1);
    dst[dstSize - 1] = '\0';
}

void initDefaultConfig(HvacConfig &cfg) {
    copyStr(cfg.authPassword, DEFAULT_AUTH_PASS, sizeof(cfg.authPassword));
    copyStr(cfg.deviceName,   "HeatSync", sizeof(cfg.deviceName));
    copyStr(cfg.zoneLabel,    "Living room", sizeof(cfg.zoneLabel));

    cfg.mqttHost[0] = '\0';
    cfg.mqttPort = 1883;
    cfg.mqttUser[0] = '\0';
    cfg.mqttPass[0] = '\0';
    copyStr(cfg.mqttTopicPrefix,   "samsung",       sizeof(cfg.mqttTopicPrefix));
    copyStr(cfg.haDiscoveryPrefix, "homeassistant", sizeof(cfg.haDiscoveryPrefix));
    cfg.haEnabled = true;
    cfg.mqttDeviceTag[0] = '\0';     // optional, default empty
    cfg.writesEnabled = false;     // PHASE 6: opt-in only
    cfg.onboarded = false;         // PHASE 7: wizard runs on first boot
    cfg.roomTempInject = false;    // PHASE 9: opt-in
    cfg.glycolPercent = 0;         // default pure water — installs opt in
    cfg.dhwTankVolumeL = 0;        // 0 = auto-learn from cycles
    cfg.preferredBssid[0] = '\0';  // empty = auto-pick strongest matching SSID
    cfg.octopusApiKey[0] = '\0';   // empty = Octopus auto-detect disabled
    cfg.octopusAccountNumber[0] = '\0';
    cfg.octopusTariffCode[0] = '\0';
    cfg.octopusHalfHourly = false;

    cfg.dhwSchedEnabled      = false;
    cfg.dhwSchedMode         = 0;       // TARIFF
    cfg.dhwSchedFullTarget   = 55.0f;
    cfg.dhwSchedMidTarget    = 45.0f;
    cfg.dhwSchedHardLimit    = 40.0f;
    // Default tariff: one off-peak window 23:00–07:00 (Economy 7-ish).
    // Other windows disabled (start == end).
    cfg.tariffWindows[0] = {23, 7};
    cfg.tariffWindows[1] = {0,  0};
    cfg.tariffWindows[2] = {0,  0};

    cfg.loadCompEnabled      = false;
    cfg.loadCompKp           = 2.0f;
    cfg.loadCompKd           = 1.0f;
    cfg.loadCompTariffBoost  = false;
    cfg.loadCompTariffAmount = 5.0f;

    cfg.tariffPeakPence      = 30.0f;
    cfg.tariffOffPeakPence   = 8.0f;
    cfg.backupHeaterKw       = 6.0f;
    cfg.boosterHeaterKw      = 3.0f;

    cfg.heatNightEnabled     = false;
    cfg.heatNightOffset      = 1.0f;

    cfg.vsEnabled            = false;
    cfg.vsDesiredC           = NAN;
    cfg.vsMaxOffsetC         = 5.0f;
    cfg.vsSource             = 0;
    cfg.vsMqttTopic[0]       = '\0';

    cfg.awayActive               = false;
    cfg.awaySetbackC             = 3.0f;
    cfg.awayPriorTarget          = NAN;
    cfg.boostHeatingActive       = false;
    cfg.boostHeatingPriorTarget  = NAN;
    cfg.boostHeatingUntilEpoch   = 0;
    cfg.boostDhwActive           = false;
    cfg.boostDhwPriorTarget      = NAN;
    cfg.boostDhwUntilEpoch       = 0;

    // Weather — 1000 is the "unset" sentinel (real lat ±90, real lon ±180).
    cfg.weatherLat = 1000.0f;
    cfg.weatherLon = 1000.0f;
    cfg.weatherPlace[0] = '\0';

    // Updater — auto-check on, prompted install (default safe).
    cfg.updateAutoCheck       = true;
    cfg.updateAutoInstall     = false;
    cfg.updateWindowStartHour = 2;
    cfg.updateWindowEndHour   = 5;
    copyStr(cfg.updateChannel, "stable", sizeof(cfg.updateChannel));

    // Carbon-intensity tracker — off by default; resolved postcode
    // lives here once the user enables + saves their location.
    cfg.carbonEnabled = false;
    cfg.carbonPostcode[0] = '\0';

    // Display state machine (ADR-009). All four cycle pages visible
    // by default; default headlines pick the most-glanced value for
    // each (room temp / tank temp / instant kW / IP). 140 brightness
    // is the ADR-002-friendly indoor-comfortable level.
    cfg.displayShowGlance     = true;
    cfg.displayShowDhw        = true;
    cfg.displayShowEnergy     = true;
    cfg.displayShowSystem     = true;
    cfg.displayHeadlineGlance = 0;     // room temp
    cfg.displayHeadlineDhw    = 0;     // tank temp
    cfg.displayHeadlineEnergy = 0;     // instant kW
    cfg.displayHeadlineSystem = 0;     // IP address
    cfg.displayBrightness     = 140;
    cfg.displayConfigVersion  = DISPLAY_CONFIG_CURRENT_VERSION;
}

namespace {

// Display-config migration. Called from loadHvacConfig() after NVS
// values have been read. v0 means "the field didn't exist when this
// install last saved" — treat the stored headline values as v1 if
// they're in valid ranges, else snap to defaults. Future migrations
// (v2, v3 …) chain by version-number switch.
//
// This is cheap insurance against a future enum reorder. Today it's
// effectively a no-op for healthy v1 installs.
void migrateDisplayConfigIfNeeded(HvacConfig &cfg) {
    if (cfg.displayConfigVersion == DISPLAY_CONFIG_CURRENT_VERSION) {
        return;   // nothing to do
    }
    if (cfg.displayConfigVersion == 0) {
        // Pre-versioning save (or fresh NVS). Validate the stored
        // headline indices are in range; if not, reset to defaults.
        if (cfg.displayHeadlineGlance > 3) cfg.displayHeadlineGlance = 0;
        if (cfg.displayHeadlineDhw    > 1) cfg.displayHeadlineDhw    = 0;
        if (cfg.displayHeadlineEnergy > 2) cfg.displayHeadlineEnergy = 0;
        if (cfg.displayHeadlineSystem > 0) cfg.displayHeadlineSystem = 0;
        cfg.displayConfigVersion = 1;
    }
    // Future: if (cfg.displayConfigVersion == 1) { ... migrate to 2 ... }

    if (cfg.displayConfigVersion < DISPLAY_CONFIG_CURRENT_VERSION) {
        Serial.printf("[cfg] display version still %u after migration "
                      "(current=%u) — falling back to defaults\n",
                      (unsigned)cfg.displayConfigVersion,
                      (unsigned)DISPLAY_CONFIG_CURRENT_VERSION);
        // Last-resort: reset to defaults so we don't render garbage.
        cfg.displayHeadlineGlance = 0;
        cfg.displayHeadlineDhw    = 0;
        cfg.displayHeadlineEnergy = 0;
        cfg.displayHeadlineSystem = 0;
        cfg.displayConfigVersion  = DISPLAY_CONFIG_CURRENT_VERSION;
    }
}

}   // namespace

void loadHvacConfig(HvacConfig &cfg) {
    initDefaultConfig(cfg);

    Preferences p;
    if (!p.begin(NVS_NAMESPACE, true)) return;

    String pw   = p.getString("authPass",   cfg.authPassword);
    String name = p.getString("deviceName", cfg.deviceName);
    String zn   = p.getString("zoneLabel",  cfg.zoneLabel);
    String mh   = p.getString("mqttHost",   cfg.mqttHost);
    String mu   = p.getString("mqttUser",   cfg.mqttUser);
    String mp   = p.getString("mqttPass",   cfg.mqttPass);
    String tp   = p.getString("mqttPrefix", cfg.mqttTopicPrefix);
    String hp   = p.getString("haPrefix",   cfg.haDiscoveryPrefix);
    String tag  = p.getString("mqttTag",    cfg.mqttDeviceTag);

    copyStr(cfg.authPassword,    pw.c_str(),   sizeof(cfg.authPassword));
    copyStr(cfg.deviceName,      name.c_str(), sizeof(cfg.deviceName));
    copyStr(cfg.zoneLabel,       zn.c_str(),   sizeof(cfg.zoneLabel));
    copyStr(cfg.mqttHost,        mh.c_str(),   sizeof(cfg.mqttHost));
    copyStr(cfg.mqttUser,        mu.c_str(),   sizeof(cfg.mqttUser));
    copyStr(cfg.mqttPass,        mp.c_str(),   sizeof(cfg.mqttPass));
    copyStr(cfg.mqttTopicPrefix, tp.c_str(),   sizeof(cfg.mqttTopicPrefix));
    copyStr(cfg.haDiscoveryPrefix, hp.c_str(), sizeof(cfg.haDiscoveryPrefix));
    copyStr(cfg.mqttDeviceTag,   tag.c_str(), sizeof(cfg.mqttDeviceTag));
    cfg.mqttPort      = p.getUShort("mqttPort", cfg.mqttPort);
    cfg.haEnabled     = p.getBool("haEnabled",  cfg.haEnabled);
    cfg.writesEnabled = p.getBool("writes",     cfg.writesEnabled);
    cfg.onboarded      = p.getBool("onboarded", cfg.onboarded);
    cfg.roomTempInject = p.getBool("rtInject",  cfg.roomTempInject);
    cfg.glycolPercent  = p.getUChar("glycol",   cfg.glycolPercent);
    cfg.dhwTankVolumeL = p.getUShort("dhwVol",  cfg.dhwTankVolumeL);
    {
        String bs = p.getString("prefBssid", String(cfg.preferredBssid));
        copyStr(cfg.preferredBssid, bs.c_str(), sizeof(cfg.preferredBssid));
    }
    {
        String k = p.getString("octApiKey", String(cfg.octopusApiKey));
        copyStr(cfg.octopusApiKey, k.c_str(), sizeof(cfg.octopusApiKey));
        String a = p.getString("octAcct",   String(cfg.octopusAccountNumber));
        copyStr(cfg.octopusAccountNumber, a.c_str(), sizeof(cfg.octopusAccountNumber));
        String t = p.getString("octTariff", String(cfg.octopusTariffCode));
        copyStr(cfg.octopusTariffCode, t.c_str(), sizeof(cfg.octopusTariffCode));
        cfg.octopusHalfHourly = p.getBool("octHH", cfg.octopusHalfHourly);
    }

    cfg.dhwSchedEnabled      = p.getBool ("dSchEn",   cfg.dhwSchedEnabled);
    cfg.dhwSchedMode         = p.getUChar("dSchMd",   cfg.dhwSchedMode);
    cfg.dhwSchedFullTarget   = p.getFloat("dSchFull", cfg.dhwSchedFullTarget);
    cfg.dhwSchedMidTarget    = p.getFloat("dSchMid",  cfg.dhwSchedMidTarget);
    cfg.dhwSchedHardLimit    = p.getFloat("dSchHard", cfg.dhwSchedHardLimit);

    // Tariff windows. Read the new per-window keys first; if missing
    // (first boot on this build), seed window 0 from the legacy single-
    // window keys dSchStart/dSchEnd so existing users don't lose their
    // off-peak hours on the upgrade.
    bool haveAnyNewKey = false;
    for (int i = 0; i < TARIFF_WINDOW_MAX; i++) {
        char ks[8], ke[8];
        snprintf(ks, sizeof(ks), "tw%ds", i);
        snprintf(ke, sizeof(ke), "tw%de", i);
        uint8_t s = p.getUChar(ks, 0xFF);
        uint8_t e = p.getUChar(ke, 0xFF);
        if (s != 0xFF && e != 0xFF) {
            cfg.tariffWindows[i] = {s, e};
            haveAnyNewKey = true;
        }
    }
    if (!haveAnyNewKey) {
        uint8_t legacyStart = p.getUChar("dSchStart", 0xFF);
        uint8_t legacyEnd   = p.getUChar("dSchEnd",   0xFF);
        if (legacyStart != 0xFF && legacyEnd != 0xFF) {
            cfg.tariffWindows[0] = {legacyStart, legacyEnd};
        }
    }

    cfg.loadCompEnabled      = p.getBool ("lcEn", cfg.loadCompEnabled);
    cfg.loadCompKp           = p.getFloat("lcKp", cfg.loadCompKp);
    cfg.loadCompKd           = p.getFloat("lcKd", cfg.loadCompKd);
    cfg.loadCompTariffBoost  = p.getBool ("lcTBo",cfg.loadCompTariffBoost);
    cfg.loadCompTariffAmount = p.getFloat("lcTAm",cfg.loadCompTariffAmount);

    cfg.tariffPeakPence      = p.getFloat("tfPk",cfg.tariffPeakPence);
    cfg.tariffOffPeakPence   = p.getFloat("tfOp",cfg.tariffOffPeakPence);
    cfg.backupHeaterKw       = p.getFloat("bhKw", cfg.backupHeaterKw);
    cfg.boosterHeaterKw      = p.getFloat("boKw", cfg.boosterHeaterKw);

    cfg.heatNightEnabled     = p.getBool ("hNiEn",cfg.heatNightEnabled);
    cfg.heatNightOffset      = p.getFloat("hNiOf",cfg.heatNightOffset);

    cfg.vsEnabled            = p.getBool ("vsEn", cfg.vsEnabled);
    cfg.vsDesiredC           = p.getFloat("vsDes",cfg.vsDesiredC);
    cfg.vsMaxOffsetC         = p.getFloat("vsMax",cfg.vsMaxOffsetC);
    cfg.vsSource             = p.getUChar("vsSrc",cfg.vsSource);
    {
        String vt = p.getString("vsTop", cfg.vsMqttTopic);
        copyStr(cfg.vsMqttTopic, vt.c_str(), sizeof(cfg.vsMqttTopic));
    }

    cfg.awayActive               = p.getBool ("awyAc",  cfg.awayActive);
    cfg.awaySetbackC             = p.getFloat("awySb",  cfg.awaySetbackC);
    cfg.awayPriorTarget          = p.getFloat("awyPt",  cfg.awayPriorTarget);
    cfg.boostHeatingActive       = p.getBool ("bhAc",   cfg.boostHeatingActive);
    cfg.boostHeatingPriorTarget  = p.getFloat("bhPt",   cfg.boostHeatingPriorTarget);
    cfg.boostHeatingUntilEpoch   = p.getULong("bhUn",   cfg.boostHeatingUntilEpoch);
    cfg.boostDhwActive           = p.getBool ("bdAc",   cfg.boostDhwActive);
    cfg.boostDhwPriorTarget      = p.getFloat("bdPt",   cfg.boostDhwPriorTarget);
    cfg.boostDhwUntilEpoch       = p.getULong("bdUn",   cfg.boostDhwUntilEpoch);

    cfg.weatherLat = p.getFloat("wLat", cfg.weatherLat);
    cfg.weatherLon = p.getFloat("wLon", cfg.weatherLon);
    String wp = p.getString("wPlc", cfg.weatherPlace);
    copyStr(cfg.weatherPlace, wp.c_str(), sizeof(cfg.weatherPlace));

    cfg.updateAutoCheck       = p.getBool ("upAuC",  cfg.updateAutoCheck);
    cfg.updateAutoInstall     = p.getBool ("upAuI",  cfg.updateAutoInstall);
    cfg.updateWindowStartHour = p.getUChar("upWS",   cfg.updateWindowStartHour);
    cfg.updateWindowEndHour   = p.getUChar("upWE",   cfg.updateWindowEndHour);
    String ch = p.getString("upCh", cfg.updateChannel);
    copyStr(cfg.updateChannel, ch.c_str(), sizeof(cfg.updateChannel));

    cfg.carbonEnabled = p.getBool("cbEn", cfg.carbonEnabled);
    String pc = p.getString("cbPc", cfg.carbonPostcode);
    copyStr(cfg.carbonPostcode, pc.c_str(), sizeof(cfg.carbonPostcode));

    // Display config (ADR-009). dpVer defaults to 0 when this key is
    // absent — i.e. an install that saved before versioning landed.
    // migrateDisplayConfigIfNeeded handles the v0 → current upgrade.
    cfg.displayShowGlance     = p.getBool ("dpShG", cfg.displayShowGlance);
    cfg.displayShowDhw        = p.getBool ("dpShD", cfg.displayShowDhw);
    cfg.displayShowEnergy     = p.getBool ("dpShE", cfg.displayShowEnergy);
    cfg.displayShowSystem     = p.getBool ("dpShS", cfg.displayShowSystem);
    cfg.displayHeadlineGlance = p.getUChar("dpHlG", cfg.displayHeadlineGlance);
    cfg.displayHeadlineDhw    = p.getUChar("dpHlD", cfg.displayHeadlineDhw);
    cfg.displayHeadlineEnergy = p.getUChar("dpHlE", cfg.displayHeadlineEnergy);
    cfg.displayHeadlineSystem = p.getUChar("dpHlS", cfg.displayHeadlineSystem);
    cfg.displayBrightness     = p.getUChar("dpBr",  cfg.displayBrightness);
    cfg.displayConfigVersion  = p.getUChar("dpVer", 0);   // 0 = "key absent"

    p.end();

    migrateDisplayConfigIfNeeded(cfg);
}

void saveHvacConfig(const HvacConfig &cfg) {
    uint32_t _t0 = millis();
    Preferences p;
    if (!p.begin(NVS_NAMESPACE, false)) return;

    p.putString("authPass",   cfg.authPassword);
    p.putString("deviceName", cfg.deviceName);
    p.putString("zoneLabel",  cfg.zoneLabel);
    p.putString("mqttHost",   cfg.mqttHost);
    p.putUShort("mqttPort",   cfg.mqttPort);
    p.putString("mqttUser",   cfg.mqttUser);
    p.putString("mqttPass",   cfg.mqttPass);
    p.putString("mqttPrefix", cfg.mqttTopicPrefix);
    p.putString("haPrefix",   cfg.haDiscoveryPrefix);
    p.putString("mqttTag",    cfg.mqttDeviceTag);
    p.putBool  ("haEnabled",  cfg.haEnabled);
    p.putBool  ("writes",     cfg.writesEnabled);
    p.putBool  ("onboarded",  cfg.onboarded);
    p.putBool  ("rtInject",   cfg.roomTempInject);
    p.putUChar ("glycol",     cfg.glycolPercent);
    p.putUShort("dhwVol",     cfg.dhwTankVolumeL);
    p.putString("prefBssid",  cfg.preferredBssid);
    p.putString("octApiKey",  cfg.octopusApiKey);
    p.putString("octAcct",    cfg.octopusAccountNumber);
    p.putString("octTariff",  cfg.octopusTariffCode);
    p.putBool  ("octHH",      cfg.octopusHalfHourly);

    p.putBool ("dSchEn",   cfg.dhwSchedEnabled);
    p.putUChar("dSchMd",   cfg.dhwSchedMode);
    p.putFloat("dSchFull", cfg.dhwSchedFullTarget);
    p.putFloat("dSchMid",  cfg.dhwSchedMidTarget);
    p.putFloat("dSchHard", cfg.dhwSchedHardLimit);
    for (int i = 0; i < TARIFF_WINDOW_MAX; i++) {
        char ks[8], ke[8];
        snprintf(ks, sizeof(ks), "tw%ds", i);
        snprintf(ke, sizeof(ke), "tw%de", i);
        p.putUChar(ks, cfg.tariffWindows[i].startHour);
        p.putUChar(ke, cfg.tariffWindows[i].endHour);
    }

    p.putBool ("lcEn", cfg.loadCompEnabled);
    p.putFloat("lcKp", cfg.loadCompKp);
    p.putFloat("lcKd", cfg.loadCompKd);
    p.putBool ("lcTBo",cfg.loadCompTariffBoost);
    p.putFloat("lcTAm",cfg.loadCompTariffAmount);

    p.putFloat("tfPk",cfg.tariffPeakPence);
    p.putFloat("tfOp",cfg.tariffOffPeakPence);
    p.putFloat("bhKw",cfg.backupHeaterKw);
    p.putFloat("boKw",cfg.boosterHeaterKw);

    p.putBool ("hNiEn",cfg.heatNightEnabled);
    p.putFloat("hNiOf",cfg.heatNightOffset);

    p.putBool ("vsEn", cfg.vsEnabled);
    p.putFloat("vsDes",cfg.vsDesiredC);
    p.putFloat("vsMax",cfg.vsMaxOffsetC);
    p.putUChar("vsSrc",cfg.vsSource);
    p.putString("vsTop",cfg.vsMqttTopic);

    p.putBool ("awyAc", cfg.awayActive);
    p.putFloat("awySb", cfg.awaySetbackC);
    p.putFloat("awyPt", cfg.awayPriorTarget);
    p.putBool ("bhAc",  cfg.boostHeatingActive);
    p.putFloat("bhPt",  cfg.boostHeatingPriorTarget);
    p.putULong("bhUn",  cfg.boostHeatingUntilEpoch);
    p.putBool ("bdAc",  cfg.boostDhwActive);
    p.putFloat("bdPt",  cfg.boostDhwPriorTarget);
    p.putULong("bdUn",  cfg.boostDhwUntilEpoch);

    p.putFloat ("wLat", cfg.weatherLat);
    p.putFloat ("wLon", cfg.weatherLon);
    p.putString("wPlc", cfg.weatherPlace);

    p.putBool  ("upAuC", cfg.updateAutoCheck);
    p.putBool  ("upAuI", cfg.updateAutoInstall);
    p.putUChar ("upWS",  cfg.updateWindowStartHour);
    p.putUChar ("upWE",  cfg.updateWindowEndHour);
    p.putString("upCh",  cfg.updateChannel);

    p.putBool  ("cbEn",  cfg.carbonEnabled);
    p.putString("cbPc",  cfg.carbonPostcode);

    p.putBool ("dpShG", cfg.displayShowGlance);
    p.putBool ("dpShD", cfg.displayShowDhw);
    p.putBool ("dpShE", cfg.displayShowEnergy);
    p.putBool ("dpShS", cfg.displayShowSystem);
    p.putUChar("dpHlG", cfg.displayHeadlineGlance);
    p.putUChar("dpHlD", cfg.displayHeadlineDhw);
    p.putUChar("dpHlE", cfg.displayHeadlineEnergy);
    p.putUChar("dpHlS", cfg.displayHeadlineSystem);
    p.putUChar("dpBr",  cfg.displayBrightness);
    p.putUChar("dpVer", DISPLAY_CONFIG_CURRENT_VERSION);   // always save the current schema

    p.end();
    logSaveDuration("hvacConfig", _t0);
}

// ─── Daily energy history ─────────────────────────────────────────────────
// Stored as a single binary blob in the same NVS namespace. Written at
// most once per day (on midnight rollover) so we don't wear flash.

void initDefaultDailyEnergy(DailyEnergyHistory &h) {
    for (int i = 0; i < DAILY_ENERGY_DAYS; i++) {
        h.days[i].yday = 0xFFFF;
        h.days[i].year = 0;
        h.days[i].kwhElec = 0.0f;
        h.days[i].kwhThermal = 0.0f;
        h.days[i].cycleCount = 0xFFFF;
        h.days[i].outdoorAvgC10 = INT16_MIN;
    }
    h.baselineElec = NAN;
    h.baselineThermal = NAN;
    h.lastYday = 0xFFFF;
    h.lastYear = 0;
    h.head = 0;
    h.todayCycles = 0;
    h.prevCompOn = false;
    h.outdoorSumX10 = 0;
    h.outdoorSamples = 0;
}

void loadDailyEnergyHistory(DailyEnergyHistory &h) {
    initDefaultDailyEnergy(h);
    Preferences p;
    if (!p.begin(NVS_NAMESPACE, true)) return;
    size_t len = p.getBytesLength("dayHist");
    if (len == sizeof(DailyEnergyHistory)) {
        p.getBytes("dayHist", &h, sizeof(h));
    }
    p.end();
}

void saveDailyEnergyHistory(const DailyEnergyHistory &h) {
    uint32_t _t0 = millis();
    Preferences p;
    if (!p.begin(NVS_NAMESPACE, false)) return;
    p.putBytes("dayHist", &h, sizeof(h));
    p.end();
    logSaveDuration("dailyEnergy", _t0);
}

// ─── Heating schedule ─────────────────────────────────────────────────────
// Stored as a single binary blob "heatSched" in the same NVS namespace.
// Loader does a size check — on any struct-layout change, the old blob is
// silently discarded and defaults rebuild (same migration pattern as the
// daily energy history).

void initDefaultHeatSchedule(HeatSchedule &h) {
    h.heatScheduleEnabled  = false;
    h.heatScheduleDefaultC = 17.0f;
    for (int i = 0; i < HEAT_SCHEDULE_BLOCKS; i++) {
        h.blocks[i] = { /*daysMask*/ 0, 0, 0, 0, 0, 17.0f, /*enabled*/ false };
    }
    // Seed a sensible 4-block default (commented as: who/when/what).
    // Mon-Fri morning 06:00–09:00 → 21°
    h.blocks[0] = { /*M-F*/ 0x1F, 6, 0, 9, 0, 21.0f, true };
    // Mon-Fri evening 17:00–22:00 → 21°
    h.blocks[1] = { /*M-F*/ 0x1F, 17, 0, 22, 0, 21.0f, true };
    // Weekend all-day 08:00–22:00 → 20°
    h.blocks[2] = { /*S-S*/ 0x60, 8, 0, 22, 0, 20.0f, true };
    // The other blocks remain empty — user adds more as needed.
}

void loadHeatSchedule(HeatSchedule &h) {
    initDefaultHeatSchedule(h);
    Preferences p;
    if (!p.begin(NVS_NAMESPACE, true)) return;
    size_t len = p.getBytesLength("heatSched");
    if (len == sizeof(HeatSchedule)) {
        p.getBytes("heatSched", &h, sizeof(h));
    }
    p.end();
}

void saveHeatSchedule(const HeatSchedule &h) {
    uint32_t _t0 = millis();
    Preferences p;
    if (!p.begin(NVS_NAMESPACE, false)) return;
    p.putBytes("heatSched", &h, sizeof(h));
    p.end();
    logSaveDuration("heatSchedule", _t0);
}
