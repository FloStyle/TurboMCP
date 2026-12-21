#!/usr/bin/env python3
# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
"""B2 and B3 of the Unreal 5.9 audit: image blocks and JSON null in tool answers.

B2. Unreal 5.9 puts each FToolsetImage of a result in its own MCP image block. The
text block comes first. In the text, a reference string replaces each image. A client
that reads only `block["text"]` loses the images, and a client that requires `text` in
every block refuses the answer. Unreal 5.8.4 sends text blocks only.

B3. Unreal 5.9 writes JSON `null` for a null object reference, not the string "None".

The envelopes below copy the shape that ModelContextProtocolToolsetRegistryAdapter.cpp
of 5.9.0-preview-2 builds. No editor is necessary. The transport is a mock.
"""

import importlib.util
import json
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "Tools"))

failures = []


def record(case, ok, detail=""):
    print("  {0} {1}{2}".format("ok  " if ok else "FAIL", case, ("  " + detail) if detail else ""))
    if not ok:
        failures.append(case)


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, str(path))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


PNG = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg=="
URI = "urn:toolresult:SlateInspectorToolset.Screenshot:4f7c2a10-0000-4000-8000-000000000001:/returnValue"


def envelope_59(text, extra_blocks, structured=None, is_error=False):
    result = {"content": [{"type": "text", "text": text}] + list(extra_blocks), "isError": is_error}
    if structured is not None:
        result["structuredContent"] = structured
    return result


class FakeSession:
    """Answers every tools/call with one fixed result."""

    def __init__(self, result):
        self.result = result
        self.calls = 0

    def rpc(self, method, params=None, request_id=1, mutates=None, before_send=None):
        self.calls += 1
        return self.result


def main():
    client = load("tmcp_client", ROOT / "Tools" / "tmcp.py")

    # --- B2: the 5.8.4 shape is unchanged -------------------------------------------------------
    blocks, is_error, media = client.split_content({"content": [{"type": "text", "text": "a"},
                                                                {"type": "text", "text": "b"}]})
    record("5.8 text-only answer keeps every text block in order", blocks == ["a", "b"])
    record("5.8 text-only answer has no media", media == [])
    record("5.8 answer without an error flag is not an error", is_error is False)

    # --- B2: the 5.9 shape keeps the image ------------------------------------------------------
    image = {"type": "image", "mimeType": "image/png", "data": PNG}
    wire = envelope_59(json.dumps({"returnValue": URI}), [image], structured={"returnValue": URI})
    blocks, is_error, media = client.split_content(wire)
    record("5.9 image answer keeps the text block", blocks == [json.dumps({"returnValue": URI})])
    record("5.9 image answer keeps the image block whole", media == [image])
    record("the image data does not leak into the text", PNG not in "".join(blocks))
    line = client.describe_media(image)
    record("the media summary names the type and size, not the data",
           line.startswith("[image image/png") and PNG not in line, line)
    record("a resource link is summarized by its URI",
           client.describe_media({"type": "resource_link", "uri": "file:///x"}) == "[resource_link file:///x]")

    session = FakeSession(wire)
    answer = client.call_structured(session, "Native.Toolset", "Screenshot", requires_result=False)
    record("call_structured gives the media to the caller", answer.media == [image])
    record("call_structured unwraps the text to the reference", answer.unwrapped_text() == URI)
    record("one call sends one request", session.calls == 1)

    # The error flag of the transport reaches the answer. An earlier version passed it in the
    # position of the result argument, where the parsed result then replaced it.
    failed = client.call_structured(FakeSession(envelope_59("boom", [], is_error=True)),
                                    "Native.Toolset", "Screenshot", requires_result=False)
    record("call_structured keeps the transport error flag", failed.is_error is True)

    # Session.call (the text method) still reads only text. A text-only path must not fail on media.
    plain = client.Session.__new__(client.Session)
    plain.rpc = FakeSession(wire).rpc
    try:
        body = client.Session.call(plain, "Native.Toolset", "Screenshot")
        record("the text method accepts an answer with an image block", URI in body, body[:80])
    except Exception as exc:  # noqa: BLE001 - any exception is the failure under test
        record("the text method accepts an answer with an image block", False, repr(exc))

    # A block with no type is text, as in 5.8. A bad answer still shows as a visible failure.
    blocks, _, media = client.split_content({"content": [{"text": "legacy"}]})
    record("a block without a type is read as text", blocks == ["legacy"] and media == [])
    blocks, _, _ = client.split_content({"nothing": True})
    record("an answer without content gives a visible marker", blocks[0].startswith("(no content)"))

    # --- B2: the package consumer accepts the 5.9 shape ------------------------------------------
    consumer = load("package_consumer_under_test", ROOT / "Tools" / "package_consumer.py")
    try:
        text = consumer.call_text(FakeSession(wire), "call_tool", {})
        record("package consumer reads the text of a 5.9 image answer", text == URI, text[:80])
    except Exception as exc:  # noqa: BLE001
        record("package consumer reads the text of a 5.9 image answer", False, repr(exc))
    for label, bad in (("an answer with only an image block",
                        {"content": [image]}),
                       ("an answer with a block that is not an object",
                        {"content": [{"type": "text", "text": "x"}, "raw"]}),
                       ("a text block without text",
                        {"content": [{"type": "text"}]})):
        try:
            consumer.call_text(FakeSession(bad), "call_tool", {})
            record("package consumer refuses %s" % label, False, "no error")
        except ValueError:
            record("package consumer refuses %s" % label, True)

    # --- B3: JSON null instead of the string "None" ----------------------------------------------
    answer = client.StructuredAnswer([json.dumps({"returnValue": None})], None)
    record("a null return value unwraps to the JSON text null", answer.unwrapped_text() == "null")
    nested = {"returnValue": {"Actor": None, "Name": "Cube"}}
    answer = client.StructuredAnswer([json.dumps(nested)], None)
    decoded = json.loads(answer.unwrapped_text())
    record("a null field inside an object stays JSON null", decoded == {"Actor": None, "Name": "Cube"})
    record("a null field is not the string None", decoded["Actor"] != "None")
    blocks, _, media = client.split_content(envelope_59(json.dumps(nested), [], structured=nested))
    record("structured content with null keeps a text-only answer", media == [] and len(blocks) == 1)

    if failures:
        print("RESULT: FAIL ({0} check(s))".format(len(failures)))
        return 1
    print("RESULT: PASS - image blocks and JSON null are handled")
    return 0


if __name__ == "__main__":
    sys.exit(main())
