The symbols the interface draws as text (check marks, arrows, warning signs,
the event type icons), cut out of Google's **Noto** fonts (Noto Sans Symbols,
Symbols 2, Math, Mono and the monochrome Noto Emoji), licensed under the SIL
Open Font License 1.1 (see `OFL.txt`).

`SymbolFonts.cpp` loads them only when the system's own fonts lack some of
these symbols, or have them in a format Qt can't draw, which would otherwise
show as empty boxes or as nothing. When the interface
starts using a new symbol, add it to the list there and to its font here
(`pyftsubset <font> --unicodes=... --no-hinting --layout-features=`).
