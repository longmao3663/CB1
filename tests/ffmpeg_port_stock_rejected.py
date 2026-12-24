# SPDX-License-Identifier: GPL-2.0-or-later
"""Check actual installed same-version stock and modified consumer headers."""
import argparse
import pathlib
import re
import subprocess

p = argparse.ArgumentParser()
p.add_argument("--compiler", required=True)
p.add_argument("--matched", type=pathlib.Path, required=True)
p.add_argument("--stock", type=pathlib.Path, required=True)
p.add_argument("--work-dir", type=pathlib.Path, required=True)
args = p.parse_args()


def version(prefix):
    header = (prefix / "libavutil/version.h").read_text()
    return tuple(int(re.search(r"^#define\s+LIBAVUTIL_VERSION_" + key +
                              r"\s+(\d+)\b", header, re.M).group(1))
                 for key in ("MAJOR", "MINOR", "MICRO"))


assert version(args.matched) == version(args.stock), "not a same-version comparison"
fixture = pathlib.Path(__file__).with_name("ffmpeg_metadata_fields.c")
def compile_header(prefix, output):
    return subprocess.run([args.compiler, "-I", str(prefix), "-c",
                           str(fixture), "-o", str(args.work_dir / output)],
                          capture_output=True, text=True)
matched = compile_header(args.matched, "ffmpeg-port-matched.o")
assert matched.returncode == 0, matched.stderr
stock = compile_header(args.stock, "ffmpeg-port-stock.o")
assert stock.returncode != 0, "Stock headers unexpectedly accepted"
for fld in ("dvbridge_raw_magic", "dvbridge_original_length", "dvbridge_original_bytes"):
    assert fld in stock.stderr, stock.stderr
print("Matched headers accepted and stock headers rejected at libavutil", version(args.stock))
