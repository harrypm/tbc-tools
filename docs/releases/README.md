# Release highlights

Every GitHub release is titled `TBC-Tools vX.Y.Z`. The Release workflow sets the title when it creates the release, and again when it publishes a draft or rebuilds an existing tag (`ci/check_ci_contracts.py` checks this).

The notes of a GitHub release are built by `scripts/release/generate_release_notes.py` when the Release workflow publishes. They are, in order:

1. **Downloads**: a table with a row per platform (with the oldest system it runs on) and a column per architecture (x86_64, arm64, Universal), as in MISRC GUI's releases. Each cell links the package by its file name; `-` marks a build the release does not have. The oldest supported systems were read from the v3.3.3 packages and are kept in `DOWNLOAD_PLATFORMS` in the generator: update them when a build's base system changes.
2. **Highlights**: the contents of `docs/releases/<tag>/highlights.md`, when that file exists.
3. **What's Changed**: every commit since the previous release, grouped by tool.

## Writing the highlights for a release

Before cutting `vX.Y.Z`, add `docs/releases/vX.Y.Z/highlights.md` and commit it to `main`. Write what a user gains from the release, not the list of commits (that follows it anyway).

Pictures go in the same folder and are referred to by file name:

```markdown
![What the picture shows](advanced-options.png)
```

The generator points such relative links at the file in the tagged tree, so they load in the release page. Keep pictures small (PNG for dialogs, JPEG for frames of video); release assets hold the packages only.

## Pictures kept for the next release

`docs/releases/unreleased/` holds pictures chosen ahead of a release whose number is not yet known. When writing `docs/releases/vX.Y.Z/highlights.md`, move them into that folder (`git mv`) and refer to them there.

* `edit-tab-segments.jpg`: the Edit tab on a 3 h 27 min PAL VHS tape with 75 segments from Auto segment (chosen by Harry on 2027-01-02 as the release picture for the Edit tab).

## Screenshots of tbc-analyse in the dark theme

tbc-analyse can picture itself without a display. Its end-to-end test driver (`--e2e-export`, see `scripts/test-export-e2e.py`) takes two keys for this in its JSON spec:

* `"screenshots": "<existing folder>"` saves `window.png` (the main window with the Export tab in front, after the `widgets` and `advanced` of the spec are applied), `viewer.png` (the picture, with the export boundary of the chosen output: the D1 window when a D1 size is chosen) and `dialog-NN-<class>.png` for every dialog that appears.
  With an Edit tab in the build it also saves `edit.png`, the window with that tab in front.
* `"window_size": [width, height]` sizes the main window for those pictures (a headless screen gives a small one).
* `"edit": [...]` runs steps in the Edit tab first, in order: `{"frame": N}` goes to a frame, `{"widget": "<name>", "value": V}` sets a combo box (index) or spin box, `{"click": "<button name>"}` presses a button and waits for the detection it starts. The result JSON then has `"edit"`: the segments, the frame and the detection's status line.
* `"show_dialogs": ["advancedOptionsButton"]` clicks the named Export-tab buttons so that their dialogs are pictured; each is closed again unchanged.

For example, the Advanced export options dialog with the new option ticked:

```json
{
  "list_only": true,
  "screenshots": "/tmp/shots",
  "advanced": {"ignoreLossyCodecWarnings": true},
  "show_dialogs": ["advancedOptionsButton"]
}
```

```bash
mkdir -p /tmp/shots
QT_QPA_PLATFORM=offscreen XDG_CONFIG_HOME=/tmp/shots/config \
  build/bin/tbc-analyse --force-dark-theme --e2e-export spec.json capture.tbc
```

`"list_only": true` stops before exporting. Leave it out to run the export and picture the questions it asks. `XDG_CONFIG_HOME` keeps the run away from your own settings. `--light-theme` gives the light theme.
