# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the real input URB callbacks against a reference-counted USB model."""

import argparse
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
base = "80d3cfa58ecef6324110281f17b01abd40393601"


def compile_test(source, original, folder, flags):
    def section(first, last):
        start = source.index(first)
        return source[start : source.index(last, start)]

    start = "static void xone_dongle_complete_in("
    if "static int xone_dongle_submit_in(" in source:
        start = "static int xone_dongle_submit_in("
    code = section("enum xone_dongle_fw_state {", "struct xone_dongle_skb_cb")
    code += (root / "tests/usb_model.h").read_text()
    code += section(start, "static void xone_dongle_complete_out(")
    code += section(
        "static int xone_dongle_init_urbs_in(", "static int xone_dongle_init_urbs_out("
    )
    code += section("static int xone_dongle_resume(", "#if LINUX_VERSION_CODE")
    code += section("static void xone_dongle_destroy(", "static int xone_dongle_probe(")
    code += (root / "tests/urbs.c").read_text()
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
    subprocess.run([binary], check=True, timeout=10)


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
    upstream = subprocess.check_output(
        ["git", "show", base + ":transport/dongle.c"], cwd=root, text=True
    )
    compile_test(upstream, True, Path(work), flags)
    compile_test((root / "transport/dongle.c").read_text(), False, Path(work), flags)
