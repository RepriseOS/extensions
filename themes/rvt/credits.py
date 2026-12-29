#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""A package's credits.toml and the Notice and Licence pages it gives.

credits.toml sits beside the package's manifest. It names the package's
copyright holders and licence, and each outside work the package contains:

    [package]
    copyright = ["2026 Your Name"]  # required: the package's own work
    license = "GPL-3.0-only"   # one SPDX id; a format may fix it
    license_file = "LICENSE"   # optional: the licence text, when it has no bundled
                               # text or its upstream wording differs
    notice = "Free text on the Notice page, after the contributors."
    notice_file = "NOTES"      # or the same from a file; not both

    [[part]]                   # in the order the Notice lists them
    name = "Example Filter"    # required: the part's label
    by = "Upstream Author"     # optional: who made it
    source = "github.com/example/filters, src/filter.c"
    used_for = "the filter"
    credit = "..."             # optional: replaces the name, by, source and used_for
                               # sentences
    license = "GPL-2.0-or-later"   # required: an SPDX id, an id WITH an exception,
                                   # or LicenseRef-<Name>
    copyright = ["2006 Upstream Author"]  # optional for a licence in NO_NOTICE
                                          # or when license_file has copyright
                                          # lines; required otherwise
    license_file = "LICENSE.x" # optional: the upstream licence file
    notice = "Modified by Your Name, 2026."
    notice_file = "NOTICE.x"   # or a file, such as an Apache NOTICE; not both

The Notice page holds the package's copyright lines, its licence with the
no-warranty line, the repository, the contributors, the package's notice, one
block per part with its notice, and a pointer to the Licence page. Every
notice is reflowed like a licence file: line breaks inside a paragraph join,
and blank lines separate paragraphs. A GNU part with copyright lines gets separate lines for its details
and a new paragraph for its notice. Other notices continue the credit.

The Licence page starts with the package licence, followed by the other
licence texts from smallest to largest. GNU texts keep their title and
body together, with the work's copyright lines on Notice. Other sections show
the title, names and copyright lines, then the rest of the text. A part
without a copyright value on the package's text is credited on the Notice page
only. A rule comes between sections in one part. A text without a title gets
the short names of its parts' licences. A part may share the package's text or
another part's, by SHARES.
The page has at most PARTS parts of at most PART_BYTES each, the last with
its line end, separated by a form feed; the reader cuts the page there.

The bundled texts are in licences/ beside this file: the upstream texts
reflowed for the iPod's screen, one line per paragraph, paragraphs separated by
a blank line.

    credits.py check credits.toml
    credits.py pages credits.toml --name Crossfeed --kind extension
    credits.py write credits.toml --kind extension [--check]
    credits.py convert upstream.txt > licences/gpl-3.0.txt

