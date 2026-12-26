# 2.1.0 release plan

Status: in development on branch `dev/v2.1-fixes`. The release is not approved, and `release/status.json` says `not_ready`.

[Releases](https://github.com/FloStyle/TurboMCP/releases) | [Milestone 2.1.0](https://github.com/FloStyle/TurboMCP/milestone/3) | [2.0.0 record](release-2.0.0.md) | [Engine compatibility](engine-compatibility.md)

The only supported engine stays the Unreal Engine 5.9.0 source build of `engine.lock.json` (commit `3eff67728f3af055923319b71972e86b39cc77bd`). 2.1.0 is a minor version: it adds two tools (204 in total) and fixes the open field reports of 2.0.0.

## Decisions

- The unlink directive of GraphPatch is `tmcp-unlink-v1`. Another `tmcp-` directive is refused.
- A DataTable set after a remove of the same row is accepted (ARC08, F02). The row then starts from the struct defaults.
- The rename of an event dispatcher stays out of scope. The refusal names the safe alternative.
- The diagnostic console restores its changes at the end of play.
- Captures keep the newest 200 files. `MaxCaptureFiles` changes the number.
- Tidy builds no general routing model for data wires. It proposes a local variable for a long data handoff.

## Scope

The merge to `main` closes #4, #64 and #69. Each other issue stays open, because a part of its acceptance list is open.

| Issue | Change | Main commits |
| --- | --- | --- |
| Refusals | Free refusal texts map to the refusal codes. The help and the tool reference name the required parameters. | `7827199a`, `1f3a8b27`, `66c359fa` |
| Optional parameters | Each parameter that the help calls optional has a default, because Unreal 5.9 requires a parameter without one. | `eab96b9c`, `f73cd3e1`, `5fa48501` |
| [#4](https://github.com/FloStyle/TurboMCP/issues/4), [#5](https://github.com/FloStyle/TurboMCP/issues/5) | The 5.9.0 results of the PIE stop and of the native asset lookup are recorded and tested. | `e5ba0218`, `caf1b06d`, `7167d985` |
| [#6](https://github.com/FloStyle/TurboMCP/issues/6), [#7](https://github.com/FloStyle/TurboMCP/issues/7) | Blocks tidy routes the cascade handoff wires, keeps fan-out wires clear of sibling boxes, reserves comment box space and proposes a local variable. The fix-backward preview lists the wires that the edit leaves. | `fb4af2ed`, `f44f9cfc`, `559e7652`, `81ead735`, `dcfbe060`, `64e193ed` |
| [#8](https://github.com/FloStyle/TurboMCP/issues/8) | A console answer names each other live world that a process-wide change reaches. A two-client probe covers gamepad input. | `80af4e10`, `5cdc3a54`, `052cc5cf` |
| [#9](https://github.com/FloStyle/TurboMCP/issues/9) | New tools: `PreviewTurboMCPWidgetClassReplace` and `EditTurboMCPWidgetClassReplace`. | `515cb041`, `ed0af166` |
| [#12](https://github.com/FloStyle/TurboMCP/issues/12) | Design record only, see [the saved index review](audit/nov13-03-saved-index-ue59.md). | `e5ba0218` |
| [#33](https://github.com/FloStyle/TurboMCP/issues/33) | GraphPatch makes and breaks links between existing nodes. DataTable row operations run in the given order. | `98048400`, `812ef0e7`, `be52f5e1`, `4c553a33` |
| [#64](https://github.com/FloStyle/TurboMCP/issues/64) | One node ID rule and one member name rule for every graph tool, the tidy tools and the captures. | `567ad262`, `c1484d05`, `b2ebc810`, `a80e353d` |
| [#65](https://github.com/FloStyle/TurboMCP/issues/65) | Diagnostic console restore, capture file retention, and a graph capture that does not dispatch user input. | `bc54baf1`, `0cec1bd0`, `96bcabfb`, `2231804d`, `9922dc94` |
| [#69](https://github.com/FloStyle/TurboMCP/issues/69) | The variable remove and rename scans no longer refuse a widely used Blueprint that has no reader. | `89a20491`, `040cdb69` |

## Defects of 2.0.0 that 2.1.0 corrects

A full review of the plugin found these defects. Each one can damage an asset, lose a value or stop the editor. Do not use the named tools of 2.0.0 for these cases.

| Tool in 2.0.0 | Defect | Check your assets |
| --- | --- | --- |
| Struct creation and struct field edits with `category=` | The category text replaces the type of the field. | Yes, see [the repair steps](#repair-struct-fields-that-200-edited-with-category). |
| Struct field edits | An undo does not restore the compiled fields when the first change sets a default. | Compile the struct and compare its fields. |
| Struct creation, then an editor undo | The undo removes the field data and keeps the asset. The next read can stop the editor. | Delete such a struct and create it again. |
| Creation or duplication of an asset, then a reject in the undo queue of the AI Assistant of UE 5.9 (a developer option, off by default) | The reject destroys the new objects and can leave an incomplete asset in memory. A later read or garbage collection can stop the editor. | Delete an incomplete asset and create it again. |
| DataTable row edits | A field that the request does not name can change. A bad value can write a default. | Compare the edited rows with source control. |
| DataTable row edits in a composite table | The answer is `written`, but the engine discards the change. | Make the edit in the parent table. |
| Save without thumbnail | The save of a level writes a `.uasset` file beside the `.umap` file. The `.umap` file keeps the old content, and the editor closes without a save prompt. | Look for a `.uasset` file beside a `.umap` file with the same name. Make the lost level changes again. |
| Material and material instance edits while the asset is open in its editor | The editor has its own copy. Its next Apply or Save writes this copy over the edit without a message. | Read the material again and look for the edit. |
| Material Blocks edit | An input can stay on a deleted label node. The link is lost later without a message. | Look for inputs without a link. |
| Dead-node removal | The tool can remove live nodes: the pose chain of an animation graph, a Timeline with its nodes, or the Return node of a function with outputs. | Compare the graph with source control. |
| Collapse to function | The new function can execute other nodes or read other values than the graph did. In a macro library, the tool stops the editor. | Test the collapsed function. |
| Graph edits near macro nodes and split pins | A node that rebuilds its pins can lose its links. | Read the graph again after each edit. |
| Graph transfer with a Timeline | The answer is "complete", but the timeline is not copied. | Look at the timelines of the target. |
| New member with the name of a member in a child Blueprint | The engine renames the member of the child, and the answer does not say it. | Look for names such as `Health_0` in child Blueprints. |
| Names of 1024 characters or more | The editor stops. | No. |

## Behavior changes for users

- A graph tool accepts the long node ID, the short node ID and a bare key of six or more hexadecimal digits. An ambiguous ID is refused, and the refusal lists the full IDs. Node resolve and trace refuse a bare key, because they take no graph.
- The variable rename, remove and flags tools ignore letter case. Two declarations that differ only in letter case cause a refusal.
- `EditTurboMCPVariableRemove` and `EditTurboMCPVariableRename` scan the direct referencers, up to 4096 packages. Above the limit, the refusal names the editor step.
- A client can omit each parameter that the help marks `[optional]`.
- More refusals carry an exact code in the call log, instead of `other`.
- Diagnostic console changes do not stay after play. The command `restore` restores them earlier. A value that something else changed is reported, not restored.
- Capture and preview images have the name form `<name>_<GUID>.png` in `Saved/TurboMCP/Captures`. TurboMCP deletes its oldest images above the limit. Graph tidy images moved there from `Saved/TurboMCP/Previews`.
- GraphPatch reads `Pin (-> Node:Pin)` as a link to make. An unknown directive is refused.
- `EditTurboMCPDataTableRows` applies a set and a remove of one row in the given order. The edit refuses a table that changed after planning.
- A failed batch edit inside a host undo capture reports `rollback=host_undo_required` and does not block later edits.
- `EditTurboMCPWidgetClassReplace` needs the confirmation of its preview. It refuses each authored value, reference or child that has no match on the new class.
- A struct field edit reads types as the struct creation does. `float` is single precision and `double` is double precision. In 2.0.0, a field edit with `float` stored double precision. Such a field stays double until an edit names `float`. The preview then reports the change of precision, and the default stays.
- A struct field edit can omit the type, for example `Weight: tooltip=Kg`. The field then keeps its exact type.
- A struct field edit that fails is rolled back. The preview refuses a default that does not fit the type.
- Expose on Spawn uses the metadata of the details panel. A variable that 2.0.0 exposed shows a `repair` line in the preview. The next edit of its Expose on Spawn value makes it visible in the details panel.
- Variable defaults are stored in the form that the compiler reads. A default that the compiler cannot read exactly is refused. The integer `010` is ten.
- A name or a path has at most 896 characters, also inside a pin value, a struct, a container or graph text. The limit applies to each name of a list, not to the complete list. Before, a name of 1024 characters stopped the editor.
- `EditTurboMCPVariableRemove` and `EditTurboMCPVariableRename` refuse a variable that a bound event uses.
- `EditTurboMCPFunctionRename` updates RepNotify variables and the local variables of child overrides. It lists text that names the function, for example in a timer node.
- `PreviewTurboMCPLocalVars` and `EditTurboMCPLocalVars` refuse an empty graph name and list the functions.
- One undo restores a function that `EditTurboMCPFunctionRemove` removed.
- `EditTurboMCPFunctionRemove` refuses when nodes, variables, bindings or other Blueprints use the function, and it names each use. Set `AcceptCallers` to true to remove the function and keep the broken uses. An override in a child Blueprint always refuses. Above 4096 referencing packages, the answer says that the search is not complete.

### Undo and failed edits

- One editor undo reverts each edit of FunctionAdd, VarsAdd, LocalVariableAdd, DispatcherAdd, InterfaceAdd, InterfaceRemove, MergeMembers, OverrideAdd, GraphTransfer and WidgetSubtreeCopy.
- These tools leave no undo step: StructNew, EnumAdd, BlueprintCreate, FunctionLibraryCreate, AssetDuplicate and BlueprintReparent.
- A failed edit undoes itself and compares the result with the state before the edit. The answer starts with `unchanged` only when the two states are equal. In all other cases it starts with `partial`.
- After an undo or a redo of FunctionAdd or FunctionRename, each call keeps the correct function. No compile is necessary first.
- An AI host can record the edits for its own undo, for example the AI Assistant of UE 5.9 with its undo queue (a developer option, off by default). This undo keeps an asset that BlueprintCreate, FunctionLibraryCreate, AssetDuplicate, StructNew or EnumAdd made. Delete the asset yourself. This was tested with a simulated host, not with the AI Assistant.
- The undo of such a host can be incomplete for StructFields, FunctionAdd and FunctionRename. Check the defaults of the structs that contain the edited struct, and the calls of the function.
- `EditTurboMCPCompile` and BlueprintReparent leave no record for the undo of a host.
- The delete of a loaded Blueprint first releases the node menu entries that can block the delete.

### Values and data assets

- A DataTable row edit keeps the exact value of each field that the request does not name.
- The value tools refuse a value when one part of the text is not valid, and they name that part. This applies to data assets, DataTables, properties, widgets, button styles and variable defaults.
- These values are refused: a number with a decimal point in an integer field, an empty list element, a repeated map key, a hard reference that does not resolve, and a DataTable field that is transient or deprecated.
- Hexadecimal text is stored with its value. A set or a map needs the decimal form.
- `map_upsert` keeps the members of an existing entry that the request does not name.
- The answer has a `note:` line when a soft reference names a missing asset, or when the engine replaces the key of a localized text.
- A change of letter case only is written in a string. It is not written in a name, because the editor undo cannot revert it.
- The row tools refuse a composite DataTable and name the parent table of each row. The reader shows the parent tables.
- A value in an answer names each member of a struct, also a member that is zero, false or empty. In the text of an array or a map, a struct can omit a member that is equal to the default of the struct. A copy of the complete text gives an equal value in a new entry, a new row or an existing value. The engine rounds numbers in text. Answers with large structs are longer.
- Struct defaults accept the forms of the compiler, for example `R=1 G=0 B=0 A=1` for a color.
- A gameplay tag with an old name is accepted when the project redirects it to another tag. The property or the table row then stores the new tag.
- The widget tree shows a property that differs from the class default only in letter case. It names only the struct members that differ.

### Graph edits

- GraphCollapse refuses a selection when the function would execute other nodes, would need its own result, or would read a value at another time. It also refuses a node that a function graph cannot hold.
- GraphCollapse, FunctionAdd and OverrideAdd refuse a macro library.
- GraphCollapse refuses a node that reads a value of the selection too early, also behind a reroute, a `Self` node or in the body of a standard loop. It warns when a node reads the output of a selected Set node at another time.
- A struct value for a pin is refused when a member is unknown or incorrect. Before, the tool stored the value and the compiler ignored the member.
- The dead-node tools start from each node that the compiler keeps. A Timeline is never a dead node. The answer names each live input that loses its link.
- GraphAppend refuses a new value on an existing node, a link on a split pin and a literal path that does not load. It lists the data links that it replaces.
- After GraphAppend creates an event, the next tool call sees the event without a compile.
- The graph writers accept at most 24000 characters of graph text in one call. Divide a longer graph.
- A NodeFind cursor is refused when an edit changed the asset list or the nodes that the search already passed. Start the search again.
- The event graph transfer refuses a duplicate event and an event that is not valid.
- GraphTransfer refuses a graph with a Timeline node or an AddComponent node, because their data is not in the graph. Copy these nodes in the Blueprint editor. It also refuses when the target does not have the interface, the component or the widget animation that a node uses.
- GraphCopy refuses an AddComponent node. MergeMembers names the components, timelines and macros that it does not copy.
- GraphTransfer refuses a target variable whose type does not compile with the copied nodes, and gives both types.
- Tidy does not compile. It lists the comment boxes that lose nodes or expressions.
- A list of node IDs accepts a graph name that contains a comma, if the name is in quotes.
- An ambiguous node type ID is refused. The reader then prints the ID with its owner path.

### Structs, functions and variables

- The struct preview refuses a list that removes the last field.
- After a type change, the preview and the edit of struct fields name each loaded asset that loses a stored value. They also name the packages that were not read.
- One undo of a struct field edit also restores the defaults that other structs store. It does not restore a value in an instanced struct or a property bag, or in a Blueprint that was compiled after the edit. An undo after a redo does not restore the rows of a DataTable, because the engine records these rows one time only.
- A struct edit that only moves a field to its present place answers `unchanged`.
- A String or Text field cannot become a Name while a loaded asset has more than 896 characters in it. The refusal names each asset. Look for such texts in unloaded assets and in Make Struct nodes before the edit. The edit is also refused when a loaded asset holds the struct in a place that TurboMCP cannot read. Unload this asset, then repeat the edit.
- After a struct edit, do not save a loaded DataTable that holds this struct in an instanced struct cell. Reload the table from disk. This is a limit of the engine.
- After you add a field with a default to a struct, check the default of each struct that contains it. The new field can have an empty value there.
- A vector, rotator, transform or color default with a member that is not a number is refused. In 2.0.0 the member became 0.
- FunctionRename and FunctionFlags refuse a function that a child Blueprint implements as an event. The refusal names the node.
- VarsAdd, FunctionAdd, DispatcherAdd, MergeMembers and GraphTransfer refuse a name that a member of a loaded child Blueprint has. Before, the engine renamed the member of the child, and the answer did not say it. A local variable, a macro or an event page of a child does not refuse. For a Blueprint interface, a graph with this name in a Blueprint that implements it also refuses. Child Blueprints that are not loaded are not checked.
- GraphCollapse, OverrideAdd, the local variable tools and the widget tools refuse a name when the engine would rename or break a member of a loaded child Blueprint. The answer names the child and the member.
- InterfaceRemove says that child Blueprints that are not loaded were not updated.
- OverrideAdd refuses during play and inside an open transaction. BlueprintReparent refuses a parent that has a component with the same name.
- A new enum has at most 254 values.
- Function and local variable renames refuse a change of letter case only.

### Materials and saves

- The material edits refuse a material that is open in its editor. The Blocks, Tidy and LabelPromote edits also refuse a material with a collapsed graph.
- The material readers print the output and the channels of a link, for example `:R`. A second label with the same name ends with `_Value2`.
- `EditTurboMCPSaveWithoutThumbnail` refuses a level.
- A save of an unknown asset name answers `unchanged` with the code `not_found`. Both save tools refuse an object inside an asset.
- AssetRevert refuses inside a host undo capture. A save reports its source control effects.

### Scripts

- `Tools/tmcp.py` ends with exit code 1 when the server refuses an edit.
- The native tests of the plugin run only in the project `TurboMCPTest`. In another project, a test session skips them and gives the reason.
- The options `-StopForeignEditors`, `all` and `-SkipSlow` are gone. The scripts `check-includes.py`, `make-tools-doc.py` and `make-test-blueprint.py` are gone.
- A recovery keeps a copy of each file that it replaces in the folder `displaced` of the run.
- An editor of another project blocks a test run only when it uses the same engine or the same project, or when its command line is not clear.

### Repair struct fields that 2.0.0 edited with `category=`

The option `category=` of `EditTurboMCPStructNew` and `EditTurboMCPStructFields` damaged fields in 2.0.0. It wrote the category text over the type of the field. Unreal then compiles the field as an integer, and the next edit of the struct can clear its default. 2.1.0 writes the category correctly, but it does not repair a saved struct.

1. Find the fields. Each field that got `category=` from 2.0.0 is damaged. `PreviewTurboMCPStructFields` lists all fields of the struct, needs one change as input, and changes nothing. It marks each damaged field with `DAMAGED` and gives the stored text and the repair. One case has no mark: a category text that is also a type name, for example `Name` or `Text`. If the call log was on, search `TurboMCPCalls.jsonl` for `category=` to find such a field.
2. Set the type, the default and the category again with `EditTurboMCPStructFields`, for example `Count: int, default=5, category=Item`. The tool cannot recover the old type or default, so take them from source control or from your notes.
3. Save the struct, then compile the Blueprints that use it.

`TurboMCP.Struct.Quality` does this repair on an integer field and on a string field.

## Evidence

The row numbers are the numbers of [the 2.0.0 record](release-2.0.0.md#evidence). The evidence is of 2026-12-24, on commit `d27d8c0d` (plugin tree `ec142be6`) and engine commit `3eff67728f3a`. Later commits on the branch change documents only.

| # | Item | Evidence |
| --- | --- | --- |
| E1 | Offline gate: `python Tools/validate.py`. | Pass, validation `b10be4ea`: 54 of 54 entries, with Windows PowerShell 5.1 as `pwsh`. |
| E2 | Build on the pin: zero errors, zero warnings. | Pass, MSVC 14.50.35739. The build of the merged branch ran 179 actions. The builds of the two help fixes ran 4 actions each. Each build has zero errors and zero warnings. |
| E3 | Compiler gate: `python Tools/compile-matrix.py --full` on a clean tree. | Pass, matrix `4d8fecc0`: leg A MSVC 14.50, leg B MSVC 14.44.35229, leg C clang-cl 22.1.3, with 274 translation units each for B and C. Leg A was up to date (build `99adcbaf`). Each leg has zero errors and zero warnings. |
| E5 | Engine suites: all 149 catalogued engine suites. | 148 pass, 1 is blocked by design. See [the engine suites](#engine-suites). |
| E6 | The eight V1 gate suites in one request. | Pass, run `bb329799`: 8 of 8 at the first attempt on this tree. |
| E7 | 5.9 runtime checks: test-host-capture (S1) and test-mcp-media-runtime (B2, B3). | Pass, run `bf02c42c`: 2 of 2. S7 did not run again. |
| E9 | Package: `Tools/package-plugin.ps1` on the final commit. | Pending: part of the release. |
| E10 | Clean consumers on that exact archive. | Pending: part of the release. |
| E11 | Owner approval in `release/status.json`. | Pending: part of the release. |
| E12 | Release gate: `python Tools/release-check.py`. | Pending: part of the release. |

### Engine suites

The runs use the suite lists of [the eighth pass](audit/ue59-candidate.md#host-capture-fix-and-final-gate-2026-12-21-eighth-pass). The last list is split in two. test-capture-retention, test-optional-parameters and test-widget-class-replace are new.

| Run | Suites | Result |
| --- | --- | --- |
| `acd085e2` | 38: test-agent-help to test-fixture-privacy-inventory | 38 passed |
| `c2d3b3d6` | 36: test-data-asset-create to test-graph-tidy-scope | 36 passed |
| `dba3eb11` | 36: test-input-entry to test-read-budget-floor | 36 passed |
| `b252cb7b` | 14: test-refs to test-tool-text-inventory | 13 passed, test-tool-controls failed |
| `41bb8928` | 1: test-tool-controls | 1 passed |
| `8b0471d3` | 23: test-trace to test-widgets-as-vars | 22 passed, test-widget-persistence blocked (expected) |
| `bf02c42c` | 2: test-host-capture, test-mcp-media-runtime | 2 passed |

test-tool-controls failed because the editor had no active window: `LookTurboMCPCapture` answered "no active top-level Slate window is available". This is the desktop focus fault of [the third pass](audit/ue59-candidate.md#order-dependencies-and-intermittent-results). The suite passed with no change in run `41bb8928`.

### Defects that the gate found

| Defect | Found by | Result |
| --- | --- | --- |
| The shortened help of `EditTurboMCPBatchEdit` lost the whole description of its parameter. | test-batch-sequence and test-batch-edit, run `43c9e85a` | Fixed in `aebd783a`. |
| The name list of the Edit toolset (85 tools) needed two pages. | test-agent-help, run `43c9e85a` | Fixed in `aebd783a`: a page has at most 9000 characters. |
| The shortened help of the graph tidy tools lost the limits that `Force` does not bypass. | test-scoped-tidy, run `bf51d278` | Fixed in `c2001acc`: these limits come first. |
| test-vision-workflow refuses the network warnings of the engine during play. | Run `a5a43fbc`: the host `datarouter.ol.epicgames.com` did not resolve | Not a plugin defect. The suite passed in run `8b0471d3`. The suite is not changed. |

The runs before `c2001acc` used other plugin trees. They are not evidence for this tree.

## Open items

- test-tool-controls depends on the desktop focus, and test-vision-workflow depends on the network. Each can fail with no plugin defect.

- #6, #7: the owner has not accepted the layout of the full cascade by eye.
- #8: each console effect is process-wide. No tool limits a console change to one client.
- #9: the migration of entries and selection from a ListView to a DynamicEntryBox is not part of the class replacement.
- #12: a reader of the saved Find-in-Blueprints index needs the owner decisions of its design record.
- test-widget-persistence stays blocked by design until R04-FOLLOWUP-PERSISTENCE.
- The S7 Live Coding probe has evidence on the 2.0.0 plugin tree only.
- The Win64 archive for the Launcher 5.9.0 install is still deferred.
- `Tests/acceptance.json` still records the 2.0.0 release scope.
