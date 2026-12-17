#include "src/ha/live_state.h"
#include <map>

namespace {
std::map<std::string, LiveDeviceState> store;
}

LiveDeviceState &liveStateFor(const std::string &address) {
    auto it = store.find(address);
    if (it == store.end()) {
        LiveDeviceState s;
        s.lastUpdateMs = millis();
        auto ins = store.emplace(address, std::move(s));
        return ins.first->second;
    }
    it->second.lastUpdateMs = millis();
    return it->second;
}

void touchLiveState(const std::string &address) {
    liveStateFor(address);
}

std::vector<std::string> liveAddresses() {
    std::vector<std::string> out;
    out.reserve(store.size());
    for (auto &kv : store) out.push_back(kv.first);
    return out;
}

const LiveDeviceState *liveStateGet(const std::string &address) {
    auto it = store.find(address);
    return it == store.end() ? nullptr : &it->second;
}
