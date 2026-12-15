// SPDX-License-Identifier: GPL-2.0-or-later

static struct xone_dongle *setup(struct usb_interface *intf)
{
	struct xone_dongle *d = &intf->data;

	assert(!live && !coherent && !running && !queued && !stranded);
	memset(intf, 0, sizeof(*intf));
	d->product = 0x02e6;
	device.state = USB_STATE_CONFIGURED;
	retry_sleeps = stale_uploads = detach_upload = detach_sleep = success_at = 0;
	d->mt.udev = &device;
	stop = NONE;
	allocations = buffers = submissions = 0;
	fail_urb = fail_buffer = fail_submit = 0;
	request_error = upload_error = radio_error = 0;
	downloads = radio_calls = releases = early_drain = suspended = 0;
	assert(!xone_dongle_init(d) && queued == 1);
	return d;
}

static void dispatch(struct xone_dongle *d)
{
	assert(queued == 1);
	queued = 0;
	xone_dongle_fw_load(&d->load_fw_work);
}

static void teardown(struct usb_interface *intf)
{
	device.state = USB_STATE_NOTATTACHED;
	xone_dongle_disconnect(intf);
	assert(!running && !queued && !live && !coherent && !stranded);
}

enum failure { NO_FILE, UPLOAD_FAILURE, NO_URB, NO_BUFFER, NO_SUBMIT,
	       RADIO_PROTOCOL, RADIO_TIMEOUT };

static int failure_case(enum failure kind, int index)
{
	struct usb_interface intf;
	struct xone_dongle *d = setup(&intf);
	int left;

	switch (kind) {
	case NO_FILE: request_error = -ENOENT; break;
	case UPLOAD_FAILURE: upload_error = -EPROTO; break;
	case NO_URB: fail_urb = index; break;
	case NO_BUFFER: fail_buffer = index; break;
	case NO_SUBMIT: fail_submit = index; break;
	case RADIO_PROTOCOL: radio_error = -EPROTO; break;
	case RADIO_TIMEOUT: radio_error = -ETIMEDOUT; break;
	}
	dispatch(d);
	assert(d->fw_state == XONE_DONGLE_FW_STATE_ERROR && !d->pairing);
	assert(releases == (kind != NO_FILE));
	assert(downloads == (kind == NO_FILE ? 0 : kind == UPLOAD_FAILURE ? 5 : 1));
	assert(radio_calls == (kind == RADIO_TIMEOUT ? 3 : kind == RADIO_PROTOCOL));
	left = d->urbs_in_busy.count;
	assert(!xone_dongle_suspend(&intf, 0));
	assert(!suspended && left == d->urbs_in_busy.count);
	assert(!xone_dongle_resume(&intf) && !queued);
	teardown(&intf);
	return left;
}

static void *run_at_gate(void *arg)
{
	struct xone_dongle *d = arg;
	if (stop == COMPLETION)
		giveback(d->urbs_in_busy.entries[position - 1], 0);
	else
		dispatch(d);
	return NULL;
}

