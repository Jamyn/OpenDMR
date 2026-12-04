<!--
Thanks! Please read CONTRIBUTING.md first. A clear issue (bug, idea, design or fix described) often helps more than
a pull request, and we would rather have one than an AI-generated pull request.
Open it only when the checklist is done and it was tested on a radio: untested pull requests are closed, drafts
are closed after 7 days, and pull requests to main are closed. A new feature needs an agreed issue first.
-->

## What and why

<!-- One feature or one fix. What it does for the user, and why. Link the issue: "Fixes #123". -->

## How it was tested on a radio

<!--
Radio model (DM-32UV, ...), what you did and what you saw.
If it needs traffic you don't have (trunked system, repeater, reflector), what you used instead.
If something is saved: what you checked after switching the radio off and on.
-->

## Saved data

<!-- Settings bits, codeplug bytes or flash areas used, and why they were free. "None" if nothing is saved. -->

## Checklist

- [ ] Based on the current `develop`, sent to `develop`; no commits of other pull requests
- [ ] Full build with the repository toolchain (`make clean && make` in `src/`): no new warnings, `CPU: ck803s`
- [ ] Flashed and tested on a radio, as described above
- [ ] Code style: `docs/coding-style.md`, `clang-format`
- [ ] New screen texts in `tools/text/languages/en.json` (`gen_text.py` run), none written in the C code
- [ ] Manuals updated (`docs/manual.en.md` and `docs/manual.md`) if users can see the change
- [ ] No code or data I may not share under this repository's licence
