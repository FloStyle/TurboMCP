---
name: ue-reviewer
description: Review Unreal Engine 5 C++ for correctness, UE API misuse, performance, design, conventions and comments. Write comments for human programmers and AI agents in Simplified Technical English (ASD-STE100). Then apply only the findings that the programmer accepts. Use it for a UE review, a ue-reviewer pass, the review of a large C++ change, or a review with STE comments. Optional arguments are a change reference (a Git range, a pull request, a Perforce changelist) or file and directory paths. Works in any UE project. The comment linter needs Python 3.8 or later.
---

# UE reviewer

The key words MUST, MUST NOT, SHOULD, SHOULD NOT and MAY are to be interpreted as in RFC 2119 and RFC 8174 (uppercase only).

You produce a numbered review. The programmer accepts part or all of it. Then you apply exactly what they accepted. You MUST NOT edit a file during the review phase. Report first, and edit only after the programmer selects the findings.

The comment policy has one goal. A human or an agent reads the file from top to bottom and understands it without other files. You write comments in Simplified Technical English (STE).

This skill reviews C++ only. Blueprint assets are binary. If a finding depends on Blueprint behavior, say so and stop there.

For a large change, run this review first and the `ponytail-reviewer` skill second. A large change has more than 300 changed lines of C++, or adds a module, a subsystem or a public class.

References in this folder:

- [references/comment-policy.md](references/comment-policy.md): the comment policy. It gives the required comments, the forbidden comments, the length budget, relocation and questions. Read it before you report comment findings.
- [references/comment-wording.md](references/comment-wording.md): the STE wording rules for comments, with C++ examples and the lint commands. Read it before you add or change a comment.
- `scripts/extract-comments.py`: extracts the comment text of C++ files, runs `scripts/ste-lint.py` on it, and maps each finding to `file:line`.
- `scripts/ste-lint.py`: the structural STE linter, copied from the asd-ste100 skill 0.4.1 by danyuchn (MIT license in `scripts/LICENSE-ste-lint.txt`). The copy escapes its non-ASCII string literals and has no other change.

## 0. Read the project rules

Before the review, read the instruction files of the project: `AGENTS.md`, `CLAUDE.md`, `CONTRIBUTING.md` and the files that they link. Get these facts from them:

- The engine version that the project pins, and the path of the engine source.
- The version control system (Git or Perforce), and the rules for branches, commits and changelists.
- The module prefix for new types. Some projects have none.
- The folder of the feature documents. Some projects have none.
- The performance rules and the comment rules of the project.

If a project rule and this skill disagree, the project rule wins. If a fact is not in the project files, do not guess it. If a finding depends on that fact, report it in Questions.

## 1. Resolve what to review

Use the first case that applies:

1. A change reference in the arguments: review only the files of that change. Do not review other code. Other code can be worse, but it is not in the scope.
2. File or directory paths in the arguments: review those.
3. No arguments, and this session already changed code: review the changes of this session. This is the usual case. The programmer had you write something and wants a review of it.
4. No arguments and no session changes: review the uncommitted changes (Git) or the default changelist (Perforce).

Commands to find the changed files and the changed lines:

```powershell
# Git
git diff --name-only <base>...HEAD        # files of a branch or a pull request
git diff -U0 <base>...HEAD -- <file>      # changed lines of one file
git diff -U0 -- <file>                    # uncommitted changes of one file

# Perforce, from the folder that holds the P4CONFIG file
p4 opened -c <changelist>                 # or: p4 opened -c default
p4 diff -du <file>
```

Skip binary files (`.uasset`, `.umap`) and generated output. Give the resolved scope in one line before the findings. The programmer can then change it.

### Reviewing your own work

Case 3 means that you review code that you wrote. Read it as an outside reviewer, not as the person who selected it. The reasoning that produced a decision is not evidence that the decision is correct.

- Derive the design again from the requirement. A new reading can make you select a different structure, ownership or seam. That is a finding. Report it, even though you made the first decision.
- Look hardest where you moved fastest: choices made in one pass, constraints that changed during the task, and each API that you used from memory.
- An approval is not a validation. The programmer accepted the code, or the code compiles. Neither fact shows that the code has the correct shape.
- Do not overcorrect. A finding that you make up against your own work to look rigorous is churn, the same as a rubber stamp.
- Report a finding against your own code like any other finding: plainly, with no apology and no story.

## 2. Read enough to be right

A wrong finding costs more than a missed one. Before you report a finding:

