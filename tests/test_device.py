#!/usr/bin/env python3
"""On-device regression tests for the Aquarium web portal.

Zero third-party dependencies: stdlib unittest + urllib only. The device must
be running and reachable over HTTP; the firmware-side counterpart is the
read-only /status endpoint in main/wifi_portal.cpp.

    python3 tests/test_device.py --host 192.168.3.125

Environment: AQ_HOST overrides the default host, AQ_SERIAL enables the
optional serial panic check (e.g. /dev/cu.usbmodem144301).
"""
import argparse
import http.client
import json
import os
import re
import sys
import time
import unittest

# http.client connects directly: no HTTP_PROXY interception (502 on this
# machine). /page now answers 204 with no body: the portal's buttons use
# fetch(), so a switch is one short request instead of a 303 plus the whole
# chunked settings page (which fragmented DMA and broke AP auth).

# Order matches README.md and the portal's "device page" button row.
PAGES = [
    "aquarium", "weather", "coderain", "clock", "starfield", "molecules",
    "cube", "heart", "lorenz", "boids", "fireworks", "christmas",
]
STATUS_FIELDS = {
    "page": str,
    "uptime_ms": int,
    "sta_connected": bool,
    "dma_free": int,
    "dma_largest": int,
    "rtcram_free": int,
    "default_free": int,
    "default_largest": int,
    "ap_stations": int,
}


class Device:
    def __init__(self, host, timeout):
        self.host = host
        self.timeout = timeout

    def get_full(self, path):
        conn = http.client.HTTPConnection(self.host, timeout=self.timeout)
        try:
            conn.request("GET", path)
            resp = conn.getresponse()
            return resp.status, resp.read().decode("utf-8", "replace"), dict(resp.getheaders())
        finally:
            conn.close()

    def get(self, path):
        code, body, _ = self.get_full(path)
        return code, body

    def status(self):
        code, body = self.get("/status")
        if code != 200:
            raise AssertionError("/status returned %d: %s" % (code, body[:200]))
        return json.loads(body)

    def set_page(self, name):
        # /page must answer 204 No Content: no redirect, no HTML body. A
        # 303 would reload the ~50-chunk settings page on every switch and
        # fragment DMA (the bug this firmware was fixed for), so accept
        # nothing else here.
        started = time.monotonic()
        code, body, hdrs = self.get_full("/page?p=" + name)
        elapsed = time.monotonic() - started
        if code != 204:
            raise AssertionError("/page?p=%s returned %d: %s" % (name, code, body[:200]))
        if body:
            raise AssertionError("/page?p=%s returned a body: %s" % (name, body[:200]))
        if any(k.lower() == "location" for k in hdrs):
            raise AssertionError("/page?p=%s redirected" % name)
        return elapsed


DEV = None
ARGS = None


class DeviceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            DEV.status()
        except (OSError, ValueError, http.client.HTTPException) as exc:
            raise AssertionError(
                "device unreachable at %s: %s (flash the firmware and check "
                "the STA IP; use --noproxy-equivalent, this script already "
                "bypasses HTTP_PROXY)" % (DEV.host, exc)
            )

    @classmethod
    def tearDownClass(cls):
        # Leave the display on the page under development.
        DEV.set_page("fireworks")

    def test_status_schema(self):
        s = DEV.status()
        for key, typ in STATUS_FIELDS.items():
            self.assertIn(key, s, "missing /status field: " + key)
            self.assertIs(type(s[key]), typ, "wrong type for /status field: " + key)
        self.assertIn(s["page"], PAGES)
        self.assertGreater(s["uptime_ms"], 0)

    def test_root_lists_every_page(self):
        _, body = DEV.get("/")
        for name in PAGES:
            self.assertIn("pg('%s')" % name, body, "missing web button for " + name)

    def test_every_page_switches(self):
        for name in PAGES:
            with self.subTest(page=name):
                DEV.set_page(name)
                self.assertEqual(DEV.status()["page"], name)

    def test_unknown_page_falls_back_to_aquarium(self):
        DEV.set_page("not-a-page")
        self.assertEqual(DEV.status()["page"], "aquarium")

    def test_rapid_switching_does_not_hang_or_reboot(self):
        # Reproduces the historical bug: the weather task held DMA while the
        # web UI switched pages, so the phone's web page hung and AP
        # reassociation failed.
        first = DEV.status()["uptime_ms"]
        for i in range(3 * len(PAGES)):
            name = PAGES[i % len(PAGES)]
            elapsed = DEV.set_page(name)
            # Normal switches are 0.1-0.2 s; transient WiFi/HTTP load can
            # push one past 2 s. A real hang shows up as the 5 s socket
            # timeout or an uptime rollback below, so 3 s still catches it.
            self.assertLess(elapsed, 3.0, "page switch %d (%s) took %.2fs" % (i, name, elapsed))
        s = DEV.status()
        self.assertEqual(s["page"], PAGES[(3 * len(PAGES) - 1) % len(PAGES)])
        self.assertGreaterEqual(s["uptime_ms"], first, "uptime went backwards: device rebooted")
        # AP auth/DHCP needs a contiguous ~1.7 KB DMA block (the WiFi static
        # rx buffer). Rapid switching must never fragment the heap below it.
        self.assertGreaterEqual(
            s["dma_largest"], 1700,
            "DMA too fragmented after rapid switching: largest=%d" % s["dma_largest"],
        )

    def test_animation_pages_keep_dma_headroom(self):
        # Regression for "AP won't connect / phone gets no IP": on the C6
        # every RAM-type heap has MALLOC_CAP_DMA, so a plain malloc of the
        # fireworks particle pool (7.7 KB) or christmas state leaves only
        # ~4.9 KB DMA and starves AP auth/DHCP. Both must live in RTCRAM
        # (LPRAM), the only type without the DMA cap.
        DEV.set_page("aquarium")
        time.sleep(1.0)
        base = DEV.status()["dma_free"]
        for name in ("fireworks", "christmas"):
            with self.subTest(page=name):
                DEV.set_page(name)
                time.sleep(1.0)
                # Same transient DMA dips as the weather test: wait for a
                # stable reading before asserting the page did not take DMA.
                s = self.wait_for(lambda v: v["dma_free"] >= base - 1500, 6.0)
                self.assertEqual(s["page"], name)
                self.assertGreaterEqual(
                    s["dma_free"], base - 1500,
                    "%s ate DMA that AP auth/DHCP needs: base=%d now=%d"
                    % (name, base, s["dma_free"]),
                )

    def wait_for(self, predicate, timeout):
        deadline = time.monotonic() + timeout
        while True:
            s = DEV.status()
            if predicate(s) or time.monotonic() >= deadline:
                return s
            time.sleep(0.5)

    def wait_for_rtcram(self, baseline, timeout=8.0):
        # A fetch in flight can hold the task up to the 5 s HTTP timeout
        # before it suspends itself and weather_service() frees the buffers.
        return self.wait_for(lambda s: s["rtcram_free"] >= baseline - 500, timeout)

    def test_weather_page_keeps_dma_and_releases_rtcram(self):
        # The 2 KB task stack now lives in RTCRAM via xTaskCreateStatic, so
        # opening this page must NOT cost DMA, and stack/TCB/response buffer
        # must go back to LPRAM when the page closes.
        if not DEV.status()["sta_connected"]:
            self.skipTest("no STA connection, so the weather task never starts")
        DEV.set_page("aquarium")
        time.sleep(1.5)
        base = DEV.status()
        DEV.set_page("weather")
        time.sleep(1.5)
        # With an Amap key configured the fetch task really runs, and its
        # DNS/HTTP allocations legitimately take ~3 KB of DMA while the page
        # is open (see README). Allow that transient here; the recovery
        # assertions and the RTCRAM check below still catch a real leak or a
        # stack/buffer falling back to the DMA heap.
        _, root = DEV.get("/")
        fetch_dma = 4500 if re.search(
            r'name="wxkey"[^>]*value="[^"]+"', root) else 1500
        during = self.wait_for(
            lambda s: s["dma_free"] >= base["dma_free"] - fetch_dma, 6.0)
        self.assertEqual(during["page"], "weather")
        self.assertGreaterEqual(
            during["dma_free"], base["dma_free"] - fetch_dma,
            "weather page still ate DMA: base=%d now=%d"
            % (base["dma_free"], during["dma_free"]),
        )
        self.assertLess(
            during["rtcram_free"], base["rtcram_free"] - 1000,
            "weather task did not take its RTCRAM stack/buffer: base=%d now=%d"
            % (base["rtcram_free"], during["rtcram_free"]),
        )
        DEV.set_page("aquarium")
        s = self.wait_for_rtcram(base["rtcram_free"])
        self.assertEqual(s["page"], "aquarium")
        self.assertGreaterEqual(
            s["dma_free"], base["dma_free"] - 1500,
            "DMA did not recover after closing weather: base=%d now=%d largest=%d"
            % (base["dma_free"], s["dma_free"], s["dma_largest"]),
        )
        self.assertGreaterEqual(s["dma_largest"], 6000, "DMA heap too fragmented")
        self.assertGreaterEqual(
            s["rtcram_free"], base["rtcram_free"] - 500,
            "weather task leaked RTCRAM: base=%d now=%d"
            % (base["rtcram_free"], s["rtcram_free"]),
        )

    def test_weather_task_restart_does_not_leak_rtcram(self):
        # Repeatedly create/delete the static task: each cycle must return its
        # RTCRAM stack + TCB, otherwise LPRAM drains and fireworks falls back
        # to the DMA heap.
        DEV.set_page("aquarium")
        time.sleep(1.5)
        base = DEV.status()["rtcram_free"]
        for i in range(3):
            with self.subTest(cycle=i):
                DEV.set_page("weather")
                time.sleep(1.0)
                DEV.set_page("aquarium")
                s = self.wait_for_rtcram(base)
                self.assertEqual(s["page"], "aquarium")
                self.assertGreaterEqual(
                    s["rtcram_free"], base - 500,
                    "cycle %d leaked RTCRAM: base=%d now=%d"
                    % (i, base, s["rtcram_free"]),
                )

    def test_weather_reopen_does_not_refetch(self):
        # Regression for the fetch deadline surviving task restarts. Once a
        # fetch cycle has run, reopening the page must NOT allocate the 2 KB
        # RTCRAM response buffer again: that would mean another DNS/HTTP
        # burst (IP adcode + live weather) on every switch, which churns
        # lwIP/DMA allocations down to <1.7 KB and breaks AP auth.
        if not DEV.status()["sta_connected"]:
            self.skipTest("no STA connection, so the weather task never starts")
        DEV.set_page("aquarium")
        time.sleep(1.5)
        base = DEV.status()["rtcram_free"]
        # Warm-up cycle: the first fetch sets the 15 min / 60 s deadline.
        DEV.set_page("weather")
        time.sleep(2.0)
        DEV.set_page("aquarium")
        self.wait_for_rtcram(base)
        for i in range(3):
            with self.subTest(cycle=i):
                DEV.set_page("weather")
                time.sleep(0.8)
                s = DEV.status()
                # Task stack (2048 B) + TCB only; no 2048 B response buffer.
                self.assertGreaterEqual(
                    s["rtcram_free"], base - 3000,
                    "cycle %d refetched (response buffer allocated): base=%d now=%d"
                    % (i, base, s["rtcram_free"]),
                )
                self.assertGreaterEqual(s["dma_largest"], 1700,
                                        "cycle %d fragmented DMA" % i)
                DEV.set_page("aquarium")
                self.wait_for_rtcram(base)

    def test_status_is_read_only(self):
        before = DEV.status()["page"]
        DEV.get("/status")
        DEV.get("/status")
        self.assertEqual(DEV.status()["page"], before)

    def test_serial_has_no_panic(self):
        port = os.environ.get("AQ_SERIAL")
        if not port:
            self.skipTest("set AQ_SERIAL / --serial to enable")
        try:
            import serial
        except ImportError:
            self.skipTest("pyserial not installed")
        with serial.Serial(port, 115200, timeout=1) as s:
            end = time.monotonic() + 4.0
            text = ""
            while time.monotonic() < end:
                text += s.readline().decode("utf-8", "replace")
        for bad in ("Guru Meditation", "panic", "Task watchdog got triggered"):
            self.assertNotIn(bad, text, "serial log contains: " + bad)


def main():
    global DEV, ARGS
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default=os.environ.get("AQ_HOST", "192.168.3.125"))
    parser.add_argument("--timeout", type=float, default=5.0)
    parser.add_argument("--serial", default=os.environ.get("AQ_SERIAL"))
    ARGS, rest = parser.parse_known_args()
    if ARGS.serial:
        os.environ["AQ_SERIAL"] = ARGS.serial
    DEV = Device(ARGS.host, ARGS.timeout)
    result = unittest.main(argv=[sys.argv[0], "-v"] + rest, exit=False).result
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main())
