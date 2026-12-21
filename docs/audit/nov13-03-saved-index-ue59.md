# NOV13-03 saved index search on Unreal 5.9.0

[Field report reconciliation](field-reports/nov14-placement-and-search-reconciliation.md)

Date: 2026-12-21. Issue [#12](https://github.com/FloStyle/TurboMCP/issues/12). This record is a source review of the engine tag `5.9.0-release` (commit `3eff6772`). It changes no code. Paths are relative to `Engine/` of `C:/Dev/UE_5.9`.

Decision: the 2.1.0 tracker work does not implement a saved index reader. Source reading found no bounded route that has no load. This record gives the design and its size, so that the owner can approve or reject it.

## Question

`ReadTurboMCPNodeFind` skips an unloaded Blueprint when its hard dependency closure has a map, a redirector, missing metadata or more than 2048 packages (`NodeSearchLoadBlocker` in `TurboMCPNodeResolve.cpp`). The skip keeps the rule "no map load". The question: can the saved Find-in-Blueprints (FiB) tag in the Asset Registry give search evidence for a skipped asset, with no load of any package?

## Facts of the 5.9.0 source

| # | Fact | Evidence |
| --- | --- | --- |
| F1 | The FiB API is the same as on 5.8.4. 5.9.0 adds no public API for a search of an unloaded Blueprint. | `Source/Editor/Kismet/Public/FindInBlueprintManager.h`: `GetSearchDataForAssetPath` (line 558), `ProcessEncodedValueForUnloadedBlueprint` (line 611), `ConvertJsonStringToObject` (line 724) |
| F2 | No native 5.9.0 tool searches unloaded Blueprints. `BlueprintToolset.FindNodeReferences` and `BlueprintDslToolset.FindNodeReferences` search one graph of a loaded Blueprint. The DSL tools refuse a map package. | `Plugins/Experimental/Toolsets/BlueprintToolsets/Source/BlueprintToolsets/Private/BlueprintToolset.cpp` line 2698, `BlueprintDslToolset.cpp` line 805, `Private/Tests/BlueprintDslMapGuardTest.cpp` |
| F3 | The version checks are file-local. `FiBSerializationHelpers` is a namespace in the `.cpp` file, not an exported API. A plugin must copy the format code. | `Source/Editor/Kismet/Private/FindInBlueprintManager.cpp` line 329 |
| F4 | The custom versions of the encoded text come from the package file. The helper opens the package file and reads its `FPackageFileSummary`. This read loads no object. | `FindInBlueprintManager.cpp` lines 414 to 453 |
| F5 | `ConvertJsonStringToObject` stops the editor on bad version data: `checkf` at line 3693, then `ensureMsgf` on a version mismatch. A caller must check the version before the call. | `FindInBlueprintManager.cpp` lines 3675 to 3725 |
| F6 | The size of the text lookup table comes from the tag. `DecodeFromStream` allocates that size plus one character with no upper limit and no sign check. | `FindInBlueprintManager.cpp` lines 363 to 376 |
| F7 | The lookup table holds `FText` values. A string table `FText` reads with `EStringTableLoadingPolicy::FindOrLoad`, so a decode can load a string table asset. | `Source/Runtime/Core/Private/Internationalization/TextHistory.cpp` line 2558 |
| F8 | The saved tag can be old or empty. Blueprint save writes the tag from `QuerySingleBlueprint` with `bRebuildSearchData = false`. A missing cache entry gives an empty tag. | `Source/Runtime/Engine/Private/Blueprint.cpp` lines 1112 to 1123 |
| F9 | The tag holds node titles, short class names, node GUIDs, comments, pin display names and default text. `ReadTurboMCPNodeFind` matches object names, full class paths and literal values. The two field sets are different. | `FindInBlueprintManager.cpp` `GatherBlueprintSearchMetadata` (line 1272); 5.8.4 review in the reconciliation record |

## Result

1. F7 blocks a direct use of the engine decoder. A string table text in a pin default can load a string table asset. That load is outside the NodeFind contract for a skipped asset.
2. F3, F5 and F6 block a call of the exported decoder on tag data that the plugin did not check. A bad tag can stop the editor or allocate without limit.
3. F8 and F9 mean that a match in the tag is a candidate, not an exact match. An empty result from the tag is not a negative result.

So a safe reader must parse the tag itself and must refuse text types that can load. That is a new parser of engine serialization, not a small adapter.

## Design, if the owner approves it

### Reader

1. Read the tag `FiBData` of the asset with `IAssetRegistry::GetAssetByObjectPath(Path, true)`. Never call `GetBlueprint()` on FiB data, `BeginSearchQuery`, `CacheAllAssets` or a load function.
2. Read the custom versions from the package file summary, as F4 does. Refuse the asset if the file is missing.
3. Parse the header with a plugin copy of the format: version (int32), table size (int32). Refuse a version outside `FIB_VER_BASE` to `FIB_VER_LATEST`. Refuse a table size that is negative or larger than the remaining tag length.
4. Parse the lookup table with a plugin `FText` reader that accepts only the culture-invariant and base text history types. Refuse the asset on any other history type, for example a string table entry (F7). This reader depends on the text serialization versions of the engine, so it needs a test per engine upgrade.
5. Parse the JSON part with `FJsonSerializer`. The tag length limits the work.
6. Match the words on the fields of F9 only. Label each field: title, class, comment, pin name, default text.

### Answer

| Field | Content |
| --- | --- |
| `saved_index_candidates` | One row per skipped asset with a match: asset path, matched fields, node GUID, tag version, package file time |
| `saved_index_gaps` | One row per skipped asset that the reader refused: asset path and reason (no tag, empty tag, version, size, text type) |
| `matches_so_far` | No change. A candidate never counts as a match. |
| `scan_finished`, `complete` | No change. Candidates never make a scan complete. |

### Test

A C++ automation test with a disposable fixture:

1. Save a map and a Blueprint with a hard reference to the map. Save a second Blueprint with a string table text pin default. Unload both packages.
2. Run `ReadTurboMCPNodeFind` on the folder.
3. Check: the first Blueprint is a candidate, the second is a gap with the text type reason, no match count changes.
4. Check: `FCoreUObjectDelegates::OnAssetLoaded` fired for no package, and `FindObject<UPackage>` finds neither the map nor the Blueprints after the call.
5. Check: a fixture tag with a bad size and a bad version gives a gap, not a crash.

### Size

| Part | Estimate |
| --- | --- |
| Header, size checks and custom version read | 120 to 160 lines of C++ |
| `FText` reader for two history types, with refusals | 120 to 180 lines |
| JSON field match and labels | 100 to 150 lines |
| NodeFind integration: two new answer fields, text and JSON forms, help text | 80 to 120 lines |
| Automation test and disposable fixtures | 250 to 350 lines |
| Total | 670 to 960 lines: a large C++ change (AGENTS.md), with the ue-reviewer and ponytail-reviewer passes and 2 to 3 editor runs |

## Owner decisions

1. Accept candidate rows in `ReadTurboMCPNodeFind`, or keep the skip and its reason as the only answer.
2. Accept a plugin parser of engine text serialization, with a test at each engine upgrade.
3. Refuse an asset with a string table text in its tag (proposal), or accept the load of a string table asset.

Until the owner decides, the current contract stays: a skipped asset is a counted gap with a reason, and an empty result with skips is not a negative result.
