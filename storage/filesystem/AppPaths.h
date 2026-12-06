#pragma once

#include <QString>

namespace averunie {

/// Resolves every directory Averunie may write to.
///
/// In portable mode all state lives beside the executable, which is the
/// primary distribution model. Otherwise the standard per-user application
/// location is used. An explicit data directory always wins.
class AppPaths
{
public:
    static void initialize(const QString &explicitDataDirectory = {}, bool forcePortable = false);
    static void shutdown();

    [[nodiscard]] static QString applicationDirectory();
    [[nodiscard]] static QString dataDirectory();
    [[nodiscard]] static QString cacheDirectory();
    [[nodiscard]] static QString logDirectory();
    [[nodiscard]] static QString modelDirectory();
    [[nodiscard]] static QString temporaryDirectory();
    [[nodiscard]] static QString databasePath();
    [[nodiscard]] static QString licenseDirectory();
    [[nodiscard]] static bool isPortable();

private:
    static bool s_initialized;
    static bool s_portable;
    static QString s_applicationDirectory;
    static QString s_dataDirectory;
    static QString s_cacheDirectory;
    static QString s_logDirectory;
    static QString s_modelDirectory;
    static QString s_temporaryDirectory;
};

} // namespace averunie
