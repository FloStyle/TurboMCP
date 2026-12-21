# November 14 placement and search reconciliation

This is an integrator source review, not a new implementation or runtime result. The four November 9 placement reports and the November 13 bulk-search report remain open.

## NOV09-02 and NOV09-03: append placement

`PlanPlacement` in `TurboMCPGraphAppendPlacement.cpp` chooses the first fixed execution attachment for an appended block. It has a special in-gap case for **one** new execution node. The general planner lays all new forms out as one dependency block, then searches for a collision-free translation near fixed connections. It does not split independent groups by anchor or shift an existing downstream tail. The current local mode can refuse when that whole block has no local space.

The reported four-group case explicitly requested `outside`. Current tool help and the native placement test define that mode as placing new nodes beyond existing graph bounds while preserving existing nodes; long boundary wires are disclosed. The reported far-right result is consistent with that contract. Per-anchor placement is a requested feature, not evidence that `outside` silently broke its documented contract. Changing `outside` into an inline mode would invalidate the existing safety and test contract.

**Execution order:** First specify NOV09-02's tail-movement boundary: which fixed nodes may move, the complete preview of those movements, refusal when the boundary is incomplete, and exact undo. Its acceptance fixture must cover a boxed section and unrelated lanes. Only then specify NOV09-03's per-anchor grouping and local collision policy. A group with conflicting fixed anchors must refuse or request explicit positions; it must not silently use the first anchor. Pure inputs remain beside their consumer. Preview and edit must agree on every new coordinate. No production assignment is approved by this note.

## NOV13-03: safe bulk-search coverage

The existing NodeFind and WidgetInventory dependency preflight refuses an unloaded Blueprint when its hard-dependency walk reaches a map, redirector, missing registry metadata, or the traversal budget. This preserves the no-map-load boundary. NodeFind's integrated loaded-object path bypasses that preflight only for a valid Blueprint already resident in the editor; its focused inventory test passed. Unloaded coverage remains incomplete and explicitly counted.

Stock Unreal 5.8.4 exposes Find-in-Blueprints indexed search data through `FFindInBlueprintSearchManager::GetSearchDataForAssetPath` and `ProcessEncodedValueForUnloadedBlueprint`. The record can be absent, unindexed, or stale, and the imaginary-data API has a `GetBlueprint()` path that force-loads the asset. Indexed search is therefore a possible **separate, labelled evidence source**, not an exact replacement for a live node/pin read or proof of exhaustive results. A safe investigation must establish index freshness and extract graph/node identifiers without calling force-load paths. Otherwise the response must remain `complete=false` with skipped assets and reasons. Do not weaken the dependency preflight to increase counts.

The field assets and exact original revision are unavailable. The prior full append wrapper failure on its literal-count assertion is retained; the focused inventory pass does not certify that wrapper.

Unreal 5.9.0 review (2026-12-21): the API is the same, and a decode of the saved tag can load a string table asset. The design, its size and the owner decisions are in [NOV13-03 saved index search on Unreal 5.9.0](../nov13-03-saved-index-ue59.md).

## NOV10-02: one-client policy refusal

The November 10 report says every read call failed in one of six concurrent clients, while the other clients and editor kept working. It does not retain an exact failing tool name, error payload, client toolset list, or transport log. Current `TurboMCPToolPolicy::IsAllowed` has distinct text for an unknown policy entry, a disabled preference, and a recovery latch; none uses the reported phrase "tool policy unavailable." `TurboMCPCallRecorder.cpp` checks the wrapped tool and policy before executing it, but this source review cannot establish whether that client's error came from the plugin, a stale client registration, or the external MCP layer. The earlier NOV09-18 discovery fix only covers known unknown-name and disabled-tool paths. Do not infer a concurrency defect or close NOV10-02 from those tests.

At the next occurrence, preserve one exact request and response (toolset, bare tool name, parameters with project data removed), a contemporaneous `list_tools` result for the failing and a working client, plugin status and tool-policy output, and the matching editor/MCP transport log interval. Compare the same read call in both clients without restarting. This evidence determines which layer can own a bounded repair. No code assignment is approved by this review.

