# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare firmware worker teardown across the USB lifetime fixes."""

import argparse
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
parent = "a488d2e06c8ac29d28480abaeb0a2e22b3c732c6"


def build(source, baseline, folder, flags, legacy=True):
    def section(first, last):
        start = source.index(first)
        return source[start : source.index(last, start)]

    code = section("enum xone_dongle_fw_state {", "struct xone_dongle_skb_cb")
    code += (root / "tests/usb_model.h").read_text()
    code += (root / "tests/startup.h").read_text()
    if not legacy:
        code += """
static int resumes, resume_errno, endpoint, losses;
static void lose_endpoint(void);
#undef xone_mt76_init_radio
#define xone_mt76_init_radio(...) (lose_endpoint(), radio())
static struct xone_dongle *pending_event, *lose_reads;
static void flush_events(void);
static int resume_radio(struct xone_mt76 *mt);
#undef flush_workqueue
#define flush_workqueue(...) flush_events()
#undef xone_mt76_resume_radio
#define xone_mt76_resume_radio(mt) resume_radio(mt)
"""
        code += section(
            "static int xone_dongle_submit_out(",
            "static int xone_dongle_submit_buffer(",
        )
    code += section(
        "static int xone_dongle_submit_in(", "static void xone_dongle_complete_out("
    )
    code += section(
        "static int xone_dongle_init_urbs_in(", "static int xone_dongle_init_urbs_out("
    )
    code += section(
        "static void xone_dongle_fw_load(", "static int xone_dongle_power_off_client("
    )
    code += section("static void xone_dongle_destroy(", "static int xone_dongle_probe(")
    code += section("static void xone_dongle_disconnect(", "#if LINUX_VERSION_CODE")
    code += section(
        "static int xone_dongle_pre_reset(", "static const struct usb_device_id"
    )
    code += (root / "tests/startup.c").read_text()
    binary = folder / ("parent" if baseline else "partial" if legacy else "candidate")
    subprocess.run(
        [
            "cc",
            "-std=gnu11",
            "-Wall",
            "-Werror",
            "-pthread",
            "-I",
            root / "tests",
            "-DTEST_WORKER",
            f'-DVARIANT="{binary.name}"',
            f"-DBASELINE={int(baseline)}",
            f"-DLEGACY={int(legacy)}",
            *flags,
            "-x",
            "c",
            "-",
            "-o",
            binary,
        ],
        input=code,
        text=True,
        check=True,
    )
    subprocess.run([binary], check=True, timeout=30)


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--sanitize", action="store_true")
flags = (
    [
        "-fsanitize=address,undefined",
        "-fno-omit-frame-pointer",
        "-no-pie",
        "-fno-sanitize-recover=all",
    ]
    if parser.parse_args().sanitize
    else []
)
with tempfile.TemporaryDirectory() as work:
    source = subprocess.check_output(
        ["git", "show", parent + ":transport/dongle.c"], cwd=root, text=True
    )
    build(source, True, Path(work), flags)
    partial = subprocess.check_output(
        ["git", "show", "993385c4ec93f8e1cf81f7e1aa64de4d975480ea:transport/dongle.c"],
        cwd=root,
        text=True,
    )
    build(partial, False, Path(work), flags)
    build((root / "transport/dongle.c").read_text(), False, Path(work), flags, False)
