# SPDX-License-Identifier: GPL-3.0-only
"""Classic 2.0.5 disk-mode transitions and a generated tone playback check."""

import array
import math
import os
import time
import wave
from pathlib import Path

from vm_driver import FIRMWARE, core, screen


def firmware_symbols():
    sdk = Path(os.environ.get("SDK", FIRMWARE.parents[1] / "rvx-sdk"))
    symbols = {}
    for line in (sdk / "osos-2.0.5.h").read_text().splitlines():
        if line.startswith(("#define ADDR_App", "#define App_disk_mode_state ", "#define DiskModeState_")):
            _, name, value, *_ = line.split()
            symbols[name] = int(value, 0)
    return symbols


def tone(path, frequency):
    samples = array.array(
        "h",
        (
            int(8000 * math.sin(2 * math.pi * frequency * i / 44100))
            for i in range(44100)
        ),
    )
    with wave.open(str(path), "wb") as stream:
        stream.setparams((1, 2, 44100, 0, "NONE", ""))
        stream.writeframes(samples.tobytes() * 18)


def wait_for_ui(gdb):
    point = (0, screen.UI_LOOP, 4)
    gdb.insert(point)
    try:
        gdb.send("c")
        if not gdb.wait_stop(12):
            gdb.interrupt()
            raise TimeoutError("No UI loop")
        assert gdb.registers()["pc"] == screen.UI_LOOP
    finally:
        gdb.remove(point)


def eject(name, run, output):
    # RepriseVM models the power cable. Drive the Classic's handoff and
    # disconnect events in the guest since there is no USB host transfer.
    symbols = firmware_symbols()
    core.resume(name)
    time.sleep(0.3)
    core.set_power(name, "usb")
    time.sleep(0.6)
    with core.QMP(run) as qmp:
        qmp.stop()
        with core.GDB(run) as gdb:
            wait_for_ui(gdb)
            app = int.from_bytes(gdb.read(symbols["ADDR_App"], 4), "little")
            assert gdb.read(app + symbols["App_disk_mode_state"], 1)[0] == symbols["DiskModeState_Idle"]
            gdb.call(symbols["ADDR_App_ShowDiskModeScreen"], app)
            for mode in ("Requested", "Waiting", "Entering"):
                gdb.call(symbols["ADDR_App_SetDiskModeState"], app, symbols["DiskModeState_" + mode])
            gdb.call(symbols["ADDR_App_EnterDiskMode"], app)
            gdb.call(symbols["ADDR_App_SetDiskModeState"], app, symbols["DiskModeState_Active"])
            assert gdb.read(app + symbols["App_disk_mode_state"], 1)[0] == symbols["DiskModeState_Active"]
        qmp.png(output / "disk.png")
        qmp.execute(
            "qom-set", {"path": "/machine", "property": "power", "value": "battery"}
        )
        with core.GDB(run) as gdb:
            gdb.call(symbols["ADDR_App_StartMusicLoading"], app)
        qmp.cont()
        seen = False
        for index in range(60):
            time.sleep(1.2)
            core.check_panic(qmp, qmp.frame())
            ui = screen.read_with(qmp)
            if ui.get("title") == "Folder Sync":
                seen = True
                qmp.png(output / "eject-sync.png")
            if seen and ui.get("title") == "iPod" and ui.get("rows"):
                with core.GDB(run) as gdb:
                    assert gdb.read(app + symbols["App_disk_mode_state"], 1)[0] == symbols["DiskModeState_Idle"]
                qmp.png(output / "reloaded.png")
                return
            qmp.cont()
    raise TimeoutError("No successful eject and reload")


def play(name, run, output):
    ui = screen.goto(name, "Music/Playlists")
    assert "Chill Rap" in str(ui["rows"]), ui["rows"]
    with core.QMP(run) as qmp:
        qmp.png(output / "lists.png")
        qmp.cont()
        core.press(qmp, ["e"])
        qmp.png(output / "selected-list.png")
        ui = screen.read_with(qmp)
        assert ui["selected"] == 1, ui["rows"]
        qmp.cont()
        core.press(qmp, ["ret"])
        qmp.png(output / "songs.png")
        ui = screen.read_with(qmp)
        assert ui["title"] == "Chill Rap"
        assert all(song in str(ui["rows"]) for song in ("Alpha", "Zen")), ui["rows"]
        qmp.cont()
        core.press(qmp, ["ret"])
        for index in range(9):
            time.sleep(1)
            core.check_panic(qmp, qmp.frame())
            qmp.png(output / f"play-{index}.png")
            qmp.cont()


def check_audio(path):
    with wave.open(str(path), "rb") as stream:
        rate = stream.getframerate()
        assert stream.getsampwidth() == 2 and stream.getnframes() >= 2 * rate
        stream.setpos(stream.getnframes() - 2 * rate)
        samples = array.array("h", stream.readframes(rate))[:: stream.getnchannels()]
    crossings = sum(a <= 0 < b for a, b in zip(samples, samples[1:]))
    peak = max(map(abs, samples))
    assert 415 < crossings < 465 and peak > 500, (crossings, peak)
    print("Alpha playback", crossings, "Hz, peak", peak)
