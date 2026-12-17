# ADR-011 — Cloud phase 2: ingest MVP topology

**Status: Retired — cloud removed.** HeatSync Cloud was retired; the
GCP infra (Cloud Run ingest, Terraform state, GCS) this ADR describes
has been torn down and `cloud/` deleted from the repo. Kept as
historical record of the decision, not as live guidance. See
CHANGELOG.md.

**Status (at the time):** in-progress (2026-07-04). Extends ADR-010 with the concrete
decisions for the phase 2 build. Chunk 1 + 2 executed 2026-07-04 —
see the 2026-07-04 status block at the end of this ADR.

## Context

ADR-010 committed to Google Cloud + Firebase, `europe-west2`, same-repo,
freemium tiers. It left the phase-2 execution shape open. This ADR
locks in the six decisions that gate provisioning.

## Decisions

### D1 — Two GCP projects: `heatsync-cloud-prod` + `heatsync-cloud-dev`

Separate GCP projects for prod vs dev, not two Terraform environments
in one project. Reasons:

- Cheaper mental model — accidental resource changes in dev can't
  touch prod telemetry.
- Cleaner IAM boundary — a dev service account can't accidentally
  hold prod-scoped roles.
- No risk of the dev cloud DoS'ing prod (rate-limit fights on the
  same project quota).
- Both stay well within Cloud Run + Firestore + GCS + BigQuery free
  tiers at phase 2 traffic (~£0/month, one device, hourly push).

**Consequence:** Terraform state lives in two GCS buckets (one per
project); env-specific config lives in `cloud/infra/envs/{prod,dev}/`.

### D2 — Region `europe-west2` for Firestore + GCS + Cloud Run

London region for every service. GDPR-adequate for UK/EU users;
Firestore region choice is immutable, so the decision is load-bearing
from day one. Alternatives (`eur3` multi-region, `europe-west1`
Belgium) considered in ADR-010 and rejected for MVP.

**Consequence:** Cloud Run URLs will look like
`https://ingest-<hash>-<projectid>.europe-west2.run.app`.

### D3 — Static shared `X-Ingest-Key` header + per-payload HMAC (belt and braces)

Two layers of authentication on the ingest endpoint:

**Layer 1 — transport auth.** Static `X-Ingest-Key` header shared
by every device. Value lives in Google Secret Manager and is read
by Cloud Run at cold start; devices get the same value at
provision time (baked into a header file the same way
`~/.heatsync-token` is baked today by `scripts/gen-api-token-secret.sh`).

Rotation cadence: annual (or immediately if leaked). Rotation costs
one Secret Manager overwrite + one firmware rebuild + reflash.

**Layer 2 — payload auth.** HMAC-SHA256 over the archive body,
keyed by the device's identity key
(`src/security/device_identity.h`, minted at first provision).
The ingest service verifies this against the device's stored key
in Firestore. Failure → 403; the device is impersonating.

Why both:
- `X-Ingest-Key` alone is not enough — anyone with a leaked device
  binary can spoof any archive.
- HMAC alone is not enough — someone can hammer the endpoint with
  garbage payloads and force us to do an HMAC comparison per
  request (expensive; DoS vector).
- Both together: Cloud Armor + Cloud Run's own quota drop
  ingest-key-less requests cheaply, and the HMAC keeps identity
  honest.

### D4 — Runtime: Python + FastAPI on Cloud Run

Python 3.12 in a Cloud Run container, FastAPI + `uvicorn`.

