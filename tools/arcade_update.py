"""Describe an update of the PodBox Arcade engine and raise Homebrew's version.

Run after extensions/homebrew/arcade/update.sh, with the commit it replaced and
the file that holds its messages. Prints the pull request's text.
"""

import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ARCADE = "extensions/homebrew/arcade"
MANIFEST = ROOT / "extensions/homebrew/manifest.toml"
LICENCE = re.compile(r"copyright|licen[cs]e|\bversion 2\b", re.IGNORECASE)


def git(*arguments):
    return subprocess.check_output(["git", "-C", ROOT, *arguments], text=True)


def licence_changes(diff):
    """The files whose copyright or licence lines differ."""
    files, name = [], None
    for line in diff.splitlines():
        if line.startswith("+++ ") or line.startswith("--- "):
            if line[4:] != "/dev/null":
                name = line[6:].removeprefix(f"{ARCADE}/engine/")
        elif line[:1] in "+-" and LICENCE.search(line) and name not in files:
            files.append(name)
    return files


def api_change(diff):
    """The host interface's version before and after, when it differs."""
    found = re.findall(r"^[-+]#define ARCADE_API_VERSION +(\d+)", diff, re.MULTILINE)
    return found if len(found) == 2 else None


def next_version(manifest):
    """The manifest with the last part of its version raised by one."""
    return re.sub(
        r'^(version = "\d+\.\d+\.)(\d+)"',
        lambda found: f'{found[1]}{int(found[2]) + 1}"',
        manifest,
        count=1,
        flags=re.MULTILINE,
    )


def describe(old, new, diff, notes):
    compare = f"https://github.com/anthonyfletcher/podbox/compare/{old}...{new}"
    lines = [f"Updates the PodBox Arcade engine. [Changes in PodBox]({compare})"]
    checks = [f"- {note}" for note in notes.splitlines() if note.strip()]
    if api := api_change(diff):
        checks.append(f"- The game interface went from version {api[0]} to {api[1]}.")
    for name in licence_changes(diff):
        checks.append(f"- `{name}` has other copyright or licence lines.")
    if checks:
        lines += ["", "To check before merging:", "", *checks]
    lines += ["", "Open a few games in the emulator before merging."]
    return "\n".join(lines)


def main():
    old, notes = sys.argv[1:]
    new = (ROOT / ARCADE / "podbox.lock").read_text().strip()
    diff = git("diff", "--unified=0", "--", f"{ARCADE}/engine")
    MANIFEST.write_text(next_version(MANIFEST.read_text()))
    print(describe(old, new, diff, Path(notes).read_text()))


if __name__ == "__main__":
    main()
