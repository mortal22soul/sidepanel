#pragma once

#include <QJsonObject>
#include <QObject>
#include <QVariantMap>

class Backend;

bool hostRunning();
bool ensureHost();
int runHost(Backend &backend);

class HostControl : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap state READ state NOTIFY changed)

public:
    explicit HostControl(QObject *parent = nullptr);
    QVariantMap state() const { return m_state.toVariantMap(); }
    Q_INVOKABLE bool command(const QString &action, const QVariantMap &options = {});
    Q_INVOKABLE void refreshNetworks();
    Q_INVOKABLE void copyLink() const;
    Q_INVOKABLE void copyDiagnostics() const;

signals:
    void changed();

private:
    QJsonObject m_state;
};
