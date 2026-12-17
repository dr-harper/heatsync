# ADR-012 — Cloud phase 3: Firebase Auth, pairing flow, web app skeleton

**Status: Retired — cloud removed.** HeatSync Cloud was retired; the
Firebase Auth / pairing / web app infra this ADR describes has been
torn down and `cloud/` deleted from the repo. Kept as historical
record of the decision, not as live guidance. See CHANGELOG.md.

**Status (at the time):** in-progress (2026-07-05) — chunks 1-7 done. Superseded
on the multi-user + auth model by [ADR-013](ADR-013-unified-ui-and-security.md).
The single-owner design here (`owner_uid` + fleet ingest key)
persists in code until ADR-013 chunk 5 (JWT + roles) lands.
Extends ADR-010 (cloud direction) and ADR-011 (phase 2 topology).
Executes on `mikeylharper@gmail.com` GCP project
`heatsync-cloud-prod`, europe-west2.

## Context

Phase 2 shipped a working end-to-end backup pipeline:
device → ingest → GCS + Firestore. But it has a critical UX gap:
**the person who owns HeatSync Cloud is `mikeylharper@gmail.com`,
not the device's owner.** For anyone else to use it, they'd need
to manually seed their device's HMAC key into Firestore via the
CLI script.

That's fine for one-user validation, not for a product. Phase 3
delivers real user accounts, device pairing, and a web app
skeleton — the substrate every phase 4+ report renderer will
build on.

## Decisions

### D1 — Firebase Auth as the identity provider

Consumer sign-in: Google + email/password + magic-link at MVP.
Apple Sign-In when a mobile app arrives (not phase 3). All flow
through Firebase Auth (`identitytoolkit.googleapis.com` — already
enabled in phase 2 chunk 1).

Custom claims carry:
- `tier`: `free` | `home` | `pro`   (defaults to `free`)
- `role`: `user` | `installer`      (installer unlocks fleet view in phase 6)

Claims updated by a Cloud Function on Stripe webhook (phase 5).
For phase 3 everyone is `free` / `user`.

**Not building** in phase 3: Apple Sign-In, phone auth, multi-tenant
orgs. Those are phase 6 (pro / fleet mode).

### D2 — Device auth: HMAC continues, plus scoped Firebase custom tokens

The device's identity key stays the source of truth for archive
signing. **Nothing changes on the push path.** What phase 3 adds is
a way for the device to also read its own Firestore state directly
via a scoped Firebase custom token minted during pairing.

Why: on-device UI wants to show "connected to cloud" indicators,
current tier, and (later) push results without polling through
the ingest service. Firestore SDK on-device is a large add though
— the initial phase 3 build will use HTTPS polling to a small
`GET /v1/device/status` endpoint instead. Custom tokens land in
phase 4 alongside the report renderer.

### D3 — Pairing flow: 6-digit code + expiring nonce

The UX:

```
User's browser (app.heatsync.io)                   Device (/config/backup)
──────────────────────────────                     ────────────────────────
1. Sign in with Google.                            
2. Click "Add device".                             
3. Server generates 6-digit code                   
   (e.g. "482-193"), stores it in                 
   Firestore pairing/{code} with:                 
     - user_id                                     
     - expires_at (30 min)                         
     - used: false                                 
4. Show code to user.                              
                                                   5. User opens /config/backup.
                                                   6. Clicks "Pair with cloud".
                                                   7. Enters 6-digit code.
                                                   8. Device POSTs to
                                                      ingest.heatsync.io/v1/pair
                                                      {code, device_id, key_hex}
                                                      with X-Ingest-Key header.
9. Cloud Function verifies:                        
   - code exists, not expired, not used            
   - X-Ingest-Key valid                            
10. Writes devices/{device_id} with:               
    - owner_uid                                    
    - identity_key_hex                             
    - paired_at                                    
    - seeded_by: "pairing"                         
11. Marks pairing/{code}.used = true.              
12. Returns 200 to device.                         
                                                   13. Device stores "paired to
                                                       cloud" flag in NVS.
                                                   14. Shows success.
14. Web app real-time-listens                      
   users/{uid}/devices/{device_id}                 
   → shows the newly-paired                        
   device in the list.                             
```

