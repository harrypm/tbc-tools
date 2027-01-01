# Prompt log: Edit tab clean-up, sub-window monitor fix, merge into main

- Started: 2026-12-30 05:20
- Session: ses_d3a959bbaffdj40B0zxyfY6pXu (OpenCode, model claude-agent/fable)
- Folder: /home/harry/Documents/Default Project
- Transcript: kept in the AI Notebook (Session transcripts), not in the repository
- Last turn finished: 2027-01-01

## Input

### 2026-12-30

> tbc-analyse, I want to do a clean-up pass on the edit page, then lets commit and push this upstream, also with Linux mulit-monitor or just my system there is a bug of new windows opening on the other monitor

> Right side all button is a bit tight same for text under it

> update my local build for me to test

> rebase local with upstream new closed caps decoder

> minnor bug teletext viewer not looking first in the dir folder for files or a sub-folder also my build does still not have my native Mint file picker

> good commit and push

### 2027-01-01

> commit and push edit tab to main, update internal docs, and update my local wiki

## Work log

### 2026-12-30 - sub-windows on the wrong monitor

- Desk: two 1920x1080 monitors, the primary below (`DP-0` at 0,1080), the other above and further right (`HDMI-0` at 769,0), X11, Cinnamon.
- Cause: `tbc::ui::centerDialogOverParent` (`src/library/tbc/uistyle.h`) clamped the position to the sub-window's own screen. Before a window is first shown that is the primary screen, afterwards the one it was last shown on, so with the main window on the other monitor the sub-window was pulled across. A dialog parented to a widget inside the window was also centred on that widget's geometry, which is relative to its parent.
- Fix: centre over the parent's window and clamp to the screen that window is on (`QGuiApplication::screenAt` of its centre). The teletext viewer has no parent, so the main window's show filter centres it with the new `over` argument.
- Test: `src/library/tbc/testsubwindowplacement` (ctest), two offscreen screens in that layout. 10 checks failed before the fix, none after.
- Not checked by hand on the desk by the agent.

### 2026-12-30 - Edit tab clean-up

Scope chosen by the user from a list: timeline drawing fixes, tidy control rows, status text in one place, code tidy where touched, frame ruler.

- Timeline: segment labels are written after the frame lines and the current frame's fill, which were painted over them. New ruler of frame numbers under the blocks, at 1/2/5 steps by the zoom, with shorter marks between.
- Controls: one grid of two rows sharing columns, titled `Segments` and `Detect`, with margins. Each row ends with its status in a label that elides and gives the whole text as a tooltip, so a long message cannot widen the window.
- Right edge: 10 px clear for the zoom buttons and the status text; zoom buttons padded.
- Control object names and behaviour unchanged (the e2e driver finds them by name).
- Pictures taken headlessly with the `--e2e-export` driver (`list_only`, `screenshots`) on `pal_svideo_5` and on a 1360-frame tape built with `build_shifted_recordings`.

### 2026-12-30 - local build, rebase

- The `tbc-analyse` on PATH is `~/.local/bin/tbc-analyse` -> `/home/harry/tbc-tools/build/bin`. Binaries and the exporter's Python sources are copied there from the branch's build tree (previous contents in `build/bin.backup-main-2026-12-30`).
- `tbc-seg-edit` rebased onto `origin/main` (cc608 slicer), 16 commits, no conflicts; backup `backup/tbc-seg-edit-pre-rebase-2026-12-30`. Built in `build-rebase`, 49 tests passed.
- Note: an export was running from the branch's `build/` while it was rebuilt and tested earlier in the session. Later builds went to separate build folders at low priority.

### 2026-12-30 - file picker, teletext viewer

- File picker: a Mint session sets `QT_QPA_PLATFORMTHEME=qt5ct` (`gtk2` in a terminal). Qt 6 has no plugin for either. With `gtk2` it fell back to its bundled GTK 3 chooser; with `qt5ct` tbc-analyse loaded no platform theme and showed Qt's own dialog. `prepareStockThemeEnvironment` now sets `xdgdesktopportal` on Linux whatever the variable holds. Checked: the binary loads `libqxdgdesktopportal.so` with either value (`LD_DEBUG=files`), and a probe program's dialog window is then owned by `xdg-desktop-portal-gtk`. The first version only replaced `gtk2`/`gtk3`/unset and did not work in the user's session.
- Not checked: that the AppImage and other packages bundle the `xdgdesktopportal` platform theme plugin.
- Teletext viewer: its pickers start in the loaded source's folder unless the directory shown is inside it; `resolveTeletextHtmlDirectoryFromHint` also tries any sub-folder named `*teletext*`, those named for the source first.

### 2027-01-01 - merge into main

- `main` fast-forwarded to `origin/main` (45 commits: progressive 240p/288p, SECAM composite, PR #43 and others), backup `backup/main-pre-seg-edit-2027-01-01`, then `git merge --no-ff tbc-seg-edit`.
- Conflicts in 8 files, both sides kept:
  - `sqliteio.h/.cpp`, `tbcmetadata.cpp`: main's `scan_type` / `isProgressive` and the branch's `user_segments_json` are both in the capture row (segments before the notes, scan type last); the INSERT got its 39th placeholder.
  - `wrapper_ffmpeg.py`: the segment shift filter follows the field handling of either kind of source.
  - `ffmetadata.cpp`: the branch's version (every marker a chapter running to the next, ranges) replaces main's one-frame marker chapters; `csv.h` had `UserMarker` twice after the merge.
  - `scripts/test-export-e2e.py`, `test_tbc_json.py`, `e2eexportdriver.cpp`: both sets of fixtures, cases and checks.
- `test_wrappers_ldtools.py`: two segment tests set `segment_d1_offset` on a state whose `d1_raster` main now caches. They make a new state from the opts, as the export does (`segments.py`). The export itself was not affected (`segments-d1` e2e cases pass).
- Verified on the merge, build tree `build-merge`: CI contract checks, 53 of 53 ctest tests (including `export-e2e-contract/cli/gui`, `testcc608slicer`, `testsubwindowplacement`), tbc-video-export pytest 196 passed (`test_output.py` and the 136 tests that need `pytest-mock` / `pymediainfo` do not run in the local shell; they run on CI).
- Not tested: segments on a progressive (240p/288p) source. Both features are new and no case combines them.
- Docs: `src/tbc-analyse/README.md` (Edit tab, windows and file dialogs), this log. `docs/Tools/tbc-analyse.md` and `AGENTS.md` were updated on the branch.
- Wiki (local preview repository): new page `TBC-Analyse-Edit`, linked from the sidebar, `TBC-Analyse`, `Home` and the Cut section of `TBC-Analyse-Export`; two pictures in `assets/tbc-analyse/edit-tab/`.
