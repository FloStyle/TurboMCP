"""Check explicit Replace, semantic staleness, exact retained state and undo."""
import re
import runpy
from pathlib import Path
from tmcp import Session

# The editor Home Screen checks the connection after a start (SHomeScreen.cpp). On a slow network the
# HTTP module logs this one warning while the first suite of a request runs. It is not a TurboMCP
# result, so the suite ignores this exact warning: category, text and URL. Any other warning fails.
HOME_SCREEN_TIMEOUT = re.compile(
    r"LogHttp: HTTP request timed out after [0-9]+\.[0-9]{2} seconds URL=https://www\.google\.com/generate_204")


def unexpected(warnings):
    return [warning for warning in warnings if not HOME_SCREEN_TIMEOUT.fullmatch(warning)]


# Check the filter before the run, so that a change of the pattern cannot widen it without notice.
if unexpected(["LogHttp: HTTP request timed out after 3.00 seconds URL=https://www.google.com/generate_204"]):
    raise RuntimeError("the Home Screen timeout filter does not match the engine warning")
for other in ("LogHttp: HTTP request timed out after 3.00 seconds URL=https://www.google.com/generate_204x",
              "LogHttp: HTTP request timed out after 3.00 seconds URL=https://example.com/generate_204",
              "LogNet: HTTP request timed out after 3.00 seconds URL=https://www.google.com/generate_204",
              "LogHttp: HTTP request failed URL=https://www.google.com/generate_204"):
    if unexpected([other]) != [other]:
        raise RuntimeError("the Home Screen timeout filter ignores another warning: " + other)

support = runpy.run_path(str(Path(__file__).with_name("test-widget-roundtrip.py")))
name = "TurboMCP.Replace.LinkedRetention"
session = Session()
session.connect()
session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
print(raw)
entry, report = support["parse_run_tests_report"](raw, name)
remaining = unexpected(entry["warnings"])
if len(remaining) != len(entry["warnings"]):
    print("Ignored %d Home Screen connection timeout warning(s) of the engine" % (len(entry["warnings"]) - len(remaining)))
if remaining:
    raise RuntimeError("Unexpected native warnings: " + repr(remaining))
print("RESULT: PASS")
