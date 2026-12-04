#pragma once

#include <QColor>
#include <QFileSystemWatcher>
#include <QObject>

class Theme : public QObject {
    Q_OBJECT
    Q_PROPERTY(QColor accent READ accent NOTIFY changed)
    Q_PROPERTY(int radius READ radius NOTIFY changed)

public:
    explicit Theme(QObject *parent = nullptr);
    QColor accent() const { return m_accent; }
    int radius() const { return m_radius; }

signals:
    void changed();

private:
    void reload();

    QFileSystemWatcher m_watcher;
    QColor m_accent = QColor("#FFD60A");
    int m_radius = 0;
};
