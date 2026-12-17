# ADR-005: Settings IA — `/config/device`, `/config/energy`, `/config/integrations`
Status: accepted
Date: 2026-05-25

## Context

From v0.7.x → v0.8.x the Settings hub at `/config` evolved through
multiple drafts:

- **v0.7.x**: a single long form at `/config` with every option
  jammed into one page. Worked for installers; intimidating for
  homeowners.
- **v0.8.0**: a Settings *landing* page at `/config` that tiled to
  the legacy form (kept at `/config/general` intact) plus four
  side-pages (`/config/firmware`, `/config/sensors`, `/config/device-info`,
  plus Engineer tools). The plan-comment in `web_server.cpp` at
  that time noted a future split into seven URLs
  (`/config/device`, `/config/tariffs`, `/config/weather`,
  `/config/carbon`, `/config/ha`, `/config/mqtt`, `/config/api-token`)
  — left as TODO because the JS handlers were tightly coupled.

In v0.9.0 the user came back to the `/config/general` page and
wanted it sorted properly. The original seven-way split was
re-evaluated and rejected as over-engineered (would inflate the
landing tile count to ~10, and force more clicks for any
onboarding session that touches multiple cards).

## Decision

Three focused subpages under `/config`, grouped by **what you're
configuring** rather than by frequency of access:

### `/config/device`

The hardware and how it talks to the heat pump:

- **About** — `deviceName`, `zoneLabel`
- **Bus & sensors** — `writesEnabled`, `roomTempInject`, glycol %
- **System tuning** (collapsed `<details>`) — load-compensation PD
  controller (Kp, Kd, off-peak boost), water-law offset slider
- *(previously "Other" with re-run-wizard / update / system-info
  links — removed in v0.9, redundant with the Maintenance section
  on the landing page)*

### `/config/energy`

External signals that decide when/whether to run:

- **Tariffs** — off-peak windows (single source of truth for DHW
  schedule, heating night uplift, load-comp boost, cost display)
- **Weather** — Open-Meteo lat/lon
- **Carbon intensity (UK)** — postcode + enable toggle

Each card has its own Save button — Tariffs POSTs to `/api/config`,
Weather to `/api/weather/config`, Carbon to `/api/carbon/config`.

### `/config/integrations`

How external systems get at the data:

- **Home Assistant** — `haEnabled`, `haDiscoveryPrefix`
- **MQTT broker** — host/port/user/pass/topic prefix
- **API token** — bearer-token generate/revoke (see ADR-004)
- Links to `/config/api` for the full endpoint reference

### Legacy URL

`/config/general` → **301 redirect** to `/config/device`. Bookmarks
from v0.8.x users keep working.

### Why not the seven-way split

Each of the seven proposed pages would have had 1-2 form fields
and a Save button. Navigation overhead per onboarding step would
have been ~3 clicks (Settings → Energy bucket → Tariffs → edit →
back → Energy bucket → Weather → edit). The three-bucket grouping
keeps related cards together so a user setting up "all the energy
stuff" does it on one page.

The bucket boundaries are **functional, not by access frequency**.
We considered a frequency-based split (`/config/everyday` vs
`/config/setup`) and rejected it — it requires the user to share
our mental model of what's "everyday".

## Consequences

- **Each subpage's form POSTs *only its own fields* to `/api/config`.**
  This works because every field on `handleApiConfigPost()` is
  individually `hasArg`-gated — partial POSTs preserve untouched
  values. Critical to maintain this invariant when adding new
  config fields.
- **Adding a new config setting** picks a bucket:
  - Device identity / bus / hardware tuning → `/config/device`
  - Energy / tariff / external signal → `/config/energy`
  - HA / MQTT / API tokens → `/config/integrations`
  - If none fit, we've hit the limit of the three-bucket model
    and need to re-open this ADR.
- **Settings landing tile count** is bounded — currently 7 entries
  (3 Configuration, 2 Maintenance, 2 Engineer tools). Adding more
  buckets here is a design smell.
- **API reference page** at `/config/api` is the durable record of
  the HTTP surface. New `/api/*` endpoints should be added there
  too — it's hand-maintained, not auto-generated.
- **Demo extractor** (per CLAUDE.md) treats each subpage as a
  separate HTML blob: `config-device.html`, `config-energy.html`,
  `config-integrations.html`, `config-api.html` — all in
  `preview/extract.py`'s `PAGES` table. New subpage = add entry there.
