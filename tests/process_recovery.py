"""Crash and relaunch an isolated portable copy, using the public tournament room as a guest."""

import ctypes
from ctypes import wintypes
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import time
import zipfile


def wait(check, description, seconds=40):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        result = check()
        if result:
            return result
        time.sleep(0.12)
    raise RuntimeError(description)


def windows(pid):
    user = ctypes.windll.user32
    result = {}
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

    @callback_type
    def visit(hwnd, unused):
        owner = wintypes.DWORD()
        user.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and user.IsWindowVisible(hwnd):
            title = ctypes.create_unicode_buffer(256)
            user.GetWindowTextW(hwnd, title, len(title))
            result[title.value] = hwnd
        return True

    user.EnumWindows(visit, 0)
    return result


def close_recording_app(process):
    user = ctypes.windll.user32
    main = wait(lambda: windows(process.pid).get("chlorophyLive"), "main window missing")
    user.PostMessageW(main, 0x10, 0, 0)  # WM_CLOSE
    dialog = wait(lambda: windows(process.pid).get("仍有录制任务"), "missing recording close confirmation", 5)
    for key in (0x25, 0x0D):  # Left selects Yes from the default Cancel, then Enter accepts.
        user.PostMessageW(dialog, 0x100, key, 1)
        user.PostMessageW(dialog, 0x101, key, 0xC0000001)
    if process.wait(timeout=10):
        raise RuntimeError("recovered process exited abnormally")


def main(archive, destination):
    root = Path(destination).resolve()
    root.mkdir(exist_ok=False)
    app_dir = root / "portable"
    with zipfile.ZipFile(archive) as package:
        package.extractall(app_dir)
    app = app_dir / "chlorophyLive.exe"
    data = app_dir / "data"
    data.mkdir()
    config = data / "config.toml"
    config.write_text("autoRecord = true\nresumeRecord = true\nhotkey = false\nvolume = 0\n", encoding="utf-8")
    report = {}
    process = None

    def snapshot():
        try:
            return json.loads((data / "session.state.json").read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return {}

    def recording(previous=None):
        for tab in snapshot().get("tabs", []):
            if tab.get("room") != "22908869" or not tab.get("record_path"):
                continue
            path = Path(tab["record_path"]).resolve()
            if path.parent != (data / "recordings").resolve():
                raise RuntimeError("recording escaped the isolated directory")
            if path != previous and tab.get("recording") and path.is_file() and path.stat().st_size > 500_000:
                return path, tab["key"]
        return None

    try:
        process = subprocess.Popen([str(app), "22908869"], cwd=app_dir)
        first, key = wait(recording, "initial recording or periodic snapshot missing", 60)
        if not Path(f"{first}.kfpart").exists():
            raise RuntimeError("recording ended before simulated crash")
        process.kill()
        process.wait(8)
        process = None
        if not (data / "running.flag").exists():
            raise RuntimeError("missing unclean-exit marker")
        # Exercise the snapshot fallback if the recording index did not reach SQLite.
        with sqlite3.connect(data / "library.db") as db:
            db.execute("delete from recordings where path=?", (first.as_posix(),))
            if db.execute("select count(*) from recordings").fetchone()[0]:
                raise RuntimeError("invalid missing-index fixture")
        # Only the original session starts recordings globally. Relaunch must use per-task recovery.
        config.write_text("autoRecord = false\nresumeRecord = true\nhotkey = false\nvolume = 0\n", encoding="utf-8")
        start = time.monotonic()
        process = subprocess.Popen([str(app)], cwd=app_dir)
        wait(lambda: windows(process.pid).get("chlorophyLive"), "recovery window missing")
        report["relaunch_window_ms"] = round((time.monotonic() - start) * 1000)
        second, restored_key = wait(lambda: recording(first), "saved task did not resume", 60)
        if restored_key != key or len(snapshot().get("tabs", [])) != 1:
            raise RuntimeError("wrong session identity or duplicate tab")
        close_recording_app(process)
        process = None
        with sqlite3.connect(data / "library.db") as db:
            states = {Path(path).resolve(): state for path, state in db.execute("select path,state from recordings")}
        if states.get(first) != "recovered" or states.get(second) != "complete" or (data / "running.flag").exists():
            raise RuntimeError("repaired and resumed files did not reach their final states")
        for name, path in (("repaired", first), ("resumed", second)):
            if Path(f"{path}.kfpart").exists():
                raise RuntimeError("recording journal remained after recovery")
            detail = json.loads(subprocess.check_output(
                ["ffprobe", "-v", "error", "-show_entries", "format=duration:stream=codec_name,width,height",
                 "-of", "json", str(path)], encoding="utf-8"))
            if not {"h264", "aac"} <= {stream["codec_name"] for stream in detail["streams"]}:
                raise RuntimeError("recording lost audio or video")
            report[name] = {"state": states[path], "file": path.name, "bytes": path.stat().st_size, **detail}
        report.update(completed=True, duplicate_tasks=0, recovered_missing_database_row=True)
    except Exception as error:
        report["error"] = str(error)
        raise
    finally:
        if process is not None and process.poll() is None:
            process.kill()
            process.wait(8)
        (root / "relaunch.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main(*sys.argv[1:])