static void overlap(enum action action, enum point point, int n, bool fail)
{
	struct usb_interface intf;
	struct xone_dongle *d = setup(&intf);

	position = n;
	if (point == COMPLETION)
		dispatch(d);
	if (fail) {
		switch (point) {
		case REQUEST: request_error = -ENOENT; break;
		case UPLOAD: upload_error = -EPROTO; break;
		case SUBMISSION: fail_submit = n; break;
		case RADIO: radio_error = -EPROTO; break;
		case COMPLETION: fail_submit = 25; break;
		default: abort();
		}
	}
	stop = point;
	running = true;
	assert(!pthread_create(&worker, NULL, run_at_gate, d));
	assert(!sem_wait(&paused));

	switch (action) {
	case DISCONNECT:
		teardown(&intf);
		break;
	case RESET:
		assert(!xone_dongle_pre_reset(&intf));
		assert(!running && !live && !coherent);
		assert(!xone_dongle_post_reset(&intf));
		break;
	case RESET_RESUME:
		assert(!xone_dongle_reset_resume(&intf));
		break;
	case SUSPEND:
		assert(!xone_dongle_suspend(&intf, 0));
		assert(!running);
		if (!BASELINE)
			assert(!d->urbs_in_busy.count);
		if (point == REQUEST)
			assert(!downloads && !suspended);
		assert(!xone_dongle_resume(&intf));
		assert(queued == (point == REQUEST));
		break;
	}
	assert(!running && stop == NONE && !stranded);
	assert(early_drain == (BASELINE && point == SUBMISSION &&
			       (action == DISCONNECT || action == RESET_RESUME)));
	if (action == RESET || action == RESET_RESUME) {
		assert(!live && !coherent && queued == 1);
		fail_submit = request_error = upload_error = radio_error = 0;
		dispatch(d);
		assert(d->fw_state == XONE_DONGLE_FW_STATE_READY);
		assert(d->urbs_in_busy.count == 24);
	}
	if (action != DISCONNECT)
		teardown(&intf);
}

/* Reuse one interface across alternating reset paths and failed loads. */
static void cycles(void)
{
	struct usb_interface intf;
	struct xone_dongle *d = setup(&intf);

	for (int i = 0; i < 96; i++) {
		assert(queued && !live && !coherent);
		assert(!xone_dongle_suspend(&intf, 0) && !queued);
		assert(!xone_dongle_resume(&intf) && queued);
		fail_submit = i % 4 == 0 ? submissions + i / 4 + 1 : 0;
		radio_error = i % 4 == 2 ? -EPROTO : 0;
		dispatch(d);
		if (i % 2) {
			assert(d->fw_state == XONE_DONGLE_FW_STATE_READY);
			assert(d->urbs_in_busy.count == 24);
		} else {
			assert(d->fw_state == XONE_DONGLE_FW_STATE_ERROR);
			if (!BASELINE)
				assert(!d->urbs_in_busy.count);
		}
		if ((i / 2) % 2) {
			assert(!xone_dongle_pre_reset(&intf));
			assert(!xone_dongle_post_reset(&intf));
		} else {
			assert(!xone_dongle_reset_resume(&intf));
		}
	}
	assert(queued && !live && !coherent);
	teardown(&intf);
	printf("%s: 96 reset cycles passed\n", VARIANT);
}

/* Change only the old USB object's state. A replacement has its own worker. */
static void retry_cases(void)
{
	struct usb_interface intf;
	struct xone_dongle *d;
	int stale = 0, waits = 0;

	for (int i = 0; i <= 5; i++) {
		d = setup(&intf);
		if (i)
			detach_upload = i;
		else
			device.state = USB_STATE_NOTATTACHED;
		upload_error = -EREMOTEIO;
		dispatch(d);
		assert(downloads == (LEGACY ? 5 : i));
		assert(retry_sleeps == (LEGACY ? 5 : (i ? i - 1 : 0)));
		assert(stale_uploads == (LEGACY ? 5 - i : 0));
		assert(d->fw_state == XONE_DONGLE_FW_STATE_ERROR);
		assert(releases == 1 && !radio_calls && !submissions && !d->pairing);
		stale += stale_uploads;
		teardown(&intf);
	}

	for (int i = 1; i <= 4; i++) {
		d = setup(&intf);
		detach_sleep = i;
		upload_error = -EREMOTEIO;
		dispatch(d);
		assert(downloads == (LEGACY ? 5 : i));
		assert(retry_sleeps == (LEGACY ? 5 : i));
		assert(stale_uploads == (LEGACY ? 5 - i : 0));
		assert(d->fw_state == XONE_DONGLE_FW_STATE_ERROR);
		assert(releases == 1 && !radio_calls && !submissions && !d->pairing);
		stale += stale_uploads;
		waits += retry_sleeps - i;
		teardown(&intf);
	}

	/* A success racing disconnect must not start the radio on a lost device. */
	d = setup(&intf);
	detach_upload = 1;
	dispatch(d);
	assert(releases == 1 && downloads == 1 && !retry_sleeps);
	assert(radio_calls == LEGACY && submissions == (LEGACY ? 24 : 0));
	assert(d->pairing == LEGACY);
	assert(d->fw_state == (LEGACY ? XONE_DONGLE_FW_STATE_READY :
			      XONE_DONGLE_FW_STATE_ERROR));
	teardown(&intf);

	/* Attached devices keep all five chances, even on transient -ENODEV. */
	for (int i = 0; i <= 5; i++) {
		d = setup(&intf);
		upload_error = -ENODEV;
		success_at = i;
		dispatch(d);
		assert(downloads == (i ? i : 5));
		assert(retry_sleeps == (i ? i - 1 : LEGACY ? 5 : 4));
		assert(releases == 1 && !stale_uploads && radio_calls == !!i);
		assert(d->pairing == !!i && submissions == (i ? 24 : 0));
		teardown(&intf);
	}

	printf("%s: 17 firmware cases, %d uploads started after detach, "
	       "%d extra sleeps for disconnects during backoff\n",
	       VARIANT, stale, waits);
}

