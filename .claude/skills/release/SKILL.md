---
name: release
description: Create a tagged release of the DisplayXR Godot plugin. Bumps VERSION and CHANGELOG.md, commits and tags, waits for CI to build every platform and draft the GitHub Release, signs the Windows libraries in the release zip, uploads the signed zip and publishes the release. Use /release v0.2.0 for an explicit version, or /release patch|minor|major to bump.
allowed-tools: Read, Grep, Glob, Bash, PowerShell, Edit, Write
---

# Release: DisplayXR Godot plugin

```
/release v0.2.0
  ├─ Pre-flight (clean tree, on main, version newer, no tag or release yet)
  ├─ VERSION + CHANGELOG.md, commit "Release v0.2.0", tag, push
  ├─ CI (lint.yml) on the tag: builds Windows, Linux, macOS and Android,
  │  then the release job zips addons/displayxr into
  │  displayxr-godot-0.2.0.zip and drafts the GitHub Release with it
  ├─ Sign the Windows libraries in that zip (provider runner or local
  │  certificate), upload it over the draft's zip; stop if unsigned
  ├─ macOS .framework: not signed or notarized; the release notes tell
  │  users to clear the quarantine flag
  ├─ Publish the draft
  └─ Verify and report
```

The libraries are built in CI, not here. Only the Windows DLLs are signed;
they load into the user's editor and game, and Smart App Control blocks
unsigned ones. The macOS `.framework` is neither signed nor notarized (that
needs an Apple Developer ID, which this flow does not have): the release job
adds a line to the notes on `xattr -dr com.apple.quarantine addons/displayxr`,
and the README says the same. Linux and Android libraries need no signing.

## Version argument

- `vN.N.N`: that version.
- `patch` / `minor` / `major`: bump the version in `VERSION`.
- Nothing: ask.

The tag has the `v` prefix (`v0.2.0`); `VERSION` does not (`0.2.0`).

## 1. Pre-flight

Stop and report if any of these fails:

1. `git status --short` is empty.
2. `git branch --show-current` is `main`, and `git pull --ff-only` succeeds.
3. `git fetch --tags origin`, then `git tag -l vX.Y.Z` is empty.
4. `gh release view vX.Y.Z -R DisplayXR/displayxr-godot` fails (no release).
5. The new version is greater than the one in `VERSION`, or equal to it
   when no tag of that version exists yet (the first release: `VERSION`
   already holds it, and step 2 leaves the file as it is).

## 2. Version, changelog, tag

1. Write the version to `VERSION` (one line, no `v`), unless it is there
   already.
2. In `CHANGELOG.md`, rename `## Unreleased` to `## [X.Y.Z] - YYYY-MM-DD`
   (today) and add an empty `## Unreleased` above it. The release job uses
   that section as the release notes.
3. Commit with `git commit -s -m "Release vX.Y.Z"`.
4. Run these as three separate commands, so each result is visible:
   `git tag vX.Y.Z`, `git push origin main`, `git push origin vX.Y.Z`.

## 3. Wait for CI

```bash
# The run can take a few seconds to appear after the push.
RID=""
for i in $(seq 1 20); do
  RID=$(gh run list -R DisplayXR/displayxr-godot --workflow lint --branch vX.Y.Z --limit 1 --json databaseId --jq '.[0].databaseId // empty')
  [ -n "$RID" ] && break
  sleep 6
done
[ -n "$RID" ] || { echo "no CI run for vX.Y.Z"; exit 1; }
gh run watch "$RID" -R DisplayXR/displayxr-godot --interval 20 --exit-status
gh release view vX.Y.Z -R DisplayXR/displayxr-godot --json isDraft,assets
```

The release must be a draft with `displayxr-godot-X.Y.Z.zip`. If the run
failed, report the failing job's log tail and stop (the tag stays; fix on
main and release the next patch version).

## 4. Sign the Windows libraries

```bash
D=$(mktemp -d)
gh release download vX.Y.Z -R DisplayXR/displayxr-godot -p "displayxr-godot-X.Y.Z.zip" -D "$D"
mkdir "$D/zip" && (cd "$D/zip" && unzip -q "../displayxr-godot-X.Y.Z.zip")
BIN="$D/zip/addons/displayxr/bin"
```

Sign the `*.dll` files in `$BIN` one of two ways.

**Provider runner.** The signing provider is named by `DXR_SIGN_REPO` (this
public repo names none). A fresh shell rarely has it: read it from the
runtime repo's untracked `.env.local`, taking only that line (the file holds
other secrets, so never `source` it). The line is written
`export DXR_SIGN_REPO=...`, so the pattern must allow the `export ` prefix.
Set `DXR_RUNTIME_REPO` if the runtime is not checked out at the default path.

```bash
RUNTIME_REPO="${DXR_RUNTIME_REPO:-$HOME/Documents/GitHub/displayxr-runtime}"
[ -z "$DXR_SIGN_REPO" ] && export DXR_SIGN_REPO=$(grep -m1 -E '^(export[[:space:]]+)?DXR_SIGN_REPO=' "$RUNTIME_REPO/.env.local" 2>/dev/null | cut -d= -f2- | tr -d "\"'")
[ -z "$DXR_SIGN_REPO" ] && echo "DXR_SIGN_REPO is not set (no $RUNTIME_REPO/.env.local line): the provider runner cannot sign."
```

