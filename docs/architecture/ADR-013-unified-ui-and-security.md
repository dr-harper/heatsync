# ADR-013 — Unified UI + per-device auth + multi-user model

**Status: Partially retired — cloud removed.** HeatSync Cloud was
retired, taking the cloud-facing chunks of this ADR with it: D1
(unified Preact UI shared with the cloud web app), D2 (per-device
JWT replacing the fleet ingest key), D3 (multi-user roles), D4 (rate
limits on cloud endpoints). `cloud/` has been deleted from the repo.
**D5 (TLS CA bundle) is NOT retired** — `src/security/tls_ca_bundle.cpp/h`
ships on, now serving the local weather/carbon/octopus\*/OTA HTTPS
calls instead of the cloud ingest/pairing traffic it was added for.
See CHANGELOG.md.

**Status (at the time):** substantially shipped (2026-07-05, updated same-day).

**D1 unified UI** — Preact + Vite migration, DataSource adapter
with capability flags, 6 pages ported (Dashboard, Trends,
Insights, Faults, System, Cloud/config-backup). Cloud UI live at
heatsync-cloud-prod.web.app. Bundle-embed pipeline works BUT
device-side embed is **PARKED** (task #212 — mere compilation of
`routes::embedded_ui.cpp` causes ~63 KB cold-boot heap regression;
mechanism unknown, cost fixed regardless of bundle size). Legacy
PROGMEM pages continue to serve on device.

**D2 per-device JWT** — phases 1 + 2 shipped.
- Phase 1 (cloud): HS256 signed with jwt-signing-secret in Secret
  Manager. pair-api mints on /v1/pair/complete, returns
  `{jwt, jwt_exp}`, stores jti on secrets/{deviceId}. Ingest
  service accepts Authorization: Bearer and falls back to
  X-Ingest-Key for legacy devices.
- Phase 2 (device): `security::cloud_jwt` NVS storage helper.
  pair-complete parses response for jwt, stores in NVS.
  backup_push prefers Bearer, falls back to X-Ingest-Key.
- Phase 3 (deferred): command_poller JWT + migration for legacy
  paired device (b43a45be1134).

**D3 multi-user** — Firestore rules v2 with hasDeviceAccess /
isOwner / canIssueCommands helpers. pair-api initializes
members={owner_uid: 'owner'}. Cloud device page MembersCard
(add / remove / role chips). Backward compat via owner_uid.

**D5 CA bundle** — GTS Root R1 in PROGMEM (~2 KB). All 10
`setInsecure()` call sites retired via `security::applyCaBundle()`.
Verified: cloud push cert-verifies live.

**D7 GDPR** — phase 1 shipped. GCS lifecycle rule on archives
bucket (30-day age auto-delete). Cloud UI "Your data" card +
privacy@heatgeek.com contact. Phase 2 (self-service delete
Cloud Function, tier-aware retention) deferred.

**D8 audit log** — Immutable Firestore subcollection
`devices/{id}/audit_log/{iso-ts-cmd6}` written on every command
completion. Read-visible to device members via D3 rules; write-
only via Admin SDK. Cloud device page AuditLogCard renders
recent 20 entries.

**D2 phase 3** — legacy JWT migration flow shipped.
- `/v1/pair/reissue-jwt` mints a JWT for already-paired devices
  (auth: X-Ingest-Key + X-Device-Id).
- Device command_poller calls it on tick when hasCloudJwt() is
  false; parses jwt from response, stores in NVS; retries every
  5 min on failure.
- Poll + command-complete endpoints now use `resolveDeviceAuth()`
  helper accepting either Bearer JWT or X-Ingest-Key.

**D4 rate limiting** — server-side via Firestore rules.
- Command creation rule checks `devices/{id}.last_command_at`
  is at least 5 s ago.
- Client `queueCommand` writes a batch: {create command,
  update device.last_command_at → serverTimestamp()}.
- Members-with-command-rights can update ONLY last_command_at
  (rule narrow-scopes the write).

**D6 command auth escalation** — same Firestore rules v3.
- Low-risk actions (dhw_boost, heating_boost, set_dhw_target,
  set_room_target) work with any valid token.
