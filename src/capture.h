#pragma once

#include <QByteArrayView>
#include <QObject>
#include <QSize>
#include <memory>

class Capture : public QObject {
    Q_OBJECT

public:
    explicit Capture(QObject *parent = nullptr);
    ~Capture() override;

    enum class OpenResult { Ready, OutputPending, Unavailable };
    OpenResult open(const QString &outputName);
    bool request();
    void close();

signals:
    void frame(QByteArrayView pixels);
    void failed(const QString &message);

private:
    struct Connection;
    std::unique_ptr<Connection> m_connection;
};
