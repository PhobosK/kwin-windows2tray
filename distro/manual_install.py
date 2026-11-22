"""Ownership and recovery for manual installations of validated Windows2Tray files.

installed.json describes the last committed payload. Each private transaction saves
the affected names and their original presence in pending.json, then prepares sibling
copies and hard links to the originals. While prepared.json exists, recovery can undo
publication. Renaming it to installed.json commits the new payload.
"""

import fcntl
import hashlib
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import uuid
from contextlib import contextmanager
from pathlib import Path

from source import SourceError, require


def sync_directory(path):
    fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def check_directories(path, owner, create=None):
    """A privileged file operation must never traverse a user-writable ancestor."""
    for directory in (*reversed(path.parents), path):
        try:
            info = directory.lstat()
        except FileNotFoundError:
            if create is None:
                break
            create(directory)
            sync_directory(directory.parent)
            info = directory.lstat()
        trusted = info.st_uid in (0, owner)
        # A regular user's private prefix may be below the sticky /tmp directory.
        sticky = owner != 0 and directory in (Path("/tmp"), Path("/var/tmp")) and info.st_mode & stat.S_ISVTX
        require(stat.S_ISDIR(info.st_mode) and ((trusted and not info.st_mode & 0o022) or sticky),
                f"Unsafe installation directory (type, owner or write permissions): {directory}")


def regular_file(path, owner, *, linked=False):
    try:
        info = path.lstat()
    except FileNotFoundError:
        return None
    require(stat.S_ISREG(info.st_mode) and info.st_uid == owner and (linked or info.st_nlink == 1),
            f"Expected a regular installer-owned file: {path}")
    return info


def read_file(path):
    return open(path, "rb", opener=lambda name, flags: os.open(name, flags | os.O_NOFOLLOW | os.O_NONBLOCK))


def fingerprint(path, owner, *, linked=False):
    info = regular_file(path, owner, linked=linked)
    if info is None:
        return None
    with read_file(path) as stream:
        require(os.path.samestat(info, os.fstat(stream.fileno())), f"File changed while opening: {path}")
        checksum = hashlib.file_digest(stream, "sha256").hexdigest()
    return {"sha256": checksum, "mode": stat.S_IMODE(info.st_mode), "inode": info.st_ino, "gid": info.st_gid}


