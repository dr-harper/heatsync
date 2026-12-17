#ifndef HEATSYNC_SIM_MQTT_CLIENT_H
#define HEATSYNC_SIM_MQTT_CLIENT_H
#include <Arduino.h>
#include <functional>
namespace mqtt {
using MessageCallback = std::function<void(const String &topic, const String &payload)>;
void subscribe(const String &topic, MessageCallback cb, const char *owner = nullptr);
void unsubscribe(const String &topic, const char *owner);
}
#endif
