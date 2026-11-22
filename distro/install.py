#!/usr/bin/env python3
"""Build unprivileged, validate a staged tree, then install only its checked files."""

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

# Do not create bytecode files beside the repository's helper modules.
sys.dont_write_bytecode = True
import source
from manual_install import ManualInstall, check_directories


def warn_legacy_installations(prefix):
    """Inspect metadata only; never uninstall, disable or execute an old installation."""
    roots = [prefix / "share", Path(os.environ.get("XDG_DATA_HOME", str(Path.home() / ".local/share")))]
    roots += [Path(item) for item in os.environ.get("XDG_DATA_DIRS", "/usr/local/share:/usr/share").split(":") if item]
    seen = set()
    for root in roots:
        path = root / "kwin/scripts/com.github.luisbocanegra.minimize2tray/metadata.json"
        if not path.exists() or path in seen:
            continue
        seen.add(path)
        kind = "unidentified"
        try:
            if path.is_file() and not path.is_symlink():
                with path.open("rb") as stream:
                    contents = stream.read(65537)
                plugin = json.loads(contents)["KPlugin"] if len(contents) <= 65536 else None
                if isinstance(plugin, dict) and plugin.get("Id") == "com.github.luisbocanegra.minimize2tray":
                    website = plugin.get("Website")
                    website = website.rstrip("/") if isinstance(website, str) else ""
                    if website in {"https://github.com/PhobosK/kwin-minimize2tray",
                                   "https://github.com/PhobosK/kwin-windows2tray"}:
                        kind = "PhobosK fork"
                    elif website == "https://github.com/luisbocanegra/kwin-minimize2tray":
                        kind = "original upstream"
        except (OSError, ValueError, KeyError, TypeError):
            pass  # The warning explicitly marks unreadable metadata as unidentified.
        print(f"Warning: {kind} Minimize2Tray installation found at {path.parent}. "
              "It will not be removed. Running both scripts can cause conflicting shortcuts or duplicate tray icons. "
              "Windows2Tray can retire a verified old PhobosK script; upstream and unidentified installations remain unchanged.",
              file=sys.stderr)


# Relative to the selected prefix, shared by staged validation and ownership recovery.
SCRIPT = Path("share/kwin/scripts") / source.SCRIPT_ID
DATA_FILES = {
    *(f"share/doc/HTML/{lang}/kwin-windows2tray/{name}"
      for lang in ("en", "bg") for name in ("index.docbook", "index.cache.bz2")),
    "share/kwin-windows2tray/translations/windows2tray_bg.qm",
    "share/applications/io.github.phobosk.Windows2Tray.desktop",
    *("share/" + path for path in source.application_icon_paths()),
}
QML = re.compile(r"lib(?:64)?/(?:[^/]+/){0,2}qml/io/github/phobosk/windows2tray/(?P<member>.+)")
KCM = re.compile(r"lib(?:64)?/(?:[^/]+/){0,2}plugins/kwin/effects/configs/kcm_windows2tray\.so")


def allowed_file(name, kcm=True):
    path = Path(name)
    if path.is_absolute() or path.as_posix() != name or ".." in path.parts or any(ord(c) < 32 for c in name):
        return False
    return bool(name.startswith(SCRIPT.as_posix() + "/") or name in DATA_FILES or QML.fullmatch(name)
                or kcm and KCM.fullmatch(name))


