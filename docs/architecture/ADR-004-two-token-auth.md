# ADR-004: Two-token auth — web password and Bearer API token
Status: accepted
Date: 2026-05-25

## Context

HeatSync's HTTP surface serves two genuinely different audiences:

1. **Humans in browsers** — onboarding wizard, dashboard, Settings,
   Engineer pages. Authenticated via a session cookie set by the
   `/login` form. Behind the scenes, the cookie is the SHA-256 of
   the device's `authPassword` config field. Default password is
   `heatsync`, changeable from the wizard.
2. **Scripts, integrations, and the HACS Home Assistant integration
   in `dr-harper/heatsync-ha`** — long-lived programmatic clients
   that need a stable credential they can store and rotate
   independently of any user's browser session.

Trying to make one credential serve both was awkward:

- Using the web password as the API credential meant rotating the
  password would break every integration silently.
- Sending the password as a header on every API call from the HACS
  integration would mean storing the *plaintext password* in HA's
  config registry — bad practice and also irrecoverable when
  rotated.

## Decision

Two parallel auth schemes, each scoped to its audience:

### 1. Session cookie (browser path)

- `POST /login` with a form-encoded `password` field.
- Compares against the hashed `authPassword` in NVS.
- On success: sets `Set-Cookie: hsauth=<sha256(password)>; HttpOnly`.
- Every authenticated handler calls `requireAuth()`, which validates
  the cookie *or* a Bearer token.

### 2. Bearer API token (programmatic path)

- `POST /api/auth/token` generates a new long-lived random token
  (32 hex chars).
- Only the **SHA-256 of the token** is persisted on the device.
- The plaintext is returned **once**, in the JSON response — UI
  shows it in a "Save this now, it won't be shown again" modal.
- Subsequent requests use it as `Authorization: Bearer <token>`.
- `DELETE /api/auth/token` revokes the current token (any
  integration using it stops working until re-generated).

`requireAuth()` accepts either credential type. The two are
independent — rotating the web password doesn't invalidate the
Bearer token, and revoking the Bearer token doesn't lock the user
out of the browser UI.

### What we ruled out

- **OAuth or device-flow**: overkill for a single-tenant local IoT
  device. Adds a server-side identity provider dependency we don't
  want.
- **HTTP Basic auth on every request**: requires sending the password
  on every call. Same problem as above.
- **mTLS with a device-issued client cert**: clean security model
  but the user-onboarding flow ("download this cert and install it
  in HA") is brutal. Not worth it for a home IoT device.
- **Per-integration tokens** (multiple Bearer tokens at once):
  considered for "rotate HA without breaking my script". Decided
  against because it adds a token-management UI nobody asked for.
  If a user has both HA and a script, they can use the same token;
  rotation is rare enough that one revoke + regen is fine.

### Convention for new endpoints

- **Browser-facing pages** (`/config/*`, `/diagnostics`, etc.): call
  `requireAuth()`. Cookie path is implicit. Token-based access
  also works (someone could `curl -H 'Authorization: Bearer …' /config`
  to dump HTML, harmless).
- **API endpoints** (`/api/*`): also `requireAuth()`. Both paths
  work. The `/api/auth/token` endpoint is intentionally one of the
  few that's idempotent on GET (returns `{hasToken: bool, prefix: "…"}`)
  so that the UI can render the token card state without already
  knowing whether one exists.

## Consequences

- **Two credentials to remember**: documented on `/config/api`
  (the new API reference page introduced in v0.9.0) and on the
  Integrations Settings page.
- **The token is shown once.** If the user loses it, they have to
  generate a new one and update all integrations. This is the
  industry-standard pattern (GitHub PATs, AWS IAM credentials, etc.)
  but worth being explicit in the UI.
- **The HACS integration repo (`dr-harper/heatsync-ha`) stores the
  Bearer token only.** Documented in its README setup flow as the
  *only* credential it needs.
- **Two tokens are persisted on the local dev machine**:
  - `~/.heatsync-token`: the Bearer API token (used by curl helpers
    and the HACS dev install). Generated once per device.
  - `~/.heatsync-pass`: the web password. Used by `./build.sh ota-http`
    for OTA uploads.
  Both are gitignored; don't accidentally swap them when scripting.
- **Future API rotation policy**: if the HTTP API has a breaking
  change (URL rename, payload shape), bump the SemVer **major**.
  Token validity itself is forever (no expiry); rotation is
  user-initiated only.
