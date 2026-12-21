# Localization (2.4.3)

Voracle picks its UI language automatically from the device/system locale.
There is no in-app language switcher and no persisted override: changing the
system language changes the app language on the next (re)start.

Sixteen languages ship, matching the fox3000foxy.com site set:
`en fr de es it pt ru tr ar hi zh ja ko id th vi`. English is the source and
fallback language everywhere.

- **Android**: string resources. The default catalog
  (`res/values/strings.xml`, 172 keys) is English; the other fifteen live in
  `res/values-<lang>/strings.xml`. Android resolves the device locale at
  runtime (regional variants such as `fr-CA`, `pt-BR`, `zh-TW`, `ar-EG` use
  the base-language catalog, unsupported locales use the default English
  catalog, and a key missing from a translation falls back to English).
  `res/xml/locales_config.xml` declares all sixteen for the per-app language
  picker on Android 13+.
- **Qt desktop (Windows/Linux)**: Qt translation catalogs.
  `apps/desktop/translations/voracle_<lang>.ts` (117 messages per catalog in the
  `Window`, `AudioWorker` and `VoicePackStore` contexts,
  172 keys on Android) are compiled to
  `.qm` at build time with `qt_add_translations` and embedded in the binary
  under `:/voracle/translations/`, so no external translation files are
  needed in the Windows or Linux packages. `apps/desktop/locale.hpp` normalizes
  the system locale (`QLocale::system()`) and selects: exact match, then bare
  language (`fr_CA` → `fr`, `zh_TW` → `zh`, `ar_EG` → `ar`), then English.
  A key missing from a catalog falls back to the English source string; a
  missing catalog falls back to English too. The supported list lives in
  `apps/desktop/CMakeLists.txt` (`VORACLE_LANGS`) and `apps/desktop/main.cpp`.
- **Arabic (RTL)**: Android mirrors the layout automatically for `ar`
  locales. The desktop build sets `Qt::RightToLeft` layout direction when
  the resolved language is `ar`. Android heading letter-spacing is disabled
  for Arabic and the other non-Latin scripts (it would break Arabic letter
  joining) in `MainActivity.needsLetterSpacing()`. Arabic translations keep
  placeholders in logical order without directional marks (platform bidi
  handles embedded Latin pack/voice/file names), and use Western digits for
  technical numbers.
- **Fonts**: no bundled fonts — CJK/Devanagari/Thai/Arabic glyphs come from
  the platform (Android Noto family, desktop system fonts via Qt). Longer
  translations (e.g. German compounds, Russian) rely on the existing
  scrollable layouts and word-wrap status text; desktop sections scroll.

All sixteen catalogs are complete: every English key/message is translated
on both platforms. Voice names and pack metadata (pack name, version, voice
labels) come from the voice catalog / pack files and are never translated;
the format strings that join them (`%1$s · %2$s`, `%1$s · v%2$s`) are
placeholder-only. Ambience preset labels (bundled English in the profile JSONs) are localized
per platform: Android maps preset ids to `env_preset_*` string resources with
the asset label as fallback; desktop passes the asset label through `tr()`
(the label strings are catalog keys in all 16 Qt catalogs), so unknown
presets fall back to the English asset label. Engine-internal messages that
can reach the user (pack import errors, status lines, notifications) are
externalized on both platforms; log output stays in English. The obsolete
"voice applied at next start" toast was removed (no string, no call).

## Adding a language

- Android: add `res/values-<lang>/strings.xml` with the same keys, and add
  `<locale android:name="<lang>"/>` to `res/xml/locales_config.xml`.
- Desktop: add `apps/desktop/translations/voracle_<lang>.ts`, add `<lang>` to
  `VORACLE_LANGS` in `apps/desktop/CMakeLists.txt`, and to the supported list in
  `apps/desktop/main.cpp`.

## Tests

- Android: `LocalizationTest` checks that all fifteen localized catalogs
  mirror the English keys and format placeholders and that
  `locales_config.xml` lists all sixteen languages (run via
  `:app:testDebugUnitTest`). A release build (`:app:assembleRelease` with
  `-PrnnoiseRoot`/`-PpocketfftRoot`) verifies aapt2 packaging of every
  `values-<lang>` config into the APK.
- Desktop: `locale-test` checks system-locale resolution for all sixteen
  languages (exact, regional variants such as `pt_BR`/`zh_TW`/`ar_EG`,
  hyphen/codeset forms, unsupported → English, empty/`C`/`POSIX` →
  English) and, when given a translations directory, that a catalog
  translates through `tr()` with English fallback for missing keys. CI runs
  it on Linux and Windows. The desktop build compiles all sixteen `.qm`
  catalogs and embeds them.