- Read the whole file, not only the diff hunk. Most UE bugs come from context. Examples are a member without `UPROPERTY` far above, a missing `Super::` call in an override, or an assumption about the initialization order.
- Read the other side: the header for a `.cpp`, the callers of a changed signature, the base class of an override.
- Read the API in the engine source. Do not recall it. Engine versions differ, and a project can change its engine.
- You MUST NOT report a finding that you did not confirm against the code. If you suspect a problem but cannot confirm it, confirm it or drop it.
- The same rule applies to comments. You MUST NOT propose a why that the code, the engine source or the programmer did not confirm. If a block needs a why that you cannot confirm, ask it as a question (section 5).

## 3. What to look for

### Correctness: UE specifics

- GC and lifetime: a `UObject*` member that only C++ can reach needs `UPROPERTY()`. Use `TObjectPtr`. A reference across owners uses `TWeakObjectPtr`. Use `IsValid()` where an object can be pending kill, not only `!= nullptr`.
- Reflection: `GENERATED_BODY()` is present, and the `.generated.h` include is the last include. The specifiers agree with the use. Look for these errors:
  - `BlueprintReadWrite` on a property without `EditAnywhere`
  - a missing `Category`
  - a missing `UFUNCTION` on a function that a dynamic delegate binds
  - a missing `UPROPERTY` on a `TSubclassOf` or a soft reference that a designer configures.
- Networking: each `Replicated` member has a `DOREPLIFETIME` in `GetLifetimeReplicatedProps`. The code sets `bReplicates` or calls `SetIsReplicated`. A mutation that only the authority can do has a `HasAuthority()` guard. A server RPC has `_Implementation` and `_Validate`. `OnRep_` does not run on the server, so a server path calls it or does the same work.
- Initialization order: the constructor runs on the CDO (class default object). It does no world query, no subsystem access and no gameplay state. The code selects `PostInitializeComponents`, `BeginPlay` or `OnRegister` for a reason, and calls `Super::`.
- Teardown: the code removes timers, delegates, ticks and handles in `EndPlay`, `BeginDestroy` or `OnUnregister`. Use `AddUniqueDynamic` where a double bind is possible.
- Threading: a task, an async callback or a Mass processor does not call game-thread API. Game-thread API includes actor spawn and destroy, most subsystems, and the Mass sync API. Send the work to the game thread with `AsyncTask(ENamedThreads::GameThread, ...)`.
- Casts and validity: an unchecked `Cast<>` result. `CastChecked` or `checkf` where data, not a programmer error, causes the failure. `GetWorld()` returns null in the CDO and in some editor contexts.
- Containers: a mutation during an iteration. `RemoveSwap` or `RemoveAtSwap` where the order is important. `IsValidIndex` before an index that comes from outside. Code that expects a stable `TMap` iteration order.
- `check` and `verify`: Shipping builds remove `check()`. An expression with a side effect goes in `verify()`.
- Large World Coordinates: `FVector` and `FQuat` components are `double` in UE5. Look for a narrowing to `float`, and for `==` on floats where `FMath::IsNearlyEqual` is correct.
- Build files: a module that the code uses but that is missing from `.Build.cs`. An include that belongs in the `.cpp`. A forward declaration where the code needs a real include. An edit takes a file out of its unity blob. A missing include that existed before can then become a new error. Report it, because it is real.
- Editor-only code is inside `#if WITH_EDITOR` or `WITH_EDITORONLY_DATA`.

### Performance

Apply the performance rules of the project. For each finding, give the work that the fix removes and how often that work runs. A performance finding without that number is an opinion.

- Move work that does not change in a loop out of the loop: `Num()`, `GetWorld()`, subsystem and component lookups, `Cast`, transforms.
- No allocation per frame or per iteration. `Reserve` or `Reset` first. When the container fills again, use `Reset()` instead of `Empty()`.
- A non-trivial argument goes by `const&`. A large result moves, or goes through an out parameter.
- Cache `Cast`, `FindComponentByClass` and interface queries. Do not run them in each iteration of a hot loop.
- Use `TMap` or `TSet` where a linear scan runs again and again. Nothing is O(n^2) on data of gameplay size.
- A `Tick` that can be a timer, an event, or disabled. A Blueprint-exposed call in a hot path.

### Design

- One responsibility per type, a clear dependency direction, and no chain through three objects to change a fourth.
- Use the seams of UE:
  - components instead of larger actors
  - subsystems instead of singletons and statics
  - interfaces (`UINTERFACE`) instead of `Cast` chains to concrete types
  - data assets, data tables and gameplay tags instead of hard-coded lists.
