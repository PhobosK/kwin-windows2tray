#pragma once

#include <QMetaProperty>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVariantList>

class SessionProcess;

// Observe a transition on KWin's current in-process session state property.
class SessionTermination : public QObject {
    Q_OBJECT
  public:
    explicit SessionTermination(QObject *parent = nullptr);
    static bool supported();
    void observe(bool enabled);
    bool observing() const { return !m_source.isNull(); }
    bool canTerminate() const;
    void terminate(const QVariantList &windows, const QVariantList &rules, const SessionProcess &process);

  signals:
    void closingRequested();

  private slots:
    void stateChanged();

  private:
    enum class State { Unknown, NotQuitting, Quitting };
    State currentState() const;
    QPointer<QObject> m_source;
    QMetaProperty m_property;
    QMetaObject::Connection m_stateConnection;
    QTimer m_dispatch;
    State m_lastState = State::Unknown;
    quint64 m_generation = 0;
    bool m_delivering = false;
};

bool kernelSupportsProcessIdentity();
QString sessionProcessPluginPath();
