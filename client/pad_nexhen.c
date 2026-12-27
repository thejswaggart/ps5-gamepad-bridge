// SPDX-License-Identifier: GPL-3.0-or-later
// GhostPad nexHEN PS4 virtual-pad backend — see pad_nexhen.h.
//
// Recipe proven on nexHEN build 79 / fw 13.52 (notes/ghostpad-nexhen-pad.md): escalate ucred, ptrace-attach
// SceShellUI, arm the fast-call trampoline off libSceAvcap, boot an in-host worker thread, then create the
// pad (scePadVirtualDeviceAddDevice), register it with the login manager (sceMbusBindDeviceWithUserId), and
// feed it (scePadVirtualDeviceInsertData) — all through the worker so the per-frame insert never ptrace-
// stops SceShellUI. The worker is booted ONCE and kept warm; open/close only Add/Delete the device, so a
// phone reconnect never re-boots the worker (a second boot into an occupied code cave can crash the host).
#include "pad_nexhen.h"

#include "common/process/inject.h"
#include "platform/ps4/system/layout.h"
#include "platform/ps4/worker/boot.h"
#include <ps4/kernel.h>

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define TARGET_PROC   "SceShellUI"
#define MBUS_BIND     "Cpo6sQmnZgU"           // sceMbusBindDeviceWithUserId (NID, shared PS4/PS5)
#define MBUS_NO_DEVICE ((int)0x809b0005)       // bind retries briefly on this while the add settles
#define BIND_TRIES    30
#define BOOT_LOG      "/data/ghostpad/nexhen.log"

// Offsets into the worker's private scratch (>= 0x1000) for the Add request/output and the pad packet.
#define REQ_OFF 0x100
#define OUT_OFF 0x200
#define PAD_OFF 0x300

extern int sceKernelLoadStartModule(const char *, size_t, const void *, uint32_t, void *, int *);

static struct {
    int ready;
    pbs_inject_t ctx;
    intptr_t add, insert, del, bind;
    void (*log)(const char *, ...);
} S;

#define LOG(...) do { if (S.log) S.log("[nexhen] " __VA_ARGS__); } while (0)

static int read_target(void *o, uint64_t at, void *out, size_t n) {
    return pbs_inject_read_at((pbs_inject_t *)o, (intptr_t)at, out, n);
}

// Measure the libSceMbus bind offset (bind addr - module base) by loading the module into our OWN process,
// WITHOUT sceMbusInit (which hangs in a bare payload). Used only as a fallback when the cross-process
// resolve in SceShellUI returns 0. 0 if it cannot be measured.
static intptr_t measure_bind_offset(void) {
    pid_t self = getpid();
    uint32_t h = 0;
    if (!(kernel_dynlib_handle(self, "libSceMbus.sprx", &h) == 0 && h)) {
        int rc = sceKernelLoadStartModule("/system/common/lib/libSceMbus.sprx", 0, NULL, 0, NULL, NULL);
        if (rc > 0) h = (uint32_t)rc; else return 0;
    }
    const intptr_t base = kernel_dynlib_mapbase_addr(self, h);
    const intptr_t bind = kernel_dynlib_resolve(self, h, MBUS_BIND);
    return (base > 0 && bind > 0) ? bind - base : 0;
}

int pad_nexhen_ready(void) { return S.ready; }

int pad_nexhen_goldhen_host(void) {
    /* GoldHEN runs the payload inside SceShellCore (so we share its pid); nexHEN gives a bare process. */
    const int sc = pbs_find_pid("SceShellCore");
    return sc > 0 && sc == (int)getpid();
}

int pad_nexhen_start(void (*log)(const char *fmt, ...)) {
    if (S.ready) return 0;
    memset(&S, 0, sizeof S);
    S.log = log;

    pid_t self = getpid();
    uint8_t caps[16]; memset(caps, 0xff, sizeof caps);
    kernel_set_ucred_authid(self, 0x4800000000010003L);
    kernel_set_ucred_caps(self, caps);

    const intptr_t bind_off = measure_bind_offset();

    if (pbs_inject_begin(TARGET_PROC, &S.ctx)) { LOG("attach(%s) failed", TARGET_PROC); return -1; }
    LOG("attached pid=%d", (int)S.ctx.pid);

    const intptr_t anchor = pbs_resolve_in(S.ctx.pid, "libSceAvcap.sprx", "sceVshAvcapInit");
    if (anchor <= 0) { LOG("no Avcap anchor"); goto fail; }
    S.ctx.trap = pbs_ps4_layout_trap(read_target, &S.ctx, anchor);
    if (S.ctx.trap <= 0) { LOG("no fast-call trampoline"); goto fail; }

    S.add    = pbs_resolve_in(S.ctx.pid, "libScePad.sprx", "scePadVirtualDeviceAddDevice");
    S.insert = pbs_resolve_in(S.ctx.pid, "libScePad.sprx", "scePadVirtualDeviceInsertData");
    S.del    = pbs_resolve_in(S.ctx.pid, "libScePad.sprx", "scePadVirtualDeviceDeleteDevice");
    if (S.add <= 0 || S.insert <= 0 || S.del <= 0) { LOG("libScePad export missing"); goto fail; }

    {   // libSceMbus bind address inside SceShellUI: cross-process resolve, else base + measured offset.
        uint32_t h = 0;
        const intptr_t base = (kernel_dynlib_handle(S.ctx.pid, "libSceMbus.sprx", &h) == 0 && h)
                              ? kernel_dynlib_mapbase_addr(S.ctx.pid, h) : 0;
        const intptr_t r = h ? kernel_dynlib_resolve(S.ctx.pid, h, MBUS_BIND) : 0;
        if (r > 0) S.bind = r;
        else if (bind_off && base > 0) S.bind = base + bind_off;
        LOG("mbus bind addr=%#lx", (unsigned long)S.bind);
        if (S.bind <= 0) LOG("WARNING: no bind addr; pad may register without an owner");
    }

    {   // Boot the in-host worker. After this all pbs_inject_* calls route over the loopback socket, so
        // the target keeps running. boot() detaches ptrace on success and swaps ctx.scratch for a private
        // worker buffer (>= 0x1000), where REQ/OUT/PAD offsets all fit.
        FILE *bl = fopen(BOOT_LOG, "w");
        const int rc = pbs_ps4_worker_boot(&S.ctx, bl ? bl : stderr);
        if (bl) fclose(bl);
        if (rc != 0 || !pbs_inject_worker_active()) { LOG("worker boot FAILED (rc=%d)", rc); goto fail; }
    }

    LOG("worker up; backend ready (scratch=%#lx)", (unsigned long)S.ctx.scratch);
    S.ready = 1;
    return 0;

fail:
    if (S.ctx.attached) pbs_inject_end(&S.ctx);
    return -1;
}