`check` runs every check. `pages` prints both pages. `write` writes the pages
as NOTICE and LICENSE beside credits.toml; with --check it writes nothing and
fails when a file differs. `convert` reflows an upstream licence text.
"""

import difflib
import re
import sys
from pathlib import Path

import tomllib

LICENCES = Path(__file__).resolve().parent / "licences"
MAX_NOTICE = 8 << 10
MAX_LICENSE = 144 << 10
PART_BYTES, PARTS = 24000, 6
# The only licence an extension has.
EXTENSION_LICENSE = "GPL-3.0-only"
# The separator of the Licence page's parts: the Licence page's reader cuts
# at form feeds.
PART_BREAK = "\f"
# The paragraph between the sections of the Licence page: 43 en dashes, which
# fill most of the 320-pixel line without wrapping.
RULE_LINE = "\u2013" * 43
# The longest one-line title of a licence file.
MAX_TITLE = 60
# The characters of the system font, which a text page draws.
PUNCTUATION = "–—‘’“”„•…€™"
# What to write for a character the system font lacks.
REPLACEMENTS = {
    "\t": " ",
    "\u2010": "-",
    "\u2011": "-",
    "\u2012": "-",
    "\u2212": "-",
    "\u2032": "'",
    "\u2033": '"',
    "\u201b": "'",
    "\u201f": '"',
    "\u2192": "->",
    "\u2190": "<-",
    "\u200b": "",
    "\ufeff": "",
}

# The package kinds, with the plural the licence check names.
KINDS = {
    "extension": "extensions",
    "theme": "themes",
    "game": "games",
    "app": "apps",
}

# The bundled text of each SPDX id. LGPL-3.0 adds to GPL-3.0, so a page with
# an LGPL-3.0 text carries the GPL-3.0 text too.
BUNDLED = {
    "GPL-2.0-only": "gpl-2.0",
    "GPL-2.0-or-later": "gpl-2.0",
    "GPL-3.0-only": "gpl-3.0",
    "GPL-3.0-or-later": "gpl-3.0",
    "LGPL-2.1-only": "lgpl-2.1",
    "LGPL-2.1-or-later": "lgpl-2.1",
    "LGPL-3.0-only": "lgpl-3.0",
    "LGPL-3.0-or-later": "lgpl-3.0",
    "MPL-2.0": "mpl-2.0",
    "Apache-2.0": "apache-2.0",
    "MIT": "mit",
    "BSD-2-Clause": "bsd-2-clause",
    "BSD-3-Clause": "bsd-3-clause",
    "0BSD": "0bsd",
    "Zlib": "zlib",
    "OFL-1.1": "ofl-1.1",
    "CC-BY-3.0": "cc-by-3.0",
    "CC-BY-4.0": "cc-by-4.0",
    "CC-BY-SA-4.0": "cc-by-sa-4.0",
    "CC0-1.0": "cc0-1.0",
}
BROUGHT = {"lgpl-3.0": "gpl-3.0"}
# The bundled texts whose first paragraph is their title.
TITLED = {
    "mit",
    "gpl-2.0",
    "gpl-3.0",
    "lgpl-2.1",
    "lgpl-3.0",
    "apache-2.0",
    "mpl-2.0",
    "zlib",
    "ofl-1.1",
    "cc-by-4.0",
    "cc-by-sa-4.0",
}
# The short name of each bundled text.
TEXT_NAMES = {
    "gpl-2.0": "GNU General Public License v2.0",
    "gpl-3.0": "GNU General Public License v3.0",
    "lgpl-2.1": "GNU Lesser General Public License v2.1",
    "lgpl-3.0": "GNU Lesser General Public License v3.0",
    "mpl-2.0": "Mozilla Public License 2.0",
    "apache-2.0": "Apache License 2.0",
    "mit": "MIT License",
    "bsd-2-clause": 'BSD 2-Clause "Simplified" License',
    "bsd-3-clause": 'BSD 3-Clause "New" or "Revised" License',
    "0bsd": "BSD Zero Clause License",
    "zlib": "zlib License",
    "ofl-1.1": "SIL Open Font License 1.1",
    "cc-by-3.0": "Creative Commons Attribution 3.0 Unported",
    "cc-by-4.0": "Creative Commons Attribution 4.0 International",
    "cc-by-sa-4.0": "Creative Commons Attribution Share Alike 4.0 International",
    "cc0-1.0": "Creative Commons Zero v1.0 Universal",
}
# The texts a licence may share, by id: the package's or another part's.
SHARES = {
    "GPL-2.0-or-later": ("GPL-2.0-only", "GPL-3.0-only", "GPL-3.0-or-later"),
    "GPL-3.0-or-later": ("GPL-3.0-only",),
    "LGPL-2.1-or-later": ("LGPL-3.0-only",),
    "LGPL-2.0-or-later": ("LGPL-2.1-only", "LGPL-2.1-or-later", "LGPL-3.0-only"),
}

# SPDX License List ids and their names: the bundled ones and the ones a
# package is likely to carry with its own licence file.
NAMES = {
    "0BSD": "BSD Zero Clause License",
    "AAL": "Attribution Assurance License",
    "AFL-3.0": "Academic Free License v3.0",
    "AGPL-3.0-only": "GNU Affero General Public License v3.0",
    "AGPL-3.0-or-later": "GNU Affero General Public License v3.0",
    "Apache-1.1": "Apache License 1.1",
    "Apache-2.0": "Apache License 2.0",
    "APSL-2.0": "Apple Public Source License 2.0",
    "Artistic-2.0": "Artistic License 2.0",
    "Beerware": "Beerware License",
    "BlueOak-1.0.0": "Blue Oak Model License 1.0.0",
    "BSD-1-Clause": "BSD 1-Clause License",
    "BSD-2-Clause": 'BSD 2-Clause "Simplified" License',
    "BSD-2-Clause-Patent": "BSD-2-Clause Plus Patent License",
    "BSD-3-Clause": 'BSD 3-Clause "New" or "Revised" License',
    "BSD-3-Clause-Clear": "BSD 3-Clause Clear License",
    "BSD-4-Clause": 'BSD 4-Clause "Original" or "Old" License',
    "BSL-1.0": "Boost Software License 1.0",
    "bzip2-1.0.6": "bzip2 and libbzip2 License v1.0.6",
    "CC-BY-3.0": "Creative Commons Attribution 3.0 Unported",
    "CC-BY-4.0": "Creative Commons Attribution 4.0 International",
    "CC-BY-NC-4.0": "Creative Commons Attribution Non Commercial 4.0 International",
    "CC-BY-NC-SA-4.0": "Creative Commons Attribution Non Commercial Share Alike 4.0 International",
    "CC-BY-ND-4.0": "Creative Commons Attribution No Derivatives 4.0 International",
    "CC-BY-SA-3.0": "Creative Commons Attribution Share Alike 3.0 Unported",
    "CC-BY-SA-4.0": "Creative Commons Attribution Share Alike 4.0 International",
    "CC-PDDC": "Creative Commons Public Domain Dedication and Certification",
    "CC0-1.0": "Creative Commons Zero v1.0 Universal",
    "CDDL-1.0": "Common Development and Distribution License 1.0",
    "CECILL-2.1": "CeCILL Free Software License Agreement v2.1",
    "curl": "curl License",
    "EPL-1.0": "Eclipse Public License 1.0",
    "EPL-2.0": "Eclipse Public License 2.0",
    "EUPL-1.2": "European Union Public License 1.2",
    "FSFAP": "FSF All Permissive License",
    "FSFUL": "FSF Unlimited License",
    "FSFULLR": "FSF Unlimited License (with License Retention)",
    "FTL": "Freetype Project License",
    "GFDL-1.3-only": "GNU Free Documentation License v1.3",
    "GFDL-1.3-or-later": "GNU Free Documentation License v1.3",
    "GPL-1.0-only": "GNU General Public License v1.0",
    "GPL-1.0-or-later": "GNU General Public License v1.0",
    "GPL-2.0-only": "GNU General Public License v2.0",
    "GPL-2.0-or-later": "GNU General Public License v2.0",
    "GPL-3.0-only": "GNU General Public License v3.0",
    "GPL-3.0-or-later": "GNU General Public License v3.0",
    "HPND": "Historical Permission Notice and Disclaimer",
    "IJG": "Independent JPEG Group License",
    "Info-ZIP": "Info-ZIP License",
    "ISC": "ISC License",
    "JSON": "JSON License",
    "LGPL-2.0-only": "GNU Library General Public License v2",
    "LGPL-2.0-or-later": "GNU Library General Public License v2",
    "LGPL-2.1-only": "GNU Lesser General Public License v2.1",
    "LGPL-2.1-or-later": "GNU Lesser General Public License v2.1",
    "LGPL-3.0-only": "GNU Lesser General Public License v3.0",
    "LGPL-3.0-or-later": "GNU Lesser General Public License v3.0",
    "Libpng": "libpng License",
    "libpng-2.0": "PNG Reference Library version 2",
    "LPPL-1.3c": "LaTeX Project Public License v1.3c",
    "MirOS": "The MirOS Licence",
    "MIT": "MIT License",
    "MIT-0": "MIT No Attribution",
    "MPL-1.1": "Mozilla Public License 1.1",
    "MPL-2.0": "Mozilla Public License 2.0",
    "MPL-2.0-no-copyleft-exception": "Mozilla Public License 2.0 (no copyleft exception)",
    "MS-PL": "Microsoft Public License",
    "MulanPSL-2.0": "Mulan Permissive Software License, Version 2",
    "NCSA": "University of Illinois/NCSA Open Source License",
    "NTP": "NTP License",
    "OFL-1.0": "SIL Open Font License 1.0",
    "OFL-1.1": "SIL Open Font License 1.1",
    "OLDAP-2.8": "Open LDAP Public License v2.8",
    "OpenSSL": "OpenSSL License",
    "OSL-3.0": "Open Software License 3.0",
    "PostgreSQL": "PostgreSQL License",
    "PSF-2.0": "Python Software Foundation License 2.0",
    "Python-2.0": "Python License 2.0",
    "Ruby": "Ruby License",
    "SGI-B-2.0": "SGI Free Software License B v2.0",
    "Sleepycat": "Sleepycat License",
    "TCL": "TCL/TK License",
    "Unicode-3.0": "Unicode License v3",
    "Unicode-DFS-2016": "Unicode License Agreement - Data Files and Software (2016)",
    "Unlicense": "The Unlicense",
    "UPL-1.0": "Universal Permissive License v1.0",
    "Vim": "Vim License",
    "W3C": "W3C Software Notice and License (2002-12-31)",
    "WTFPL": "Do What The F*ck You Want To Public License",
    "X11": "X11 License",
    "Zlib": "zlib License",
    "zlib-acknowledgement": "zlib/libpng License with Acknowledgement",
    "ZPL-2.1": "Zope Public License 2.1",
}
# SPDX License Exceptions.
EXCEPTIONS = {
    "389-exception",
    "Autoconf-exception-2.0",
    "Autoconf-exception-3.0",
    "Bison-exception-2.2",
    "Bootloader-exception",
    "Classpath-exception-2.0",
    "eCos-exception-2.0",
    "FLTK-exception",
    "Font-exception-2.0",
    "freertos-exception-2.0",
    "GCC-exception-2.0",
    "GCC-exception-3.1",
    "GNAT-exception",
    "GPL-3.0-linking-exception",
    "GPL-3.0-linking-source-exception",
    "LGPL-3.0-linking-exception",
    "Libtool-exception",
    "Linux-syscall-note",
    "LLVM-exception",
    "OCaml-LGPL-linking-exception",
    "OpenJDK-assembly-exception-1.0",
    "Qt-GPL-exception-1.0",
    "Qt-LGPL-exception-1.1",
    "Swift-exception",
    "u-boot-exception-2.0",
    "Universal-FOSS-exception-1.0",
    "WxWindows-exception-3.1",
}
# The licences with no condition to keep the holder's copyright notice: a part
# under one of them may leave copyright out. The Creative Commons Attribution
# licences ask for the notice only "if supplied". Every other licence, every
# LicenseRef among them, needs the holder's line. Apache-2.0 needs it as a
# cautious choice: its section 4(c) keeps the copyright notices in the Source
# form.
NO_NOTICE = {spdx for spdx in NAMES if re.match(r"(?:A|L)?GPL-|GFDL-|CC-BY-", spdx)} | {
    "MPL-1.1",
    "MPL-2.0",
    "EPL-1.0",
    "EPL-2.0",
    "CDDL-1.0",
    "CDDL-1.1",
    "EUPL-1.1",
    "EUPL-1.2",
    "CC0-1.0",
    "CC-PDDC",
    "0BSD",
    "MIT-0",
    "Unlicense",
    "WTFPL",
    "FSFAP",
    "BSL-1.0",
    "BlueOak-1.0.0",
}
LICENSE_REF = re.compile(r"LicenseRef-[A-Za-z0-9.-]+")
GNU_SHORTHAND = re.compile(
    r"(?i)(a|l)?gpl[\s_-]*v?(\d)(?:\.(\d))?(\+|[\s_-]*or[\s_-]*later|[\s_-]*only)?"
)

PACKAGE_KEYS = (
    "copyright",
    "contributors",
    "license",
    "license_file",
    "notice",
    "notice_file",
)
PART_KEYS = (
    "name",
    "by",
    "source",
    "used_for",
    "credit",
    "license",
    "copyright",
    "license_file",
    "notice",
    "notice_file",
)
# Keys a writer may mean.
KEY_ALIASES = {
    "licence": "license",
    "licence_file": "license_file",
    "licence-file": "license_file",
    "license-file": "license_file",
    "used-for": "used_for",
    "usedfor": "used_for",
    "author": "by",
    "authors": "by",
    "parts": "part",
}
FILE_KEYS = ("license_file", "notice_file")

# A line of only these is a rule or a box edge.
RULE = re.compile(r"[\s*=-]*[*=-][\s*=-]*")
# A line inside a box: "*  text  *".
BOXED = re.compile(r"\*\s*(.*?)\s*\*?")
# The indentation of a centred line, such as a title, with tabs at 8.
CENTRED = 16
# The copyright paragraph a permissive template starts with.
TEMPLATE_COPYRIGHT = re.compile(r"Copyright \([cC]\) (?:<year>|YEAR) .*")
# A line of a paragraph of copyright lines, which keep their line breaks.
COPYRIGHT_LINE = re.compile(r"(?:Copyright|\([cC]\)|©)\s|All rights reserved")
# A copyright value printed as written.
COPYRIGHT_PREFIX = re.compile(r"(?:Copyright\b|\([cC]\)|©)")
# A copyright line of a licence file, in any case.
COPYRIGHT_MARK = re.compile(r"(?:copyright\b|\(c\)|©)", re.IGNORECASE)
# The end of a copyright line that holder() drops.
RESERVED = re.compile(r"[\s.,;:]*all rights reserved[\s.!]*$")


class CreditsError(ValueError):
    pass


def drawable(c):
    return c == "\n" or " " <= c <= "~" or "\u00a0" <= c <= "\u017f" or c in PUNCTUATION


def undrawable(text):
    """The characters of `text` a text page cannot draw, each once."""
    return "".join(dict.fromkeys(c for c in text if not drawable(c)))


# A section heading: short, in capitals, such as the OFL's "PREAMBLE". A
# licence's own title names the licence and stays with its next line.
HEADING = re.compile(r"(?!.*LICEN[SC]E)[A-Z0-9][A-Z0-9 ,.:;()'&/-]{2,39}")


def convert(upstream):
    """An upstream licence text reflowed: each paragraph on one line, a
    paragraph that starts with a centred line (a title) line by line, a
    heading line in capitals on its own, rules and box edges dropped, and the
    template copyright paragraph gone."""
    paragraphs, lines, title = [], [], False
    for raw in upstream.replace("\f", "\n").expandtabs(8).splitlines() + [""]:
        line = raw.strip()
        if line.startswith("*"):
            line = BOXED.fullmatch(line).group(1)
        if line and RULE.fullmatch(line):
            continue
        if line:
            if not lines:
                title = len(raw) - len(raw.lstrip()) >= CENTRED
            lines.append(re.sub(r" {2,}", " ", line))
        elif lines:
            if not title and len(lines) > 1 and HEADING.fullmatch(lines[0]):
                paragraphs.append(lines.pop(0))
            kept = title or all(COPYRIGHT_LINE.match(line) for line in lines)
            paragraph = ("\n" if kept else " ").join(lines)
            if not TEMPLATE_COPYRIGHT.fullmatch(paragraph):
                paragraphs.append(paragraph)
            lines = []
    return "\n\n".join(paragraphs) + "\n"


def bundled(name):
    """The bundled text licences/<name>.txt, without its last line end."""
    return (LICENCES / f"{name}.txt").read_text(encoding="utf-8").rstrip("\n")


def shown(spdx):
    """An id as the pages show it: a LicenseRef without its prefix."""
    return spdx[len("LicenseRef-") :] if spdx.startswith("LicenseRef-") else spdx


def license_name(spdx):
    """The heading of a licence a package's own file gives."""
    base, _, exception = spdx.partition(" WITH ")
    name = NAMES.get(base, shown(base))
    return f"{name} with {exception}" if exception else name


