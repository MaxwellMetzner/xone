// SPDX-License-Identifier: GPL-2.0-or-later
/* Count actual submitted reads before destroy, separately from anchor size. */
static void audit(int position, int radio_errno, int early)
{
	struct usb_interface intf = {0};
	struct xone_dongle *d = &intf.data;
	int ret, active = 0;

	d->mt.udev = d;
	d->fw_state = XONE_DONGLE_FW_STATE_READY;
	allocations = buffers = submissions = stranded = immediate = 0;
	fail_submit = handshakes = radio_calls = 0;
	resume_error = radio_errno;
	assert(!xone_dongle_init_urbs_in(d, XONE_MT_EP_IN_CMD, 16));
	assert(!xone_dongle_init_urbs_in(d, XONE_MT_EP_IN_WLAN, 32));
	assert(submissions == 24 && live == 24 && coherent == 24);
	usb_kill_anchored_urbs(&d->urbs_in_busy);
	assert(d->urbs_in_idle.count == 24 && !d->urbs_in_busy.count);

	/* Inject at one submission, after submission during radio resume,
	 * or as one immediate shutdown completion before submit returns.
	 */
	fail_submit = position ? 24 + position : 0;
	immediate = early ? 24 + early : 0;
	ret = xone_dongle_resume(&intf);
	for (int i = 0; i < d->urbs_in_busy.count; ++i)
		active += d->urbs_in_busy.entries[i]->flying;

	assert(ret == (position ? -EPROTO : radio_errno));
	assert(handshakes == !ret && radio_calls == !position);
	assert(d->urbs_in_busy.count + d->urbs_in_idle.count == 24);
	if (!ret && !early)
		assert(active == 24 && submissions == 48);
	printf("%d,%d,%d,%d,%d,%d,%d,%d,%d\n",
	       position, radio_errno, early, ret, submissions - 24, active,
	       d->urbs_in_busy.count - active, d->urbs_in_idle.count,
	       d->fw_state == XONE_DONGLE_FW_STATE_READY);

	if (!STOCK && ret) {
		assert(!active && !d->urbs_in_busy.count);
		assert(d->urbs_in_idle.count == 24);
		assert(d->fw_state != XONE_DONGLE_FW_STATE_READY);
		assert(!handshakes && !stranded);
		resume_error = 0;
		assert(!xone_dongle_resume(&intf));
		assert(d->fw_state == XONE_DONGLE_FW_STATE_READY);
		assert(d->urbs_in_busy.count == 24 && !d->urbs_in_idle.count);
		assert(handshakes == 1);
	}
	xone_dongle_destroy(d);
	assert(!live && !coherent);
}

int main(void)
{
	puts("submit_fault,radio_fault,early_shutdown,rc,attempts,active,"
	     "stranded,idle,ready");
	audit(0, 0, 0);
	for (int n = 1; n <= 24; n++) {
		audit(n, 0, 0);
		audit(0, 0, n);
	}
	audit(0, -EPROTO, 0);
	audit(0, -ETIMEDOUT, 0);
	audit(0, -ENODEV, 0);
}
