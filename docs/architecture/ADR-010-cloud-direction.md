# ADR-010 — Cloud direction: same-repo, Google Cloud, Firebase Auth, freemium

**Status: Retired — cloud removed.** HeatSync Cloud was built out as
a test ground on the direction set here, then retired; the GCP infra
was torn down and `cloud/` deleted from the repo. Kept as historical
record of the decision, not as live guidance. See CHANGELOG.md.

**Status (at the time):** proposed (2026-07-04). No infra provisioned yet.

## Context

Every insight the device generates lives on the device only. PSRAM
history rings are 30-day capped and lose their contents on reboot for
the non-persistent ones. Fault history persists in NVS but isn't
exportable at scale. If the device ever fails permanently — even at
a realistic 7-10 year MTBF — the whole record of the heat pump's life
disappears with it.

Downstream consequences that compound:

1. **Yearly summary reports can't span a year** without cloud history.
   A "Wrapped" moment is the highest-signal feature the audit
   surfaced; it's structurally impossible on-device today.
2. **Predictive maintenance can't build a real baseline.** SPC on
   compressor cycling, subcooling drift, COP degradation — all need
   cross-seasonal history. 30 days doesn't cover summer + winter.
3. **Cohort comparisons don't exist** — "your SCOP vs Samsung AE080
   owners on Agile" requires other users' anonymised data.
4. **Fleet mode for professional installers doesn't work** — every
   device is an island.
5. **Device replacement loses history.** Users spend a year tuning
   a curve, learning DHW patterns. A hardware swap or move-and-take
   scenario zeroes it out.

The audit-workflow (2026-06-27) surfaced most of the killer features
that depend on this substrate — the ranked menu couldn't rank them
higher because the persistence layer wasn't in place. Building the
features without the substrate would ship them broken.

## Decision

Build **HeatSync Cloud** as a Google Cloud + Firebase Auth stack, in
the same repo as the firmware, with a freemium subscription model.

### Data contract

`shared/schemas/` holds three JSON Schemas (envelope, sample, event)
that both firmware emitter and cloud ingest MUST agree on. Same-repo
so a schema change is a single PR affecting both sides. Wire format
is gzipped JSONL — envelope on the first line, records after. HMAC
signed with the device's identity key (32 random bytes in NVS,
minted at first provision, verified server-side against pairing).

### Same-repo, path-filtered CI

Firmware, cloud, docs site, and shared contract live under one tree
(`src/`, `cloud/`, `site/`, `shared/`). `.github/workflows/` filters
by path so firmware pushes don't rerun cloud CI. Enables single-PR
lockstep changes at the wire boundary — the classic reason IoT
backup schemes fail is device/cloud version drift.

Split-later is possible via `git subtree split` if a commercial or
open-source event triggers it. Not planned.

### Auth model

- **User auth** — Firebase Auth (Google, email, magic link, Apple
  when a mobile app arrives). Custom claims for `tier`
  (`free`/`home`/`pro`) and `role` (`user`/`installer`).
- **Device auth** — HMAC-SHA256 on every push. During pairing the
  device is granted a scoped Firebase custom token for direct
  Firestore reads of its own last-known state (used by the on-device
  "connected to cloud" indicator).

### Service assignment

| Concern             | Service                                        |
| ------------------- | ---------------------------------------------- |
| Ingest endpoint     | Cloud Run (Python, scales to zero)             |
| Report renderer     | Cloud Run (Python)                             |
| User metadata       | Firestore native mode                          |
| Raw telemetry       | Cloud Storage — lifecycle → nearline @ 30d → coldline @ 365d |
| Analytics queries   | BigQuery — external tables over the GCS bucket |
| Web app             | Firebase Hosting                               |
| Billing             | Stripe + Cloud Function webhook                |
| Region              | `europe-west2` (London) — GDPR clarity         |

Firestore is metadata only. Raw telemetry never enters Firestore.
Design principle that keeps cost predictable.

### Freemium tiers

| Tier   | Price          | What                                                        |
| ------ | -------------- | ----------------------------------------------------------- |
| Free   | £0             | 30 days cloud history; once-a-year Wrapped report; on-device anomaly alerts |
| Home   | £3/mo, £30/yr  | Unlimited history; monthly reports; cohort benchmarks; email alerts; tariff comparator |
| Pro    | £15/mo per site| Fleet dashboard; branded PDFs; API access; direct customer share links |