def copyright_line(value):
    """A copyright value as printed: after "Copyright (C)", or as written
    with © as (C) when it starts with a copyright mark."""
    value = " ".join(value.split())
    if COPYRIGHT_PREFIX.match(value):
        return value.replace("©", "(C)")
    return "Copyright (C) " + value


def holder(line):
    """A copyright line without its marks, a trailing "All rights reserved."
    and the punctuation around them, to compare lines."""
    text = " ".join(line.lower().replace("©", "(c)").split())
    text = re.sub(r"^(?:(?:copyright\b|\(c\))[\s,:]*)+", "", text)
    text = RESERVED.sub("", text)
    return text.strip(" .,;:")


def suggestion(value, choices, cutoff=0.75):
    """The choice `value` likely means, or None."""
    lower = {c.lower(): c for c in choices}
    if value.lower() in lower:
        return lower[value.lower()]
    match = difflib.get_close_matches(value.lower(), list(lower), n=1, cutoff=cutoff)
    return lower[match[0]] if match else None


def spdx_suggestion(value):
    m = GNU_SHORTHAND.fullmatch(value.strip())
    if m:
        family = {"a": "AGPL", "l": "LGPL"}.get((m.group(1) or "").lower(), "GPL")
        major = m.group(2)
        minor = m.group(3) or ("1" if family == "LGPL" and major == "2" else "0")
        later = m.group(4) and "only" not in m.group(4).lower()
        guess = f"{family}-{major}.{minor}-{'or-later' if later else 'only'}"
        if guess in NAMES:
            return guess
    return suggestion(value, NAMES)


