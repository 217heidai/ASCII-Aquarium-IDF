#!/usr/bin/env python3
"""Render all display pages into real GIFs on the host.

Three renderers, all using the project's own sources:
  * the 10 `_step` pages: gfx.cpp + <page>.cpp, stepped like the main loop;
  * aquarium: gfx.cpp + aquarium.cpp, driven in app_main's call order;
  * weather: LVGL built for the host + weather.cpp / weather_img.c / fonts,
    with the display flush captured as RGB565.

ffmpeg encodes the raw frames into GIFs. No third-party Python packages.

    python3 tools/gifgen/make_gifs.py
"""
import concurrent.futures
import math
import os
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "../.."))
OUT = os.path.join(ROOT, "docs", "animations")
GIFGEN = os.path.join(ROOT, "tools", "gifgen")
STUBS = os.path.join(GIFGEN, "stubs")
LVCONF = os.path.join(GIFGEN, "lvgl")
MAIN = os.path.join(ROOT, "main")
LVGL = os.path.join(ROOT, "managed_components", "lvgl__lvgl")
CJSON = os.path.join(ROOT, "managed_components", "espressif__cjson", "cJSON")
BUILD = os.path.join(ROOT, "build", "gifgen")
SCREEN_W = SCREEN_H = 240

# gif name -> (source prefix, fps, frames). Code rain steps at 100 ms.
PAGES = {
    "coderain": ("coderain", 10, 30),
    "clock": ("clock", 20, 60),
    "starfield": ("starfield", 20, 60),
    "molecules": ("molecules", 20, 60),
    "cube": ("cube", 20, 60),
    "heart": ("heartbeat", 20, 60),
    "lorenz": ("lorenz", 20, 60),
    "boids": ("boids", 20, 60),
    "fireworks": ("fireworks", 20, 60),
    "christmas": ("christmas", 20, 60),
}

# Include flags shared by the LVGL / weather build.
LVGL_INC = ["-DLV_CONF_INCLUDE_SIMPLE", "-I", LVCONF, "-I", STUBS,
            "-I", MAIN, "-I", LVGL, "-I", os.path.join(LVGL, "include"),
            "-I", os.path.join(LVGL, "src"), "-I", CJSON]


def run(cmd, **kw):
    return subprocess.run(cmd, check=True, **kw)


def encode(raw, name, fps, made):
    gif = os.path.join(OUT, name + ".gif")
    run([
        "ffmpeg", "-y", "-loglevel", "error",
        "-f", "rawvideo", "-pix_fmt", "rgb565le",
        "-s", "240x240", "-framerate", str(fps),
        "-i", raw,
        "-filter_complex",
        "split[a][b];[a]palettegen=stats_mode=full[p];[b][p]paletteuse",
        "-loop", "0", gif,
    ])
    print("%-12s %3d frames @%2d fps  %6.1f KB" %
          (name, made, fps, os.path.getsize(gif) / 1024.0))
    os.remove(raw)


def capture(exe, frames, tmp, name):
    raw = os.path.join(tmp, "frames_" + name + ".rgb")
    # C6_LOG lines also go to stdout; the frame count is the last line.
    out = run([exe, str(frames), raw], stdout=subprocess.PIPE).stdout.decode()
    made = int(out.strip().splitlines()[-1])
    if made != frames:
        raise SystemExit("%s: only %d/%d frames" % (name, made, frames))
    return raw, made


