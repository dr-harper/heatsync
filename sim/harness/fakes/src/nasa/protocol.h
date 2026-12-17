#ifndef HEATSYNC_SIM_PROTOCOL_H
#define HEATSYNC_SIM_PROTOCOL_H
#include <optional>
namespace esphome::samsung_ac {
struct ProtocolRequest {
    std::optional<float> target_temp;
};
}
#endif
