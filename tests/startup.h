// SPDX-License-Identifier: GPL-2.0-or-later
/* Deterministic handoffs. Only one thread mutates the USB model at a time. */
#include <pthread.h>
#include <semaphore.h>
#include <string.h>

typedef unsigned short u16;
typedef int pm_message_t;
struct firmware { int unused; };
struct usb_device { int state; };
#define USB_STATE_CONFIGURED 7
#define USB_STATE_NOTATTACHED 0
#define READ_ONCE(x) (x)
static struct usb_device device;
static int retry_sleeps, stale_uploads, detach_upload, detach_sleep;
static int success_at;

enum point { NONE, REQUEST, UPLOAD, SUBMISSION, RADIO, COMPLETION, BACKOFF };
enum action { DISCONNECT, RESET, RESET_RESUME, SUSPEND };
static enum point stop;
static int position, request_error, upload_error, radio_error;
static int downloads, radio_calls, releases, queued, early_drain, suspended;
static bool running;
static pthread_t worker;
static sem_t paused, proceed;
static u16 fw_override_pid;

static void checkpoint(enum point point)
{
	if (point != stop)
		return;
	assert(!sem_post(&paused));
	assert(!sem_wait(&proceed));
	stop = NONE;
}

static void pause_submit(int index)
{
	if (index == position)
		checkpoint(SUBMISSION);
}

static void finish_worker(void)
{
	if (!running)
		return;
	assert(!sem_post(&proceed));
	assert(!pthread_join(worker, NULL));
	running = false;
}

/* The model detects a teardown reaching an in-progress submission. Let
 * the paused thread make progress rather than modeling kernel spin time.
 * A completion still in giveback prevents the real anchor from draining.
 */
static void before_drain(void)
{
	if (running && !pthread_equal(pthread_self(), worker) &&
	    (stop == SUBMISSION || stop == COMPLETION)) {
		if (stop == SUBMISSION)
			early_drain++;
		finish_worker();
	}
}

static int request(const struct firmware **fw, const char *name)
{
	static const struct firmware image;
	assert(!strcmp(name, "xone_dongle_02e6.bin"));
	checkpoint(REQUEST);
	*fw = &image;
	return request_error;
}

static int upload(void)
{
	downloads++;
	checkpoint(UPLOAD);
	if (device.state == USB_STATE_NOTATTACHED) {
		stale_uploads++;
		return -ENODEV;
	}
	if (downloads == detach_upload)
		device.state = USB_STATE_NOTATTACHED;
	return downloads == success_at ? 0 : upload_error;
}

static void retry_delay(int seconds)
{
	assert(seconds == 1);
	retry_sleeps++;
	if (retry_sleeps == position)
		checkpoint(BACKOFF);
	if (retry_sleeps == detach_sleep)
		device.state = USB_STATE_NOTATTACHED;
}

static int radio(void)
{
	radio_calls++;
	checkpoint(RADIO);
	return radio_error;
}

#undef schedule_work
#undef cancel_work_sync
#undef xone_dongle_process_buffer
#define xone_dongle_process_buffer(...) (checkpoint(COMPLETION), 0)
#define schedule_work(...) do { assert(!queued); queued++; } while (0)
#define cancel_work_sync(...) do { \
	if (stop != COMPLETION) finish_worker(); \
	queued = 0; \
} while (0)
#define init_usb_anchor(a) assert(!(a)->count)
#define container_of(w,t,f) ((t *)(w))
#define XONE_MT_EP_IN_CMD 1
#define XONE_MT_EP_IN_WLAN 2
#define XONE_DONGLE_LEN_CMD_PKT 16
#define XONE_DONGLE_LEN_WLAN_PKT 32
#define dev_info(...) ((void)0)
#define xone_dongle_fw_requester(p,d,n) request(p,n)
#define release_firmware(f) do { assert(f); releases++; } while (0)
#define xone_mt76_load_firmware(m,f) ((void)(m), upload())
#define xone_dongle_init_urbs_out(...) 0
#define xone_mt76_init_radio(...) radio()
#define xone_dongle_toggle_pairing(d,v) ((d)->pairing = (v), 0)
#define xone_dongle_power_off_clients(...) 0
#define xone_mt76_suspend_radio(...) (++suspended, 0)
#define ssleep(s) retry_delay(s)
#define cmpxchg(p,o,n) __sync_val_compare_and_swap(p,o,n)
#define device_wakeup_enable(...) ((void)0)
#define device_remove_groups(...) ((void)0)
#define usb_set_intfdata(...) ((void)0)
#define drain_workqueue(...) ((void)0)
#define bitmap_zero(...) ((void)0)
#define atomic_set(p,v) (*(p)=(v))
