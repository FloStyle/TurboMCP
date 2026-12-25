# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
"""Offline checks of Tools/engine_network_warnings.py: two engine requests are ignored, near misses are not."""
import sys
import unittest

from engine_network_warnings import check_play_reports, unexpected_warnings


def request(pointer="0000019D51FC8C00", error="6 (Could not resolve hostname)", host="datarouter.ol.epicgames.com",
            reason="ConnectionError"):
    return [
        "LogHttp: %s: request failed, libcurl error: %s" % (pointer, error),
        "LogHttp: %s: libcurl info message cache 0 (Could not resolve host: %s)" % (pointer, host),
        "LogHttp: %s: libcurl info message cache 1 (Store negative name resolve for %s:443)" % (pointer, host),
        "LogHttp: %s: libcurl info message cache 2 (shutting down connection #2)" % pointer,
        "LogHttp: %s POST https://%s/datarouter/api/v1/public/data?SessionID=x completed with reason '%s' after 0.06s"
        % (pointer, host, reason),
    ]


def play_report(warnings, errors=0, total=None):
    text = "play check: played for 5.0 s\n%d warning(s) and %d error(s) in the window" % (
        len(warnings) if total is None else total, errors)
    if warnings:
        text += "\n  LogHttp: %d warning(s), 0 error(s)" % len(warnings)
        text += "".join("\n      warn  " + line[len("LogHttp: "):] for line in warnings)
    return text + "\nnext transcript line\n"


class UnexpectedWarnings(unittest.TestCase):
    def test_telemetry_resolve_failure_is_ignored(self):
        self.assertEqual(unexpected_warnings(request()), [])

    def test_two_requests_can_interleave_and_reuse_an_address(self):
        first, second = request(), request(pointer="0000019D51FC9999")
        mixed = [line for pair in zip(first, second) for line in pair]
        self.assertEqual(unexpected_warnings(mixed + request()), [])

    def test_other_host_error_or_reason_stays(self):
        for lines in (request(host="example.com"), request(host="datarouter.ol.epicgames.com.example.com"),
                      request(error="28 (Timeout was reached)"), request(reason="TimedOut")):
            self.assertEqual(unexpected_warnings(lines), lines)

    def test_partial_request_stays(self):
        self.assertEqual(unexpected_warnings(request()[:-1]), request()[:-1])
        self.assertEqual(unexpected_warnings(request()[1:]), request()[1:])

    def test_home_screen_timeout_is_ignored(self):
        known = "LogHttp: HTTP request timed out after 3.00 seconds URL=https://www.google.com/generate_204"
        self.assertEqual(unexpected_warnings([known] + request() + [known]), [])
        for other in (known + "x", known.replace("www.google.com", "example.com"), known.replace("https", "http"),
                      known.replace("LogHttp", "LogNet"), known.replace("timed out after 3.00 seconds", "failed")):
            self.assertEqual(unexpected_warnings([known, other]), [other])

    def test_other_warning_stays(self):
        other = "LogBlueprint: a real warning"
        self.assertEqual(unexpected_warnings(request()[:2] + [other] + request()[2:]), [other])


class PlayReports(unittest.TestCase):
    def test_clean_and_telemetry_reports_pass(self):
        self.assertEqual(check_play_reports(play_report([])), 0)
        self.assertEqual(check_play_reports(play_report(request()) + play_report([])), 5)

    def test_near_misses_fail(self):
        for text in (play_report([], errors=1), play_report(request(), total=6), play_report([], total=10),
                     play_report(request(host="example.com")), "no report"):
            with self.assertRaises(RuntimeError):
                check_play_reports(text)


if __name__ == "__main__":
    result = unittest.main(exit=False).result
    print("RESULT: " + ("PASS" if result.wasSuccessful() else "FAIL"))
    sys.exit(not result.wasSuccessful())