## NOV05-16: placed widget class replacement

Source reconciliation confirms that the existing tree-sync `replace` verb is a subtree rewrite, not an in-place class conversion. Its public contract lists removed widgets and warns that its text is not a lossless backup. It cannot satisfy WT-17/FT-143 merely because it uses the word replace. The report requests preservation of the widget name, parent slot, sibling order and compatible properties; remove/add already failed those expectations in the field. This remains an open feature.

The implementation contract must include a preview of copied and incompatible properties, child-capacity compatibility, variable and bound-event references, animation bindings, and an explicit refusal list before mutation. Apply must revalidate that preview, preserve parent slot and sibling order, and provide exact undo without saving or compiling automatically. A plain Button-to-framework-button case and a ListView-to-dynamic-entry-box case require separate compatibility decisions: collection entries are not ordinary panel children. Unsupported conversions must be disclosed as unsupported, not counted as implemented capability. The next step is a bounded design/source review of Unreal's widget replacement APIs and reference repair before approving an implementation scope.

### Engine API review

The local 5.8.4 source exposes `FWidgetBlueprintOperationUtils::ReplaceWidgetWithTemplate`. Its preflight checks widget-tree identity, circular references and the parent BindWidget property's class requirement. It then calls `ReplaceWidgetsWithTemplateClass`, followed by `FixupWidgetBlueprintReferences` for a variable widget. The inner helper exports/imports properties, replaces the parent child or root, transfers panel children, renames the old object into the transient package, deletes it, marks the Blueprint structurally modified and replaces variable references.

This helper is not an atomic preservation contract. It creates the replacement before checking every reparenting outcome, returns false from paths that have already created objects, and explicitly permits incompatible child-slot properties to be silently dropped. The transfer loop does not establish replacement panel capacity before moving children. These findings rule out directly wrapping this API as a safe preview/apply tool. Before implementation, specify capacity and property compatibility preflight, graph/event/animation reference validation, and verified rollback for each mutation stage. Verify structural-modification side effects against the separate-compile contract. No runtime conversion was attempted and no engine source was changed.

## NOV09-05: confirmed row-union cause and repair contract

The archived TD-76 observation requests two wraps in a 15-node chain of test/optional-action repeats. Both the branch bypass and action output enter the next repeat. Current ArrangeRows excludes only wires whose source is in WrapAfterNodes. Its remaining undirected row union follows the bypass, reconnecting the action and continuation into one row. Final WrapAfter validation then refuses. This is a concrete source explanation of the reported refusal; no new editor reproduction is claimed.

This can be repaired independently of tail shifting: WrapAfter already applies only to selected movable nodes. Remove NOV09-02 as an implementation dependency for this item; retain existing fixed-node, comment and collision boundaries.

Approved contract: represent a requested wrap as an explicit set of execution edges entering one common continuation. Find the finite optional-action region containing the requested action, including its branch bypasses. Require every forward exit from that region to reach the same continuation; reject cycles, feedback, conflicting exits, ambiguous anchors or an incomplete selected region. Separate rows using the complete edge boundary, not by adding the branch to WrapAfterNodes (that would also cut its action path). Preserve the action path on the earlier row. Multiple requested wraps must compose deterministically. Keep original node-ID selection and public parameters compatible; disclose the resolved continuation and bypass boundary in preview. All affected row-ordering and row-break scoring must use the same boundary. Never rewire, remove or synthesize execution links to obtain the layout.

Focused acceptance: reproduce three optional-action repeats with two requested wraps. Assert every bypass and action link survives, next-repeat execution pins occupy the lower row, preview/edit coordinates agree and undo restores original geometry. Include conflicting-exit and partially selected-region refusals with no mutation. A plain linear wrap remains supported. Review one native screenshot of the repeated-chain result; no full cascade rerun is required for this slice.

### NOV09-05 integration evidence

Reviewed candidate `3e0c774ef8a9416b36ecccca11ff452513753d1c` against approved base `c787313e27bcf23a29d0ebf509e7aecb3084d464`, assignment `nov14-converging-wrap`. The planner now separates all incoming edges at an approved common continuation, preserves execution links, and reports resolved boundaries in preview. Existing scope/comment/collision guards remain.