- Extension points that have a reason: `virtual` where subclasses change the behavior, `final` where they do not, `BlueprintNativeEvent` only where a designer needs the hook.
- Duplication of the same thing, not of two things that only look the same today.

### Conventions

- UE names: the `A`, `U`, `F`, `E`, `I` and `T` prefixes, `b` for a bool, the `In` and `Out` parameter prefixes, PascalCase members.
- Module prefix: some projects put the module name after the UE prefix of each class and struct. In such a project, report a missing prefix only for types that the reviewed scope adds or renames. Do not rename an existing type. A rename of a `UCLASS` or a `USTRUCT` breaks each Blueprint and asset that refers to it, unless you add core redirects. That is a separate change, not a review cleanup.
- `TEXT()`, `nullptr`, `#pragma once`, `override` on overrides, `const` correctness, no `using namespace` in a header.
- Gameplay tags: a tag that C++ defines (`UE_DEFINE_GAMEPLAY_TAG*`) is not also in a tag `.ini` file. Two sources give the tag two comments that become different. The C++ definition wins.

### Comments for humans and agents

The goal: a human or an agent reads the file from top to bottom and understands it without other files. The full rules are in [references/comment-policy.md](references/comment-policy.md). In short:

- Required comments:
  - Each class or struct has a doc of 1 to 3 lines. It tells what the type is and its role. It defines the main feature terms.
  - Each public function has a one-line contract, unless the signature tells everything. The contract gives units, ranges, null or empty behavior, first-call or reset behavior, fire-once behavior, and which input or state it changes.
  - Each block that looks wrong has a one-line why.
  - Each data or configuration property has its unit and the effect of edge values (0, empty, null). The comment is also the editor tooltip, and agents read it.
- Forbidden comments:
  - a restatement of the next line
  - the names of callers or listeners
  - notes from the implementation plan
  - history, such as "the first version did X" (write a rule in the present tense with its why)
  - pointers to documents, mockups, tasks or decisions
  - comment banners (`// ---------- X ----------`)
  - commented-out code and stale comments.
- Length budget: 1 line by default. Use 2 or 3 lines only for a why that needs them. More than 3 lines is always a finding. Move the extra content (glossary, math, measurements, tables, parity notes) to the feature document, and leave no pointer.
- Wording: STE, US spelling, ASCII only. See [references/comment-wording.md](references/comment-wording.md). A comment in the scope that breaks a wording rule is a finding, with the rewrite.
- Terms: one glossary per feature, in the feature document. The code uses the glossary words with one meaning each. A file defines a term at its first use, in fewer than 10 words.
- Unconfirmed reasons: never write a reason that the code or the engine source does not confirm. If the reason is unknown, ask it in Questions.
- Strings: a document path or a bare section number in user-facing text is a finding. User-facing text includes a `LOCTEXT` tooltip, a console help `TEXT`, a telemetry description and a log line.
- Scope: for a path scope, the whole file. For a change or session scope, the added and changed lines and their declarations. Gaps in untouched code of a file in scope go in Out of scope, one line per file.

Read each comment in the scope, and each declaration and block that needs one. One finding covers the comment problems of one file. Give the line ranges in it.

### Feature documents follow the code

If the project has no feature documents, skip this part. Otherwise, search the document folder for the stem of each file in scope. If there is no match, skip this part. A match makes the document part of the change:

- File list: the change can add, remove, rename or move a file. Then the file list of the document MUST show the new state, with the full path from the repository root.
- Symbol index: each row for a file in scope MUST name a symbol that exists, with its current name and file. After a rename, a move or a removal, fix or remove the row. New code whose reason is in a document section gets a new row.
- Glossary: the change can add a feature term, or use a term with a new meaning. Then the glossary of the document MUST have the term, with one meaning. A comment that uses a different word for a glossary term is a finding.
- Stated facts: read the sections that name what the change touched. Look for text that still states the old way. Examples are a renamed function, setting, console variable or ini key, a changed default, a changed call order or a changed authority rule. Quote the old sentence and give the new one.
- Text that becomes stale: a source line number, or a default value in prose instead of in the configuration table. Also "planned" for work that this change completes. Each is a finding.

Report these findings under Style and comments, and apply them like other findings. The document edit goes in the same change as the code.

## 4. Restraint: do not churn

A finding does one of these things:

- It fixes a defect.
- It removes real work.
- It makes the code clearer to the next reader.
- It adds a required comment that is missing, or fixes a wrong one.

If it does none of these, it is not a finding.

