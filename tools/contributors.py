#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""List each extension's and theme's contributors in its credits.toml.

A contributor is anyone who authored or co-authored a commit that changed
files in the package's folder, or whom tools/contributors.toml lists as an
original author. GitHub resolves each commit's author and co-authors to their
accounts. The Notice page shows the list. The contributors workflow runs this
after every push to the default branch, with a token that can read the
repository's collaborators.

    GH_TOKEN=... tools/contributors.py --summary summary.md
"""

import argparse
import json
import re
import subprocess
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CONFIG = ROOT / "tools/contributors.toml"
HISTORY = """
query($owner: String!, $name: String!, $oid: GitObjectID!, $path: String, $endCursor: String) {
  repository(owner: $owner, name: $name) {
    object(oid: $oid) {
      ... on Commit {
        history(first: 100, after: $endCursor, path: $path) {
          pageInfo { hasNextPage endCursor }
          nodes {
            oid
            parents { totalCount }
            authors(first: 20) { nodes { name email user { login } } }
          }
        }
      }
    }
  }
}
"""
BOT_EMAIL = re.compile(r"\[bot\]@users\.noreply\.github\.com$", re.I)
LINE = re.compile(r"^contributors = \[.*\]\n", re.M)
SEPARATOR = "\x1e"
FIELD = "\x1f"


def git(*args):
    return subprocess.check_output(["git", "-C", str(ROOT), *args], text=True)


def api(*arguments):
    output = subprocess.check_output(["gh", "api", *arguments], text=True)
    return json.loads(output)


def commit_history(repository, revision, path):
    """The commits reachable from `revision` that changed `path`, each with
    its authors."""
    owner, name = repository.split("/")
    commits = []
    for page in api(
        "graphql",
        "--paginate",
        "--slurp",
        "-f",
        f"query={HISTORY}",
        "-f",
        f"owner={owner}",
        "-f",
        f"name={name}",
        "-f",
        f"oid={revision}",
        "-f",
        f"path={path}",
    ):
        target = ((page.get("data") or {}).get("repository") or {}).get("object")
        if not target:
            raise ValueError(f"{repository}: unable to read {revision}; push it first")
        commits += target["history"]["nodes"]
    return commits


def repository_maintainers(repository):
    """The users with push, maintain or admin access to `repository`."""
    pages = api(
        "--method",
        "GET",
        f"repos/{repository}/collaborators",
        "--paginate",
        "--slurp",
        "-f",
        "affiliation=all",
        "-f",
        "per_page=100",
    )
    if not isinstance(pages, list) or not any(pages):
        raise ValueError(f"{repository}: incomplete collaborator listing")
    maintainers = []
    for page in pages:
        for record in page:
            permissions = record.get("permissions")
            if not isinstance(permissions, dict) or not all(
                type(permissions.get(role)) is bool
                for role in ("push", "maintain", "admin")
            ):
                raise ValueError(f"{repository}: incomplete collaborator permissions")
            if record.get("type") == "User" and (
                permissions["push"] or permissions["maintain"] or permissions["admin"]
            ):
                maintainers.append(record["login"])
    return maintainers


def packages():
    """The extensions and themes, each with a credits.toml."""
    return sorted(
        path.parent
        for pattern in ("extensions/*/credits.toml", "themes/themes/*/credits.toml")
        for path in ROOT.glob(pattern)
    )


def package_of(file):
    parts = file.split("/")
    if parts[0] == "extensions" and len(parts) > 2:
        return "/".join(parts[:2])
    if parts[:2] == ["themes", "themes"] and len(parts) > 3:
        return "/".join(parts[:3])
    return None


def local_commits(revision):
    """Each commit's subject and how many extensions and themes it changed."""
    log = git(
        "log",
        "--no-merges",
        f"--format={SEPARATOR}%H{FIELD}%s",
        "--name-only",
        revision,
        "--",
        "extensions",
        "themes/themes",
    )
    commits = {}
    for record in log.split(SEPARATOR)[1:]:
        head, *files = record.split("\n")
        sha, subject = head.split(FIELD, 1)
        commits[sha] = (subject, len({package_of(f) for f in files} - {None}))
    return commits


