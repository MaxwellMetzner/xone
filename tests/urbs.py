# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the real input URB callbacks against a reference-counted USB model."""

import argparse
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
base = "80d3cfa58ecef6324110281f17b01abd40393601"


def compile_test(source, original, folder, flags, audit):
    def section(first, last):
        start = source.index(first)
        return source[start : source.index(last, start)]

    start = "static void xone_dongle_complete_in("
    if "static int xone_dongle_submit_in(" in source:
        start = "static int xone_dongle_submit_in("
    code = section("enum xone_dongle_fw_state {", "struct xone_dongle_skb_cb")
    code += (root / "tests/usb_model.h").read_text()
    if audit:
        code += """
static int handshakes, radio_calls, resume_error;
#undef xone_mt76_resume_radio
#define xone_mt76_resume_radio(...) (++radio_calls, resume_error)
#undef xone_dongle_restart_handshake_check
#define xone_dongle_restart_handshake_check(...) (++handshakes)
"""
    code += section(start, "static void xone_dongle_complete_out(")
    code += section(
        "static int xone_dongle_init_urbs_in(", "static int xone_dongle_init_urbs_out("
    )
    if "static void xone_dongle_stop_events(" in source:
        code += section(
            "static void xone_dongle_stop_events(", "static int xone_dongle_suspend("
        )
    code += section("static int xone_dongle_resume(", "#if LINUX_VERSION_CODE")
    code += section("static void xone_dongle_destroy(", "static int xone_dongle_probe(")
    test = "normal_resume.c" if audit else "urbs.c"
    code += (root / "tests" / test).read_text()
    binary = folder / ("stock" if original else "candidate")
    subprocess.run(
        [
            "cc",
            "-std=gnu11",
            "-Wall",
            "-Werror",
            *flags,
            f"-DSTOCK={int(original)}",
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
    if not audit:
        subprocess.run([binary], check=True, timeout=10)
        return
    records = subprocess.check_output([binary], text=True, timeout=10).splitlines()
    if original:
        print("variant," + records[0])
    for row in records[1:]:
        print(binary.name + "," + row)


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--sanitize", action="store_true")
parser.add_argument(
    "--audit-resume",
    action="store_true",
    help="report normal resume behavior before teardown",
)
args = parser.parse_args()
flags = (
    [
        "-fsanitize=address,undefined",
        "-fno-omit-frame-pointer",
        "-no-pie",
        "-fno-sanitize-recover=all",
    ]
    if args.sanitize
    else []
)
with tempfile.TemporaryDirectory() as work:
    upstream = subprocess.check_output(
        ["git", "show", base + ":transport/dongle.c"], cwd=root, text=True
    )
    compile_test(upstream, True, Path(work), flags, args.audit_resume)
    compile_test(
        (root / "transport/dongle.c").read_text(),
        False,
        Path(work),
        flags,
        args.audit_resume,
    )
