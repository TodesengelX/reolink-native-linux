#pragma once

#include <QString>

namespace rl {

// Application directories (XDG-compliant via QStandardPaths). Created on first use.
struct Paths {
    static QString dataDir();      // ~/.local/share/reolink-client
    static QString configDir();    // ~/.config/reolink-client
    static QString databaseFile(); // <dataDir>/reolink.db
    static QString recordingsDir(); // ~/Videos/Reolink (user-changeable later)
    static QString thumbnailsDir(); // <dataDir>/thumbnails (event snapshots)
    static QString logDir();       // $XDG_STATE_HOME/reolink-client (~/.local/state/…)
    static QString logFile();      // <logDir>/reolink-client.log (this run; .1 = last run)
};

} // namespace rl
