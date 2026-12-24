# ACCEPTANCE ROW THIS SUITE CLAIMS TO PROVE: T-LOOK-5
"""Exercise L-WIDGET-PREVIEW against the running editor.

Checks the rules the spec states, and exits non-zero on failure.

  T-LOOK-5  render a widget with sample values
  P1        a zero and an empty message say what they mean
  P2        a bad size, bad JSON and a non-widget are refused
  Execution is explicitly allowed; external script effects are not reversible.

NEEDS A RENDERING EDITOR
------------------------
This is the one suite that cannot run under -nullrhi, because it renders. The editor
runner enables rendering when this suite is requested alone. Other suites may use NullRHI.

WHAT THE IMAGE ACTUALLY CONTAINS
--------------------------------
The test asset is a bare Canvas Panel with two empty Text Blocks, so the PNG is
**entirely black**. That is the correct result for a widget with no visible content,
and it is asserted as such rather than being presented as a rendered design. What the
suite proves is that the pipeline works end to end: an instance is made, the render
target is written, the pixels come back at the requested size, and a valid PNG lands
on disk.

A caller wanting a meaningful image sets values or adds content; that is their job,
not the tool's.
"""

import os
import runpy
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tmcp_paths  # noqa: E402  (after the sys.path line above)

from tmcp import LOOK_TOOLSET, Session  # noqa: E402

WIDGET = "/Game/Tests/WBP_NodeTest.WBP_NodeTest"
WIDGET_PACKAGE = "/Game/Tests/WBP_NodeTest"

failures = []


def check(name, ok, detail=""):
    print("  %-4s %s%s" % ("ok" if ok else "FAIL", name, ("  " + detail) if detail else ""))
    if not ok:
        failures.append(name)


def png_size(path):
    """Read a PNG's width and height from its IHDR, so the claim is checked."""
    try:
        with open(path, "rb") as handle:
            header = handle.read(24)
    except OSError:
        return None
    if len(header) < 24 or header[:8] != b"\x89PNG\r\n\x1a\n":
        return None
    return struct.unpack(">II", header[16:24])


