# noctalia (local fork)

Fork of [noctalia-dev/noctalia](https://github.com/noctalia-dev/noctalia), MIT
licensed. The `local` branch is based on v5.6.0 and adds four changes:

1. **Audio stream descriptors**: the Application Volumes panel shows where each
   stream comes from and which sink it plays to, alongside the app name.
2. **Spectrum visualizer fixes**: selectable target node, inspector visualizer
   source, and per-band FFT power instead of a centre-bin sample.
3. **Transparent sysmon graph background**: the plot follows the bar capsule
   instead of painting an opaque `surface_container` box.
4. **Super reveal**: holding Super shows an auto-hidden bar, release hides it
   after a workspace change, the key is read from `/dev/input` (no Hyprland
   binds), and `reveal_on_super_delay_ms` prevents quick shortcuts from
   flashing the bar. `reveal_on_super_reset_on_workspace_change` restarts that
   delay when the workspace changes, so Super+scroll does not reveal until
   scrolling stops. The feature has no effect when auto-hide is off. Smart
   auto-hide treats an open scratchpad/special workspace as visible content,
   per output; `smart_auto_hide_workspaces` can restrict this to named special
   workspaces such as `special:special` or `special:scratchpad`.
   `hide_on_workspace_switch` is the opposite of Show on Workspace Switch for
   plain auto-hide: every workspace change hides a visible bar, and it wins if
   both are enabled. It is hidden for smart auto-hide.
5. **Linked wallpapers and per-wallpaper colors**: link monitor folders whose
   files share exact relative paths, browse each set as one synthetic folder,
   apply all matching monitor files in one write, optionally hide the original
   member folders (including parent folders and symlinked originals), clean
   stale wallpaper references, use bookmarks instead of favorite color
   snapshots, and override colors globally, per linked set, or per wallpaper.
   Applying from a symlinked original still resolves the linked set. Missing
   targets leave the other monitors untouched and raise a notification.
   Settings rejects duplicate monitor members. The panel has a visible
   Back · folder button (Escape also goes up one level), a check badge on the
   selected/current wallpaper that stays visible on dark thumbnails, and a
   Global scope button that removes every override affecting the image. A
   per-image override applies even inside a linked set. Settings > Wallpaper >
   Colors for each wallpaper edits the active wallpaper or a saved
   `[[wallpaper.entry]]`; entries are independent of favorites. The original
   Super+Shift+W menu controls stay in place, with one added
   **Colors for this wallpaper…** button. Saved palettes are Custom snapshots.
>>>>>>> 9b80234d6 (fixup! local: document local changes)

Machine config and detailed notes live in
[gluurp/software/noctalia](https://github.com/gluurp/software/tree/main/noctalia).

## Build and install

Requires `meson`, `ninja`, `pkg-config`, and Noctalia's build dependencies; see
upstream `BUILDING.md`. The script builds the branch in `build/` and installs to
`/usr/local` (so it shadows a packaged `noctalia` in `PATH`).

```sh
./install.sh              # build and install, using sudo for the install step
./install.sh --build-only # compile without installing
./install.sh --prefix /usr
```

Then restart the shell:

```sh
systemctl --user restart noctalia-shell.service
```

## Update

```sh
git fetch upstream --tags
git rebase v<new-version> local
# resolve conflicts, then:
git push --force-with-lease origin local
```

The rebased branch is the source of truth. `gluurp/software/noctalia` carries the
matching patch series and the local build script for machines that prefer the
patch workflow.

Upstream documentation: <https://github.com/noctalia-dev/noctalia#readme>