def check_clock(raw):
    """Fail the build if the intro stops converging or the live dial ticks wrong."""
    fs = SCREEN_W * SCREEN_H * 2
    with open(raw, "rb") as f:
        data = f.read()

    def frame(i):
        return struct.unpack_from("<%dH" % (SCREEN_W * SCREEN_H), data, i * fs)

    def red_angle(i):
        px, sx, sy, n = frame(i), 0, 0, 0
        for k, v in enumerate(px):
            if v == 0xEBEF:  # rgb565(237,125,124), the second hand
                sx += k % SCREEN_W
                sy += k // SCREEN_W
                n += 1
        assert n, "clock frame %d has no second hand" % i
        return math.degrees(math.atan2(sy / n - 120, sx / n - 120))

    # Shortest angle between the first and last intro frame: 3 rad leaves
    # ~169 deg, while AIO's 6 rad is nearly a full turn and only ~43 deg.
    gap = abs((red_angle(31) - red_angle(2) + 180) % 360 - 180)
    assert gap > 100, "clock intro only sweeps %.1f deg (spin back to 6?)" % gap
    assert sum(1 for x, y in zip(frame(32), frame(33)) if x != y) < 50, \
        "clock dial still animating after the 32-frame intro"
    tick = abs((red_angle(59) - red_angle(40) + 180) % 360 - 180)
    assert 3 < tick < 15, "static clock second hand tick is %.1f deg, want ~6" % tick
    print("clock self-check: intro %.1f deg, dial static, tick %.1f deg" % (gap, tick))


def check_christmas(raw):
    """Guard the shallow drift (half thickness) and the exposed trunk layout."""
    fs = SCREEN_W * SCREEN_H * 2
    with open(raw, "rb") as f:
        px = struct.unpack_from("<%dH" % (SCREEN_W * SCREEN_H), f.read(fs))

    def unpack(v):
        # 5/6/5 -> 0..255, otherwise the 6-bit green looks larger than red.
        return ((v >> 11) & 31) * 8, ((v >> 5) & 63) * 4, (v & 31) * 8

    def is_bark(v):
        r, g, b = unpack(v)
        return r >= 100 and r > g + 30 and g > b + 20

    def is_snow(v):
        r, g, b = unpack(v)
        return r >= 180 and g >= 180 and b >= 170 and abs(r - g) < 40

    cx = SCREEN_W // 2
    # Trunk: 19 px wide and the same width top to bottom, spanning the gap
    # between the lowest skirt (196) and the snow line (217). Allow a few
    # flakes (and the dim outer shading) in this frame. The cx+-8 pixels only
    # carry bark at this width, and cx+-10 never does: together they pin the
    # width against both thinning back to 15 px and flaring out to 21 px.
    for y in (200, 205, 212, 215):
        bark = sum(is_bark(px[y * SCREEN_W + x]) for x in range(cx - 9, cx + 10))
        assert bark >= 15, "christmas trunk missing/narrowed at y=%d (%d/19 bark)" % (y, bark)
        assert is_bark(px[y * SCREEN_W + cx - 8]), "christmas trunk thinner than 19 px at y=%d" % y
        assert is_bark(px[y * SCREEN_W + cx + 8]), "christmas trunk thinner than 19 px at y=%d" % y
        assert not is_bark(px[y * SCREEN_W + cx - 10]), "christmas trunk flared at y=%d" % y
        assert not is_bark(px[y * SCREEN_W + cx + 10]), "christmas trunk flared at y=%d" % y
    # Snow line sits at 217: bright crest below it, bark above it.
    assert not is_snow(px[216 * SCREEN_W + cx]), "christmas snow line moved up"
    crest = sum(is_snow(px[y * SCREEN_W + cx]) for y in (218, 219, 220, 221, 222))
    assert crest >= 4, "christmas shallow snow drift missing (%d/5 bright)" % crest
    print("christmas self-check: shallow drift at 217, 19 px constant trunk")


