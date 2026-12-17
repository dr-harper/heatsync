#include "src/ha/device_names.h"
#include <Preferences.h>

namespace device_names {

namespace {
constexpr const char *NS = "names";

// NVS keys are capped at 15 chars; bus addresses fit but underscoring the
// dots gives more headroom and keeps keys ASCII-safe.
String keyFor(const std::string &address) {
    String k = address.c_str();
    k.replace('.', '_');
    if (k.length() > 15) k.remove(15);
    return k;
}
}

String get(const std::string &address) {
    Preferences p;
    if (!p.begin(NS, true)) return "";
    String v = p.getString(keyFor(address).c_str(), "");
    p.end();
    return v;
}

void set(const std::string &address, const String &name) {
    Preferences p;
    if (!p.begin(NS, false)) return;
    p.putString(keyFor(address).c_str(), name);
    p.end();
}

void clear(const std::string &address) {
    Preferences p;
    if (!p.begin(NS, false)) return;
    p.remove(keyFor(address).c_str());
    p.end();
}

} // namespace device_names
