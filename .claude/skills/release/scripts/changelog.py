"""The CHANGELOG.md entry and the GitHub Release body of a final release.

The notes file (Step 4 of the release skill) has the full release body. The
section "### Changes since <last_beta>:" goes only into the GitHub Release:
CHANGELOG.md has no BETAs, so its entry has the full list only.

  add  <tag> <day> <notes>   add the entry for <tag> on top of CHANGELOG.md
  body <tag> <notes>         print the release body: the entry of <tag> from
                             CHANGELOG.md (read from stdin), with the
                             "Changes since" section of <notes> put back
                             after the last ### section, before the
                             "**Full Changelog**" line

Run it with `python3 -I`.
"""

import sys

SINCE = "### Changes since "
FULL = "**Full Changelog**"
URL = "https://github.com/ClickHouse/clickhouse-odbc/releases/tag/"


def split_since(text):
    """Return (the text without the "Changes since" section, the section)."""
    lines = text.strip().splitlines(keepends=True)
    start = next((i for i, l in enumerate(lines) if l.startswith(SINCE)), None)
    if start is None:
        return "".join(lines), ""
    # The section ends at the next ### section, at the "**Full Changelog**" line
    # (a final release has the section last), or at the end of the notes.
    end = next(
        (i for i in range(start + 1, len(lines)) if lines[i].startswith(("### ", FULL))),
        len(lines),
    )
    return "".join(lines[:start] + lines[end:]), "".join(lines[start:end])


def add(tag, day, notes):
    path = "CHANGELOG.md"
    text = open(path).read()
    if f"## [{tag}](" in text:
        sys.exit(f"STOP: CHANGELOG.md has an entry for {tag}")
    entry, _ = split_since(open(notes).read())
    head = f"## [{tag}]({URL}{tag}) - {day}"
    i = text.index("\n## [") + 1
    open(path, "w").write(text[:i] + head + "\n\n" + entry.strip() + "\n\n" + text[i:])


def body(tag, notes):
    out, on = [], False
    for line in sys.stdin:
        if line.startswith("## ["):
            if on:
                break
            on = line.startswith(f"## [{tag}](")
            continue
        if on:
            out.append(line)
    entry = "".join(out).strip()
    if not entry:
        sys.exit(f"STOP: no entry for {tag} in CHANGELOG.md")
    _, since = split_since(open(notes).read())
    if since:
        i = entry.find("\n" + FULL)
        if i < 0:
            sys.exit("STOP: the entry has no '**Full Changelog**' line")
        entry = entry[: i + 1] + since.rstrip() + "\n\n" + entry[i + 1 :]
    sys.stdout.write(entry + "\n")


if __name__ == "__main__":
    cmd, args = sys.argv[1], sys.argv[2:]
    if cmd == "add" and len(args) == 3:
        add(*args)
    elif cmd == "body" and len(args) == 2:
        body(*args)
    else:
        sys.exit(__doc__)
