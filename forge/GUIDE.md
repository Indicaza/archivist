# First run

1. Follow [Packaging](FORGE.md#packaging) to install Forge. Start Archivist Forge from the install location in [Platforms](../docs/platforms.md#forge).
2. In Settings choose your local Archivist checkout and save. If the desktop environment lacks your development tools, run the installed CLI from a configured developer terminal with `init --repository <checkout>`.
3. Choose **New build**, select a trusted revision containing Forge packaging and use **Experimental** with verification on. Activity shows progress. Check any failed stage's log before retrying.
4. Launch the verified candidate. Try ordinary work with disposable data. Compare it with Stable if available. Pin any build you want to keep.

## Test promotion safely

A first promotion normally adopts the existing system profile. For a rehearsal use a fresh Forge home and a **different**, empty Stable profile. Use two dedicated directories outside the checkout. Forge rejects new Stable paths that contain the Forge home or sit inside it. Cleanup also protects existing Stable paths in older configurations. In a POSIX shell with both programs on PATH, run

```sh
root="$(mktemp -d)"
export ARCHIVIST_FORGE_HOME="$root/forge"
archivist-forge-cli settings --set stableProfile.mode=directory --set stableProfile.path="$root/profile" --set desktopShortcut=false
archivist-forge-cli settings --json
archivist-forge
```

Confirm the directory in the returned settings before continuing. Keep the same environment for every command. On Windows use the equivalent environment variable and absolute paths in a developer shell. Keep real profiles closed and outside this rehearsal.

## Switch builds

Keep each Stable profile with one Forge home. Forge records the owning home in `forge-owner.json` in the profile. Keep the home at its original path. If upgrading from a version without this record, promote a newly built, verified candidate from your original home before opening Stable. Older executables lack the direct-launch check. Do not delete or edit the ownership record to switch homes.

Forge stops maintenance if it finds linked data it cannot safely back up. Keep the database, vault key and local profile directories as regular files and directories. Preserve the original data and link targets before changing their layout.

Only the current Stable can open the live profile through Forge. To use a former Stable, roll back first. Rebuild older packages for the same protection when launching the executable directly. Binaries built before this check can still open the profile outside Forge.

Quit Stable and any other process using its data. Choose **Promote** on the verified candidate. Read the confirmation and choose whether to launch. Check Activity for completion. To go back, select an earlier Stable and choose rollback, or run `archivist-forge-cli rollback` to return to the last good one. Forge checks the default database and every local profile. If any is too new, Forge needs a backup from that build with compatible databases throughout. Work created since that backup remains in the newer snapshot and will not appear in the older profile.

## If something fails

Keep Stable closed. Preserve the Forge home, the profile and the operation ID. Resolve the reported cause, such as insufficient space or a blocked file, then use **Recover Stable** when offered, or run `archivist-forge-cli recover`. Archivist will not open the profile until recovery finishes, and says so. An unresolved recovery stays available even after the operation leaves recent Activity. Check the result in Activity before launching. Do not delete maintenance markers or manually combine database files with a different vault key. If recovery still fails, retain the logs and backups for diagnosis. Share only redacted diagnostics.
