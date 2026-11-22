#pragma once

#include <KConfig>
#include <QString>

class QLockFile;

namespace Windows2Tray {
// Legacy identities are used only to import data and retire the previous script.
inline constexpr auto LegacyScriptId = "com.github.luisbocanegra.minimize2tray";
inline constexpr auto LegacyConfigGroup = "Script-com.github.luisbocanegra.minimize2tray";
enum class LegacyInstallation { None, PhobosK, Upstream, Unknown };
enum class MigrationResult { Current, UseReadOnlyLegacy, Failed };
LegacyInstallation legacyInstallation(QString *entryPoint = nullptr);
bool tryConfigLock(QLockFile &lock, QString &busyLock);
MigrationResult migrateConfiguration(KConfig &config, QString &error, QString &busyLock);
bool retireLegacyConfiguration(KConfig &config, const QString &expectedEntryPoint, QString &error, QString &busyLock);
} // namespace Windows2Tray
