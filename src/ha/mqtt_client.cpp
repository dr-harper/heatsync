#include "src/ha/mqtt_client.h"
#include "src/hw/event_log.h"
#include <PubSubClient.h>
#include <WiFi.h>
#include <vector>

namespace mqtt {

namespace {

struct Subscription {
    String topic;
    MessageCallback cb;
    String owner;
};

WiFiClient    wifiClient;
PubSubClient  client(wifiClient);

State    state         = Disabled;
uint32_t connectedAt   = 0;
uint32_t nextRetryMs   = 0;
uint32_t retryBackoff  = 5000;     // initial backoff, doubles to 60 s max
String   lastErr;
String   cachedClientId;
String   cachedAvailTopic;

// Config snapshot (used during reconnect, so config edits via web take effect
// only after shutdown()/setup()).
HvacConfig configSnapshot{};

std::vector<Subscription>   subscriptions;
std::vector<ConnectCallback> connectCallbacks;

// MQTT topic match supporting `+` (single level) and `#` (multi level, tail).
bool topicMatch(const String &pat, const String &actual) {
    int pi = 0, ai = 0;
    const int pn = pat.length(), an = actual.length();
    while (pi < pn && ai < an) {
        if (pat[pi] == '#') return true;
        if (pat[pi] == '+') {
            while (ai < an && actual[ai] != '/') ai++;
            pi++;
            if (pi < pn && pat[pi] == '/') {
                if (ai >= an || actual[ai] != '/') return false;
                pi++; ai++;
            }
        } else {
            if (pat[pi] != actual[ai]) return false;
            pi++; ai++;
        }
    }
    return pi == pn && ai == an;
}

void onIncoming(char *topic, byte *payload, unsigned int length) {
    String t(topic);
    String p;
    p.reserve(length);
    for (unsigned int i = 0; i < length; i++) p += (char)payload[i];
    for (auto &s : subscriptions) {
        if (s.cb && topicMatch(s.topic, t)) s.cb(t, p);
    }
}

const char *describeState(int s) {
    switch (s) {
        case MQTT_CONNECTION_TIMEOUT:      return "timeout";
        case MQTT_CONNECTION_LOST:         return "connection lost";
        case MQTT_CONNECT_FAILED:          return "connect failed";
        case MQTT_DISCONNECTED:            return "disconnected";
        case MQTT_CONNECT_BAD_PROTOCOL:    return "bad protocol";
        case MQTT_CONNECT_BAD_CLIENT_ID:   return "bad client id";
        case MQTT_CONNECT_UNAVAILABLE:     return "broker unavailable";
        case MQTT_CONNECT_BAD_CREDENTIALS: return "bad credentials";
        case MQTT_CONNECT_UNAUTHORIZED:    return "unauthorised";
        case MQTT_CONNECTED:               return "connected";
        default:                           return "unknown";
    }
}

bool attemptConnect() {
    if (WiFi.status() != WL_CONNECTED) {
        lastErr = "WiFi not ready";
        return false;
    }

    Serial.printf("[mqtt] connecting to %s:%u as %s\n",
                  configSnapshot.mqttHost, configSnapshot.mqttPort,
                  cachedClientId.c_str());

    const char *user = configSnapshot.mqttUser[0] ? configSnapshot.mqttUser : nullptr;
    const char *pass = configSnapshot.mqttPass[0] ? configSnapshot.mqttPass : nullptr;

    // PubSubClient::connect() is synchronous and blocks the calling
    // thread up to ~15 s on default socket timeout when the broker is
    // unreachable. Time it so the event log shows whether MQTT
    // reconnects are what's stalling the main loop.
    uint32_t tConnectStart = millis();
    bool ok = client.connect(
        cachedClientId.c_str(),
        user, pass,
        cachedAvailTopic.c_str(), 1, true, "offline");
    uint32_t connectDur = millis() - tConnectStart;
    if (connectDur >= 2000) {
        EVT_W("mqtt · client.connect %lu ms (ok=%d) — slow",
              (unsigned long)connectDur, ok ? 1 : 0);
    } else if (connectDur >= 200) {
        EVT_I("mqtt · client.connect %lu ms (ok=%d)",
              (unsigned long)connectDur, ok ? 1 : 0);
    }

    if (!ok) {
        lastErr = describeState(client.state());
        EVT_W("mqtt · connect failed: %s", lastErr.c_str());
        state = Error;
        return false;
    }

    // Online retained, then replay subscriptions, then onConnect callbacks.
    client.publish(cachedAvailTopic.c_str(), "online", true);
    for (auto &s : subscriptions) client.subscribe(s.topic.c_str());
    for (auto &cb : connectCallbacks) if (cb) cb();

    state = Connected;
    connectedAt = millis();
    retryBackoff = 5000;
    lastErr = "";
    EVT_I("mqtt · connected to %s:%u", configSnapshot.mqttHost, configSnapshot.mqttPort);
    return true;
}

} // anonymous namespace

void setup(const HvacConfig &cfg) {
    configSnapshot = cfg;

    if (configSnapshot.mqttHost[0] == '\0') {
        state = Disabled;
        Serial.println(F("[mqtt] disabled (no host configured)"));
        return;
    }

    char buf[32];
    uint64_t mac = ESP.getEfuseMac();
    snprintf(buf, sizeof(buf), "heatsync_%06llx", mac & 0xFFFFFFULL);
    cachedClientId = buf;

    cachedAvailTopic  = configSnapshot.mqttTopicPrefix;
    cachedAvailTopic += "/_ctl/availability";

    client.setServer(configSnapshot.mqttHost, configSnapshot.mqttPort);
    client.setBufferSize(1024);   // HA discovery configs run ~500 B
    client.setKeepAlive(30);
    // Cap the synchronous-connect blocking window. Two timeouts apply:
    //   - WiFiClient::connect (NetworkClient::setConnectionTimeout)
    //     defaults to 3000 ms. While blocked, Core 1's main loop
    //     can't service WebServer::handleClient(), so any in-flight
    //     HTTP response stalls. Phone-side symptom: /style.css and
    //     other multi-segment responses time out when the request
    //     happens to overlap an mqtt reconnect cycle.
    //   - PubSubClient::setSocketTimeout is the post-connect read
    //     timeout for CONNACK / ongoing socket I/O. Default 15 s.
    // 1 s caps a single MQTT reconnect attempt at ~1 s of WebServer
    // unavailability. Reconnect backoff (5 s → 60 s) means we lose
    // less than 1 s out of every 5-60 s window. With the CSS-shrink
    // (gzipped from 14.5 KB → 8.8 KB) the transfer fits well inside
    // the responsive window.
    wifiClient.setConnectionTimeout(1000);
    client.setSocketTimeout(1);
    client.setCallback(onIncoming);

    state = Connecting;
    nextRetryMs = millis();
}

void shutdown() {
    if (client.connected()) {
        client.publish(cachedAvailTopic.c_str(), "offline", true);
        client.disconnect();
    }
    state = Disabled;
}

void loop() {
    if (state == Disabled) return;

    if (!client.connected()) {
        if (state == Connected) {
            EVT_W("mqtt · disconnected: %s", describeState(client.state()));
            state = Connecting;
        }

        uint32_t now = millis();
        if (now >= nextRetryMs) {
            if (!attemptConnect()) {
                nextRetryMs = now + retryBackoff;
                retryBackoff = min<uint32_t>(retryBackoff * 2, 60000);
            }
        }
        return;
    }

    client.loop();
}

State       getState()         { return state; }
bool        isConnected()      { return state == Connected; }
const char *clientId()         { return cachedClientId.c_str(); }
uint32_t    connectedSinceMs() { return state == Connected ? connectedAt : 0; }
const char *lastError()        { return lastErr.c_str(); }

bool publish(const String &topic, const String &payload, bool retain) {
    if (!isConnected()) return false;
    return client.publish(topic.c_str(), payload.c_str(), retain);
}

bool publish(const char *topic, const char *payload, bool retain) {
    if (!isConnected()) return false;
    return client.publish(topic, payload, retain);
}

void subscribe(const String &topic, MessageCallback cb, const char *owner) {
    String who = owner ? owner : "";
    if (who.length()) {
        for (auto &s : subscriptions) {
            if (s.topic == topic && s.owner == who) { s.cb = cb; return; }
        }
    }
    subscriptions.push_back({topic, cb, who});
    if (isConnected()) client.subscribe(topic.c_str());
}

void unsubscribe(const String &topic, const char *owner) {
    bool others = false;
    for (auto it = subscriptions.begin(); it != subscriptions.end();) {
        if (it->topic != topic) { ++it; continue; }
        if (it->owner == owner) { it = subscriptions.erase(it); continue; }
        others = true;
        ++it;
    }
    if (!others && isConnected()) client.unsubscribe(topic.c_str());
}

void onConnect(ConnectCallback cb) {
    connectCallbacks.push_back(cb);
    if (isConnected() && cb) cb();
}

TestResult test(const char *host, uint16_t port, const char *user, const char *pass) {
    TestResult r{false, ""};
    if (WiFi.status() != WL_CONNECTED) { r.error = "WiFi not connected"; return r; }
    if (!host || host[0] == '\0')      { r.error = "Host is empty";       return r; }

    WiFiClient   probeSock;
    PubSubClient probe(probeSock);
    probe.setServer(host, port);
    probe.setBufferSize(256);
    probe.setKeepAlive(5);
    probe.setSocketTimeout(5);

    char tid[32];
    uint64_t mac = ESP.getEfuseMac();
    snprintf(tid, sizeof(tid), "heatsync_test_%06llx", mac & 0xFFFFFFULL);

    bool ok = probe.connect(
        tid,
        (user && user[0]) ? user : nullptr,
        (pass && pass[0]) ? pass : nullptr);

    if (!ok) {
        r.error = describeState(probe.state());
        return r;
    }
    probe.disconnect();
    r.ok = true;
    return r;
}

} // namespace mqtt
