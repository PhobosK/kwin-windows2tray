#include "configmigration.h"
#include "rules.h"

#include <KConfigGroup>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QStandardPaths>
#include <QUrl>

namespace Windows2Tray {
namespace {
QString legacyLockPath() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
           QStringLiteral("/kwin-minimize2tray.lock");
}
bool copyable(const KConfigGroup &group, int &entries, qsizetype &bytes, int depth = 0) {
    if (depth > 32)
        return false;
    for (const auto &value : group.entryMap()) {
        if (++entries > 4096 || (bytes += value.size()) > 8 * 1024 * 1024)
            return false;
    }
    for (const auto &name : group.groupList()) {
        if (++entries > 4096 || !copyable(group.group(name), entries, bytes, depth + 1))
            return false;
    }
    return true;
}
// Dialog geometry can exist before the first successful import. Keep those
// preferences while filling only missing keys from the legacy configuration.
bool copyMissing(const KConfigGroup &source, KConfigGroup &target) {
    for (const auto &key : source.keyList()) {
        if (!target.hasKey(key)) {
            if (target.isEntryImmutable(key))
                return false;
            target.writeEntry(key, source.readEntry(key, QByteArray()));
        }
    }
    for (const auto &name : source.groupList()) {
        auto child = target.group(name);
        if (!copyMissing(source.group(name), child))
            return false;
    }
    return true;
}
} // namespace

LegacyInstallation legacyInstallation() {
    const auto path = QStandardPaths::locate(QStandardPaths::GenericDataLocation,
                                             QStringLiteral("kwin/scripts/") + QString::fromLatin1(LegacyScriptId) +
                                                 QStringLiteral("/metadata.json"));
    if (path.isEmpty())
        return LegacyInstallation::None;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 65536)
        return LegacyInstallation::Unknown;
    const auto contents = file.read(65537);
    if (contents.size() > 65536)
        return LegacyInstallation::Unknown;
    const auto plugin = QJsonDocument::fromJson(contents).object().value(QStringLiteral("KPlugin")).toObject();
    if (plugin.value(QStringLiteral("Id")) != QJsonValue(QString::fromLatin1(LegacyScriptId)))
        return LegacyInstallation::Unknown;
    auto website = QUrl(plugin.value(QStringLiteral("Website")).toString());
    QString repository = website.path();
    if (repository.endsWith(QLatin1Char('/')))
        repository.chop(1);
    if (website.scheme() != QLatin1String("https") || website.host() != QLatin1String("github.com"))
        return LegacyInstallation::Unknown;
    if (repository == QLatin1String("/PhobosK/kwin-minimize2tray") ||
        repository == QLatin1String("/PhobosK/kwin-windows2tray"))
        return LegacyInstallation::PhobosK;
    if (repository == QLatin1String("/luisbocanegra/kwin-minimize2tray"))
        return LegacyInstallation::Upstream;
    return LegacyInstallation::Unknown;
}

bool migrateConfiguration(KConfig &config, QString &error) {
    error.clear();
    KConfigGroup target(&config, ConfigGroup);
    KConfigGroup legacy(&config, LegacyConfigGroup);
    // Root settings always win, including an empty rules list. UI-only groups may be incomplete.
    if (!target.keyList().isEmpty() || !legacy.exists())
        return true;
    QDir().mkpath(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation));
    QLockFile lock(configLockPath()), oldLock(legacyLockPath());
    if (!lock.tryLock(0) || !oldLock.tryLock(0)) {
        error = QCoreApplication::translate(
            "Windows2Tray", "Another configuration window is saving. Automatic import will retry later.");
        return false;
    }
    config.reparseConfiguration();
    if (!target.keyList().isEmpty() || !legacy.exists())
        return true;
    int entries = 0;
    qsizetype bytes = 0;
    QVariantList checked;
    if (!copyable(legacy, entries, bytes)) {
        error = QCoreApplication::translate(
            "Windows2Tray", "The previous configuration exceeds the automatic import limits. It was not changed.");
        return false;
    }
    if (legacy.hasKey("rules") && !decodeRules(legacy.readEntry("rules", QString()), checked, error))
        return false;
    KConfigGroup plugins(&config, "Plugins");
    const QString enabledKey = QString::fromLatin1(ScriptId) + QStringLiteral("Enabled");
    const QString previousKey = QString::fromLatin1(LegacyScriptId) + QStringLiteral("Enabled");
    const bool copyEnabled = legacyInstallation() == LegacyInstallation::PhobosK && !plugins.hasKey(enabledKey) &&
                             plugins.hasKey(previousKey);
    if (!config.isConfigWritable(false) || target.isImmutable() ||
        (copyEnabled && plugins.isEntryImmutable(enabledKey))) {
        error = QCoreApplication::translate(
            "Windows2Tray", "The new configuration is read-only. The previous configuration was not changed.");
        return false;
    }
    if (!target.exists()) {
        legacy.copyTo(&target); // Includes UI preferences and previous schema backups.
    } else if (!copyMissing(legacy, target)) {
        config.markAsClean();
        config.reparseConfiguration();
        error = QCoreApplication::translate(
            "Windows2Tray", "The new configuration is read-only. The previous configuration was not changed.");
        return false;
    }
    target.writeEntry("identityMigrationSource", QString::fromLatin1(LegacyScriptId));
    if (copyEnabled)
        plugins.writeEntry(enabledKey, plugins.readEntry(previousKey, false));
    if (!config.sync()) {
        config.markAsClean();
        config.reparseConfiguration();
        error = QCoreApplication::translate(
            "Windows2Tray", "Automatic import could not be saved. The previous configuration was not changed.");
        return false;
    }
    return true;
}

bool retireLegacyConfiguration(KConfig &config, QString &error) {
    error.clear();
    if (legacyInstallation() != LegacyInstallation::PhobosK)
        return true;
    KConfigGroup plugins(&config, "Plugins");
    const QString key = QString::fromLatin1(LegacyScriptId) + QStringLiteral("Enabled");
    if (!plugins.readEntry(key, false))
        return true;
    QLockFile lock(configLockPath()), oldLock(legacyLockPath());
    if (!lock.tryLock(0) || !oldLock.tryLock(0)) {
        error = QCoreApplication::translate(
            "Windows2Tray", "Another configuration window is saving. The previous script could not be disabled.");
        return false;
    }
    config.reparseConfiguration();
    if (!plugins.readEntry(key, false))
        return true;
    if (!config.isConfigWritable(false) || plugins.isEntryImmutable(key)) {
        error = QCoreApplication::translate(
            "Windows2Tray", "The previous script is locked on. Disable it before starting KWin Windows2Tray.");
        return false;
    }
    plugins.writeEntry(key, false); // Keep all legacy rules/settings available for recovery.
    if (!config.sync()) {
        config.markAsClean();
        config.reparseConfiguration();
        error = QCoreApplication::translate(
            "Windows2Tray", "Disabling the previous script could not be saved. KWin Windows2Tray will stay inactive.");
        return false;
    }
    return true;
}
} // namespace Windows2Tray
