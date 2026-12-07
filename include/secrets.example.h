// Copy to include/secrets.h and fill in. secrets.h must never be committed.
// Leave WIFI_SSID empty to run fully offline (no Firestore, no Discord).
#pragma once

#define WIFI_SSID     ""
#define WIFI_PASS     ""

// Firebase project settings -> General: Web API key and project id.
#define FIREBASE_API_KEY    ""
#define FIREBASE_PROJECT_ID "embedded-285da"
// Authentication -> Users: the device account allowed to write by firestore.rules.
#define FIREBASE_EMAIL      ""
#define FIREBASE_PASSWORD   ""

// Discord channel -> Integrations -> Webhooks. Empty = no Discord messages.
#define DISCORD_WEBHOOK_URL ""
