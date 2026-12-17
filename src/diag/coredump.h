#ifndef DIAG_COREDUMP_H
#define DIAG_COREDUMP_H

#include <Arduino.h>

// Coredump support. When the device panics — TWDT trip, brownout,
// stack overflow, mbedTLS assert, or any unhandled crash — ESP-IDF's
// coredump component writes a full ELF backtrace of the panicking
// task to a dedicated flash partition (see partitions.csv). The dump
// survives the reset that follows the panic and is readable on the
// next boot.
//
// Why this matters: with watchdog + boot reset reason + stack
// snapshot we know "the device crashed", "what kind of crash", and
// "were any stacks tight" — but not WHICH FUNCTION was running.
// The coredump fills that qualitative gap. Decoded with
// `scripts/decode-coredump.sh` (which calls espcoredump.py against
// the matching .elf) it gives a gdb-quality backtrace:
//
//   #0  carbon::performFetch ()        at carbon.cpp:142
//   #1  carbonHandleFetchJob ()        at carbon.cpp:374
//   #2  workerTaskFn (void *)          at https_worker.cpp:88
//
// — exactly the post-mortem an agent or human needs to fix the bug
// in one round-trip.
//
// API:
//   - coredumpHasDump()       — true if the partition holds a
//                                 valid (CRC-checked) dump.
//   - coredumpDumpSize()      — bytes if a dump is present, 0 if not.
//   - coredumpRead()          — copy the dump into a caller buffer.
//                                 Returns bytes read (0 on failure).
//   - coredumpErase()         — clear the partition after a successful
//                                 read.
//
// The web layer (web_server.cpp) wraps these into:
//   GET  /api/coredump/info   → JSON {hasDump, size, fwVersion}
//   GET  /api/coredump        → binary dump (Content-Disposition
//                                 filename includes fwVersion)
//   POST /api/coredump/erase  → clear the partition

bool     coredumpHasDump();
uint32_t coredumpDumpSize();   // bytes; 0 if no dump

// Read the dump into `buf`. `bufSize` is the buffer capacity; the
// dump's actual size is returned (or 0 on failure). Caller is
// responsible for ensuring `buf` is large enough — pre-allocate via
// `coredumpDumpSize()`.
//
// IMPORTANT: needs a contiguous buffer of `coredumpDumpSize()` bytes,
// which on a fragmented heap (precisely when we want the dump) may not
// be allocatable. Prefer `coredumpReadChunk()` from web/transport code
// — it reads partial slices into a small stack buffer and never asks
// the allocator for a big block.
size_t   coredumpRead(uint8_t *buf, size_t bufSize);

// Read `len` bytes starting at `offset` within the dump. Returns the
// number of bytes actually copied (0 on failure or if offset >= dumpSize).
// Caller streams the dump 1-4 KB at a time without ever needing a
// big contiguous heap allocation. Used by handleApiCoredumpGet so we
// can serve the dump even when the heap is the very thing that just
// crashed us.
size_t   coredumpReadChunk(uint8_t *buf, size_t offset, size_t len);

// Erase the partition. After this returns, coredumpHasDump() == false
// on the next call. Returns true on success.
bool     coredumpErase();

// Called once at boot to log the dump's presence to the event ring.
// If a dump exists, emits EVT_W "coredump · present (N bytes)" so
// the operator (or agent) can pull it before next crash overwrites.
void     coredumpLogPresenceAtBoot();

#endif // DIAG_COREDUMP_H
