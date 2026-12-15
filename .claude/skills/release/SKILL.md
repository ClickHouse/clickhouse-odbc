---
name: release
description: >
  Drive a release of the ClickHouse ODBC driver (`ClickHouse/clickhouse-odbc`)
  end to end: collect the changes since the last release, propose the version,
  write the release notes, open the PR with the version bump and the
  `CHANGELOG.md` entry, create the draft GitHub Release on the tested commit, watch the Linux, macOS and Windows signing
  builds that attach the assets, check the assets, and check the follow-ups
  (docs sync, the Homebrew bump). Also covers BETA prereleases
  (`v1.7.0-beta.1`), which are candidates for their final release (`v1.7.0`).
  Use this skill when the task is to "release", "cut a release", "prepare the
  next release", "publish a new version", "ship" the driver, or to make a BETA.
  The agent pauses at the human gates: the version, the review of the notes,
  the approval and merge of the PR, and the publish.
---

# Releasing the ClickHouse ODBC driver

This skill is the source of truth for the release process of this repository.

## How a release works

- **Version.** One place sets it: the `project(... VERSION ...)` line in
  `CMakeLists.txt`. The format is `MAJOR.MINOR.PATCH` (semver), for example
  `1.7.0`. CMake, the Windows `FILEVERSION` and the MSI version accept numbers
  only. The Windows version resource gets `MAJOR.MINOR.PATCH.0`.
- **No date.** Releases up to v1.6.0.20261116 had a fourth part with the date
  (`MAJOR.MINOR.PATCH.YYYYMMDD`). The date did not fit the 16-bit fields of the
  Windows `FILEVERSION`: the v1.6.0 DLLs show `1.6.0.10492`. Do not add a date
  again. The old tags keep their names.
- **Tag.** `v<version>` for a final release (`v1.7.0`), and
  `v<version>-beta.<N>` for a BETA (`v1.7.0-beta.1`). The GitHub Release makes
  the tag when it is published. Nobody pushes tags by hand. If the tag exists
  already, GitHub ignores the target of the release and uses the existing tag.
- **The tag must match the version.** The release workflows give the tag to
  CMake (`CH_ODBC_RELEASE_TAG`, see `cmake/version.cmake`). CMake stops when the
  tag is not `v<VERSION>` or `v<VERSION>-beta.<N>`. Then the release has no
  assets. For a BETA, CMake adds the suffix (`-beta.1`) to the version that
  users see: `SQL_DRIVER_VER`, the User-Agent, the version strings of the DLLs,
  `INSTALL.md`, and the file names of the packages. The numeric versions
  (`FILEVERSION`, the MSI version) stay `1.7.0.0` and `1.7.0`.
- **Tags are permanent.** The ruleset `enforce-tag-floor` blocks the deletion of
  `v*` tags and their non-fast-forward updates. We cannot see its bypass list,
  and the maintainers cannot bypass it (`current_user_can_bypass: never`).
  Treat a published tag as permanent. A tag on the wrong commit needs a new
  version or a new BETA number.