Execution `3b655a5ed8104ef7994a6b56f3e95a60` passed the build and selected `test-graph-append` wrapper. Native TidyFeedback exercised three optional-action repeats with two wraps, exact link preservation, planned/applied geometry agreement, transactional undo, incomplete-selection refusal and conflicting-exit refusal. The native OptionalRepeats screenshot was inspected: three separated rows, aligned branch/action pairs, readable labels and no overlapping nodes. This is a six-node synthetic fixture, not a replay of the private 15-node graph. Plain linear wrapping was not given a new dedicated assertion in this slice.

Earlier run `c2ffa92ffefc41088be01c7da2e912f7` failed five undo assertions: the newly created fixture nodes and graph lacked transactional flags. The fixture was corrected without weakening the assertions. The later successful run does not erase that failed evidence. No engine changes were made.

## NOV10-11: supported multi-target self pins misclassified by the reader

Source review found a concrete independent defect: RenderPinValue in TurboMCPGraphText.cpp rejects every non-execution input with LinkedTo.Num() != 1. Stock 5.8.4 EdGraphSchema_K2::DetermineConnectionResponseOfCompatibleTypedPins explicitly permits multiple scalar self connections when the owning UK2Node allows multiple selfs and no array source is connected. Therefore a legitimate multi-target call can be labelled malformed. The one-time field report supplies neither exact endpoints nor the number of sources, so this is a plausible cause, not confirmation of that original graph.

Approved next repair contract: render all valid scalar target endpoints for engine-supported multi-self calls as clearly labelled inspection-only evidence; preserve endpoint order and exact identifiers. Validate every reciprocal wire and reject null, duplicate, same-direction, cross-graph and unsupported multi-value inputs. Do not make this observation appendable syntax or silently choose the first target. Keep existing single-target output unchanged. Add a synthetic engine-schema-created multi-target impure call fixture, verify both endpoints and no malformed diagnostic, and retain malformed ordinary-value coverage. Verify reader calls do not mutate links or dirty state. Review help/output wording and disclose that this does not establish the cause of the historical field observation. No engine edit is needed.

### Multi-target repair evidence

Candidate `4a275905` implements the supported scalar multi-self case as inspection-only text with exact endpoints in connection order. Single-source syntax is unchanged; malformed and unsupported multi-source values retain their diagnostic. No public parameters changed. The fixture creates two targets using the native schema, connects the call to its function entry, and checks endpoint reporting, unchanged links and dirty state.

Build and `test-graph-text-guards` passed in `ca280e86c5de40f88fcd2f1dd7f3fd67`, including `TurboMCP.GraphText.SharedValueRepair`. Preserve earlier failures: `4409c654c0814c2c9cf098b492a5b54c` exposed a non-static schema API call corrected before runtime; `0300dbf08f8e4f5f8e4b67ee7c40b4b7` failed the new fixture because its call was unreachable until connected to the function entry. Assertions were retained. `539004b607c84a1bbdfb15a9e657777c` passed the append wrapper but did not run this reader fixture and is not reader acceptance evidence.

The concrete reader defect is implemented and tested. NOV10-11 remains an unresolved historical investigation: the original field graph and exact endpoints are unavailable, so this does not prove its cause. No additional test coverage is claimed for every malformed target variation.


## NOV09-04: section growth source reconciliation

At revision 64de766c, ArrangeRows groups execution components and attaches upstream pure expressions, then stacks the resulting rows vertically. The existing-box loop calls it at the original comment's padded top-left. Only afterward does it enlarge PlannedWidth and PlannedHeight to fit those positions. There is no obstacle-aware choice between additional rows and additional columns. This explains why free space to the right does not currently help a vertically blocked arrangement; the private 65-node graph has not been replayed.

Scope output also incorrectly says all comment boxes remain fixed anchors. Selected complete boxes can already be resized through bWouldFit and the comment apply loop. Repair the wording to distinguish fixed top-left anchors, resized selected boxes, and untouched surrounding boxes. Do not describe a rolled-back or partially restored result as unchanged without the existing restoration checks.

