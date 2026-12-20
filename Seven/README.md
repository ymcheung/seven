# Seven release updates

For the compact browser window and its shortcuts, see [Little Window](LittleWindow.md).

Develop on `seven`. Keep `master` available for upstream development history.
The source of truth for the engine is [upstream.json](upstream.json).
Use Git 2.56 or a version with `git merge-tree --merge-base`, Python 3.10+
and PowerShell. The updater contacts the official Ladybird repository directly.
It never pushes, commits or advances the product branch.

## Check a release

```powershell
.\Seven\Tools\Upstream.ps1 check
.\Seven\Tools\Upstream.ps1 check -Version 2026.51.1
```

The default is GitHub's latest published release. Review the
[release notes](https://github.com/LadybirdBrowser/ladybird/releases) before preparing it.
The tool checks the tag's underlying commit. It rejects a moved current tag and
downgrades. The alpha channel label describes the current baseline.

## Prepare and verify

Start on a clean local `seven` with this directory and downstream edits committed.
Keep the full Git history. Save any untracked work first.

```powershell
.\Seven\Tools\Upstream.ps1 update
git status
git diff --cached --stat
git diff --cached MERGE_HEAD
.\Seven\Tools\Verify.cmd
```

Use `update -Version YYYY.WW.N` to select a specific newer published release.
If already current, the updater stops without creating a branch. Otherwise it
prepares an uncommitted merge on `update/ladybird-YYYY.WW.N`.
The first diff summarizes the upgrade. The second shows just Seven's changes
relative to the incoming release.

For descendant tags Git merges normally. For diverging release lines the
updater computes a three-way merge using the pinned release as the base.
It keeps both parents and stages that computed tree before updating the pin.
This carries Seven's changes forward without retaining obsolete upstream fixes.
Conflicts found during preflight leave the checkout untouched. Resolve them
in a separate integration effort using the pinned release as the comparison base.

Verify.cmd builds in `Build/seven-release` using Windows x64 Release. Run from a Visual Studio
developer prompt or use the default VS 2022 Build Tools installation. See the
[build prerequisites](../Documentation/BuildInstructionsLadybird.md).
It runs the updater tests, builds the browser and two test suites, then runs
LibWebView, Qt and the private-window smoke test. For just the offline updater
tests run `python Seven/Tools/test_upstream.py`.

## Review and recovery

After a successful verification, review the staged pin and changes before
approving a merge commit on the update branch. Fast-forward `seven` to that
reviewed commit only if it has not advanced. Preserve both parents when
integrating so the next pin remains in the branch history.

If a prepared update fails, save any additional work first. While a merge is
pending on the update branch, use `git merge --abort`, then `git switch seven`.
The temporary branch remains for inspection. An existing branch of the same
name blocks a retry until renamed. Never commit a partially prepared update.
