// SPDX-License-Identifier: GPL-2.0-or-later
/* Exercise failed normal resume followed by suspend, reset or disconnect. */
static void return_output(struct urb *u)
{
	struct xone_dongle *d = u->context;

	assert(!d->out_lock);
	u->transfer_buffer = NULL;
	usb_anchor_urb(u, &d->urbs_out_idle);
}

static int send_output(struct xone_dongle *d)
{
	struct urb *u = usb_get_from_anchor(&d->urbs_out_idle);
	int err;

	if (!u)
		u = usb_alloc_urb(0, GFP_KERNEL);
	assert(u);
	usb_fill_bulk_urb(u, d, 3, d, 1, return_output, d);
	err = xone_dongle_submit_out(d, u);
	if (err)
		return_output(u);
	usb_free_urb(u);
	return err;
}

static void flush_events(void)
{
	struct xone_dongle *d = pending_event;

	if (!d)
		return;
	assert(!d->urbs_in_busy.count && d->urbs_in_idle.count == 24);
	assert(d->fw_state == XONE_DONGLE_FW_STATE_READY);
	assert(!send_output(d));
	d->pairing = true;
	pending_event = NULL;
}

static int resume_radio(struct xone_mt76 *mt)
{
	resumes++;
	if (lose_reads) {
		struct xone_dongle *d = lose_reads;

		assert(mt == &d->mt && d->urbs_in_busy.count == 24);
		while (d->urbs_in_busy.count)
			giveback(d->urbs_in_busy.entries[0], -ESHUTDOWN);
	}
	return resume_errno;
}

static void resume_cycles(void)
{
	struct usb_interface intf;
	struct xone_dongle_client client = { 0 };

	for (int i = 0; i < 28; i++) {
		struct xone_dongle *d = setup(&intf);
		int before, err;

		dispatch(d);
		assert(!xone_dongle_suspend(&intf, 0));
		assert(suspended == 1 && d->urbs_in_idle.count == 24);
		/* One retained client, one pending write and one queued event. */
		d->clients[0] = &client;
		d->client_count = 1;
		assert(!send_output(d));
		pending_event = d;
		resumes = 0;
		before = submissions;
		if (i < 24) {
			fail_submit = before + i + 1;
			err = -EPROTO;
		} else if (i == 24) {
			resume_errno = err = -ETIMEDOUT;
		} else if (i == 25) {
			shutdowns = 48;
			err = -EIO;
		} else if (i == 26) {
			lose_reads = d;
			err = -EIO;
		} else {
			resume_errno = err = -ENODEV;
		}

		assert(xone_dongle_resume(&intf) == err);
		assert(resumes == (i == 24 || i >= 26));
		assert(!shutdowns && !pending_event && !d->pairing);
		assert(d->fw_state == XONE_DONGLE_FW_STATE_RESUME_FAILED);
		assert(!d->urbs_in_busy.count && d->urbs_in_idle.count == 24);
		assert(!d->urbs_out_busy.count && d->urbs_out_idle.count == 2);
		assert(!d->out_lock && d->clients[0] == &client && !stranded);
		assert(!queued && downloads == 1);
		before = submissions;
		assert(send_output(d) == -EHOSTDOWN && submissions == before);
		assert(!d->urbs_out_busy.count && d->urbs_out_idle.count == 2);
		lose_reads = NULL;
		resume_errno = 0;
		assert(!xone_dongle_suspend(&intf, 0) && suspended == 1);
		if (i % 4 == 0) {
			assert(!xone_dongle_reset_resume(&intf));
			assert(!live && !coherent && !d->clients[0]);
			dispatch(d);
			assert(d->urbs_in_busy.count == 24 && downloads == 2);
		} else if (i % 4 != 1) {
			for (int n = 0; n < 3; n++) {
				resume_errno = -EPROTO;
				assert(xone_dongle_resume(&intf) == -EPROTO);
				assert(!xone_dongle_suspend(&intf, 0));
				assert(!d->urbs_in_busy.count && !d->urbs_out_busy.count);
				assert(suspended == 1 && d->urbs_in_idle.count == 24);
			}
			resume_errno = 0;
			assert(!xone_dongle_resume(&intf));
			assert(d->fw_state == XONE_DONGLE_FW_STATE_READY);
			assert(d->urbs_in_busy.count == 24 && !d->urbs_in_idle.count);
			assert(!queued && downloads == 1 && d->clients[0] == &client);
			fail_submit = submissions + 1;
			assert(send_output(d) == -EPROTO && !d->urbs_out_busy.count);
			assert(!send_output(d) && d->urbs_out_busy.count == 1);
			assert(!xone_dongle_suspend(&intf, 0) && suspended == 2);
			assert(!d->urbs_out_busy.count && d->urbs_out_idle.count == 2);
		}
		teardown(&intf);
	}
	puts("candidate: 28 normal resume sequences with queued output passed");
}
