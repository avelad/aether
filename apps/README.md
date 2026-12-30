# Apps

Writing one, and publishing it here: [the SDK guide](../docs/sdk/README.md).

First-party external apps: they run from the microSD
([EXTERNAL-APPS.md](../docs/apps/EXTERNAL-APPS.md)) and are released apart from
Aether, each with its own version, changelog and tag (`app-<id>-v<version>`).

```
apps/<id>/
    manifest.json   the app (EXTERNAL-APPS §2); "version" is release-please's
    version.txt     the same version, release-please's
    icon.png        white on transparency, up to 96 px
    src/*.c         the code
    CHANGELOG.md    written by release-please
```

`tools/apps/build-all-apps.py` builds every one of them into a signed
`<id>.aeapp`. Each needs an entry in `release-please-apps-config.json`; the
build refuses an app without one. Commit titles follow the repository's rules,
scoped to the app (`feat(walkie): …`); release-please reads the ones that touch
`apps/<id>/` for that app only.
