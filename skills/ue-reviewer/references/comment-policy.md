# Comment policy for humans and agents

The key words MUST, MUST NOT, SHOULD, SHOULD NOT and MAY are to be interpreted as in RFC 2119 and RFC 8174 (uppercase only).

Read this policy in full before you report comment findings, and before you add a comment in the apply phase. If the project has its own comment rules, the project rules win.

## The goal

A programmer or an AI agent reads a file from top to bottom and understands it. The reader does not open other files, documents or pictures to do this. Comments and good names are the tools for this goal.

Two readers use each comment:

- A human programmer reads the file in an IDE, a diff or a code review.
- An AI agent reads the file without access to the author. It cannot ask a question. A missing contract makes it guess. A wrong comment makes it act on a false fact.

## What each file has

1. Class and struct doc. Each `UCLASS`, `USTRUCT`, `UENUM`, `UINTERFACE`, plain class and plain struct gets a doc comment of 1 to 3 lines. The doc tells what the type is and its role in the feature. It defines the main feature terms of the file (see Terms).
   - Example: `/** One row of the remap list: the action name and one button per key slot. */`
2. Public function contract. Each public function, event or delegate gets a one-line contract, unless the name and the signature tell everything. The contract gives what the signature cannot show:
   - units (cm, degrees, seconds, normalized 0-1)
   - ranges and clamps
   - null or empty behavior, for the input and the return value
   - first-call or reset behavior
   - fire-once behavior
   - the input or the state that it changes (side effects)
   - the index direction, and the meaning of the return value
   - If the signature tells everything, the function needs no contract. `void SetVolume(float InVolume01)` needs none. `float GetSpeed() const` needs one only for a unit that the name does not give.
3. Why for an odd block. Each block that looks wrong, odd or removable gets a one-line why. Typical cases:
   - an engine trap, for example: CommonUI bases disable the native tick, cached geometry is in desktop space, `MakeBox` takes the fill color from the tint
   - an order rule, for example: an if/else chain with the most derived type first, or a state that the code records before it changes
   - an invariant of the form "cleared together, or X", where a line looks removable without it
   - a constraint from another system or another machine, for example: a wire format, or a rule that two machines share
   - an authority or network rule that the code cannot show, for example: `OnRep_` does not run on the server
4. Data and configuration properties. Each `EditAnywhere`, `EditDefaultsOnly`, `Config` or data-table row property gets its unit and the effect of edge values (0, empty, null, negative). Skip what the name already tells. The comment is also the editor tooltip, and designers and agents read it.
   - If the property has `meta=(Units="...")` or `meta=(ForceUnits="...")`, the editor shows the unit. The comment then gives only the edge values.
   - Before: `// Live kill switch for the agents (see the kill switch table); 0 spawns none whatever the spawn counts say.`
   - After: `// Number of agents to spawn. If 0, no agent spawns, whatever the spawn count settings say.`
5. Nothing else. A comment that only tells what the next line does goes.

## Terms

- Each feature has one glossary. It is in a Glossary section of the feature document.
- The code uses the glossary words, with the glossary meaning only. Do not rotate synonyms ("popup", "dialog", "modal", "window" for one thing). Do not use one word for two things ("button" for an `FKey` and for a UI button widget).
- A file is readable alone. Define a feature term at its first use in the file, usually in the class doc, in fewer than 10 words. Example: "slot (one key position of a mapping)".
- Do not define UE, C++ or product names (`UObject`, `TArray`, `CommonUI`, `EnhancedInput`).
- The change can add feature terms to a feature that has no glossary. Then report a finding that proposes the glossary section in the document. Do not put a pointer to it in the code.

## Still forbidden

Each of these is a finding. The fix is a removal, a trim, or a rewrite into a rule in the present tense.

