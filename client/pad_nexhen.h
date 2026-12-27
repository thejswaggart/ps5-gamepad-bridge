// SPDX-License-Identifier: GPL-3.0-or-later
// GhostPad nexHEN PS4 virtual-pad backend.
//
// Under GoldHEN the payload runs inside the shared SceShellCore host, so the direct /dev/hid virtual-pad
// path (hidpad.c) works. Under nexHEN each payload gets its own bare process with no such context, so the
// pad has to be created in a process that already owns libScePad and is honoured by the login manager.
// This backend injects the pad into SceShellUI (always resident): it attaches once, boots an in-host
// worker thread (pbs-payload, vendored under client/pbs/), then creates/registers/feeds the pad through
// that worker so per-frame InsertData never ptrace-stops the UI. Proven on nexHEN build 79 / fw 13.52.
//
// Lifecycle: start() once at payload init; then open/insert/close per pad, reusing the one warm worker so
// a phone reconnect never re-boots the worker (a second boot into an occupied code cave can crash the host).
#ifndef PAD_NEXHEN_H
#define PAD_NEXHEN_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

// Bring up the inject session once: escalate, attach SceShellUI, arm the Avcap trap, boot the in-host
// worker, resolve libScePad + the libSceMbus bind. 0 on success; negative if the backend is unusable
// (then the caller should not use the other entry points). `log` is gc_main's status logger (printf-style,
// may be NULL); a detailed boot trace is also written to /data/ghostpad/nexhen.log.
int pad_nexhen_start(void (*log)(const char *fmt, ...));

// Nonzero once start() has succeeded and the worker is live.
int pad_nexhen_ready(void);

// 1 if the payload is running inside the SceShellCore process — i.e. GoldHEN, where the direct /dev/hid +
// in-process libScePad path works. 0 under nexHEN (a bare process), where in-process libScePad (scePadInit)
// hangs/crashes and the pad must be injected into SceShellUI instead. Pure process-list lookup: never calls
// libScePad or touches /dev/hid, so it is safe to call before any scePadInit.
int pad_nexhen_goldhen_host(void);

// Create and register a virtual DualShock owned by `user`; writes its device id to *device. 0 or negative.
int pad_nexhen_open(uint32_t user, int32_t *device);

// Feed one libScePad ScePadData to `device`, via the worker. `data`/`len` is gc_main's ScePadData (len is
// its sizeof, <= 0x80); it is zero-padded to the 0x80 block libScePad reads. Returns 0, or negative on
// error / a dropped worker.
int pad_nexhen_insert(int32_t device, const void *data, uint32_t len);

// Drain to neutral, then remove `device`. The worker stays up for the next open().
void pad_nexhen_close(int32_t device);

// Tear the whole session down (worker shutdown + detach). Optional; GhostPad normally runs forever.
void pad_nexhen_stop(void);

#ifdef __cplusplus
}
#endif
#endif
