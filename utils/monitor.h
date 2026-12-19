#ifndef MONITOR_H
#define MONITOR_H

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QHostAddress>
#include <QHttpServerRequest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QMetaObject>
#include <QMutex>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QWebSocket>
#include <atomic>

enum WS_EVENTS : uint8_t {
    WS_SEND = 0,
    WS_UPLOAD_START = 1,
    WS_UPLOAD_COMPLETED = 2,
    WS_UPLOAD_ERROR = 3,
    WS_DASHBOARD_INIT = 4,
    WS_ACTION_LOG = 5,
    WS_TRANSFERS_UPDATE = 6,
    WS_CLEAR_LOGS = 7
};

inline QString normalizeIpAddress(const QHostAddress &addr) {
    bool ok = false;
    const quint32 ipv4 = addr.toIPv4Address(&ok);
    if (ok) return QHostAddress(ipv4).toString();
    return addr.toString();
}

inline QString getClientIp(const QHttpServerRequest &request) {
    const auto &headers = request.headers();
    if (headers.contains("X-Forwarded-For")) {
        const QString first = QString::fromUtf8(headers.value("X-Forwarded-For")).section(',', 0, 0).trimmed();
        if (!first.isEmpty()) return first;
    }
    if (headers.contains("X-Real-IP")) {
        const QString ip = QString::fromUtf8(headers.value("X-Real-IP")).trimmed();
        if (!ip.isEmpty()) return ip;
    }
    return normalizeIpAddress(request.remoteAddress());
}

inline QString getWebSocketClientIp(const QWebSocket *ws) {
    if (!ws) return {};
    const QNetworkRequest req = ws->request();
    if (req.hasRawHeader("X-Forwarded-For")) {
        const QString first = QString::fromUtf8(req.rawHeader("X-Forwarded-For")).section(',', 0, 0).trimmed();
        if (!first.isEmpty()) return first;
    }
    if (req.hasRawHeader("X-Real-IP")) {
        const QString ip = QString::fromUtf8(req.rawHeader("X-Real-IP")).trimmed();
        if (!ip.isEmpty()) return ip;
    }
    return normalizeIpAddress(ws->peerAddress());
}

struct ActionLogEntry {
    quint64 id = 0;
    QString time;
    QString action;
    QString user;
    QString ip;
    QString detail;

    QJsonObject toJson() const {
        return {
            {"id", static_cast<qint64>(id)},
            {"time", time},
            {"action", action},
            {"user", user},
            {"ip", ip},
            {"detail", detail}
        };
    }
};

struct TransferEntry {
    quint64 id = 0;
    QString type; // "download", "upload", "tar"
    QString name;
    QString ip;
    QString user;
    qint64 totalBytes = 0;
    qint64 transferredBytes = 0;
    qint64 lastSampleBytes = 0;
    qint64 lastSampleMs = 0;
    double speedBps = 0.0;

    QJsonObject toJson() const {
        return {
            {"id", static_cast<qint64>(id)},
            {"type", type},
            {"name", name},
            {"ip", ip},
            {"user", user},
            {"total", totalBytes},
            {"transferred", transferredBytes},
            {"speed", speedBps}
        };
    }
};

class Monitor {
public:
    static Monitor &instance() {
        static Monitor inst;
        return inst;
    }

    // Admin WebSocket registration (call on Qt main thread only)
    void addAdminSocket(QWebSocket *ws) {
        if (!ws) return;
        ensureTimer();
        m_adminSockets.insert(ws);
        if (!m_timer->isActive()) {
            m_timer->start(500);
        }

        // Send initial snapshot
        QJsonObject payload;
        {
            QMutexLocker locker(&m_mutex);
            QJsonArray logsArr;
            for (const auto &entry : m_logs) logsArr.append(entry.toJson());
            payload["logs"] = logsArr;
            payload["transfers"] = buildTransfersJsonLocked(false);
        }

        QJsonObject msg;
        msg["event"] = static_cast<int>(WS_DASHBOARD_INIT);
        msg["data"] = payload;
        ws->sendTextMessage(QString::fromUtf8(QJsonDocument(msg).toJson(QJsonDocument::Compact)));
    }

    void removeAdminSocket(QWebSocket *ws) {
        m_adminSockets.remove(ws);
        if (m_adminSockets.isEmpty() && m_timer && m_timer->isActive()) {
            m_timer->stop();
        }
    }

    bool isAdminSocket(QWebSocket *ws) const {
        return m_adminSockets.contains(ws);
    }

    void clearLogs() {
        {
            QMutexLocker locker(&m_mutex);
            m_logs.clear();
        }
        broadcastMessage(WS_CLEAR_LOGS, QJsonValue::Null);
    }

