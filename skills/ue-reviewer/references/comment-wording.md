# Comment wording: Simplified Technical English for C++ comments

Apply these rules to each comment that you add or change. They come from the structural rules of ASD-STE100 (Simplified Technical English) and from STE style guides. This file does not reproduce the ASD dictionary. The word rules give a direction. They are not a dictionary test. Do not claim ASD-STE100 compliance.

Never change code, identifiers, file names, quoted log text or engine names to obey these rules. The rules apply to the English around them.

Code comments use plain STE modals (`must`, `can`). The uppercase RFC 2119 key words are for instruction texts such as this skill, not for code comments.

## Sentence rules

| Rule | Do | Do not |
|---|---|---|
| Sentence length | 20 words or fewer for an instruction. 25 words or fewer for a description. An identifier in backticks counts as one word. | A long sentence with several clauses. |
| One idea per sentence | `Clears the cache. Then rebuilds the rows.` | `Clears the cache and rebuilds the rows, then notifies the list if it changed.` |
| Active voice | `The rig binds the two actions at BeginPlay.` | `The two actions are bound at BeginPlay.` If the actor is unknown or not important, the passive is correct. |
| Simple tenses | Present, past, future, imperative. `Returns null before BeginPlay.` | Present perfect: `has been initialized` becomes `is initialized` or `was initialized`. |
| No `-ing` verb after a comma | `Sets the focus. This lets the gamepad select the row.` | `Sets the focus, letting the gamepad select the row.` |
| No semicolons | Two sentences. | Any semicolon in comment text. |
| No em dashes | Name the relation: `because`, `but`, `for example`. Or write two sentences. A spaced or double hyphen between statements is the same dash. | `--`, ` - ` or a real em dash between two statements. A range (`0-1`) is correct. |
| No phrasal verbs | One verb: start, contact, read, configure, find, become, replace, remove. | `set up`, `look up`, `end up`, `take over`, `spin up`, `kick off`, `carry out`, `deal with`. |
| Noun clusters of 3 words or fewer | `the timeout value for the connection pool` | `connection pool timeout configuration value` |
| Verb, not noun | `Computes the offset.` | `Does the computation of the offset.` `Performs validation of the row.` |
| Complete grammar | Keep articles and `that`. No contractions. | Telegraph style: `Ensure row valid before bind.` Contractions: `doesn't`, `it's`. |

## Command and condition

- Put the condition before the command or the statement, with a comma: `If the table is empty, the rig uses the default mode.`
- Warnings: the command or the condition first, then the risk: `Do not call this from a Mass processor. It spawns actors.`
- One required condition per sentence. Use a vertical list only for 3 or more parallel conditions. That is rare in a comment, and the comment is then likely too long (see the length budget in the comment policy).

## Modals

| You wrote | Write instead |
|---|---|
| `should` (requirement) | `must` |
| `should` (recommendation) | Remove it, or state the fact: `Keep this order because X.` |
| `may`, `might`, `could` (possibility) | `can`: `Can return null before BeginPlay.` |
| `would` (hypothetical) | Change the structure: `If X occurs, Y occurs.` |

Keep the confidence of the source. `Can fail` does not become `fails`. A cause that nobody confirmed does not become a statement. It becomes a question for the programmer (see the comment policy).

## Words

- One word, one meaning. In a file and in a feature, one thing has one name. Use the word of the feature glossary. Do not mix `check`, `verify`, `confirm` and `validate` for one action. Do not mix `settings`, `config` and `options` for one thing.
- Define a term at first use, in fewer than 10 words: `slot (one key position of a mapping)`. Do not define UE, C++ or product names.
- State the fact, not its importance. No `important`, `crucial`, `critical`, `note that`, `it is worth noting`.
- No filler words. Remove `simply`, `just`, `easily`, `basically`, `actually`, `really`, `very`, `seamless`, `robust`, `powerful` and `comprehensive`. Write `to` instead of `in order to`.
- Plain words:
  - `utilize` and `leverage` become `use`
  - `prior to` becomes `before`, and `in the event that` becomes `if`
  - `due to the fact that` becomes `because`, and `facilitate` becomes `help`
  - `e.g.` becomes `for example`, and `i.e.` becomes `that is`
  - instead of `etc.`, name the items
- No marketing adjectives. Give the number that supports the claim, or remove the word.
- US spelling: color, behavior, initialize, normalize, center, gray, canceled.

## Before and after, C++ comments

```cpp
// Before: passive, semicolon, em dash, caller name, history
/** Speed is clamped here; the Blueprint version didn't do this -- called by UFooWidget. */
// After: active, present tense, the why
/** Clamps the speed to MaxSpeed. Without the clamp, a gamepad spike moves the camera through walls. */

// Before: hedge stack, nominalization, filler
// This should basically perform an update of the list in order to make sure it's in sync.
// After
// Rebuilds the list from the model. Rows that the model removed go away.

// Before: unconfirmed reason written as fact
// Inverted because the mouse Y axis is flipped on some devices.
// After: no comment in the code. Report: "Q1. CameraRig.cpp:491 - Why is pitch inverted here?"

// Before: property without unit or edge value
UPROPERTY(EditAnywhere) float OrbitDistance = 300.f;
// After
/** Distance from the orbit pivot, in centimeters. If 0, the camera sits on the pivot. */
UPROPERTY(EditAnywhere) float OrbitDistance = 300.f;
```

## Mechanical pass

Run the linter on the comment text, never on the raw C++ file:

```powershell
$s = "<base directory>/scripts"   # the skill base directory that the agent announces at load time
python "$s/extract-comments.py" --lint <file.h> <file.cpp>                 # all comments of the files
python "$s/extract-comments.py" --lint --lines 120-140,200 <file.cpp>      # only these lines
git diff -U0 -- <file.cpp> | python "$s/extract-comments.py" --diff --lint # only added lines (Git)
p4 diff -du <file.cpp> | python "$s/extract-comments.py" --diff --lint     # only added lines (Perforce)
```

- The linter prints each finding as `file:line [rule, level]`.
- Fix each hard finding (`advisory-free`): semicolon, long sentence, phrasal verb, nominalization, marketing adjective, synonym rotation.
- Read each advisory finding (passive voice, compound tense). Fix it, unless the actor is unknown or the compound tense tells that a state is still current.
- A synonym-rotation finding on two words that name different things is a false positive. Pass `--disable synonym-rotation` for that run and say why.
- The linter has no rule for noun clusters, em dashes, modals, US spelling or contractions. Read the added comment lines for them. Search for these strings:

  ```text
  --   ' - '   should   may   might   could   would   '   has been   have been   , making   colour   behaviour   initialis
  ```
- The linter never flags hedges. That is correct, because confidence is content.
