# SPDX-License-Identifier: GPL-3.0-only
"""Snapshot-only RepriseVM driver for the Folder Sync regression fixtures."""

import hashlib
import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

WORKSPACE = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(WORKSPACE / "reprisevm/tools/ipodvm"))
import core  # noqa: E402
import screen  # noqa: E402
from disk_layout import find_volume  # noqa: E402

DATABASE = "::/iPod_Control/iTunes/iTunesDB"
FIRMWARE = Path(os.getenv("FOLDER_SYNC_FIRMWARE", WORKSPACE / "repriseos/build/reprise.bin")).resolve()


def clone(source, target):
    assert source.is_file() and not target.exists()
    subprocess.run(["cp", "-c", source, target], check=True)
    return target


def fat(disk, command, *args):
    volume = find_volume(disk)
    return subprocess.check_output(
        [command, "-i", f"{disk}@@{volume.offset}", *args], stdin=subprocess.DEVNULL
    )


def sync_log(disk):
    logs = fat(disk, "mdir", "-b", "::/Reprise/Logs/folder-sync/*.log").decode().splitlines()
    latest = max(logs, key=lambda path: int(Path(path).stem))
    report = fat(disk, "mtype", latest).decode()
    # Consecutive idle imports can share a log.
    return report[report.rindex("Folder Sync filesystem="):]


def snapshot(qmp, run, disk):
    """Export the stopped VM's overlay onto a private clone, never the input disk."""
    qmp.stop()
    clone(run / "disk.img", disk)
    device = qmp.execute("query-block")[0]
    assert device["inserted"]["backing_file_depth"] >= 1
    qmp.execute(
        "blockdev-add",
        {
            "driver": "raw",
            "node-name": "capture",
            "file": {"driver": "file", "filename": str(disk)},
        },
    )
    qmp.execute(
        "blockdev-backup",
        {
            "device": device["device"],
            "target": "capture",
            "sync": "top",
            "job-id": "export",
            "auto-dismiss": False,
        },
    )
    for _ in range(600):
        time.sleep(0.25)
        jobs = qmp.execute("query-jobs")
        if jobs and jobs[0]["status"] == "concluded":
            assert "error" not in jobs[0], jobs
            qmp.execute("job-dismiss", {"id": "export"})
            qmp.execute("blockdev-del", {"node-name": "capture"})
            return
    raise TimeoutError("VM disk export")


def sync(name, run, folder):
    assert screen.goto(name, "Settings")["title"] == "Settings"
    with core.QMP(run) as qmp:
        ui = screen.move_to(qmp, screen.read_with(qmp), "Folder Sync", [])
        assert screen.selected_label(ui) == "Folder Sync"
        qmp.png(folder / "selected.png")
        qmp.cont()
        qmp.hmp("sendkey ret 200")
        start = time.monotonic()
        observed = False
        for index in range(600):
            time.sleep(0.7 if index < 10 else 2.8)
            core.check_panic(qmp, qmp.frame())
            ui = screen.read_with(qmp)
            title = ui.get("title")
            elapsed = round(time.monotonic() - start, 1)
            print(folder.name, elapsed, title, ui.get("text"), flush=True)
            observed |= title == "Folder Sync"
            if index < 10 or index % 5 == 0:
                qmp.png(folder / f"step-{index:03}.png")
            if title == "iPod" and ui.get("rows"):
                assert observed, "Folder Sync was never visible"
                qmp.png(folder / "done.png")
                return elapsed
            if title == "Charging":
                screen.wake(qmp, ui, [])
            if index >= 6 and not observed and title == "Settings":
                raise RuntimeError("Select did not start Folder Sync")
            qmp.cont()
    raise TimeoutError("Folder Sync never returned to the menu")


def replay(disk, extension, output, label, repeats=2, unsigned=False, playback=False):
    """Return a disposable post-sync image and the first report for this case."""
    core.RUNS = disk.parent / "runs"
    core.STOP_TIMEOUT = 60
    if unsigned:
        core.ENVIRONMENT["SHA1_ZERO"] = "1"
    else:
        core.ENVIRONMENT.pop("SHA1_ZERO", None)
        os.environ.pop("SHA1_ZERO", None)
    root = output / label
    root.mkdir()
    run = core.RUNS / label
    image = clone(disk, disk.parent / f"{label}-input.img")
    fat(image, "mcopy", "-o", FIRMWARE, "::/Reprise/Firmware/reprise.bin")
    fat(image, "mcopy", "-o", extension, "::/Reprise/Extensions/folder-sync.rvx")
    assert (
        fat(image, "mtype", "::/Reprise/Extensions/folder-sync.rvx")
        == extension.read_bytes()
    )
    record = {
        "rvx": hashlib.sha256(extension.read_bytes()).hexdigest(),
        "firmware": hashlib.sha256(FIRMWARE.read_bytes()).hexdigest(),
        "revision": subprocess.check_output(
            ["git", "-C", FIRMWARE.parents[1], "rev-parse", "HEAD"], text=True
        ).strip(),
        "seconds": [],
    }
    try:
        core.launch(
            label,
            FIRMWARE,
            image,
            layout=FIRMWARE.parents[1] / "core/apple/native/layout.h",
            headless=True,
            record_audio=True,
            cwd=FIRMWARE.parents[1],
        )
        core.screenshot(label, root / "boot.png")
        for index in range(repeats):
            folder = root / str(index)
            folder.mkdir()
            record["seconds"].append(sync(label, run, folder))
            dest = disk.parent / f"{label}-{index}.img"
            with core.QMP(run) as qmp:
                snapshot(qmp, run, dest)
                qmp.cont()
            report = sync_log(dest)
            database = fat(dest, "mtype", DATABASE)
            (folder / "sync.log").write_text(report)
            (folder / "library.db").write_bytes(database)
            print(label, next(line for line in report.splitlines() if "result=" in line), flush=True)
            if index == 0:
                initial = database
                first = report
            else:
                assert database == initial and "result=0 wrote=0" in report, report[
                    -600:
                ]
        if playback:
            import eject

            eject.eject(label, run, root)
            after = disk.parent / f"{label}-eject.img"
            with core.QMP(run) as qmp:
                snapshot(qmp, run, after)
                qmp.cont()
            assert fat(after, "mtype", DATABASE) == initial
            log = sync_log(after)
            (root / "eject.log").write_text(log)
            assert "result=0 wrote=0" in log
            eject.play(label, run, root)
        return dest, first
    finally:
        if (run / "launch.json").exists():
            core.quit_vm(label)
            for filename in ("launch.json", "qemu.log"):
                if (run / filename).is_file():
                    shutil.copyfile(run / filename, root / filename)
        (root / "summary.json").write_text(json.dumps(record, indent=2) + "\n")
        if playback and (run / "audio.wav").is_file():
            shutil.copyfile(run / "audio.wav", root / "audio.wav")
