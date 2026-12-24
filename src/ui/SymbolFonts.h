#pragma once

namespace rl {

// Loads the bundled symbol fonts (src/ui/fonts) when the system's fonts lack
// a symbol the interface draws as text. Call once, after the application
// object and before the first window. Returns whether they were needed.
bool installSymbolFonts();

} // namespace rl