def contributors(folder, commits, local, config, roles, unresolved):
    exclusions = {n.casefold() for n in config["exclude"]}
    emails = {e.casefold() for e in config["exclude_emails"]}
    ignored = tuple(config["ignore_subjects"])
    names = {}
    tally = {}

    def credit(person, number=1):
        key = person.casefold()
        names[key] = person
        tally[key] = tally.get(key, 0) + number

    for person, number in config["origin"].get(folder.name, {}).items():
        credit(person, number)
    for commit in commits:
        if commit["parents"]["totalCount"] > 1:
            continue
        subject, breadth = local[commit["oid"]]
        if subject.startswith(ignored) or breadth > config["bulk"]:
            continue
        people = set()
        for author in commit["authors"]["nodes"]:
            login = (author["user"] or {}).get("login")
            if author["email"].casefold() in emails:
                continue
            if login:
                if (
                    not login.casefold().endswith("[bot]")
                    and login.casefold() not in exclusions
                ):
                    people.add(login)
            elif not (
                BOT_EMAIL.search(author["email"])
                or author["name"].casefold().removesuffix("[bot]") in exclusions
            ):
                unresolved.append((author["name"], author["email"], commit["oid"]))
        for person in people:
            credit(person)
    maintainers = {m.casefold() for m in roles}
    return [
        names[k] + (" (Maintainer)" if k in maintainers else "")
        for k in sorted(names, key=lambda k: (-tally[k], k))
    ]


def updated(text, names):
    line = "contributors = [" + ", ".join(json.dumps(n) for n in names) + "]\n"
    if not names:
        return LINE.sub("", text, count=1)
    if LINE.search(text):
        return LINE.sub(lambda _: line, text, count=1)
    end = re.search(r"^copyright = \[.*\]\n", text, re.M).end()
    return text[:end] + line + text[end:]


def summary_text(repository, revision, unresolved):
    """The pull request body: the source commit, then any commit authors
    left out for having no GitHub account."""
    url = f"https://github.com/{repository}/commit/{revision}"
    lines = [
        f"Update the contributor lists from the extension histories at [{revision[:8]}]({url}).",
    ]
    if unresolved:
        lines += [
            "",
            "These commit authors have no GitHub account and are not listed. "
            "The author can add the email to their GitHub account, or a "
            "maintainer credits them in `[origin]` in tools/contributors.toml.",
            "",
        ]
        for (name, email), sha in sorted(unresolved.items()):
            lines.append(
                f"- {name} <{email}> in [{sha[:8]}](https://github.com/{repository}/commit/{sha})"
            )
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument(
        "--summary",
        type=Path,
        required=True,
        help="where to write the pull request body",
    )
    args = parser.parse_args()
    config = tomllib.loads(CONFIG.read_text(encoding="utf-8"))
    repository = config["repository"]
    revision = git("rev-parse", "HEAD").strip()
    local = local_commits(revision)
    roles = repository_maintainers(repository)

    # Everything is read before anything is written.
    lists = {}
    missing = {}
    for folder in packages():
        unresolved = []
        commits = commit_history(repository, revision, str(folder.relative_to(ROOT)))
        lists[folder] = contributors(folder, commits, local, config, roles, unresolved)
        for name, email, sha in unresolved:
            missing.setdefault((name, email), sha)

    for folder, names in lists.items():
        path = folder / "credits.toml"
        text = path.read_text(encoding="utf-8")
        new = updated(text, names)
        if new != text:
            path.write_text(new, encoding="utf-8")
            print(f"updated: {folder.name}")
    args.summary.write_text(
        summary_text(repository, revision, missing), encoding="utf-8"
    )


if __name__ == "__main__":
    main()