int pad_nexhen_open(uint32_t user, int32_t *device) {
    if (!S.ready || !device) return -1;
    *device = 0;

    unsigned char req[0x40], out[16];
    memset(req, 0, sizeof req); memcpy(req, &user, 4); req[4] = 1;  // user @0, profile byte @4
    memset(out, 0xff, 4);
    if (pbs_inject_write_at(&S.ctx, S.ctx.scratch + REQ_OFF, req, sizeof req) ||
        pbs_inject_write_at(&S.ctx, S.ctx.scratch + OUT_OFF, out, sizeof out)) { LOG("open: scratch write failed"); return -1; }

    const long rc = pbs_inject_call_fast(&S.ctx, S.add,
        (uint64_t[6]){(uint64_t)(S.ctx.scratch + REQ_OFF), (uint64_t)(S.ctx.scratch + OUT_OFF), 0, 0, 0, 0});
    uint32_t dev = 0;
    if (pbs_inject_read_at(&S.ctx, S.ctx.scratch + OUT_OFF, &dev, sizeof dev)) dev = 0;
    if (rc == PBS_CALL_TIMEOUT || dev == 0 || dev == 0xffffffffu) {
        LOG("open: AddDevice rc=%#lx dev=0x%08x (no usable id)", (unsigned long)rc, dev);
        return -1;
    }
    LOG("open: AddDevice device=0x%08x", dev);

    if (S.bind > 0) {
        long br = MBUS_NO_DEVICE; int tries = 0;
        for (; tries < BIND_TRIES && (int)br == MBUS_NO_DEVICE; tries++) {
            if (tries) usleep(1000);
            br = pbs_inject_call_fast(&S.ctx, S.bind, (uint64_t[6]){(uint64_t)dev, (uint64_t)(int32_t)user, 0, 0, 0, 0});
            if (br == PBS_CALL_TIMEOUT) break;
        }
        LOG("open: bind(0x%08x,0x%08x) rc=%#lx tries=%d", dev, user, (unsigned long)br, tries);
    }

    *device = (int32_t)dev;
    return 0;
}

int pad_nexhen_insert(int32_t device, const void *data, uint32_t len) {
    if (!S.ready || !pbs_inject_worker_active()) return -1;
    unsigned char pkt[0x80];
    memset(pkt, 0, sizeof pkt);
    if (data && len) memcpy(pkt, data, len > sizeof pkt ? sizeof pkt : len);
    if (pbs_inject_write_at(&S.ctx, S.ctx.scratch + PAD_OFF, pkt, sizeof pkt)) return -1;
    const long rc = pbs_inject_call_fast(&S.ctx, S.insert,
        (uint64_t[6]){(uint64_t)(int32_t)device, (uint64_t)(S.ctx.scratch + PAD_OFF), 0, 0, 0, 0});
    return rc == PBS_CALL_TIMEOUT ? -1 : (int)rc;
}

void pad_nexhen_close(int32_t device) {
    if (!S.ready) return;
    // Drain to neutral (sticks centred) before removal — the teardown that keeps SceShellUI from crashing.
    unsigned char pkt[0x80];
    memset(pkt, 0, sizeof pkt);
    pkt[4] = pkt[5] = pkt[6] = pkt[7] = 0x80;
    const float w = 1.0f; memcpy(pkt + 0x18, &w, sizeof w);
    for (int i = 0; i < 10 && pbs_inject_worker_active(); i++) {
        if (pbs_inject_write_at(&S.ctx, S.ctx.scratch + PAD_OFF, pkt, sizeof pkt)) break;
        if (pbs_inject_call_fast(&S.ctx, S.insert,
                (uint64_t[6]){(uint64_t)(int32_t)device, (uint64_t)(S.ctx.scratch + PAD_OFF), 0, 0, 0, 0}) == PBS_CALL_TIMEOUT)
            break;
        usleep(16000);
    }
    const long rc = pbs_inject_call_fast(&S.ctx, S.del, (uint64_t[6]){(uint64_t)(int32_t)device, 0, 0, 0, 0});
    LOG("close: DeleteDevice(0x%08x) rc=%#lx", (uint32_t)device, (unsigned long)rc);
}

void pad_nexhen_stop(void) {
    if (!S.ready) return;
    pbs_ps4_worker_shutdown();
    if (S.ctx.attached) pbs_inject_end(&S.ctx);
    S.ready = 0;
    LOG("stopped");
}