class ManualInstall:
    """Keep the prefix locked from recovery through receipt publication and cleanup."""

    def __init__(self, prefix, system, allowed):
        self.prefix = prefix
        self.owner = 0 if system else os.geteuid()
        self.sudo = ["/usr/bin/sudo", "--"] if system else []
        self.allowed = allowed
        self.state = prefix / "share/kwin-windows2tray/manual-install"
        self.receipt = self.state / "installed.json"
        self.lock_fd = None

    def transaction_paths(self, directory):
        self.transaction = directory
        self.pending = directory / "pending.json"
        self.prepared = directory / "prepared.json"
        self.draft = directory / "record.tmp"

    def run(self, command, *args, **kwargs):
        # Only system utilities perform privileged mutations. Staged bytes are opened unprivileged.
        program = shutil.which(command, path="/usr/bin:/bin")
        require(program, f"Missing system installation utility: {command}")
        argv = [*self.sudo, program, *args]
        lock = () if self.lock_fd is None else (self.lock_fd,)
        if self.sudo and lock:
            # sudo closes extra file descriptors. An unprivileged shell waits with the lock
            # open if the Python driver dies mid-command. Arguments are passed verbatim.
            argv = ["/bin/sh", "-c", '"$@"; exit $?', "windows2tray-install", *argv]
        subprocess.run(argv, check=True, pass_fds=lock, **kwargs)

    def make_directory(self, directory):
        self.run("mkdir", "-p", "-m", "0755", "--", directory)

    def read_record(self, path):
        info = regular_file(path, self.owner)
        if info is None:
            return None
        require(not info.st_mode & 0o022, f"Installation record is writable by other users: {path}")
        with read_file(path) as stream:
            require(os.path.samestat(info, os.fstat(stream.fileno())), f"Installation record changed: {path}")
            contents = stream.read(4 * 1024 * 1024 + 1)
        require(len(contents) <= 4 * 1024 * 1024, f"Installation record is too large: {path}")
        try:
            record = json.loads(contents)
        except (ValueError, RecursionError) as error:
            raise SourceError(f"Unreadable installation record {path}: {error}") from error
        require(isinstance(record, dict) and type(record.get("format")) is int and record["format"] == 1 and isinstance(record.get("files"), dict),
                f"Invalid installation record: {path}")
        for name, entry in record["files"].items():
            require(self.allowed(name), f"Unexpected path in {path}: {name!r}")
            if path.name == "pending.json":
                require(type(entry) is bool, f"Invalid rollback entry in {path}: {name}")
            else:
                require(isinstance(entry, dict) and set(entry) == {"sha256", "mode", "inode", "gid"}
                        and isinstance(entry["sha256"], str) and re.fullmatch(r"[0-9a-f]{64}", entry["sha256"])
                        and type(entry["mode"]) is int and entry["mode"] in (0o644, 0o755)
                        and type(entry["inode"]) is int and entry["inode"] > 0
                        and type(entry["gid"]) is int and entry["gid"] >= 0,
                        f"Invalid file fingerprint in {path}: {name}")
        return record["files"]

    def save_record(self, path, files):
        record = json.dumps({"format": 1, "files": files}, sort_keys=True, indent=2).encode() + b"\n"
        require(len(record) <= 4 * 1024 * 1024, f"Installation record is too large: {path}")
        self.run("install", "-T", "-m", "0644", "--", "/dev/stdin", self.draft, input=record)
        with read_file(self.draft) as stream:
            os.fsync(stream.fileno())
        self.run("mv", "-T", "--", self.draft, path)
        sync_directory(self.transaction)

    def remove(self, path):
        if regular_file(path, self.owner, linked=True) is not None:
            self.run("rm", "--", path)

    def entries(self, changes):
        # Keep rollback links on the same filesystem as each destination.
        for number, (name, existed) in enumerate(sorted(changes.items())):
            path = self.prefix / name
            stem = f".windows2tray-{self.transaction.name}-{number}"
            yield name, existed, path, path.with_name(stem + ".old"), path.with_name(stem + ".new")

    def restore(self, path, backup, before, after):
        if before is None:
            # Do not open a foreign file that appeared where we intended an exclusive creation.
            try:
                info = path.lstat()
            except FileNotFoundError:
                return
            if not after or not stat.S_ISREG(info.st_mode) or info.st_uid != self.owner or info.st_ino != after["inode"]:
                return
        current = fingerprint(path, self.owner, linked=True)
        if current == before:
            return
        if current is not None and current != after:
            # A late arrival was never ours. An edit to the original inode belongs to its owner.
            if before is None or (backup.is_file() and os.path.samefile(path, backup)):
                return
            raise SourceError(f"File changed during interruption: {path}. Move it aside and rerun to restore {backup}.")
        if before is None:
            self.remove(path)
        else:
            require(fingerprint(backup, self.owner, linked=True) == before, f"Cannot restore the recorded original: {backup}")
            self.run("mv", "-T", "--", backup, path)

    def recover(self, installed):
        # Make a possible receipt rename durable before discarding rollback links.
        sync_directory(self.state)
        sync_directory(self.transaction)
        changes = self.read_record(self.pending)
        prepared = self.read_record(self.prepared)
        require(prepared is None or changes is not None, f"Missing transaction for {self.prepared}")
        if changes is not None:
            directories = set()
            for name, existed, path, backup, _ in self.entries(changes):
                check_directories(path.parent, self.owner)
                if path.parent.is_dir():
                    directories.add(path.parent)
                if prepared is not None:
                    require(not existed or name in installed, f"Missing previous ownership for {path}")
                    self.restore(path, backup, installed.get(name) if existed else None, prepared.get(name))
            if prepared is not None:
                for directory in directories:
                    sync_directory(directory)
                self.remove(self.prepared)
                sync_directory(self.transaction)
            for _, _, _, backup, candidate in self.entries(changes):
                self.remove(backup)
                self.remove(candidate)
            for directory in directories:
                sync_directory(directory)
            self.remove(self.pending)
            sync_directory(self.transaction)
        self.remove(self.draft)
        self.run("rmdir", "--", self.transaction)
        sync_directory(self.state)

    @contextmanager
    def lock(self):
        check_directories(self.prefix, self.owner, self.make_directory)
        fd = os.open(self.prefix, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
        try:
            try:
                fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError as error:
                raise SourceError(f"Installation prefix is busy: {self.prefix}. Retry when the other installer finishes.") from error
            self.lock_fd = fd
            yield
        finally:
            self.lock_fd = None
            os.close(fd)

    def load_installed(self):
        check_directories(self.state, self.owner)
        installed = self.read_record(self.receipt) or {}
        if self.state.exists():
            transactions = [p for p in self.state.iterdir() if re.fullmatch(r"txn-[0-9a-f]{32}", p.name)]
            require(len(transactions) <= 1, f"Ambiguous manual installer transactions: {self.state}")
            if transactions:
                check_directories(transactions[0], self.owner)
                self.transaction_paths(transactions[0])
                self.recover(installed)
                print(f"Recovered interrupted installation at {self.prefix}.", file=sys.stderr)
        # A completed uninstall can be interrupted just before its empty receipt is removed.
        if not installed and self.receipt.exists():
            self.remove(self.receipt)
            sync_directory(self.state)
        return installed

    def recover_before_build(self):
        check_directories(self.state, self.owner)
        if self.state.is_dir():
            with self.lock():
                self.load_installed()

    def uninstall(self):
        check_directories(self.state, self.owner)
        if not self.state.is_dir():
            return False
        with self.lock():
            installed = self.load_installed()
            if not self.receipt.exists():
                return False
            self.update_locked([], installed)
            self.remove(self.receipt)
            sync_directory(self.state)
            return True

    def update(self, files):
        with self.lock():
            self.update_locked(files, self.load_installed())

    def update_locked(self, files, installed):
        sources = {dest.relative_to(self.prefix).as_posix(): path for path, dest in files}
        wanted, changes = self.plan(sources, installed)
        if wanted == installed:
            return
        check_directories(self.state, self.owner, self.make_directory)
        self.transaction_paths(self.state / f"txn-{uuid.uuid4().hex}")
        self.run("mkdir", "-m", "0755", "--", self.transaction)
        try:
            sync_directory(self.state)
            for _, _, _, backup, candidate in self.entries(changes):
                require(not os.path.lexists(backup) and not os.path.lexists(candidate),
                        f"Temporary path already exists: {backup.parent}")
            self.save_record(self.pending, changes)
            self.prepare(changes, installed, sources, wanted)
            self.publish(changes, installed, wanted)
        finally:
            self.recover(installed)

    def plan(self, sources, installed):
        wanted, changes, conflicts = {}, {}, []
        # An older unreceipted helper can be present even when this build omitted it.
        optional = {str(Path(name).with_name(helper)) for name in sources if Path(name).name == "libtrayiconplugin.so"
                    for helper in ("sessionprocess.so", "windows2tray-tray-recovery")}
        for name in sorted(installed.keys() | sources.keys() | optional):
            require(self.allowed(name), f"Unexpected manual installation path: {name!r}")
            dest = self.prefix / name
            check_directories(dest.parent, self.owner)
            existed = os.path.lexists(dest)
            if existed and name not in installed:
                conflicts.append(f"no ownership record: {dest}")
                continue
            if existed and fingerprint(dest, self.owner) != installed[name]:
                conflicts.append(f"changed since installation: {dest}")
                continue
            if name in sources:
                path = sources[name]
                with read_file(path) as stream:
                    digest = hashlib.file_digest(stream, "sha256").hexdigest()
                mode = 0o755 if path.stat().st_mode & 0o111 else 0o644
                wanted[name] = {"sha256": digest, "mode": mode}
                if existed and all(installed[name][k] == v for k, v in wanted[name].items()):
                    wanted[name] = installed[name]
                    continue
            if existed or name in sources:
                changes[name] = existed
        require(not conflicts, "Installation stopped. Review these files or use a separate prefix:\n" + "\n".join(conflicts))
        return wanted, changes

    def prepare(self, changes, installed, sources, wanted):
        for name, existed, path, backup, candidate in self.entries(changes):
            check_directories(path.parent, self.owner, self.make_directory)
            if existed:
                self.run("ln", "-T", "--", path, backup)
                require(fingerprint(backup, self.owner, linked=True) == installed[name], f"Original changed: {path}")
            if name in sources:
                with read_file(sources[name]) as stream:
                    self.run("install", "-T", "-m", format(wanted[name]["mode"], "o"), "--", "/dev/stdin", candidate, stdin=stream)
                with read_file(candidate) as stream:
                    os.fsync(stream.fileno())
                created = fingerprint(candidate, self.owner)
                require(created and all(created[k] == v for k, v in wanted[name].items()), f"Staged copy differs: {candidate}")
                wanted[name] = created
        directories = {path.parent for _, _, path, _, _ in self.entries(changes)}
        for directory in directories:
            sync_directory(directory)
        self.save_record(self.prepared, wanted)

    def publish(self, changes, installed, wanted):
        for name, existed, path, _, candidate in self.entries(changes):
            if existed:
                require(fingerprint(path, self.owner, linked=True) == installed[name], f"Original changed: {path}")
                if name in wanted:
                    self.run("mv", "-T", "--", candidate, path)
                else:
                    self.remove(path)
            else:
                self.run("ln", "-T", "--", candidate, path)  # Refuse a late collision.
        for directory in {path.parent for _, _, path, _, _ in self.entries(changes)}:
            sync_directory(directory)
        # After this atomic rename recovery only has temporary files to clean up.
        self.run("mv", "-T", "--", self.prepared, self.receipt)
        sync_directory(self.state)
