# xone for Steam Deck (experimental)

This branch is MaxwellMetzner's independent, AI-assisted driver experiment. It builds on [dlundqvist/xone at 80d3cfa](https://github.com/dlundqvist/xone/tree/80d3cfa58ecef6324110281f17b01abd40393601), derived from [medusalix/xone](https://github.com/medusalix/xone). It is unaffiliated with those maintainers or Valve. Keep reports and changes in this fork. No upstream pull request is planned.

**Status.** The changes have desktop tests and a SteamOS kernel build check. The Deck's observed gameplay and sleep results used the stock driver. The modified driver has not undergone a live installation, rollback or latency trial. The intermittent radio initialization error after some deep sleeps remains unresolved.

## What changed

- Return failed USB input requests to the idle pool and drain input after partial startup.
- Wait for the firmware worker during teardown and stop retries when the USB object is detached.
- Clean up failed normal resume, bound repeated early completions and allow a later normal resume to retry.
- Check both command and wireless input banks at startup and resume.

The driver modifications are in [transport/dongle.c](transport/dongle.c). The separate xpad-noone project is unchanged. Experimental radio timing and polling branches are excluded. No firmware binaries are redistributed.

## Testing without loading kernel modules

Clone this branch with full history. The comparison tests read earlier commits. Use Linux with Git, Python 3, a C compiler, pthreads and sanitizer support.

```bash
python3 tests/startup.py
python3 tests/startup.py --sanitize
python3 tests/urbs.py
python3 tests/urbs.py --sanitize
python3 tests/urbs.py --audit-resume
```

The tests model device behavior. The inherited Makefile's test target can load modules. Do not use it as a desktop unit test.

## Installation and provenance

Use the [companion plugin fork](https://github.com/MaxwellMetzner/xone-decky-plugin/tree/steam-deck-reliability) for release instructions and the specific pinned revision. Keep an existing working driver until a recovery plan has been verified. The inherited install scripts can remove installed drivers and bypass the plugin's checks. Avoid them for this trial. Installing a plugin ZIP alone does not install the driver.

The original [license](LICENSE) and source notices are preserved. See [upstream documentation](https://github.com/dlundqvist/xone/blob/80d3cfa58ecef6324110281f17b01abd40393601/README.md) for original project contributors and hardware support.