Next implementation contract: retain the original top-left and exact outside-selection geometry. Plan a deterministic rightward alternative when the normal selected-section arrangement would hit fixed geometry. Treat connected execution paths and their pure inputs as coherent groups; explicit wrap boundaries must retain their requested vertical order. Check the complete grown comment rectangle against unrelated fixed sections, not only its member nodes. Nested comments and single connected branching groups must be handled explicitly; packing disconnected rows alone is only a partial implementation. Never silently move neighbors, change links, or reduce collision clearance. Compare candidate layouts before applying, expose resized bounds in preview, and preserve exact undo. If no valid alternative exists, refuse with the blocking section/node identity and explain the required additional scope.

This section-growth repair can be implemented independently of NOV09-02: it rearranges an explicitly selected complete section, whereas NOV09-02 grants controlled movement to existing append-tail nodes. Remove that dependency; it does not authorize either operation to widen the other's scope.

Focused acceptance must include a fully selected boxed section with a fixed section directly below and free rightward space, a connected branching case, explicit wraps, nested comments, and an obstacle to the right that causes a no-mutation refusal. Verify preview/apply agreement, outside-node and outside-box geometry, links, and undo. Inspect one successful native capture. Keep unsupported shapes or unproved field equivalence recorded; do not close the whole record on a disconnected-row-only fixture.

### Section-growth partial evidence

Follow-up: candidate `726e44f4` passed build and the registered append workflow in execution `e24e7037c38d4a139b28f82405a69e09`. The added native refusal case places obstacles below and to the right, then checks unchanged positions, links, box sizes and dirty state after preview and edit refusal. This does not validate connected-branch reshaping.

Candidate `46049b3a` retains row-layout lane identities and permits forward execution lanes to pack in dependency order. Data expressions, feedback and explicit wrap boundaries remain joined; a cyclic group dependency refuses the alternative. This candidate is implemented but untested. Native connected-branch, nested-section and wrap acceptance remain outstanding. NOV09-04 stays open.

Native follow-up `30ef2b97` was built and executed in `eb6946ca0c78488899a34d96db4718f4`; the registered workflow failed the connected-section width-growth assertion. The inspected BranchSectionGrowth capture also shows the false-branch wire crossing the other call node. Thus the lane alternative is **not accepted for integration**. Translating lanes to one baseline is insufficient even when node rectangles do not overlap. Retain the assertion and add a wire-clearance-aware arrangement before acceptance; do not count the successful apply/undo or other passing cases as a passing workflow. The worker-scope command against the original assignment base also rejects the combined integrator branch because it includes integrator-owned capability/tracking updates; this is not a passing scope result. The production delta from integrated main is confined to the three assigned source/test files, with a separate integrator evidence document.

Candidate 29854783 builds and passes the registered test-graph-append workflow in run 230b06132e3842b49b9282dcd9525856. The added native SectionGrowth fixture verifies three independent event/call components pack rightward above a fixed neighboring box, preview/apply positions agree, links and outside geometry remain unchanged, and undo restores positions and section size. The native 1600x900 capture was inspected: components are spaced horizontally, with the neighboring box below unchanged. This is partial evidence, not completion of NOV09-04.

Failed run 26758cd43278415a819ea3539f14c81a is retained: the initial fallback used reader IDs while native comment membership contained object names, so the planner refused the valid fixture. Candidate 29854783 accepts both established identifier forms; assertions were not weakened. Connected branching reshaping, native nested/wrap cases and right-obstacle refusal remain outstanding. The partial batch is approved for integration; NOV09-04 remains in progress. Scope check passed for candidate 298547837570e88713d1bce6a189a05c9f6666b8 against base cf4d16801975999bc3ee9974fd032981171326fb. Repository structure and offline validation passed (e325f554d24c42c29cf4cafd609850d2).

