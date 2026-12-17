#ifndef HEATSYNC_SIM_BLE_SENSOR_H
#define HEATSYNC_SIM_BLE_SENSOR_H
#include <cstdint>
#include <string>
struct BleFreshSensor {
    bool        found;
    float       temperatureC;
    uint32_t    ageMs;
    std::string mac;
    std::string name;
};
BleFreshSensor bleFreshest();
#endif
