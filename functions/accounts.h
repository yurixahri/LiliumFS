#ifndef ACCOUNTS_H
#define ACCOUNTS_H

#include <QHttpServerResponse>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QFuture>
#include <QThreadPool>
#include <QtConcurrent>
#include "httpHelper.h"
#include "utils/config.h"
#include "utils/auth.h"
#include "functions/sources.h"

inline QFuture<QHttpServerResponse> addAccount(const QHttpServerRequest &request, QThreadPool &authPool){
    if (auto isInvalid = isContentTypeInvalid(request, "application/json")){
        return QtFuture::makeReadyValueFuture(std::move(isInvalid.value()));
    }

    QByteArray rawBody = request.body();
    return QtConcurrent::run(&authPool, [rawBody]() -> QHttpServerResponse {
        QJsonDocument doc;
        if (auto isInvalid = parseBody(doc, rawBody)){
            return std::move(isInvalid.value());
        }

        QJsonObject body = doc.object();
        static const QRegularExpression isUsernameValid(R"(^\w{3,}$)"); // username can only contains character, number and underscore
        static const QRegularExpression isPasswordValid(R"(^[ -~]{6,}$)"); // password can only contains ASCII character
        QString username = body.value("username").toString();
        QString password = body.value("password").toString();

        if (!isUsernameValid.match(username).hasMatch()){
            return sendStatus("Invalid username, username should be more than 2 characters and can only contains character, number and underscore", QHttpServerResponder::StatusCode::BadRequest);
        }

        if (!isPasswordValid.match(password).hasMatch()){
            return sendStatus("Invalid password, password should be more than 5 characters and can only contains ASCII character", QHttpServerResponder::StatusCode::BadRequest);
        }

        QString hashed = hashing(password);

        QMutexLocker locker(&config.mutex);
        for (auto &account : config.accounts){
            if (account.username == username)
                return sendStatus("Username already exists", QHttpServerResponder::StatusCode::BadRequest);
        }

        account_t new_account;
        new_account.is_admin = (config.accounts.size() == 0);
        new_account.username = username;
        new_account.password = hashed;

        config.accounts << new_account;
        writeConfig();

        return sendStatus(QHttpServerResponse::StatusCode::Ok);
    });
}

inline QFuture<QHttpServerResponse> changeAccount(const QHttpServerRequest &request, QThreadPool &authPool){
    if (auto isInvalid = isContentTypeInvalid(request, "application/json")){
        return QtFuture::makeReadyValueFuture(std::move(isInvalid.value()));
    }

    QByteArray rawBody = request.body();
    return QtConcurrent::run(&authPool, [rawBody]() -> QHttpServerResponse {
        QJsonDocument doc;
        if (auto isInvalid = parseBody(doc, rawBody)){
            return std::move(isInvalid.value());
        }

        QJsonObject body = doc.object();
        QString username = body.value("username").toString();
        QString password = body.value("password").toString();
        bool is_admin = body.value("is_admin").toBool();

        static const QRegularExpression isPasswordValid(R"(^[ -~]{6,}$)");
        QString hashed;
        if (!password.isEmpty()){
            if (!isPasswordValid.match(password).hasMatch()){
                return sendStatus("Invalid password, password should be more than 5 characters and can only contains ASCII character", QHttpServerResponder::StatusCode::BadRequest);
            }
            hashed = hashing(password);
        }

        QMutexLocker locker(&config.mutex);
        for (auto &account : config.accounts){
            if (account.username == username){
                const bool revokeSessions = !hashed.isEmpty() || (account.is_admin && !is_admin);
                if (!hashed.isEmpty()) account.password = hashed;
                account.is_admin = is_admin;
                writeConfig();
                if (revokeSessions) {
                    removeUserSessions(username);
                }
                return sendStatus(QHttpServerResponse::StatusCode::Ok);
            }
        }

        return sendStatus("Unknown error", QHttpServerResponder::StatusCode::BadRequest);
    });
}

inline QHttpServerResponse deleteAccount(const QHttpServerRequest &request){
    QMutexLocker locker(&config.mutex);

    if (auto isInvalid = isContentTypeInvalid(request, "application/json")){
        return std::move(isInvalid.value());
    }

    QJsonDocument doc;

    if (auto isInvalid = parseBody(doc, request.body())){
        return std::move(isInvalid.value());
    }

    QJsonObject body = doc.object();
    QString username = body.value("username").toString();

    config.accounts.removeIf([&](const account_t &account){
        return account.username == username;
    });
    // also remove the account in the source rules if it's exist

    for (auto &dir : config.dirs){
        removeAccountAccessSource(username, dir.can_see);
        removeAccountAccessSource(username, dir.can_download);
        removeAccountAccessSource(username, dir.can_upload);
        removeAccountAccessSource(username, dir.can_delete);
    }

    for (auto &file : config.files){
        removeAccountAccessSource(username, file.can_see);
        removeAccountAccessSource(username, file.can_download);
    }

    for (auto &vd : config.vds) {
        removeAccountAccessSource(username, vd.can_see);

        for (auto &dir : vd.dirs){
            removeAccountAccessSource(username, dir.can_see);
            removeAccountAccessSource(username, dir.can_download);
            removeAccountAccessSource(username, dir.can_upload);
            removeAccountAccessSource(username, dir.can_delete);
        }

        for (auto &file : vd.files){
            removeAccountAccessSource(username, file.can_see);
            removeAccountAccessSource(username, file.can_download);
        }
    }

    writeConfig();
    removeUserSessions(username);
    return sendStatus(QHttpServerResponse::StatusCode::Ok);
}

inline QHttpServerResponse getAccounts(){
    QMutexLocker locker(&config.mutex);

    QVariantList accounts;
    for(const auto &account : config.accounts) accounts << account_to_map_client(account);

    QJsonDocument doc = QJsonDocument::fromVariant(accounts);
    return QHttpServerResponse("application/json; charset=utf-8", doc.toJson(QJsonDocument::Compact), QHttpServerResponse::StatusCode::Ok);
}

#endif // ACCOUNTS_H
