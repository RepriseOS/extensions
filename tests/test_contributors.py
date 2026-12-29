# SPDX-License-Identifier: GPL-3.0-only

import sys
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import contributors

CONFIG = {
    "exclude": ["claude", "dependabot"],
    "exclude_emails": ["aider@aider.chat"],
    "ignore_subjects": ["build: bump extension versions"],
    "bulk": 2,
    "origin": {"crossfeed": {"lgreitis": 3, "Alice": 1}},
}


def author(name, email, login=None):
    return {"name": name, "email": email, "user": {"login": login} if login else None}


def commit(oid, *authors, merge=False):
    return {
        "oid": oid,
        "parents": {"totalCount": 2 if merge else 1},
        "authors": {"nodes": list(authors)},
    }


class ContributorTests(unittest.TestCase):
    def test_accounts_and_origin_counts_with_maintainer_marks(self):
        commits = [
            commit(
                "c1",
                author("Paul", "paul@example.test", "paviro"),
                author("Credits", "credits@example.test", "credits[bot]"),
                author("Claude", "noreply@anthropic.com"),
                author("aider (gpt-5.4)", "aider@aider.chat"),
            ),
            commit("c2", author("P-V R", "pv@example.test", "paviro")),
            commit("c3", author("alice", "a@example.test", "Alice")),
            commit("bump", author("Paul", "paul@example.test", "paviro")),
            commit("wide", author("Paul", "paul@example.test", "paviro")),
            commit("merge", author("Merger", "m@example.test", "Merger"), merge=True),
            commit(
                "bot",
                author("dependabot[bot]", "1+dependabot[bot]@users.noreply.github.com"),
            ),
            commit("lost", author("Unlinked", "u@example.test")),
        ]
        local = {
            "c1": ("feat: a", 1),
            "c2": ("fix: b", 1),
            "c3": ("fix: c", 1),
            "bump": ("build: bump extension versions for 0.5", 1),
            "wide": ("chore: touch everything", 3),
            "bot": ("build: bump a dependency", 1),
            "lost": ("fix: d", 1),
        }
        unresolved = []

        names = contributors.contributors(
            Path("extensions/crossfeed"),
            commits,
            local,
            CONFIG,
            unresolved,
        )

        # lgreitis 3 from origin, Alice 1 + 1, paviro 2; the bump, the wide
        # commit, the merge and the bot do not count.
        self.assertEqual(
            contributors.marked(names, {"lgreitis"}),
            ["lgreitis (Maintainer)", "Alice", "paviro"],
        )
        self.assertEqual(unresolved, [("Unlinked", "u@example.test", "lost")])

    def test_the_first_commits_author_leads(self):
        alice = author("Alice", "a@example.test", "Alice")
        bob = author("Bob", "b@example.test", "bob")
        # The newest commit comes first.
        commits = [commit("c3", bob), commit("c2", bob), commit("c1", alice, bob)]
        local = {oid: ("feat: x", 1) for oid in ("c1", "c2", "c3")}

        def names(**config):
            return contributors.contributors(
                Path("extensions/thing"), commits, local, CONFIG | config, []
            )

        self.assertEqual(names(), ["Alice", "bob"])
        self.assertEqual(names(creators={"thing": "Bob"}), ["bob", "Alice"])
        # A creator without commits here is listed too.
        self.assertEqual(names(creators={"thing": "Carol"}), ["Carol", "bob", "Alice"])

    def test_contributors_line_replaced_added_or_removed(self):
        text = 'copyright = ["A"]\nlicense = "MIT"\n'
        added = contributors.updated(text, ["Alice", 'B "b"'])
        self.assertEqual(
            added,
            'copyright = ["A"]\ncontributors = ["Alice", "B \\"b\\""]\nlicense = "MIT"\n',
        )
        self.assertEqual(
            contributors.updated(added, ["C"]),
            'copyright = ["A"]\ncontributors = ["C"]\nlicense = "MIT"\n',
        )
        self.assertEqual(contributors.updated(added, []), text)

    def test_an_unpushed_revision_is_an_error(self):
        with (
            patch.object(
                contributors,
                "api",
                return_value=[{"data": {"repository": {"object": None}}}],
            ),
            self.assertRaisesRegex(ValueError, "push it first"),
        ):
            contributors.commit_history("RepriseOS/extensions", "abc", "extensions/x")

    def test_maintainer_access_does_not_change_rank(self):
        self.assertEqual(
            contributors.marked(["Writer", "Admin"], {"admin"}),
            ["Writer", "Admin (Maintainer)"],
        )

    def test_effective_access_once_per_contributor(self):
        records = [
            {"permission": "admin"},
            {"permission": "write", "role_name": "maintain"},
            {"permission": "none"},
            {"permission": "read"},
            {"permission": "write"},
        ]
        names = ["Writer", "reader", "Maintainer", "Admin", "ADMIN", "other"]
        with patch.object(contributors, "api", side_effect=records) as api:
            roles = contributors.repository_maintainers("org/repo", names)
        self.assertEqual(roles, {"admin", "maintainer", "writer"})
        self.assertEqual(api.call_count, 5)
        api.assert_any_call("repos/org/repo/collaborators/admin/permission")

    def test_incomplete_permission_data_is_an_error(self):
        for response in ([], {}, {"permission": "unknown"}):
            with (
                self.subTest(response=response),
                patch.object(contributors, "api", return_value=response),
                self.assertRaisesRegex(ValueError, "incomplete permission"),
            ):
                contributors.repository_maintainers("org/repo", ["Admin"])


if __name__ == "__main__":
    unittest.main()
