# Averunie documentation site

VitePress site for the Averunie documentation, styled to match the desktop
application: Noto Sans from the bundled font files, the light and dark palettes,
and the cobalt accent.

## Requirements

- Node.js 22 or newer
- pnpm (the exact version is pinned in `package.json`; `corepack enable pnpm`
  provides it)

## Setup

```powershell
cd docs-site
pnpm install
```

## Commands

| Command | What it does |
|---|---|
| `pnpm run docs:dev` | Syncs `../docs` and starts the local dev server |
| `pnpm run docs:build` | Syncs `../docs` and builds the static site into `.vitepress/dist` |
| `pnpm run docs:preview` | Serves the last build locally |

`docs/` at the repository root stays the source of truth. `scripts/sync-docs.mjs`
copies the Markdown from `../docs` into `content/` and copies
`docs/images/averunie-workspace.png` into `content/images` before each dev or
build run. `content/` is generated and should not be edited by hand.

The landing page comes from `landing.md`, which the sync script writes to
`content/index.md`. Navigation and sidebar are configured in
`.vitepress/config.mts`.

## Styling

- Fonts: `public/fonts/NotoSans-*.ttf`, copied from `resources/fonts` and
  declared with local `@font-face` rules in `.vitepress/theme/custom.css`.
- Palette: the light and dark theme variables in the same file follow
  `resources/themes/light.qss` and `resources/themes/dark.qss`.