def file_text(data, label):
    """The text of a named file, decoded, checked and reflowed by convert:
    UTF-8, characters of the system font, not empty."""
    try:
        text = data.decode("utf-8-sig")
    except UnicodeDecodeError as error:
        raise CreditsError(
            f"{label}: not UTF-8 ({error.reason} at byte {error.start})"
        ) from None
    text = text.replace("\r\n", "\n").replace("\r", "\n")
    for number, line in enumerate(text.split("\n"), 1):
        for c in line:
            if c not in "\t\f" and not drawable(c):
                raise CreditsError(f"{label}:{number}: {character(c)}")
    text = convert(text).strip("\n")
    if not text.strip():
        raise CreditsError(f"{label}: the file is empty")
    return text


def character(c):
    message = f"character U+{ord(c):04X} is not in the system font"
    if c in REPLACEMENTS:
        message += f'; use "{REPLACEMENTS[c]}"' if REPLACEMENTS[c] else "; remove it"
    return message


class Part:
    """A part, or the package with its name left to the caller."""

    def __init__(self, fields, line, extra=False):
        self.name = fields.get("name")
        self.by = fields.get("by")
        self.source = fields.get("source")
        self.used_for = fields.get("used_for")
        self.credit = fields.get("credit")
        self.license = fields.get("license")
        self.copyright = fields.get("copyright") or []
        self.license_file = fields.get("license_file")
        self.line = line
        self.extra = extra
        # Resolved by load.
        self.text = None  # the licence text
        self.heading = None  # the short name of the text's licence
        self.title = None  # the text's title, or the heading
        self.body = None  # the text after its title
        self.titled = False  # whether the text has its own title
        self.shares = None  # the id whose text it shares
        self.lines = []  # the copyright lines printed
        self.notice_text = None  # the notice or notice_file text, reflowed

    @property
    def gnu(self):
        return self.license.startswith(("GPL-", "LGPL-", "AGPL-", "GFDL-"))

    def credited_author(self):
        """Keep a distinct author even when Notice also lists a holder."""
        if self.by and self.gnu:
            for line in self.lines:
                name = re.sub(r"^\d{4}(?:-\d{4})? ", "", holder(line))
                if name == self.by.strip().lower():
                    return None
        return self.by


class Credits:
    """A loaded and checked credits.toml."""

    def __init__(self, path, package, parts, notice, contributors=()):
        self.path = path
        self.package = package
        self.parts = parts
        self.notice = notice
        self.contributors = list(contributors)


class Lines:
    """Line numbers in a TOML file, best effort: the line of a key in a table."""

    def __init__(self, text):
        self.lines = text.split("\n")

    def find(self, table, index=0, key=None):
        current, parts = None, -1
        start = None
        for number, raw in enumerate(self.lines, 1):
            line = raw.strip()
            if re.match(r"\[\[\s*part\s*\]\]", line):
                parts += 1
                current = ("part", parts)
            elif re.match(r"\[\s*package\s*\]", line):
                current = ("package", 0)
            elif line.startswith("["):
                current = (line, 0)
            if current != (table, index) and not (table is None and current is None):
                continue
            if start is None:
                start = number
            if key is None:
                return number
            if re.match(rf'"?{re.escape(key)}"?\s*=', line):
                return number
        return start

    def of(self, character, after):
        for number in range(max(after or 1, 1), len(self.lines) + 1):
            if character in self.lines[number - 1]:
                return number
        return after


def _license_error(spdx, where):
    """The error for a licence value that is not one SPDX id, an id WITH an
    exception, or a LicenseRef; or None."""
    if not isinstance(spdx, str) or not spdx.strip():
        return f'{where}: add license = "SPDX id"'
    words = spdx.split()
    if GNU_SHORTHAND.fullmatch(spdx.strip()) and spdx not in NAMES:
        guess = spdx_suggestion(spdx)
        tail = f'; did you mean "{guess}"?' if guess else ""
        return f'{where}: "{spdx}" is not an SPDX id{tail}'
    # SPDX writes its operators in capitals.
    operators = ("WITH", "OR", "AND")
    if any(
        w.strip("()").upper() in operators and w.strip("()") not in operators
        for w in words
    ):
        fixed = " ".join(
            w.upper() if w.strip("()").upper() in operators else w for w in words
        )
        return f'{where}: "{spdx}": write the operator in capitals, "{fixed}"'
    upper = [w.upper().strip("()") for w in words]
    if "OR" in upper:
        first = words[0].strip("()")
        return f'{where}: "{spdx}": write the licence you use, e.g. license = "{first}"'
    if "AND" in upper:
        return f'{where}: "{spdx}": make one part per licence'
    base, _, exception = spdx.partition(" WITH ")
    if LICENSE_REF.fullmatch(base):
        if exception:
            return (
                f'{where}: "{spdx}": WITH takes an SPDX id, not a LicenseRef; '
                f'write license = "{base}" and put the exception in its license_file'
            )
        return None
    if base not in NAMES:
        guess = spdx_suggestion(base)
        tail = f'; did you mean "{guess}"?' if guess else ""
        return f'{where}: "{base}" is not an SPDX id{tail}'
    if exception and exception not in EXCEPTIONS:
        guess = suggestion(exception, EXCEPTIONS, 0.6)
        tail = f'; did you mean "{guess}"?' if guess else ""
        return f'{where}: "{exception}" is not an SPDX exception{tail}'
    if not exception and spdx != spdx.strip():
        return f'{where}: "{spdx}" has spaces'
    return None


