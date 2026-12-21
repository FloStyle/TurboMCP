"""B2 and B3 of the Unreal 5.9 audit, over real MCP on the running editor.

Tools/test-mcp-media-blocks.py checks the client against copied envelopes, with no editor. This
suite checks the real answers of a 5.9 editor:

B2. 5.9 puts each FToolsetImage of a result in an image block after the text block. The native
    `Screenshot` of the Slate inspector toolset returns an FToolsetImage. The suite reads the raw
    answer, checks the block order and the image data, and checks that `tmcp.py` keeps the image.
    No TurboMCP tool returns an FToolsetImage: `LookTurboMCPCapture` writes a PNG file and returns
    text. The suite checks that its answer has text blocks only.

B3. 5.9 writes JSON `null` for a function with no return value. The native
    `ToggleWidgetAsVariable` returns nothing. The suite reads the raw answer and checks that the
    client gives the text `null`, and that the flag changed.

The suite creates one Widget Blueprint under /Game/Tests and does not save it.
"""

import base64
import json
import re
import sys
import uuid
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import tmcp  # noqa: E402
from tmcp import LOOK_TOOLSET, Session  # noqa: E402

UMG = "UMGEditor.WidgetBlueprintEditorSubsystem"
BLUEPRINT = "/Game/Tests/BP_NodeTest.BP_NodeTest"
GRAPH = "EventGraph"
SIGNATURES = {"image/png": b"\x89PNG\r\n\x1a\n", "image/jpeg": b"\xff\xd8\xff"}

failures = []


def check(name, ok, detail=""):
    print("  %-4s %s%s" % ("ok" if ok else "FAIL", name, ("  " + detail) if detail else ""))
    if not ok:
        failures.append(name)


def raw_call(session, toolset, tool, args, mutates):
    """The raw tools/call result of one tool, before any client parsing."""
    return session.rpc("tools/call", {"name": "call_tool", "arguments": {
        "toolset_name": toolset, "tool_name": tool, "arguments": args}}, 2, mutates=mutates)


def kinds(result):
    return [block.get("type", "text") if isinstance(block, dict) else type(block).__name__
            for block in (result or {}).get("content") or []]


def slate_toolset(session):
    """The registry name of the Slate inspector toolset, from list_toolsets."""
    listing = session.rpc("tools/call", {"name": "list_toolsets", "arguments": {}}, mutates=False) or {}
    text = "\n".join(block.get("text", "") for block in listing.get("content") or [] if isinstance(block, dict))
    names = sorted(set(re.findall(r"[A-Za-z0-9_]*SlateInspector[A-Za-z0-9_]*\.[A-Za-z0-9_]+", text)))
    print("  Slate inspector toolsets in list_toolsets: %s" % names)
    return names[0] if names else None


def check_b2(session):
    print("=== B2: an FToolsetImage result ===")
    toolset = slate_toolset(session)
    check("list_toolsets names the Slate inspector toolset", toolset is not None)
    if toolset is None:
        return
    result = raw_call(session, toolset, "Screenshot", {"ref": ""}, mutates=False)
    order = kinds(result)
    print("  raw block types: %s, isError=%s" % (order, (result or {}).get("isError")))
    check("the screenshot answer is not an error", not (result or {}).get("isError"))
    check("the first block is the text block", order[:1] == ["text"], str(order))
    images = [block for block in (result or {}).get("content") or []
              if isinstance(block, dict) and block.get("type") == "image"]
    check("the answer has one image block", len(images) == 1, str(order))
    check("every image block comes after the text block",
          bool(images) and all(kind != "text" for kind in order[1:]), str(order))
    if not images:
        return
    image = images[0]
    text = result["content"][0].get("text", "")
    mime = image.get("mimeType", "")
    data = image.get("data", "")
    try:
        payload = base64.b64decode(data, validate=True)
    except ValueError:
        payload = b""
    print("  image: %s, %d base64 chars, %d bytes" % (mime, len(data), len(payload)))
    signature = SIGNATURES.get(mime)
    check("the image block has a known image type", signature is not None, mime)
    check("the image data is valid base64 of that type",
          signature is not None and payload.startswith(signature))
    uri = ((image.get("_meta") or {}).get("uri")) or ""
    print("  image uri: %s" % uri)
    check("the image block names its slot URI", uri.startswith("urn:"), uri)
    check("the text block holds the same URI in place of the image", bool(uri) and uri in text, text[:200])
    check("the text block does not hold the image data", data[:64] not in text)

    blocks, is_error, media = tmcp.split_content(result)
    check("split_content keeps the image block whole", media == [image])
    check("split_content keeps the text block", blocks == [text])
    check("the media summary has no image data", data[:64] not in tmcp.describe_media(image),
          tmcp.describe_media(image))
    answer = tmcp.call_structured(session, toolset, "Screenshot", {"ref": ""}, mutates=False,
                                  requires_result=False)
    check("call_structured gives one image block to the caller",
          len(answer.media) == 1 and answer.media[0].get("type") == "image")
    check("call_structured keeps the URI in the text", "urn:" in answer.unwrapped_text(),
          answer.unwrapped_text()[:200])
    body = session.call(toolset, "Screenshot", {"ref": ""}, mutates=False)
    check("the text method accepts the image answer", "urn:" in body and data[:64] not in body, body[:200])


