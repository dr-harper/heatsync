#ifndef HEATSYNC_SIM_EVENT_LOG_H
#define HEATSYNC_SIM_EVENT_LOG_H
enum EvtLevel { EVT_INFO = 0, EVT_WARN = 1, EVT_ERROR = 2 };
void evtLog(EvtLevel level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#define EVT_I(fmt, ...) evtLog(EVT_INFO,  fmt, ##__VA_ARGS__)
#define EVT_W(fmt, ...) evtLog(EVT_WARN,  fmt, ##__VA_ARGS__)
#define EVT_E(fmt, ...) evtLog(EVT_ERROR, fmt, ##__VA_ARGS__)
#endif
