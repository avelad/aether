# Publishing in the Store

The apps of the Store live in the [Aether repository](https://github.com/avelad/aether).
Publishing one is a pull request.

## 1. Prepare the app

In your copy of the repository:

- [ ] `apps/<id>/`, as in [Structure of an app](structure.md), with `version.txt` and the manifest's `version` both at `0.1.0`.
- [ ] Its texts in the six languages.
- [ ] `docs/apps/<ID>.md`, the app's page: what it does, what it needs and what it cannot do. The lines `**Needs:**`, `**Optional:**`, `**Pauses:**` and `**Can pause:**` under its name become the chips; use the names other apps use, and leave out a line with nothing in it. If it does different things on each radio, add a table. Add it to the [list of apps](../apps/README.md).
- [ ] An entry in `release-please-apps-config.json`. Copy Walkie's and change the name.

Check it as the project will:

```bash
npm run lint:ui
```

```bash
python3 tools/apps/build-all-apps.py aether-sdk-2.0 packages --throwaway-key
```

## 2. Open the pull request

Its title says what it is, in this form: `feat(<id>): add <name>`. Add pictures of the
app upright and sideways.

A person reads the code. An app has the same powers as the system, so the review looks
at what it does with the radios, the card, the network and the person's data.

## 3. It is released

Once merged, the project signs the app and the Store offers it to every device, in the
web page and in the Store app. Each later change follows the same path, and every
`fix` or `feat` becomes a new version.

A device only opens apps signed by a publisher it trusts. That is why there is no
other way to hand one out.

## In a fork

You need no key to write an app, or to try it on your board. A key of your own is for
handing out signed apps outside this repository, to people who run your build of
Aether:

1. Make it, and keep a copy where it cannot be lost:

   ```bash
   python3 tools/apps/aeapp.py keygen ~/my-apps.key
   ```

2. Add the public half that it prints to `components/os_appload/trusted_keys.txt`, and [build Aether](../BUILD-AND-FLASH.md).
3. Sign the folder with `manifest.json`, `app.elf` and `icon.png`:

   ```bash
   python3 tools/apps/aeapp.py pack out/ garden.aeapp --key ~/my-apps.key
   ```

An official update of Aether does not have your key. Point `OS_UPDATE_RELEASES`, in
`os_update.h`, at your own releases.

How packages and signatures work is in
[External apps](../apps/EXTERNAL-APPS.md).
