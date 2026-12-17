#ifndef HEATSYNC_HA_BROADCAST_ADDRESS_H
#define HEATSYNC_HA_BROADCAST_ADDRESS_H

#include <string>

// NASA "all-in-segment" addresses end with ".ff.ff" (segment-broadcast
// / group-write target, not a real unit). The wired remote uses these
// when it pushes a setting to every indoor / outdoor head at once.
//
// We DON'T want to register broadcast addresses with HA — if we did,
// every real device would have a ghost twin marked "Unavailable" (the
// broadcast address never receives state packets, only sends them).
//
// Single pure helper so the rule has one definition + a host test in
// test/test_broadcast_address.cpp. Used inside HaBridge::maybe-
// PublishDiscovery to filter incoming addresses before any HA-side
// state is built.

namespace ha {

inline bool isBroadcastAddress(const std::string &addr) {
    // Require the leading dot so a bare "ff.ff" (size 5, no segment
    // byte) doesn't false-positive. Real NASA addresses are 3 bytes
    // formatted as "XX.YY.ZZ", so a broadcast is at least 7 chars
    // ("0.ff.ff") or more typically 8 ("20.ff.ff").
    return addr.size() >= 6 &&
           addr.compare(addr.size() - 6, 6, ".ff.ff") == 0;
}

}   // namespace ha

#endif   // HEATSYNC_HA_BROADCAST_ADDRESS_H
