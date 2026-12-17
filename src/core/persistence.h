#ifndef PERSISTENCE_H
#define PERSISTENCE_H

#include "config.h"

void initDefaultConfig(HvacConfig &cfg);
void loadHvacConfig(HvacConfig &cfg);
void saveHvacConfig(const HvacConfig &cfg);

// Daily energy history — separate struct, separate NVS write cadence
// (once per day, not on every config save).
void initDefaultDailyEnergy(DailyEnergyHistory &h);
void loadDailyEnergyHistory(DailyEnergyHistory &h);
void saveDailyEnergyHistory(const DailyEnergyHistory &h);

// Heating schedule — separate blob in NVS (rewritten on save, never per
// tick). Default factory seed is a sensible weekday + weekend pattern.
void initDefaultHeatSchedule(HeatSchedule &h);
void loadHeatSchedule(HeatSchedule &h);
void saveHeatSchedule(const HeatSchedule &h);

#endif // PERSISTENCE_H
