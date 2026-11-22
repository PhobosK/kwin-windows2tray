# SPDX-License-Identifier: GPL-3.0-only
# Override the release with --define 'release_version 4.0.0'.
# To build a commit instead, also add --define 'commit FULL_SHA'.
%{!?release_version:%global release_version 4.0.0}

# Download the fixed archive when it is missing from SOURCES.
%global _disable_source_fetch 0

Name:           kwin6-script-windows2tray
Version:        %{release_version}
# Bump Release when packaging another commit at the same version.
Release:        0.phobosk
Summary:        Hide and restore windows using the KDE Plasma 6 system tray
License:        GPL-3.0-only
Group:          System/GUI/KDE
URL:            https://github.com/PhobosK/kwin-windows2tray
%if 0%{?commit:1}
Source0:        %{url}/archive/%{commit}.tar.gz#/%{name}-PhobosK-%{commit}.tar.gz
%else
Source0:        %{url}/archive/refs/tags/v%{version}.tar.gz#/%{name}-PhobosK-v%{version}.tar.gz
%endif

BuildRequires:  cmake >= 3.19
BuildRequires:  kf6-kdoctools
BuildRequires:  gcc-c++
BuildRequires:  linux-glibc-devel >= 6.13
BuildRequires:  cmake(KWin) >= 6.8
BuildRequires:  kf6-extra-cmake-modules >= 6.0.0
BuildRequires:  cmake(Qt6DBus) >= 6.6.0
BuildRequires:  cmake(Qt6Gui) >= 6.6.0
BuildRequires:  cmake(Qt6Qml) >= 6.6.0
BuildRequires:  cmake(Qt6Widgets) >= 6.6.0
BuildRequires:  cmake(Qt6Concurrent) >= 6.6.0
BuildRequires:  cmake(Qt6LinguistTools) >= 6.6.0
BuildRequires:  cmake(KF6I18n) >= 6.0.0
BuildRequires:  cmake(KF6ColorScheme) >= 6.0.0
BuildRequires:  pkgconfig(xcb)
BuildRequires:  pkgconfig(xcb-shape)
BuildRequires:  pkgconfig(xcb-res)
BuildRequires:  cmake(KF6Config) >= 6.0.0
BuildRequires:  cmake(KF6CoreAddons) >= 6.0.0
BuildRequires:  cmake(KF6KCMUtils) >= 6.0.0
BuildRequires:  cmake(KF6XmlGui) >= 6.0.0
BuildRequires:  cmake(KF6Service) >= 6.0.0
BuildRequires:  cmake(KF6StatusNotifierItem) >= 6.0.0
Requires:       khelpcenter
Requires:       kf6-kcmutils >= 6.0.0
Requires:       kwin6 >= 6.0.0
Requires:       plasma6-workspace >= 6.0.0

%description
KWin Windows2Tray gives application windows their own tray icons.
Use rules to automate startup and minimization, or assign a shortcut
to hide matching windows when closing them. The package includes the
KWin script, native tray plugin, settings module and KHelpCenter manual.

Maintained by PhobosK, based on KWin Minimize2Tray by Luis Bocanegra.

%prep
%if 0%{?commit:1}
%setup -q -n kwin-windows2tray-%{commit}
%else
%setup -q -n kwin-windows2tray-%{version}
%endif

%build
%cmake -DBUILD_PLUGIN=ON -DINSTALL_SCRIPT=ON -DPACKAGE_SCRIPT=OFF -DWINDOWS2TRAY_VERSION:STRING=%{version} -DKDE_INSTALL_QMLDIR:PATH=%{_libdir}/qt6/qml -DKDE_INSTALL_PLUGINDIR:PATH=%{_libdir}/qt6/plugins
%cmake_build

%install
%cmake_install

%files
%{_datadir}/icons/hicolor/*/apps/io.github.phobosk.Windows2Tray.png
%{_datadir}/icons/hicolor/*/apps/io.github.phobosk.Windows2Tray-monochrome-light.png
%{_datadir}/icons/hicolor/*/apps/io.github.phobosk.Windows2Tray-monochrome-dark.png
%{_datadir}/applications/io.github.phobosk.Windows2Tray.desktop
%license LICENSE
%doc README.md CONTRIBUTING.md
%{_datadir}/doc/HTML/en/kwin-windows2tray/
%{_datadir}/doc/HTML/bg/kwin-windows2tray/
%{_datadir}/kwin-windows2tray/translations/
%{_datadir}/kwin/scripts/windows2tray/
%{_libdir}/qt6/qml/io/github/phobosk/windows2tray/
%{_libdir}/qt6/plugins/kwin/effects/configs/kcm_windows2tray.so

%changelog
* Tue Nov 17 2026 PhobosK <phobosk@fastmail.fm> - 4.0.0-0.phobosk
- Rename to KWin Windows2Tray with new script and package IDs, a launcher
  and automatic migration when no Windows2Tray configuration exists.
- Improve window and tray lifecycle handling, rule recovery and safe
  session shutdown. Preserve saved settings for unavailable features.
- Add recoverable manual installs and verify release source and payloads.
- Rewrite the README, KHelpCenter handbook and contributor guide.

* Sun Nov 15 2026 PhobosK <PhobosK@users.noreply.github.com> - 3.1.0-1
- Restore tray Quit and safe logout handling with a matching KWin adapter.
- Improve process checks, cleanup and runtime diagnostics.

* Sun Nov 15 2026 PhobosK <PhobosK@users.noreply.github.com> - 3.0.0-1
- Improve tray reliability, rule editing, startup performance and diagnostics.
- Add native tray conflict handling and Bulgarian interface and help.
- Allow GitHub release-asset redirects for online package preparation.

* Sat Nov 14 2026 PhobosK
- Release 2.4.2: simplify rule help and prevent accidental Match changes.
- Improve tray option ordering and handbook presentation.
* Sat Nov 14 2026 PhobosK
- Release 2.4.1: prepare a fresh tag for package builds.
* Sat Nov 14 2026 PhobosK
- Release 2.4.0: improve launcher icons, window rules and KDE help.
- Add icon overrides, global startup and safer window detection.
* Thu Nov 12 2026 PhobosK
- Release 2.3.0: bind package builds to the immutable workflow commit.
- Run existing-tag builds in their tag context.
* Wed Nov 11 2026 PhobosK
- Release 2.2.0: disable shared cache access in release jobs.
* Sun Nov 08 2026 PhobosK
- Release 2.1.0: add Gentoo and Arch Linux packaging and release targets.
* Sat Nov 07 2026 PhobosK
- Release 2.0.0: add native window picking for automatic tray rules.
- Add a separate tray action, unassigned shortcut, existing-rule choices,
  optional suggestions and post-creation review.
* Tue Nov 03 2026 PhobosK
- Release 1.0.0 with reliability, compatibility and packaging fixes.
* Mon Nov 02 2026 PhobosK
- Release 0.6.2: harden tray restoration and reduce compositor event overhead.
- Resolve rule application icons and persist sorting immediately.
* Sun Nov 01 2026 PhobosK
- Release 0.6.1: fix startup hiding, configuration stacking and rule sorting.
* Sun Nov 01 2026 PhobosK
- Update to release 0.6.0.
* Sun Nov 01 2026 PhobosK
- Simplify fork-only tagged release and commit builds.
* Sat Oct 24 2026 PhobosK
- Support release tags and pinned commits from the fork or upstream.