- Restates the code. Examples: "Forwards X to the owner", "Native mirror of Y for C++ listeners", "Parsed once here, the loop only compares". The signature and the body already tell this.
- Justifies that the function exists. Example: a comment above `OnClientRemoved` that says that the entry goes away after the client leaves. The name and the body show it. Put the reason once, where the code declares the stored state. An uppercase MUST in a code comment does not make the comment necessary.
- Names callers or listeners. Examples: "For listeners such as `UFoo`", "bound from the vehicle Blueprint". Callers change, and a search finds them.
- Tells where the code runs, but the code already shows it. Example: "Fires on the client and in standalone" above a body that `IsClientOrOffline()` guards.
- Repeats a comment from the other end of the same mechanism. One place holds the rule. The other end gets nothing.
- Points at a document, a mockup, a task or a decision. Examples: `// See Doc/Feature/Settings.md 6.2.`, "mockup c05", "T4.7", "Q2". Remove the pointer. If the document has a symbol index and no row covers the symbol, add a row there. The sentence before the pointer can hold the only copy of a rule. Then move the rule into the document first. If the code looks wrong without the rule, keep it as a one-line why instead.
- Notes from the implementation plan, and development scaffolding. These are notes that an agent wrote to itself about what it did or will do. They go at review.
- History. Examples: "The first version did X", "The Blueprint version did Y", "Was moved from Z", "Now uses W". Rewrite it as a rule in the present tense with its why. Example: "Uses W because X drops the last frame of input." If nobody confirmed the why, remove the history and ask a question.
- Comment banners. Examples: `// ---------- Input ----------`, `//=====`, `////////`. Remove them. The UE interface markers (`//~ Begin UObject Interface` and `//~ End UObject Interface`) are an engine convention. Keep them in a file that already uses them.
- Commented-out code. Remove it. Version control keeps the history.
- Stale comments. A comment that no longer agrees with the code is a bug for an agent. Change it to agree with the code, or remove it.

## Length budget

In a `.h` or a `.cpp`, in this order of preference:

1. One line. This is the default for each required comment.
2. Two or three lines, only for a why that cannot fit on one line. Examples are a constraint across systems, an order rule that is not obvious, or a rule that two machines share. A comment of 2 or 3 lines that one line can say is a finding. Propose the one-line version.
3. More than three lines is always a finding. Report it with the trim, and tell where the rest goes.

A required comment that the code does not have is also a finding. A missing class doc or contract costs each reader a search.

A public contract (`/** */` on a header declaration) has the same budget. A one-line contract is better than a paragraph. A contract that only restates the signature goes.

## Relocate, do not lose

This content belongs in the feature document, not in a comment:

- the glossary
- math derivations, measurements and captured numbers
- before and after tables, tuning history, and parity notes against a Blueprint or an older version
- dead ends, SQL, and content with a date or from one specific capture
- each argument that needs paragraphs

When you trim, move the content:

- Put it in the feature document, under the section that owns the rule.
- Leave no pointer to that section in the code.
- If no document exists, say so in the finding and propose the section. Do not drop the content. A lost measurement is worse than the long comment.
- A comment can tell how to read a debug log line or a console variable output. That is a triage key. It goes to the row of that log or console variable in the document.

One finding covers the comment problems of one file. Give the line ranges in it. Do not make one entry per block.

## Strings follow the pointer rule

A document path or a bare section number ("the 5.7a cache") in a string is a finding. This applies to a `LOCTEXT` tooltip, the help `TEXT` of a console command, a telemetry description and a log line. Remove the pointer. Where the number names a mechanism, write the name of the mechanism. Then search the help texts, the tooltips and the document for words that promise the pointer ("each finding names its query"). Fix those words in the same change.

## Never write an unconfirmed reason

- A why MUST have a confirmation from the code, from the engine source, or from the programmer.
- If you cannot confirm the reason, do not write it. Put a question in the Questions section of the report: `Q1. CameraRig.cpp:491 - Why is the pitch negative here?`
- A guessed why is worse than no comment. An agent acts on it as a fact.
- Keep the confidence of a real uncertainty. "Can return null before `BeginPlay`" is not the same as "Returns null".

## Scope of comment findings

- Scope from paths: the whole file is in scope. Report each missing or bad comment in it.
- Scope from a change, the session or the uncommitted changes: report comment findings on the added and changed lines. Also report them on the declarations that contain those lines. For gaps in untouched code of the same file, add one line per file under Out of scope. Example: "Foo.h: 4 public functions without a contract, no class doc". The programmer decides.
- If the file is consistent, follow its comment style (`/** */` or `//` for docs).

## Format

- ASCII only. No em dash, no curly quotes, no middle dot, no non-breaking space.
- Keep the line endings of the file. The `.gitattributes` file of the project can set them.
- Use `/** */` for docs on declarations in headers, unless the file uses `//` for them everywhere. Use `//` for a why inside a function body.
- Write identifiers exactly as in the code. Do not translate or change them.
