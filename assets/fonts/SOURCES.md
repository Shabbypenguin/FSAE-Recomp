# Bundled font sources

These fonts are bundled with Four Swords Recomp so the UI renders identically on
every platform. They are font data (not executable). Each file was downloaded
into a scratch directory, verified, and copied here. Python was run with `-I`.

## Selawik (UI body)

- Upstream: https://github.com/microsoft/Selawik (Microsoft; reserved font name "Selawik" - not modified/renamed)
- Licence: SIL Open Font License 1.1 (`Selawik-LICENSE.txt`, from https://raw.githubusercontent.com/microsoft/Selawik/master/LICENSE.txt)
- Binaries source (official repo has no binaries): https://github.com/kiwix/kiwix-desktop/tree/main/resources/fonts/Selawik
- Verification (fontTools): name table family "Selawik", copyright "© 2015 Microsoft Corporation ..." with Reserved Font Name Selawik, 352 glyphs (Regular and Bold).

| File | SHA-256 | Size (bytes) | Source URL |
|---|---|---:|---|
| `selawk.ttf` | `e9d98518d8ac2817782a9a382430463a2e0793ea68350b695bb727d9a830ee1c` | 44224 | https://github.com/kiwix/kiwix-desktop/raw/main/resources/fonts/Selawik/selawk.ttf |
| `selawkb.ttf` | `f0db5e174a90e0956ad7d2844bdca1d5e6da92ec65b2c04e57ba9b180668c904` | 44068 | https://github.com/kiwix/kiwix-desktop/raw/main/resources/fonts/Selawik/selawkb.ttf |
| `Selawik-LICENSE.txt` | `77b7c2506d4efb22e09c8ccf10159f4956eab3ef7c007fef95de136bcf45300c` | 4509 | https://raw.githubusercontent.com/microsoft/Selawik/master/LICENSE.txt |

## TeX Gyre Pagella Bold (UI headings)

- Upstream: https://www.gust.org.pl/projects/e-foundry/tex-gyre/pagella (GUST e-foundry)
- Licence: GUST Font License (`GUST-FONT-LICENSE.txt`, from https://tug.org/fonts/licenses/GUST-FONT-LICENSE.txt), which is legally equivalent to LPPL 1.3c.
- Source package: https://www.gust.org.pl/projects/e-foundry/tex-gyre/pagella/tg_pagella-otf-2_609-31_03_2026.zip (SHA-256 `1fa1284bf30aefa1885ec5ce6c26b24d160104b331b1978a85a2a8b3c781737d`, 493858 bytes)
- Source font converted: `texgyrepagella-bold.otf` v2.609 (SHA-256 `81ec1eb07255f86216d89cb88af2193c7657d7595adaa15863aff82d42d3ab32`, 225176 bytes, 1621 glyphs, CFF outlines).

**Conversion note (GFL):** the shipped `KQ9EPagella-Bold.ttf` was derived from
`texgyrepagella-bold.otf` by converting CFF outlines to TrueType outlines
(`fontTools` + `cu2qu`, Python `-I`, in a scratch directory) so it can be
loaded by stb_truetype (our Dear ImGui build has no FreeType backend). Per the
GFL, the derived font was renamed to "KQ9E Pagella Bold" / `KQ9EPagella-Bold`
(name table family/full/postscript updated; original copyright preserved with a
conversion note). The GFL text is kept in `GUST-FONT-LICENSE.txt`. No other
glyph or metric changes were made.

| File | SHA-256 | Size (bytes) | Source URL |
|---|---|---:|---|
| `KQ9EPagella-Bold.ttf` | `437a04183b7f81cbd559236a6e6788935cb0a86c9f8b4d5ebd1277105460ab87` | 306504 | derived from `texgyrepagella-bold.otf` (see above) |
| `GUST-FONT-LICENSE.txt` | `49ea6cb9257bbee0a3979c48a774cd221550ac1c20c95549efe45fc99cc18050` | 1377 | https://tug.org/fonts/licenses/GUST-FONT-LICENSE.txt |

## Inconsolata (UI monospace)

- Upstream: https://github.com/googlefonts/Inconsolata (Google Fonts)
- Licence: SIL Open Font License 1.1 (`Inconsolata-OFL.txt`, from https://github.com/google/fonts/raw/main/ofl/inconsolata/OFL.txt)

| File | SHA-256 | Size (bytes) | Source URL |
|---|---|---:|---|
| `Inconsolata-Regular.ttf` | `0f11ac40d1618e1aa1adb7322a14980a0b0c943421124022073f83236d15f0d5` | 105628 | https://github.com/google/fonts/raw/main/ofl/inconsolata/static/Inconsolata-Regular.ttf |
| `Inconsolata-Bold.ttf` | `69deb4d3626bcdce00331458e62de49e0ae58236626841014939dd8c5119abb4` | 107220 | https://github.com/google/fonts/raw/main/ofl/inconsolata/static/Inconsolata-Bold.ttf |
| `Inconsolata-OFL.txt` | `29bd0cfd0fb2a45f9b057c834a057724bae1f63b525a8ac83d3e7525706d9f80` | 4350 | https://github.com/google/fonts/raw/main/ofl/inconsolata/OFL.txt |