def check_turbomcp_look(session):
    print("=== B2: the TurboMCP Look capture ===")
    result = raw_call(session, LOOK_TOOLSET, "LookTurboMCPCapture",
                      {"asset": BLUEPRINT, "graphName": GRAPH, "mode": "", "target": "", "size": ""}, mutates=False)
    order = kinds(result)
    text = "\n".join(block.get("text", "") for block in (result or {}).get("content") or [] if isinstance(block, dict))
    print("  raw block types: %s" % order)
    check("the TurboMCP capture answers with text blocks only", bool(order) and set(order) == {"text"}, str(order))
    check("the TurboMCP capture names the PNG file", re.search(r"image: .+\.png", text) is not None, text[:300])


def check_b3(session):
    print("=== B3: a function with no return value ===")
    package = "/Game/Tests/WBP_MediaRuntime_" + uuid.uuid4().hex[:8]
    name = package.rsplit("/", 1)[-1]
    asset = "%s.%s" % (package, name)
    created = session.call(UMG, "CreateWidgetBlueprint", {
        "folderPath": package.rsplit("/", 1)[0], "assetName": name,
        "parentClass": {"refPath": "/Script/UMG.UserWidget"}})
    check("the native tool creates the Widget Blueprint", asset in created, created[:200])
    root = session.call(UMG, "CreateAndAddWidget", {
        "widgetBlueprint": {"refPath": asset}, "widgetClass": {"refPath": "/Script/UMG.CanvasPanel"},
        "widgetDisplayName": "RootCanvas"})
    check("the native tool adds the root canvas", "RootCanvas" in root, root[:200])
    try:
        root_ref = json.loads(root)["widget"]["refPath"]
    except (ValueError, KeyError, TypeError):
        root_ref = None
    title = session.call(UMG, "CreateAndAddWidget", {
        "widgetBlueprint": {"refPath": asset}, "widgetClass": {"refPath": "/Script/UMG.TextBlock"},
        "widgetDisplayName": "TitleText", "parentWidget": {"refPath": root_ref}})
    check("the native tool adds the text widget", "TitleText" in title, title[:200])

    args = {"widgetBlueprint": {"refPath": asset}, "widget": {"refPath": asset + ":WidgetTree.TitleText"},
            "bIsVariable": True}
    result = raw_call(session, UMG, "ToggleWidgetAsVariable", args, mutates=True)
    print("  raw answer: %s" % json.dumps(result)[:400])
    check("the toggle answer is not an error", not (result or {}).get("isError"))
    check("the toggle answer is one text block", kinds(result) == ["text"], str(kinds(result)))
    text = ((result or {}).get("content") or [{}])[0].get("text", "")
    try:
        value = json.loads(text)
        parsed = True
    except ValueError:
        value, parsed = None, False
    if isinstance(value, dict) and set(value) == {"returnValue"}:
        value = value["returnValue"]
    check("the raw text is JSON null", parsed and value is None, text[:120])
    check("the raw text is not the string None", text.strip() not in ("None", '"None"'), text[:120])
    blocks, is_error, media = tmcp.split_content(result)
    answer = tmcp.StructuredAnswer(blocks, None, is_error, tool="ToggleWidgetAsVariable", toolset=UMG, media=media)
    check("the client unwraps the answer to the text null", answer.unwrapped_text() == "null",
          repr(answer.unwrapped_text()[:80]))
    check("the client sees no error and no media", not answer.is_error and answer.media == [])

    # A second call through the client methods. The flag is already set, so the call changes nothing.
    structured = tmcp.call_structured(session, UMG, "ToggleWidgetAsVariable", args, mutates=True, requires_result=False)
    check("call_structured keeps the null answer", structured.unwrapped_text() == "null",
          repr(structured.unwrapped_text()[:80]))
    body = session.call(UMG, "ToggleWidgetAsVariable", args, mutates=True)
    check("the text method keeps the null answer", body.strip() == "null", repr(body[:80]))

    tree = session.call(UMG, "GetWidgets", {"widgetBlueprint": {"refPath": asset}})
    try:
        widgets = json.loads(tree).get("widgets", [])
    except (ValueError, AttributeError):
        widgets = []
    flag = next((w.get("bIsVariable") for w in widgets
                 if str(w.get("widget", {}).get("refPath", "")).endswith(".TitleText")), None)
    check("the null answer is a success: TitleText is a variable", flag is True, "bIsVariable=%s" % flag)


def main():
    session = Session()
    session.connect()
    check_b2(session)
    print()
    check_turbomcp_look(session)
    print()
    check_b3(session)
    print()
    if failures:
        print("RESULT: FAIL (%d) -> %s" % (len(failures), ", ".join(failures)))
        return 1
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