Why not QR? Adds a webcam-or-camera-scan flow that phones handle
badly on desktop. 6-digit code works everywhere.

Why not the device generating the code? Device has no display in
the current AtomS3R installed base. When the ceiling-mounted P4
Tt-Box arrives with a bigger screen, QR-on-device could replace
the code-typing step.

### D4 — Data model in Firestore

```
users/{uid}
  displayName: string
  email: string
  tier: string ("free" | "home" | "pro")
  createdAt: timestamp
  stripeCustomerId: string?   (populated in phase 5)

users/{uid}/devices/{device_id}   (subcollection — flat pointers)
  addedAt: timestamp
  label: string?   (user's nickname for the device)

devices/{device_id}   (canonical record — cross-user lookups)
  owner_uid: string
  identity_key_hex: string    (only accessible via server SDK)
  paired_at: timestamp
  seeded_by: string ("pairing" | "seed-cloud-device.sh")
  firmware_version: string
  last_seen: timestamp
  last_archive_url: string
  cumulative_records: number
  cumulative_archives: number
  hardware: {board, outdoor_model_code}

pairing/{code}   (ephemeral)
  user_id: string
  expires_at: timestamp   (30 min from creation)
  used: boolean
  created_at: timestamp

organizations/{org_id}   (phase 6, not built)
```

Two collections for devices — `devices/{id}` is the canonical
record (used by ingest for HMAC lookup); `users/{uid}/devices/{id}`
is a flat pointer used by the web app's realtime listeners so
the UI can render "your devices" without a query on the whole
`devices/` collection.

### D5 — Firestore security rules

```javascript
rules_version = '2';
service cloud.firestore {
  match /databases/{database}/documents {
    // Users can read/write only their own user doc.
    match /users/{uid} {
      allow read, write: if request.auth.uid == uid;
      // Device pointers — user can see their own devices.
      match /devices/{device_id} {
        allow read, write: if request.auth.uid == uid;
      }
    }

    // Devices canonical — user reads own, cloud services write.
    // identity_key_hex is stripped from client reads via a
    // subcollection or a separate `secrets/{device_id}` doc.
    match /devices/{device_id} {
      allow read: if request.auth.uid == resource.data.owner_uid;
      allow write: if false;   // only server-side Admin SDK writes
    }

    // Pairing codes — pairing Function writes; client reads own.
    match /pairing/{code} {
      allow read: if request.auth != null &&
                     resource.data.user_id == request.auth.uid;
      allow write: if false;   // only Function creates via Admin SDK
    }
  }
}
```

Plus a separate `secrets/{device_id}` doc (server-only) that holds
the `identity_key_hex`, so client reads of `devices/{id}` never
leak the HMAC key.

### D6 — Web app: Next.js on Firebase Hosting

Static-first with client-side Firebase SDK. Pages:

- `/` (marketing / logged-out landing)
- `/signin`
- `/app` (logged-in home — "your devices" list, add device button)
- `/app/pair` (shows generated 6-digit code, awaits pairing)
- `/app/devices/{id}` (device detail — status, last push, recent archives)
- `/app/account` (tier, billing — phase 5 fills in)

Design language: reuse HeatSync's on-device design tokens (they
map cleanly). Dark mode default, matches the device UI.

Not Next.js Server Components / SSR to start — pure client-side
Firebase SDK against Firestore realtime listeners. Simpler
mental model, cheaper hosting.

Domain: `app.heatsync.io` if you want to buy it. `heatsync-cloud-prod`
Firebase Hosting default domain works for MVP.

### D7 — Pairing endpoint: new Cloud Run service or Cloud Function?

**Cloud Function.** Small, event-shaped, deployed independently
from the ingest service. Written in Python or TypeScript
(TypeScript matches the web app, easier full-stack story).

Endpoints:
- `POST /v1/pair/create-code` (auth: Firebase ID token)
  → returns `{code, expires_at}`, writes `pairing/{code}`
- `POST /v1/pair/complete` (auth: X-Ingest-Key + device HMAC)
  → verifies code + X-Ingest-Key + creates `devices/{id}` +
    seeds `users/{uid}/devices/{id}` + returns 200

