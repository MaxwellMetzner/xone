# SPDX-License-Identifier: GPL-2.0-or-later
"""Compile a userspace CPU comparison of the actual submission helper."""

import argparse
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parents[1]
source = (root / "transport/dongle.c").read_text()
start = source.index("static int xone_dongle_submit_out(")
end = source.index("static int xone_dongle_submit_buffer(", start)
helper = source[start:end]
prefix = r"""
#define _GNU_SOURCE
#include <errno.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <sched.h>

struct urb { int unused; };
struct xone_dongle {
    atomic_flag out_lock;
    volatile int fw_state;
    int urbs_out_busy;
};
#define XONE_DONGLE_FW_STATE_RESUME_FAILED 1
#define READ_ONCE(x) (x)
#define GFP_ATOMIC 0
#define spin_lock_irqsave(l,f) do { (f)=0; \
    while (atomic_flag_test_and_set_explicit(l,memory_order_acquire)) \
        __builtin_ia32_pause(); } while (0)
#define spin_unlock_irqrestore(l,f) do { (void)(f); \
    atomic_flag_clear_explicit(l,memory_order_release); } while (0)
#define usb_anchor_urb(u,a) asm volatile("" : : "r"(u), "r"(a) : "memory")
#define usb_unanchor_urb(u) ((void)0)
static int usb_submit_urb(struct urb *u, int flags) {
    asm volatile("" : : "r"(u) : "memory");
    return 0;
}
"""
bench = r"""
static struct xone_dongle d = { .out_lock = ATOMIC_FLAG_INIT };
static struct urb request;
static uint64_t now(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC_RAW,&t)) abort();
    return t.tv_sec * 1000000000ULL + t.tv_nsec;
}
static __attribute__((noinline)) int plain(void) {
    usb_anchor_urb(&request,&d.urbs_out_busy);
    return usb_submit_urb(&request,0);
}
static __attribute__((noinline)) int guarded(void) {
    return xone_dongle_submit_out(&d,&request);
}
static __attribute__((noinline)) double batch(int (*fn)(void)) {
    uint64_t t=now();
    for (int i=0;i<50000;i++)
        if (fn()) abort();
    return (now()-t)/50000.0;
}
int main(void) {
    cpu_set_t set;
    int cpu=sched_getcpu();
    if (cpu<0 || cpu>=CPU_SETSIZE) return 2;
    CPU_ZERO(&set);
    CPU_SET(cpu,&set);
    if (sched_setaffinity(0,sizeof(set),&set)) return 3;
    d.fw_state=1;
    if (guarded()!=-EHOSTDOWN) abort();
    d.fw_state=0;
    puts("plain_ns,guarded_ns,delta_ns");
    for (int i=0;i<111;i++) {
        double a,b;
        if (i%2) { a=batch(plain); b=batch(guarded); }
        else { b=batch(guarded); a=batch(plain); }
        if (i>=10) printf("%.5f,%.5f,%.5f\n",a,b,b-a);
    }
    return 0;
}
"""
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("output", type=Path)
args = parser.parse_args()
if args.output.exists():
    parser.error("choose a new output file")
subprocess.run(
    ["cc", "-O2", "-Wall", "-Werror", "-x", "c", "-", "-o", args.output],
    input=prefix + helper + bench,
    text=True,
    check=True,
)
