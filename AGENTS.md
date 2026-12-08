# PluginTemplate agent instructions

- Read README.md, inspect `git status --short --branch`, and preserve unrelated edits
- Consume only the installed public Cabbird SDK; do not include host internals
- Plugin identity, name, author and version come from `plugins/KiboEggMarkers/manifest.json`;
  CMake generates the descriptor metadata from that file
- User-visible C++ strings must use one SDK Localizer initialized in Load, with English
  fallbacks and matching keys/placeholders in `locales/zh-CN.json`; no Chinese full stops
- Keep callbacks within their Lifecycle, Game and Render domains; use host dispatchers
  for background work and host scope services for resources
- Persist user settings through `cabbird.config`, save on Worker and flush on Stop;
  the sample tick counter is temporary runtime state, window geometry belongs to the host
- Compatibility signatures, RVAs and fixed game layouts belong in a single packaged
  `profile/compatibility.profile.json`; use the public profile service to load it
- Use the windows-vs2022 / windows-relwithdebinfo presets and the SDK package helper
- Fixtures and temporary verification scripts belong only in ignored `.temp/`
- Before delivery, build the affected target, validate the installed package with
  `cabbird-plugin validate`, run the upstream i18n checker, and run `git diff --check`
- Stage only explicit source paths; never stage `.temp/`, `.local/`, `.build/` or `dist/`
