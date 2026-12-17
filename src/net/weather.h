#ifndef WEATHER_H
#define WEATHER_H

#include <Arduino.h>
#include "config.h"

// Open-Meteo forecast client. Fetches the next 48 h of hourly outdoor
// temperatures over HTTPS, caches them in RAM, and exposes the cache
// to the rest of the firmware (dashboard, /api/weather endpoint,
// future predictive-heating logic).
//
// No API key — Open-Meteo is free for non-commercial use up to ~10k
// req/day. We poll every WEATHER_REFRESH_MIN minutes, so a fresh boot
// → 48 polls/day, well inside the limit.

#define WEATHER_HOURS_MAX     48      // 2 days of hourly forecast
#define WEATHER_REFRESH_MIN   30      // poll every 30 min once configured

struct WeatherCache {
    bool       valid;                       // false until first successful fetch
    uint32_t   fetchedAtEpoch;              // last successful fetch (NTP epoch)
    uint32_t   lastAttemptMs;               // millis() of last attempt (success or fail)
    int8_t     lastError;                   // 0=ok, 1=no-config, 2=no-wifi, 3=tls, 4=http, 5=parse
    float      hourly[WEATHER_HOURS_MAX];   // °C — NAN for slots we don't have
    uint8_t    hours;                       // count of valid entries
    uint32_t   firstHourEpoch;              // epoch seconds of hourly[0]
    char       timezone[32];                // e.g. "Europe/London"
};

// Lifecycle.
void setupWeather(HvacConfig &cfg);
void weatherTick();             // call from loopWebServer()
void weatherForceRefresh();     // trigger an immediate fetch (config saved etc.)

// Read-only accessor — returns the in-memory cache pointer.
const WeatherCache *weatherGet();

// Geocoding helper — synchronous lookup of "London", "SW1A 1AA", etc.
// via Open-Meteo's free geocoding API. Returns true on success and
// fills lat/lon/place. Used by /api/weather/geocode.
bool weatherGeocode(const String &query, float &lat, float &lon,
                    char *placeOut, size_t placeOutSize);

#endif // WEATHER_H
