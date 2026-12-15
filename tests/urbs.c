// SPDX-License-Identifier: GPL-2.0-or-later
enum scenario { ALLOC, BUFFER, SUBMIT, RESUME, REQUEUE, FAST, SUCCESS, FAST_REQUEUE };

static int exercise(enum scenario mode, int n)
{
	struct usb_interface intf = {0};
	struct xone_dongle *d = &intf.data;
	int err;

	d->mt.udev = d;
	d->fw_state = XONE_DONGLE_FW_STATE_READY;
	allocations = buffers = submissions = stranded = 0;
	fail_urb = mode == ALLOC ? n : 0;
	fail_buffer = mode == BUFFER ? n : 0;
	fail_submit = mode == SUBMIT ? n : 0;
	immediate = mode == FAST ? n : 0;
	err = xone_dongle_init_urbs_in(d, XONE_MT_EP_IN_CMD, 16);
	if (!err)
		err = xone_dongle_init_urbs_in(d, XONE_MT_EP_IN_WLAN, 32);
	if (mode == ALLOC || mode == BUFFER) {
		assert(err == -ENOMEM);
	} else if (mode == SUBMIT) {
		assert(err == -EPROTO);
	} else {
		assert(!err && submissions == 24);
		if (mode == RESUME || mode == SUCCESS) {
			if (mode == SUCCESS) {
				giveback(d->urbs_in_busy.entries[n - 1], 0);
				assert(d->urbs_in_busy.count == 24);
			}
			usb_kill_anchored_urbs(&d->urbs_in_busy);
			assert(d->urbs_in_idle.count == 24);
			fail_submit = mode == RESUME ? 24 + n : 0;
			err = xone_dongle_resume(&intf);
			assert(err == (mode == RESUME ? -EPROTO : 0));
			if (!STOCK && mode == RESUME)
				assert(d->urbs_in_idle.count == 24);
		} else if (mode == REQUEUE) {
			fail_submit = 25;
			giveback(d->urbs_in_busy.entries[n - 1], 0);
			assert(d->urbs_in_idle.count == 1);
		} else if (mode == FAST_REQUEUE) {
			immediate = 25;
			giveback(d->urbs_in_busy.entries[n - 1], 0);
			assert(d->urbs_in_idle.count == 1);
		} else if (mode == FAST) {
			assert(d->urbs_in_idle.count == 1);
		}
	}
	xone_dongle_destroy(d);
	assert(!live && !coherent && !d->urbs_in_busy.count && !d->urbs_in_idle.count);
	assert(stranded == (STOCK && (mode == BUFFER || mode == SUBMIT || mode == RESUME)));
	return stranded;
}

int main(void)
{
	int count = 0, stuck = 0;

	for (int mode = ALLOC; mode <= SUCCESS; mode++)
		for (int n = 1; n <= 24; n++) {
			stuck += exercise(mode, n);
			count++;
		}
	if (!STOCK) {
		for (int n = 1; n <= 24; n++)
			assert(!exercise(FAST_REQUEUE, n));
		puts("candidate: 24 early resubmit completions passed");
	}
	printf("%s: %d simulations, %d stranded busy entries\n",
	       STOCK ? "upstream" : "candidate", count, stuck);
}
