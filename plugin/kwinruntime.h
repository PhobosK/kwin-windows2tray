#pragma once
#include <QGuiApplication>
#include <QThread>
namespace Windows2Tray {
// KWin renamed its internal QPA; do not infer compositor access from a process name.
inline bool internalKWinPlatform(const QString &name = QGuiApplication::platformName()) {
    return name == QLatin1String("org.kde.kwin.qpa") || name == QLatin1String("wayland-org.kde.kwin.qpa");
}
// In-process scripting is available on both X11 and Wayland. The QPA check above
// is reserved for the native Wayland adapter, never general window management.
inline bool internalKWinHost(QObject *scripting) {
    return scripting && scripting->thread() == QThread::currentThread() && scripting->inherits("KWin::Scripting");
}
} // namespace Windows2Tray
