<!--
The title becomes the squash commit release-please reads:
<type>(<scope>): <summary> — feat, fix, docs, refactor, perf, test, build, ci,
chore or revert; lower-case, imperative, no trailing period. See AGENTS.md.
-->

## What and why

## How it was verified

<!-- What a user would see: simulator screenshots (portrait and landscape,
AMOLED and TFT) for UI, the boards built and flashed, host tests, what was
measured and on which board. "It compiles" is not evidence. -->

- [ ] `npm run lint` is clean on the C/C++ this touches
- [ ] Built for every board the change reaches, with no warnings in our code
- [ ] UI changes checked in the simulator (`./sim/build/aether_sim --smoke`, `--audit-fonts`)
- [ ] Docs describe the new state (and `docs/ROADMAP.md` if the status moved)
- [ ] A `rid_link`/`odid` change also changes something under `coproc/firmware/`
- [ ] AI-assisted commits carry a `Co-Authored-By` trailer

<!-- A new or changed app under apps/ (docs/APPS-SDK.md §7); delete otherwise. -->
- [ ] The app's `docs/apps/<ID>.md` says what it does, needs and does not do, and what was checked on which board
- [ ] Its manifest's `api` is the oldest API it can use; every user-visible string is in all six languages
- [ ] A new app has its `release-please-apps-config.json` entry
