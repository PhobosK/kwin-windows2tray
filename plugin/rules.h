#pragma once

#include <KConfig>
#include <QVariantList>
#include <QVariantMap>
#include <optional>

class QObject;
class KConfigGroup;

namespace Windows2Tray {
inline constexpr auto ApplicationId = "io.github.phobosk.Windows2Tray";
inline constexpr auto ScriptId = "windows2tray";
inline constexpr auto ConfigService = "io.github.phobosk.Windows2Tray.Configuration";
inline constexpr auto ConfigGroup = "Script-windows2tray";
inline constexpr int MaxRules = 1024;

QVariantMap windowProperties(QObject *window);
QString configLockPath();
QVariantMap newRule();
QVariantMap automaticRule(const QVariantMap &window, const QVariantMap &widerRule, const QVariantList &windows,
                          QString &error);
QString encodeRules(const QVariantList &rules, bool indented = false);
bool decodeRules(const QString &json, QVariantList &rules, QString &error);
struct RuleLoadResult {
    std::optional<QVariantList> rules; // Valid read-only rules can accompany a persistence warning.
    QString error;
    QString busyLock;
    const char *sourceGroup = ConfigGroup;
};
std::optional<QVariantList> readStoredRules(const KConfigGroup &group, QString &warning);
RuleLoadResult readRules(KConfig &config);
QVariantMap readSettings(KConfig &config, const char *groupName = ConfigGroup);
QString desktopIdentity(QString value);
bool protectedIdentity(const QString &value);
bool protectedWindow(const QVariantMap &window);
QString windowType(const QVariantMap &window);
QString eligibleWindowType(const QVariantMap &window);
QString matchFailure(const QVariantMap &rule, const QVariantMap &window);
QString ruleSummary(const QVariantMap &rule);
QString searchText(const QVariantMap &rule);
} // namespace Windows2Tray
