#ifndef SECURITY_TLS_CA_BUNDLE_H
#define SECURITY_TLS_CA_BUNDLE_H

#include <WiFiClientSecure.h>

namespace security {

// ADR-013 D5: Ship a compact CA bundle so every TLS call verifies
// the server certificate. Retires the `setInsecure()` MVP posture
// used until 2026-07-05.
//
// The bundle covers Google Trust Services roots (GTS R1 + R4)
// which sign every cert used by our infrastructure:
//   - Cloud Run (ingest, pair-api, send-magic-link) — GTS Root R1
//   - Firebase Hosting (heatsync-cloud-prod.web.app) — GTS Root R1
//   - Firestore + storage.googleapis.com — GTS Root R1
//
// Anyone re-using this project for a different backend swaps the
// PEM contents in tls_ca_bundle.cpp for their own roots. The
// interface stays identical.

// Attach the bundled CA roots to a WiFiClientSecure. Call once per
// client before connect(). This replaces client.setInsecure().
void applyCaBundle(WiFiClientSecure &client);

}   // namespace security

#endif   // SECURITY_TLS_CA_BUNDLE_H
