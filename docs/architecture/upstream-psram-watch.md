# Upstream PSRAM watcher

**Retired (2026-11-08) — the premise this watches for already
happened, just not upstream.** This doc and its weekly schedule exist
to catch an *upstream* fix to one of the three root causes listed
below. None of the three was actually the bug — phase 3b was resolved
in-house on 2026-06-13/16 (status LED corrupting the PSRAM cache, not
a WiFi/cache interaction at all; see
[ADR-008's "2026-06-16, fourth pass" status block](ADR-008-atoms3r-migration.md#status-update-2026-06-16-fourth-pass--phase-3b-actually-resolved-this-adr-just-never-caught-up)).
The six signals below are not wrong to watch — any of them landing
would still be nice-to-have (drop the custom lib rebuild, claw back
the ~50 KB SRAM cache-geometry tax) — but nothing is *blocked* on them
any more, so a weekly push notification implying otherwise is now
misleading. **This PR does not and cannot disable the actual running
schedule** (that's a separate `/cron`/`CronDelete` action in whatever
session created it — see "Disabling the watcher" below); flagging it
here so the owner can run that themselves if they want the
notifications to stop.

A weekly cloud-scheduled check for upstream activity that would let us
re-open ADR-008 phase 3b (OPI PSRAM on the AtomS3R). Run via the
`/schedule` skill, results delivered via `PushNotification`. The
schedule is silent when nothing has moved — notifications only fire
on real signal.

## Why we're watching

ADR-008 phase 3b concluded that OPI PSRAM is unviable on the current
Arduino-ESP32 + IDF combo for our codebase. The block has three
distinct root causes (any one of which forks the path back open if
fixed upstream):

1. **WiFi+BT coexistence** allocations corrupt PSRAM heap when
   `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y` — verified twice.
2. **Atomic operations (`s32c1i`) hang** when spinlock state is in
   PSRAM-backed heap — verified row-6 test 2026-06-05.
3. **Cache-line geometry** for OPI requires `DATA_CACHE_LINE_64B`,
   which costs ~50 KB SRAM via the bundled cache-size bumps in
   PR #350 (PR #374 reverted them for no-PSRAM users).

A fix to ANY of these reopens the phase. The signals below cover all
three independently.

## Signals to check (baseline as of 2026-06-05)

| # | Signal | Query | Baseline value |
|---|---|---|---|
| 1 | Latest `arduino-esp32` release | `gh release list --repo espressif/arduino-esp32 --limit 1 --json tagName,publishedAt --jq '.[0]'` | `3.3.9` published `2026-06-04T11:34:28Z` |
| 2 | Most recent `esp-idf` release | `gh release list --repo espressif/esp-idf --limit 1 --json tagName,publishedAt --jq '.[0]'` | `v5.2.7` published `2026-05-19T11:17:54Z` (the per-branch maintenance cadence means "latest" isn't always the highest version — track by publishedAt) |
| 3 | `arduino-esp32` issue #12480 state | `gh issue view 12480 --repo espressif/arduino-esp32 --json state,comments --jq '{state, n: (.comments | length)}'` | `state=CLOSED`, comments=1 |
| 4 | `esp-idf` issue #13906 state | `gh issue view 13906 --repo espressif/esp-idf --json state,comments --jq '{state, n: (.comments | length)}'` | `state=CLOSED`, comments=9 |
| 5 | Lib-builder defconfig HEAD SHA | `gh api 'repos/espressif/esp32-arduino-lib-builder/commits?path=configs/defconfig.esp32s3&per_page=1' --jq '.[0].sha[0:8]'` | `43a8f6df` (the 2026-06-02 `=n` override commit) |
| 6 | NimBLE-Arduino latest release | `gh release list --repo h2zero/NimBLE-Arduino --limit 1 --json tagName,publishedAt --jq '.[0]'` | `2.5.0` published `2026-04-02T00:28:58Z` |

(Why NimBLE too: a tagged release with the master-branch task-notification
fix would let us drop the master-pin from `scripts/install-nimble-master.sh`,
unrelated to PSRAM but worth catching in the same sweep.)

## What counts as "movement worth notifying"

Notify on **any** of:

- Signal 1 (arduino-esp32 release) has a new tag — release notes may
  mention OPI PSRAM, cache changes, or coex fixes; worth a manual scan.
- Signal 2 (esp-idf release) has a new tag — major IDF bumps occasionally
  carry coex / WiFi-buffer-management fixes.
- Signal 3 (arduino-esp32 #12480) state changes from CLOSED to anything
  else, OR new comments appear (was 1 at baseline; any growth is signal).
- Signal 4 (esp-idf #13906) same logic — was CLOSED with 9 comments.
- Signal 5 (lib-builder defconfig SHA) changes — defconfig edits are
  the leading indicator of upstream PSRAM/cache work.
- Signal 6 (NimBLE release) has a new tag past `2.5.0`.

**Do not notify** for:
- "Latest comment is unchanged"
- Counts of unrelated repo activity (e.g. arduino-esp32 has hundreds
  of issues moving each week; we only care about the specific tickets
  listed above).

## Notification format

A single line, suitable for a phone push. Lead with what changed. Examples:

- `arduino-esp32 3.4.0 just released — release notes mention OPI PSRAM. Worth re-testing ADR-008 phase 3b.`
- `esp-idf #13906 was reopened with new comments. Read thread before re-testing.`
- `lib-builder defconfig.esp32s3 changed — commit 1234abcd "Bump cache line size for OPI". Worth a custom-build re-test.`
- `NimBLE-Arduino 2.5.1 released. Could drop the master-pin in install-nimble-master.sh.`

If multiple signals moved in one check, send ONE push that combines them, not several.

## When a notification fires — what to do

1. Read the release notes / issue thread / commit diff that triggered it.
2. If it looks like a real OPI PSRAM fix (or a hint thereof):
   - Re-run `scripts/build-custom-libs.sh` against the new upstream
     and re-test the row-6 config (see ADR-008 phase 3b experiments).
   - If it works → reopen phase 6 (PSRAM-resident rings).
3. After action — or if it turns out to be a false alarm — update the
   baseline values in this doc to the new state, and the schedule will
   resume silent watching from the new baseline.

## Disabling the watcher

```
/cron list                      # find the job ID
/cron delete <job-id>           # stop it
```

Or `CronDelete` directly from a Claude session.

## Implementation note

This file *is* the schedule's source of truth. The cloud-scheduled
Claude reads it each Monday, compares the queries' current values
against the baseline above, and notifies on diff. No external state
file — the baseline lives inline so it's auditable in git history.

When you update a baseline (e.g. after acknowledging a notification),
the next schedule run uses that new baseline. The git commit message
becomes the audit trail of "what we last knew."
