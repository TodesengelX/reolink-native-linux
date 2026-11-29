Toolbar icons from **Material Symbols Rounded** (weight 400), by Google,
licensed under the Apache License 2.0 (see `LICENSE-material-symbols.txt`).
Source: the `@material-symbols/svg-400` package, version 0.23.0.

They are rendered to white PNGs at 1x/2x/3x (`name.png`, `name@2x.png`,
`name@3x.png`) so the app doesn't depend on Qt's SVG plugin, and are tinted
at runtime by `IconImage`, so their color comes from the theme.
