// SPDX-License-Identifier: GPL-2.0-or-later
/* Model one reference per caller, anchor and submitted request. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

typedef int gfp_t;
#ifdef TEST_WORKER
struct work_struct { int unused; };
static void pause_submit(int index);
static void before_drain(void);
#else
#define pause_submit(index) ((void)(index))
#define before_drain() ((void)0)
#endif
struct urb;
struct usb_anchor {
	union {
		struct { struct urb *entries[24]; int count; };
		struct { struct urb *entries[24]; int count; } urb_list;
	};
	bool lock;
};
struct urb {
	struct usb_anchor *anchor;
	void *context, *transfer_buffer, *dev;
	int pipe;
	int transfer_buffer_length, transfer_dma, transfer_flags;
	int refs, status;
	bool flying;
	void (*complete)(struct urb *);
};
#ifdef TEST_WORKER
struct xone_mt76 { struct usb_device *udev; };
#else
struct xone_mt76 { void *udev; };
#endif
struct xone_dongle_client { int adapter; };
struct xone_dongle {
#ifdef TEST_WORKER
	struct work_struct load_fw_work;
	int client_count, pairing_scan_idx, last_wlan_rx;
	unsigned short product;
#endif
	struct usb_anchor urbs_in_busy, urbs_in_idle, urbs_out_busy, urbs_out_idle;
	struct xone_mt76 mt;
	bool pairing, out_lock;
	enum xone_dongle_fw_state fw_state;
	struct xone_dongle_client *clients[1];
};
struct usb_interface { struct xone_dongle data; };

#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define spin_lock_irqsave(l, flags) do { \
	assert(!*(l)); *(l) = true; (flags) = 1; \
} while (0)
#define spin_unlock_irqrestore(l, flags) do { \
	assert(*(l) && (flags)); *(l) = false; \
} while (0)
#define mutex_lock(...) ((void)0)
#define mutex_unlock(...) ((void)0)
#define usb_anchor_empty(a) (!(a)->count)
#define XONE_MT_EP_IN_CMD 5
#define XONE_MT_EP_IN_WLAN 4
#define usb_pipeendpoint(pipe) (pipe)
#define list_for_each_entry(u, list, field) \
	for (int k = 0; k < (list)->count && ((u) = (list)->entries[k]); k++)
#define GFP_KERNEL 0
#define GFP_ATOMIC 1
#define XONE_DONGLE_NUM_IN_URBS 12
#define XONE_DONGLE_MAX_CLIENTS 1
#define URB_NO_TRANSFER_DMA_MAP 1
#define pr_debug(...) ((void)0)
#define dev_dbg(...) ((void)0)
#define dev_err(...) ((void)0)
#define usb_get_intfdata(i) (&(i)->data)
#define xone_dongle_process_buffer(...) 0
#define schedule_work(...) ((void)0)
#define cancel_work_sync(...) ((void)0)
#define cancel_delayed_work_sync(...) ((void)0)
#define flush_workqueue(...) ((void)0)
#define destroy_workqueue(...) ((void)0)
#define gip_destroy_adapter(...) ((void)0)
#define kfree(...) ((void)0)
#define mutex_destroy(...) ((void)0)
#define xone_dongle_restart_handshake_check(...) ((void)0)
#define xone_mt76_resume_radio(...) 0
#define msleep(...) ((void)0)
#define usb_rcvbulkpipe(d, e) (e)

static int allocations, buffers, submissions, fail_urb, fail_buffer, fail_submit;
static int live, coherent, stranded, immediate, shutdowns;

static struct urb *usb_alloc_urb(int packets, gfp_t flags)
{
	if (++allocations == fail_urb)
		return NULL;
	struct urb *u = calloc(1, sizeof(*u));
	assert(u);
	live++;
	u->refs = 1;
	return u;
}

static void usb_free_urb(struct urb *u)
{
	assert(u->refs > 0);
	if (!--u->refs) {
		assert(!u->anchor && !u->flying && !u->transfer_buffer);
		live--;
		free(u);
	}
}

static void *usb_alloc_coherent(void *dev, int len, gfp_t flags, int *dma)
{
	if (++buffers == fail_buffer)
		return NULL;
	coherent++;
	return malloc(len);
}

static void usb_fill_bulk_urb(struct urb *u, void *dev, int ep, void *buf,
			      int len, void (*cb)(struct urb *), void *ctx)
{
	u->pipe = ep;
	u->dev = dev;
	u->context = ctx;
	u->transfer_buffer = buf;
	u->transfer_buffer_length = len;
	u->complete = cb;
}

#define usb_free_coherent(dev, len, buf, dma) do { \
	assert((dev) && (len) > 0 && (buf)); \
	free(buf); (buf) = NULL; coherent--; \
} while (0)

static void usb_anchor_urb(struct urb *u, struct usb_anchor *a)
{
	assert(u->refs > 0 && !u->anchor && a->count < 24);
	a->entries[a->count++] = u;
	u->anchor = a;
	u->refs++;
}

static void usb_unanchor_urb(struct urb *u)
{
	struct usb_anchor *a = u->anchor;
	if (!a)
		return;
	int i = 0;
	while (i < a->count && a->entries[i] != u)
		i++;
	assert(i < a->count);
	a->count--;
	for (; i < a->count; i++)
		a->entries[i] = a->entries[i + 1];
	u->anchor = NULL;
	usb_free_urb(u);
}

static struct urb *usb_get_from_anchor(struct usb_anchor *a)
{
	if (!a->count)
		return NULL;
	/* usb_get_from_anchor returns the oldest request. */
	struct urb *u = a->entries[0];
	u->refs++;
	usb_unanchor_urb(u);
	return u;
}

static void giveback(struct urb *u, int status)
{
	assert(u->flying);
	u->flying = false;
	usb_unanchor_urb(u);
	u->status = status;
	u->complete(u);
	usb_free_urb(u);
}

static int usb_submit_urb(struct urb *u, gfp_t flags)
{
	assert(!u->flying && u->refs > 0 && u->transfer_buffer);
	pause_submit(++submissions);
	if (submissions == fail_submit)
		return -EPROTO;
	u->flying = true;
	u->refs++;
	if (immediate == submissions || shutdowns > 0) {
		if (shutdowns)
			shutdowns--;
		giveback(u, -ESHUTDOWN);
	}
	return 0;
}

static void usb_kill_anchored_urbs(struct usb_anchor *a)
{
	before_drain();
	while (a->count) {
		struct urb *u = a->entries[a->count - 1];
		if (u->flying) {
			giveback(u, -ENOENT);
			continue;
		}
		/* No completion can unanchor this request. Count and reclaim
		 * it for test isolation instead of spinning like the kernel. */
		stranded++;
		u->refs++;
		usb_unanchor_urb(u);
		if (u->transfer_buffer)
			usb_free_coherent(u->dev, u->transfer_buffer_length,
					  u->transfer_buffer, u->transfer_dma);
		usb_free_urb(u);
	}
}