- High-risk (mode_change) requires auth_time within 5 minutes.
- Client failures surface as Firestore permission-denied
  errors → prompt user to re-sign-in.

**D7 phase 2 shipped** — self-service `/v1/user/delete`.
- Firebase ID token auth.
- Removes owner_uid + members[uid] from every owned device.
- Deletes users/{uid} + users/{uid}/devices/*.
- Deletes Firebase Auth record.
- 'Delete my account' button on /app/ with email-typing
  confirmation.

**Remaining follow-ups (all optional / stretch):**
- Chunk 4b — remaining ~10 legacy PROGMEM pages port to Preact
- Task #212 — device-embed heap regression root-cause hunt
- Retire X-Ingest-Key once every fielded device has cycled to a
  JWT (rev-list check for revocation)

**Ship state end of 2026-07-05:** All 8 ADR-013 decisions have a
shipping implementation. Cloud is production-ready. Device firmware
stable at 91 KB free heap; backup push, command polling, JWT
reissue paths all compiled + deployed. Cold-boot bundle-embed on
device parked pending #212 investigation.

Supersedes the implicit "two UI codebases forever" decision that
was baked in during Phase 3 chunk 1 (ADR-012 didn't call this
out).

## Context

Cloud phases 1-4 shipped fast. Rapid product loop closed: sign up
→ pair → real-time state → remote command. The user (2026-07-05,
after chunk 1 landed) called for a pause and named three concerns:

1. **UI is split into two codebases** — device (~5000 lines of
   PROGMEM HTML/CSS/JS in `src/web/routes/`) and cloud (~1500
   lines of Next.js TSX in `cloud/web/app/`) — with no shared
   code beyond hand-copied CSS design tokens. The user's
   original intent was "same UI code for both."
2. **Security corners cut** — fleet-wide shared `X-Ingest-Key`,
   `setInsecure()` on device TLS, no rate limiting, command
   polling authenticates with the same fleet secret.
3. **Multi-user model doesn't exist** — one `owner_uid` per
   device, no household members, no ownership transfer, no
   installer/Heat-Geek fleet role, no path to any of them.

None of this is broken today because there's one user and one
device. Deferred, each becomes a 30k-line-of-code refactor. So
tackle it while each side is still a weekend's worth of code.

## Decisions

### D1 — Web app is the single UI; device serves the same bundle from flash

Option B from the 2026-07-05 architecture pause discussion:

```
User's browser                           Data source
──────────────                           ───────────
LAN:                                    
  → GET http://heatsync.local/          
    ← device returns bundled HTML+JS    → JS → fetch /api/*
                                          (bearer token in localStorage)

Remote:                                 
  → GET https://heatsync-cloud-prod.web.app/
    ← Firebase Hosting returns          → JS → Firebase SDK
      same HTML+JS bundle                 (Firestore + pair-api Cloud Run)
```

**One JS bundle, two data sources.** The bundle detects its
environment at load time (`window.location.host` includes
`web.app` or `run.app` → cloud mode; otherwise LAN mode) and
instantiates the appropriate `DataSource` implementation.

**Component code has zero knowledge of LAN vs cloud** — it calls
`useDeviceState()`, `boostDhw()` etc. through the adapter. Same
React components render either way.

#### Adapter contract

```typescript
interface DataSource {
  // Auth / identity
  getCurrentUser(): Promise<User | null>;
  onAuthChange(cb: (u: User | null) => void): Unsubscribe;
  signIn(email: string, password?: string): Promise<void>;
  signOut(): Promise<void>;

  // Device state (single device on LAN, list on cloud)
  listDevices(): Promise<Device[]>;
  getDevice(id: string): Promise<Device>;
  subscribeDevice(id: string, cb: (d: Device) => void): Unsubscribe;

  // Commands
  boostDhw(deviceId: string): Promise<CommandId>;
  subscribeCommands(deviceId: string, cb: (cs: Command[]) => void): Unsubscribe;

  // Config
  getConfig(): Promise<HvacConfig>;
  updateConfig(patch: Partial<HvacConfig>): Promise<void>;
}
```

Two concrete implementations: `DeviceHttpDataSource`
(fetch to `/api/*`) and `FirestoreDataSource` (Firebase SDK).

#### Bundle embedding on device

Cloud UI compiles → static export → gzipped bundle → embedded in
device firmware via `scripts/gzip-assets.py` (same pipeline that
handles CSS/icons today). Rough sizing:

- Current Next.js static export: 240 KB First Load JS + 20 KB CSS
- Gzipped: ~80 KB
- HeatSync flash headroom today: ~800 KB (72 % of 3 MB OTA slot
  used)
- **Feasible.** ~10 % of headroom for a bundle that swallows
  ~5000 lines of C++ PROGMEM HTML.

#### Fallback for cloud-unreachable LAN access

Device serves the bundle from flash. Bundle can render EVERY
LAN-usable page (settings, state, boost, etc.) without any cloud
contact — the DataSource selector picks Device mode based on the
host it was loaded from, not runtime reachability. Cloud remains
optional for the LAN experience.

Firebase Hosting outage → only affects users on the road who
open `heatsync-cloud-prod.web.app`. LAN access via
`heatsync.local` continues to work.

#### Consequences

- **Delete ~5000 lines of `src/web/routes/*.cpp` HTML** as the
  React components replace them. `src/web/routes/*.cpp` keeps
  only `/api/*` handlers + a tiny root handler that serves
  `index.html` + the gzipped JS bundle from PROGMEM.
- **One UI to test.** Playwright / manual QA runs against one
  codebase. Screenshots + demo site work from the cloud bundle
  directly.
- **Refactor effort:** ~3-4 sessions to migrate the ~10 device
  settings pages + dashboard + trends + hot-water + heating +
  faults + system + insights to React components. Each page is
  a straight port of existing markup with the same class names
  (device design tokens travel verbatim).
- **Build step:** `cloud/web/` build output feeds into
  `scripts/gzip-assets.py`. CI verifies bundle size stays under
  200 KB gzipped.

### D2 — Per-device JWT (retire fleet-wide `X-Ingest-Key`)

Current model: every device presents the same `X-Ingest-Key`
(64 hex chars, stored in Secret Manager, baked into every
firmware). Anyone who extracts it from a device binary can:

- Poll `pair-api/v1/device/commands?device_id=X` for any device
  MAC they know (LAN-sniffable). Sees commands intended for
  that device.
- Race the device: mark commands `completed` before the device
  polls. DoS's remote control.
- Push arbitrary archives to ingest (HMAC still fails, but
  costs us a Cloud Run request per attempt).

**Replacement:** at pair time, `pair-api` mints a per-device JWT
signed by a Cloud KMS asymmetric key (ES256). Device stores the
JWT + refresh secret in NVS. Every device request to cloud sends
`Authorization: Bearer <jwt>`. Cloud validates via the public
key (no round-trip to KMS on every request).

#### JWT claims

```json
{
  "sub": "device:aabbccddeeff",
  "iss": "https://pair-api-oawbaeqioq-nw.a.run.app",
  "aud": "heatsync-cloud",
  "iat": 1783200000,
  "exp": 1794672000,
  "device_id": "aabbccddeeff",
  "owner_uid": "abc123...",
  "scope": ["archive:push", "commands:read", "commands:complete"]
}
```

- `exp` = 90 days. Devices refresh via a `/v1/device/refresh`
  endpoint that presents the old JWT + a HMAC of a fresh nonce
  signed with the identity key.
- Rotation of the signing key: new key version in KMS, both keys
  accepted for validation for 30 days, old key revoked.

#### Migration

- **Phase 1:** ship JWT minting on `pair-api`. Devices that pair
  fresh get JWT. Devices with fleet key continue working (old
  auth path still active).
- **Phase 2:** existing device (`b43a45be1134`) re-pairs via UI
  → gets JWT. Old auth path deprecated but not removed.
- **Phase 3 (60 days later):** delete fleet-key path from
  `pair-api` + `ingest`. Devices that haven't re-paired get 401,
  UI walks them through re-pairing.

Fleet ingest key stays as bootstrap during pairing itself
(there's no device credential yet at pairing) but has zero
authority once pairing completes.

### D3 — Multi-user access model with roles

Device ownership becomes a shape, not a single field.

#### Data model

```
devices/{deviceId}
  members: {
    <uid>: {role: "owner"|"member"|"installer", added_at: ts, added_by: uid},
    ...
  }
  owner_uid: string          // for existing rule / UI compat
  paired_at, firmware, ...

users/{uid}/devices/{deviceId}
  role: "owner"|"member"|"installer"
  added_at: ts
  label: string?             // user's nickname for the device

organizations/{org_id}       // Phase 6 fleet mode
  name, admin_uid, plan
  members: {<uid>: {role, added_at}}

organizations/{org_id}/devices/{deviceId}   // installer's fleet view
```

#### Role capabilities

| Capability | owner | member | installer |
|---|---|---|---|
| View device state | ✓ | ✓ | ✓ (in org) |
| Issue command (boost, mode) | ✓ | ✓ (rate-limited) | ✓ (audit-logged) |
| Change setpoints > threshold | ✓ | requires re-auth | ✓ |
| Change config (WiFi, MQTT) | ✓ | — | — |
| Add / remove members | ✓ | — | — |
| Transfer ownership | ✓ | — | — |
| Unpair device from account | ✓ | — | — |
| Delete data (GDPR) | ✓ (all) | own read history only | — |

#### Firestore rules (excerpt)

```javascript
match /devices/{deviceId} {
  // Any member can read (owner + member + installer).
  allow read: if request.auth != null &&
                 resource.data.members[request.auth.uid] != null;
  // Owner-only writes to the device doc itself.
  allow update: if request.auth != null &&
                   resource.data.members[request.auth.uid].role == "owner" &&
                   // owner_uid cannot change without transfer flow
                   request.resource.data.owner_uid == resource.data.owner_uid;
  allow delete: if false;   // Cloud Function only, via /v1/device/unpair

  match /commands/{commandId} {
    allow read: if request.auth != null &&
                   get(/databases/$(database)/documents/devices/$(deviceId))
                     .data.members[request.auth.uid] != null;
    allow create: if request.auth != null &&
                     get(/databases/$(database)/documents/devices/$(deviceId))
                       .data.members[request.auth.uid] != null &&
                     request.resource.data.state == "pending" &&
                     request.resource.data.created_by == request.auth.uid &&
                     // Rate limit: owner + member max 20 pending / day
                     rateLimitOk(deviceId, request.auth.uid);
    allow update, delete: if false;
  }
}
```

`rateLimitOk` is a custom function that queries the last 24 h
of commands by that uid. Not free (adds a Firestore read to
every command create) but bounded.

#### Ownership transfer

Two-step handshake to prevent accidental transfers:

1. Owner clicks "Transfer to <email>" in web app.
2. Backend writes `pending_transfers/{deviceId}` with `to_uid`
   and 24 h expiry.
3. Recipient sees a "You've been invited to take over
   {device.label}" card on their `/app/` page.
4. Recipient accepts → Cloud Function atomically updates
   `owner_uid`, adds recipient to `members` as owner, and
   optionally keeps or removes the previous owner as member
   (recipient chooses).
5. If recipient rejects or the 24 h expires, no change.

#### Member add flow (household member)

1. Owner clicks "Add household member" → enters their email.
2. If recipient has an account: Function adds them to
   `members` as `member` role, sends notification.
3. If not: Function creates a pending invite with 7 day
   expiry, sends magic-link sign-up email. On completion of
   sign-up, member is auto-added to the device.

### D4 — Rate limiting + Cloud Armor

Currently no rate limiting anywhere. Even without malice, a
buggy client could hammer endpoints.

#### Cloud Armor rules (all Cloud Run services)

- **Global**: 100 requests/minute per source IP, 429 on
  exceed.
- **`pair-api` /v1/pair/complete**: 5 attempts/hour per source
  IP (paired devices don't retry).
- **`ingest` /v1/archive**: 60 requests/hour per device_id
  (archives are hourly with room for retries).

#### Firestore-level rate limits

- **Command creation**: 20 pending commands per user per
  device per 24 h (enforced in rule + a Function-side check
  for defense in depth).
- **Config updates**: 100 per device per hour.

### D5 — Ship TLS CA bundle; delete `setInsecure()`

Every device → cloud TLS call currently uses
`WiFiClientSecure::setInsecure()`. Encrypts payload but LAN MITM
can substitute a fake cloud server + steal the identity key at
pair time or receive future JWTs.

**Bundle Google Trust Services R4 root** (or the specific chain
Cloud Run uses, verified via `openssl s_client`) into
`src/build/ca_bundle.h`. ~2-3 KB PEM. Replace `setInsecure()`
with `setCACert(HS_CLOUD_CA_BUNDLE)` everywhere.

Refresh policy: rebuild the bundle annually or when Google
rotates root. Ship a firmware update when we do.

### D6 — Command auth escalation for high-risk actions

Low-risk (DHW boost, backup heater toggle): standard bearer /
JWT.

High-risk (setpoint change > 2 °C from current, mode change,
config change to WiFi/MQTT): require a fresh Firebase Auth
token (`getIdToken(true)` — force refresh — within last 5
minutes).

Guards against "left phone unlocked on couch" and
"session cookie compromise" cases.

### D7 — GDPR + retention + account deletion

**Retention tiers** (encodes ADR-010 tier design):

| Tier | Archive retention | Device metadata | Account data |
|---|---|---|---|
| Free | 30 days rolling | Retained forever | Retained until deletion |
| Home (£3/mo) | Unlimited | Retained forever | Retained until deletion |
| Pro | Unlimited | Retained forever | Retained until deletion |

**Account deletion** (right to be forgotten):

- User clicks "Delete account" in `/app/account/`.
- Confirmation (typed email match).
- Cloud Function schedules delete-in-30-days job (grace period
  for accidental clicks).
- After 30 days: delete
  - `users/{uid}` doc + subcollections
  - All `devices/{id}` where `owner_uid == uid` (fresh-orphan
    devices; owner responsibility)
  - All archives in `heatsync-archives-prod/{device_id}/*` for
    those devices
  - Firebase Auth account
  - Any `pairing/*` codes still owned
- Household members lose access to those devices; devices land
  at `/config/backup` in "unpaired" state ready to re-pair.

**Data export** (right to portability): user clicks
"Export my data" → Cloud Function generates a signed URL to a
zip of their user doc + linked device docs + all archives. 7-day
URL, one-shot.

### D8 — Audit log for command execution

Every command execution writes a doc to
`devices/{id}/audit_log/{ts}` with `{action, executor_uid,
result, timestamp}`. Owner can view via `/app/device/?id=X`.
Household member sees only their own actions.

7-year retention (matches typical building service audit).

## Chunked execution plan

Substantial work. ~8-10 sessions total. Ship-order:

| # | Chunk | What | Blocks / unblocks |
|---|---|---|---|
| 1 | Cloud UI adapter + DeviceHttpDataSource | The core abstraction. Existing FirestoreDataSource + new HttpDataSource + adapter selector on load. | Blocks 2-4 |
| 2 | Port dashboard + hot-water + heating to React components | The three biggest device settings pages. Delete their PROGMEM equivalents. | Blocks 3 |
| 3 | Port remaining settings pages | Config: device, energy, home-assistant, data-sources, backup, system. Delete their PROGMEM equivalents. | Blocks 4 |
| 4 | Bundle embedding | `cloud/web/` build → gzip → `src/build/web_bundle.h` PROGMEM. Device root handler serves it. Delete legacy routes.cpp handlers. | Blocks 5+ |
| 5 | JWT auth on device + cloud | Ship JWT minting + verification. Both auth paths coexist. | Blocks 6-8 |
| 6 | Multi-user rules + roles UI | Firestore rules + UI for add/remove household members + transfer ownership. | Blocks 7 |
| 7 | Rate limiting + Cloud Armor | Configure rules. Firestore rule updates for command rate limits. | (independent) |
| 8 | CA bundle + retire setInsecure | Ship Google TLS root CA in firmware. | (independent) |
| 9 | GDPR retention + account deletion Function | Delete-in-30-days job + data export. | (independent) |
| 10 | Migration of paired device | `b43a45be1134` re-pairs, gets JWT. Verify commands still work. | Depends on 5 |

Chunks 1-4 are the biggest by scope. Chunks 5-9 are smaller
targeted changes.

## Cost impact

Adapters + one UI: reduces long-term maintenance cost. Zero
runtime cost delta.

JWT auth: minor cost. KMS asymmetric key
(`europe-west2/heatsync-jwt-keyring/device-signing-key`) costs
$0.06/month + $0.03 per 10k operations. At 100 devices ×
JWT verify per push × 24/day = 72k ops/month = $0.22/month.

Cloud Armor rules: $1.00/month per policy + $0.75/million
requests. Negligible.

Rate limiting via Firestore reads: adds ~1 read per command
create. At Home tier 20 commands/day/user, still free tier.

CA bundle: 2-3 KB firmware growth. Zero runtime cost.

GDPR retention + deletion: Cloud Function runs monthly. Free
tier.

**Total infra cost delta:** < £2/month at 10 k devices.

## Trade-offs named honestly

- **The single-UI refactor is 3-4 sessions of grunt work.** The
  temptation to keep shipping features first is real. Locking in
  the direction NOW is the right call because the cost doubles
  every month features get added to the two-UI world.
- **JWT is heavier than the fleet key.** Device needs to sign
  requests, store + refresh JWT, handle key rotation. More code,
  more failure modes, more diagnostics needed. Worth it for the
  security posture.
- **Multi-user model adds Firestore reads for every rule check.**
  Uses `get()` in rules — 2× the read cost per authenticated
  operation. At scale we materialise the check into a denormalised
  `members` map on the device doc so rules are O(1) lookup.
- **CA bundle rotation is a firmware update.** Google rotates
  roots every 5-10 years. Manageable. Alternative would be
  bundling several roots so we survive a rotation with 1 more
  firmware cycle.
- **Migration of the existing device** requires re-pairing. Not
  destructive but a step. Well within tolerable friction for a
  solo dev's own device.

## What this ADR does NOT decide

- ~~**Framework choice for the shared UI.**~~ Decided 2026-07-05
  via workflow `wjueg8fuc` — see the framework decision block
  below.
- **Sub-60s command latency.** Server-Sent Events / WebSocket
  from device → cloud. Deferred to Phase 4.2 as its own ADR.
- **Fleet mode / installer UX** (Phase 6). Roles and data model
  make it possible; UI + billing land later.
- **Language/framework for the Cloud Functions.** Currently
  TypeScript + Firebase Admin. Fine, no change proposed.
- **Analytics / observability strategy.** Cloud Logging + a few
  custom metrics is enough for now. Big observability decisions
  belong in a separate ADR when we have paying users.

## Framework decision — Preact + preact/compat + Vite

**Decided 2026-07-05 via Fable workflow `wjueg8fuc` after
measuring the existing Next.js build at 368 KB gzipped.**

### The measurement

Bundle breakdown of the current Next.js 15 static export:

| Chunk | Content | KB gz |
|---|---|---|
| React 19 + Next.js runtime | framework + App Router client + main | ~197 |
| Firebase 11 SDK | Firestore + Auth + App/logger | ~131 |
| Unconditional polyfills | | ~40 |
| App code | 5 pages, ~864 lines | ~13 |
| **Total** | | **~368 KB gz** |

React + Next.js + polyfills alone is **237 KB gz — over the
200 KB device gate before a single line of dashboard code**.
Stripping Firebase (36 % of the bundle) removes the smaller
problem; the framework tax dominates.

### The choice

**Preact 10 + preact/compat + Vite + preact-router.**

- **preact/compat** is a drop-in alias — existing TSX files that
  import `react`, `react-dom`, `react/jsx-runtime` build against
  Preact at ~5 KB runtime instead of React's ~45 KB. The 1500
  lines of TSX under `cloud/web/app/` port near-mechanically.
- **Vite** replaces Next.js's build pipeline. Faster dev server,
  simpler config, no App Router → no `use client` boilerplate,
  no unconditional polyfills. Standard SPA static export.
- **preact-router** for client-side routing. Straight replacement
  for `next/link` + `useRouter`.

### Expected bundle sizes

| Build target | Framework + routing | Firebase | App code | **Total gz** |
|---|---|---|---|---|
| Cloud (`heatsync-cloud-prod.web.app`) | ~10 KB | ~131 KB (lazy-import after auth) | ~15 KB | **~155 KB** |
| Cloud (initial route, pre-auth) | ~10 KB | ~10 KB (App only) | ~10 KB | **~30 KB** |
| Device (embedded in firmware) | ~10 KB | 0 (excluded) | ~35 KB (~2000 lines of ported dashboard) | **~55 KB** |

Device fits ADR-013's 200 KB gate 3.6× over. Cloud drops 58 %
from today's 368 KB. **Both wins come from replacing React +
Next.js runtime, not from Firebase code splitting** — though
we do that too (highest-leverage single change available under
any bundler).

### Non-obvious warnings

Every project surveyed (EMS-ESP32, ESPHome, WLED) converged on
this exact stack — Preact-compat + Vite + versioned single
bundle served from the same flash slot the firmware lives in.
Solo dev + boring choice + community consensus = safe bet.

But the workflow made three warnings worth quoting:

1. **The real cost of "shared UI" is not build config — it's the
   port of `dashboard.cpp`.** 1974 lines of vanilla JS: 12
   staggered poll loops, `HSHIST00` binary decoder, hand-rolled
   SVG dial arcs, 8-second optimistic-hold state per control.
   Each `isUserEditing()` guard needs individual re-verification
   at live 2 s cadence. Framework choice is worth less than the
   port cost.

2. **The pipeline inversion is a same-PR event.** Compiled bundle
   INTO firmware breaks `preview/extract.py` (which parses PROGMEM
   literals), `scripts/check-demo-coverage.py` (which enforces
   every `GET /api/*` has a demo stub), and the
   "PROGMEM-only HTML" rule in CLAUDE.md. Chunk 4 must rework
   all three in the same PR that lands the bundle-embed step;
   partial migrations will leave CI red.

3. **Cloud and device will never feel identical.** Cloud has no
   `/api/live` 2 s polling, no `HSHIST00` history endpoint — data
   arrives at Firestore command-queue latency (~5 s + push, not
   local 2 s poll). The `DataSource` interface needs explicit
   capability flags (`supportsLive`, `supportsHistory`,
   `supportsOptimistic`) so shared components render honestly at
   each transport rather than lying about liveness. Do not
   pretend the two transports are equivalent — the adapter must
   surface the degradation, not hide it.

### Migration sequence (chunks 1-4 concrete)

Reverse-plan from "features shipping again":

- **Chunk 1 (this session, ~4 h)**: Preact/compat spike. New
  `cloud/web/` Vite scaffold alongside the existing Next.js. Get
  landing page rendering identically with `alias react →
  preact/compat`. Verify magic-link auth still round-trips (this
  is the single riskiest cloud change — `firebase.json` SPA
  rewrites must preserve `oobCode` + query strings).
- **Chunk 2 (~10 h)**: Port the remaining pages
  (`/signin/`, `/app/`, `/app/pair/`, `/app/device/`) into the
  Vite build. Lazy-import `firebase/firestore` via dynamic
  `import()` post-auth. Delete the Next.js scaffold. Cloud goes
  live on the Preact bundle.
- **Chunk 3 (~10 h)**: DataSource adapter — extract Firestore
  code into `FirestoreDataSource`, write `DeviceHttpDataSource`
  (polls `/api/live`, targets 2 s cadence). Both implement a
  typed interface with capability flags. Existing pages
  refactored to use the adapter.
- **Chunk 4 (~15 h)**: The device port. Component-by-component,
  starting with read-only status cards. Build the
  bundle-embedding step (Vite output → gzip → PROGMEM header).
  Rewrite `preview/extract.py` to read the built bundle instead
  of parsing PROGMEM literals. Rewrite `check-demo-coverage.py`
  to consult the DataSource fake table. Retire the "all UI in
  PROGMEM" CLAUDE.md rule in the same PR.

Between chunks 2 and 3, cloud is already shipped on the new
stack; feature work can resume there. Device port proceeds
behind the ongoing cloud-side improvements.

## Related

- ADR-010 — cloud direction (parent)
- ADR-011 — phase 2 topology
- ADR-012 — phase 3 topology (superseded on multi-user)
- Fable workflow `wjueg8fuc` — bundle measurement + framework
  decision analysis
- `cloud/web/` — the single UI codebase this ADR anoints
- `src/web/routes/` — being demoted to /api/* handlers only
