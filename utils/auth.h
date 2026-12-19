#ifndef AUTH_H
#define AUTH_H

#include <QString>
#include <QStringList>
#include <QNetworkCookie>
#include <QHttpServerRequest>
#include <QTimer>
#include "utils/config.h"
#include "utils/qtbcrypt.h"
#include "httpHelper.h"

typedef struct{
    QString id;
    QString username;
    QDateTime initTime;
} session;

inline QList<session> sessions;
inline QMutex sessionsMutex;

inline const QString hashing(const QString &string){
    QString key;
    {
        QMutexLocker locker(&config.mutex);
        key = config.encryption_key;
    }
    QString hashed = QtBCrypt::hashPassword(string, key);
    return hashed;
}

inline const QString generateSessionId(const QString &username){
    {
        QMutexLocker locker(&sessionsMutex);
        for (const auto &s : sessions){
            if (s.username == username) return s.id;
        }
    }

    QByteArray token(32, Qt::Uninitialized);
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(token.data()), token.size() / sizeof(quint32));
    QString id = QString::fromLatin1(token.toHex());

    QMutexLocker locker(&sessionsMutex);
    for (const auto &s : sessions){
        if (s.username == username) return s.id;
    }

    session newSession;
    newSession.id = id;
    newSession.username = username;
    newSession.initTime = QDateTime::currentDateTime();
    sessions.append(newSession);
    return id;
}

inline void removeSession(const QString &id){
    QMutexLocker locker(&sessionsMutex);
    sessions.removeIf([&](const session &s){
        return s.id == id;
    });
}

inline void removeUserSessions(const QString &username){
    QMutexLocker locker(&sessionsMutex);
    sessions.removeIf([&](const session &s){
        return s.username == username;
    });
}

inline bool isAuthValid(const QString &id){
    QMutexLocker locker(&sessionsMutex);
    for (const auto &session : sessions){
        if (session.id == id) return true;
    }
    return false;
}

inline QString getSessionUsername(const QString &id){
    QMutexLocker locker(&sessionsMutex);
    for (const auto &session : sessions){
        if (session.id == id) return session.username;
    }
    return "";
}

inline QString getRequestUsername(const QHttpServerRequest &request){
    if (auto id = getAuthCookie(request); id && isAuthValid(*id)) {
        return getSessionUsername(*id);
    }
    return "";
}

inline QString getWebSocketUsername(const QWebSocket *ws){
    if (!ws) return "";
    const QByteArray cookieHeader = ws->request().rawHeader("Cookie");
    if (cookieHeader.isEmpty()) return "";
    const QList<QByteArray> pairs = cookieHeader.split(';');
    for (const QByteArray &pair : pairs) {
        const QByteArray trimmed = pair.trimmed();
        const int eqPos = trimmed.indexOf('=');
        if (eqPos <= 0) continue;
        if (trimmed.left(eqPos).trimmed() == "sessionId") {
            const QString id = QString::fromUtf8(trimmed.mid(eqPos + 1).trimmed());
            if (!id.isEmpty() && isAuthValid(id)) {
                return getSessionUsername(id);
            }
            break;
        }
    }
    return "";
}

inline bool isAuthValid(const QString &username, const QString &password){
    QMutexLocker locker(&config.mutex);
    for (auto &account : config.accounts) {
        if (account.username == username &&
            account.password == password){
            return true;
        }
    }
    return false;
}

inline bool isAdmin(const QString &id){
    QString username = getSessionUsername(id);
    if (username.isEmpty()) return false;

    QMutexLocker locker(&config.mutex);
    for (auto &account : config.accounts) {
        if (account.username == username &&
            account.is_admin){
            return true;
        }
    }
    return false;
}

inline bool isAuthorized(const QHttpServerRequest &request){
    auto id = getAuthCookie(request);
    if (!id)
        return false;

    if (isAuthValid(*id)){
        if (isAdmin(*id))
            return true;
    }
    return false;
}

inline bool isDirectLocalhost(const QHttpServerRequest &request){
    if (!request.remoteAddress().isLoopback())
        return false;

    const auto &headers = request.headers();
    if (headers.contains("X-Forwarded-For") ||
        headers.contains("X-Real-IP") ||
        headers.contains("Forwarded") ||
        headers.contains("X-Forwarded-Host") ||
        headers.contains("X-Forwarded-Proto")) {
        return false;
    }

    QString host = QString::fromUtf8(headers.value(QHttpHeaders::WellKnownHeader::Host)).trimmed().toLower();
    if (host.startsWith('[')) {
        const qsizetype closeBracket = host.indexOf(']');
        if (closeBracket == -1) return false;
        host = host.left(closeBracket + 1);
    } else {
        const qsizetype colon = host.indexOf(':');
        if (colon != -1) host = host.left(colon);
    }

    return host == "localhost" || host == "127.0.0.1" || host == "[::1]";
}

inline bool canAccessAdmin(const QHttpServerRequest &request){
    return isDirectLocalhost(request) || isAuthorized(request);
}

inline const QByteArray setAuth(const QString &sessionId){
    QNetworkCookie cookie("sessionId", sessionId.toUtf8());
    cookie.setPath("/");
    cookie.setExpirationDate(QDateTime::currentDateTime().addDays(3));
    cookie.setHttpOnly(true);
    return cookie.toRawForm();
}

inline const QByteArray clearAuth(){
    QNetworkCookie cookie("sessionId", "");
    cookie.setPath("/");
    cookie.setExpirationDate(QDateTime::fromSecsSinceEpoch(0));
    cookie.setHttpOnly(true);
    return cookie.toRawForm();
}

inline void checkSessions() {
    constexpr qint64 expire_time = 3 * 24 * 60 * 60; // 3 days
    auto *timer = new QTimer(qApp);
    QObject::connect(timer, &QTimer::timeout, qApp, [expire_time]() {
        const QDateTime current_time = QDateTime::currentDateTime();
        QMutexLocker locker(&sessionsMutex);
        sessions.removeIf([&](const session &s){
            return s.initTime.secsTo(current_time) >= expire_time;
        });
    });
    timer->start(60 * 60 * 1000); // 1 hour
}


#endif // AUTH_H
