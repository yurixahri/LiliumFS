#ifndef HTTPHELPER_H
#define HTTPHELPER_H

#include <QHttpHeaders>
#include <QTcpServer>
#include <QHttpServer>
#include <QJsonParseError>
#include <QJsonDocument>
#include <QNetworkCookie>
#include <QFile>
#include <QIODevice>
#include <utils/log.h>
#include "utils/monitor.h"
#include <memory>
#include <optional>

class FileRangeDevice : public QIODevice {
public:
    FileRangeDevice(std::unique_ptr<QFile> file, qint64 start, qint64 length, quint64 transferId = 0, QObject *parent = nullptr)
        : QIODevice(parent), m_file(std::move(file)), m_start(start), m_length(length), m_transferId(transferId) {
        m_file->seek(m_start);
        open(QIODevice::ReadOnly | QIODevice::Unbuffered);
    }

    ~FileRangeDevice() override {
        if (m_transferId != 0) {
            Monitor::instance().endTransfer(m_transferId);
        }
    }

    bool isSequential() const override { return false; }
    qint64 size() const override { return m_length; }
    qint64 bytesAvailable() const override { return m_length - m_pos; }
    bool atEnd() const override { return m_pos >= m_length; }

    bool seek(qint64 pos) override {
        if (pos < 0 || pos > m_length) return false;
        if (!QIODevice::seek(pos)) return false;
        m_pos = pos;
        return m_file->seek(m_start + pos);
    }

protected:
    qint64 readData(char *data, qint64 maxSize) override {
        const qint64 remaining = m_length - m_pos;
        if (remaining <= 0) return 0;
        const qint64 n = m_file->read(data, qMin(maxSize, remaining));
        if (n > 0) {
            m_pos += n;
            if (m_transferId != 0) {
                Monitor::instance().updateTransfer(m_transferId, n);
            }
        }
        return n;
    }

    qint64 writeData(const char *, qint64) override { return -1; }

private:
    std::unique_ptr<QFile> m_file;
    qint64 m_start = 0;
    qint64 m_length = 0;
    qint64 m_pos = 0;
    quint64 m_transferId = 0;
};

struct headerFlags {
    bool cors = true;
    bool cache = true;
};

inline QHttpHeaders createHeaders(headerFlags flags = {}, QHttpHeaders headers = {}) {
    if (flags.cors) {
        headers.replaceOrAppend("Access-Control-Allow-Origin", "*");
        headers.replaceOrAppend("Access-Control-Allow-Methods", "GET, POST");
        headers.replaceOrAppend("Access-Control-Allow-Headers", "Content-Type, *");
        headers.replaceOrAppend("Cross-Origin-Resource-Policy", "cross-origin");
    }
    if (!flags.cache) {
        headers.replaceOrAppend("Cache-Control", "no-store, no-cache, must-revalidate");
        headers.replaceOrAppend("Pragma", "no-cache");
    }
    return headers;
}

inline bool tcpStart(QTcpServer *&tcpServer, QHttpServer &server, const uint16_t &port){
    auto *nextServer = new QTcpServer();
    if (!nextServer->listen(QHostAddress::Any, port) || !server.bind(nextServer)) {
        logError("Server failed to listen on a port " + std::to_string(port));
        delete nextServer;
        return false;
    }
    tcpServer = nextServer;
    logSuccess("Server established successfully on port " + std::to_string(port));
    return true;
}

inline bool tcpReload(QTcpServer *&tcpServer, QHttpServer &server, const uint16_t &port){
    auto *nextServer = new QTcpServer();
    if (!nextServer->listen(QHostAddress::Any, port) || !server.bind(nextServer)) {
        logError("Server failed to listen on a port " + std::to_string(port));
        delete nextServer;
        return false;
    }

    if (tcpServer) {
        if (tcpServer->isListening()) {
            logWarning("Server is closing on port " + std::to_string(tcpServer->serverPort()));
            tcpServer->close();
        }
        tcpServer->deleteLater();
    }

    tcpServer = nextServer;
    logSuccess("Server established successfully on port " + std::to_string(port));
    return true;
}

// QHttpServerResponse sendWithCors(QHttpServerResponse &res){
//     res.setHeaders(createHeaders());
// }

// std::optional<QHttpServerResponse> isBodyInvalid(QJsonParseError &err, QJsonDocument &doc) {
//     if (err.error != QJsonParseError::NoError) {
//         QHttpServerResponse response("Invalid JSON", QHttpServerResponse::StatusCode::BadRequest);
//         response.setHeaders(createHeaders(.cache = false));
//         return response;
//     }

//     if (!doc.isObject()) {
//         QHttpServerResponse response("Expected JSON object", QHttpServerResponse::StatusCode::BadRequest);
//         response.setHeaders(createHeaders(.cache = false));
//         return response;
//     }

//     return std::nullopt;
// }

inline std::optional<QHttpServerResponse> parseBody(QJsonDocument &doc, const QByteArray &raw){
    QJsonParseError err;
    doc = QJsonDocument::fromJson(raw, &err);

    if (err.error != QJsonParseError::NoError) {
        return QHttpServerResponse("Invalid JSON", QHttpServerResponse::StatusCode::BadRequest);
    }

    if (!doc.isObject()) {
        return QHttpServerResponse("Expected JSON object", QHttpServerResponse::StatusCode::BadRequest);
    }

    return std::nullopt;
}

inline std::optional<QHttpServerResponse> isContentTypeInvalid(const QHttpServerRequest &request, const std::string &type) {
    const auto contentType = request.value("Content-Type");
    if (!contentType.contains(type)) {
        return QHttpServerResponse("Unsupported Media Type", QHttpServerResponse::StatusCode::UnsupportedMediaType);
    }

    return std::nullopt;
}



inline std::optional<QMap<QString, QString>> getCookies(const QHttpServerRequest &request){
    QByteArrayView cookieHeader = request.headers().value(QHttpHeaders::WellKnownHeader::Cookie);

    if (cookieHeader.isEmpty()) return std::nullopt;

    QMap<QString, QString> cookies;
    const QList<QByteArray> pairs = cookieHeader.toByteArray().split(';');

    for (const QByteArray &pair : pairs) {
        QByteArray trimmed = pair.trimmed();
        if (trimmed.isEmpty())
            continue;

        int eqPos = trimmed.indexOf('=');
        if (eqPos <= 0)
            continue; // skip invalid cookies like "Secure" or "HttpOnly"

        QString name = QString::fromUtf8(trimmed.left(eqPos).trimmed());
        QString value = QString::fromUtf8(trimmed.mid(eqPos + 1).trimmed());

        cookies.insert(name, value);
    }

    return cookies;
}

inline std::optional<QString> getAuthCookie(const QHttpServerRequest &request){
    auto cookies = getCookies(request);
    if (!cookies)
        return std::nullopt;

    QString sessionId = std::move(*cookies).value("sessionId");
    if (sessionId.isEmpty())
        return std::nullopt;

    return sessionId;
}



inline QHttpServerResponse sendStatus(QHttpServerResponse::StatusCode status){
    return QHttpServerResponse(status);
}

inline QHttpServerResponse sendStatus(const QString message, const QHttpServerResponse::StatusCode status){
    return QHttpServerResponse(message, status);
}



#endif // HTTPHELPER_H