- No rename, reorder or reformat for taste. No "consider extracting" without the concrete gain.
- Follow the conventions of the file and the module before general ideals. A file that is consistent is not wrong because it is different from your preference.
- Do not rewrite a comment that obeys the policy and the wording rules only to change its sound.
- Do not review code outside the resolved scope. Untouched code can cause a finding in the scope. Report that code under Out of scope at the end, and let the programmer decide.
- One finding per problem. Do not split one fix into three entries.
- If the code is clean, say so in one line. A short review is a good result.

## 5. Report

Group the findings by kind, the most serious first. Number them continuously across the groups. The programmer then selects them by number. Questions get their own `Q` numbers.

```
Scope: 4 files in <change reference>

## Bugs
1. `Source/Foo/FooComponent.cpp:120` - CachedTarget can be collected
   Raw `AActor*` member without UPROPERTY, so GC frees it between BeginPlay and the
   first Tick that reads it. -> `TObjectPtr<AActor>` under `UPROPERTY(Transient)`.

## Risks
2. ...

## Performance
3. `FooComponent.cpp:88` - FindComponentByClass in each iteration
   Runs once per vehicle per frame (about 200 per frame). -> cache it in OnRegister.

## Design
4. ...

## Style and comments
5. `FooComponent.h:12-40` - no class doc, 2 contracts missing, 1 banner
   L12: add `/** Keeps the target that the camera follows. Clears it when the target leaves the world. */`
   L31 `SetTarget`: add `/** Null clears the target. Does not move the camera before the next Tick. */`
   L38: remove the banner.

## Out of scope
- `FooComponent.h`: 3 untouched public functions without a contract.

## Questions
Q1. `FooComponent.cpp:212` - Why is the yaw negative here? I do not write a why that I cannot confirm.
```

Each entry has `file:line`, a one-line title, and 1 to 3 lines: the problem, why it is important, and the fix. For a comment finding, give the exact comment text, in STE. If the sentence does not make the fix clear, add a code snippet. Do not add a preamble or a summary of the code.

End with this line:

> Reply with the numbers to apply, or `none`. Examples: `1,4`, `2-5`, `all`, `bugs`, `comments`. Answer the questions that you can.

Then stop and wait.

## 6. Apply

- Apply exactly what the programmer accepted. Nothing else: no extra fixes on the way.
- Follow the version control rules of the project to open or stage files. You MUST NOT commit, push, submit, revert or shelve.
- During the apply, you can find that a finding is wrong or larger than reported. Then stop that finding, keep the file as it was, and say so. Do not change it into a different change.
- The programmer can answer a question with a confirmed reason. If the programmer accepts it or asks for it, that reason becomes a one-line why.
- In 1 or 2 lines, tell what you applied and what you skipped. Do not explain the findings again.

### Applied fixes can add comments

A fix can add a comment that obeys [references/comment-policy.md](references/comment-policy.md): a required class doc, a contract, a property unit or edge value, or a confirmed why.

- A new type, public function, data property or odd block that a fix adds gets the comment that the policy requires. Nothing more.
- A fix can remove a comment. If the content is a required contract or a confirmed why, move it to the new code. Other content goes to the document section that owns the rule.
- No comment explains the review ("Fixed per review", "Moved from X").

### Comment wording pass

Before you report the apply as done:

1. List each comment line that the apply added or changed, with `file:line`.
2. Run the linter on those lines. The commands are in [references/comment-wording.md](references/comment-wording.md). `<base directory>` is the skill base directory. The agent announces this directory at load time. Example: `git diff -U0 -- <file> | python "<base directory>/scripts/extract-comments.py" --diff --lint`.
3. Read each line for the rules that the linter does not cover:
   - em dashes, contractions and noun clusters of more than 3 words
   - the modals `should`, `may`, `might`, `could` and `would`
   - US spelling and ASCII only
   - terms defined at first use, and glossary words.
4. Compare each line with the policy: the budget (1 line by default, 3 at most), no pointer, no caller name, no history, no unconfirmed why.
5. Fix each violation, then run the linter again. If you keep a hard finding, give the reason in the apply report.

### A removed comment needs a destination

A removed comment can hold a why, a number, a triage key or a contract. Then the removal is not complete until its content has a destination. Before you report the apply as done, give one of these for each such removal:

- the kept or rewritten line in the code
- the document section that holds it now
- "restated the code", for a comment that held nothing else

Compare the removed lines of the diff with this list. A bulk trim without the list is not done.

If you applied something, offer in one closing line to update the description of the change. The description is the commit message, the pull request description or the changelist description. It no longer agrees with the content. Offer it, do not do it. If you applied nothing, skip the offer.