/* Disconnect runs on the main thread with the worker paused in ssleep. */
static void disconnect_during_retry(void)
{
	for (int i = 1; i <= 4; i++) {
		struct usb_interface intf;
		struct xone_dongle *d = setup(&intf);

		upload_error = -EREMOTEIO;
		position = i;
		stop = BACKOFF;
		running = true;
		assert(!pthread_create(&worker, NULL, run_at_gate, d));
		assert(!sem_wait(&paused));
		assert(downloads == i && retry_sleeps == i);
		teardown(&intf);
		assert(stop == NONE && releases == 1 && !radio_calls);
		assert(!submissions && !d->pairing);
		assert(stale_uploads == (LEGACY ? 5 - i : 0));
		assert(retry_sleeps == (LEGACY ? 5 : i));
	}
	printf("%s: 4 disconnects during retry passed\n", VARIANT);
}

#if !LEGACY
#include "resume_cycle.c"
#endif

int main(void)
{
	int cases = 0, pending = 0, inflight = 0;
	int races = 0, windows = 0;

	assert(!sem_init(&paused, 0, 0) && !sem_init(&proceed, 0, 0));
	for (int kind = NO_FILE; kind <= RADIO_TIMEOUT; kind++) {
		int runs = kind >= NO_URB && kind <= NO_SUBMIT ? 24 : 1;
		for (int n = 1; n <= runs; n++) {
			int left = failure_case(kind, n);
			pending += !!left;
			inflight += left;
			cases++;
		}
	}
	printf("%s: %d failed startups, %d still active on suspend (%d requests)\n",
	       VARIANT, cases, pending, inflight);
	assert(cases == 76 && pending == (BASELINE ? 71 : 0));
	assert(inflight == (BASELINE ? 876 : 0));
	for (int action = DISCONNECT; action <= SUSPEND; action++) {
		for (int point = REQUEST; point <= COMPLETION; point++) {
			int runs = point == SUBMISSION || point == COMPLETION ? 24 : 1;
			for (int n = 1; n <= runs; n++) {
				for (int fail = 0; fail < 2; fail++) {
					overlap(action, point, n, fail);
					windows += early_drain;
					races++;
				}
			}
		}
	}
	printf("%s: %d interleavings, %d reached drain during submission\n",
	       VARIANT, races, windows);
	assert(races == 408 && windows == (BASELINE ? 96 : 0));
	cycles();
#if !LEGACY
	resume_cycles();
#endif
	retry_cases();
	disconnect_during_retry();
	assert(!sem_destroy(&paused) && !sem_destroy(&proceed));
}
