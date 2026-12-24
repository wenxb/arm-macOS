// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 Leo Zhang.
// ErhaiPower's kernel glue for the USB-C connector arbiter (Sm8750UsbcArbiter.h),
// the shared QMP/UTMI combo lease (Sm8750UsbComboLease.h), the DP connector observation,
// and the machdep.sm8750_usbc.* live switches.
#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <libkern/libkern.h>
#include <stdarg.h>
#include <sys/errno.h>
#include <sys/sysctl.h>
#include "ErhaiUsbcArbiter.h"
#include "UsbcObservation.h"
#include "Sm8750UsbComboLease.h"
#include "Sm8750UsbcArbiter.h"

Sm8750UsbComboLease sm8750_usbc_combo_lease;
SYSCTL_DECL(_machdep);

namespace {
UsbcDpObservation gDpObservation;
sm8750usbc::Arbiter gArbiter;
sm8750usbc::PolicyStore gPolicy;
IOSimpleLock *volatile gLock;

IOSimpleLock *arbiterLock()
{
  IOSimpleLock *l = __atomic_load_n(&gLock, __ATOMIC_ACQUIRE);
  if (l) return l;
  IOSimpleLock *fresh = IOSimpleLockAlloc();
  if (!fresh) return nullptr;
  IOSimpleLock *expected = nullptr;
  if (__atomic_compare_exchange_n(&gLock, &expected, fresh, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return fresh;
  IOSimpleLockFree(fresh);
  return expected;
}

struct Held {
  IOSimpleLock *l;
  explicit Held(bool initialize = true) : l(initialize ? arbiterLock() : __atomic_load_n(&gLock, __ATOMIC_ACQUIRE))
  {
    if (l) IOSimpleLockLock(l);
  }
  ~Held() { if (l) IOSimpleLockUnlock(l); }
};

uint64_t nowMs()
{
  uint64_t ticks, ns;
  clock_get_uptime(&ticks);
  absolutetime_to_nanoseconds(ticks, &ns);
  return ns / 1000000;
}

int switchSysctl(struct sysctl_oid *oidp, void *, int arg2, struct sysctl_req *req)
{
  const unsigned sw = unsigned(arg2);
  if (sw >= SM8750_USBC_SW_COUNT) return EINVAL;
  int v;
  {
    Held h;
    if (!h.l) return ENOMEM;
    const Sm8750UsbcPolicy p = gPolicy.snapshot(nowMs());
    v = ((p.set >> sw) & 1u) ? p.value[sw] : -1;
  }
  const int err = sysctl_handle_int(oidp, &v, 0, req);
  if (err || !req->newptr) return err;
  const uint64_t now = nowMs();
  Held h;
  if (!h.l) return ENOMEM;
  if (gPolicy.write(sw, v, now)) return EINVAL;
  gArbiter.refresh(sm8750_usbc_combo_lease.word(), gPolicy.snapshot(now));
  return 0;
}

int controlSysctl(struct sysctl_oid *oidp, void *, int arg2, struct sysctl_req *req)
{
  int v = 0;
  const int err = sysctl_handle_int(oidp, &v, 0, req);
  if (err || !req->newptr) return err;
  if (v != 1) return EINVAL;
  const uint64_t now = nowMs();
  Held h;
  if (!h.l) return ENOMEM;
  if (arg2) gPolicy.reset(now);
  else gPolicy.renew(now);
  gArbiter.refresh(sm8750_usbc_combo_lease.word(), gPolicy.snapshot(now));
  return 0;
}

struct LineBuffer {
  char *text;
  size_t size, used;
  void operator()(const char *format, ...) __attribute__((format(printf, 2, 3)))
  {
    if (used + 1 >= size) return;
    va_list ap;
    va_start(ap, format);
    const int n = vsnprintf(text + used, size - used, format, ap);
    va_end(ap);
    if (n > 0) used = used + size_t(n) < size ? used + size_t(n) : size - 1;
  }
};

int stateSysctl(struct sysctl_oid *oidp, void *, int, struct sysctl_req *req)
{
  if (req->newptr) return EPERM;
  Sm8750UsbcPlan plan;
  Sm8750UsbcPolicy policy;
  uint64_t remaining;
  const uint64_t now = nowMs();
  {
    Held h;
    if (!h.l) return ENOMEM;
    policy = gPolicy.snapshot(now);
    remaining = gPolicy.remaining(now);
    gArbiter.refresh(sm8750_usbc_combo_lease.word(), policy);
    plan = gArbiter.plan();
  }
  char *text = static_cast<char *>(IOMalloc(1024));
  if (!text) return ENOMEM;
  text[0] = 0;
  LineBuffer line{text, 1024, 0};
  sm8750usbc::stateLine(plan, policy, now, remaining, line);
  const int err = sysctl_handle_string(oidp, text, 1024, req);
  IOFree(text, 1024);
  return err;
}

struct sysctl_oid_list gUsbcChildren;
struct sysctl_oid gUsbcNode;
struct sysctl_oid gUsbcOids[SM8750_USBC_SW_COUNT + 3];
bool gUsbcRegistered;

void fillOid(struct sysctl_oid &o, const char *name, int kind,
             int (*handler)(struct sysctl_oid *, void *, int, struct sysctl_req *),
             int arg2, const char *format, const char *description)
{
  o.oid_parent = &gUsbcChildren;
  o.oid_number = OID_AUTO;
  o.oid_kind = kind | CTLFLAG_LOCKED | CTLFLAG_OID2;
  o.oid_arg1 = nullptr;
  o.oid_arg2 = arg2;
  o.oid_name = name;
  o.oid_handler = handler;
  o.oid_fmt = format;
  o.oid_descr = description;
  o.oid_version = SYSCTL_OID_VERSION;
}
}  // namespace

extern "C" void sm8750_usbc_dp_observation(Sm8750UsbcDpObservation *out)
{
  if (!out) return;
  Held h(false);
  *out = h.l ? gDpObservation.get() : Sm8750UsbcDpObservation{};
}

extern "C" void sm8750_usbc_plan(Sm8750UsbcPlan *out)
{
  if (!out) return;
  const uint64_t now = nowMs();
  Held h;
  if (!h.l) {
    memset(out, 0, sizeof *out);
    return;
  }
  gArbiter.refresh(sm8750_usbc_combo_lease.word(), gPolicy.snapshot(now));
  *out = gArbiter.plan();
}

extern "C" void sm8750_usbc_policy(Sm8750UsbcPolicy *out)
{
  if (!out) return;
  const uint64_t now = nowMs();
  Held h;
  if (!h.l) {
    memset(out, 0, sizeof *out);
    return;
  }
  *out = gPolicy.snapshot(now);
}

extern "C" void sm8750_usbc_plan_report(uint32_t function, uint64_t epoch, uint32_t state, uint32_t level)
{
  Held h;
  if (h.l) gArbiter.report(function, epoch, state, level);
}

extern "C" void erhai_usbc_arbiter_observe(const Sm8750UsbcObservation *snapshot, uint64_t request, uint64_t committed)
{
  if (!snapshot) return;
  const uint64_t now = nowMs();
  Held h;
  if (!h.l) return;
  gDpObservation.publish(*snapshot, request, committed);
  gArbiter.ucsi(*snapshot, now);
  gArbiter.refresh(sm8750_usbc_combo_lease.word(), gPolicy.snapshot(now));
}

extern "C" int erhai_usbc_arbiter_pan(const uint8_t *data, uint32_t length)
{
  const uint64_t now = nowMs();
  Held h;
  return h.l && gArbiter.pan(data, length, now);
}

extern "C" void erhai_usbc_arbiter_revoke(void)
{
  Held h(false);
  if (!h.l) return;
  gDpObservation.revoke();
  gArbiter.revoke();
}

extern "C" void erhai_usbc_arbiter_start(void)
{
  if (gUsbcRegistered || !arbiterLock()) return;
  gUsbcRegistered = true;
  gUsbcNode.oid_parent = &sysctl__machdep_children;
  gUsbcNode.oid_number = OID_AUTO;
  gUsbcNode.oid_kind = CTLTYPE_NODE | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_OID2;
  gUsbcNode.oid_arg1 = &gUsbcChildren;
  gUsbcNode.oid_arg2 = 0;
  gUsbcNode.oid_name = "sm8750_usbc";
  gUsbcNode.oid_handler = nullptr;
  gUsbcNode.oid_fmt = "N";
  gUsbcNode.oid_descr = "ErhaiPower: USB-C connector arbiter (plan, leases, live switches)";
  gUsbcNode.oid_version = SYSCTL_OID_VERSION;
  sysctl_register_oid(&gUsbcNode);
  for (unsigned sw = 0; sw != SM8750_USBC_SW_COUNT; ++sw) {
    fillOid(gUsbcOids[sw], sm8750usbc::switchName(sw), CTLTYPE_INT | CTLFLAG_RW, switchSysctl, int(sw), "I",
            "USB-C live switch (-1 = boot value; root)");
    sysctl_register_oid(&gUsbcOids[sw]);
  }
  fillOid(gUsbcOids[SM8750_USBC_SW_COUNT], "renew", CTLTYPE_INT | CTLFLAG_RW, controlSysctl, 0, "I",
          "write 1 to renew the USB-C live-switch dead-man timer");
  sysctl_register_oid(&gUsbcOids[SM8750_USBC_SW_COUNT]);
  fillOid(gUsbcOids[SM8750_USBC_SW_COUNT + 1], "reset", CTLTYPE_INT | CTLFLAG_RW, controlSysctl, 1, "I",
          "write 1 to reset every USB-C live switch back to its boot value");
  sysctl_register_oid(&gUsbcOids[SM8750_USBC_SW_COUNT + 1]);
  fillOid(gUsbcOids[SM8750_USBC_SW_COUNT + 2], "state", CTLTYPE_STRING | CTLFLAG_RD, stateSysctl, 0, "A",
          "USB-C connector plan, combo lease, and live switches");
  sysctl_register_oid(&gUsbcOids[SM8750_USBC_SW_COUNT + 2]);
}
