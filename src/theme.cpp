#include "theme.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>

Theme::Theme(QObject *parent) : QObject(parent) {
    auto *debounce = new QTimer(this);
    debounce->setSingleShot(true);
    debounce->setInterval(80);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [debounce] { debounce->start(); });
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [debounce] { debounce->start(); });
    connect(debounce, &QTimer::timeout, this, &Theme::reload);
    reload();
}

void Theme::reload() {
    const auto current = QDir::homePath() + "/.local/state/omarchy/current";
    const auto colors = current + "/theme/colors.toml";
    const auto watched = m_watcher.files() + m_watcher.directories();
    if (!watched.isEmpty())
        m_watcher.removePaths(watched);
    for (const auto &path : {QFileInfo(current).absolutePath(), current, current + "/theme", colors}) {
        if (QFileInfo::exists(path))
            m_watcher.addPath(path);
    }

    QColor accent("#FFD60A");
    QFile file(colors);
    if (file.open(QIODevice::ReadOnly)) {
        static const QRegularExpression key(R"re(^\s*accent\s*=\s*["'](#[0-9a-fA-F]{6})["'])re",
                                            QRegularExpression::MultilineOption);
        const auto match = key.match(QString::fromUtf8(file.readAll()));
        if (match.hasMatch())
            accent = QColor(match.captured(1));
    }
    if (m_accent != accent) {
        m_accent = accent;
        emit changed();
    }

    if (!qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE")) {
        auto *process = new QProcess(this);
        connect(process, &QProcess::finished, this, [this, process](int code, QProcess::ExitStatus status) {
            if (code == 0 && status == QProcess::NormalExit) {
                const auto result = QJsonDocument::fromJson(process->readAllStandardOutput()).object();
                const auto radius = qBound(0, result.value("int").toInt(), 24);
                if (m_radius != radius) {
                    m_radius = radius;
                    emit changed();
                }
            }
            process->deleteLater();
        });
        connect(process, &QProcess::errorOccurred, process, [process](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart)
                process->deleteLater();
        });
        process->start("hyprctl", {"-j", "getoption", "decoration:rounding"});
        QTimer::singleShot(500, process, &QProcess::kill);
    }
}