Pro is where the real money is (Heat Geek professional installer
angle). Free tier is deliberately generous to drive evangelism via
shareable Wrapped links.

### Cost posture

At 100 devices: **£0/mo** — well within Cloud Run, Firestore, GCS,
BigQuery, Firebase Auth, and Firebase Hosting free tiers.
At 10 k devices: **~£40/mo** infra. Revenue at 3 % conversion × £3
Home tier = £900/mo. Comfortable margin.
At 100 k devices: **~£1.5-2.5 k/mo** infra. Revenue ~£9 k/mo.
Solid business shape for a solo dev.

### Phase plan

1. **Phase 1** — shared data contract in `shared/schemas/` + device
   export endpoint (`GET /api/export/session`, `POST /api/backup/push`).
   Zero cloud dependency; HA users can point their own storage at it.
2. **Phase 2** — Cloud Run ingest MVP. No user auth; just device
   HMAC. Writes JSONL archives to GCS partitioned by device × day.
   Concrete decisions in [ADR-011](ADR-011-cloud-phase-2.md).
3. **Phase 3** — Firebase Auth + device pairing flow + web app.
   Concrete decisions in [ADR-012](ADR-012-cloud-phase-3.md).
   skeleton showing "your devices" + basic report.
4. **Phase 4** — Yearly report renderer (BigQuery + templated
   HTML/PDF) + public shareable link.
5. **Phase 5** — Stripe subscription + retention tier gating.
6. **Phase 6** — Pro tier: organisation model, fleet dashboard,
   branded reports, API access.

Total scope from zero to viable commercial shape: ~12-14 weekends.

## Trade-offs

- **Ops burden.** Turning on cloud means turning on an SLA. Users
  who pay expect uptime. Existing "device-alone" reliability posture
  extends to include the cloud from phase 3 onwards.
- **Trust story.** Data leaves the house. GDPR-adequate hosting
  (europe-west2), full data-portability (export back to user's own
  storage at any time), transparent retention + deletion — non-
  negotiable.
- **Upstream WiFi bug (IDF #18743) becomes a support issue.** Every
  crash the user sees on the app is now a support ticket. Reason to
  prioritise workarounds beyond the "auto-recovers" defence.
- **Product becomes product.** Emotional weight worth naming: this
  is no longer a hobby project. If commercial doesn't materialise
  (Heat Geek angle doesn't come together, no market pull), phase 1
  alone is a legitimate stopping point — HA power users love it.

## Alternatives considered

**Cloudflare Workers + R2 + D1.** Lower cost per user, no egress
fees, simpler auth model. Rejected because Firebase Auth's consumer
sign-in ecosystem (Google, Apple, magic link) is significantly
better than what Cloudflare Access offers today for a consumer
product. GCP's data-adjacent services (BigQuery + Cloud Storage
lifecycle + Firestore real-time) also compose more cleanly than
Cloudflare's equivalent stack for time-series analytics.

**Push to user-owned storage only.** Ideologically pure. Doesn't
give the 95 % of homeowners a product — they'd still ship raw JSONL
into a NAS they don't have. Ship it as an option (phase 1's
`POST /api/backup/push`) but not as the whole story.

**Third-party observability (Grafana Cloud, InfluxDB Cloud).** Moves
the product experience off HeatSync onto someone else's UI. Kills
the product story.

**Separate repos for firmware + cloud.** Cleaner corporate ownership
if commercial event happens. Rejected because the wire-format drift
risk is too high during phase 2-4 iteration. Split later if a
commercial trigger requires it.

## Consequences

- Every device change touching `/api/live` or the telemetry ring
  must consider its impact on the archive schema. New metrics
  additive; renames force a `schema_version: 2` and dual-parse
  window in cloud.
- Firestore reads become a metric to watch as usage grows —
  materialised summaries (cron-computed daily rollups) instead of
  per-request aggregation.
- Cloud Run cold-start latency becomes a UX concern for the report
  page. Cache aggressively.
- BigQuery partitioning by (device_id, date) is non-negotiable —
  without it, a "yearly report" query scans the whole dataset.

## Related

- `../../shared/README.md` — the data contract this ADR governs.
- `../../cloud/README.md` — the target layout for cloud infra.
- `../../.github/workflows/cloud.yml` — the path-filtered CI that
  keeps device + cloud in lockstep.
- Audit-workflow output at
  `wsn6uhibu.output` — the feature list this ADR unlocks.
