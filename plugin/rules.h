#pragma once

#include <KConfig>
#include <QVariantList>
#include <QVariantMap>

class QObject;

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
QVariantList readRules(KConfig &config, QString &error);
QVariantMap readSettings(KConfig &config);
QString desktopIdentity(QString value);
bool protectedIdentity(const QString &value);
bool protectedWindow(const QVariantMap &window);
QString windowType(const QVariantMap &window);
QString matchFailure(const QVariantMap &rule, const QVariantMap &window);
QString ruleSummary(const QVariantMap &rule);
QString searchText(const QVariantMap &rule);
} // namespace Windows2Tray