    // Thread-safe action logging
    void addActionLog(const QString &action, const QString &user, const QString &ip, const QString &detail) {
        ActionLogEntry entry;
        entry.id = ++m_nextLogId;
        entry.time = QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss");
        entry.action = action;
        entry.user = user.isEmpty() ? QStringLiteral("guest") : user;
        entry.ip = ip;
        entry.detail = detail;

        {
            QMutexLocker locker(&m_mutex);
            m_logs.append(entry);
            while (m_logs.size() > kMaxLogs) {
                m_logs.removeFirst();
            }
        }

        const QJsonObject json = entry.toJson();
        QMetaObject::invokeMethod(qApp, [this, json]() {
            broadcastMessage(WS_ACTION_LOG, json);
        }, Qt::QueuedConnection);
    }

    // Thread-safe live transfer tracking
    quint64 startTransfer(const QString &type, const QString &name, const QString &ip, const QString &user, qint64 totalBytes) {
        const quint64 id = ++m_nextTransferId;
        const qint64 nowMs = m_clock.elapsed();

        TransferEntry entry;
        entry.id = id;
        entry.type = type;
        entry.name = name;
        entry.ip = ip;
        entry.user = user.isEmpty() ? QStringLiteral("guest") : user;
        entry.totalBytes = totalBytes;
        entry.lastSampleMs = nowMs;

        {
            QMutexLocker locker(&m_mutex);
            m_transfers.insert(id, entry);
        }

        scheduleTransfersPush();
        return id;
    }

    void updateTransfer(quint64 id, qint64 deltaBytes) {
        if (id == 0 || deltaBytes <= 0) return;
        QMutexLocker locker(&m_mutex);
        auto it = m_transfers.find(id);
        if (it != m_transfers.end()) {
            it->transferredBytes += deltaBytes;
        }
    }

    void endTransfer(quint64 id) {
        if (id == 0) return;
        bool removed = false;
        {
            QMutexLocker locker(&m_mutex);
            removed = m_transfers.remove(id) > 0;
        }
        if (removed) {
            scheduleTransfersPush();
        }
    }

private:
    static constexpr int kMaxLogs = 200;

    Monitor() {
        m_clock.start();
    }

    void ensureTimer() {
        if (m_timer) return;
        m_timer = new QTimer(qApp);
        QObject::connect(m_timer, &QTimer::timeout, qApp, [this]() {
            pushTransfersNow(true);
        });
    }

    void scheduleTransfersPush() {
        if (!qApp) return;
        QMetaObject::invokeMethod(qApp, [this]() {
            if (!m_adminSockets.isEmpty()) {
                pushTransfersNow(false);
            }
        }, Qt::QueuedConnection);
    }

    void pushTransfersNow(bool sampleSpeed) {
        if (m_adminSockets.isEmpty()) return;
        QJsonArray arr;
        {
            QMutexLocker locker(&m_mutex);
            arr = buildTransfersJsonLocked(sampleSpeed);
        }
        broadcastMessage(WS_TRANSFERS_UPDATE, arr);
    }

    QJsonArray buildTransfersJsonLocked(bool sampleSpeed) {
        const qint64 nowMs = m_clock.elapsed();
        QJsonArray arr;
        for (auto it = m_transfers.begin(); it != m_transfers.end(); ++it) {
            if (sampleSpeed) {
                const qint64 elapsedMs = nowMs - it->lastSampleMs;
                if (elapsedMs > 0) {
                    const qint64 delta = it->transferredBytes - it->lastSampleBytes;
                    it->speedBps = (static_cast<double>(delta) * 1000.0) / static_cast<double>(elapsedMs);
                    it->lastSampleBytes = it->transferredBytes;
                    it->lastSampleMs = nowMs;
                }
            }
            arr.append(it->toJson());
        }
        return arr;
    }

    void broadcastMessage(uint8_t event, const QJsonValue &data) {
        if (m_adminSockets.isEmpty()) return;
        QJsonObject msg;
        msg["event"] = static_cast<int>(event);
        msg["data"] = data;
        const QString text = QString::fromUtf8(QJsonDocument(msg).toJson(QJsonDocument::Compact));
        for (QWebSocket *ws : std::as_const(m_adminSockets)) {
            if (ws && ws->isValid()) {
                ws->sendTextMessage(text);
            }
        }
    }

    QMutex m_mutex;
    QElapsedTimer m_clock;
    QList<ActionLogEntry> m_logs;
    QHash<quint64, TransferEntry> m_transfers;
    QSet<QWebSocket *> m_adminSockets; // main thread only
    QTimer *m_timer = nullptr;         // main thread only
    std::atomic<quint64> m_nextLogId{0};
    std::atomic<quint64> m_nextTransferId{0};
};

#endif // MONITOR_H
