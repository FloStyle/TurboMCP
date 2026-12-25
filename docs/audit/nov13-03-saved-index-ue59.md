# NOV13-03 saved index search on Unreal 5.9.0

[Field report reconciliation](field-reports/nov14-placement-and-search-reconciliation.md)

Date: 2026-12-24. Issue [#12](https://github.com/FloStyle/TurboMCP/issues/12). The first version of this record (2026-12-21) was a source review with a proposal. This version records the implementation on the branch `fix/v21b-index` and corrects the facts that the implementation checked again. The engine is the tag `5.9.0-release` (commit `3eff6772`). Paths are relative to `Engine/` of `C:/Dev/UE_5.9`.

State: implemented, and not accepted. The owner accepts or rejects the branch as a whole. The branch uses the proposed option for each of the three [owner decisions](#owner-decisions).

## Question

`ReadTurboMCPNodeFind` skips an unloaded Blueprint when its hard dependency closure has a map, a redirector, missing metadata or more than 2048 packages (`NodeSearchLoadBlocker` in `TurboMCPNodeResolve.cpp`). The skip keeps the rule "no map load". The question: can the saved Find-in-Blueprints (FiB) tag in the Asset Registry give search evidence for a skipped asset, with no load of any package?

Answer: yes, as unconfirmed candidates, with a plugin parser of the tag.

## Facts of the 5.9.0 source

`FindInBlueprintManager.cpp` is in `Source/Editor/Kismet/Private`. `Text.cpp` and `TextHistory.cpp` are in `Source/Runtime/Core/Private/Internationalization`.

| # | Fact | Evidence |
| --- | --- | --- |
| F1 | The FiB API is the same as on 5.8.4. 5.9.0 adds no public API for a search of an unloaded Blueprint. | `Source/Editor/Kismet/Public/FindInBlueprintManager.h`: `GetSearchDataForAssetPath`, `ProcessEncodedValueForUnloadedBlueprint`, `ConvertJsonStringToObject` |
| F2 | No native 5.9.0 tool searches unloaded Blueprints. `BlueprintToolset.FindNodeReferences` and `BlueprintDslToolset.FindNodeReferences` search one graph of a loaded Blueprint. | `Plugins/Experimental/Toolsets/BlueprintToolsets/Source/BlueprintToolsets/Private` |
| F3 | The format code is file-local. `FiBSerializationHelpers` is a namespace in the `.cpp` file, not an exported API. | `FindInBlueprintManager.cpp` line 329 |
| F4 | The engine takes the text layout from the custom versions of the package file. The tag does not state its layout. | `FindInBlueprintManager.cpp` lines 414 to 453 |
| F5 | `ConvertJsonStringToObject` stops the editor on bad version data: `checkf` at line 3693. | `FindInBlueprintManager.cpp` lines 3675 to 3725 |
| F6 | `DecodeFromStream` allocates the size that the tag states, with no upper limit and no sign check. | `FindInBlueprintManager.cpp` lines 363 to 376 |
| F7 | The lookup table holds `FText` values. A string table `FText` reads with `EStringTableLoadingPolicy::FindOrLoad`, so a decode can load a string table asset. | `TextHistory.cpp` line 2558 |
| F8 | The saved tag can be old or empty. The tag code uses `QuerySingleBlueprint` with `bRebuildSearchData = false`. A missing cache entry gives an empty tag. | `Source/Runtime/Engine/Private/Blueprint.cpp` lines 1112 to 1123 |
| F9 | Corrected. The tag holds node titles, native names, short class names, node GUIDs, comments, pin display names and default text. A native name is the function name of a call or of an event. `ReadTurboMCPNodeFind` also matches variable names and raw pin names, so the two field sets are different. | `Source/Runtime/Engine/Private/EdGraph/EdGraphNode.cpp` line 923, `Source/Editor/BlueprintGraph/Private/K2Node_CallFunction.cpp` line 3485 |
| F10 | New. Most tags hold format texts (`FText::Format`), because node titles use them. A reader of the culture-invariant and base types only, as the proposal said, refuses 864 of 1255 engine Blueprints. | [Survey](#survey-of-the-engine-content) |
| F11 | New. The value of the tag is not a plain read. `FAssetTagValueRef::GetValue` resolves a value that looks like a text macro, and `LOCTABLE` can load a string table asset. `GetStorageString` returns the raw value. | `Source/Runtime/CoreUObject/Private/AssetRegistry/AssetDataTagMap.cpp` line 1883 |
| F12 | New. `TJsonReader` on an `FBufferReader` stops the editor on a text that ends in a backslash: the reader reads the escaped character with no end check, and the archive has a `check`. | `Source/Runtime/Json/Public/Serialization/JsonReader.h`, `ParseStringToken`; `Source/Runtime/Core/Public/Serialization/BufferReader.h`, `Serialize` |
| F13 | New. The editor writes each JSON name and string as a decimal index into the lookup table. Five engine Blueprints have an older form with plain strings. | `FFindInBlueprintJsonWriter::WriteTextValue`; the survey |
| F14 | New. A version field below 1 is not possible in the tag `FiBData`. Data without a version uses the tag `FiB`. | `FindInBlueprintManager.cpp` lines 2253 to 2290 and 3696 |
| F15 | New. A saved title is the list title. For a function call with no `DisplayName` it can be the raw name `PrintText`, not `Print Text`. So a quoted phrase can match a loaded node and not its saved title. Separate words match both forms. | `Source/Editor/UnrealEd/Private/ObjectTools.cpp`, `GetUserFacingFunctionName`; `Source/Editor/BlueprintGraph/Private/K2Node_CallFunction.cpp` lines 604 to 614 |

## Simpler routes, and why the branch does not use them

| Route | Result |
| --- | --- |
| Engine decoder behind a version check | Not safe: F5, F6 and F7. |
| Engine `FText` reader behind an archive that refuses each `FName` | This archive stops the string table load, because the table ID is an `FName`. It is still not safe for a damaged tag. The engine reads the argument count of a format text and allocates it with no limit. Nested texts have no depth limit. |
| Text form of `FText` (`FTextStringHelper`) | It does not read the binary table. Its `LOCTABLE` form can load. |
| Engine JSON reader for the last part | Not safe: F12. A document tree also has no depth limit. |
| Custom versions from the package file (the proposal) | Not necessary, see [Text layouts](#text-layouts). The removal saves one file read for each skipped asset. |

## Implementation

`TurboMCPSavedSearchIndex.cpp` holds the reader and the answer rows. `ReadTurboMCPNodeFind` calls it only for an asset that it skipped.

1. Read the tag `FiBData` with `GetAssetByObjectPath(Path, true)` and `GetStorageString`.
2. Refuse an empty tag, a tag above 8 388 608 characters, a version outside 1 to `FIB_VER_LATEST`, and a table size that is negative or larger than the remaining tag.
3. Read the lookup table. Each length and count has a check against the remaining bytes before an allocation or a read.
4. Walk the JSON part once, with no document tree. The depth limit is 64. Refuse each form that the engine does not write.
5. Match the words on the fields of F9. The filters for graph, class, mode and literals apply.

### Text layouts

Saved packages use four layouts of the lookup table. The reader tries the newest layout first. A layout fits only when the indexes are 0, 1, 2 and so on, and the last text ends at the last byte. So the bytes decide, not the custom versions of the package. This rule is also correct for a package that an editor saved again with an old cached tag.

### Text types

| Type | Reader |
| --- | --- |
| Culture-invariant, base | Uses the source string, not the translation |
| Named, ordered and argument format | Replaces each argument name with its value. At most 64 arguments, 8 levels and 1024 characters of result. An argument modifier such as `plural` stays as text. |
| Transform to upper or lower case | Uses the source text, because the search ignores case |
| String table entry | Refuses the asset |
| Number, percent, currency, date, time, text generator | Refuses the asset. The survey found none. |

### Answer

| Field | Content |
| --- | --- |
| `saved_index_candidates` | One row for each skipped asset with a match: `asset`, `matched_nodes`, `nodes`, `tag_version`, `package_file_time`. `nodes` holds the first 5 nodes with `node_guid`, `graph`, `title`, `class` and `matched_fields`. `CountOnly` leaves `nodes` empty. |
| `saved_index_gaps` | One row for each skipped asset that the reader refused: `asset` and `reason` |
| `saved_index_assets_read_this_page` | The number of skipped assets with a readable tag |
| `skipped`, `matches_so_far`, `scan_finished`, `complete` | No change. A candidate never counts as a match and never makes a scan complete. |

The text format has one `saved index candidate:` or `saved index gap:` line for each such row. A page with no skipped asset has no new line. A readable tag with no match gives no row, and this is not a negative result (F8, F9).

### Cost

- The reader runs only for a skipped asset, so for at most 16 assets on each page.
- The time and the memory are linear in the tag length.
- A page ends early when it read 8 388 608 tag characters, or when the next row can pass the output limit of 24 000 characters. The cursor continues with the next asset.
- The package file time needs one file status read for each candidate.

### Limits

- A title or a comment of a Blueprint that changed after its last index run can be missing or old.
- The construction script graph has the name `ConstructionScript` in the tag. The reader also accepts `UserConstructionScript`.
- The search supports at most 64 terms. With more terms, each skipped asset is a gap.

## Survey of the engine content

A script read the `FiBData` tag of each package in `Engine/Content` and `Engine/Plugins` of the 5.9.0 source tree on 2026-12-24. The script uses the same layout rules as the reader.

| Item | Count |
| --- | --- |
| Tags with content | 1255 |
| Lookup tables that one of the layouts reads to the last byte | 1255 |
| Newest layout / without developer notes / oldest layout | 159 / 1073 / 23 |
| Tags with at least one format text | 864 |
| Tags with a string table, number, date or generator text | 0 |
| Tags with plain strings in the JSON part (a gap) | 5 |
| Largest tag | 1 968 735 characters |

## Test

`Tools/test-node-search-json.py` runs both C++ automation tests.

- `TurboMCP.Read.SavedSearchTag`: fields and filters on a tag that the engine writer makes, each text type, the older layouts, bad versions, sizes, counts, lengths, depths and JSON forms, truncated tags, and 3000 tags with changed characters.
- `TurboMCP.Read.SavedSearchSkippedAssets`: a saved map, a redirector to the map, and three saved Blueprints that refer to the redirector. The engine refuses to save a Blueprint with a direct reference to another map. One is a candidate, one has a string table text, one has an empty tag. The test checks the rows, the counts, that no asset loads, and that no fixture package is in memory after the search.

At each engine upgrade, run both tests. The first test uses the engine writer, so it fails when a text layout changes.

## Owner decisions

The branch uses the proposed option for each decision.

1. Candidate rows in `ReadTurboMCPNodeFind`: the branch adds them. The other option keeps the skip and its reason as the only answer.
2. A plugin parser of engine text serialization, with a test at each engine upgrade: the branch adds it.
3. An asset with a string table text in its tag: the branch refuses it as a gap. The other option accepts the load of a string table asset.

If the owner rejects the branch, the 2.1.0 contract stays: a skipped asset is a counted gap with a reason, and an empty result with skips is not a negative result.
