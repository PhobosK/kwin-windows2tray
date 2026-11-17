# KWin Windows2Tray

**Your windows. Your rules. Powered by KWin.**

Advanced window-to-tray management for KDE Plasma, powered by KWin scripting, with customizable window rules and native Wayland support.

KWin Windows2Tray extends Plasma's window management through KWin scripting and Qt integration. Minimize, hide and restore individual application windows through their own system-tray icons, with window-specific rules and automatic actions. Applications keep running without occupying the taskbar, even when they have no native tray support. Restored windows retain their geometry, desktop and activity assignments.

**KWin handles the windows; the system tray gives you a convenient way to access them.**

Built on [Luis Bocanegra's KWin Minimize2Tray](https://github.com/luisbocanegra/kwin-minimize2tray) and inspired by [KDocker](https://github.com/user-none/KDocker), Windows2Tray offers a modern KDocker alternative for KDE Plasma. The X11 code paths are retained, but this heavily modified fork has not been tested in an X11 session. X11 testing and reports are welcome.

[PhobosK](https://github.com/PhobosK) is the current author and maintainer of Windows2Tray. Luis Bocanegra is credited as the original author of Minimize2Tray. Report bugs and feature requests in [Windows2Tray issues](https://github.com/PhobosK/kwin-windows2tray/issues); GitHub is the preferred contact route.

![preview](screenshots/preview.png)
![config](screenshots/config-workflow.png)


> [!IMPORTANT]
> Some Chromium/Electron applications need native Wayland mode for reliable hiding. Check their window type in KWin Debug Console and see the [Wayland notes](https://wiki.archlinux.org/title/Wayland#GUI_libraries).

### A note about AI-assisted development

Windows2Tray's development workflow includes AI-assisted coding, investigation, review and documentation. PhobosK makes the project decisions, reviews and tests changes, and takes responsibility for published releases. This disclosure applies to this project, not the original author's work. See [AI_DISCLOSURE.md](AI_DISCLOSURE.md).

## Features

- Minimize windows to tray and restore them without changing monitor, geometry, desktop or activity memberships. Showing a window switches to its assigned desktop/activity.
- Searchable per-window rules, sorted by title or creation time, with KWin detection, matching previews and configuration backup/restore. Apply/OK updates running windows immediately.
- Independent startup and minimize actions, plus close-to-tray through an optional shortcut. Child windows, modal dialogs and system/configuration windows are protected by default.
- Desktop-file icons, application-provided [Unity LauncherAPI](https://wiki.ubuntu.com/Unity/LauncherAPI) counters/progress/urgency, and per-window attention. Counts are shared between an app's windows; notifications are not unread counters.
- Right-click a managed tray icon to open **Configure…** for settings and rules, or **About** for the version, authors and project links.
- Developed and tested for KDE Plasma on Wayland. **X11 is untested in this fork**; reports and contributions from X11 users are welcome.

## Installation

### Choose a package for your distribution

Look for **kwin6-script-windows2tray** on the [Releases page](https://github.com/PhobosK/kwin-windows2tray/releases). Use a package built for your distribution; RPM and DEB files are not interchangeable between distributions or releases.

| Distribution | What to use |
| --- | --- |
| openSUSE Tumbleweed | The Tumbleweed RPM; install it with your usual package manager. |
| Debian 13 | The Debian 13 DEB. Use `sudo apt install ./PACKAGE.deb` from the download directory, replacing `PACKAGE.deb` with its filename. |
| Ubuntu 26.04 LTS | The Ubuntu DEB. Enable the **Universe** repository if needed, then install as above. Use the Ubuntu build rather than the Debian build. |
| Arch Linux | The Arch binary package, installed with `sudo pacman -U ./PACKAGE.pkg.tar.zst`, or the published source recipes. |
| Gentoo | The published Gentoo overlay. Register it as a local repository, then emerge `kde-misc/kwin6-script-windows2tray`. |

After installation, **start a fresh Plasma session**, then enable **KWin Windows2Tray** in **System Settings → Window Management → KWin Scripts**. Open its settings from that page or the application menu. If you are upgrading from Minimize2Tray, read the [migration notes](#upgrading-from-minimize2tray) first.

### Build and install from source

Use this route if a suitable package is unavailable. You need **Python 3.12+**, **CMake 3.19+**, a **C++20 compiler**, **ECM**, the **Qt 6.6+ and KF6 development packages**, **Qt LinguistTools**, and **KDE DocTools** (`meinproc6`). Install **KHelpCenter** for the handbook and **kcmshell6** for the configuration window. The distribution recipes under `distro/` list the individual build dependencies.

```sh
git clone https://github.com/PhobosK/kwin-windows2tray.git
cd kwin-windows2tray
./install.sh
```

Run the installer **as your normal user**. It builds the latest stable Windows2Tray release and uses sudo only to copy the finished files into `/usr`. To build the checkout instead, use `./install.sh --local`—this is also the choice before the first Windows2Tray release is published. For a particular release, use `./install.sh --version 4.0.0`.

For an immutable system or a user-only installation, use **`./install-immutable.sh`** instead; add `--local` to build this checkout. It installs into `~/.local` without sudo. Add the following to `~/.config/plasma-workspace/env/path.sh` (create the directory and file if needed), then log out and back in:

```sh
export QML_IMPORT_PATH="$HOME/.local/lib/qml:$QML_IMPORT_PATH"
export QT_PLUGIN_PATH="$HOME/.local/lib/plugins:$QT_PLUGIN_PATH"
```

For a custom prefix, use the Qt paths printed by the installer and make sure its `share` directory is included in `XDG_DATA_DIRS`. Avoid keeping unwanted user and system copies: a user copy can take precedence. Both installers provide `--help` for custom prefixes, staged installation and offline builds.

**Optional Wayland close/logout support** needs Linux 6.13+ headers and the KWin 6.8+ SDK and its build dependencies. Other features still build without it. Use `--cmake-arg=-DBUILD_SESSION_TERMINATION=OFF` to disable it in the installer, and rebuild the adapter after KWin updates.

<details>
<summary>Build distribution packages (advanced)</summary>

These commands are for package builders; ordinary installation does not require them. Run them from the checkout with the distribution's build dependencies installed.

| Target | Prepare or build |
| --- | --- |
| Tumbleweed RPM | `rpmbuild -ba distro/rpm/kwin6-script-windows2tray.spec` |
| Debian / Ubuntu | `./distro/debian/prepare.py /tmp/windows2tray-deb` creates a new source directory. In the printed directory, run `sudo apt-get build-dep ./`, then `dpkg-buildpackage -us -uc`. Ubuntu needs Universe. |
| Arch Linux | `python3 distro/prepare.py arch /tmp/windows2tray-arch`, then `cd /tmp/windows2tray-arch && makepkg --syncdeps` as a normal user. |
| Gentoo | `python3 distro/prepare.py gentoo /tmp/windows2tray-gentoo` creates an overlay and Manifest. Register its `overlay` directory as a local repository with `masters = gentoo`. |

Preparation selects the release recorded in the packaging files and verifies its source archive. Output directories must be new. Arch/Gentoo recipes need preparation before use; their checksums are filled from the chosen archive. The preparation tools offer `--help` for a pinned commit or an offline archive. Old Minimize2Tray source locks need regenerating; configuration backups remain importable.

Gentoo's **native-plugin** and **script** USE flags are on by default; **script-archive** and **session-termination** are off. The script needs the native plugin at runtime. Enable **session-termination** only with the matching KWin SDK and kernel headers. Gentoo release checks validate the overlay; a full emerge still needs verification on Gentoo.

</details>

## Configuration and use


### Upgrading from Minimize2Tray

On the first configuration opening or script startup, Windows2Tray automatically copies the old Minimize2Tray settings if no Windows2Tray configuration exists. This supports both the original class-list settings and this project's previous fork releases. Rules, options, UI preferences and previous schema backups are preserved; the original configuration remains available for recovery. Existing Windows2Tray settings are never overwritten or automatically merged.

Before managing windows, Windows2Tray disables and stops an installed legacy script only when its metadata identifies the PhobosK fork. If stopping that fork cannot be confirmed, it stays inactive and logs the reason. Original upstream and unidentified installations remain unchanged, with a conflict warning. Do not run both scripts together. Existing KWin shortcut action IDs are retained so custom assignments remain usable.

Old fork configuration exports can also be imported through **Import configuration…**. The new package name is `kwin6-script-windows2tray`; the previous fork used `kwin6-script-minimize2tray`. Old package names can be shared by unrelated publishers, so packages deliberately do not automatically remove an ambiguous Minimize2Tray package. Review its origin and remove a verified old PhobosK package through your package manager if desired. Original upstream packages remain installed. Manually installed old copies, especially user-prefix copies shadowing system packages, need your review. Start a fresh Plasma session after replacing native plugins. Installers do not edit session configuration or remove unrelated files.

Open **KWin Windows2Tray** from the application menu to configure it, or use the configuration button on the KWin Scripts page. Opening settings does not by itself start window management; enable the script there if needed.

### Rules and tray controls

Enable **KWin Windows2Tray** in **System Settings → Window Management → KWin Scripts**. Press **Meta+Ctrl+PgDown** to pin and hide the active window. Change it under **Keyboard → Shortcuts → KWin**. KDE keeps existing assignments when you upgrade, so select the new default there if your previous combination remains assigned. **Close or hide window to tray** and **Add tray rule…** are unassigned by default.

Use **Add tray rule…** in any tray icon’s separate menu group to pick a window with KWin’s native picker (Escape cancels). Its global shortcut is unassigned by default. New rules enable **Start in tray** and **Minimize to tray: On**, hide the selected window, then offer **Review rule…** or **Keep rule**. If a rule already matches, choose **Edit existing rule**, **Create a narrower rule**, or **Cancel**; disabled matching rules are included. Existing fields and actions are preserved. Colored suggestions in unused fields are inactive until **Use** is selected. Narrow rules prefer roles; exact titles are used when needed and stop matching if the title changes. Indistinguishable windows require manual configuration. Finish pending configuration edits before using this action. Existing wider rules continue applying independently.

Generated rules are marked **Auto-created** in the list and **Automatically created** in the editor. Reviewing or accepting them unchanged keeps the flag; saving rule changes removes it. Export/import preserves the flag. Older rules without origin metadata remain unmarked.

Open **Configure…** from a tray menu, then use **Add rule → Detect window properties**. Match an application, class, instance, role or title. Matching is case-sensitive: selected conditions use AND; enabled rules use OR. Use role/title conditions to distinguish separate windows of one app. Changes take effect with **Apply/OK**; Cancel discards edits.

Rules default to title order; **Sort by** also offers creation time and remembers your choice between sessions. Older rules have unknown creation dates and follow dated rules in their stored order.

Each rule offers:

- **Startup:** Use global startup, No startup action, Pin without initially hiding, or Start in tray. The global choice is on **Tray & badges**; existing rules keep their explicit choices. Start in tray also applies to existing windows when a rule first matches.
- **Minimize to tray:** On, Off, or the global default. For minimize-only handling, choose No startup action and Minimize On.
- **Close to tray:** Uses the separately assigned **Close or hide window to tray** shortcut. It has no default binding and does not change Alt+F4. Titlebar/client close buttons, application Quit and tray Quit still close normally.
- **Quit on logout:** Off by default. For matching windows whose closing is disabled in KDE, send SIGTERM once per process during session closing. This can end all its windows without save prompts. Processes sharing protected or unmatched windows are skipped; cancelling logout cannot undo termination. Requires native Wayland, Linux 6.13+ and an adapter matching the running KWin; XWayland windows are left alone.
- **Retry early startup restoration once:** Off by default. With Start in tray, allows one retry within 1.5 seconds if the window reopens without activation. Show, Unpin, Close, activation, matching-property/configuration changes and unload cancel it. KWin cannot identify who requested a restore; non-activating user restores can also be retried. Disable it if it interferes.

Overlapping rules combine actions: Start in tray wins over pin-only; Minimize On wins over Off, then the global default; any matching rule can enable Close or startup retry.

**Show** prevents startup re-hiding; later minimize/close actions can hide again. **Unpin** suppresses automatic actions until the window stops matching all rules or is manually pinned again. Removing the last matching rule restores automatic tray-hidden windows; manual pins remain independent. Tray Quit requests closing only its associated window. On native Wayland, the matching SDK adapter sends the toplevel close event even when KDE disables closing, without changing rules or signalling a process. The application can still ignore it. A blocked X11/XWayland close is reported, without a PID-kill fallback.

**Enable debug logging** takes effect immediately on Apply/OK, without a reload or new session. Structured records include a UTC timestamp, component, operation, outcome and relevant window/process IDs. Essential errors remain visible when debug logging is off; captions, rule patterns and icon paths are not logged.

The standard **Help** button in configuration opens the installed KDE handbook; Help in the rule editor opens its rule chapter. Small information icons beside property labels and the Use/Match column headings repeat their tooltips on hover. Match choices ignore mouse-wheel scrolling. Match modes are **Exact match**, **Substring match** and **Regular expression** (case-sensitive, with execution limits). **Whole window class** matches instance and class together, as in KWin rules. The open-window preview sorts by either column, initially by Window; matches have a theme-positive whole-row background and bold text, while protected/unsafe windows have a theme-negative background and faded italic text.

Minimize2Tray 3.0.0 introduced rule format 9, which Windows2Tray retains. Saving older rules upgrades them to format 9 and keeps the previous rule document in a migration backup. Earlier versions cannot read format 9; retain a configuration export from the earlier version before downgrading.

Unchecked properties retain their last user-selected value and match mode separately from active matching. Their read-only values use an inactive background and muted theme-link text, with a tooltip warning to verify old values before re-enabling them. Inactive values never match windows. Suggestions remain separate and are not saved as user-selected values unless accepted.

Native tray conflicts are detected asynchronously from the live SNI registry, using process or exact application identity. The editor warns above its save notice; disable the app's own tray if Windows2Tray should manage it alone. The per-rule **Skip when a native tray is active** option is Off by default, excludes Windows2Tray's own items, and never guesses unidentified entries. Late registrations release automatic actions owned only by that rule; other rules and manual pins remain independent. No downloadable app list is maintained.

**Advanced → Record startup and tray timing** requires debug logging; turning debug logging off also turns timing off. Timing logs contain bounded first-use measurements, SNI creation and window-removal events, with monotonic timestamps and window IDs rather than captions. Launcher indexing and installed desktop-file lookups run on a background worker and startup reconciliation is batched.

For partially unclickable icons in Wayland, the optional **Recover stale XEmbed tray input** workaround is Off by default. It checks only verified, same-user XEmbedSNIProxy containers whose input region stays stuck for a second without mouse-button or geometry activity. A short-lived worker has a four-second timeout; it does not restart services, remove registrations or move windows. Build support needs pkg-config and the `xcb`, `xcb-shape`, and `xcb-res` development libraries. Unidentified containers are left alone; live verification is still required for upstream proxy/host bugs. SNI icons cannot be individually raised above other windows by Windows2Tray.

Bulgarian interface and KHelpCenter translations follow KDE's language preferences; English remains the fallback. Catalogs build automatically with Qt LinguistTools. To update translatable sources, use `lupdate6 plugin package -no-obsolete -locations none -ts translations/windows2tray_bg.ts`, translate unfinished entries, then rebuild. Add new catalogs to `plugin/CMakeLists.txt` and handbook languages to `handbook/CMakeLists.txt`.

Launcher discovery uses installed desktop IDs, `StartupWMClass` and executable metadata, including for apps launched by systemd. Ambiguous aliases are left unresolved. **Override the tray icon**, off by default, chooses a local `.desktop` file or supported image without changing matching; desktop commands are never run. Keep the chosen file available. If overrides overlap, the first in stored rule order wins. Do not add an unrelated Application ID just to select an icon.

Legacy class-list settings are backed up and migrated automatically when the script or configuration editor first loads; Cancel does not undo this migration. Older rule schemas are upgraded with backups on Apply/OK. Startup retry defaults Off. Invalid rules are reported and retained. **View as text** shows read-only rule JSON and offers **Export configuration…**. Export backs up all rules, options and sorting, including pending edits, to a JSON file. **Import configuration…** lets you choose rules, options or both. Add rules to the current list or replace it; identical copies are skipped when adding. Imported options replace current options and sorting; unselected items stay unchanged. Choose Apply/OK to save, or Cancel to discard. Global shortcut assignments and unrelated KWin settings are not included.

## Development and releases

The color brand icon is used for the launcher, settings and About windows in both light and dark themes, following [KDE’s application-icon guidance](https://develop.kde.org/hig/icons/colorful/application/). The optional icon names `io.github.phobosk.Windows2Tray-monochrome-light` (light artwork for dark backgrounds) and `io.github.phobosk.Windows2Tray-monochrome-dark` (dark artwork for light backgrounds) are also installed. These PNG variants do not recolor automatically. Unchanged 1254×1254 originals are kept in `data/icons/originals/`; installed sizes and their HiDPI counterparts are in `data/icons/hicolor/`. Managed windows keep their own application icons.

For a local build without installation:

```sh
cmake -S . -B build -DWINDOWS2TRAY_VERSION=4.0.0
cmake --build build
```

`-DPACKAGE_SCRIPT=ON` also creates a `.kwinscript` archive; it still needs the native plugin. An explicit `WINDOWS2TRAY_VERSION` overrides CMake's Git-tag/metadata fallback.

The release workflow's **all** target covers Tumbleweed, Debian, Ubuntu, Arch and Gentoo checks; **archlinux** and **gentoo** run those targets without publishing. VS Code tasks offer the same choices. To rerun a tag manually, select that tag as the workflow ref (for example, `gh workflow run release-packages.yml --repo PhobosK/kwin-windows2tray --ref v4.0.0 -f tag=v4.0.0 -f publish=false`). A tag uses the workflow saved at that tag; it does not acquire later workflow fixes.

## Acknowledgements

[Unity LauncherAPI](https://wiki.ubuntu.com/Unity/LauncherAPI) implementation is a simplified version of [KDE/plasma-desktop/applets/taskmanager/plugin/smartlaunchers](https://github.com/KDE/plasma-desktop/tree/e3ba92b113d8a4e2d47a589835e9d867059dc2b9/applets/taskmanager/plugin/smartlaunchers)

## Support the original author

The links below support **Luis Bocanegra**, the original author of Minimize2Tray. If this project has been useful to you, consider sponsoring or donating to support his original project and [his other open source work](https://github.com/luisbocanegra?tab=repositories&q=&type=source&language=&sort=stargazers)

[![GitHub Sponsors](https://img.shields.io/badge/GitHub%20Sponsors-%2329313C?logo=githubsponsors&style=for-the-badge)](https://github.com/sponsors/luisbocanegra)
[![Ko-fi](https://img.shields.io/badge/Ko--fi-supporter?logo=ko-fi&logoColor=%23ffffff&color=%23467BEB&style=for-the-badge)](https://ko-fi.com/luisbocanegra)
[!["Buy Me A Coffee"](https://img.shields.io/badge/Buy%20me%20a%20coffee-supporter?logo=buymeacoffee&logoColor=%23282828&color=%23FF803F&style=for-the-badge)](https://www.buymeacoffee.com/luisbocanegra)
[![PayPal](https://img.shields.io/badge/PayPal-supporter?logo=paypal&logoColor=%23ffffff&color=%23003087&style=for-the-badge)](https://www.paypal.com/donate/?hosted_button_id=Y5TMH3Z4YZRDA)
[![Patreon](https://img.shields.io/badge/Patreon-%23000000?logo=patreon&logoColor=%23ffffff&style=for-the-badge)](https://patreon.com/luisbocanegra?utm_medium=unknown&utm_source=join_link&utm_campaign=creatorshare_creator&utm_content=copyLink)
