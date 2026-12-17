# Decoded backtraces — PSRAM corruption manifestations

Both modes assert in the IDF, but at sites that **touch** corrupted memory
rather than sites that **wrote** it. The underlying corruption source isn't
visible from these traces alone — it has to have happened earlier on a
different code path.

## Mode A — `multi_heap_free` poisoning detect during inbound HTTP response

Triggered while `WebServer::handleClient()` is sending a response back to a
client. The buffer being freed has its poison-tail magic mutated from
`0xbaad5678` to `0xfaed5678`. The free triggers the IDF heap-poisoning check
which asserts.

```
panic_abort                       esp_system/panic.c:477
esp_system_abort                  esp_system/port/esp_system_chip.c:87
__assert_func                     newlib/src/assert.c:81
multi_heap_free                   heap/multi_heap_poisoning.c:279   ← assert
heap_caps_free                    heap/heap_caps_base.c:86
free                              newlib/src/heap.c:34
esp_vfs_select                    vfs/vfs.c:1676
NetworkClient::write              libraries/Network/src/NetworkClient.cpp:418
Print::write                      cores/esp32/Print.h:66
WebServer::_currentClientWrite    libraries/WebServer/src/WebServer.h:255
WebServer::send                   libraries/WebServer/src/WebServer.cpp:686
WebServer::send                   libraries/WebServer/src/WebServer.cpp:697
WebServer::_handleRequest         libraries/WebServer/src/WebServer.cpp:933
WebServer::handleClient           libraries/WebServer/src/WebServer.cpp:458
loopWebServer                     samsung_controller/src/web/web_server.cpp:5258
loop                              samsung_controller.ino:369
loopTask                          cores/esp32/main.cpp:82
vPortTaskWrapper                  freertos/port.c:139
```

Source log lines just before the assert:

```
[145.07s] [I] weather · begin → api.open-meteo.com (heap free=106040 largest=94196)
[145.07s] CORRUPT HEAP: Bad tail at 0x3c1d3b9c. Expected 0xbaad5678 got 0xfaed5678
[145.07s] assert failed: multi_heap_free multi_heap_poisoning.c:279 (head != NULL)
```

The `weather · begin` line is HeatSync's outbound HTTPS scheduler firing —
which **may or may not be related**. The crash itself is in
`WebServer::send`, handling an inbound HTTP response from our cycle-test
curl. The corruption was already present in memory; the `free` call is
what touched it.

PSRAM address `0x3c1d3b9c` falls in the PSRAM-mapped region
(`0x3C000000` – `0x3DFFFFFF`). The bit-flip pattern is deterministic across
reboots, suggesting a structural cache/burst-alignment issue rather than
random noise.

## Mode B — `xTaskRemoveFromEventList` during UART read

Triggered while `loopBus()` is reading bytes from the F1/F2 RS-485 UART
(UART2 on the AtomS3R). `HardwareSerial::read()` calls
`uart_read_bytes()` which calls `xQueueSemaphoreTake()` on the driver's
RX-byte semaphore. FreeRTOS detects that the TCB pointer it's about to
unblock isn't a valid task structure.

```
panic_abort                       esp_system/panic.c:477
esp_system_abort                  esp_system/port/esp_system_chip.c:87
__assert_func                     newlib/src/assert.c:81
xTaskRemoveFromEventList          freertos/tasks.c:3929              ← assert
xQueueSemaphoreTake               freertos/queue.c:1763
uart_read_bytes                   esp_driver_uart/src/uart.c:1674
uartReadBytes                     esp32-hal-uart.c:1393
HardwareSerial::read              HardwareSerial.cpp:548
loopBus                           samsung_controller/src/bus/bus.cpp:68
loop                              samsung_controller.ino:385
loopTask                          cores/esp32/main.cpp:82
vPortTaskWrapper                  freertos/port.c:139
```

Source log lines just before the assert:

```
[305.19s] [I] wifi-roam · jumping ...→ AP @ -41 dBm (+39 dB)
[315.26s] [W] wifi-roam · target reconnect failed; falling back to any AP
[325.16s] [W] wifi-roam · fallback also failed; STA stays down
[325.16s] assert failed: xTaskRemoveFromEventList tasks.c:3894 (pxUnblockedTCB)
```

The `wifi-roam` lines are HeatSync's roam manager logging its attempt and
failure — **these likely indicate the WiFi stack was unhappy because of
already-present corruption**, not that they caused it. The crash is in a
totally separate code path (UART2 read, on Core 1). Both Cores hitting
asserts during the same window suggests memory was mutated under both
of them.

## What this changes for the upstream issue

The first draft labelled Mode A as "outbound HTTPS handshake" and Mode B
as "WiFi roaming". Both labels are wrong — those are just nearby log
lines. The true assert sites are inbound HTTP response and UART2 read.

The **real triggers** of the underlying corruption are still unknown.
Candidates worth checking before filing upstream:

- Internal SRAM heap is healthy throughout (`largestBlock` 90-118 KB,
  no fragmentation). The corruption is specifically in **PSRAM-resident
  memory** (`0x3c1d3b9c`).
- We're meant to have `SPIRAM_TRY_ALLOCATE_WIFI_LWIP=n` keeping WiFi
  out of PSRAM, but at least one path is reaching PSRAM regardless —
  the corrupted block was clearly *allocated* into PSRAM by something.
- Likely instrumentation step before filing: `heap_caps_get_allocated_size()`
  + `heap_caps_get_info(MALLOC_CAP_SPIRAM)` snapshots periodically, to
  catch which subsystem grows PSRAM allocations between boot and the
  first crash (around uptime 145 s).
