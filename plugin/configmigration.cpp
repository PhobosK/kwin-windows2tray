#include "configmigration.h"
#include "rules.h"

#include <KConfigGroup>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QStandardPaths>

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

bool tryConfigLock(QLockFile &lock, QString &busyLock) {
    if (lock.tryLock(0))
        return true;
    if (lock.error() == QLockFile::LockFailedError)
        busyLock = lock.fileName();
    return false;
}

LegacyInstallation legacyInstallation(QString *entryPoint) {
    const auto path = QStandardPaths::locate(QStandardPaths::GenericDataLocation,
                                             QStringLiteral("kwin/scripts/") + QString::fromLatin1(LegacyScriptId) +
                                                 QStringLiteral("/metadata.json"));
    if (path.isEmpty())
        return LegacyInstallation::None;
    const QFileInfo metadata(path);
    QFile file(path);
    if (!metadata.isFile() || metadata.isSymLink() || !file.open(QIODevice::ReadOnly) || file.size() > 65536)
        return LegacyInstallation::Unknown;
    const auto contents = file.read(65537);
    if (contents.size() > 65536 || file.error() != QFileDevice::NoError)
        return LegacyInstallation::Unknown;
    const auto plugin = QJsonDocument::fromJson(contents).object().value(QStringLiteral("KPlugin")).toObject();
    if (plugin.value(QStringLiteral("Id")) != QJsonValue(QString::fromLatin1(LegacyScriptId)))
        return LegacyInstallation::Unknown;
    auto website = plugin.value(QStringLiteral("Website")).toString();
    if (website.endsWith(QLatin1Char('/')))
        website.chop(1);
    if (website == QLatin1String("https://github.com/PhobosK/kwin-minimize2tray") ||
        website == QLatin1String("https://github.com/PhobosK/kwin-windows2tray")) {
        if (entryPoint)
            *entryPoint = metadata.dir().absoluteFilePath(QStringLiteral("contents/ui/main.qml"));
        return LegacyInstallation::PhobosK;
    }
    if (website == QLatin1String("https://github.com/luisbocanegra/kwin-minimize2tray"))
        return LegacyInstallation::Upstream;
    return LegacyInstallation::Unknown;
}

MigrationResult migrateConfiguration(KConfig &config, QString &error, QString &busyLock) {
    error.clear();
    KConfigGroup target(&config, ConfigGroup);
    KConfigGroup legacy(&config, LegacyConfigGroup);
    // Root settings always win, including an empty rules list. UI-only groups may be incomplete.
    if (!target.keyList().isEmpty() || !legacy.exists())
        return MigrationResult::Current;
    QDir().mkpath(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation));
    QLockFile lock(configLockPath()), oldLock(legacyLockPath());
    const bool locked = tryConfigLock(lock, busyLock) && tryConfigLock(oldLock, busyLock);
    if (!locked && !busyLock.isEmpty()) {
        error = QCoreApplication::translate(
            "Windows2Tray", "Another configuration window is saving. Automatic import will retry later.");
        return MigrationResult::Failed;
    }
    config.reparseConfiguration();
    if (!target.keyList().isEmpty() || !legacy.exists())
        return MigrationResult::Current;
    int entries = 0;
    qsizetype bytes = 0;
    if (!copyable(legacy, entries, bytes)) {
        error = QCoreApplication::translate(
            "Windows2Tray", "The previous configuration exceeds the automatic import limits. It was not changed.");
        return MigrationResult::Failed;
    }
    if (!readStoredRules(legacy, error))
        return MigrationResult::Failed;
    KConfigGroup plugins(&config, "Plugins");
    const QString enabledKey = QString::fromLatin1(ScriptId) + QStringLiteral("Enabled");
    const QString previousKey = QString::fromLatin1(LegacyScriptId) + QStringLiteral("Enabled");
    const bool copyEnabled = legacyInstallation() == LegacyInstallation::PhobosK && !plugins.hasKey(enabledKey) &&
                             plugins.hasKey(previousKey);
    if (!locked) {
        error = QCoreApplication::translate(
            "Windows2Tray", "Automatic import could not be saved. The previous configuration was not changed.");
        return MigrationResult::UseReadOnlyLegacy;
    }
    if (!config.isConfigWritable(false) || target.isImmutable() ||
        (copyEnabled && plugins.isEntryImmutable(enabledKey))) {
        error = QCoreApplication::translate(
            "Windows2Tray", "The new configuration is read-only. The previous configuration was not changed.");
        return MigrationResult::UseReadOnlyLegacy;
    }
    if (!target.exists()) {
        legacy.copyTo(&target); // Includes UI preferences and previous schema backups.
    } else if (!copyMissing(legacy, target)) {
        config.markAsClean();
        config.reparseConfiguration();
        error = QCoreApplication::translate(
            "Windows2Tray", "The new configuration is read-only. The previous configuration was not changed.");
        return MigrationResult::UseReadOnlyLegacy;
    }
    target.writeEntry("identityMigrationSource", QString::fromLatin1(LegacyScriptId));
    if (copyEnabled)
        plugins.writeEntry(enabledKey, plugins.readEntry(previousKey, false));
    if (!config.sync()) {
        config.markAsClean();
        config.reparseConfiguration();
        error = QCoreApplication::translate(
            "Windows2Tray", "Automatic import could not be saved. The previous configuration was not changed.");
        return MigrationResult::UseReadOnlyLegacy;
    }
    return MigrationResult::Current;
}

bool retireLegacyConfiguration(KConfig &config, const QString &expectedEntryPoint, QString &error, QString &busyLock) {
    error.clear();
    KConfigGroup plugins(&config, "Plugins");
    const QString key = QString::fromLatin1(LegacyScriptId) + QStringLiteral("Enabled");
    if (!plugins.readEntry(key, false))
        return true;
    QLockFile lock(configLockPath()), oldLock(legacyLockPath());
    if (!tryConfigLock(lock, busyLock) || !tryConfigLock(oldLock, busyLock)) {
        error = busyLock.isEmpty()
            ? QCoreApplication::translate("Windows2Tray", "Disabling the previous script could not be saved. KWin Windows2Tray will stay inactive.")
            : QCoreApplication::translate("Windows2Tray", "Another configuration window is saving. The previous script could not be disabled.");
        return false;
    }
    config.reparseConfiguration();
    if (!plugins.readEntry(key, false))
        return true;
    QString entryPoint;
    if (legacyInstallation(&entryPoint) != LegacyInstallation::PhobosK || entryPoint != expectedEntryPoint) {
        error = QCoreApplication::translate("Windows2Tray", "The previous installation changed. Check it in KWin Scripts.");
        return false;
    }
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
