# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
"""Separate two known engine network warnings from the warnings that a suite must report.

The engine sends its own analytics to datarouter.ol.epicgames.com. When the machine cannot resolve
that host, LogHttp prints several warnings for the one failed request. The editor Home Screen also
checks the connection after a start (SHomeScreen.cpp), and LogHttp prints one warning when that check
times out. The game and TurboMCP did nothing wrong, and a suite cannot prevent the requests. Every
other warning stays unexpected: another URL, another error, or a request that the text shows only in part.
"""
import re

HOST = "https://datarouter.ol.epicgames.com/"
FAILED = re.compile(r"(?:LogHttp: )?([0-9A-Fa-f]{8,16}): request failed, libcurl error: (\d+) \(.*\)")
DETAIL = re.compile(r"(?:LogHttp: )?([0-9A-Fa-f]{8,16}): libcurl info message cache \d+ \(.*\)")
DONE = re.compile(r"(?:LogHttp: )?([0-9A-Fa-f]{8,16}) [A-Z]+ (\S+) completed with reason '(\w+)' after [\d.]+s")
RESOLVE_ERROR = "6"  # CURLE_COULDNT_RESOLVE_HOST
HOME_SCREEN_TIMEOUT = re.compile(
    r"LogHttp: HTTP request timed out after [0-9]+\.[0-9]{2} seconds URL=https://www\.google\.com/generate_204")

TOTALS = re.compile(r"(\d+) warning\(s\) and (\d+) error\(s\) in the window")
CATEGORY = re.compile(r"  (\w+): \d+ warning\(s\), \d+ error\(s\)")
LISTED = "      warn  "


def unexpected_warnings(warnings):
    """The warnings that are neither a telemetry request without its host nor a Home Screen timeout."""
    unexpected = set(range(len(warnings)))
    requests = {}
    for index, text in enumerate(warnings):
        if HOME_SCREEN_TIMEOUT.fullmatch(text):
            unexpected.discard(index)
            continue
        match = FAILED.fullmatch(text)
        if match:
            # The engine can use the address of a finished request again, so each failure starts a group.
            requests[match[1]] = (match[2], [index])
            continue
        match = DETAIL.fullmatch(text)
        if match:
            if match[1] in requests:
                requests[match[1]][1].append(index)
            continue
        match = DONE.fullmatch(text)
        if match and match[1] in requests:
            error, indexes = requests.pop(match[1])
            if error == RESOLVE_ERROR and match[2].startswith(HOST) and match[3] == "ConnectionError":
                unexpected.difference_update(indexes + [index])
    return [warnings[index] for index in sorted(unexpected)]


def check_play_reports(text):
    """Check every ReadTurboMCPPlayCheck report in a transcript. Return the ignored warning count.

    Raises RuntimeError for an error, for an unexpected warning, and for a report that does not list
    all of its warnings.
    """
    lines = text.splitlines()
    starts = [index for index, line in enumerate(lines) if TOTALS.fullmatch(line)]
    if not starts:
        raise RuntimeError("The transcript holds no play check report")
    ignored = 0
    for start in starts:
        totals = TOTALS.fullmatch(lines[start])
        if totals[2] != "0":
            raise RuntimeError("The play check reports errors: " + lines[start])
        listed, category = [], ""
        for line in lines[start + 1:]:
            heading = CATEGORY.fullmatch(line)
            if heading:
                category = heading[1]
            elif line.startswith(LISTED) and category:
                listed.append(category + ": " + line[len(LISTED):])
            else:
                break
        if len(listed) != int(totals[1]):
            raise RuntimeError("The play check lists %d of %s warnings" % (len(listed), totals[1]))
        unexpected = unexpected_warnings(listed)
        if unexpected:
            raise RuntimeError("Unexpected play warnings: " + repr(unexpected))
        ignored += len(listed)
    return ignored
