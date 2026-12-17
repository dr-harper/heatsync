// ESPHome → Arduino compatibility shim for the vendored NASA parser.
//
// The upstream code expects ESPHome-provided headers (logging, optional,
// debug MQTT). This shim provides drop-in equivalents so the rest of the
// vendored code can stay close to upstream and rebase cleanly.

#pragma once

#include <Arduino.h>
#include <optional>
#include <string>
#include <cstdint>

namespace esphome
{
    namespace samsung_ac
    {
        // `optional<T>` is used throughout upstream — alias to std::optional.
        template <class T>
        using optional = std::optional<T>;

        // Debug flags. False at compile time; the optimiser folds the
        // `if (debug_log_messages) { … }` branches away. Phase 11 (sniffer)
        // will replace these with runtime-controllable flags wired to MQTT.
        static constexpr bool debug_log_messages = false;
        static constexpr bool debug_log_messages_on_change = false;
        static constexpr bool debug_log_undefined_messages = false;
        static constexpr bool debug_log_raw_bytes = false;

        // Stubs for upstream log.h dedup helpers — only called inside
        // dead `if (debug_…)` branches but must still type-check.
        inline uint32_t log_dedup_key(const std::string &, const std::string &, uint16_t) { return 0; }
        inline bool log_should_print(uint32_t, double, double = 0.0, uint32_t = 0) { return false; }

        // Stubs for upstream debug_mqtt — replaced by our own sniffer in phase 11.
        inline bool debug_mqtt_connected() { return false; }
        inline void debug_mqtt_publish(const std::string &, const std::string &) {}
    }
}

// ─── Logging ───────────────────────────────────────────────────────────────
// Upstream uses ESPHome's tagged log macros. We route to Serial with a
// severity prefix. Set SAMSUNG_NASA_LOG_LEVEL in config.h to silence.
//   0 = none, 1 = E, 2 = W, 3 = I, 4 = D, 5 = V
#ifndef SAMSUNG_NASA_LOG_LEVEL
#define SAMSUNG_NASA_LOG_LEVEL 3
#endif

#if SAMSUNG_NASA_LOG_LEVEL >= 1
#define LOGE(fmt, ...) do { Serial.printf("[E nasa] " fmt "\n", ##__VA_ARGS__); } while (0)
#else
#define LOGE(fmt, ...) do {} while (0)
#endif

#if SAMSUNG_NASA_LOG_LEVEL >= 2
#define LOGW(fmt, ...) do { Serial.printf("[W nasa] " fmt "\n", ##__VA_ARGS__); } while (0)
#else
#define LOGW(fmt, ...) do {} while (0)
#endif

#if SAMSUNG_NASA_LOG_LEVEL >= 3
#define LOGI(fmt, ...) do { Serial.printf("[I nasa] " fmt "\n", ##__VA_ARGS__); } while (0)
#define LOGC(fmt, ...) do { Serial.printf("[C nasa] " fmt "\n", ##__VA_ARGS__); } while (0)
#else
#define LOGI(fmt, ...) do {} while (0)
#define LOGC(fmt, ...) do {} while (0)
#endif

#if SAMSUNG_NASA_LOG_LEVEL >= 4
#define LOGD(fmt, ...) do { Serial.printf("[D nasa] " fmt "\n", ##__VA_ARGS__); } while (0)
#else
#define LOGD(fmt, ...) do {} while (0)
#endif

#if SAMSUNG_NASA_LOG_LEVEL >= 5
#define LOGV(fmt, ...) do { Serial.printf("[V nasa] " fmt "\n", ##__VA_ARGS__); } while (0)
#else
#define LOGV(fmt, ...) do {} while (0)
#endif

#define LOG_STATE(...)              LOGI(__VA_ARGS__)
#define LOG_RAW_SEND(inter, ...)    do {} while (0)
#define LOG_RAW(inter, ...)         do {} while (0)
#define LOG_RAW_DISCARDED(inter, ...) do {} while (0)
#define LOG_PACKET_SEND(msg, p)     do { (void)(msg); (void)(p); } while (0)
#define LOG_PACKET_RECV(msg, p)     do { (void)(msg); (void)(p); } while (0)
