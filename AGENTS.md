# Documentation Rules (`*.md`, `CMakeLists.txt` / workflow user comments)

Write documentation to be direct, concrete, and readable like a good manual page
or API guide. State what the caller passes, what happens, what fails, and why a
step matters when skipping it would cause a problem.

## 1. Content and User-Perspective Rules
- **Write for the reader, not a PR reviewer.** State what the caller must pass
  and what they get back. Do not document what a subsystem lacks or avoids
  internally (for example, *"adds no slot to the vtable"* or *"no Registry
  escapes"*).
- **No PR status, test logs, or compiler bug numbers in user docs.** Keep slice
  tracking, internal test counts, VM observations, and GCC PR numbers in `todo/`,
  commit messages, or maintainer docs. If a user-visible bug exists, list it
  under a concise **Known issues** section.
- **Evergreen present tense.** Describe current behavior rather than changelog
  transitions (*"formerly"*, *"replaces the old X"*, *"now supports"*, *"remains
  unchanged"*).
- **Use real causal and temporal connectors.** Connect steps and consequences
  with `because`, `since`, `if`, `when`, `before`, `after`, `so`, and
  `otherwise`. Do not splice independent clauses together with semicolons (`;`).
- **Cut empty filler clauses, not meaning.** Avoid padded phrases such as *"in
  order to"*, *"thereby ensuring"*, *"which ensures that"*, *"gives you the
  ability to"*, and *"serves to"*.
- **No external comparisons or unsolicited tutorials.** Do not analogize
  mechanisms to `pacman`, `apt`, `cargo`, or browsers, and do not lecture on
  basics such as why checksums matter.
- **No hardcoded version numbers.** Never write concrete Zahlen release tags,
  toolchain IDs, or `zahlen` date-based versions in Markdown prose or code blocks.
  Use placeholders (`<release-tag>`, `<toolchain-id>`, `YYYY.MM.DD`) instead.
  Keep external tool, compiler, runtime, and driver version numbers strictly in
  `docs/REQUIREMENTS.md` and link there from other guides so version bumps never
  churn unrelated docs. Enforcement is Vale-only (`HardcodedVersion.yml` and
  `ExternalVersion.yml`), so docs never fail software builds or tests.
- **Apply the deletion test:** *"If a developer only reads the header and this
  doc to ship a game, what breaks if I delete this sentence?"* If nothing
  breaks, delete it or move it to `include/ARCHITECTURE.md`.

## 2. Plain English Over Internal Slang
In user-facing docs (`docs/*.md` except `docs/DEVELOPMENT.md`, and
`utils/zahlen/README.md`), replace codebase slang with plain terms:
- `CalVer` -> `version` (or *"date-based version (`YYYY.MM.DD`)"* once when
  introducing the format).
- `GCC <version> floor` / `glibc floor` -> `GCC <version> or newer` / `minimum glibc <version>`.
- `witness` -> introduce once as the **ABI export macro** (`EntryPointWitness`).
- `owning lease` -> **resource owner** or the owning `Asset` returned by `Upload`.
- `seam` -> **phase**, **step**, or **hook** (for example, *"between `AdvanceFrame` and `FinishFrame`"*).
- Vague `policy` (*"host policy"*, *"material policy"*, *"fallback policy"*) ->
  name the actual thing (**settings**, **logic**, **handling**, **defaults**).

## 3. Banned LLM Prose Patterns
Enforced by `.vale/styles/Zahlen/` (`vale` from repo root):
- **Contrastive antithesis (`Antithesis.yml`):** *"is a refusal, not an
  instruction"*, *"proves nothing"*, *"the whole point of"*, *"instead of
  silently"*, *"by design, not by accident"*.
- **Promotional / trivializing qualifiers (`SelfPraise.yml`):** *"out of the
  box"*, *"first-class"*, *"seamless"*, *"effortless"*, *"robust"*, *"powerful"*,
  *"cleanly"*, *"simply"*, *"just"*, *"easily"*.
- **Maintainer rationalization (`Rationalization.yml`):** *"deliberately"*,
  *"intentionally"*, *"for the same reason"*, *"this is why"*, *"by design"*.
- **Wordy substitutions (`Substitution.yml`):** *"baked into"* (-> *"embedded
  in"*), *"in order to"* (-> *"to"*), *"utilize"* / *"leverage"* (-> *"use"*),
  *"prior to"* (-> *"before"*), *"facilitate"* (-> *"support"*).
- **LLM buzzwords and transitions (`LLMisms.yml`):** *"delve"*, *"tapestry"*,
  *"cornerstone"*, *"streamline"*, *"empower"*, *"showcase"*, *"under the hood"*,
  *"deep dive"*, *"it is worth noting"*, *"importantly,"*, *"furthermore,"*,
  *"moreover,"*, *"in summary,"*, *"plays a crucial role"*, *"not only X but
  also Y"*, paired mid-sentence em dashes (`— ... —`).
- **Semicolon splices (`SemicolonSplice.yml`):** replace `clause; clause` with
  separate sentences or a real connector (`because`, `if`, `when`, `so`).
- **Hardcoded versions (`HardcodedVersion.yml`, `ExternalVersion.yml`):** both
  use `scope: raw` so fenced code blocks and inline backticks are checked too.
  `HardcodedVersion` runs on every governed Markdown file (including
  `docs/REQUIREMENTS.md`), while `ExternalVersion` runs everywhere except
  `docs/REQUIREMENTS.md`.

## 4. Audience Boundaries
Never mix maintainer internals into consumer documentation.

| Paths | Audience | Forbidden Content |
|---|---|---|
| `docs/CONSUMING.md`, `docs/UPGRADING.md`, `docs/FIRST_GAME.md`, `docs/REQUIREMENTS.md`, `docs/Image.md`, `docs/COM*.md` | External game developer using released packages | CI jobs, `scripts/test-*.sh`, `scripts/check-*.sh`, `USE_SANITIZERS`, internal test names (`Extras_*`), PR-slice status, compiler bug numbers, negative vtable/internal remarks |
| `packaging/*.md`, `packaging/keys/README.md`, `utils/zahlen/README.md`, `utils/README.md` | Packagers, release maintainers, tool users | Editorializing on trust models, internal CI test counts, legacy rewrites, sanitizer CI lanes |
| `docs/DEVELOPMENT.md`, `include/ARCHITECTURE.md` | Engine contributors | Conversational storytelling; state invariants, ownership rules, file paths, and enforcement scripts directly |

## 5. Required Structure by Document Type
- **CLI tool guides (`utils/zahlen/README.md`):** Quick start and CLI reference
  first (grouped by task with option tables), then store/file formats, then
  building and contributing at the bottom.
- **API / subsystem guides:** Minimal code snippet -> required headers/targets ->
  inputs, ownership, and lifecycle rules -> failure modes -> known issues (if any).
- **Workflow / pipeline guides:** Inputs -> exact command -> outputs -> failure modes.

## 6. Inline Prohibitions vs. Warning Callouts
- Ordinary negative API contracts belong inline in normal prose (for example,
  *"Do not call this during a frame"* or *"Never pass a null handle"*).
- Reserve GitHub-flavored `> [!WARNING]` blocks strictly for silent data loss,
  undefined behavior, or irreversible state corruption. Each callout states one
  hazard and its consequence directly.

## 7. Pre-Commit Check
Run `vale` on modified Markdown files from the repository root (`vale docs/ utils/zahlen/README.md`) and resolve all errors and warnings before committing.

## 8. Source Code Comments

Source comments state invariants the code cannot show: Vulkan VUIDs and spec traps, driver workarounds, shader ABI contracts, lifetime and concurrency rules, and non-obvious math. Keep them to one or two lines.

Do not put refactor history ("was", "used to", "moved from", "replaces"), C++ language trivia, or design essays in source comments. That material belongs in commit messages. If deleting a comment would not lead a future edit astray, delete the comment.
