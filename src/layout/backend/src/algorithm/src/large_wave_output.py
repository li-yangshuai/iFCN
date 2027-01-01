"""Publish a Large layout and its report together, including after a failed run."""

from __future__ import annotations

from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import warnings

if os.name == "nt":
    import msvcrt
else:
    import fcntl


_OWNER = ".ifcn-publication-v1"


def result_basename(source: Path) -> str:
    """Keep ordinary .v names compatible and distinguish top.sv from top.sv.v."""
    # Keep in sync with the desktop's VerilogHandler.
    if source.suffix == ".v" and not source.stem.lower().endswith((".v", ".sv")):
        return source.stem
    return source.name


def file_sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def _retain_for_loader(layout: Path, summary: Path, gui_work: Path):
    # Another writer can publish before the window receives its completion
    # signal. Pin this pair in the run directory until the loader finishes.
    result = gui_work / "result"
    result.mkdir()
    shutil.copyfile(summary, result / "summary.json")
    snapshot = result / "layout.ifcn"
    # Windows readers may block renaming any link to the same file.
    if os.name != "nt":
        try:
            os.link(layout, snapshot)
            return
        except OSError:
            pass  # Some removable and network filesystems lack hard links.
    shutil.copyfile(layout, snapshot)


@contextmanager
def _locked(layout: Path):
    # Each objective has a separate lock. Closing the descriptor releases
    # the lock even on process death. Keep the empty file so that waiters
    # and new writers always lock the same inode.
    with layout.with_name(f".{layout.stem}.lock").open("a+b") as lock:
        if os.name == "nt":
            lock.seek(0)
            msvcrt.locking(lock.fileno(), msvcrt.LK_LOCK, 1)
        else:
            fcntl.flock(lock, fcntl.LOCK_EX)
        yield


def _journal(layout: Path) -> Path:
    return layout.with_name(f".{layout.stem}.txn")


def _recover(layout: Path, report: Path):
    """Undo an incomplete replacement or finish clearing committed backups."""
    journal = _journal(layout)
    if not journal.exists():
        return
    if journal.is_symlink() or not journal.is_dir():
        raise OSError(f"Cannot recover layout transaction at {journal}")

    # Publication moves the incoming report last. Its presence in the
    # journal means the old pair must be restored. Each undo can itself
    # be interrupted and retried, including on a first run with no backup.
    pending = journal / report.name
    incoming = journal / layout.name
    old_layout = journal / "old.ifcn"
    old_report = journal / "old.json"
    owner = journal / _OWNER
    # A name collision with an unrelated directory must never trigger a
    # rollback. An empty journal can remain if cleanup stopped at rmdir.
    if not owner.is_file():
        if any(journal.iterdir()):
            raise OSError(f"Unrecognized layout transaction at {journal}")
        journal.rmdir()
        return
    if pending.exists():
        if not incoming.exists() and layout.exists():
            os.replace(layout, incoming)
        for old, target in ((old_layout, layout), (old_report, report)):
            if old.exists():
                os.replace(old, target)
        pending.unlink()
    for path in (old_layout, old_report, incoming):
        path.unlink(missing_ok=True)
    owner.unlink()
    journal.rmdir()


def recover_interrupted(layout: Path, report: Path):
    # Recover before parsing a new input, even when that input turns out
    # to be invalid. A live writer may finish while we wait for its lock.
    if _journal(layout).exists():
        with _locked(layout):
            _recover(layout, report)


def _check_source(layout: Path, report: Path, source: Path):
    # Legacy releases used the same target for top.v and top.sv. Also,
    # two CLI inputs in separate directories can have identical filenames.
    if not layout.exists() and not report.exists():
        return
    try:
        saved = json.loads(report.read_text(encoding="utf-8"))
    except (FileNotFoundError, ValueError):
        saved = None
    name = saved.get("benchmark") if isinstance(saved, dict) else None
    previous = Path(name) if isinstance(name, str) else None
    if previous is not None and previous.is_absolute():
        if previous == source.absolute() or (previous.is_file() and previous.samefile(source)):
            return
        reason = f"{layout} already contains results for {previous}."
    else:
        reason = f"Cannot verify the source of {layout} because {report.name} is missing or invalid."
    raise ValueError(f"{reason} Move the existing result files to a separate folder first "
                     "or choose a different --output-dir.")


def publish(staged: Path, summary: Path, output: Path, gui_work: Path | None = None,
            *, source: Path | None = None, source_sha256: str | None = None):
    """Preserve the previous pair on failure and serialize same-target writers."""
    layout, report = output / staged.name, output / summary.name
    journal = _journal(layout)
    if gui_work is not None:
        _retain_for_loader(staged, summary, gui_work)
    # Move the prepared pair into the journal in one rename. The journal
    # stays outside the run's scratch directory so cancellation cannot erase
    # the only copy of an old result.
    ready = staged.parent / "publish"
    ready.mkdir()
    (ready / _OWNER).touch()
    staged.replace(ready / layout.name)
    summary.replace(ready / report.name)
    with _locked(layout):
        if gui_work is not None:
            # WaveProcess::cancel competes for this same directory. If we
            # win the close handler lets the short publication finish.
            (gui_work / ".publishing").mkdir()
        _recover(layout, report)
        for target in (layout, report):
            try:
                mode = target.lstat().st_mode
            except FileNotFoundError:
                continue
            if not stat.S_ISREG(mode):
                raise OSError(f"Cannot replace non-regular output {target}")
            # POSIX rename requires directory access only. Respect file
            # write protection and keep each output's own permissions.
            if not mode & (stat.S_IWUSR | stat.S_IWGRP | stat.S_IWOTH) or not os.access(target, os.W_OK):
                raise PermissionError(f"Cannot replace read-only output {target}")
            if os.name == "posix":
                (ready / target.name).chmod(mode & 0o777)
        # Check ownership under the lock. Another run can publish between
        # input parsing and completion of the optimizer.
        if source is not None:
            _check_source(layout, report, source)
            # A slower job must not replace a newer design saved at the same
            # path, including when a symlink was redirected during the run.
            if file_sha256(source) != source_sha256:
                raise ValueError(f"Input changed during layout: {source}. Run Place & Route again.")

        ready.rename(journal)
        try:
            # A missing report means the pair is not available to readers.
            # Never expose the old report alongside the incoming layout.
            if report.exists():
                report.replace(journal / "old.json")
            if layout.exists():
                layout.replace(journal / "old.ifcn")
            (journal / layout.name).replace(layout)
            (journal / report.name).replace(report)
        except BaseException:
            _recover(layout, report)
            raise
        try:
            _recover(layout, report)
        except OSError as exc:
            # The new pair is already committed. A subsequent run can
            # retry removing the remaining backups.
            warnings.warn(f"Could not remove previous layout backups: {exc}")
