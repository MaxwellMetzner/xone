// SPDX-License-Identifier: GPL-2.0-or-later

static struct usb_device device = { USB_STATE_NOTATTACHED };

static struct xone_dongle *setup(struct usb_interface *intf)
{
	struct xone_dongle *d = &intf->data;

	assert(!live && !coherent && !running && !queued && !stranded);
	memset(intf, 0, sizeof(*intf));
	d->product = 0x02e6;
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
	printf("%s: 96 reset cycles passed\n", BASELINE ? "parent" : "candidate");
}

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
	       BASELINE ? "parent" : "candidate", cases, pending, inflight);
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
	       BASELINE ? "parent" : "candidate", races, windows);
	assert(races == 408 && windows == (BASELINE ? 96 : 0));
	cycles();
	assert(!sem_destroy(&paused) && !sem_destroy(&proceed));
}