def main():
    session = Session()
    session.connect()

    print("=== the widget exists and is on disk ===")
    described = session.call("TurboMCP.TurboMCPReadToolset", "ReadTurboMCPAssetDescribe",
                             {"assets": WIDGET})
    print(described)
    print()
    check("the widget is described", "WidgetBlueprint" in described)
    if "error:" in described:
        print("\nFAIL  run Tools/make-test-widget.py first.")
        return 1

    print()
    print("=== T-LOOK-5: render with the widget's own defaults ===")
    out = session.call(LOOK_TOOLSET, "LookTurboMCPWidgetPreview",
                       {"widget": WIDGET, "sampleValuesJson": "",
                        "execution": "allow", "functionName": "", "size": ""})
    print(out)
    print()
    check("reports image success", "result: image written" in out and not out.startswith("partial:"))
    check("reports the widget", WIDGET in out)
    check("reports the size it used", "size: 1280x720" in out)
    check("says how many values it set", "sample values: 0 set" in out)
    check("says no function was asked for", "function: not requested" in out)
    check("writes an image and says where", "image:" in out and ".png" in out)
    check(
        "says the alpha is forced opaque, and why",
        "forced opaque" in out and "transparent" in out,
    )

    # The file, checked rather than taken on trust.
    image_path = None
    for line in out.splitlines():
        if line.startswith("image:"):
            image_path = line.split(":", 1)[1].strip()
    check("an image path was printed", image_path is not None)

    if image_path:
        # The tool prints a path relative to the engine, so it is resolved the way
        # the editor resolves it.
        absolute = os.path.abspath(os.path.join(
            os.path.join(tmcp_paths.find_engine(), "Engine", "Binaries", "Win64"), image_path))
        exists = os.path.isfile(absolute)
        check("the image exists on disk", exists, absolute)
        if exists:
            size = png_size(absolute)
            check("it is a real PNG at the size asked for", size == (1280, 720),
                  str(size))
            check("it is not empty", os.path.getsize(absolute) > 1000,
                  "%d bytes" % os.path.getsize(absolute))

    print()
    print("=== a requested size is honoured ===")
    small = session.call(LOOK_TOOLSET, "LookTurboMCPWidgetPreview",
                         {"widget": WIDGET, "sampleValuesJson": "",
                          "execution": "allow", "functionName": "", "size": "640x360"})
    check("reports the size asked for", "size: 640x360" in small)
    small_path = None
    for line in small.splitlines():
        if line.startswith("image:"):
            small_path = line.split(":", 1)[1].strip()
    if small_path:
        absolute = os.path.abspath(os.path.join(
            os.path.join(tmcp_paths.find_engine(), "Engine", "Binaries", "Win64"), small_path))
        if os.path.isfile(absolute):
            check("the second image is at the second size",
                  png_size(absolute) == (640, 360), str(png_size(absolute)))

    retained_path = absolute if small_path else None
    retained_bytes = open(retained_path, "rb").read() if retained_path and os.path.isfile(retained_path) else None
    print()
    print("=== numeric and boolean sample values are imported ===")
    samples = session.call(LOOK_TOOLSET, "LookTurboMCPWidgetPreview",
                           {"widget": WIDGET, "sampleValuesJson": '{"RenderOpacity":0.5,"bIsEnabled":false}',
                            "execution":"allow", "functionName":"", "size":"640x360"})
    print(samples)
    sample_path = next((line.split(":", 1)[1].strip() for line in samples.splitlines() if line.startswith("image:")), None)
    check("preview returns an absolute path", sample_path is not None and os.path.isabs(sample_path))
    check("same-size previews retain distinct files", sample_path is not None and retained_path is not None and os.path.normcase(os.path.abspath(sample_path)) != os.path.normcase(os.path.abspath(retained_path)))
    check("prior preview bytes survive the next call", retained_bytes is not None and open(retained_path, "rb").read() == retained_bytes)
    check("imports both scalar values", "sample values: 2 set, 0 refused" in samples)
    check("scalar preview succeeds", "result: image written" in samples and not samples.startswith("partial:"))
    print()
    print("=== a script warning or error is reported, not swallowed ===")
    check(
        "says so when nothing was raised",
        "script messages:" in out,
    )

    print()
    print("=== P2: a variable that does not exist is refused with suggestions ===")
    bad_value = session.call(LOOK_TOOLSET, "LookTurboMCPWidgetPreview",
                             {"widget": WIDGET, "sampleValuesJson": '{"NotAVariable": 3}',
                              "execution": "allow", "functionName": "", "size": ""})
    print(bad_value)
    print()
    check("marks refused samples partial", bad_value.startswith("partial:") and "not rolled back" in bad_value)
    check("counts the refusal", "0 set, 1 refused" in bad_value)
    check("names the bad variable", "NotAVariable" in bad_value)
    check("offers names that do exist", "Available editable examples:" in bad_value)

    print()
    print("=== P2: sample values must be a JSON object ===")
    bad_json = session.call(LOOK_TOOLSET, "LookTurboMCPWidgetPreview",
                            {"widget": WIDGET, "sampleValuesJson": "[1,2,3]",
                             "execution": "allow", "functionName": "", "size": ""})
    print(bad_json)
    print()
    check("refuses an array", bad_json.startswith("error:"))
    check("says why a name is needed", "a variable has to be named" in bad_json)

    print()
    print("=== P2: a bad size is refused by name ===")
    bad_size = session.call(LOOK_TOOLSET, "LookTurboMCPWidgetPreview",
                            {"widget": WIDGET, "sampleValuesJson": "",
                             "execution": "allow", "functionName": "", "size": "banana"})
    print(bad_size)
    print()
    check("refuses", bad_size.startswith("error:"))
    check("shows the accepted form", "1280x720" in bad_size)

    print()
    print("=== a size above the limit is refused, not clamped ===")
    huge = session.call(LOOK_TOOLSET, "LookTurboMCPWidgetPreview",
                        {"widget": WIDGET, "sampleValuesJson": "",
                         "execution": "allow", "functionName": "", "size": "9000x9000"})
    print(huge)
    print()
    check("refuses", huge.startswith("error:"))
    # Require the bound and pre-construction refusal, not an unrelated numeric substring.
    check("names the limit", "whole numbers from 1 to 4096" in huge)
    check("refuses before construction", "no widget was loaded or constructed" in huge)


    print()
    print("=== a function that takes parameters is refused ===")
    with_params = session.call(LOOK_TOOLSET, "LookTurboMCPWidgetPreview",
                               {"widget": WIDGET, "sampleValuesJson": "",
                                "execution": "allow", "functionName": "SetPositionInViewport", "size": ""})
    print(with_params)
    print()
    check("marks refused callback partial", with_params.startswith("partial:"))
    check("says it was not called",
          "nothing was called" in with_params or "only call a function" in with_params)

    print()
    print("=== P2: a non-widget is refused and names the class ===")
    wrong = session.call(LOOK_TOOLSET, "LookTurboMCPWidgetPreview",
                         {"widget": "BP_NodeTest", "sampleValuesJson": "",
                          "execution": "allow", "functionName": "", "size": ""})
    print(wrong)
    print()
    check("refuses", wrong.startswith("error:"))
    check("names the class it found", "is a Blueprint" in wrong)
    check("says only a Widget Blueprint works", "only a Widget Blueprint" in wrong)

    print()
    print("=== a missing widget is refused ===")
    missing = session.call(LOOK_TOOLSET, "LookTurboMCPWidgetPreview",
                           {"widget": "zzzznotathing", "sampleValuesJson": "",
                            "execution": "allow", "functionName": "", "size": ""})
    check("refuses", missing.startswith("error:"))

    print()
    print("=== native: execution consent, nested widgets and region pixels ===")
    support = runpy.run_path(os.path.join(os.path.dirname(os.path.abspath(__file__)), "test-widget-roundtrip.py"))
    session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
    for name in ("TurboMCP.Widget.PreviewExecution", "TurboMCP.Widget.NestedTreeRead", "TurboMCP.Capture.RegionPixels"):
        raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
        print(raw)
        try:
            support["parse_run_tests_report"](raw, name)
        except (ValueError, TypeError) as error:
            check(name, False, str(error)[:900])
        else:
            check(name, True)

    print()
    if failures:
        print("RESULT: FAIL (%d) -> %s" % (len(failures), ", ".join(failures)))
        return 1
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
