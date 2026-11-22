# Contributing to KWin Windows2Tray

KWin Windows2Tray is maintained by [PhobosK](https://github.com/PhobosK) and builds on [KWin Minimize2Tray by Luis Bocanegra](https://github.com/luisbocanegra/kwin-minimize2tray). Keep the original credits and licensing when making changes.

Check the [issue tracker](https://github.com/PhobosK/kwin-windows2tray/issues) for existing reports. For a bug, include your Plasma and KWin versions, session type, and the steps and settings that trigger it. Discuss larger changes in an issue first. Keep each pull request focused and update the relevant help and translations when you change user-visible behavior.

## Build prerequisites

The native tray plugin, settings module and handbook require a C++20 compiler, CMake 3.19 or newer, ECM and KDE Frameworks 6.0 or newer, Qt 6.6 or newer with LinguistTools, and KDE DocTools (`meinproc6`). Script-only builds still use a C++ compiler and ECM to configure CMake. The source installers and package preparation tools use Python 3.12 or newer. Install the runtime tools `kcmshell6` and KHelpCenter to open settings and read the installed help.

### openSUSE Tumbleweed

Install these packages as an administrator for a manual build. The `kf6-kcmutils` package provides `kcmshell6`.

```sh
sudo zypper install git python3 gcc-c++ make cmake kf6-extra-cmake-modules qt6-base-devel qt6-declarative-devel qt6-linguist-devel kf6-kconfig-devel kf6-kcoreaddons-devel kf6-kcmutils-devel kf6-ki18n-devel kf6-statusnotifieritem-devel kf6-kservice-devel kf6-kxmlgui-devel kf6-kcolorscheme-devel kf6-kdoctools kf6-kcmutils khelpcenter
```

- For **tray input recovery**, add `pkgconf-pkg-config` and `libxcb-devel`.
- For the **native Wayland close and logout adapter**, add `kwin6-devel` matching your installed KWin (at least 6.8), `linux-glibc-devel` (at least 6.13), `kf6-kwindowsystem-devel` and `vulkan-headers`. The KWin SDK may bring some of these in as dependencies.

### Debian 13 and Ubuntu 26.04 LTS

Enable Universe on Ubuntu if needed. Install the following packages as an administrator for a manual build. The `libkf6kcmutils-bin` package provides `kcmshell6`.

```sh
sudo apt install git python3 build-essential cmake extra-cmake-modules qt6-base-dev qt6-declarative-dev qt6-tools-dev qt6-l10n-tools libkf6config-dev libkf6coreaddons-dev libkf6kcmutils-dev libkf6i18n-dev libkf6statusnotifieritem-dev libkf6service-dev libkf6xmlgui-dev libkf6colorscheme-dev kdoctools6 libkf6kcmutils-bin khelpcenter
```

For **tray input recovery**, add `pkgconf`, `libxcb1-dev`, `libxcb-shape0-dev` and `libxcb-res0-dev`. The distribution KWin SDKs are older than 6.8, so ordinary builds on these releases omit the native Wayland close and logout adapter. The Debian recipe also declares package-building tools and `kwin-dev`. [Debian KWin SDK](https://packages.debian.org/trixie/kwin-dev) · [Ubuntu KWin SDK](https://packages.ubuntu.com/resolute/kwin-dev) · [Debian build dependencies](distro/debian/control)

## Install for one user

Run the installer from the checkout as your normal user. It installs into `~/.local`. Add `--local` to build the checkout instead of downloading the latest stable release.

```sh
./install-immutable.sh
```

In a standard Plasma setup, add the following to a session environment file such as `~/.config/plasma-workspace/env/windows2tray.sh`. If you already use that file, keep its other settings.

```sh
#!/bin/sh
export QML_IMPORT_PATH="$HOME/.local/lib/qml${QML_IMPORT_PATH:+:$QML_IMPORT_PATH}"
export QT_PLUGIN_PATH="$HOME/.local/lib/plugins${QT_PLUGIN_PATH:+:$QT_PLUGIN_PATH}"
```

Log out and back in, then enable **KWin Windows2Tray** under **KWin Scripts**. For a custom `--prefix`, use the physical directory path and the Qt search paths printed by the installer. Make sure Plasma's data search path includes `share` under that prefix. The default user prefix normally uses `XDG_DATA_HOME` at `~/.local/share`. Add a custom prefix’s `share` to `XDG_DATA_DIRS` while retaining the distribution’s data paths. Check for older user copies if a system update appears to have no effect.

Both wrappers accept `--help` and `--version X.Y.Z`. To repeat a build offline, prepare a locked archive from the checkout. Then pass the two paths written under the output directory to the installer, replacing `LOCK.json` and `ARCHIVE.tar.gz` with the generated filenames.

```sh
python3 distro/source.py prepare --local --output build/source
./install-immutable.sh --lock build/source/LOCK.json --archive build/source/ARCHIVE.tar.gz
```

Keep the lock with its matching archive. Regenerate old Minimize2Tray source locks for Windows2Tray. You can still import saved configuration backups.

### Manual source upgrades

Use the same installer and prefix you used originally. The installer records the program files it owns in `share/kwin-windows2tray/manual-install/` beneath the prefix. Upgrades use that receipt to retire files, including optional components omitted by the new build. If an install is interrupted, leave the receipt and transaction files in place and rerun the same command to recover.

An older install may have source provenance but no ownership receipt. If the installer reports an existing or modified file, check its origin before moving it. Use the package manager for files it owns. Back up confirmed manual files or choose a fresh prefix and check which prefix Plasma looks in first.

Remove a receipted install with `./install.sh --uninstall` or `./install-immutable.sh --uninstall`, using the same `--prefix` if you supplied one. The installer checks ownership and local edits and keeps your KWin settings. System installation and removal require a trusted, root-owned prefix. Start a fresh Plasma session after replacing native code.

## Build and stage for development

Run CMake from the checkout with a dedicated build directory. The following uses the same prefix as a system install, with all installed files redirected to a temporary staging directory.

```sh
cmake -S . -B build/windows2tray -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build/windows2tray --parallel
stage=$(mktemp -d)
DESTDIR="$stage" cmake --install build/windows2tray
```

The source installer also supports staging. Supply a new destination inside a temporary directory rather than an existing installation prefix.

```sh
stage=$(mktemp -d)
./install.sh --local --destdir "$stage/install"
```

| CMake option | Effect |
| --- | --- |
| `BUILD_PLUGIN` (on) | Builds the Qt tray plugin, the settings module and their support files, including the handbook and catalogs. |
| `INSTALL_SCRIPT` (on) | Installs the KWin script. A script-only build needs a separately installed compatible tray plugin at runtime. |
| `PACKAGE_SCRIPT` (off) | Builds a `.kwinscript` archive for KWin. Install the native tray plugin separately when using this archive. |
| `BUILD_SESSION_TERMINATION` (on) | Builds the optional adapter if the KWin SDK and Linux process-handle headers are available. Disable with `-DBUILD_SESSION_TERMINATION=OFF` or pass `--cmake-arg=-DBUILD_SESSION_TERMINATION=OFF` to a source installer. |

CMake discovers the tray input recovery helper through `pkg-config` and the `xcb`, `xcb-shape` and `xcb-res` modules. The adapter is tied to the exact KWin version used to build it. Rebuild it when KWin changes. Use a fresh build directory when switching SDKs or testing unavailable dependencies.

An explicit `-DWINDOWS2TRAY_VERSION=X.Y.Z` overrides version detection. Otherwise CMake reads the tag at the current commit, or the metadata version for an untagged checkout. Reconfigure after changing an exact tag. The source installer derives its version from the selected source or lock.

List new build inputs in `source-files.txt`. Entries under `package/contents/` also go into the installed script and its ZIP. The standard hicolor icon paths are added automatically. Keep new Debian and Gentoo recipe files in the respective preparer's explicit file list.

The launcher, configuration and About dialog use the full-color `io.github.phobosk.Windows2Tray` icon. The installed `-monochrome-light` and `-monochrome-dark` variants are fixed light and dark artwork. Source originals are under `data/icons/originals/`, and installed sizes and HiDPI counterparts are under `data/icons/hicolor/`. Managed windows use their application icons by default. [KDE application icon guidance](https://develop.kde.org/hig/icons/colorful/application/)

## Prepare distribution packages

Use the target distribution and its build dependencies. The recipes select the version recorded in the spec, changelog or project metadata. Preparing Debian, Arch and Gentoo outputs requires a new directory. Use `--help` for offline, checksum and commit options. A GitHub release source tarball and a manual installer's locked archive have different layouts.

### Tumbleweed RPM

Install `rpm-build` and the dependencies listed by the first command. The RPM recipe requires the KWin SDK, Linux headers and XCB build dependencies. Run the build as a normal user.

```sh
rpmspec -q --buildrequires distro/rpm/kwin6-script-windows2tray.spec
work=$(mktemp -d)
mkdir -p "$work/SOURCES"
rpmbuild -ba --define "_topdir $work" distro/rpm/kwin6-script-windows2tray.spec
```

The spec selects the release tag by default. For a commit build, use the `commit` macro with the full SHA, and set `release_version` when it differs from the spec default. For an offline build, put the matching source archive in the RPM build tree’s `SOURCES` directory under the filename specified by the spec. Find binary packages in `$work/RPMS` and the source package in `$work/SRPMS`.

### Debian and Ubuntu

Install `python3`, `dpkg-dev`, `build-essential`, `debhelper`, `devscripts` and `equivs` on the target. Starting from the checkout, prepare the source tree, then use the path printed by the first command. The dependency installation needs administrator privileges. Run the package build as a normal user.

```sh
work=$(mktemp -d)
python3 distro/debian/prepare.py "$work/debian"
cd "$work/debian"/kwin6-script-windows2tray-*/
sudo mk-build-deps --install --remove --tool 'apt-get --no-install-recommends' debian/control
dpkg-buildpackage -us -uc
```

### Arch and Gentoo

Prepare the checked-in recipes to fill in their archive checksums before building. Run `makepkg` as a normal user. Its `--syncdeps` step may ask for administrator privileges to install dependencies.

```sh
work=$(mktemp -d)
python3 distro/prepare.py arch "$work/arch"
cd "$work/arch"
makepkg --syncdeps
```

For Gentoo, run `python3 distro/prepare.py gentoo /path/to/new-output`. Register the resulting `overlay` as a local repository with `masters = gentoo`. The `native-plugin` and `script` USE flags default to on. The `script-archive` and `session-termination` flags default to off. A script-only build needs a compatible installed plugin. Enable `session-termination` with the matching KWin SDK and Linux headers. Set `DISTDIR` to the supplied `distfiles` directory for an offline build or when using an untagged workflow artifact.

## Release workflow

The [release workflow](.github/workflows/release-packages.yml) builds Tumbleweed RPMs, Debian and Ubuntu DEBs and Arch packages, and checks Gentoo overlay preparation. The **archlinux** and **gentoo** targets run individually as build-only jobs. Untagged workflow artifacts include the pinned source archive for the Arch recipe and Gentoo overlay.

A new `vX.Y.Z` tag triggers a release build. Only the maintainer should publish. To build an existing tag without publishing, select its ref in the workflow or the VS Code task. A tag uses the workflow stored at that ref. In this example replace both instances of `vX.Y.Z` with the same existing tag.

```sh
gh workflow run release-packages.yml --repo PhobosK/kwin-windows2tray --ref vX.Y.Z -f tag=vX.Y.Z -f publish=false
```

## Translations and handbook

Bulgarian interface and handbook translations follow KDE's language preferences. English is the fallback. Preserve contexts, placeholders, plural forms, accelerators and translator credits when editing source strings. Leave new text unfinished until the translation has been reviewed. The commands below use Tumbleweed’s tool names. On Debian and Ubuntu, use `/usr/lib/qt6/bin/lupdate` and `/usr/lib/qt6/bin/lrelease`. [Debian Qt translation tools](https://packages.debian.org/trixie/amd64/qt6-l10n-tools/filelist) · [Ubuntu Qt translation tools](https://packages.ubuntu.com/resolute/amd64/qt6-l10n-tools/filelist)

```sh
lupdate6 plugin package -locations none -disable-heuristic similartext -ts translations/windows2tray_bg.ts
mkdir -p build/localization
lrelease6 translations/windows2tray_bg.ts -qm build/localization/windows2tray_bg.qm
```

CMake compiles catalogs from `plugin/CMakeLists.txt` and validates the English and Bulgarian DocBook sources in `handbook/CMakeLists.txt`. Preserve the KHelpCenter destinations `kwin-windows2tray/index.html` and `kwin-windows2tray/rules.html` in both languages. When editing the handbook, build, stage and check the generated pages and links. Match the labels used by the relevant version of the interface.
