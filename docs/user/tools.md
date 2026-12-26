# Tool reference

[Documentation](../README.md) · [Installation](installation.md)

`Tools/test-tool-parameters.py` checks the parameters on this page against the plugin declarations. For validation and compatibility limits, see [project status](../status.md).

- [UTurboMCPReadToolset](#uturbomcpreadtoolset)
- [UTurboMCPLookToolset](#uturbomcplooktoolset)
- [UTurboMCPPreviewToolset](#uturbomcppreviewtoolset)
- [UTurboMCPEditToolset](#uturbomcpedittoolset)

## UTurboMCPReadToolset

41 declared tools.

| Function | Description |
| --- | --- |
| `ReadTurboMCPSlateText` | Inspect currently mounted Slate text and ancestor visibility without waiting, focusing or sending input |
| `ReadTurboMCPPlayFunction` | Inspect one exact Blueprint-callable function on an existing PIE runtime object without invoking it |
| `ReadTurboMCPEditorLog` | Read bounded editor/PIE output captured during this enabled plugin session, not tool-call history or a disk file |
| `ReadTurboMCPDataAssetProperty` | Read reflected properties of data assets or already-loaded Blueprint class defaults |
| `ReadTurboMCPPlayInputState` | Inspect the selected PIE player's focus, held synthetic input and Enhanced Input context priorities; no input or asset mutation |
| `ReadTurboMCPStatus` | Read the MCP server state and this plugin's registration state |
| `ReadTurboMCPToolIndex` | Read a compact summary of the registered toolsets and their available tool counts |
| `ReadTurboMCPToolHelp` | Read the parameters and known traps of one tool |
| `ReadTurboMCPAssetSearch` | Read assets matching a query, like the editor's quick open search |
| `ReadTurboMCPBulkExport` | Export bounded pages from one bulk reader into a single JSON report under Saved/TurboMCP/Exports |
| `ReadTurboMCPAssetDescribe` | Read what one or more assets are, in any path form |
| `ReadTurboMCPTypeFind` | Find reflected type paths without loading or editing assets; matches do not guarantee pin or writer support |
| `ReadTurboMCPDirtyList` | List loaded content packages marked dirty; does not include unsaved maps or other editor state |
| `ReadTurboMCPNodeResolve` | Resolve node identities and inspect pins; may load assets, without requesting edits, compile or save |
| `ReadTurboMCPNodeContext` | Inspect static execution context and input sources; may load assets, without requesting edits, compile or save |
| `ReadTurboMCPNodeFind` | Search Blueprint nodes by text; may load assets, without requesting edits, compile or save |
| `ReadTurboMCPGraphLoad` | Inspect one graph as text or JSON, or export a complete supported graph for Replace |
| `ReadTurboMCPBlueprintLoad` | Inspect Blueprint structure and selected graph content; loads assets without requesting edits, compile or save |
| `ReadTurboMCPRefs` | Read saved registry references into or out of an asset |
| `ReadTurboMCPRefsBatch` | Read saved registry edges for multiple packages in one call |
| `ReadTurboMCPOverrides` | Read available and implemented Blueprint overrides from parent classes and interfaces |
| `ReadTurboMCPCommentList` | Read Blueprint comment rectangles, membership and nesting |
| `ReadTurboMCPDataTable` | Read DataTable schema, row names, selected values and registry-based readers |
| `ReadTurboMCPCallLog` | Read retained call-log records, newest first |
| `ReadTurboMCPCallCost` | Summarize retained call costs, durations and failures |
| `ReadTurboMCPToolSchema` | Inspect registered tool metadata and local trap notes without invoking the described tool |
| `ReadTurboMCPMaterialLabels` | Read named material reroute labels, declarations, source expressions and usage counts |
| `ReadTurboMCPMaterialLoad` | Read material parameters and connected output trees, or the dedicated instance report |
| `ReadTurboMCPMaterialTrace` | Read one connected material output tree and its label definitions; unused-expression findings consider all connected outputs |
| `ReadTurboMCPMaterialBlocks` | Read material logic grouped by comment boxes, with incoming and outgoing values |
| `ReadTurboMCPMaterialInstance` | Read material-instance parent chain, local overrides, inherited values and orphaned overrides |
| `ReadTurboMCPPlayCheck` | Start or poll a timed Play In Editor session that executes project code with editor permissions, is not sandboxed or automatically undone, and does not explicitly save assets |
| `ReadTurboMCPTrace` | Report the trace subscription, armed points and retained hits |
| `ReadTurboMCPBPLint` | Inspect Blueprints for selected lint findings; loads assets but does not explicitly edit, compile or save them |
| `ReadTurboMCPAssetCost` | Report recorded package disk sizes and direct registry dependencies; does not explicitly edit, compile or save assets |
| `ReadTurboMCPWidgetProperty` | Read supported widget or parent-slot properties without compiling or saving |
| `ReadTurboMCPCommonButtonStyle` | Inspect or change explicit shared CommonButtonStyle Blueprint defaults |
| `ReadTurboMCPWidgetTree` | Inspect selected Widget Blueprint hierarchy data; loads the asset without explicitly editing, compiling or saving it |
| `ReadTurboMCPWidgetInventory` | Find Widget Blueprints by class, references, overrides and graph nodes |
| `ReadTurboMCPPureChecks` | Inspect call-cost string normalization and asset extraction for literal inputs; does not run the named tools or read the call log |
| `ReadTurboMCPVcsState` | Query the selected source-control provider; may refresh cached state and contact its server, but does not request checkout, save or submission |

## UTurboMCPLookToolset

6 declared tools.

| Function | Description |
| --- | --- |
| `LookTurboMCPToolset` | Look for a live editor window that a capture could use |
| `LookTurboMCPLayoutReport` | Inspect graph geometry and layout findings; loads the Blueprint and measures Slate geometry without requesting graph edits, compile or save |
| `LookTurboMCPLayoutDoneCheck` | Return layout findings and capture the same graph scope; may open editor UI and writes an image file, but does not request asset edits, compile or save |
| `LookTurboMCPGraphPositions` | Read node IDs, stored positions and measured sizes; loads the Blueprint and uses rendering without requesting graph edits, compile or save |
| `LookTurboMCPWidgetPreview` | Render a Widget Blueprint with sample values and write a PNG. Pass the widget, sample values as a JSON object of variable name to value, an optional function to call after the values are set, and a size as WxH. Empty sample values means the widget's own defaults; an empty size means 1280x720 |
| `LookTurboMCPCapture` | Capture a graph, asset editor, active window or live PIE game layer as a PNG. Start with Mode=graph for an overview |

## UTurboMCPPreviewToolset

72 declared tools.

| Function | Description |
| --- | --- |
| `PreviewTurboMCPAssetDelete` | Check one saved asset for deletion without deleting it; loading and garbage collection may run |
| `PreviewTurboMCPFunctionLibraryCreate` | Validate a new Blueprint function library at an unused destination; no disk save or overwrite |
| `PreviewTurboMCPDataAssetCreate` | Create a fresh typed Data Asset, preserving class defaults |
| `PreviewTurboMCPBlueprintCreate` | Validate a new Blueprint or Widget Blueprint derived from a native parent class; creates nothing |
| `PreviewTurboMCPAssetDuplicate` | Validate a copy of one existing asset at a new destination; creates nothing |
| `PreviewTurboMCPPlayInvoke` | Validate a scoped PIE runtime call without executing it |
| `PreviewTurboMCPCustomEventAdd` | Validate creation of a standalone typed custom event in an existing event graph |
| `PreviewTurboMCPDiagnosticConsole` | Preview a diagnostic query or process-wide change without executing it; obtain a single-use confirmation for changes |
| `PreviewTurboMCPDataAssetProperty` | Preview one data-asset property using temporary validation |
| `PreviewTurboMCPPropertyValues` | Validate several class default or designer widget property values on temporary storage; nothing is written |
| `PreviewTurboMCPInterfaceRemove` | Remove a directly implemented interface while keeping its function bodies as ordinary functions |
| `PreviewTurboMCPDispatcherAdd` | Declare an event dispatcher with named, typed input parameters |
| `PreviewTurboMCPFunctionRename` | Rename an owned Blueprint function and discovered callers |
| `PreviewTurboMCPFunctionFlags` | Inspect or change owned function purity and receiver constness |
| `PreviewTurboMCPMergeMembers` | Prepare missing member declarations before copying graph bodies between Blueprints |
| `PreviewTurboMCPGraphTransfer` | Copy one complete owned graph, including its nodes, connections, layout, comments and locals |
| `PreviewTurboMCPWidgetProperty` | Validate and preview one widget or parent-slot property; returns before/after values without changing the widget |
| `PreviewTurboMCPCommonButtonStyle` | Inspect or change explicit shared CommonButtonStyle Blueprint defaults |
| `PreviewTurboMCPWidgetAdd` | Preview adding a designer widget; loads classes but constructs no widget and makes no explicit edit |
| `PreviewTurboMCPWidgetRemove` | Preview removal; no mutation is performed |
| `PreviewTurboMCPWidgetClassReplace` | Preview a new class for one placed designer widget; nothing changes |
| `PreviewTurboMCPWidgetSubtreeCopy` | Copy one widget and its descendants into another Widget Blueprint |
| `PreviewTurboMCPInterfaceAdd` | Add a Blueprint interface contract and its required function declarations |
| `PreviewTurboMCPLocalVariableAdd` | Declare a typed local variable in one function; do not create getter/setter nodes |
| `PreviewTurboMCPToolset` | Report registered schema sizes without invoking tools or changing assets |
| `PreviewTurboMCPEnumAdd` | Inspect a proposed new enum and check for an existing asset; does not create, compile or save an asset |
| `PreviewTurboMCPVarsAdd` | Parse a variable creation request; may load referenced types but does not add variables, compile the target or save |
| `PreviewTurboMCPVariableRemove` | Remove one unused Blueprint-owned member variable after reference inspection; never deletes graph nodes intentionally |
| `PreviewTurboMCPVariableRename` | Preview an owned member-variable rename and list affected Blueprint assets and getter/setter references |
| `PreviewTurboMCPLocalVariableRemove` | Remove one unused local declaration from an exact owned function |
| `PreviewTurboMCPLocalVariableRename` | Rename one local variable and its exact local getter/setter references |
| `PreviewTurboMCPOverrideAdd` | Preview an event or function override; loads the Blueprint and inspects editor metadata without creating the override, compiling or saving |
| `PreviewTurboMCPWidgetRetarget` | Inspect widget bindings for missing widgets or delegates without validating function signatures, removing bindings, compiling or saving |
| `PreviewTurboMCPComment` | Plan comment changes; loads the Blueprint and may measure transient graph widgets, without applying edits, compiling or saving |
| `PreviewTurboMCPGraphDead` | Identify removal candidates using static graph reachability; loads the Blueprint without requesting edits, compilation or saving |
| `PreviewTurboMCPLocalVars` | Inspect repeated computed outputs, stable input-array counts and stock loop indexes in a Blueprint function; candidates and exclusions are advisory |
| `PreviewTurboMCPNodeType` | Search available node types; loads Blueprint context and queries editor node actions, without requesting graph edits, compilation or saving |
| `PreviewTurboMCPNodePins` | Inspect pins by constructing a temporary node; loads assets and executes editor probe code, without requesting compilation or saving |
| `PreviewTurboMCPGraphKnots` | Plan reroutes for crossing wires in one explicit Blueprint graph; measures native geometry without changing the live graph; straight-segment estimates do not certify rendered curves; no compile or save |
| `PreviewTurboMCPGraphTidy` | Plan a layout for one graph without committing graph changes |
| `PreviewTurboMCPGraphFixBackward` | Preview supported position repairs across one Blueprint graph; loads and measures transient graph widgets, but does not move live nodes, compile or save |
| `PreviewTurboMCPGraphCheck` | Check graph-text syntax, node types, pin names and supported literal types; loads the Blueprint for inspection but does not write graph changes, compile or save |
| `PreviewTurboMCPGraphAppend` | Preview adding nodes without editing; Placement=local searches nearby; Placement=outside uses space beyond existing bounds and may create long wires |
| `PreviewTurboMCPGraphReplace` | Plan graph replacement and list additions, updates and explicit deletions without editing, compiling or saving |
| `PreviewTurboMCPAssetUndo` | Inspect the latest global undo entry for the named Blueprint and return its confirmation GUID; does not undo |
| `PreviewTurboMCPGraphGroupMove` | Check a group translation; loads the Blueprint and measures transient graph widgets, without requesting live node moves, compilation or saving |
| `PreviewTurboMCPGraphGroupPlacement` | Suggest a group translation; loads the Blueprint and renders transient graph widgets for measurement, without requesting live node moves, compilation or saving |
| `PreviewTurboMCPAssetRevert` | Preview discarding all unsaved changes in a saved Blueprint or data-asset package; does not reload or save |
| `PreviewTurboMCPGraphSwapCall` | Preview call swap |
| `PreviewTurboMCPGraphRepoint` | Plan moving consumers to another output; loads the Blueprint and may construct a probe node, without applying links, compiling or saving |
| `PreviewTurboMCPBatchEdit` | Simulate ordered repoints on a transient graph; loads the Blueprint without applying live edits, compiling or saving |
| `PreviewTurboMCPGraphConnect` | Connect exact existing node/pin IDs |
| `PreviewTurboMCPGraphRemove` | Remove exact nodes and links with scratch preview and one undo |
| `PreviewTurboMCPBindFunction` | Preview connecting an existing function through a Create Event node on a transient graph; no live graph edits, compile or save |
| `PreviewTurboMCPNodePinGrowth` | Preview growth of variadic pins on Make Array, Sequence or operators with an Add Pin button, for example Add and AND; does not shrink, compile or save |
| `PreviewTurboMCPVariableFlags` | Preview flags on an existing owned member variable; preserves identity and graph references, without compile or save |
| `PreviewTurboMCPWidgetEvent` | Preview a designer widget delegate event; returns pins and an existing/new node ID on edit, without compile or save |
| `PreviewTurboMCPBlueprintReparent` | Preview Blueprint reparenting; execution refreshes nodes and compiles but never saves, and leaves no undo step |
| `PreviewTurboMCPDelegateRetarget` | Preview the function selected by an existing Create Event node in place; preserves its identity, object input and consumers, with no compile or save |
| `PreviewTurboMCPBindNewEvent` | Preview creating a typed custom event wired to an existing delegate input, such as the Event pin of a Bind Event node |
| `PreviewTurboMCPGraphSplitValue` | Preview copies of a shared pure value on a transient graph without editing, compiling or saving the asset; requires an idle editor |
| `PreviewTurboMCPGraphSequence` | Preview ordered Sequence rows on a transient graph without editing the asset; no compile or save, and requires an idle editor |
| `PreviewTurboMCPGraphPatch` | Change only what changed: name existing nodes by id and give the pins that differ |
| `PreviewTurboMCPMaterialTidy` | Plan material positions and descriptive column boxes; does not compile, apply layout or save; accepts Materials only, not functions, instances or materials with a collapsed graph |
| `PreviewTurboMCPMaterialLabelPromote` | Plan named reroutes for exact material outputs read by multiple expressions; a material with a collapsed graph is refused |
| `PreviewTurboMCPMaterialBlocks` | Plan material label and reroute cleanup using the loaded graph; a material with a collapsed graph is refused |
| `PreviewTurboMCPDataTableRows` | Inspect proposed row edits using temporary row data; loads the table and may load objects referenced by imported values; does not write rows, compile or save |
| `PreviewTurboMCPGraphCopy` | Plan a node copy and report external links; loads both Blueprints without applying the copy, compiling or saving |
| `PreviewTurboMCPGraphCollapse` | Extract a supported selection into a new function |
| `PreviewTurboMCPStructNew` | Inspect a proposed user-defined struct; type resolution may load referenced assets; does not create, compile or save the struct |
| `PreviewTurboMCPStructFields` | Inspect proposed struct field edits; loads the struct and referenced types and queries source-control status; does not edit, compile, check out or save the struct. For a type change it names the assets that do not keep a stored value |
| `PreviewTurboMCPVcsCheckout` | Inspect checkout eligibility; refreshes provider state and may contact the server, but does not request checkout, asset compilation or saving |

## UTurboMCPEditToolset

85 declared tools.

| Function | Description |
| --- | --- |
| `EditTurboMCPAssetDelete` | Permanently delete one saved asset after fresh checks and preview confirmation; no undo or automatic retry |
| `EditTurboMCPFunctionLibraryCreate` | Create a new Blueprint function library at an unused destination; no disk save or overwrite |
| `EditTurboMCPDataAssetCreate` | Create a fresh typed Data Asset, preserving class defaults |
| `EditTurboMCPBlueprintCreate` | Create a new Blueprint or Widget Blueprint derived from a native parent class, in memory and compiled; no disk save or overwrite |
| `EditTurboMCPAssetDuplicate` | Duplicate one existing asset to a new package with the editor duplicate operation; no disk save or overwrite |
| `EditTurboMCPPlayInvoke` | Validate a scoped PIE runtime call and execute it once with preview confirmation |
| `EditTurboMCPCustomEventAdd` | Create a standalone typed custom event in an existing event graph |
| `EditTurboMCPDiagnosticConsole` | Run a diagnostic query or a separately confirmed process-wide change; dispatch alone does not verify later effects |
| `EditTurboMCPDataAssetProperty` | Edit one data-asset property using temporary validation |
| `EditTurboMCPPropertyValues` | Write several class default or designer widget property values in memory in one undo transaction, and read each one back |
| `EditTurboMCPInterfaceRemove` | Remove a directly implemented interface while keeping its function bodies as ordinary functions |
| `EditTurboMCPMenuActivate` | Request activation of one named runtime button through normal Slate input |
| `EditTurboMCPDispatcherAdd` | Declare an event dispatcher with named, typed input parameters |
| `EditTurboMCPFunctionRename` | Rename an owned Blueprint function and discovered callers |
| `EditTurboMCPFunctionFlags` | Inspect or change owned function purity and receiver constness |
| `EditTurboMCPMergeMembers` | Prepare missing member declarations before copying graph bodies between Blueprints |
| `EditTurboMCPGraphTransfer` | Copy one complete owned graph, including its nodes, connections, layout, comments and locals |
| `EditTurboMCPWidgetSubtreeCopy` | Copy one widget and its descendants into another Widget Blueprint |
| `EditTurboMCPInterfaceAdd` | Add a Blueprint interface contract and its required function declarations |
| `EditTurboMCPLocalVariableAdd` | Declare a typed local variable in one function; do not create getter/setter nodes |
| `EditTurboMCPPlayInput` | Route bounded keyboard/gamepad input through Slate in PIE; executes game/UI code |
| `ReadTurboMCPEditQueue` | Inspect editor readiness for ordinary transactional asset edits; does not edit, compile or save |
| `EditTurboMCPCompile` | Compile up to 25 named assets and report compiler and engine diagnostics; does not save |
| `EditTurboMCPSave` | Write named asset packages to disk, including packages whose dirty flag is clear; does not explicitly compile |
| `EditTurboMCPSaveWithoutThumbnail` | Write named asset packages directly to disk without refreshing thumbnails; does not explicitly compile |
| `EditTurboMCPEnumAdd` | Create a new user-defined enum in memory in an idle editor outside PIE and active transactions; marks its package dirty and may run enum callbacks, with no undo step, explicit Blueprint compile or save |
| `EditTurboMCPVarsAdd` | Add Blueprint variables; may regenerate the skeleton repeatedly and run editor callbacks, and does not perform a full compile or save. One undo removes all variables of the call; an editor failure undoes the whole list |
| `EditTurboMCPVariableRemove` | Remove one unused Blueprint-owned member variable after reference inspection; never deletes graph nodes intentionally |
| `EditTurboMCPVariableRename` | Rename a member and supported getter/setter references using fresh confirmation; refreshes skeletons, so compile affected assets separately before saving |
| `EditTurboMCPLocalVariableRemove` | Remove one unused local declaration from an exact owned function |
| `EditTurboMCPLocalVariableRename` | Rename one local variable and its exact local getter/setter references |
| `EditTurboMCPWidgetProperty` | Set one supported widget or parent-slot property in memory; returns before/after values read after native editor notification |
| `EditTurboMCPCommonButtonStyle` | Inspect or change explicit shared CommonButtonStyle Blueprint defaults |
| `EditTurboMCPWidgetAdd` | Add one designer widget at the end of a named panel using Unreal's palette operation |
| `EditTurboMCPWidgetRemove` | Remove the widget subtree through the stock editor operation, with an undo transaction and structural refresh |
| `EditTurboMCPWidgetClassReplace` | Replace the class of one placed designer widget and keep its identity, in one undo transaction |
| `EditTurboMCPWidgetRename` | Rename an existing designer widget using Unreal's undoable editor operation |
| `EditTurboMCPWidgetsAsVars` | Set named widgets' Is Variable flags; changes may regenerate the Blueprint skeleton and run editor callbacks, do not perform a full compile or save. One undo restores the flags |
| `EditTurboMCPOverrideAdd` | Create an event or function override through the editor API; may regenerate the skeleton and run editor callbacks, and does not perform a full compile or save. An event override and a function override are one undo step each |
| `EditTurboMCPOverrideRemove` | Delete an override event node or an entire override function graph and its contents; uses an undo transaction, may regenerate the skeleton and run editor callbacks, and does not perform a full compile or save |
| `EditTurboMCPFunctionAdd` | Create a function graph and optional signature; loads types, regenerates the skeleton and refreshes matching self-call nodes, may run editor callbacks, and does not perform a full compile or save. One undo removes the function |
| `EditTurboMCPFunctionRemove` | Delete a function graph and all its nodes without repairing callers or bindings; refuses when a child Blueprint overrides it, or when callers exist and `AcceptCallers` is false; no full compile or save, and one undo restores the graph. Editor callbacks may close asset editors and regenerate the skeleton |
| `EditTurboMCPWidgetRetarget` | Remove bindings whose widget or delegate is missing without validating function signatures; changes stay in memory with no compile or save. One undo restores the bindings |
| `EditTurboMCPWidgetBindAdd` | Add or replace a single-cast designer binding after checking the reflected function signature and property purity |
| `EditTurboMCPComment` | Create, change, resize or delete comment boxes in an undo transaction; loads/measures the graph and does not compile or save |
| `EditTurboMCPGraphDead` | Delete statically selected node groups and their links in one undo transaction; requires an idle editor outside PIE; does not compile or save |
| `EditTurboMCPGraphKnots` | Insert planned reroutes in one undo transaction without moving existing nodes; requires an idle editor and explicit graph; partial results require inspection before saving; no automatic compile or save |
| `EditTurboMCPGraphTidy` | Recompute and apply a layout using the same options as PreviewTurboMCPGraphTidy |
| `EditTurboMCPGraphFixBackward` | Replan and apply supported position repairs across one Blueprint graph in one undo transaction; marks the Blueprint modified, but does not compile or save |
| `EditTurboMCPLocalVars` | Promote reviewed scalar arithmetic or explicitly selected immutable input-array counts at entry, and selected stable stock loop indexes at LoopBody, retaining original calculations |
| `EditTurboMCPCallLog` | Enable or disable call recording and request persistence in editor settings |
| `EditTurboMCPCallLogClear` | Clear retained in-memory call records after confirmation |
| `EditTurboMCPTrace` | Manage in-memory trace points; does not edit graph nodes, compile or save assets, and clearing recorded hits is not undoable |
| `EditTurboMCPGraphAppend` | Add nodes and connections without deleting existing nodes; Placement=local searches nearby; Placement=outside uses space beyond existing bounds and may create long wires |
| `EditTurboMCPGraphReplace` | Replace supported graph content from a fresh complete edit export; only explicit deletions are allowed, in one undo transaction without compile or save |
| `EditTurboMCPAssetUndo` | Undo the latest global TurboMCP transaction for the named Blueprint; does not explicitly compile or save |
| `EditTurboMCPGraphGroupMove` | Move selected nodes and comment contents in one undo transaction; loads and measures the graph, marks the Blueprint modified, and does not compile or save |
| `EditTurboMCPAssetRevert` | Reload a saved Blueprint or data-asset package, discarding ALL unsaved changes approved by preview; never saves |
| `EditTurboMCPGraphPositions` | Set exact node positions in one undo step; not tidy and overlaps are allowed; moving a comment moves only its box, not its contents; requires an idle editor; no compile or save |
| `EditTurboMCPGraphSwapCall` | Replace one call node and transfer its compatible links and unconnected input defaults |
| `EditTurboMCPGraphRepoint` | Move consumers to another output, optionally creating a target and deleting the source, in one undo transaction; does not compile or save |
| `EditTurboMCPBatchEdit` | Apply ordered repoints in one undo transaction, including requested source deletion; loads the Blueprint and does not compile or save |
| `EditTurboMCPGraphConnect` | Connect exact existing node/pin IDs |
| `EditTurboMCPGraphRemove` | Remove exact nodes and links with scratch preview and one undo |
| `EditTurboMCPBindFunction` | Connect an existing function through a Create Event node in one undo transaction; replaces the target input and marks the asset modified, with no compile or save |
| `EditTurboMCPNodePinGrowth` | Edit growth of variadic pins on Make Array, Sequence or operators with an Add Pin button, for example Add and AND; does not shrink, compile or save |
| `EditTurboMCPVariableFlags` | Edit flags on an existing owned member variable; preserves identity and graph references, without compile or save |
| `EditTurboMCPWidgetEvent` | Edit a designer widget delegate event; returns pins and an existing/new node ID on edit, without compile or save |
| `EditTurboMCPBlueprintReparent` | Edit Blueprint reparenting; execution refreshes nodes and compiles but never saves, and leaves no undo step |
| `EditTurboMCPDelegateRetarget` | Edit the function selected by an existing Create Event node in place; preserves its identity, object input and consumers, with no compile or save |
| `EditTurboMCPBindNewEvent` | Create a typed custom event wired to an existing delegate input in one undo transaction |
| `EditTurboMCPGraphSplitValue` | Copy a shared pure value per connected input in one undo transaction; removes the original and marks the asset modified, without compile, save or automatic tidy |
| `EditTurboMCPGraphSequence` | Replace an ordered synchronous call chain with Sequence rows in one undo transaction; marks the asset modified but does not compile, save or tidy it |
| `EditTurboMCPPinDefault` | Set one unconnected K2 input pin default; records an undo transaction and marks the Blueprint dirty; schema callbacks may run and object literals may load assets; does not explicitly compile or save |
| `EditTurboMCPGraphPatch` | The Edit twin of PreviewTurboMCPGraphPatch |
| `EditTurboMCPMaterialTidy` | Move material expressions and write comment boxes in an undo transaction; does not compile or save; a failed edit is undone, and the answer says if the graph is the same as before; refused for a material with a collapsed graph and while the material is open in an asset editor |
| `EditTurboMCPMaterialLabelPromote` | Promote each exact material output and mask read by at least two distinct direct expressions to named reroutes; refused for a material with a collapsed graph and while the material is open in an asset editor |
| `EditTurboMCPMaterialBlocks` | Add labels, rewire inputs and delete redundant usage/reroute nodes in an undo transaction; recompiles materials and runs editor callbacks, does not save; a failed edit is undone, and the answer says if the graph is the same as before; refused for a material with a collapsed graph and while the material is open in an asset editor |
| `EditTurboMCPMaterialInstanceSet` | Set texture overrides on a Material Instance Constant in one undo step; loads the instance and textures and runs PostEditChange, which may update rendering resources; does not save; refused while the instance is open in an asset editor |
| `EditTurboMCPDataTableRows` | Set or remove DataTable rows in an undo transaction; removals discard row data and edits may run editor callbacks and mark the package dirty; does not explicitly compile or save |
| `EditTurboMCPGraphCopy` | Copy selected nodes into a different graph in one undo transaction; preserves the source and does not compile or save |
| `EditTurboMCPGraphCollapse` | Extract a supported selection into a new function |
| `EditTurboMCPStructNew` | Create and compile a user-defined struct in memory in an idle editor outside PIE; marks its package dirty and may run editor callbacks; does not save. The new asset has no undo step |
| `EditTurboMCPStructFields` | Add, change, reorder or remove struct fields in an undo transaction in an idle editor outside PIE; may check out files, compile structs and trigger dependent editor updates; removal or type changes may lose data, and the answer names the assets that do not keep a stored value after a type change; does not save |
| `EditTurboMCPVcsCheckout` | Request provider checkout per asset; may contact the server and change source-control or file state, with no automatic rollback of partial success and no asset compile/save request |

### Replace a supported Blueprint graph

1. Call `ReadTurboMCPGraphLoad` with `Format=edit` for the exact authored graph. Use offset zero, no entry filter, and the first revision. Check that the first line is a `tmcp-edit-v1` header with `"complete":true`. Keep that header and the full lowercase GUID on each retained node form.
2. To delete a node, remove its form and add one `; tmcp-delete-v1: {"nodeId":"<32 lowercase hex digits>"}` line. Update each retained input that referred to its outputs with the intended replacement link or literal. A missing node form or incomplete input is refused. Replace protects entry, result, event and comment nodes and nodes with Blueprint breakpoints or pin watches.
3. To add a node, use the existing node type syntax and explicit input lines. Use `; label Name` on its head and `(-> Name:OutputPin)` wherever a link refers to it. For an existing node, use the full GUID in a link. Existing geometry and unedited pin defaults are preserved. New execution nodes must have a path from an entry.
4. Call `PreviewTurboMCPGraphReplace` and inspect each listed addition, update and deletion. Submit the same text to `EditTurboMCPGraphReplace` if the preview is correct. If the graph changes, read a fresh edit export and review the changes again.

The initial edit format covers stock K2 call, branch and variable nodes and existing stock function and event terminators. It refuses graph states it cannot represent, such as function locals, unsupported node classes, split or orphaned pins, ambiguous endpoints, execution output fan-out and incomplete links. Edit exports cannot be paginated; a result over the character limit is incomplete. Inspection formats such as `read` and `json` remain available. Use the relevant targeted tool when Replace cannot express the intended change. Replace does not compile or save.

### Append nodes to a graph

`PreviewTurboMCPGraphAppend` and `EditTurboMCPGraphAppend` create nodes, and link them to each other and to existing nodes.

| Rule | Behavior |
| --- | --- |
| Existing nodes | A form with a node ID accepts links only. A new value on an existing node is refused; use `EditTurboMCPGraphPatch` for it. |
| Occupied inputs | An input holds one link. A new link replaces the old one, and the preview and the answer list each replaced link. |
| Equal types | When a type ID matches more than one other new node, a link by that type ID is refused. Write `; label Name` after the form, then use the label. |
| Comment boxes | `Placement=local` puts new nodes in the comment box that holds the attachment node. Other boxes stay obstacles. |
| Pins that change | A link can rebuild the pins of a node, for example an enum on `Index` of a Select node. A link to a pin that no longer exists is refused, and the refusal lists the current pins. |

Append and Patch also share these rules:

- The text has at most 24000 characters.
- A text default is written as the reader prints it: `InText (text "Hello")`. A quoted literal without the mark is also accepted.
- A path that does not load is refused on an object or class pin. A soft reference keeps the path, and the answer says that the asset does not exist.
- A value or a link on a split pin is refused. Use the sub pins.

### Patch defaults and links of existing nodes

`PreviewTurboMCPGraphPatch` and `EditTurboMCPGraphPatch` change literal defaults and links of existing nodes. They add and remove no node.

1. Read the graph and copy the node IDs. A link end accepts any node ID form that the reader prints.
2. Write one form for each node that changes, with its node ID on the head line. Give each changed literal, for example `InString "Hello"`.
3. To make a link, write it on the input pin: `execute (-> <source node ID>:then)` or `InString (-> <source node ID>:ReturnValue)`.
4. To break a link, put one line before the first form: `; tmcp-unlink-v1: {"fromNode":"<source node ID>","fromPin":"then","toNode":"<destination node ID>","toPin":"execute"}`.
5. Call the preview. It lists each changed node, each link that the edit makes and each link that it breaks. A link that the schema displaces from a single-link pin is marked `displaced`.
6. Submit the same text to the edit.

| Rule | Behavior |
| --- | --- |
| Type compatibility | The engine schema decides. An incompatible link is refused. A link that needs a conversion node is refused; add the conversion node with `EditTurboMCPGraphAppend` first. |
| Order | Breaks, then literals, then links. A literal can go on a pin that the same patch unlinks. |
| Conflicts | A link named twice, a link that the text makes and breaks, a literal and a link on one pin, and two links on one single-link pin are refused. |
| Directives | Only `tmcp-unlink-v1` is accepted. Another `tmcp-` line is refused, except the `tmcp-edit-v1` header of an edit export, which is ignored. |
| Transaction | One owned transaction. The edit compares the link set with the plan and undoes the transaction on any difference. Inside a host undo capture, a failure names the undo of the host. |
| No-op | A patch whose defaults and links already match creates no transaction. |

Patch does not compile or save. Compile with `EditTurboMCPCompile`.

### Replace the class of a placed widget

`PreviewTurboMCPWidgetClassReplace` lists each item that the replacement keeps, copies, converts or blocks. `EditTurboMCPWidgetClassReplace` refuses while one item is blocked. An item is blocked when the tool cannot prove that the item stays valid.

| Item | Kept when | Refused when |
| --- | --- | --- |
| Named slot content | The new class has a named slot with the same name. | The new class has no such slot. The refusal names the slot and the content. |
| Animation of the widget | Each track animates a property that has the same name and type on the new class, with a setter where the old class has one. | A track has no matching property, or the tool cannot check the track class. The refusal names the animation and the track. |
| Animation of the slot of a child | The slot class stays, or the new slot class has the animated property. | The new slot class has no matching property. |
| Designer binding of the widget | The new class has the same bindable delegate. | The new class has no bindable delegate with the same signature. |
| Designer binding that reads the widget | The new class inherits the member that the binding reads. | The new class does not inherit the member, or the binding gives the widget itself. |
| Viewmodel binding or other Blueprint extension | The new class inherits each member that the extension reports. | The new class does not inherit a member, or the extension names the widget without a member. |
| Member call in a graph | The new class has the same member and signature. | The member has no match, or one call has several targets. |
| List view, tile view or tree view | The new class is a list view class too. | The new class is not a list view class, for example `DynamicEntryBox`. |

The tool never moves the items, the selection or the entries of a list to a widget with another data model. The refusal names what the replacement would lose and gives these steps:

1. Keep the list, and add the new widget with another name next to it. Use `EditTurboMCPWidgetAdd`.
2. Make one entry for each item, for example with `BP_CreateEntry` of a `DynamicEntryBox`. Give the item to the entry, and keep the selection in your own code.
3. Move each blocked reference to the new widget, then compile and test.
4. Remove the list with `EditTurboMCPWidgetRemove`.

The confirmation token covers each listed item. A change to a slot content, a track or a binding after the preview makes the token stale.

### Separate new compile diagnostics from existing ones

`EditTurboMCPCompile` compares the compiler errors and warnings of each asset with the earlier compile of that asset by the same tool in this editor session.

1. Compile the asset before the edit. This compile is the baseline.
2. Make the edit.
3. Compile again. The answer lists the new diagnostics first, each with its node ID.

| Answer | Meaning |
| --- | --- |
| `diagnostics since the earlier compile: 1 new, 2 existing, 1 no longer reported` | The counts against the earlier compile. |
| `new warning: ...`, `new error: ...` | The earlier compile did not report this severity, text and node. A warning that replaces another warning is new, although the count is the same. |
| `warning: ...`, `error: ...` | The earlier compile reported it too, or there is no earlier compile. |
| `no earlier compile to compare with` | This is the first compile of the asset in the session, or the earlier one had more than 500 diagnostics. No message has the `new` mark. |

- Each compile becomes the next baseline. A diagnostic that an earlier edit of yours added counts as existing after the second compile.
- A compile with errors can stop before it reports every warning. The earlier diagnostics that it did not report stay in the baseline.
- `new` does not name the cause. A change in another asset can also give a new diagnostic.
- Notes and engine log lines are not compared.
- No edit is refused without a baseline, and a new diagnostic does not undo an edit.

### Change DataTable rows in order

`PreviewTurboMCPDataTableRows` and `EditTurboMCPDataTableRows` apply the operations of one call in the given order. The preview lists the final state of each named row: `added`, `changed`, `unchanged`, `replaced`, `removed` or `absent`. When no row changes, the edit answers `unchanged` and creates no undo step.

| Request for one row | Result |
| --- | --- |
| `R = Count=7`, then `- R` | No row `R`. |
| `- R`, then `R = Count=9` | Row `R` from the struct defaults, with `Count=9`. Fields that no later set names have their defaults. |
| `R = Count=9`, then `R = Weight=1.5`, then `R = Count=11` | Row `R` with `Count=11` and `Weight=1.5`. Each field has its last requested value. |
| `- R`, then `- R` | Refused: the second removal names a row that is absent at that point. |

The edit applies the final state of each row in one owned transaction, then reads each row back. A table that changed after planning is refused.

A composite table has no rows of its own: the engine copies its rows from its parent tables. The preview and the edit refuse a composite table, and the refusal names the parent table of each requested row. `ReadTurboMCPDataTable` names the parent tables of a composite table and the source table of each shown row. An edit of a parent table updates the loaded composite tables.

The engine keeps the namespace and the key of a localized text such as `NSLOCTEXT("Items", "Sword", "Sword")`. It makes a new key when the namespace has the ID of another package, for example `Items [0123456789ABCDEF]`, or when the key is empty. The answer then has a note. An equal text that the row already has keeps its key, except in an instanced struct. To set your own key, write the namespace without the ID in brackets. The property value tools use the same rule.

### Reads during a play session

TurboMCP applies one rule to its read tools while a Play In Editor session runs. The dispatch checks the rule before the tool runs.

| Read | During play |
| --- | --- |
| Plugin state, call log, tool help and registry reads, for example `ReadTurboMCPStatus`, `ReadTurboMCPAssetSearch`, `ReadTurboMCPRefsBatch` | Runs |
| Play-world reads, for example `ReadTurboMCPPlayInputState`, `ReadTurboMCPSlateText`, `ReadTurboMCPPlayFunction` | Runs |
| Reads of the assets that the call names, for example `ReadTurboMCPBlueprintLoad`, `ReadTurboMCPGraphLoad`, `ReadTurboMCPDataAssetProperty`, `ReadTurboMCPWidgetTree` | Runs, and loads only the named assets |
| `ReadTurboMCPNodeFind` | Refused. Use `ReadTurboMCPGraphLoad` for one named graph or `ReadTurboMCPBlueprintLoad` for one named Blueprint |
| `ReadTurboMCPWidgetInventory` | Refused. Use `ReadTurboMCPAssetSearch` to find Widget Blueprints without a load, then `ReadTurboMCPWidgetTree` for one named Widget Blueprint |
| `ReadTurboMCPBulkExport` | Runs with `Reader=ReadTurboMCPRefsBatch`. Refused with the two scan readers above |

A scan can load many packages in one call. Each load runs next to the play world, and the caller cannot predict its load hooks. Each refusal names the reads that run during play. During play, an asset read returns the editor object. Play code can change a loaded asset in memory, so a value can differ from the saved asset. `ReadTurboMCPToolHelp` states the rule for each read tool on its `play session:` line. Edit tools keep their own play-session refusal.

### Search nodes of Blueprints that are not loaded

`ReadTurboMCPNodeFind` loads a Blueprint only when its hard dependencies hold no map, no redirector and no unknown package. It skips each other Blueprint that is not loaded. For a skipped Blueprint, the tool reads the search tag that the editor saved in the package. This read loads nothing.

| Field of the JSON answer | Meaning |
| --- | --- |
| `saved_index_candidates` | Skipped Blueprints with a match in the saved tag: the number of matched nodes, the first 5 nodes with GUID, graph, title, class and matched fields, the tag version and the time of the package file |
| `saved_index_gaps` | Skipped Blueprints with a tag that the tool cannot read, and the reason, for example `empty saved search tag` or `text type: string table entry` |
| `saved_index_assets_read_this_page` | The number of skipped Blueprints with a readable tag |

The text answer has the same rows as `saved index candidate:` and `saved index gap:` lines.

A candidate is not a match. The tag can be older than the graph, and it holds display names, not each name that the search of a loaded Blueprint reads. So the counts `matches_so_far` and `skipped_assets_so_far` do not change, and `complete` stays false. A skipped Blueprint with no candidate row can still hold a match. Use separate words, not a quoted phrase: a saved title can be `PrintText`, not `Print Text`. To confirm a candidate, open the Blueprint in the editor and search again: the tool reads a loaded Blueprint in memory.

### Remove or rename a member variable

`EditTurboMCPVariableRemove` looks for readers of the variable before it removes the declaration. A reader refers to the class that declares the variable, or to a child Blueprint of that class. So the tool inspects only the packages that refer directly to the Blueprint or to its child Blueprints. The number of packages that the Blueprint itself depends on does not limit the removal.

| Limit | Refusal and next step |
| --- | --- |
| More than 4096 packages refer directly to the Blueprint or its child Blueprints | Use Find References on the variable in the Blueprint editor, then delete it in the My Blueprint panel. |
| A referencer Blueprint is not loaded, and loading it would also load a map, a redirector or more than 2048 packages that are not loaded | Open that referencer in the editor, so that it is loaded, then preview again. A loaded Blueprint is inspected in memory. |
| The variable is an event dispatcher or a delegate | Remove the dispatcher in the Blueprint editor after `ReadTurboMCPNodeFind` shows no user. |

`EditTurboMCPVariableRename` inspects the same packages: the packages that refer directly to the Blueprint or to its child Blueprints. It updates each reader in them. Above 4096 such packages, rename the variable in the Blueprint editor and compile its users. A referencer that is not a Blueprint, for example a map or a data asset, refuses the rename, because it can store a value of the variable by its name.

Event dispatchers and delegate variables are out of scope for `EditTurboMCPVariableRename` in TurboMCP 2.1.0. The rename path of Unreal updates only the call and bind nodes of the owner Blueprint. Bound events in other Blueprints keep the old name. The safe alternative:

1. Rename the dispatcher in the My Blueprint panel of the Blueprint editor.
2. Find its users with `ReadTurboMCPNodeFind` and `ReadTurboMCPRefs`.
3. Compile each user with `EditTurboMCPCompile`, and fix each bound event that still uses the old name.

### Diagnostic console changes

`EditTurboMCPDiagnosticConsole` changes process-wide settings: CVar values, log category verbosity and the Slate event debugger. TurboMCP records the value before its first change of each setting.

| Event | Result |
| --- | --- |
| A play session ends | TurboMCP restores every recorded setting and writes the result to the editor log (category `LogTurboMCP`). |
| `Command` is `restore` | The preview lists the recorded settings and gives a confirmation. The edit with that confirmation restores them and reports each one. |
| Something else changed a setting between two TurboMCP changes | That value becomes the original value. The restore returns to it. |
| A setting changed after TurboMCP set it | TurboMCP does not restore it. The report names the current, the TurboMCP and the original value. |

Unreal gives no read of the Slate event debugger state. TurboMCP assumes that the debugger was stopped before its first start, and it cannot detect a later change by someone else. A setting that TurboMCP changes outside a play session stays until the next play session ends or until a restore request. The restore also gives a CVar the priority that it had before the change, so later project writes work again. A scalability group (`sg.*`) stays at console priority, and the answer says so.

### Play targets

`ReadTurboMCPPlayInputState` with `Target` `list` gives one exact target for each local player of each in-process PIE client. A target ends with its play session.

| Request | One client, one player | One client, split screen | Several clients |
| --- | --- | --- | --- |
| Input, menu or state with an exact target | That player | That player | The player of that client |
| Input or menu with `pie:0` | The player | Refuses. No input is sent. | Refuses. No input is sent. |
| `ReadTurboMCPPlayInputState` with `pie:0` | The player | Reads player 0, and the `player selection:` line says so | Refuses |
| `LookTurboMCPCapture` with `Mode` `viewport`, `Target` `pie` | The game layer | The whole game layer. The answer lists each player, its target and its area. | Refuses |
| `LookTurboMCPCapture` with `Mode` `viewport` and an exact target | The game layer | Only the area of that player | The game layer of that client |
| `ReadTurboMCPSlateText` with an empty target | All visible windows. Each match names its window and its play world. | The same | The same. The answer lists a client window that it did not search. |
| `ReadTurboMCPSlateText` with `pie:0` or an exact target | The game viewport | The game viewport, with all players | The game viewport of that client |

A second local player has no input device until a second gamepad connects. The first `hold` or `sequence` for that player maps a virtual device to it, and the answer says so. TurboMCP removes the device when the play session ends. During that time, a gamepad that connects goes to another player.

When the project setting Skip Assigning Gamepad to Player 1 is on, Unreal gives the gamepad of one player to the next player. A gamepad `hold` or `sequence` that would reach the wrong player refuses. A focused menu gets the key first, so input to a menu still works.

### Screen capture window

`LookTurboMCPCapture` with `Mode` `screen` draws one Slate window. The editor does not need the desktop focus. The answer names the window and the rule on its `framed:` and `window selection:` lines.

| State | Window |
| --- | --- |
| A Slate window is active | The active window. It can be an editor window or a play window. |
| No Slate window is active, for example because the editor is in the background | The editor main window. |
| The editor main window is also hidden or minimized | The front visible window. |
| No window is visible | None. The call refuses. |

### Access modes

Each TurboMCP tool gives its access mode to Unreal 5.9. The MCP server sends `readOnlyHint=true` for a `Read` tool only. A host can use this hint to run a tool without a question to the user.

| Mode | Tools |
| --- | --- |
| `Read` | The `Read`, `Look` and `Preview` tools, except the tools below. A call can load assets, and a load can run project callbacks. |
| `Write` | The `Edit` tools, except the tools below. Also `ReadTurboMCPBulkExport`, which writes a report file, and `LookTurboMCPCapture` and `LookTurboMCPLayoutDoneCheck`, which can open an asset editor and move its view. |
| `Execute` | `EditTurboMCPPlayInvoke`, `EditTurboMCPPlayInput`, `EditTurboMCPMenuActivate`, `ReadTurboMCPPlayCheck` and `LookTurboMCPWidgetPreview`. These tools run project code. |

### Capture files

Captures and previews (`LookTurboMCPCapture`, `LookTurboMCPWidgetPreview`, the play viewport capture and the images of `PreviewTurboMCPGraphTidy`) write PNG files to `Saved/TurboMCP/Captures`. Each name ends with an underscore, 32 hexadecimal digits and `.png`. After each write, TurboMCP deletes its oldest files with such a name until the newest 200 remain. Set the number in Editor Preferences > Plugins > TurboMCP > Captures (`MaxCaptureFiles`). 0 means no limit. TurboMCP never deletes other files in the folder or files in its subfolders. One `PreviewTurboMCPGraphTidy` call can write up to 50 images. TurboMCP never deletes an image that the current call wrote, so the folder can hold more files than the limit until the next write.

### Undo of an edit

Each edit tool that changes an existing asset makes one undo step. One Undo in the editor restores the state before the call, and one Redo runs the change again. `EditTurboMCPAssetUndo` accepts these steps for a Blueprint when the step changes only that Blueprint.

| Edit | Undo steps |
| --- | --- |
| A change of an existing asset, also when the tool changes many members or nodes | 1 |
| `EditTurboMCPOverrideAdd` for an event | 1 |
| `EditTurboMCPOverrideAdd` for a function | 1 |
| `EditTurboMCPDataAssetCreate` | 1, which removes the new object from memory |
| Each other tool that creates an asset: Blueprint, function library, duplicate, enum or struct | 0. `EditTurboMCPAssetDelete` can remove the new asset only after a save. Without a save, the asset is lost when the editor closes. |
| `EditTurboMCPBlueprintReparent` | 0. Reparent the Blueprint again. |
| `EditTurboMCPAssetDelete`, `EditTurboMCPAssetRevert`, `EditTurboMCPSave`, `EditTurboMCPSaveWithoutThumbnail`, `EditTurboMCPCompile` and `EditTurboMCPVcsCheckout` | 0 |

An edit with 0 undo steps also leaves nothing in the undo of a host, for example the undo queue of the AI Assistant of Unreal 5.9. The undo of the host keeps the new asset, the new parent or the compiled class. This undo queue is a developer option that is off by default. TurboMCP was tested with a simulated host, not with the AI Assistant.

The undo queue of the AI Assistant does not store all parts of an edit, so its undo can be incomplete:

- After an undo of `EditTurboMCPStructFields`, compare the defaults of each struct that contains the edited struct.
- After an undo of `EditTurboMCPFunctionAdd` or `EditTurboMCPFunctionRename`, check the calls of the function, and compile.

A preview makes no undo step. When a failed edit answers `unchanged: rollback=complete`, the tool restored the state itself and left no undo step.

The undo of `EditTurboMCPStructFields` also restores the values that other structs and data tables store for the struct. It does not restore a value in an instanced struct or a property bag, or in a Blueprint that was compiled after the edit. An undo after a redo does not restore the rows of a data table.

The engine does not convert a struct in an instanced struct cell of a loaded data table. After the edit, do not save such a table. Reload it from disk. The preview of a type change names it.

Unreal stops the editor when a stored String or Text of 1024 or more characters becomes a Name. `PreviewTurboMCPStructFields` and `EditTurboMCPStructFields` refuse such a type change when a loaded asset has a text of more than 896 characters in the field, or a value that they cannot read. The refusal names the asset. They do not read an asset that is not loaded. That asset converts its values when it loads, so look for long texts in it before the edit. They also do not read node pins. The engine keeps the literal of a Make Struct pin and converts it when the Blueprint runs.

### Node IDs and member names

All TurboMCP tools apply one rule to a node ID. The rule is in `TurboMCPNodeId::SelectNode`.

| Form | Example | Accepted where |
| --- | --- | --- |
| Long ID | `/Game/UI/WBP_Card.WBP_Card:EventGraph:3fa91c` | Every tool that takes a node ID |
| Short ID | `WBP_Card:EventGraph:3fa91c` | Every tool that takes a node ID |
| Bare key: six or more hexadecimal digits | `3fa91c` | Every tool that also takes an asset and a graph |

- A long or short ID must name the asset and the graph of the call. Letter case of the asset and graph names is ignored.
- A key is a prefix of the node GUID. A key with more digits than the reader printed also matches.
- A node in a collapsed graph has an ID that names its Blueprint and the collapsed graph.
- A bare key or a short key that fits two or more nodes is refused. The refusal lists the full ID of each node that fits.
- When nodes of one graph share one GUID, no ID can select only one of them. The refusal says so. In the Blueprint editor, duplicate one of these nodes and delete the original. The duplicate gets a new GUID.
- A parameter that accepts only a comment box looks among the comment boxes first. An ordinary node with the same key does not make that key ambiguous. This rule applies to `Box` of the comment tools, `DestinationBox` of the node move tools and the `box:` scope of the reports.
- `ReadTurboMCPNodeResolve`, `ReadTurboMCPTrace` and `EditTurboMCPTrace` take no graph, so they refuse a bare key.

The variable rename, remove and flags tools ignore the letter case of a member or local variable name, as variable add does. When two declarations differ only in letter case, these tools refuse and name both declarations.

### Find a tool without the full toolset schema

The engine meta-tool `describe_toolsets` returns the schemas of a whole toolset. For the Edit toolset, that answer is about 130000 characters, and some clients refuse to show it. Use `ReadTurboMCPToolHelp` instead:

| ToolName | Result |
| --- | --- |
| `names` | Every tool of the named toolset, with one line each. The Edit toolset fits one page of at most 9000 characters. A full page gives a `names:<offset>` continuation. |
| `<bare tool name>` | Compact help of one tool: parameters and known traps, at most 2000 characters. |
| `schema:<bare tool name>` | The full registry schema of one tool, not shortened. An empty `ToolsetName` searches all toolsets. |

### Parameters on Unreal 5.9

Unreal 5.9.0 refuses a call that omits a required parameter. It also refuses a call with an unknown parameter name. A parameter is optional when its C++ declaration or the metadata of its tool gives it a default value. All other parameters are required. If the help of an optional parameter states the effect of an empty value, an omitted value has the same effect.

- Send each required parameter. When the tool accepts an empty value, send an empty string.
- Omit an optional parameter to use its default.
- Use the parameter names of the table. The registry writes each name with a lowercase first letter.

`ReadTurboMCPToolHelp` marks each parameter `[required]` or `[optional]` from the live registry schema, and its `schema:<bare tool name>` form names the required parameters on its first line. `Tools/test-tool-parameters.py` checks this table against the declarations.

| Tool | Required | Optional |
| --- | --- | --- |
| `ReadTurboMCPSlateText` | `text` | `includeHidden`, `matchLimit`, `maxDepth`, `target` |
| `ReadTurboMCPPlayFunction` | `worldPath`, `objectPath`, `functionName` | - |
| `ReadTurboMCPEditorLog` | - | `category`, `contains`, `since`, `cursor`, `limit` |
| `ReadTurboMCPDataAssetProperty` | `asset`, `property` | `mode`, `source`, `offset`, `pageSize` |
| `ReadTurboMCPPlayInputState` | `target` | `buttonFilter`, `buttonLimit` |
| `ReadTurboMCPStatus` | - | - |
| `ReadTurboMCPToolIndex` | - | - |
| `ReadTurboMCPToolHelp` | - | `toolsetName`, `toolName` |
| `ReadTurboMCPAssetSearch` | - | `query`, `path`, `recursive` |
| `ReadTurboMCPBulkExport` | `reader`, `queryJSON` | `maxPages`, `maxSeconds`, `maxMegabytes` |
| `ReadTurboMCPAssetDescribe` | `assets` | - |
| `ReadTurboMCPTypeFind` | `words` | `kind` |
| `ReadTurboMCPDirtyList` | - | `limit` |
| `ReadTurboMCPNodeResolve` | `nodeIds` | - |
| `ReadTurboMCPNodeContext` | `asset`, `graphName`, `nodeId` | `nextHops` |
| `ReadTurboMCPNodeFind` | `asset`, `words`, `graphName` | `matchMode`, `includeLiterals`, `nodeClass`, `scope`, `recursive`, `pageSize`, `cursor`, `countOnly`, `format` |
| `ReadTurboMCPGraphLoad` | `asset`, `graphName` | `format`, `detail`, `offset`, `maxChars`, `revision`, `entryFilter` |
| `ReadTurboMCPBlueprintLoad` | `assets` | `detail`, `graphFilter`, `format`, `tokenBudget` |
| `ReadTurboMCPRefs` | `asset` | `direction`, `kinds`, `pageSize`, `cursor` |
| `ReadTurboMCPRefsBatch` | - | `assets`, `folder`, `recursive`, `classFilter`, `direction`, `kinds`, `depth`, `compact`, `stopAtRoot`, `pageSize`, `cursor`, `includeSeeds` |
| `ReadTurboMCPOverrides` | `asset` | `include` |
| `ReadTurboMCPCommentList` | `asset` | `graphName`, `scope`, `offset`, `limit` |
| `ReadTurboMCPDataTable` | `asset` | `include`, `columns`, `textMode`, `offset`, `limit`, `rowFilter`, `revision` |
| `ReadTurboMCPCallLog` | - | `filter`, `limit`, `since` |
| `ReadTurboMCPCallCost` | - | `since`, `filter`, `cap` |
| `ReadTurboMCPToolSchema` | - | `toolset`, `tool` |
| `ReadTurboMCPMaterialLabels` | `asset` | - |
| `ReadTurboMCPMaterialLoad` | `asset`, `bIncludeInstanceOverrides`, `tokenBudget` | - |
| `ReadTurboMCPMaterialTrace` | `asset`, `outputProperty`, `tokenBudget` | - |
| `ReadTurboMCPMaterialBlocks` | `asset`, `tokenBudget` | - |
| `ReadTurboMCPMaterialInstance` | `asset` | - |
| `ReadTurboMCPPlayCheck` | - | `seconds`, `map` |
| `ReadTurboMCPTrace` | `action`, `nodeId` | - |
| `ReadTurboMCPBPLint` | `assets`, `checks` | `tokenBudget` |
| `ReadTurboMCPAssetCost` | `asset`, `cap` | - |
| `ReadTurboMCPWidgetProperty` | `asset`, `widget`, `target` | `property` |
| `ReadTurboMCPCommonButtonStyle` | `asset` | `property` |
| `ReadTurboMCPWidgetTree` | `asset` | - |
| `ReadTurboMCPWidgetInventory` | `rules` | `folder`, `recursive`, `matchMode`, `pageSize`, `cursor`, `loadUnloaded` |
| `ReadTurboMCPPureChecks` | `toolsets`, `arguments` | - |
| `ReadTurboMCPVcsState` | `assets` | - |
| `LookTurboMCPToolset` | - | - |
| `LookTurboMCPLayoutReport` | `asset`, `graphName` | `alignmentTolerance`, `scope`, `offset`, `limit` |
| `LookTurboMCPLayoutDoneCheck` | `asset`, `graphName` | `alignmentTolerance`, `scope` |
| `LookTurboMCPGraphPositions` | `asset`, `graphName` | `nodeIds`, `maxNodes`, `offset` |
| `LookTurboMCPWidgetPreview` | `widget` | `sampleValuesJson`, `functionName`, `size`, `execution` |
| `LookTurboMCPCapture` | `mode` | `asset`, `graphName`, `target`, `size` |
| `PreviewTurboMCPAssetDelete` | `assetPath` | - |
| `PreviewTurboMCPFunctionLibraryCreate` | `packagePath` | - |
| `PreviewTurboMCPDataAssetCreate` | `classPath`, `packagePath` | `initialFieldsJSON`, `save`, `addToSourceControl` |
| `PreviewTurboMCPBlueprintCreate` | `parentClass`, `packagePath` | - |
| `PreviewTurboMCPAssetDuplicate` | `sourceAsset`, `packagePath` | - |
| `PreviewTurboMCPPlayInvoke` | `worldPath`, `objectPath`, `functionName`, `arguments` | - |
| `PreviewTurboMCPCustomEventAdd` | `asset`, `graphName`, `name` | `inputs` |
| `PreviewTurboMCPDiagnosticConsole` | `target`, `command` | - |
| `PreviewTurboMCPDataAssetProperty` | `asset`, `property`, `operation`, `key`, `value`, `revision` | - |
| `PreviewTurboMCPPropertyValues` | `asset`, `values` | `widget` |
| `PreviewTurboMCPInterfaceRemove` | `asset`, `interface` | - |
| `PreviewTurboMCPDispatcherAdd` | `asset`, `name`, `inputs` | - |
| `PreviewTurboMCPFunctionRename` | `asset`, `function`, `newName` | - |
| `PreviewTurboMCPFunctionFlags` | `asset`, `function`, `pure`, `const` | - |
| `PreviewTurboMCPMergeMembers` | `sourceAsset`, `targetAsset` | `exclude` |
| `PreviewTurboMCPGraphTransfer` | `sourceAsset`, `sourceGraph`, `targetAsset`, `targetGraph` | - |
| `PreviewTurboMCPWidgetProperty` | `asset`, `widget`, `target`, `property`, `value` | - |
| `PreviewTurboMCPCommonButtonStyle` | `asset`, `value` | `property` |
| `PreviewTurboMCPWidgetAdd` | `asset`, `parent`, `widgetClass`, `name` | `slotFieldsJSON` |
| `PreviewTurboMCPWidgetRemove` | `asset`, `widget` | - |
| `PreviewTurboMCPWidgetClassReplace` | `asset`, `widget`, `newClass` | - |
| `PreviewTurboMCPWidgetSubtreeCopy` | `sourceAsset`, `sourceWidget`, `targetAsset`, `parent` | `autoRename` |
| `PreviewTurboMCPInterfaceAdd` | `asset`, `interface` | - |
| `PreviewTurboMCPLocalVariableAdd` | `asset`, `function`, `name`, `type`, `default` | - |
| `PreviewTurboMCPToolset` | - | - |
| `PreviewTurboMCPEnumAdd` | `path`, `values` | - |
| `PreviewTurboMCPVarsAdd` | `asset`, `variables` | - |
| `PreviewTurboMCPVariableRemove` | `asset`, `name` | - |
| `PreviewTurboMCPVariableRename` | `asset`, `name`, `newName` | - |
| `PreviewTurboMCPLocalVariableRemove` | `asset`, `function`, `name` | - |
| `PreviewTurboMCPLocalVariableRename` | `asset`, `function`, `name`, `newName` | - |
| `PreviewTurboMCPOverrideAdd` | `asset`, `functionOrEvent` | - |
| `PreviewTurboMCPWidgetRetarget` | `asset` | - |
| `PreviewTurboMCPComment` | `asset`, `graphName`, `action`, `nodes`, `box` | `text`, `color`, `size` |
| `PreviewTurboMCPGraphDead` | `asset` | `graphName` |
| `PreviewTurboMCPLocalVars` | `asset`, `graphName` | `names` |
| `PreviewTurboMCPNodeType` | `asset`, `words` | `graphName`, `limit` |
| `PreviewTurboMCPNodePins` | `asset`, `typeId` | `graphName` |
| `PreviewTurboMCPGraphKnots` | `asset`, `graphName` | - |
| `PreviewTurboMCPGraphTidy` | `asset`, `bForce`, `nodeIds` | `graphName`, `mainPath`, `horizontalGap`, `verticalGap`, `lanePitch`, `wrapAfter`, `layoutMode`, `routeWires`, `channelWidth`, `bCreateBoxes`, `geometryOffset`, `geometryLimit`, `planOffset`, `planLimit` |
| `PreviewTurboMCPGraphFixBackward` | `asset`, `graphName`, `bForce` | - |
| `PreviewTurboMCPGraphCheck` | `asset`, `graphName`, `text` | - |
| `PreviewTurboMCPGraphAppend` | `asset`, `graphName`, `text` | `continuation`, `placement`, `movableNodeIdsJson`, `containingCommentId` |
| `PreviewTurboMCPGraphReplace` | `asset`, `graphName`, `text` | - |
| `PreviewTurboMCPAssetUndo` | `asset` | - |
| `PreviewTurboMCPGraphGroupMove` | `asset`, `graphName`, `nodeIds`, `deltaX`, `deltaY` | `destinationBox` |
| `PreviewTurboMCPGraphGroupPlacement` | `asset`, `graphName`, `nodeIds` | - |
| `PreviewTurboMCPAssetRevert` | `asset` | - |
| `PreviewTurboMCPGraphSwapCall` | `asset`, `graphName`, `nodeId`, `replacementTypeId`, `keepOld` | `options` |
| `PreviewTurboMCPGraphRepoint` | `asset`, `graphName`, `sourceNodeId`, `sourcePin`, `targetPin` | `targetNodeId`, `targetTypeId`, `keepSource` |
| `PreviewTurboMCPBatchEdit` | `operations` | - |
| `PreviewTurboMCPGraphConnect` | `asset`, `graphName`, `sourceNodeId`, `sourcePin`, `targetNodeId`, `targetPin` | - |
| `PreviewTurboMCPGraphRemove` | `asset`, `graphName`, `nodes`, `links` | - |
| `PreviewTurboMCPBindFunction` | `asset`, `graphName`, `targetNodeId`, `targetPin`, `functionName` | `objectNodeId`, `objectPin` |
| `PreviewTurboMCPNodePinGrowth` | `asset`, `graphName`, `nodeId`, `count` | - |
| `PreviewTurboMCPVariableFlags` | `asset`, `name` | `instanceEditable`, `exposeOnSpawn`, `private` |
| `PreviewTurboMCPWidgetEvent` | `asset`, `graphName`, `widgetName`, `eventName` | - |
| `PreviewTurboMCPBlueprintReparent` | `asset`, `newParent` | - |
| `PreviewTurboMCPDelegateRetarget` | `asset`, `graphName`, `nodeId`, `functionName` | - |
| `PreviewTurboMCPBindNewEvent` | `asset`, `graphName`, `targetNodeId`, `targetPin`, `eventName` | - |
| `PreviewTurboMCPGraphSplitValue` | `asset`, `graphName`, `nodeId` | - |
| `PreviewTurboMCPGraphSequence` | `asset`, `graphName`, `groups` | `bSplitValues` |
| `PreviewTurboMCPGraphPatch` | `asset`, `graphName`, `text` | - |
| `PreviewTurboMCPMaterialTidy` | `asset` | `force` |
| `PreviewTurboMCPMaterialLabelPromote` | `asset` | - |
| `PreviewTurboMCPMaterialBlocks` | `asset` | - |
| `PreviewTurboMCPDataTableRows` | `asset`, `rows` | - |
| `PreviewTurboMCPGraphCopy` | `sourceAsset`, `sourceGraph`, `nodeIds`, `targetAsset`, `targetGraph`, `anchorNodeId` | - |
| `PreviewTurboMCPGraphCollapse` | `asset`, `graphName`, `nodeIds`, `memberName`, `memberKind` | - |
| `PreviewTurboMCPStructNew` | `path`, `fields` | - |
| `PreviewTurboMCPStructFields` | `struct`, `changes` | - |
| `PreviewTurboMCPVcsCheckout` | `assets` | - |
| `EditTurboMCPAssetDelete` | `assetPath`, `confirmation` | - |
| `EditTurboMCPFunctionLibraryCreate` | `packagePath` | - |
| `EditTurboMCPDataAssetCreate` | `classPath`, `packagePath` | `initialFieldsJSON`, `save`, `addToSourceControl` |
| `EditTurboMCPBlueprintCreate` | `parentClass`, `packagePath` | - |
| `EditTurboMCPAssetDuplicate` | `sourceAsset`, `packagePath` | - |
| `EditTurboMCPPlayInvoke` | `worldPath`, `objectPath`, `functionName`, `arguments`, `confirmation` | - |
| `EditTurboMCPCustomEventAdd` | `asset`, `graphName`, `name` | `inputs` |
| `EditTurboMCPDiagnosticConsole` | `target`, `command` | `confirmation` |
| `EditTurboMCPDataAssetProperty` | `asset`, `property`, `operation`, `key`, `value`, `revision` | - |
| `EditTurboMCPPropertyValues` | `asset`, `values` | `widget` |
| `EditTurboMCPInterfaceRemove` | `asset`, `interface`, `confirm` | - |
| `EditTurboMCPMenuActivate` | `target`, `widget` | - |
| `EditTurboMCPDispatcherAdd` | `asset`, `name`, `inputs` | - |
| `EditTurboMCPFunctionRename` | `asset`, `function`, `newName` | - |
| `EditTurboMCPFunctionFlags` | `asset`, `function`, `pure`, `const` | - |
| `EditTurboMCPMergeMembers` | `sourceAsset`, `targetAsset` | `exclude` |
| `EditTurboMCPGraphTransfer` | `sourceAsset`, `sourceGraph`, `targetAsset`, `targetGraph` | - |
| `EditTurboMCPWidgetSubtreeCopy` | `sourceAsset`, `sourceWidget`, `targetAsset`, `parent` | `autoRename` |
| `EditTurboMCPInterfaceAdd` | `asset`, `interface` | - |
| `EditTurboMCPLocalVariableAdd` | `asset`, `function`, `name`, `type`, `default` | - |
| `EditTurboMCPPlayInput` | `target`, `action`, `key`, `value`, `seconds` | - |
| `ReadTurboMCPEditQueue` | - | - |
| `EditTurboMCPCompile` | `assets` | - |
| `EditTurboMCPSave` | `assets` | - |
| `EditTurboMCPSaveWithoutThumbnail` | `assets` | - |
| `EditTurboMCPEnumAdd` | `path`, `values` | - |
| `EditTurboMCPVarsAdd` | `asset`, `variables` | - |
| `EditTurboMCPVariableRemove` | `asset`, `name`, `confirm` | - |
| `EditTurboMCPVariableRename` | `asset`, `name`, `newName`, `confirm` | - |
| `EditTurboMCPLocalVariableRemove` | `asset`, `function`, `name`, `confirm` | - |
| `EditTurboMCPLocalVariableRename` | `asset`, `function`, `name`, `newName`, `confirm` | - |
| `EditTurboMCPWidgetProperty` | `asset`, `widget`, `target`, `property`, `value` | - |
| `EditTurboMCPCommonButtonStyle` | `asset`, `value` | `property` |
| `EditTurboMCPWidgetAdd` | `asset`, `parent`, `widgetClass`, `name` | `slotFieldsJSON` |
| `EditTurboMCPWidgetRemove` | `asset`, `widget` | - |
| `EditTurboMCPWidgetClassReplace` | `asset`, `widget`, `newClass`, `confirm` | - |
| `EditTurboMCPWidgetRename` | `asset`, `widget`, `newName` | - |
| `EditTurboMCPWidgetsAsVars` | `asset`, `widgets`, `bIsVariable` | - |
| `EditTurboMCPOverrideAdd` | `asset`, `functionOrEvent` | - |
| `EditTurboMCPOverrideRemove` | `asset`, `functionOrEvent` | - |
| `EditTurboMCPFunctionAdd` | `asset`, `name` | `inputs`, `outputs` |
| `EditTurboMCPFunctionRemove` | `asset`, `name` | `acceptCallers` |
| `EditTurboMCPWidgetRetarget` | `asset` | - |
| `EditTurboMCPWidgetBindAdd` | `asset`, `widget`, `property` | `function` |
| `EditTurboMCPComment` | `asset`, `graphName`, `action`, `nodes`, `box` | `text`, `color`, `size` |
| `EditTurboMCPGraphDead` | `asset` | `graphName` |
| `EditTurboMCPGraphKnots` | `asset`, `graphName` | - |
| `EditTurboMCPGraphTidy` | `asset`, `bForce`, `nodeIds` | `graphName`, `mainPath`, `horizontalGap`, `verticalGap`, `lanePitch`, `wrapAfter`, `layoutMode`, `routeWires`, `channelWidth`, `bCreateBoxes` |
| `EditTurboMCPGraphFixBackward` | `asset`, `graphName`, `bForce` | - |
| `EditTurboMCPLocalVars` | `asset`, `graphName` | `names` |
| `EditTurboMCPCallLog` | `enabled` | - |
| `EditTurboMCPCallLogClear` | `confirm` | - |
| `EditTurboMCPTrace` | `action`, `nodeId` | - |
| `EditTurboMCPGraphAppend` | `asset`, `graphName`, `text` | `continuation`, `placement`, `movableNodeIdsJson`, `containingCommentId`, `previewToken` |
| `EditTurboMCPGraphReplace` | `asset`, `graphName`, `text` | - |
| `EditTurboMCPAssetUndo` | `asset`, `confirm` | - |
| `EditTurboMCPGraphGroupMove` | `asset`, `graphName`, `nodeIds`, `deltaX`, `deltaY` | `destinationBox` |
| `EditTurboMCPAssetRevert` | `asset`, `confirm` | - |
| `EditTurboMCPGraphPositions` | `asset`, `graphName`, `positions` | - |
| `EditTurboMCPGraphSwapCall` | `asset`, `graphName`, `nodeId`, `replacementTypeId`, `keepOld` | `options` |
| `EditTurboMCPGraphRepoint` | `asset`, `graphName`, `sourceNodeId`, `sourcePin`, `targetPin` | `targetNodeId`, `targetTypeId`, `keepSource` |
| `EditTurboMCPBatchEdit` | `operations` | - |
| `EditTurboMCPGraphConnect` | `asset`, `graphName`, `sourceNodeId`, `sourcePin`, `targetNodeId`, `targetPin` | - |
| `EditTurboMCPGraphRemove` | `asset`, `graphName`, `nodes`, `links` | - |
| `EditTurboMCPBindFunction` | `asset`, `graphName`, `targetNodeId`, `targetPin`, `functionName` | `objectNodeId`, `objectPin` |
| `EditTurboMCPNodePinGrowth` | `asset`, `graphName`, `nodeId`, `count` | - |
| `EditTurboMCPVariableFlags` | `asset`, `name` | `instanceEditable`, `exposeOnSpawn`, `private` |
| `EditTurboMCPWidgetEvent` | `asset`, `graphName`, `widgetName`, `eventName` | - |
| `EditTurboMCPBlueprintReparent` | `asset`, `newParent`, `expectedParent`, `confirmation` | - |
| `EditTurboMCPDelegateRetarget` | `asset`, `graphName`, `nodeId`, `functionName` | - |
| `EditTurboMCPBindNewEvent` | `asset`, `graphName`, `targetNodeId`, `targetPin`, `eventName` | - |
| `EditTurboMCPGraphSplitValue` | `asset`, `graphName`, `nodeId` | - |
| `EditTurboMCPGraphSequence` | `asset`, `graphName`, `groups` | `bSplitValues` |
| `EditTurboMCPPinDefault` | `asset`, `graphName`, `nodeId`, `pinName`, `value` | - |
| `EditTurboMCPGraphPatch` | `asset`, `graphName`, `text` | - |
| `EditTurboMCPMaterialTidy` | `asset` | `force` |
| `EditTurboMCPMaterialLabelPromote` | `asset` | - |
| `EditTurboMCPMaterialBlocks` | `asset` | - |
| `EditTurboMCPMaterialInstanceSet` | `asset`, `overrides` | - |
| `EditTurboMCPDataTableRows` | `asset`, `rows` | - |
| `EditTurboMCPGraphCopy` | `sourceAsset`, `sourceGraph`, `nodeIds`, `targetAsset`, `targetGraph`, `anchorNodeId` | - |
| `EditTurboMCPGraphCollapse` | `asset`, `graphName`, `nodeIds`, `memberName`, `memberKind` | - |
| `EditTurboMCPStructNew` | `path`, `fields` | - |
| `EditTurboMCPStructFields` | `struct`, `changes` | - |
| `EditTurboMCPVcsCheckout` | `assets` | - |

### Native toolsets on Unreal 5.9

The native Unreal 5.9 toolsets stay available next to TurboMCP. A native tool skips the TurboMCP guards: it has no preview, no confirmation, no transaction guard, no recovery lock and no call record. `ReadTurboMCPToolHelp` prints this rule and the known traps for each native tool. With no arguments, it also lists the areas below. The plugin skill `/Skills/TurboMCP/native-routing` (from `AgentSkillToolset.GetSkills`) gives the same map.

TurboMCP has no tools for these areas. Use the native toolsets.

| Area | Native toolsets |
| --- | --- |
| Widget move, wrap, replace, animations | `UMGEditor.WidgetBlueprintEditorSubsystem` |
| View models, widget analysis | `MVVMToolset`, `WidgetStaticAnalysisToolset` |
| UI state and input | `CommonUIToolset`, `InputToolset`, `SlateInspectorToolset`, `WidgetFinderSubsystem`, `SlateDebuggerSubsystem` |
| Animation and Sequencer | `AnimBlueprintDslToolset`, IK Rig toolsets, `LevelSequenceEditorSubsystem`, SequencerScripting libraries |
| Gameplay systems | `GameplayTagsToolset`, `GASToolsets`, `StateTreeToolset`, `AIModuleToolset`, `GameFeaturesToolset` |
| Effects and procedural content | `NiagaraToolsets`, `PCGToolset`, `MetaSoundToolset`, `TextureGraphTools` |
| Material authoring | `MaterialToolset`, `MaterialInstanceToolset`. These writes leave no undo entry over MCP. |
| Levels, actors, meshes | `LevelToolset`, `ActorToolset`, `StaticMeshToolset`, `SkeletalMeshToolset` |
| Asset move, folders, tags | `AssetToolset` |
| Source control history and changelists | `SourceControl.SourceControlHelpers` |
| Logs, console variables, performance | `LogSubsystem`, `ConsoleSubsystem`, `PerfToolset` |
| Scene and viewport images | `SceneCaptureToolset` |
| Plugins, settings, tests, Live Coding | `PluginToolset`, `ConfigSettingsToolset`, `AutomationTestToolset`, `LiveCodingToolset` |

The full inventory and the overlap of each TurboMCP tool are in the [5.9.0-release overlap audit](../audit/ue59-release-overlap-2026-12-19.md).

To hide risky native tools for a whole project, see [Hide native tools in a project](native-tool-blocking.md).