def _unknown(keys, allowed, report, table, index):
    for key in keys:
        if key in allowed:
            continue
        guess = KEY_ALIASES.get(key) if KEY_ALIASES.get(key) in allowed else None
        guess = guess or suggestion(key, allowed)
        tail = f'; did you mean "{guess}"?' if guess else ""
        report(table, index, key, None, f'unknown key "{key}"{tail}')


def load(path, *, kind=None, name=None, fixed_license=None, extra_parts=()):
    """The checked credits of `path`. `name` is the package's name, which no
    part may have. `fixed_license` is the only licence the package may have,
    and its licence when credits.toml names none.
    `extra_parts` are the parts the packer adds after the listed ones: dicts
    with the keys of a part, a license_file given as a path. Raises
    CreditsError naming the file, the line, the part and the key."""
    path = Path(path)
    label = str(path)
    try:
        data = path.read_bytes()
    except OSError as error:
        raise CreditsError(f"{label}: {error.strerror}") from None
    try:
        text = data.decode("utf-8-sig")
    except UnicodeDecodeError as error:
        raise CreditsError(
            f"{label}: not UTF-8 ({error.reason} at byte {error.start})"
        ) from None
    try:
        document = tomllib.loads(text)
    except tomllib.TOMLDecodeError as error:
        message = str(error)
        m = re.search(r"\s*\(at line (\d+), column \d+\)$", message)
        if m:
            raise CreditsError(
                f"{label}:{m.group(1)}: {message[: m.start()]}"
            ) from None
        raise CreditsError(f"{label}: {message}") from None
    lines = Lines(text)

    def report(table, index, key, where, message):
        number = lines.find(table, index, key)
        place = f"{label}:{number}" if number else label
        raise CreditsError(
            f"{place}: {where}: {message}" if where else f"{place}: {message}"
        )

    _unknown(document, ("package", "part"), report, None, 0)
    package = document.get("package")
    if not isinstance(package, dict):
        raise CreditsError(
            f'{label}: add a [package] table with copyright = ["YEAR HOLDER"]'
        )
    _unknown(package, PACKAGE_KEYS, report, "package", 0)
    parts = document.get("part", [])
    if not isinstance(parts, list) or not all(isinstance(p, dict) for p in parts):
        raise CreditsError(f"{label}: write each part as a [[part]] table")
    for index, part in enumerate(parts):
        _unknown(part, PART_KEYS, report, "part", index)

    folder = path.parent

    def check_strings(fields, table, index, where, keys):
        for key in keys:
            value = fields.get(key)
            if value is None:
                continue
            if key == "copyright":
                if not isinstance(value, list) or not all(
                    isinstance(v, str) and v.strip() for v in value
                ):
                    report(
                        table,
                        index,
                        key,
                        where,
                        'copyright is a list of lines, e.g. copyright = ["YEAR HOLDER"]',
                    )
                values = value
            elif not isinstance(value, str) or not value.strip():
                report(table, index, key, where, f"{key} is a string")
            else:
                values = [value]
            multiline = key == "notice"
            for v in values:
                if "\n" in v.strip() and not multiline:
                    report(table, index, key, where, f"{key} is one line")
                for c in v:
                    if c != "\n" and not drawable(c):
                        number = lines.of(c, lines.find(table, index, key))
                        place = f"{label}:{number}" if number else label
                        raise CreditsError(f"{place}: {where}: {character(c)}")

    def read(fields, key, table, index, where):
        named = fields.get(key)
        if named is None:
            return None
        file = Path(named) if fields.get("_root") else folder / named
        try:
            data = file.read_bytes()
        except OSError:
            report(table, index, key, where, f'{key} "{named}": no such file')
        shown_as = str(file) if fields.get("_root") else str(Path(label).parent / named)
        return file_text(data, shown_as)

    def notice_of(fields, table, index, where):
        """The notice or notice_file text, reflowed as a licence file is."""
        if fields.get("notice") is not None:
            return convert(fields["notice"].replace("\r\n", "\n")).strip("\n")
        return read(fields, "notice_file", table, index, where)

    # The package.
    check_strings(
        package,
        "package",
        0,
        "package",
        ("copyright", "license", "license_file", "notice", "notice_file"),
    )
    if not package.get("copyright"):
        report("package", 0, None, "package", 'add copyright = ["YEAR HOLDER"]')
    contributors = package.get("contributors", [])
    if not isinstance(contributors, list) or not all(
        isinstance(v, str) and v.strip() and "\n" not in v for v in contributors
    ):
        report(
            "package",
            0,
            "contributors",
            "package",
            'contributors is a list of names, e.g. contributors = ["name"]',
        )
    for v in contributors:
        for c in v:
            if not drawable(c):
                raise CreditsError(f"{label}: package: {character(c)}")
    spdx = package.get("license")
    if fixed_license:
        if spdx is not None and spdx != fixed_license:
            plural = KINDS.get(kind)
            subject = f"{plural} are" if plural else "the package is"
            report(
                "package",
                0,
                "license",
                "package",
                f'{subject} {fixed_license}; remove license = "{spdx}"',
            )
        spdx = fixed_license
    elif spdx is None:
        report("package", 0, None, "package", 'add license = "SPDX id"')
    error = _license_error(spdx, "package")
    if error:
        report("package", 0, "license", None, error)
    if package.get("notice") is not None and package.get("notice_file") is not None:
        report(
            "package",
            0,
            "notice_file",
            "package",
            "notice and notice_file exclude each other; keep one",
        )
    me = Part({**package, "name": None, "license": spdx}, lines.find("package"))
    notice = notice_of(package, "package", 0, "package")

    # The parts.
    names = set()
    checked = []
    listed = [(p, index, False) for index, p in enumerate(parts)]
    extras = [(dict(p, _root=True), None, True) for p in extra_parts]
    extra_names = {p.get("name") for p in extra_parts}
    for fields, index, extra in listed + extras:
        named = fields.get("name")
        where = f'part "{named}"' if isinstance(named, str) else f"part {index + 1}"
        if not isinstance(named, str) or not named.strip():
            report(
                "part",
                index,
                "name" if "name" in fields else None,
                where,
                'add name = "..."',
            )
        if not extra and named in extra_names:
            raise CreditsError(f'{label}: part "{named}": the packer adds this part')
        if name is not None and named == name:
            report("part", index, "name", where, "a part has the package's name")
        if named in names:
            report("part", index, "name", where, "another part has this name")
        names.add(named)
        check_strings(
            fields,
            "part",
            index,
            where,
            (
                "name",
                "by",
                "source",
                "used_for",
                "credit",
                "license",
                "copyright",
                "license_file",
                "notice",
                "notice_file",
            ),
        )
        if fields.get("notice") is not None and fields.get("notice_file") is not None:
            report(
                "part",
                index,
                "notice_file",
                where,
                "notice and notice_file exclude each other; keep one",
            )
        used = fields.get("used_for")
        if used and used.lower().startswith("used for"):
            report(
                "part",
                index,
                "used_for",
                where,
                f'used_for "{used}": leave out "Used for"',
            )
        if fields.get("license") is None:
            report("part", index, None, where, 'add license = "SPDX id"')
        error = _license_error(fields["license"], where)
        if error:
            report("part", index, "license", None, error)
        part = Part(fields, lines.find("part", index), extra)
        checked.append((part, fields, index, where))

    # Licence texts and copyright lines.
    everyone = [(me, package, 0, "package", "package")] + [
        (p, f, i, w, "part") for p, f, i, w in checked
    ]
    ids = [me.license] + [p.license for p, _, _, _ in checked]
    for entry, fields, index, where, table in everyone:
        own = read(fields, "license_file", table, index, where)
        if table == "part":
            entry.notice_text = notice_of(fields, table, index, where)
        if own is not None:
            entry.text = own
            entry.heading = license_name(entry.license)
            entry.titled = file_titled(own.partition("\n\n")[0], entry.license)
        else:
            # Only a part shares a text; the package shows its own.
            target = None
            for other in ids if table == "part" else ():
                if other in SHARES.get(entry.license, ()) and other in BUNDLED:
                    target = other
                    break
            spdx = target or entry.license
            if spdx not in BUNDLED:
                report(
                    table,
                    index,
                    "license",
                    where,
                    f"{shown(entry.license)} has no bundled text; "
                    'add license_file = "path/to/the licence file"',
                )
            entry.shares = target
            entry.text = bundled(BUNDLED[spdx])
            entry.heading = TEXT_NAMES[BUNDLED[spdx]]
            entry.titled = BUNDLED[spdx] in TITLED
        in_file = set()
        if own is not None:
            in_file = {
                holder(line)
                for line in own.split("\n")
                if COPYRIGHT_MARK.match(line.lstrip())
            }
        base = entry.license.partition(" WITH ")[0]
        if (
            not entry.copyright
            and not in_file
            and table == "part"
            and base not in NO_NOTICE
        ):
            report(
                table,
                index,
                "license",
                where,
                f"{shown(base)} needs the holder's copyright line; "
                'add copyright = ["YEAR HOLDER"]',
            )
        entry.lines = [
            copyright_line(v)
            for v in entry.copyright
            if holder(copyright_line(v)) not in in_file
        ]
    # A text is titled when its first paragraph is a title for the licence of
    # any entry that shows it, whatever the parts' order. Its entries take the
    # heading of the licence the title names.
    shared = {}
    for entry, *_ in everyone:
        shared.setdefault(entry.text, []).append(entry)
    for text, group in shared.items():
        named = next((e for e in group if e.titled), None)
        for entry in group:
            if named:
                entry.heading = named.heading
            entry.title, entry.body = split_title(
                text, entry.heading, named is not None
            )
            entry.titled = entry.body != text
    return Credits(path, me, [p for p, _, _, _ in checked], notice, contributors)


