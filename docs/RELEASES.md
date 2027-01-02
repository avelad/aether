# Releases, versions and CI

How a change becomes a version, how a version becomes a GitHub release with
its images attached, and how a device finds it. The workflows are
`.github/workflows/ci.yml`, `.github/workflows/pr-title.yml` and
`.github/workflows/release.yml`; the versioning
is [release-please](https://github.com/googleapis/release-please). The
external apps under `apps/` have their own release-please and workflow (§4).

## 1. Two versions

| Component | Tag | Version file | What moves it |
|---|---|---|---|
| **aether** — the system (P4) | `aether-vX.Y.Z` | `version.txt` | any commit outside `coproc/firmware/` |
| **coproc** — the co-processor (C6/C5) | `coproc-vX.Y.Z` | `coproc/firmware/version.txt` | any commit under `coproc/firmware/` |

Both are `MAJOR.MINOR.PATCH` and both are written **only by release-please**,
from the Conventional Commit subjects since the last release: `fix` → patch,
`feat` → minor, `!` or a `BREAKING CHANGE:` footer → major. `docs`, `test`,
`refactor`, `build`, `ci` and `chore` release nothing on their own and stay out
of the changelogs (`release-please-config.json`). A commit that touches both
trees moves both versions.

`rid_link` and `odid` are compiled into the co-processor but live in
`components/`, where release-please counts them as the system's. A pull request
that changes their sources must also change something under `coproc/firmware/`
— the co-processor side of the change — or the co-processor would ship new code
under its old number and the P4 would never push it (COPROCESSOR §4.2). CI
enforces it (`tools/ci/check-coproc-paths.mjs`).

### 1.1 What an image says it is

`cmake/aether_version.cmake` sets `PROJECT_VER`, which ESP-IDF writes into
`esp_app_desc_t.version`:

| Build | Version | Who builds it |
|---|---|---|
| Release | `1.2.0` | the release workflow, with `AETHER_RELEASE=1` |
| Development | `1.2.0+g1a2b3c4d`, or `1.2.0+g1a2b3c4d.5e6f70` with uncommitted changes | everyone else: `npm run build`, `idf.py`, CI on pull requests |

The `+g…` part is the last commit that touched the image's inputs — the whole
tree for the system; `coproc/firmware`, `rid_link` and `odid` for the
co-processor — and the `.…` part a hash of the uncommitted changes to them.
That is what tells two development co-processors apart between releases: the
boot sync compares release numbers as numbers and development builds as whole
strings ([UPDATES §1](apps/UPDATES.md)), so a P4-only change does not push an
unchanged co-processor again, and a co-processor change does. `idf.py` reads it
at configure time: after a commit, an incremental build keeps the old string
until it reconfigures; `npm run build` always does.

## 2. The flow

1. **Pull request.** Squash-merged, so **its title is the commit** release-please
   reads; `pr-title.yml` checks it is a Conventional Commit (`type(scope):
   summary`, a letter first in either case, no final period — AGENTS.md), and checks it again when
   the title is edited, without re-running the builds.
2. **CI** (`ci.yml`) on every pull request and every push to `main`:

   | Job | Runs on | What |
   |---|---|---|
   | `coproc-paths` | ubuntu | §1, the shared co-processor components |
   | `firmware` (v1, v2, air) | `espressif/idf:v5.5.5` | a clean `build-all.mjs --only <board>`, which builds the co-processor it carries; **any compiler warning in our code fails** — `libraries/` is third-party and does not count (`tools/ci/check-warnings.mjs`); on pull requests, clang-tidy on everything the board compiles (`tools/lint/lint.mjs`, BUILD-AND-FLASH §1.6); `dist/` as an artifact |
   | `host` | `espressif/idf:v5.5.5` on Linux | `test/host/run.sh`, the flasher's transfer tests, the documentation site with `--strict`; starts at once |
   | `simulator` | `espressif/idf:v5.5.5` on Linux, SDL's dummy display | beside the firmware jobs: configures the V1 tree for its LVGL configuration (no compile), then the simulator's `--smoke` and `--audit-fonts`, under AddressSanitizer |
   | `firmware-size` | ubuntu | after `firmware`: the size of the V1, V2, AIR, C6 and C5 images and what is left of their app slots (`tools/ci/firmware-size.mjs`), in the run's summary and, on a pull request from this repository, in one comment each push updates; ⚠️ under 6 % free. It gates nothing |
   | `ci-ok` | ubuntu | after all of the above but `firmware-size`, even when one fails: passes only if each succeeded or was skipped. The ruleset requires this one check, so a job added to `ci.yml` (and to its `needs`) is required without touching the ruleset |

3. **Release pull requests.** Every push to `main` makes release-please open or
   update one pull request per component with something to release, its version
   in the title: *chore(main): release aether X.Y.Z* bumps `version.txt` and
   writes `CHANGELOG.md`, *chore(main): release coproc X.Y.Z* does the same under
   `coproc/firmware/`. Nothing is released until one is merged. Both edit
   `.release-please-manifest.json`, so after one merges the other conflicts with
   `main`. release-please rewrites a release pull request only when its notes
   change, and these have not, so the workflow closes any release pull request
   that conflicts with `main` and runs release-please again, which opens it
   afresh on top of `main`: a new number, the same notes.

   The title is what release-please reads back on merge to find the release, so
   it is never edited by hand. A single pull request for both components cannot
   carry their versions: its title holds the system's alone, and a release of
   the co-processor alone would leave it with none to read.
4. **Release.** Merging one tags `aether-v…` or `coproc-v…` and creates that
   GitHub release. The same workflow run then builds **all five images** with
   `AETHER_RELEASE=1` from that commit, refuses any image whose version is not the
   bare number of its `version.txt` (`tools/buildsys/release-assets.mjs`), checks
   the manifest against the files (`test/host/test_fw_release.c`) and attaches:

   | Asset | What it is |
   |---|---|
   | `aether-<v1\|v2\|air>-X.Y.Z.bin` | a system image: the combined update, for the card or the Updates app |
   | `aether-coproc-<c6\|c5>-X.Y.Z.bin` | a co-processor image, for the card |
   | `aether-flash-X.Y.Z.zip` | `dist/` whole, with `manifest.json`: every part at its offset, for a full flash |
   | `update.txt` | the manifest the Updates app reads (§3) |
   | `update.json` | the same, for people and tools |
   | `SHA256SUMS` | of all the above |

   Either release carries all five images, built from its commit: every system
   image carries the co-processor. A co-processor release whose system did not
   change still ships new system images — the same system number around the new
   co-processor.

The images are attached some minutes after the release appears (the build).
Until then the previous release stays GitHub's *latest*, so a device asking for
the newest manifest is offered that one (§3).

Every push to `main` also publishes the documentation site
(`.github/workflows/docs.yml`, [BUILD-AND-FLASH §3](BUILD-AND-FLASH.md)), and the
release workflow publishes it once more after attaching a release's files: the
web flasher on the site writes the newest release that has them.

`workflow_dispatch` with a `tag` rebuilds and re-attaches the assets of an
existing release.

### 2.1 Setting up the repository

- **Settings › General › Pull Requests:** allow squash merging only, with the
  pull request title as the commit message; delete head branches after merge.
- **Settings › General:** the description, the website
  (`https://avelad.github.io/aether/`) and the topics.
- **Settings › Actions › General:** *Read and write permissions*, and *Allow
  GitHub Actions to create and approve pull requests* (release-please opens one).
- **A ruleset on `main`:** changes only through a pull request; the checks
  `ci-ok` (every CI job) and `title` must pass; no force pushes, no deletion.
- **Secret `RELEASE_PLEASE_TOKEN`:** a fine-grained token for this repository
  with *Contents*, *Pull requests* and *Issues* read and write (release-please
  labels its pull request). GitHub does not let a workflow's own token start
  another workflow, so without it the release pull request runs no CI, its
  required checks never report and it cannot be merged. Set it with
  `gh secret set RELEASE_PLEASE_TOKEN --repo avelad/aether`, which asks for the
  value. A fine-grained token expires: renew it before its date, or release
  pull requests stop running CI.
- **Settings › Advanced Security:** Dependabot alerts and security updates,
  secret scanning with push protection, and private vulnerability reporting,
  which is where [SECURITY.md](../SECURITY.md) sends reports.
  `.github/dependabot.yml` keeps the workflows' actions and the site's npm
  packages current, esptool-js excepted.

### 2.2 The first release

`release-please-config.json` starts at `bootstrap-sha`, the commit before the
one that introduced it, and `.release-please-manifest.json` holds `1.0.0` for
both. The commit that introduced them carries `Release-As: 1.0.0`, so the first
release proposed **1.0.0** for both components rather than a bump from it.

### 2.3 In a fork

`ci.yml` runs in a fork as it does here. The workflows that release and publish
do not run on its pushes, because they need this repository's releases,
secrets and Pages site:

| Workflow | In a fork |
|---|---|
| `release.yml` | skipped on a push; by hand, with a `tag`, it rebuilds that release of the fork's |
| `apps.yml` | always skipped |
| `docs.yml` | skipped on a push; by hand, it publishes the fork's site, once Pages is enabled under **Settings › Pages › Source: GitHub Actions** |

The condition is `github.repository == 'avelad/aether'` on the first job of
each, and the jobs after it depend on it. A fork that makes releases of its own
changes the name there. Signing apps with its own key is
[In a fork](sdk/publish.md#in-a-fork).

## 3. The Updates app reads update.txt

`OS_UPDATE_RELEASES "/latest/download/update.txt"` — GitHub redirects it to the
`update.txt` of the release marked *latest*. GitHub gives that mark to every
release as it is created, an app's included, and one without `update.txt`
answers 404, which the device reports as the server not reached. So
`tools/ci/mark-latest-release.sh` puts the mark on the newest system or
co-processor release that has the file: `release.yml` and `apps.yml` run it
right after release-please on every push to `main`, and `release.yml` again
once the files are attached. By hand, `--dry-run` says what it would change.

The format is in
`components/fw_image/include/fw_release.h`: `key=value` lines, per board (`v1`,
`v2`, `air`) and per co-processor chip (`c6`, `c5`) a file, version, size and
SHA-256, and the `tag` to download from, so the download comes from the release
the manifest described even if a newer one appears meanwhile. Plain lines
rather than JSON, so the device needs no JSON parser; unknown keys are skipped,
and a change an older device cannot read raises `format`, which it reports
instead of guessing. How the app uses it is [UPDATES §7](apps/UPDATES.md).

The repository is `avelad/aether` (`OS_UPDATE_RELEASES` in `os_update.h`).

## 4. External apps

The apps under `apps/` ([EXTERNAL-APPS.md](apps/EXTERNAL-APPS.md)) are
versioned and released apart from the system, by a second release-please:

| | System and co-processor | Apps |
|---|---|---|
| Configuration | `release-please-config.json` | `release-please-apps-config.json` |
| Manifest | `.release-please-manifest.json` | `.release-please-apps-manifest.json` |
| Workflow | `release.yml` | `apps.yml` |
| Tag | `aether-vX.Y.Z`, `coproc-vX.Y.Z` | `app-<id>-vX.Y.Z` |
| Assets | images, `update.txt`, `aether-sdk-<api>.tar.gz` | `<id>.aeapp`, signed |

The system's configuration excludes `apps/`, so a commit there moves only the
app it touches, with the same Conventional Commit rules, scoped to the app
(`feat(walkie): …`). Each app is a package of its own in
`release-please-apps-config.json` (`"apps/<id>": {"component": "app-<id>"}`)
with its version in `apps/<id>/version.txt`, mirrored in its manifest's
`version`; `tools/apps/build-all-apps.py` refuses an app that has no entry or
whose two versions differ.

One release pull request, *chore(main): release apps*, holds every app with
something to release (`separate-pull-requests` is `false` in the apps'
configuration): its body lists each app with its version and notes. Merging it
tags and releases each of them; `apps.yml` then builds V1, makes the SDK from
it, builds every app against it, signs the packages and attaches each to its
release, so any number of apps takes one CI run, one merge and one approval.
They share a pull request because each release edits the same line of
`.release-please-apps-manifest.json`: apart, merging one would put the others
in conflict, each needing a CI run and a signature of its own. It also means an
app cannot be held back once its change is on `main`: merging the pull request
releases all it lists.

Publishing an app also republishes the documentation site (`apps.yml` runs
`docs.yml`), whose store catalogue is the newest package of each app
([FILE-SERVICE §7](FILE-SERVICE.md#7-the-web-page)).

Every Aether release carries the SDK of its API (`tools/apps/make-sdk.py`,
EXTERNAL-APPS §5), so a third party builds against the release they target
([Publishing an app](sdk/publish.md)).

**Secret `AETHER_APP_KEY`:** the Ed25519 secret that signs the packages, 64 hex
digits. Made once, on a trusted machine, never in CI and never pasted into a
chat or an issue:

```bash
python3 tools/apps/aeapp.py keygen ~/aether-release.key
```

The secret belongs to the **`release` environment**, not to the repository.
The job that signs (`build` in `apps.yml`) runs in that environment, and the
environment requires a reviewer, so the job waits for approval after the
release pull request is merged and before it can read the key. Merging a
contributor's change and merging its release are two approvals already; this
is the third, at the moment of signing. A pull request's own CI never sees
the secret: a workflow started by a pull request from a fork gets no
secrets, and `ci.yml` only builds. Set it up once:

```bash
gh api -X PUT repos/avelad/aether/environments/release \
  -F 'reviewers[][type]=User' -F "reviewers[][id]=$(gh api users/avelad -q .id)" \
  -F prevent_self_review=false \
  -F 'deployment_branch_policy[protected_branches]=false' \
  -F 'deployment_branch_policy[custom_branch_policies]=true'
```

```bash
gh api -X POST repos/avelad/aether/environments/release/deployment-branch-policies -f name=main
```

```bash
gh secret set AETHER_APP_KEY --env release --repo avelad/aether < ~/aether-release.key
```

The first makes the environment with its reviewer, the second lets only
`main` deploy to it, the third stores the key in it.

`keygen` prints the public key; it goes on its own line in
`components/os_appload/trusted_keys.txt`, which a firmware release then carries.
Keep the secret offline as well: a device trusts the key its firmware was built
with, so losing it means a firmware release with a new key before any app can
be updated, and leaking it means a firmware release that drops it.