Cold start ~150ms which is irrelevant at hourly push cadence
(Cloud Run keeps a warm instance while under any traffic; a
single device pushing hourly is enough to keep the instance
warm most of the time; if it goes cold, one 150ms miss doesn't
affect the device — it's async in the background push tick).

Python is preferred over Node / Go for the same reasons in
ADR-010: BigQuery client + pandas + jsonschema are best-in-class
in Python; the report renderer + billing webhook that come in
later phases benefit from the same stack; the web app in phase 3+
can be JS/TS regardless.

**Consequence:** `cloud/ingest/{main.py,requirements.txt,Dockerfile}`
is the phase 2 target. `uvicorn` in the container listens on
`$PORT` (Cloud Run injects).

### D5 — GCS archive layout: deterministic hourly filenames

Path per archive:

```
gs://heatsync-archives-{env}/{device_id}/{yyyy}-{mm}/{dd}-{hh}.jsonl.gz
```

Where `device_id` is the WiFi MAC in lowercase hex (12 chars) and
the timestamp is derived from the envelope's `window_end` in UTC.

**Why deterministic?** Retries after a transient failure just
overwrite — no dedup logic needed. GCS last-write-wins semantics
handle re-pushes. If a device pushes the same window twice with
different HMACs (bug or malicious replay), the later HMAC wins;
downstream cloud logic detects drift because `record_count` won't
match previously-seen values.

**Why hourly rather than by-record?** Aligns with the phase 4
push cadence. Smaller batches would flood Firestore metadata
writes and make BigQuery partitioning less efficient.

**Bucket lifecycle** (managed by Terraform):

- Standard storage for 30 days (recent, actively queried).
- Nearline for 30 days–1 year (accessible but pay per read).
- Coldline for 1+ years (archive tier, rare access).

**Consequence:** BigQuery external table partitioning on
`_FILE_NAME` regex or on a `date_key` column derived from the
path pattern. Table DDL lands in phase 3+.

### D6 — Terraform state in GCS with chicken-and-egg bootstrap

Terraform state lives in a dedicated GCS bucket per project:

```
gs://heatsync-tfstate-prod/  # prod state
gs://heatsync-tfstate-dev/   # dev state
```

Bootstrap sequence (once per project):

1. Local `terraform.tfstate` in `cloud/infra/bootstrap/`. This
   module creates only the state bucket (versioning + lifecycle
   enabled).
2. `terraform init` there, `terraform apply` there. State
   bucket exists.
3. Env modules (`cloud/infra/envs/{prod,dev}/`) declare their
   backend as GCS pointing at the state bucket.
4. `terraform init` in the env module creates a new empty
   remote state; from then on, all state is in GCS.
5. The bootstrap state file itself (`cloud/infra/bootstrap/
   terraform.tfstate`) is gitignored but kept locally as an
   escape hatch; if the state bucket is ever accidentally
   deleted, the bootstrap can recreate it.

**Consequence:** first-time setup has two extra commands
(`terraform init && terraform apply` in bootstrap) before the
env module can init. Documented in `cloud/infra/README.md`.

## Phase 2 chunk breakdown

Documented for reference; execution happens across ~5 sessions.

| # | Chunk                                       | Deliverable                                              |
|---|---------------------------------------------|----------------------------------------------------------|
| 1 | GCP projects + billing + APIs (both envs)   | Two projects exist, billing alerts at £10/month.        |
| 2 | Terraform state buckets + bootstrap module  | `terraform apply` on bootstrap works; state in GCS.     |
| 3 | Env module: Firestore + archive bucket + IAM + Cloud Run stub | Empty Cloud Run responds 200 on health probe. |
| 4 | Ingest service — real Python + FastAPI code | Verifies HMAC, writes to GCS, updates Firestore.        |
| 5 | Device-side `POST /api/backup/push`         | Reads NVS config; POSTs to configured URL.              |
| 6 | Device `/config/backup` UI                  | Two-field form + "Test push now".                       |
| 7 | Key-seeding CLI script                      | Reads device key via authed endpoint; writes to Firestore. |
| 8 | End-to-end test                             | Live device pushes; archive lands in GCS.               |

## Risks + mitigations (unchanged from planning discussion)

1. **HMAC drift device ↔ cloud.** Golden-file test:
   `shared/schemas/testdata/example-archive.jsonl` with a known
   HMAC computed against a test key; unit test on both sides.
2. **Cold-start latency** during manual dev. Expected; document
   in the ingest README.
3. **Firestore document size limit** (1 MB). Enforce
   metadata-only via code review + a Cloud Function unit test
   that fails on oversized writes.
4. **Upstream WiFi bug (#18743) silently killing pushes.** Cloud
   alerts if `last_successful_push_at` > 24 h.
5. **GDPR edge cases.** MAC is arguably personal data. Export +
   deletion endpoints land in phase 5 alongside billing.

## Cost posture (phase 2)

At end of phase 2 with one device pushing hourly:

| Service          | Usage                          | Cost                       |
|------------------|--------------------------------|----------------------------|
| Cloud Run        | ~24 requests/day               | Free (2M / month included) |
| Firestore        | ~30 writes/day                 | Free (20k / day included)  |
| GCS              | ~1 MB/day standard tier        | Free (5 GB included)       |
| Cloud Build      | few builds during setup        | ~£0.15 total               |
| Secret Manager   | 1 secret, few reads/day        | Free (10k / month included)|
| **Total**        |                                | **£0-2 for phase 2**        |

Budget alerts at £10/month (both projects) give plenty of
headroom.

## Consequences

- The `X-Ingest-Key` value in Secret Manager becomes a shared
  secret across the device fleet. Compromise = every device
  can be spoofed (blocked only by the HMAC layer). Rotation
  every 12 months minimum.
- Firestore + GCS + Cloud Run regional lock-in to `europe-west2`.
  Migrating a paying-customer install base later requires
  a data-export + reingest.
- Two GCP projects means two IAM matrices, two service accounts,
  two Cloud Run URL prefixes. Documented in
  `cloud/infra/envs/README.md`.

## Related

- `../../shared/schemas/archive-envelope-v1.json` — the wire
  contract this phase implements.
- `../../cloud/infra/README.md` — the layout this phase creates.
- `ADR-010-cloud-direction.md` — parent decision this extends.

## 2026-07-04 status — execution deltas from planning

Chunk 1 + 2 executed with two forced revisions to the D1 + D3 plans.

### D1 revision — single project (heatsync-cloud-prod), no dev

Personal Billing Account (`013666-028EB6-59579B`, the one visible
under `mikeylharper@gmail.com`) has a 5-project cap and was already
at capacity. Freed one slot by deleting
`companies-house-app-484604` (soft-deleted, 30-day recovery window);
that slot went to `heatsync-cloud-prod`.

For `heatsync-cloud-dev` there was no clean second slot without
disturbing another live project. Chose to defer the dev project
entirely — single-project MVP for phase 2, add dev when phase 3+
traffic makes env separation worth the second project slot.

Consequence: `cloud/infra/bootstrap/main.tf` creates only
`gs://heatsync-tfstate-prod`. When we add dev later:
  1. Delete an unused personal project OR move to a billing
     account with more headroom.
  2. Add `google_storage_bucket "tfstate_dev"` to bootstrap.
  3. Mirror `cloud/infra/envs/prod/` to `envs/dev/`.

### D6 revision — ADC vs OAuth-token auth for Terraform

`gcloud auth application-default login` was pointing at a stale
identity (a third account visible only
in the ADC file, separate from `gcloud auth list`). Re-auth needs
a browser, which isn't available in a headless session.

Worked around by exporting the current gcloud CLI's OAuth token
into `GOOGLE_OAUTH_ACCESS_TOKEN`:

```bash
export GOOGLE_OAUTH_ACCESS_TOKEN=$(gcloud auth print-access-token \
    --account=mikeylharper@gmail.com)
terraform apply
```

Token is short-lived (1 hour) but sufficient for a single apply.
For a permanent fix on the dev machine, run:

```bash
gcloud auth application-default login --account=mikeylharper@gmail.com
```

interactively at your convenience.

### What's actually deployed as of 2026-07-04

- **Project**: `heatsync-cloud-prod`
- **Billing**: linked to Personal Billing Account (`013666-…`)
- **Budget alert**: £10/month, thresholds at 50 % / 90 % / 100 %,
  ID `5b86e30f-0075-47b8-8ea3-a7bbb056c9da`
- **APIs enabled**: run, firestore, storage, bigquery,
  cloudbuild, secretmanager, iam, logging, monitoring,
  artifactregistry, billingbudgets
- **Firestore**: native mode, `europe-west2` (immutable — locked in)
- **Terraform state bucket**: `gs://heatsync-tfstate-prod`, versioning
  on, `prevent_destroy` set

Nothing serves user traffic. Cost accumulated during Session A:
essentially £0.

### Next session

Chunk 3 — env module for the ingest service:
`cloud/infra/envs/prod/` writes Firestore metadata schema, archive
GCS bucket, IAM service account, Cloud Run stub service. First
`terraform apply` in the env module with remote state.

## 2026-07-04 status — phase 2 end-state (Sessions B through E)

All eight planned chunks executed the same day. Ended in a
partially-working posture with a documented known limitation.

### What actually works today

- **Cloud (chunk 3-4)**: Ingest Cloud Run service at
  `https://ingest-oawbaeqioq-nw.a.run.app/v1/archive` verifies
  X-Ingest-Key + HMAC-SHA256, writes archives to
  `gs://heatsync-archives-prod/{device_id}/{yyyy}-{mm}/{dd}-{hh}.jsonl.gz`,
  merges metadata into `devices/{id}` in Firestore. Verified
  end-to-end with a synthetic archive via
  `cloud/ingest/test_e2e.py`.
- **Device firmware (chunk 5)**: `POST /api/backup/push` builds
  an archive via `backup::buildArchive()` (shared with
  `/api/export/session`) and POSTs to the baked cloud URL.
  `GET /api/debug/device-key` exposes the HMAC key to the seed
  script.
- **Provisioning (chunk 7)**: `scripts/seed-cloud-device.sh`
  copies the device's identity key into Firestore
  `devices/{device_id}`. Verified: Firestore doc for
  `b43a45be1134` (Michael's live device) has `identity_key_hex`
  written correctly.

### What doesn't work under current heap posture

- **Actual push (chunk 8)**: HTTPS handshake needs ~35 KB
  contiguous internal RAM; device steady-state largest block
  is ~26 KB. First push attempt crashed the device with a
  panic (coredump captured). Commit 8ac35d9 adds a heap gate
  so the device now cleanly returns 503 instead of crashing —
  but doesn't fix the underlying posture.

### Root cause: heap posture, not phase-2 code

Documented in ADR-001. Everything on internal RAM (WiFi stack,
lwIP buffers, MQTT client, web server, BLE) competes with TLS
for the ~250 KB budget. Steady-state leaves ~27 KB free, ~26 KB
as the largest contiguous block. TLS handshake against
Cloud Run's Google-issued cert needs 30-40 KB.

Every existing HTTPS caller (carbon, weather, octopus) hits the
same wall and skips cleanly. Push behaves the same way — the
guard fires, no crash, no data loss (record ring is preserved
in PSRAM for the next attempt).

### Path to a working push (phase 3+ candidates)

Not solved here. Options in rough effort order:

1. **BLE + MQTT pause window before push.** ~2 hours' work.
   Free ~15 KB during the push window. Might just be enough.
2. **Move body construction to PSRAM-only allocations.**
   `buildArchive()` uses 4 MB PSRAM; the local `snprintf`
   buffers use internal RAM temporarily. Small potato but
   correct.
3. **PSRAM heap-merging in Arduino-ESP32.** Upstream work;
   tracked in ADR-008 phase 3b. When it lands, largest block
   grows dramatically.
4. **Move HTTPS to a lightweight bearssl_client** with a smaller
   handshake footprint. Bigger refactor; last resort.

### Cost this phase

Cloud incurred £0.15-0.20 (Cloud Build). Free tier covers
everything else at zero push traffic. Budget alert at £10
never fired.

### Deliverables

- Live cloud: ingest service, archives bucket, Firestore
  registry, ingest-key in Secret Manager, all managed by
  Terraform from `cloud/infra/envs/prod/`.
- Device: two new endpoints, cloud config baked from
  `~/.heatsync-cloud-config`, heap guard on push.
- CLI: seed-cloud-device.sh, test_e2e.py (synthetic push).
- ADR-011 (this doc): full plan + status.
- Task #198 records the heap-posture blocker for phase 3.
