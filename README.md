<p align="center">
  <img src="screenshots/github-social-preview-1280x640.png" alt="Windows moving into the KDE Plasma system tray" width="840">
</p>

<h1 align="center">KWin Windows2Tray</h1>

<p align="center"><strong>Your windows. Your rules. Powered by KWin.</strong></p>

<p align="center">
  <a href="https://github.com/PhobosK/kwin-windows2tray/releases"><img src="https://img.shields.io/badge/Releases-0969DA?style=flat-square&amp;logo=github&amp;logoColor=white" alt="GitHub releases"></a>
  <a href="#installation"><img src="https://img.shields.io/badge/Install%20guide-334155?style=flat-square" alt="Installation guide"></a>
  <a href="https://github.com/PhobosK/kwin-windows2tray/issues"><img src="https://img.shields.io/badge/Issues-334155?style=flat-square" alt="Issue tracker"></a>
</p>

Give an application window its own system tray icon in KDE Plasma. With KWin Windows2Tray, you can hide a window to free up taskbar space and bring it back from the tray while the application keeps running, even if it has no tray feature of its own. Start with a shortcut for one window, or set up rules for the windows you use every day.

![Plasma system tray with the Show/Hide, Unpin, Add tray rule, Configure, About and Quit actions](screenshots/preview.png)

## What you can do

- Pin and hide individual windows, then restore them on their assigned desktop and activity.
- Match windows by application, class, role or title. Preview the matches and apply rule changes without restarting Plasma.
- Choose independent startup and minimize actions. Assign the close-to-tray shortcut to hide matching windows with a keystroke.
- Choose tray icons and show counters, progress and attention when an application provides them. Export your rules and options to back them up or move them to another machine.

## Compatibility

KWin Windows2Tray is built for KDE Plasma 6. Wayland is the development target. XWayland windows use the X11 window path inside a Wayland session. A full Plasma X11 session remains unverified for this fork. Some Chromium and Electron apps hide more reliably when run as native Wayland clients.

The KWin script and its native Qt tray plugin work together. With the optional KWin adapter, tray **Quit** can ask a native Wayland window to close when KDE has blocked closing. The adapter also supports opt-in process termination at logout. The adapter requires a build for your exact KWin version and Linux 6.13 or newer for logout. The optional tray input recovery helper addresses a specific XEmbed problem on Wayland. See the handbook for availability and limits.

## Installation

### Install a release package

On the [Releases page](https://github.com/PhobosK/kwin-windows2tray/releases), look for `kwin6-script-windows2tray` built for your distribution, release and architecture. Run the matching command from your download directory. Replace the full placeholder filename with the name of the file you downloaded.

- **openSUSE Tumbleweed** — `sudo zypper install ./PACKAGE.rpm`
- **Debian 13** or **Ubuntu 26.04 LTS** — `sudo apt install ./PACKAGE.deb`. Use the DEB for your release. On Ubuntu, enable Universe if needed for dependencies.
- **Arch Linux** — `sudo pacman -U ./PACKAGE.pkg.tar.zst` for an available binary. Release builds can also include Arch build recipes.
- **Gentoo** — Use the release overlay and install `kde-misc/kwin6-script-windows2tray`. See the [packaging guide](CONTRIBUTING.md#prepare-distribution-packages).

Package managers need administrator privileges to install system packages. If there is no matching release package, build from source.

### Build and install from source

Install the [build prerequisites](CONTRIBUTING.md#build-prerequisites) for your distribution, then run these commands as your normal user.

```sh
git clone https://github.com/PhobosK/kwin-windows2tray.git
cd kwin-windows2tray
./install.sh
```

The installer builds the latest stable release and uses `sudo` for operations on the system installation under `/usr`. Use `./install.sh --local` to build the checkout, including before the first stable release is available. For a user-only or immutable-system install, use [the user installer and session setup](CONTRIBUTING.md#install-for-one-user).

### Upgrading from Minimize2Tray

Windows2Tray copies the old configuration when it first starts or opens its settings and has no configuration of its own. Keep an export from your old version if you may need to go back. Disable **Minimize2Tray** in **KWin Scripts** if it is still running. Check who supplied the old package before removing it. See the handbook’s migration chapter and the [manual source upgrade instructions](CONTRIBUTING.md#manual-source-upgrades).

## Quick start

1. After installation, log out and back in so KWin loads the plugin. In **System Settings → Window Management → KWin Scripts**, enable **KWin Windows2Tray** and select **Apply**.
2. Focus an ordinary application window and press **Meta+Ctrl+Page Down**. Click its new tray icon to bring the window back.
3. For a window you want to handle automatically, right-click a managed icon and choose **Add tray rule…**. Pick the target window. A new rule is saved immediately and hides the window. Choose **Review rule…** to adjust it.

Open **Configure…** from a tray icon, use the settings button in **KWin Scripts**, or launch **KWin Windows2Tray** from the application menu.

![Windows2Tray configuration workflow showing the window rules list, rule editor, tray and badge settings, and advanced options](screenshots/config-workflow.png)

Choose **Help** in settings to open the KHelpCenter handbook. It covers rule examples, shortcuts, backups and troubleshooting.

For build options, staging, packaging and translations, see [Contributing](CONTRIBUTING.md). Report problems in [Windows2Tray issues](https://github.com/PhobosK/kwin-windows2tray/issues).

## Credits and license

[PhobosK](https://github.com/PhobosK) maintains KWin Windows2Tray. The project grew out of [KWin Minimize2Tray by Luis Bocanegra](https://github.com/luisbocanegra/kwin-minimize2tray) and was inspired by [KDocker](https://github.com/user-none/KDocker). The Unity LauncherAPI integration draws on [Plasma’s smart launchers](https://github.com/KDE/plasma-desktop/tree/e3ba92b113d8a4e2d47a589835e9d867059dc2b9/applets/taskmanager/plugin/smartlaunchers).

Windows2Tray is licensed under the [GNU GPL version 3](LICENSE). PhobosK reviews AI-assisted work and takes responsibility for published releases. For packaged copies of this README, the screenshots and disclosure are available on the [project page](https://github.com/PhobosK/kwin-windows2tray). [AI-assisted development disclosure](AI_DISCLOSURE.md)

You can support Luis Bocanegra and his original work through [GitHub Sponsors](https://github.com/sponsors/luisbocanegra), [Ko-fi](https://ko-fi.com/luisbocanegra), [Buy Me a Coffee](https://www.buymeacoffee.com/luisbocanegra), [PayPal](https://www.paypal.com/donate/?hosted_button_id=Y5TMH3Z4YZRDA) or [Patreon](https://patreon.com/luisbocanegra). [Other projects by Luis Bocanegra](https://github.com/luisbocanegra?tab=repositories&q=&type=source&language=&sort=stargazers)
