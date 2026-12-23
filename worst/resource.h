// Worst - shared resource identifiers.
#pragma once

#define IDR_WORST_ICON 101
#define IDR_WORST_MANIFEST 1

// Payload embedded into setup.exe (executor + runtime files).
#define IDR_PAYLOAD_EXECUTOR 201
#define IDR_PAYLOAD_EMULATOR 202
#define IDR_PAYLOAD_MODULE 203
#define IDR_PAYLOAD_EMUINI 204
#define IDR_PAYLOAD_DECOMPILER 205
// Pre-seeded HTTP-cache entry for the (large, slow) Roblox API dump sUNC's
// loadstring[complicated] fetches: 206 = body (.bin), 207 = meta text
// ("<url>\n<expiry unix>\n"). Empty when the build could not seed one;
// setup then simply skips the seed step.
#define IDR_PAYLOAD_SEED_BIN 206
#define IDR_PAYLOAD_SEED_META 207
