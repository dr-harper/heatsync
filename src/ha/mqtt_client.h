#ifndef MQTT_CLIENT_H
#define MQTT_CLIENT_H

#include <Arduino.h>
#include <functional>
#include "config.h"

namespace mqtt {

enum State : uint8_t {
    Disabled = 0,   // mqttHost empty in config
    Connecting,
    Connected,
    Error,
};

using MessageCallback = std::function<void(const String &topic, const String &payload)>;
using ConnectCallback = std::function<void()>;

void setup(const HvacConfig &cfg);
void loop();
// Disconnects, keeping subscriptions and onConnect callbacks so that
// setup() with a new config picks them all back up.
void shutdown();

State       getState();
bool        isConnected();
const char *clientId();
uint32_t    connectedSinceMs();
const char *lastError();    // Human-readable last error, "" when fine

bool publish(const String &topic, const String &payload, bool retain = false);
bool publish(const char *topic, const char *payload, bool retain = false);

// Persistent subscriptions — re-applied on every (re)connect.
// With an owner, one entry per topic for that owner: subscribing again
// replaces its callback. Other owners of the same topic are left alone.
void subscribe(const String &topic, MessageCallback cb, const char *owner = nullptr);
void unsubscribe(const String &topic, const char *owner);

// onConnect callbacks fire after each successful (re)connect. Bridges use
// this to republish discovery configs and replay current state.
void onConnect(ConnectCallback cb);

// One-shot broker probe used by the onboarding wizard's "Test" button.
// Runs entirely independent of the production connection — does not change
// any state. Returns a human-readable error on failure.
struct TestResult {
    bool   ok;
    String error;
};
TestResult test(const char *host, uint16_t port, const char *user, const char *pass);

} // namespace mqtt

#endif // MQTT_CLIENT_H