Ingest service (`cloud/ingest/main.py`) stays UNCHANGED. Pairing is
its own thing.

## Phase 3 chunk breakdown

| # | Chunk                                              | Deliverable                                              |
|---|----------------------------------------------------|----------------------------------------------------------|
| 1 | Firebase project + Auth + Hosting init             | Sign-in with Google works on the Hosting default domain. |
| 2 | Firestore security rules v1                        | Deployed, users can only see their own docs.             |
| 3 | Web app skeleton (Next.js + Firebase SDK)          | /signin + /app renders empty state.                      |
| 4 | Pairing Cloud Function + endpoints                 | Two endpoints work with curl.                            |
| 5 | Device-side pair endpoint at /config/backup        | UI: enter 6-digit code → POST to /v1/pair/complete.      |
| 6 | Web app /app/pair flow                             | Code shown, real-time listener detects pairing success.  |
| 7 | Web app /app + /app/devices/{id}                   | Live device state visible on the web.                    |
| 8 | End-to-end: fresh device pairs to fresh account    | New user account + new device pairs in <2 min.           |

~5-6 weekends of work total. Chunks 1-3 are ~2 weekends; chunks
4-6 are ~2 weekends; chunks 7-8 are the polish.

## Cost posture (phase 3)

Adds only marginal cost to phase 2's £0.

| Service                        | Usage                              | Cost                          |
|--------------------------------|------------------------------------|-------------------------------|
| Firebase Auth                  | ~10 MAU during dev                 | Free (50k included)           |
| Firestore                      | +pairing writes (~30/day dev)      | Free                          |
| Cloud Functions (pairing)      | ~10 invocations/day dev            | Free                          |
| Firebase Hosting               | ~100 MB egress dev                 | Free (10 GB included)         |
| Cloud Build (web app builds)   | ~20 builds/mo during dev           | ~£0.30                        |
| **Total**                      |                                    | **~£1 for phase 3**            |

At 10 k users (aspirational): still well within Firestore + Auth
free tiers; Cloud Functions likely ~£10/mo; Hosting ~£1/mo.

## Risks + mitigations

1. **Firebase Auth tier granularity is coarse.** Custom claims
   propagate slowly (~1 h) after Stripe webhook fires. Mitigation:
   force token refresh from web app on billing state change.
2. **Firestore security rules can be locked wrong.** Mitigation:
   deploy rules with `firebase deploy --only firestore:rules`,
   test with `@firebase/rules-unit-testing` before production.
3. **Pairing codes vulnerable to brute-force.** 1M codes / 30 min
   window / 5-try lockout per IP is fine at MVP scale; add rate
   limiting via Cloud Armor if abuse surfaces.
4. **Device-side pairing UI needs care.** Users will fat-finger
   codes; must accept `482-193`, `482193`, `482 193` interchangeably.
5. **Web app + on-device UI drift.** Same design tokens help, but
   maintaining two UIs on one product doubles UX debt. Accept for
   phase 3; consolidate in phase 5 if the pattern doesn't scale.

## Consequences

- Firebase Auth becomes a hard dependency for the web experience.
  On-device UI stays independent — the device works fully without
  ever contacting the cloud.
- Users can transfer device ownership by re-pairing (old
  `devices/{id}.owner_uid` gets overwritten). Design choice: keep
  it easy; audit trail lives in a separate `pairing_history/`
  collection.
- The Ingest service and Pairing Function stay separate — smaller
  blast radius per deploy.
- ADR-011's "single-project MVP" posture holds. No dev project
  needed until phase 4 (report renderer benefits from a staging
  env for schema iteration).

## Not in phase 3

- Payment / Stripe integration → phase 5
- Yearly summary report renderer → phase 4
- Fleet mode / installer view → phase 6
- Cohort benchmarks / anomaly detection → phase 4+
- Mobile apps → post-1.0

## Related

- `ADR-010-cloud-direction.md` — parent direction
- `ADR-011-cloud-phase-2.md` — phase 2 topology + status
- `cloud/README.md` — repo layout that phase 3 fills out
- `cloud/functions/` — currently empty; phase 3 chunk 4 lands here
- `cloud/web/` — currently empty; phase 3 chunk 3 lands here
