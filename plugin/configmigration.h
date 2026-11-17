#pragma once

#include <KConfig>
#include <QString>

namespace Windows2Tray {
// Legacy identities are used only to import data and retire the previous script.
inline constexpr auto LegacyScriptId = "com.github.luisbocanegra.minimize2tray";
inline constexpr auto LegacyConfigGroup = "Script-com.github.luisbocanegra.minimize2tray";
enum class LegacyInstallation { None, PhobosK, Upstream, Unknown };
LegacyInstallation legacyInstallation();
bool migrateConfiguration(KConfig &config, QString &error);
bool retireLegacyConfiguration(KConfig &config, QString &error);
} // namespace Windows2Tray