def build_host_lvgl(tmp):
    """Compile the LVGL sources once; cache the static archive in build/."""
    os.makedirs(BUILD, exist_ok=True)
    lib = os.path.join(BUILD, "liblvgl_host.a")
    conf = os.path.join(LVCONF, "lv_conf.h")
    # main/idf_component.yml pins the LVGL version; a bump replaces the
    # component sources, so it must invalidate the cached archive too.
    manifest = os.path.join(MAIN, "idf_component.yml")
    newest = max(os.path.getmtime(conf), os.path.getmtime(manifest))
    if os.path.exists(lib) and os.path.getmtime(lib) >= newest:
        return lib

    objdir = os.path.join(tmp, "lvgl_obj")
    os.makedirs(objdir, exist_ok=True)
    srcs = []
    for base, _, files in os.walk(os.path.join(LVGL, "src")):
        srcs += [os.path.join(base, f) for f in files if f.endswith(".c")]
    srcs.sort()

    def compile_one(src):
        obj = os.path.join(objdir, src.replace(os.sep, "_") + ".o")
        run(["clang", "-std=c11", "-O1", "-w"] + LVGL_INC +
            ["-c", src, "-o", obj])
        return obj

    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
        objs = list(pool.map(compile_one, srcs))
    # Many platform sources compile to empty objects under this config;
    # ranlib warns about each, so keep its output out of the way.
    run(["ar", "rcs", lib] + objs, stderr=subprocess.DEVNULL)
    print("built host LVGL: %d sources -> %s" % (len(srcs), lib))
    return lib


def render_weather(tmp, frames):
    exe = os.path.join(tmp, "render_weather")
    lib = build_host_lvgl(tmp)
    cxx = ["clang++", "-std=c++17", "-O2", "-w"] + LVGL_INC
    objs = []
    for src in (os.path.join(GIFGEN, "render_weather.cpp"),
                os.path.join(MAIN, "weather.cpp"),
                os.path.join(STUBS, "esp_stubs.cpp")):
        obj = os.path.join(tmp, os.path.basename(src) + ".o")
        run(cxx + ["-c", src, "-o", obj])
        objs.append(obj)
    for src in (os.path.join(MAIN, "weather_img.c"),
                os.path.join(MAIN, "wx_font20.c"),
                os.path.join(MAIN, "lv_font_ibmplex_115.c"),
                os.path.join(MAIN, "lv_font_ibmplex_64.c"),
                os.path.join(CJSON, "cJSON.c")):
        obj = os.path.join(tmp, os.path.basename(src) + ".o")
        run(["clang", "-std=c11", "-O1", "-w"] + LVGL_INC +
            ["-c", src, "-o", obj])
        objs.append(obj)
    run(["clang++", "-std=c++17", "-O2"] + objs + [lib, "-o", exe])
    raw, made = capture(exe, frames, tmp, "weather")
    encode(raw, "weather", 20, made)


def render_aquarium(tmp, frames):
    exe = os.path.join(tmp, "render_aquarium")
    run(["clang++", "-std=c++17", "-O2",
         "-I", STUBS, "-I", MAIN,
         os.path.join(GIFGEN, "render_aquarium.cpp"),
         os.path.join(MAIN, "gfx.cpp"),
         os.path.join(MAIN, "aquarium.cpp"),
         os.path.join(STUBS, "esp_stubs.cpp"),
         "-o", exe])
    raw, made = capture(exe, frames, tmp, "aquarium")
    encode(raw, "aquarium", 20, made)


def main():
    os.makedirs(OUT, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="aq-gifgen-") as tmp:
        render_aquarium(tmp, 60)
        render_weather(tmp, 60)
        for name, (src, fps, frames) in PAGES.items():
            exe = os.path.join(tmp, "render_" + name)
            run([
                "clang++", "-std=c++17", "-O2",
                "-I", STUBS, "-I", MAIN,
                "-DPAGE=" + src, '-DPAGE_HEADER="%s.h"' % src,
                os.path.join(GIFGEN, "render.cpp"),
                os.path.join(MAIN, "gfx.cpp"),
                os.path.join(MAIN, src + ".cpp"),
                "-o", exe,
            ])
            raw, made = capture(exe, frames, tmp, name)
            if name == "clock":
                check_clock(raw)
            elif name == "christmas":
                check_christmas(raw)
            encode(raw, name, fps, made)
    print("->", OUT)


if __name__ == "__main__":
    sys.exit(main())