def title_key(text):
    """A licence title reduced to compare titles: casefolded, without a
    leading "the", a trailing parenthetical, quoted words such as "New" or
    "Revised", commas, "version" or "v" before a number, or a ".0" after
    one, with spaces collapsed."""
    text = " ".join(text.casefold().split())
    text = re.sub(r"^the\s+", "", text)
    text = re.sub(r"\s*\([^()]*\)$", "", text)
    text = re.sub(r'\s*"[^"]*"(?:\s+or\s+"[^"]*")*', "", text)
    text = text.replace(",", "")
    text = re.sub(r"\bv(?:ersion)?\s*(?=\d)", "", text)
    text = re.sub(r"(\d)\.0\b", r"\1", text)
    return " ".join(text.split())


def file_titled(first, spdx):
    """Whether a licence file whose first paragraph is `first` starts with a
    title: a line of at most MAX_TITLE characters that names licence `spdx`,
    or the bundled text's title paragraph."""
    base = spdx.partition(" WITH ")[0]
    names = {license_name(spdx), NAMES.get(base, shown(base))}
    name = BUNDLED.get(base)
    if name in TITLED:
        title = bundled(name).partition("\n\n")[0]
        if title_key(first) == title_key(title):
            return True
        names.add(title.split("\n")[0])
    if "\n" in first or len(first) > MAX_TITLE:
        return False
    return title_key(first) in {title_key(n) for n in names}


def split_title(text, heading, titled):
    """A text's title and the rest of it: its first paragraph and the rest
    when `titled`, else `heading` and the whole text."""
    title, _, body = text.partition("\n\n")
    return (title, body) if titled and body else (heading, text)


def files(path):
    """The files credits.toml at `path` names, relative to it, for a build to
    depend on; [] when it cannot be read."""
    try:
        document = tomllib.loads(Path(path).read_text(encoding="utf-8-sig"))
    except (OSError, ValueError):
        return []
    tables = [document.get("package")] + list(document.get("part") or [])
    named = []
    for table in tables:
        if isinstance(table, dict):
            for key in FILE_KEYS:
                value = table.get(key)
                if isinstance(value, str) and value and value not in named:
                    named.append(value)
    return named


def sentence(text):
    text = text.strip()
    return text if text.endswith((".", "!", "?")) else text + "."


def _label(entry):
    """A part's licence as the pages show it."""
    text = shown(entry.license)
    if entry.shares and entry.shares != entry.license:
        text += f", used here under {shown(entry.shares)}"
    return text


