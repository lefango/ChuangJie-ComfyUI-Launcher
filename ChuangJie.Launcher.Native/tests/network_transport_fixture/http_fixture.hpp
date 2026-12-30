#pragma once

#include <QByteArray>
#include <QHostAddress>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>
#include <QVector>

#include <functional>
#include <utility>

namespace cj::network::test {

struct HttpRequest {
    QByteArray method;
    QByteArray target;
    QMap<QByteArray, QByteArray> headers;
};

struct HttpReply {
    int status = 200;
    QByteArray reason = "OK";
    QByteArray body;
    QMap<QByteArray, QByteArray> headers;
    int headerDelayMs = 0;
    int bodyChunkSize = 0;
    int bodyChunkDelayMs = 0;
    int closeAfterBodyBytes = -1;
    int disconnectDelayMs = 0;
};

class HttpFixture final : public QObject {
public:
    using Handler = std::function<HttpReply(const HttpRequest&)>;

    explicit HttpFixture(Handler handler, QObject* parent = nullptr)
        : QObject(parent), handler_(std::move(handler))
    {
        QObject::connect(&server_, &QTcpServer::newConnection, this, [this] {
            while (auto* socket = server_.nextPendingConnection()) {
                buffers_.insert(socket, {});
                QObject::connect(socket, &QTcpSocket::readyRead, this,
                    [this, socket] { readRequest(socket); });
                QObject::connect(socket, &QTcpSocket::disconnected, this,
                    [this, socket] {
                        buffers_.remove(socket);
                        socket->deleteLater();
                    });
            }
        });
        if (!server_.listen(QHostAddress::LocalHost, 0))
            qFatal("Unable to start local HTTP fixture: %s", qPrintable(server_.errorString()));
    }

    ~HttpFixture() override
    {
        for (auto* socket : server_.findChildren<QTcpSocket*>(Qt::FindDirectChildrenOnly))
            QObject::disconnect(socket, nullptr, this, nullptr);
    }

    QUrl url(const QByteArray& path = "/") const
    {
        QUrl result;
        result.setScheme(QStringLiteral("http"));
        result.setHost(QStringLiteral("127.0.0.1"));
        result.setPort(server_.serverPort());
        result.setPath(QString::fromUtf8(path));
        return result;
    }

    void setHandler(Handler handler) { handler_ = std::move(handler); }
    const QVector<HttpRequest>& requests() const { return requests_; }
    int requestCount() const { return requests_.size(); }

private:
    void readRequest(QTcpSocket* socket)
    {
        if (!buffers_.contains(socket))
            return;

        auto& buffer = buffers_[socket];
        buffer.append(socket->readAll());
        const auto headerEnd = buffer.indexOf("\r\n\r\n");
        if (headerEnd < 0)
            return;

        const auto lines = buffer.left(headerEnd).split('\n');
        if (lines.isEmpty())
            return;
        const auto startLine = lines.first().trimmed().split(' ');
        if (startLine.size() < 2)
            return;

        HttpRequest request;
        request.method = startLine.at(0);
        request.target = startLine.at(1);
        for (qsizetype i = 1; i < lines.size(); ++i) {
            const auto separator = lines.at(i).indexOf(':');
            if (separator <= 0)
                continue;
            request.headers.insert(lines.at(i).left(separator).trimmed().toLower(),
                lines.at(i).mid(separator + 1).trimmed());
        }
        requests_.append(request);
        buffers_.remove(socket);
        replyTo(socket, handler_(request));
    }

    void replyTo(QTcpSocket* socket, HttpReply reply)
    {
        auto responseHeaders = reply.headers;
        bool hasContentLength = false;
        bool hasConnection = false;
        for (auto it = responseHeaders.cbegin(); it != responseHeaders.cend(); ++it) {
            hasContentLength |= it.key().compare("content-length", Qt::CaseInsensitive) == 0;
            hasConnection |= it.key().compare("connection", Qt::CaseInsensitive) == 0;
        }
        if (!hasContentLength)
            responseHeaders.insert("Content-Length", QByteArray::number(reply.body.size()));
        if (!hasConnection)
            responseHeaders.insert("Connection", "close");

        QByteArray response = "HTTP/1.1 " + QByteArray::number(reply.status)
            + " " + reply.reason + "\r\n";
        for (auto it = responseHeaders.cbegin(); it != responseHeaders.cend(); ++it)
            response += it.key() + ": " + it.value() + "\r\n";
        response += "\r\n";

        QPointer<QTcpSocket> guarded(socket);
        QTimer::singleShot(qMax(0, reply.headerDelayMs), this,
            [this, guarded, response, reply = std::move(reply)] {
                if (!guarded)
                    return;
                guarded->write(response);
                guarded->flush();
                sendBody(guarded, reply, 0);
            });
    }

    void sendBody(QPointer<QTcpSocket> socket, const HttpReply& reply, int offset)
    {
        if (!socket)
            return;
        const int bodyLimit = reply.closeAfterBodyBytes >= 0
            ? qMin(reply.body.size(), reply.closeAfterBodyBytes)
            : reply.body.size();
        if (offset >= bodyLimit) {
            if (reply.disconnectDelayMs > 0)
                QTimer::singleShot(reply.disconnectDelayMs, this, [socket] {
                    if (socket)
                        socket->disconnectFromHost();
                });
            else
                socket->disconnectFromHost();
            return;
        }

        const int chunkSize = reply.bodyChunkSize > 0 ? reply.bodyChunkSize : bodyLimit;
        const int count = qMin(chunkSize, bodyLimit - offset);
        socket->write(reply.body.constData() + offset, count);
        socket->flush();
        const int nextOffset = offset + count;
        if (nextOffset >= bodyLimit) {
            if (reply.disconnectDelayMs > 0)
                QTimer::singleShot(reply.disconnectDelayMs, this, [socket] {
                    if (socket)
                        socket->disconnectFromHost();
                });
            else
                socket->disconnectFromHost();
            return;
        }
        QTimer::singleShot(qMax(0, reply.bodyChunkDelayMs), this,
            [this, socket, reply, nextOffset] { sendBody(socket, reply, nextOffset); });
    }

    Handler handler_;
    QMap<QTcpSocket*, QByteArray> buffers_;
    QVector<HttpRequest> requests_;
    QTcpServer server_;
};

} // namespace cj::network::test