With it set and its `sign-artifact` workflow reachable
(`gh workflow view sign-artifact -R "$DXR_SIGN_REPO"`), sign on the runner.
Do not name a shell variable `TMP` on Windows git-bash: it breaks gh's temp
files.

```bash
SIGN_REPO="$DXR_SIGN_REPO"
mkdir -p "$D/in" "$D/out"
cp "$BIN"/*.dll "$D/in/"
if command -v zip >/dev/null; then (cd "$D/in" && zip -q "$D/unsigned.zip" *.dll)
else powershell -NoProfile -Command "Compress-Archive -Path '$(cygpath -w "$D/in")\*.dll' -DestinationPath '$(cygpath -w "$D/unsigned.zip")' -Force"; fi
PAYLOAD_TAG="sign-godot-$(date +%s)-$$"
gh release create "$PAYLOAD_TAG" -R "$SIGN_REPO" --prerelease --title "$PAYLOAD_TAG" \
   --notes "temporary godot-signing payload (deleted after signing)" "$D/unsigned.zip"
SINCE="$(date -u +%Y-%m-%dT%H:%M:%SZ)"
gh workflow run sign-artifact -R "$SIGN_REPO" -f release_tag="$PAYLOAD_TAG"
RID=""
for _ in $(seq 1 20); do
  RID=$(gh run list -R "$SIGN_REPO" --workflow sign-artifact --event workflow_dispatch \
          --limit 8 --json databaseId,createdAt \
          --jq "[.[]|select(.createdAt>=\"$SINCE\")]|sort_by(.createdAt)|last|.databaseId // empty")
  [ -n "$RID" ] && break; sleep 4
done
if [ -n "$RID" ] && gh run watch "$RID" -R "$SIGN_REPO" --interval 15 --exit-status; then
  gh run download "$RID" -R "$SIGN_REPO" -n signed -D "$(cygpath -w "$D/out" 2>/dev/null || echo "$D/out")"
fi
gh release delete "$PAYLOAD_TAG" -R "$SIGN_REPO" --yes --cleanup-tag
ls -l "$D/out/signed.zip"   # must exist and be non-empty; a green run alone proves nothing
if command -v unzip >/dev/null; then unzip -qo "$D/out/signed.zip" -d "$BIN"
else powershell -NoProfile -Command "Expand-Archive -Path '$(cygpath -w "$D/out/signed.zip")' -DestinationPath '$(cygpath -w "$BIN")' -Force"; fi
```

If `signed.zip` did not arrive, do not unzip anything: the DLLs are still
unsigned (the check below says so).

**Local certificate** (`SIGN_CMD` is set, on Windows):
`powershell -NoProfile -ExecutionPolicy Bypass -File Scripts\sign-release.ps1 -Path <BIN as a Windows path> -SignCmd "$SIGN_CMD"`.

Then verify, counting successes (never failures) and failing closed:

```bash
pwsh -NoProfile -Command "\$ErrorActionPreference='Stop'; \$s=@(Get-ChildItem '<BIN>\*.dll' | Get-AuthenticodeSignature); \"\$((\$s | Where-Object Status -eq 'Valid').Count)/\$(\$s.Count)\""
```

The result must be `N/N` with N > 0. If neither signing way is set up, or
the check is not all-Valid, stop and ask the user before publishing
unsigned libraries.

Re-zip and replace the asset. Git Bash has no `zip`, and PowerShell 5.1's
`Compress-Archive` writes `\` into entry names, so Python writes the zip: the
same entries as the downloaded one, in the same order, each read from `$D/zip`
(the signed DLLs included):

```bash
mkdir -p "$D/signed"
python - "$D/displayxr-godot-X.Y.Z.zip" "$D/zip" "$D/signed/displayxr-godot-X.Y.Z.zip" <<'PY'
import os, sys, zipfile
src, root, out = sys.argv[1:4]
with zipfile.ZipFile(src) as zin, zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as zout:
    for info in zin.infolist():
        data = b"" if info.is_dir() else open(os.path.join(root, *info.filename.split("/")), "rb").read()
        zout.writestr(info, data)
PY
unzip -l "$D/signed/displayxr-godot-X.Y.Z.zip" | tail -1   # the same file count as the download
gh release upload vX.Y.Z "$D/signed/displayxr-godot-X.Y.Z.zip" --clobber -R DisplayXR/displayxr-godot
```

## 5. Publish

```bash
gh release edit vX.Y.Z -R DisplayXR/displayxr-godot --draft=false --tag vX.Y.Z
```

Pass `--tag` (the API's `tag_name`) whenever a draft is edited: an edit
without it can reset a draft's tag to `untagged-...`.

## 6. Verify and report

- `gh release view vX.Y.Z --json isDraft,tagName,assets`: published, tag
  `vX.Y.Z`, one zip.
- Download the published zip and check the DLL signatures again, as in
  step 4.
- Report: version, release URL, the libraries in the zip, and SIGNED =
  yes / unverified / no.