Candidate 6fd4b9a0 builds, but execution 4fec8bb34c0848298da635f17fd2b3fc still fails the native width-growth assertion. Its inspected screenshot shows separated branch wires, but this is not fallback acceptance: the larger fixture box permits the normal layout. Candidate 86256b8d now derives the blocking neighbor position from an unobstructed native baseline, explicitly asserts that baseline needs downward growth, and reports final dimensions. This fixture correction is not yet executed. Both failed executions remain retained; the batch remains unaccepted and off main.

Execution a93fa84a163f478c8ee28474b56bd968 built successfully but retained the growth assertion failure: applied width=1000, height=560, obstacle Y=594. The first native baseline measured 602 pixels, so placing the obstacle only eight pixels inside that first result did not block the repeated layout. Candidate 9e3810ba places the obstacle halfway into required growth and explicitly checks a second unobstructed plan still overlaps it. No assertion was removed. This fixture revision is pending execution; no acceptance or field-equivalence claim is made.


Execution 1853e04a7f7c46b1ba2f3bafbfe63e8b at b002306d passed build and the registered append workflow, including TidyFeedback. Visual review prevents treating this as full acceptance: the nested fixture's comment was empty because its title strip excluded the intended nodes (node Y=90, child content started at Y=112). The next fixture moves the child title above the nodes and explicitly checks two original members and unchanged membership after apply. Connected packing now exercises the obstructed baseline and passes width/height, links, preview and undo assertions; its screenshot still warrants inspection of the neighboring comment's rendered boundary and crossed branch wires. Do not close NOV09-04 or integrate this pending batch based on this passing rerun alone.


### Native anchor and nested-content repair

Candidate 80ddb082 corrects BoxRect to use stored outer coordinates. Previously it offset Y by the title height and subtracted that height from the size, although Apply wrote those values as stored coordinates. This shifted selected comments and let the geometry check overlook the rendered boundary. The fixture now explicitly checks selected and child anchors, original nested membership, actual bottom clearance, links and undo.

Build and registered test-graph-append passed in fdb15cd0153a41ae83db097eefe7377d. Native BranchSectionGrowth and SectionGrowthNested captures were inspected: the neighboring section is separated; the populated child retains its event/call. The connected branch wires cross each other but do not cross node rectangles. This is accepted partial progress, not closure: retain native explicit-wrap acceptance, routing refinement and unavailable private-field equivalence. The passing run does not erase earlier failed runs or the previous empty-child fixture gap. The integrated source delta is reviewed against private main 7358c3f1; the original worker scope failure on the mixed integrator branch remains recorded, not represented as a pass.


### Scoped wrap follow-up still open

Candidate f45d2c7f orders ready sibling groups by their common source's native output-pin Y (lower arms packed into earlier/lower columns), preserving dependency order. It also adds a native selected-section fixture with an explicit event-to-call wrap. Build passed; registered workflow 1b552af5563c4ee294d4de8cdcd1199f failed because SectionGrowthWrapped could not clear the unrelated comment below. This is not accepted support for wrapped section packing. The fixture returned before the connected-branch ordering check, so that change has build evidence only and remains off main. Investigate the wrapped component's retained vertical span and the available rectangle before changing layout or fixture dimensions; do not flatten the requested wrap or weaken the collision guard.

### Scoped wrap and branch routing accepted

Candidate da10e517 keeps a ready wrapped continuation adjacent to its preceding row without bypassing dependency order. Unrelated event rows previously inflated the connected component span retained by rightward packing. Build and registered test-graph-append workflow passed in 7a0b9e480d3d4a69a3cd2bfa40f70f68. Native BranchSectionGrowth and SectionGrowthWrapped screenshots were inspected: branch wires do not cross, the explicit lower row is retained and both sections clear their fixed neighbor. Existing nested membership, preview/apply, links, undo and blocked-growth assertions passed. NOV09-04 is implemented with focused runtime evidence; this does not certify the unavailable private field graph or resolve NOV09-02/03. Earlier failed runs and fixture corrections remain part of the evidence.

Offline validation ef85ce6c198a47a39dd2dbe7a59f2262 finished with 25 checks passed and validate-repo failed for stale generated capability inventory. After regenerating that inventory, the focused validate-repo rerun passed. The original full-run failure is retained; no full-rerun success is claimed. Release provenance remains pending independently.