def notice_page(credits, *, kind, name, project, repository=None):
    """The Notice page's bytes. The page does not show `kind`, `name` or
    `project`."""
    me = credits.package
    paragraphs = []
    if me.lines:
        paragraphs.append("\n".join(me.lines))
    paragraphs.append(
        f"{shown(me.license)}. Provided as is, without warranty of any kind."
    )
    if repository:
        where = re.sub(r"^[a-z]+://", "", repository).rstrip("/")
        paragraphs.append(f"Source: {where}")
    if credits.contributors:
        paragraphs.append("\n".join(["Contributors:", *credits.contributors]))
    if credits.notice:
        paragraphs.append(credits.notice)
    for part in credits.parts:
        by = part.credited_author()
        label = part.credit or (f"{part.name} by {by}" if by else part.name)
        sentences = []
        if not part.credit:
            if part.source:
                sentences.append(sentence(f"Source: {part.source}"))
            if part.used_for:
                sentences.append(sentence(f"Used for {part.used_for}"))
        sentences.append(_label(part) + ".")
        notice = part.notice_text.split("\n\n") if part.notice_text else []
        if part.gnu and part.lines:
            heading = "\n".join([label, *part.lines])
            gap = "\n\n" if len(sentences) > 1 else "\n"
            paragraphs.append(heading + gap + "\n".join(sentences))
            paragraphs.extend(notice)
        else:
            paragraphs.append(" ".join([sentence(label), *sentences, *notice[:1]]))
            paragraphs.extend(notice[1:])
    paragraphs.append("The licence texts are on the Licence page.")
    page = ("\n\n".join(paragraphs) + "\n").encode()
    if len(page) > MAX_NOTICE:
        raise CreditsError(
            f"Notice page: {len(page):,} bytes, at most {MAX_NOTICE:,}: "
            "shorten the package notice or a part's notice"
        )
    return page


def joined(names):
    """Names as one phrase: "A", "A and B", "A, B and C"."""
    return names[0] if len(names) == 1 else ", ".join(names[:-1]) + " and " + names[-1]


class Section:
    def __init__(self, entry):
        self.heading = entry.heading  # for "(continued)" and error messages
        self.title = entry.title
        self.titled = entry.titled
        self.text = entry.text
        self.body = entry.body
        self.size = len(entry.text.encode())
        self.first = None  # name for a moved file
        self.entries = []  # (name, lines)
        self.headings = []  # each entry's licence name, once, in file order
        self.moved = None  # the file the text went to

    def add(self, label, entry):
        """Adds an entry. A titled entry gives an untitled section its title,
        body and heading. An untitled text's heading names every licence of
        its entries."""
        if self.first is None:
            self.first = label
        if not entry.gnu:
            self.entries.append((label, entry.lines))
        if entry.titled and not self.titled:
            self.titled = True
            self.title, self.body, self.heading = entry.title, entry.body, entry.heading
        if entry.heading not in self.headings:
            self.headings.append(entry.heading)
        if not self.titled:
            self.heading = self.title = joined(self.headings)

    def header(self):
        """The title, then each name with its copyright lines."""
        return [self.title] + [
            "\n".join([name] + lines) for name, lines in self.entries
        ]


def _slug(name):
    return re.sub(r"[^a-z0-9]+", "-", name.lower()).strip("-") or "text"


def sections(credits, name):
    """The Licence page's sections in page order. A part without a copyright
    value on the package's text has no entry: its name would stand alone above
    the text's own copyright line."""
    found = {}
    entries = [(name, credits.package)] + [
        (p.name, p)
        for p in credits.parts
        if p.copyright or p.text != credits.package.text
    ]
    for label, entry in entries:
        found.setdefault(entry.text, Section(entry)).add(label, entry)
    for text, brought in BROUGHT.items():
        if bundled(text) in found and bundled(brought) not in found:
            gpl = Part({}, None)
            gpl.heading, gpl.text = TEXT_NAMES[brought], bundled(brought)
            gpl.title, gpl.body = split_title(gpl.text, gpl.heading, brought in TITLED)
            gpl.titled = brought in TITLED
            found[gpl.text] = Section(gpl)
    return sorted(
        found.values(), key=lambda s: (s.text != credits.package.text, s.size)
    )


class Oversize(CreditsError):
    """A paragraph larger than a part, of `section`."""

    def __init__(self, section, size):
        super().__init__(
            f"Licence page: a paragraph of {section.heading} is {size:,} bytes, "
            f"at most {PART_BYTES:,}"
        )
        self.section = section


def _paginate(units):
    """The page's parts: each unit (section, paragraphs, continues, ruled)
    whole in one part. A ruled unit gets RULE_LINE first unless it starts a
    part; a unit that continues a section in a new part gets the section's
    heading with "(continued)" first when both fit the part. The last part counts the page's line
    end, so no part with its line end passes PART_BYTES."""
    parts, size = [[]], 0

    def joined(paragraphs, ruled, end):
        block = "\n\n".join(paragraphs)
        if ruled and parts[-1]:
            block = f"{RULE_LINE}\n{block}"
        return block, len(block.encode()) + (2 if parts[-1] else 0) + end

    for number, (section, paragraphs, continues, ruled) in enumerate(units, 1):
        end = 1 if number == len(units) else 0
        block, need = joined(paragraphs, ruled, end)
        if size + need > PART_BYTES and parts[-1]:
            parts.append([])
            size = 0
            block, need = joined(paragraphs, ruled, end)
            heading = f"{section.heading} (continued)"
            # A paragraph that fits a part alone leaves out the heading.
            if continues and len(heading.encode()) + 2 + need <= PART_BYTES:
                parts[-1].append(heading)
                size = len(heading.encode())
                block, need = joined(paragraphs, ruled, end)
        if size + need > PART_BYTES:
            raise Oversize(section, len(block.encode()))
        parts[-1].append(block)
        size += need
    return parts


def _units(ordered):
    units = []
    for section in ordered:
        header = section.header()
        if section.moved:
            units.append(
                (section, header + [f"Licence text: {section.moved}"], False, True)
            )
            continue
        body = section.body.split("\n\n")
        # The header block stays whole, with the body's first paragraph.
        units.append((section, header + body[:1], False, True))
        units += [(section, [p], True, False) for p in body[1:]]
    return units


