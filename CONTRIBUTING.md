# Contributing

Thanks for your interest in improving DisplayXR.

## License of contributions

Inbound contributions are accepted under the **Apache License, Version 2.0**
(the same license as this repository — see [LICENSE](LICENSE)).

## Developer Certificate of Origin (DCO)

We use the [Developer Certificate of Origin](https://developercertificate.org/).
Sign off every commit to certify you wrote the code (or have the right to submit
it) under the project's license:

```
git commit -s
```

which appends a `Signed-off-by: Your Name <you@example.com>` line to the commit
message.

## Versions and releases

The plugin's version is in `VERSION`; `DisplayXRInterface.get_plugin_version()`
returns it. Pushing a `v<version>` tag makes CI build every platform, zip
`addons/displayxr/` into `displayxr-godot-<version>.zip` and draft a GitHub
Release with it. The maintainers' `/release` skill
(`.claude/skills/release/SKILL.md`) does the whole release: version and
changelog, the tag, signing the Windows libraries (`Scripts/sign-release.ps1`)
and publishing the draft.