def staged_files(stage, prefix, data, root):
    script = prefix / SCRIPT
    files = []
    for path in sorted(stage.rglob("*")):
        source.require(not path.is_symlink(), f"Staged symlinks are not supported: {path}")
        if path.is_dir():
            continue
        source.require(path.is_file() and path.stat().st_nlink == 1, "Staged output contains a special file or hard link.")
        destination = Path("/") / path.relative_to(stage)
        source.require(destination.is_relative_to(prefix), f"Staged path escapes the prefix: {destination}")
        relative = destination.relative_to(prefix).as_posix()
        source.require(allowed_file(relative, data["capabilities"]["kcm"]), f"Unexpected staged file: {destination}")
        files.append((path, destination))
    installed = {dest.relative_to(prefix).as_posix() for _, dest in files}
    required = DATA_FILES.union((SCRIPT / name.removeprefix("package/")).as_posix()
                                for name in source.script_resources(root))
    missing = sorted(required - installed)
    source.require(not missing, f"Incomplete staged installation, missing: {', '.join(missing)}")
    plugins = [Path(name) for name in installed
               if (match := QML.fullmatch(name)) and match["member"] == "libtrayiconplugin.so"]
    source.require(len(plugins) == 1, "The staged tray plugin is missing or duplicated.")
    qmldir = plugins[0].with_name("qmldir")
    source.require(qmldir.as_posix() in installed, f"Missing staged QML module descriptor: {qmldir}")
    source.require(not data["capabilities"]["kcm"] or sum(bool(KCM.fullmatch(name)) for name in installed) == 1,
                   "The staged KCM is missing or duplicated.")
    installed_script = stage / script.relative_to("/")
    metadata = json.loads((installed_script / "metadata.json").read_text())
    source.require(metadata["KPlugin"]["Id"] == source.SCRIPT_ID and metadata["KPlugin"]["Version"] == data["version"],
                   "Staged metadata has an unexpected identity/version.")
    provenance = installed_script / "source.json"
    source.write_new(provenance, (json.dumps(data, indent=2, sort_keys=True) + "\n").encode())
    files.append((provenance, script / "source.json"))
    return files


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("system", "user"))
    source.source_arguments(parser)
    parser.add_argument("--prefix", type=Path, help="absolute installation prefix (default: /usr or ~/.local)")
    action = parser.add_mutually_exclusive_group()
    action.add_argument("--uninstall", action="store_true", help="remove the files owned by this manual installation")
    action.add_argument("--destdir", type=Path, help="write a staged installation to a NEW directory; do not install or use sudo")
    parser.add_argument("--jobs", type=int, default=min(os.cpu_count() or 1, 8))
    parser.add_argument("--cmake-arg", action="append", default=[], help="additional -D option; use --cmake-arg=-DNAME=VALUE")
    args = parser.parse_args()
    source.require(os.geteuid() != 0, "Run the installer as a regular user; only system installation operations use sudo.")
    source.require(args.jobs > 0 and args.jobs <= 1024, "--jobs must be between 1 and 1024.")
    source.require(not args.archive or args.lock, "--archive requires --lock.")
    prefix = args.prefix or (Path("/usr") if args.mode == "system" else Path.home().resolve() / ".local")
    source.require(prefix.anchor == "/" and len(prefix.parts) > 1 and ".." not in prefix.parts, "Use an absolute, non-root prefix without '..'.")
    if args.destdir:
        target = args.destdir.absolute()
        source.require(".." not in target.parts, "--destdir must not contain '..'.")
        check_directories(target.parent, os.geteuid())
        source.require(not target.exists() and not target.is_symlink(), "--destdir must name a new directory.")
    for option in args.cmake_arg:
        source.require(option.startswith("-D") and "=" in option, "--cmake-arg accepts only -DNAME=VALUE options.")
        key = option[2:].split("=", 1)[0].split(":", 1)[0]
        source.require(key not in {"CMAKE_INSTALL_PREFIX", "WINDOWS2TRAY_VERSION", "BUILD_PLUGIN", "INSTALL_SCRIPT",
                                   "PACKAGE_SCRIPT", "PACKAGE_PLASMOID"} and not key.startswith("KDE_INSTALL_"),
                       f"{key} is controlled by the installer/source lock.")
    if not args.destdir:
        installer = ManualInstall(prefix, args.mode == "system", allowed_file)
        if args.uninstall:
            if installer.uninstall():
                print(f"Removed the manual Windows2Tray installation from {prefix}.")
            else:
                print(f"No manual installation receipt at {installer.receipt}. Existing files were left in place.")
            return
        installer.recover_before_build()
        warn_legacy_installations(prefix)
    with tempfile.TemporaryDirectory(prefix="windows2tray-install-", dir="/tmp") as directory:
        work = Path(directory)
        root, data, _ = source.prepare(args, work)
        print(f"Source: {data['owner']}/kwin-windows2tray; {data['tag'] or data['mode']}; "
              f"revision {data['revision'] or data['source_id']}; version {data['version']}", flush=True)
        build, stage = work / "build", work / "stage"
        options = [f"-DCMAKE_INSTALL_PREFIX={prefix}", "-DBUILD_PLUGIN=ON", "-DINSTALL_SCRIPT=ON",
                   "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_EXPORT_COMPILE_COMMANDS=OFF", "-DPACKAGE_SCRIPT=OFF", "-DKDE_INSTALL_DATADIR=share"]
        if data["capabilities"]["version_option"]:
            options.append(f"-DWINDOWS2TRAY_VERSION={data['version']}")
        if args.mode == "user":
            options += ["-DKDE_INSTALL_LIBDIR=lib", "-DKDE_INSTALL_QMLDIR=lib/qml", "-DKDE_INSTALL_PLUGINDIR=lib/plugins"]
        subprocess.run(["cmake", "-S", str(root), "-B", str(build), *options, *args.cmake_arg], check=True)
        subprocess.run(["cmake", "--build", str(build), "--parallel", str(args.jobs)], check=True)
        environment = dict(os.environ, DESTDIR=str(stage), CMAKE_INSTALL_MODE="COPY")
        subprocess.run(["cmake", "--install", str(build)], env=environment, check=True)
        files = staged_files(stage, prefix, data, root)
        if args.destdir:
            target = args.destdir.absolute()
            source.require(not target.exists() and not target.is_symlink(), "--destdir must name a new directory.")
            check_directories(target.parent, os.geteuid(), lambda path: path.mkdir(mode=0o755, exist_ok=True))
            target.mkdir(mode=0o700)
            try:
                for path, destination in files:
                    output = target / destination.relative_to("/")
                    output.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(path, output)
                    output.chmod(0o755 if path.stat().st_mode & 0o111 else 0o644)
            except BaseException:
                shutil.rmtree(target)
                raise
            print(f"Staged installation: {target}; no system/user files were installed.")
        else:
            installer.update(files)
            print(f"Installed version {data['version']} to {prefix}. Start a new Plasma session before live checks.")
        if args.mode == "user" or args.prefix:
            qml_root = next(destination.parents[4] for _, destination in files
                            if destination.name == "libtrayiconplugin.so")
            print(f"QML_IMPORT_PATH must include {qml_root}.")
            plugin_root = next((destination.parents[3] for _, destination in files
                                if destination.name == "kcm_windows2tray.so"), None)
            if plugin_root:
                print(f"QT_PLUGIN_PATH must include {plugin_root}.")
            print(f"The data search path must include {prefix}/share (XDG_DATA_HOME or XDG_DATA_DIRS).")


if __name__ == "__main__":
    try:
        main()
    except (source.SourceError, OSError, ValueError, KeyError, TypeError, source.tarfile.TarError, subprocess.CalledProcessError) as error:
        sys.exit(f"windows2tray install: {error}")