def license_page(credits, *, name, move_texts=False, warn=None):
    """The Licence page's bytes and the files moved out of it, by name. With
    `move_texts`, a text with a paragraph larger than a part moves to a file,
    and a page past MAX_LICENSE or PARTS parts moves the largest texts to
    files, the package's own last; `warn` hears each move. Without it such a
    page is an error."""
    me = credits.package
    ordered = sections(credits, name)
    own = next(s for s in ordered if s.text == me.text)
    moved = {}
    while True:
        try:
            parts = _paginate(_units(ordered))
        except Oversize as error:
            if not move_texts or error.section.moved:
                raise CreditsError(
                    f"{error}: add blank lines to its licence file, or remove the part"
                ) from None
            move(error.section, str(error), moved, warn)
            continue
        page = PART_BREAK.join("\n\n".join(p) for p in parts) + "\n"
        total = len(page.encode())
        if total <= MAX_LICENSE and len(parts) <= PARTS:
            return page.encode(), moved
        if total > MAX_LICENSE:
            why = f"Licence page: {total:,} bytes, at most {MAX_LICENSE:,}"
        else:
            why = (
                f"Licence page: {total:,} bytes in {len(parts)} parts, at most {PARTS}"
            )
        waiting = [s for s in ordered if not s.moved]
        if not move_texts or not waiting:
            raise CreditsError(f"{why}: remove a part or split the package")
        waiting.sort(key=lambda s: (s is own, -s.size))
        move(waiting[0], why, moved, warn)


def move(section, why, moved, warn):
    """Moves `section`'s text to a file in `moved`; `warn` hears why."""
    first = section.first or section.heading
    file = f"COPYING.{_slug(first)}"
    while file in moved:
        file += "-2"
    section.moved = file
    moved[file] = ("\n\n".join(section.header() + [section.body]) + "\n").encode()
    if warn:
        warn(f"{why}: {first}'s text is {section.size:,} bytes; written as {file}")


def render(
    path,
    *,
    kind,
    name,
    project,
    repository=None,
    fixed_license=None,
    extra_parts=(),
    move_texts=False,
    warn=None,
):
    """The Notice page, the Licence page and the files moved out of it."""
    credits = load(
        path, kind=kind, name=name, fixed_license=fixed_license, extra_parts=extra_parts
    )
    notice = notice_page(
        credits, kind=kind, name=name, project=project, repository=repository
    )
    licence, moved = license_page(credits, name=name, move_texts=move_texts, warn=warn)
    return notice, licence, moved


def check(
    path,
    *,
    kind=None,
    name="Package",
    project="RepriseOS",
    repository=None,
    fixed_license=None,
    extra_parts=(),
    warn=None,
):
    """Runs every check over `path`; raises CreditsError. An extension's
    licence is GPL-3.0-only."""
    if kind == "extension":
        fixed_license = fixed_license or EXTENSION_LICENSE
    render(
        path,
        kind=kind,
        name=name,
        project=project,
        repository=repository,
        fixed_license=fixed_license,
        extra_parts=extra_parts,
        move_texts=kind in ("game", "app"),
        warn=warn,
    )


def manifest_field(directory, key):
    """A field of the manifest.toml beside a credits.toml, or None."""
    manifest = Path(directory) / "manifest.toml"
    if not manifest.exists():
        return None
    return tomllib.loads(manifest.read_text(encoding="utf-8")).get(key)


def write_files(
    path,
    *,
    kind=None,
    name=None,
    repository=None,
    out=None,
    check_only=False,
    license=None,
):
    """Writes NOTICE, LICENSE and the texts moved out of the Licence page into
    `out` (the credits.toml's folder). The name and repository come from the
    manifest.toml beside the credits.toml. With `check_only` nothing is written;
    the differing files are returned."""
    path = Path(path)
    out = Path(out or path.parent)
    name = name or manifest_field(path.parent, "name")
    repository = repository or manifest_field(path.parent, "repository")
    if not name:
        raise CreditsError(f"{path}: pass --name or add a manifest.toml with a name")
    fixed = license or (EXTENSION_LICENSE if kind == "extension" else None)
    notice, licence, moved = render(
        path,
        kind=kind,
        name=name,
        project="RepriseOS",
        repository=repository,
        fixed_license=fixed,
        move_texts=kind in ("game", "app"),
    )
    notice = notice.replace(
        b"The licence texts are on the Licence page.",
        b"The licence texts are in the LICENSE file.",
    )
    files = {"NOTICE": notice, "LICENSE": licence.replace(PART_BREAK.encode(), b"\n\n")}
    files.update(moved)
    stale = []
    for file, data in files.items():
        target = out / file
        if not target.exists() or target.read_bytes() != data:
            stale.append(str(target))
            if not check_only:
                out.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)
    return stale


def main():
    import argparse

    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    commands = parser.add_subparsers(dest="command", required=True)
    for command in ("check", "pages"):
        sub = commands.add_parser(command, help=f"{command} a credits.toml")
        sub.add_argument("credits", type=Path, metavar="credits.toml")
        sub.add_argument("--kind", choices=sorted(KINDS), required=command == "pages")
        sub.add_argument("--name", default="Package")
        sub.add_argument("--repository")
    write_ = commands.add_parser(
        "write", help="write NOTICE and LICENSE beside a credits.toml"
    )
    write_.add_argument("credits", type=Path, metavar="credits.toml")
    write_.add_argument("--kind", choices=sorted(KINDS))
    write_.add_argument("--license", help="the package licence an SPDX id fixes")
    write_.add_argument("--name")
    write_.add_argument("--repository")
    write_.add_argument("--out", type=Path)
    write_.add_argument("--check", action="store_true", help="fail when a file differs")
    convert_ = commands.add_parser("convert", help="print a licence text reflowed")
    convert_.add_argument("upstream", type=Path)
    args = parser.parse_args()
    try:
        if args.command == "convert":
            sys.stdout.write(convert(args.upstream.read_text(encoding="utf-8")))
            return 0
        if args.command == "write":
            stale = write_files(
                args.credits,
                kind=args.kind,
                name=args.name,
                repository=args.repository,
                out=args.out,
                check_only=args.check,
                license=args.license,
            )
            for file in stale:
                print(("out of date: " if args.check else "wrote ") + file)
            return 1 if stale and args.check else 0
        warn = lambda message: print(f"warning: {message}", file=sys.stderr)  # noqa: E731
        if args.command == "check":
            check(
                args.credits,
                kind=args.kind,
                name=args.name,
                repository=args.repository,
                warn=warn,
            )
            return 0
        fixed = EXTENSION_LICENSE if args.kind == "extension" else None
        notice, licence, moved = render(
            args.credits,
            kind=args.kind,
            name=args.name,
            project="RepriseOS",
            repository=args.repository,
            fixed_license=fixed,
            move_texts=args.kind in ("game", "app"),
            warn=warn,
        )
        sys.stdout.write(
            notice.decode() + "\n" + licence.decode().replace(PART_BREAK, "\n\n")
        )
        for file, data in moved.items():
            sys.stdout.write(f"\n{file}:\n{data.decode()}")
    except (OSError, CreditsError) as error:
        sys.exit(f"credits: {error}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