### NOV13-03: unloaded index API review (stock 5.8.4)

Source review found a viable registry-encoded metadata path, but not permission to treat a global index query as a synchronous complete scan. In Kismet/Private/FindInBlueprintManager.cpp, BeginSearchQuery enables pending indexing; GetNextSearchDataForQuery can repeatedly defer assets and sleep while indexing proceeds, and can exclude an unexpectedly unindexed asset. ContinueSearchQuery returning false therefore does not establish coverage of every requested registry asset. Do not run this wait loop on the editor game thread.

ProcessEncodedValueForUnloadedBlueprint reads the on-disk Asset Registry tag with GetAssetByObjectPath(path, true), validates version metadata, and constructs an imaginary Blueprint without loading the asset in that function. Correction after inspecting the complete public declaration: GetSearchDataForAssetPath is exported and public, and returns a cache copy under a lock without initiating a query. QuerySingleBlueprint requires a loaded UBlueprint. This suggests decoding a bounded per-asset copy of the saved registry tag, rather than starting global search or rebuilding the index. The manager initialization and imaginary-data traversal still require a complete side-effect review before implementation.

Required next evidence: prove registry freshness against the saved package, inspect node/class/pin coverage of the decoded schema, retain loaded/unsaved live reads as authoritative, and distinguish saved-index candidates from exact live matches. Missing, old-version, stale or unsupported metadata must remain explicit coverage gaps; an empty candidate list is not a complete negative result. No CacheAllAssets, rebuild, save, checkout, map load or force-load fallback is authorized by this reader design. No new capability is claimed from this source review.

#### Saved metadata coverage and next implementation boundary

Further stock-source inspection: UEdGraphNode::AddSearchMetaDataInfo records the ListView title, short class name, full node GUID and comment. AddPinSearchMetaDataInfo records display names and default text. These fields are useful but are not identical to the live NodeFind contract (object names, full class paths and specialized node identities must be reconciled). Do not silently mix the two match semantics or infer a complete negative result from an index that omits a field.

GetSearchDataForAssetPath only locks and copies the existing entry; using an already initialized manager avoids BeginSearchQuery's indexing trigger. Imaginary data has protected raw metadata and several non-exported traversal methods, while GetBlueprint explicitly force-loads: do not use it. ConvertJsonStringToObject is exported, but it asserts on invalid version information and deserializes an encoded lookup table. A plugin adapter must validate the envelope and use package custom versions before decoding; version compatibility alone is not proof of freshness. Keep this capability unimplemented until a bounded adapter proves saved-package identity, no-load behavior and exact supported fields. Prefer a small synthetic saved/modified/unindexed fixture over a project-wide repeated scan.

### Saved package identity does not establish index completeness

Additional stock 5.8.4 source inspection found that Blueprint.cpp emits the
FindInBlueprintsData tag using QuerySingleBlueprint with bRebuildSearchData=false
(around lines 1115-1122 and the saving/cooking path around 1167-1174). Therefore
matching registry metadata to the current package is necessary but insufficient:
the saved package can itself contain cached or empty search data. A timestamp or
package hash must not upgrade index candidates into exhaustive live-node results.

FindInBlueprintManager.cpp:3671 decodes a binary version/size/FText lookup-table
envelope followed by JSON. It checks version validity with checkf, then reads the
lookup table through engine deserialization. Merely checking the outer string
length is not proof that malformed nested text data is safe to decode. The
unloaded helper at line 2298 validates versions and creates imaginary metadata;
it does not establish that every node/pin field is indexed.

Implementation decision: keep exact live search and saved-index candidate
coverage distinct. A future bounded adapter must preserve complete=false when
only candidates are available, give per-asset provenance and gaps, and never
load a rejected dependency to turn a candidate into an exact match. This is not
a completed repair of NOV13-03. Next review should inspect QuerySingleBlueprint
cache invalidation and the serializer's bounded-read behavior before choosing
an adapter; do not spend an editor run on an unproven completeness assumption.