- **`CHANGELOG.md`.** It has one entry for each final release, newest first.
  The entry is the text of the GitHub Release without the section
  `### Changes since <last_beta>:`, under the heading
  `## [<tag>](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/<tag>) - <YYYY-MM-DD>`.
  The release PR of a final release adds the entry (see
  [Step 5](#step-5--open-the-pr)), so that the reviewer approves the notes and
  the version together. Then the body of the GitHub Release comes from the
  file. Other PRs do not change the file, and there is no "Unreleased"
  section.
  - BETAs get no entry. Their notes exist only in their GitHub Release.
  - The section `### Changes since <last_beta>:` is only in the GitHub Release:
    it helps the testers of the BETA, but the file has no BETAs.
  - `packaging/Changelog.txt` and `packaging/debian/changelog` are not
    maintained. Do not change them.
- **Assets.** Publishing a release starts three workflows. Each has a `publish`
  job that attaches assets to the release. `X.Y.Z` is the version; a BETA has
  `X.Y.Z-beta.N` in the Windows file names and in the tarballs.

  | Workflow | Asset | v1.6.0 size | v1.6.0 time |
  |---|---|---|---|
  | `WindowsSigning.yml` | `clickhouse-odbc-X.Y.Z-win64.msi` | 2.2 MB | 10 min |
  | `WindowsSigning.yml` | `clickhouse-odbc-X.Y.Z-win64-manual-install.zip` | 1.9 MB | 10 min |
  | `Linux.yml` | `clickhouse-odbc-linux-Clang-UnixODBC-Release.zip` | 54 MB | 29 min |
  | `macOS.yml` | `clickhouse-odbc-macos-AppleClang-UnixODBC-Release.zip` | 19 MB | 45 min |

  The Linux and macOS `publish` jobs need the full test matrix to pass. Only the
  jobs against the `head` server build can fail without a block. The release is
  public without assets until these jobs finish.
- **Test a release build without a release.** `Linux.yml`, `macOS.yml` and
  `WindowsSigning.yml` take the input `release_tag` on a manual run. The run
  builds as for that tag and publishes nothing:
  `gh workflow run WindowsSigning.yml --ref <branch> -f release_tag=v1.7.0-beta.1`.
- **Also on publish.** `docs_sync.yml` opens a docs PR in `ClickHouse/ClickHouse`
  (final releases only). A bump PR in `Homebrew/homebrew-core` comes some time
  later (final releases only).
- **`master` rules.**
  - A PR needs one approval from another maintainer. The approval must come
    after the last push.
  - A push to the PR dismisses the approvals. So do not push to the bump PR or
    the release PR after it is approved.
  - The organization workflow `ai-gate-required.yml` must pass. Bump PRs get an
    approval from `security-ai-gate-reviewer` (see #613). It also approved
    #786, which changed only `CHANGELOG.md`.

## Who does what

The agent does the work. The human decides at four gates:

1. The version number, and whether a BETA comes first.
2. The review of the release notes. For a final release, the reviewer of the
   release PR also reviews them in `CHANGELOG.md`.
3. The approval and merge of the bump PR or the release PR. Another maintainer
   approves.
4. The publish.

The agent never does these things:

- Merge a PR, or approve one.
- Publish the release, unless the human says "publish" for this release.
- Push, delete or move a tag.
- Delete a release or its assets.
- Comment on, open or close PRs and issues in other repositories
  (`Homebrew/homebrew-core`, `ClickHouse/ClickHouse`), unless the human asks.
- Change repository or organization secrets.

## The three kinds of release

| Kind | Tag | PR | Target commit |
|---|---|---|---|
| First BETA of a version | `v1.7.0-beta.1` | the bump PR: the `VERSION` line only | the merge commit of the bump PR |
| Next BETA (fixes after a BETA) | `v1.7.0-beta.2` | none, `VERSION` is `1.7.0` already | `origin/$branch` at Step 2 |
| Final release | `v1.7.0` | the release PR: the `CHANGELOG.md` entry, and the `VERSION` line when no BETA came before | the merge commit of the release PR |

A final release after BETAs must have the code of the last BETA: that code is
the one that users tested. The release PR adds only the `CHANGELOG.md` entry,
so its merge commit has the same code, if no other PR merged to `master` after
the last BETA. Step 7 checks this. If fixes are needed, they go to `master` and
into a next BETA first. If code changed after the last BETA and the human wants
the final release anyway, say that this code was not tested as a BETA, and wait
for an explicit OK.

## The state file

A release takes days, and the Bash tool keeps no shell variables from one call
to the next. Keep the values of the release in a state file in the Git
directory. Every worktree of the repository sees it, and Git ignores it:

```bash
state="$(git rev-parse --path-format=absolute --git-common-dir)/odbc-release.env"
```

- Write a value with `printf '%s=%q\n' <name> "<value>" >> "$state"`.
- Start each step with `. "$state"`, then check the values that the step needs
  with `: "${tag:?}"`. A missing value then stops the step with an error,
  instead of an empty value in a Git range.

| Value | Set in | Meaning |
|---|---|---|
| `kind` | Step 1 | `final` or `beta` |
| `branch` | Step 1 | the branch of the release: `master`, or the branch of a BETA |
| `prev` | Step 1 | the tag of the previous final release |
| `last_beta` | Step 1 | the tag of the latest BETA of this version, if there is one |
| `base` | Step 2 | the commit of `origin/$branch` when the changes were collected |
| `ver` | Step 3 | the approved version, `MAJOR.MINOR.PATCH` |
| `tag` | Step 3 | the tag of this release: `v$ver` or `v$ver-beta.<N>` |
| `notes` | Step 4 | the path of the notes file (Step 7 sets it to the release body from `CHANGELOG.md` for a final release) |
| `pr` | Step 5 | the number of the bump PR or the release PR (empty for a next BETA) |
| `sha` | Step 7 | the target commit of the release |

## Step 1 — Preflight

```bash
git fetch origin --tags
state="$(git rev-parse --path-format=absolute --git-common-dir)/odbc-release.env"
cat "$state" 2>/dev/null
```

- If the state file exists, show it to the human. It can belong to a release in
  progress. Continue that release, or move the file to `odbc-release.env.old`
  when the human says so.
- Ask the human for the kind (`final` or `beta`). A BETA can come from another
  branch than `master` (see [BETA prereleases](#beta-prereleases)). Then write
  `kind` and `branch` to the state file.
- Find the previous final release and write it to the state file as `prev`.
  The notes of a BETA also start from the previous final release, because they
  are the notes of the coming final release:
  ```bash
  gh release list --exclude-drafts --exclude-pre-releases --limit 1 --json tagName -q '.[0].tagName'
  ```
- Find the BETAs of the coming version, and write the latest one to the state
  file as `last_beta`:
  ```bash
  git tag --list 'v*-beta.*' --sort=-v:refname | head -5
  ```
- Check that the push CI of the HEAD commit of `origin/$branch` passed: Linux,
  macOS, Windows, Sanitizer and Coverage. If a run failed or is still running,
  stop and report it:
  ```bash
  gh run list --commit "$(git rev-parse "origin/$branch")" --event push \
    --json workflowName,status,conclusion --jq '.[] | "\(.workflowName) \(.status) \(.conclusion)"'
  ```
- Check that no draft release exists. If one exists, ask the human whether to
  reuse it:
  ```bash
  gh release list --json tagName,isDraft --jq '.[] | select(.isDraft) | .tagName'
  ```
- **Final release only:** check that the repository can read the secrets of the
  docs sync. On v1.6.0.20261116, `docs_sync.yml` failed because they were
  missing:
  ```bash
  gh api --paginate repos/ClickHouse/clickhouse-odbc/actions/organization-secrets --jq '.secrets[].name' \
    | grep -E '^WORKFLOW_AUTH_PUBLIC_(APP_ID|PRIVATE_KEY)$'
  ```
  If the command shows fewer than two names, tell the human now. An
  organization admin must give the repository access to
  `WORKFLOW_AUTH_PUBLIC_APP_ID` and `WORKFLOW_AUTH_PUBLIC_PRIVATE_KEY`. The
  release does not need the docs sync, so this does not stop the release.
- Ignore the tags that start with `test-release`. They come from workflow tests
  and have no release.

## Step 2 — Collect the changes

Write down the commit that you collect from, then list every commit on
`$branch` since the previous final release, with its merged PRs:

```bash
. "$state"; : "${branch:?}" "${prev:?}"
base=$(git rev-parse "origin/$branch")
printf '%s=%q\n' base "$base" >> "$state"
git log --first-parent --format='%H %s' "$prev..$base" | while read -r c s; do
  n=$(gh api "repos/ClickHouse/clickhouse-odbc/commits/$c/pulls" \
        --jq '[.[] | select(.merged_at != null) | .number] | join(",")')
  echo "${c:0:9} ${n:-NO-PR} $s"
done
```

- A commit with `NO-PR` was pushed without a PR. A commit with several PR
  numbers needs a choice. Add both cases to the open questions.
- For a next BETA or a final release after BETAs, also list the commits since
  the last BETA: `git log --first-parent --format='%h %s' "$last_beta..$base"`.
  They go into the "Changes since" list of Step 4.

For each PR, read the title, the body, the author and the issues it closes:

```bash
gh pr view <n> --json number,title,author,body,closingIssuesReferences,files
```

- Some PR bodies have a section for the release notes, for example
  "Behaviour changes (for release notes)" in #598. Use it.
- Find the issue that each PR fixes. The PR may close it or only name it. If an
  issue is fixed but still open, add it to the open questions. Do not close it.
- Find the external contributors. An author is external when this command
  fails. Bots are not contributors:
  ```bash
  gh api "orgs/ClickHouse/members/<login>" --silent && echo member || echo external
  ```
- Sort each PR into one group:
  - **Users see it:** a new feature, a fix, a behaviour change, a dependency
    update, or a change to the packages. These go into the notes.
  - **Users do not see it:** CI only, tests only, repository maintenance, or a
    contributor policy. These go into the list of left-out PRs, each with a
    one-line reason.

## Step 3 — Propose the version (gate 1)

- **Minor:** the release has a new feature, a new connection parameter, a
  behaviour change that users can see, or a large internal change, such as a
  replaced HTTP client.
- **Patch:** the release has bug fixes only.
- **Major:** only when the human asks for it.
- **A BETA first:** propose one when the release has risky changes, for example
  a replaced HTTP client or a new Unicode conversion.
- A next BETA or a final release after BETAs keeps the version of the BETAs.

Tell the human the version, the tag and the reason in one or two sentences.
Wait for an OK. Then check them and write them to the state file:

```bash
ver=1.7.0             # the approved version
tag="v$ver-beta.1"    # a BETA: the next free number; a final release: tag="v$ver"
[[ $ver =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || echo "STOP: the version must be MAJOR.MINOR.PATCH"
printf '%s\n' "$tag" | grep -Eqx "v${ver//./\\.}(-beta\.[1-9][0-9]*)?" || echo "STOP: the tag must be v$ver or v$ver-beta.<N>"
git ls-remote --exit-code --tags origin "refs/tags/$tag" && echo "STOP: the tag $tag exists"
printf '%s=%q\n' ver "$ver" tag "$tag" >> "$state"
```

If a check prints `STOP`, do not continue. Tell the human.

## Step 4 — Write the notes

Write the notes to a file outside the repository, and write its path to the
state file as `notes`. Use v1.5.4.20260708, v1.5.5.20260810 and v1.6.0.20261116
as examples (`gh release view <tag> --json body -q .body`, or their entries in
`CHANGELOG.md`). Do not create the draft release yet: Step 7 creates it on the
target commit.

The notes have this format, in this order:

1. For a BETA only: the BETA block of [BETA prereleases](#beta-prereleases).
2. One short paragraph about the main themes of the release.
3. A `> [!IMPORTANT]` block, only if users must act or will see different
   behaviour. Keep it short.
4. For a next BETA only: a section `### Changes since <last_beta>:` with the
   changes from Step 2. The testers of the BETA read it first. The same
   changes are also in the sections of item 5.
5. The sections `### New features:`, `### Fixed bugs:` and `### Other changes:`.
   Leave out an empty section. They cover all changes since `<prev>`.
6. One bullet per change, written for users. End each bullet with the full
   GitHub URL. Link the issue if the PR fixes one, otherwise link the PR. Add
   `(thanks @handle)` after the URL for an external contributor.
7. For a final release after BETAs: the section
   `### Changes since <last_beta>:` with the changes from Step 2, after the
   sections of item 5. Most users of a final release did not use the BETA, so
   the section comes last (v1.7.0 did this). It goes only into the GitHub
   Release, not into `CHANGELOG.md`.
8. The last line:
   `**Full Changelog**: https://github.com/ClickHouse/clickhouse-odbc/compare/<prev>...<tag>`

The file has no `##` heading: Step 5 adds the heading in `CHANGELOG.md`.

Rules for the notes:

- Every bullet must match a real PR. Do not invent changes, issue numbers or
  contributors.
- Use plain, short words, in the tone of the earlier releases. Do not use
  marketing language.
- `<prev>` is the previous final release from Step 1. Earlier releases did not
  follow one rule: v1.5.2.20260217 compared from the BETA before it, and
  v1.5.0.20251127 from the final release before it. Use the rule of Step 1.
- **The first releases without the date (1.7.0 and its BETAs)** must say so in
  the `> [!IMPORTANT]` block. Users see the change in these places:
  - `SQLGetInfo(SQL_DRIVER_VER)` and the User-Agent change from
    `1.6.0.20261116` to `1.7.0` (`1.7.0-beta.1` for a BETA);
  - the Windows file version changes from `1.6.0.10492` to `1.7.0.0`;
  - the tags change from `vX.Y.Z.YYYYMMDD` to `vX.Y.Z`.

## Step 5 — Open the PR

Show the notes to the human first (gate 2), and change them as the human asks.
Then open the PR of the release:

| Kind | PR | Changes |
|---|---|---|
| First BETA | the bump PR, `Bump version to v$ver` | the `VERSION` line |
| Next BETA | none: write `pr=` to the state file and go to Step 6 | — |
| Final release | the release PR, `Release v$ver` | the `CHANGELOG.md` entry, and the `VERSION` line if `$branch` does not have `$ver` yet |

Check whether `$branch` has the version already:

```bash
. "$state"; : "${ver:?}" "${tag:?}" "${branch:?}" "${kind:?}" "${notes:?}"
git show "origin/$branch:CMakeLists.txt" | grep -E '^    VERSION '
```

Use a clean worktree. If `git status --porcelain` shows changes, make a new
worktree from `origin/$branch` and work there.

```bash
test -z "$(git status --porcelain)" || echo "STOP: the worktree has changes"
if [ "$kind" = beta ]; then pr_branch="bump-v$ver"; else pr_branch="release-v$ver"; fi
git switch -c "$pr_branch" "origin/$branch"
perl -pi -e "s/^    VERSION [0-9.]+\$/    VERSION $ver/" CMakeLists.txt   # no change when the version is there
```

**A BETA:** commit the `VERSION` line only.

```bash
git diff --numstat                 # must be exactly: 1  1  CMakeLists.txt
git diff -U0 | grep -E '^[-+] '    # the old and the new VERSION line
git commit -m "Bump version" CMakeLists.txt
git push -u origin "$pr_branch"
gh pr create --base "$branch" --head "$pr_branch" \
  --title "Bump version to v$ver" \
  --body "Set the driver version in \`CMakeLists.txt\` to \`$ver\` for the next release."
```

**A final release:** add the entry on top of `CHANGELOG.md`, right before the
first `## [` heading. The script leaves out the section
`### Changes since <last_beta>:`. The date is the planned day of the publish:

```bash
day=$(date +%F)    # or the planned day of the publish
python3 -I .claude/skills/release/scripts/changelog.py add "$tag" "$day" "$notes"
git diff --stat                    # CHANGELOG.md, and CMakeLists.txt only if the version changed
git commit -m "Release v$ver" CHANGELOG.md CMakeLists.txt
git push -u origin "$pr_branch"
gh pr create --base "$branch" --head "$pr_branch" \
  --title "Release v$ver" \
  --body "Add the release notes of \`$tag\` to \`CHANGELOG.md\`. The GitHub Release gets this text."
```

For a final release, the PR body also says whether the `VERSION` line
changes. After BETAs, it also has the section `### Changes since <last_beta>:`,
so that the reviewer sees the full release body.

- Add the attribution line that the session gives for PR bodies.
- Write the PR number to the state file as `pr`.
- The `CHANGELOG.md` entry is now the source of the notes. A change of the
  notes after this point is a change of the PR. Do not push after the approval.
- If the publish comes on another day than the date in the heading, fix the
  date in a later PR. Do not push to the approved PR.

## Step 6 — Report and wait (gates 2 and 3)

Report to the human:

- The version, the tag, and the PR URL (if there is a PR).
- The release notes, in full in the report.
- The left-out PRs, each with a one-line reason.
- The open questions, for example fixed issues that are still open, commits with
  no PR, unclear wording, or a doubtful contributor.

Change the notes as the human asks: in the notes file, and for a final release
also in the PR (before the approval). No draft release exists yet, so nobody
can publish too early.

If there is a PR, wait. Another maintainer approves it, and the human merges
it. Do not push to the PR after the approval: the push dismisses it.

## Step 7 — Create the draft on the target commit

Find the target commit (see [The three kinds of release](#the-three-kinds-of-release)),
and write it to the state file as `sha`:

```bash
. "$state"; : "${ver:?}" "${tag:?}" "${base:?}" "${notes:?}" "${kind:?}"
if [ -n "${pr:-}" ]; then          # a bump PR or a release PR: its merge commit
  sha=$(gh pr view "$pr" --json state,mergeCommit -q 'select(.state == "MERGED") | .mergeCommit.oid')
else                               # a next BETA: the commit of Step 2
  sha=$base
fi
: "${sha:?no target commit: the PR is not merged, or the gh call failed (retry it)}"
printf '%s=%q\n' sha "$sha" >> "$state"
```

Then check the target:

```bash
git fetch origin --tags
git show "$sha:CMakeLists.txt" | grep -E '^    VERSION '     # must show $ver
git log --first-parent --format='%h %s' "$base..$sha"         # the PRs merged since Step 2
git ls-remote --exit-code --tags origin "refs/tags/$tag" && echo "STOP: the tag $tag exists"
gh run list --commit "$sha" --event push \
  --json databaseId,workflowName,status,conclusion --jq '.[] | "\(.databaseId) \(.workflowName) \(.status) \(.conclusion)"'
```

- If `git log` shows PRs other than the PR of Step 5, collect them as in Step 2,
  and tell the human.
  - A BETA: add the ones that users see to the notes file.
  - A final release: they are not in the `CHANGELOG.md` entry. Stop. The human
    chooses: a next BETA with them, or a fix of the entry in a new PR.
- If the tag exists, stop and tell the human. GitHub would publish the existing
  tag, not the target commit.
- Wait until the push CI of the target commit has finished: Linux, macOS,
  Windows, Sanitizer and Coverage (`gh run watch <id> --exit-status`, in the
  background). If a run fails, stop and tell the human. A release from this
  commit would be public with a permanent tag and without some assets.

**A final release after BETAs:** check that the target has the code of the last
BETA. Only `CHANGELOG.md` can differ:

```bash
git diff --name-only "${last_beta:?}" "$sha"    # must show CHANGELOG.md only
```

If other files differ, stop and tell the human which ones. That code was not
tested as a BETA (see [The three kinds of release](#the-three-kinds-of-release)).

**A final release:** make the release body from the `CHANGELOG.md` entry of the
target, not from the notes file. Then the release has the text that the
reviewer approved. The script puts the section `### Changes since <last_beta>:`
of the notes file back, after the last `###` section and before the
`**Full Changelog**` line. Show the difference to the notes file to the human,
if there is one:

```bash
git show "$sha:CHANGELOG.md" \
  | python3 -I .claude/skills/release/scripts/changelog.py body "$tag" "$notes" > "$notes.release" \
  || echo "STOP: no entry for $tag"
diff "$notes" "$notes.release"
notes="$notes.release"; printf '%s=%q\n' notes "$notes" >> "$state"
```

When all checks pass, create the draft and check its target. For a BETA, add
`--prerelease` and use the title `$tag BETA`:

```bash
gh release create "$tag" --draft --target "$sha" --title "$tag" --notes-file "$notes"
gh release view "$tag" --json isDraft,isPrerelease,tagName,targetCommitish   # targetCommitish must be $sha
```

## Step 8 — Publish (gate 4)

Check again just before the publish, because time can pass:

```bash
. "$state"; : "${tag:?}" "${sha:?}"
git ls-remote --exit-code --tags origin "refs/tags/$tag" && echo "STOP: the tag $tag exists"
test "$(gh release view "$tag" --json targetCommitish -q .targetCommitish)" = "$sha" || echo "STOP: the target changed"
```

Tell the human that the draft is ready and that the tag will be permanent. Give
the draft URL and the target SHA. The human publishes in the GitHub UI and does
not change the target there. If the human tells the agent to publish:

```bash
gh release edit "$tag" --draft=false --latest        # a final release
gh release edit "$tag" --draft=false --prerelease    # a BETA: never --latest
```

Right after the publish, check that the tag is on the target commit:

```bash
git fetch origin --tags
test "$(git rev-parse "refs/tags/$tag^{commit}")" = "$sha" || echo "STOP: the tag is on another commit"
```

If the tag is on another commit, tell the human at once. The assets then build
from that commit, or the build stops because the version does not match.

## Step 9 — Watch the asset builds

```bash
. "$state"; : "${tag:?}"
gh run list --event release --branch "$tag" \
  --json databaseId,workflowName,status,conclusion \
  --jq '.[] | "\(.databaseId) \(.workflowName) \(.status) \(.conclusion)"'
gh run watch <run-id> --exit-status    # one for each of Linux, macOS, Windows Sign Binaries
```

Run the watches in the background. Then check the assets:

```bash
gh release view "$tag" --json assets --jq '.assets[] | "\(.name) \(.size)"'
```

- There must be four assets, with the names in [How a release works](#how-a-release-works).
- Compare the sizes with the previous release. A large change needs a reason
  in the notes, for example a new or removed dependency.
- Download the zips into a new, empty directory. Check that the Linux and macOS
  tarballs have the version of the tag (`1.7.0` or `1.7.0-beta.1`), and that
  both Windows DLLs show the version `X.Y.Z.0` and the strings of the tag
  version:
  ```bash
  d=$(mktemp -d)
  gh release download "$tag" -p 'clickhouse-odbc-*.zip' -D "$d"
  for z in "$d"/*-Release.zip; do unzip -l "$z"; done
  unzip -q "$d"/*-manual-install.zip -d "$d/win"
  python3 -I .claude/skills/release/scripts/dll_version.py "$d"/win/bin/clickhouseodbc*.dll
  ```

**If the configuration fails** with "The release tag ... does not match the
version", the tag is on a commit with another `VERSION`. No asset can build.
Tell the human: the release needs a new tag on the right commit.

**If a test job fails,** the `publish` job of that workflow does not run, and
its asset is missing. Read the log of the failed job:

- The failure is flaky or not related to the release, and the same test passes
  on `master`: rerun the failed jobs. This also runs the `publish` job again.
  ```bash
  gh run rerun <run-id> --failed
  ```
- The failure is a real bug in the release: stop and tell the human. Do not
  delete the release or the tag. The human chooses the next action, for example
  a warning in the notes, or a new BETA or patch release with the fix.

**If signing fails** in `WindowsSigning.yml` (DigiCert login, certificate,
`signtool verify`), tell the human. Only the owners of the DigiCert secrets can
fix it. Then rerun the failed jobs.

Never rerun a run with the conclusion `cancelled` (see [BETA prereleases](#beta-prereleases)).

## Step 10 — Check the follow-ups

### Docs sync (final releases only)

```bash
. "$state"; : "${tag:?}"
gh run list --workflow docs_sync.yml --event release --branch "$tag" --json databaseId,conclusion,createdAt
gh pr list --repo ClickHouse/ClickHouse --head robot/docs-sync-clickhouse-odbc --state all --limit 5 \
  --json number,state,url,updatedAt,body \
  --jq ".[] | select(.body | contains(\"\`$tag\`\")) | \"\(.number) \(.state) \(.updatedAt) \(.url)\""
```

- The sync branch is force-pushed by every sync. A PR on it can also come from a
  merged PR with the `sync-docs` label. So use only a PR whose body names this
  release as its source ref (`$tag`).
- The run succeeded and no PR names this release: the docs did not change since
  the last sync. Check this in the run log, then tell the human.
- The step "Generate token for target repo" failed with "The 'client-id' (or
  deprecated 'app-id') input must be set": the two secrets of Step 1 are still
  missing. An organization admin must give the repository access to them. Then
  rerun the failed job (`gh run rerun <run-id> --failed`). The job checks out the
  release tag, so the rerun syncs the docs of this release.

### Homebrew (final releases only)

BrewTestBot opens a PR named `clickhouse-odbc <ver>` in `Homebrew/homebrew-core`.
For 1.5.3 to 1.6.0 it came 27 minutes to 3.5 hours after the release. A
contributor can also open one: the bump for 1.5.2.20260217 came 17 days later,
from cho-m.

```bash
. "$state"; : "${ver:?}"
gh search prs --repo Homebrew/homebrew-core "clickhouse-odbc $ver" --json number,state,author,url
gh pr checks <n> --repo Homebrew/homebrew-core
```

- If there is no PR yet, give the human the commands to check later.
- If the CI of the PR fails, read the log and the formula:
  ```bash
  gh api repos/Homebrew/homebrew-core/contents/Formula/c/clickhouse-odbc.rb --jq .content | base64 -d
  ```
  The formula builds against system libraries (`depends_on`). Its `install`
  block patches files in this repository with `inreplace`. A release that
  removes a dependency, or moves or deletes a patched file, breaks the
  automatic bump. Report the cause to the human. The formula then needs a
  manual update in `Homebrew/homebrew-core`.
- Known state on 2026-12-15: the formula is at 1.6.0.20261116 (updated on
  2026-12-12, after the automatic bump Homebrew/homebrew-core#325857 failed).
  It replaces `add_subdirectory (contrib EXCLUDE_FROM_ALL)` in `CMakeLists.txt`
  with its own targets for the system libraries, so `contrib/CMakeLists.txt`
  does not run. A new `add_contrib` there is then missing in the Homebrew build.
  The bump to 1.7.0 (Homebrew/homebrew-core#332447) failed so: CMake did not
  find `ch_contrib::clickhouse_lexer` (#780). The fix in the formula is
  `add_subdirectory(contrib/clickhouse-lexer)` in its replacement. The formula
  also still depends on `icu4c@79`, which #771 removed. Check whether the formula has changed since.

### Final report

Give the human:

- The release URL and the four assets, with the result of the version checks.
- The status of the docs sync and of the Homebrew bump (final releases).
- Anything that is still to do, with the command or the person.

When the release is complete, move the state file to `odbc-release.env.old`.

## BETA prereleases

A BETA is a candidate for its final release: `v1.7.0-beta.1`, then perhaps
`v1.7.0-beta.2` with fixes, then `v1.7.0` with the code of the last BETA.

- **Before 1.7.0,** a BETA had its own version number and was never promoted,
  for example 1.5.1.20251201 BETA before 1.5.2.20260217. The tags of that time
  had no suffix, so a BETA and its final release could not share a version.
- **Version and bump.** The first BETA of a version has the bump PR. The next
  BETAs and the final release use the same `VERSION`, with no bump (see
  [The three kinds of release](#the-three-kinds-of-release)).
- **No `CHANGELOG.md` entry.** A BETA has its notes only in its GitHub Release.
  The final release gets the entry, with all changes since the previous final
  release.
- **Number.** `<N>` starts at 1 and is the next free number. A number is never
  reused, also when a BETA failed.
- **Title and notes.** The title is `v<ver>-beta.<N> BETA`. The notes start with
  this block, then say what to test and where to report problems:
  ```markdown
  > [!IMPORTANT]
  > This is a beta version of <ver>. Report problems in a GitHub issue.
  ```
- **Branch.** A BETA can come from another branch than `master`. 1.4.4.20251018
  came from `beta-1.4.4`. Ask the human for the branch in Step 1, and write it to
  the state file as `branch`. All steps then use `$branch`: the range in Step 2,
  the base of the bump branch and of the bump PR in Step 5, and the target in
  Step 7.
  - The push CI runs only on `master`. For another branch, start the workflows
    yourself in Step 1 and Step 7, and use those runs for the CI checks:
    ```bash
    for w in Linux.yml macOS.yml Windows.yml Sanitizer.yml Coverage.yml; do
      gh workflow run "$w" --ref "$branch"
    done
    ```
- **Publish as a prerelease.** Create the draft with `--prerelease` and publish it
  with `--prerelease`. Never pass `--latest`.
- **One run or two for each workflow.** The asset workflows start on the
  events `published` and `prereleased`, and the comment in `Linux.yml` says that
  a prerelease fires both. For v1.7.0-beta.1 (a draft with `--prerelease`, then
  `gh release edit --draft=false --prerelease`), GitHub fired only `edited` and
  `published` (see the `debug` runs): each asset workflow ran once. If two runs
  start, the concurrency group cancels one of them. In Step 9, watch only the
  run that is not `cancelled`. Never rerun the cancelled one: a rerun joins the
  same concurrency group and cancels the run that builds the assets.
- **Docs sync.** `docs_sync.yml` skips prereleases, and also tags with a suffix.
  The docs check in Step 10 does not apply.
- **Homebrew.** The livecheck regex of the formula (`^v?(\d+(?:\.\d+)+)$`) does
  not match a tag with `-beta.<N>`, so a BETA gets no bump PR. Before 1.7.0 it
  did: a contributor opened one for the 1.4.4.20251018 BETA
  (Homebrew/homebrew-core#251541). If a bump PR for a BETA is open, tell the
  human: it must not merge.

## Quick reference

1. Preflight: state file, kind and branch, `prev` (final), `last_beta`, CI of the HEAD commit, no draft, docs-sync secrets.
2. `base` = `origin/$branch`. Collect the PRs in `prev..base` (and `last_beta..base`): commits with no PR, issues, external authors, users see it or not.
3. Propose the version and the tag (`v<ver>` or `v<ver>-beta.<N>`) with a reason → **wait for OK**. Check the formats and that the tag does not exist.
4. Notes in the v1.6.0 format, in a file (BETA block; "Changes since": first in a next BETA, last in a final release after BETAs). No `##` heading. No draft yet.
5. Show the notes → **human reviews**. Then the PR, from a clean worktree: first BETA → `bump-v<ver>`, `VERSION` line only, `Bump version to v<ver>`; next BETA → no PR; final → `release-v<ver>`, the `CHANGELOG.md` entry without "Changes since" (`scripts/changelog.py add`), and the `VERSION` line if needed, `Release v<ver>`.
6. Report the version, tag, PR, notes, left-out PRs and questions → **another maintainer approves; human merges**. No push after the approval.
7. Target: the merge commit of the PR, or `base` (next BETA). Check `VERSION`, the PRs since `base`, the tag, the push CI, and (final after BETAs) that only `CHANGELOG.md` differs from the last BETA. Final: the release body from the `CHANGELOG.md` entry, plus "Changes since" (`scripts/changelog.py body`) → `gh release create <tag> --draft --target <sha>` (`--prerelease` for a BETA).
8. Check the tag and the target again → **human publishes** (or the agent, on an explicit "publish") → check that the tag is on the target.
9. Watch Linux, macOS and Windows Sign Binaries. Check the four assets and the versions in them. On a flaky failure: `gh run rerun <id> --failed`. Never rerun a cancelled run.
10. Final release: check the docs sync (the PR that names `<tag>`) and the Homebrew bump. Report what is still to do. Move the state file away.
