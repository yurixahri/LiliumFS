#include <QCoreApplication>
#include <QHttpServer>
#include <QHttpServerResponse>
#include <QHttpServerRouterRule>
#include <QTcpServer>
#include <QMimeDatabase>
#include <QMimeType>

#include "utils/config.h"
#include "utils/stringUtils.h"
#include "utils/auth.h"
#include "fs.h"
#include "httpHelper.h"
#include "webSocketHelper.h"
#include "functions/accounts.h"
#include "functions/sources.h"

#include "utils/tar.h"

int main(int argc, char *argv[])
{
    QCoreApplication a(argc, argv);

    if (!getConfig()) return 1;

    const uint16_t port = config.port;

    QThreadPool authPool;
    authPool.setMaxThreadCount(2);

    QHttpServer server;
    QTcpServer *tcpServer = nullptr;

    server.addAfterRequestHandler(&server, [](const QHttpServerRequest &, QHttpServerResponse &response) {
        response.setHeaders(createHeaders({.cors = true, .cache = false}, response.headers()));
    });

    /* manage sources section */
    server.route("/__/admin/api/getDrives", [](const QHttpServerRequest &request) {
        if (!canAccessAdmin(request)) {
            return sendStatus("Forbidden", QHttpServerResponse::StatusCode::Forbidden);
        }

        /*
            I was struggling to choose with style of frontend I want to use, I end up using svelte.
            You can custom endpoint yourself to send htmx component, or the old MVC way with inja template

            htmx version:
                QString html = "<ul>";
                for (auto &drive : drives) {
                    html += "<li>" + drive.toHtmlEscaped() + "</li>";
                }
                html += "</ul>";
                QHttpServerResponse response("text/html; charset=utf-8", html, QHttpServerResponse::StatusCode::Ok);
            mvc version:
                QString html = mainPage("Hello"); //see example in htmlTemplate.h
                QHttpServerResponse response("text/html; charset=utf-8", html, QHttpServerResponse::StatusCode::Ok);

            see the httpTemplate.h for reference
        */
        return getDrives();
    });

    /* Global option route for every post route*/
    server.route("/*", QHttpServerRequest::Method::Options,
        [](const QHttpServerRequest &) {
        return sendStatus(QHttpServerResponse::StatusCode::Ok);
    });

    server.route("/__/admin/api/getDirectoryContents/*", [](const QUrl &url, const QHttpServerRequest &request) {
        if (!canAccessAdmin(request)) {
            return sendStatus("Forbidden", QHttpServerResponse::StatusCode::Forbidden);
        }

       return getDirectoryContents(url);
    });

    server.route("/__/admin/api/getSources", [](const QHttpServerRequest &request) {
        if (!canAccessAdmin(request)) {
            return sendStatus("Forbidden", QHttpServerResponse::StatusCode::Forbidden);
        }

        return getSources();
    });

    auto logAdmin = [](const QHttpServerRequest &request, const QString &detail) {
        QString user;
        if (auto id = getAuthCookie(request); id && isAuthValid(*id)) {
            user = getSessionUsername(*id);
        }
        Monitor::instance().addActionLog("ADMIN", user.isEmpty() ? QStringLiteral("localhost") : user, getClientIp(request), detail);
    };

    server.route("/__/admin/api/addSources", QHttpServerRequest::Method::Post, [logAdmin](const QHttpServerRequest &request) {
        if (!canAccessAdmin(request)) {
            return sendStatus("Forbidden", QHttpServerResponse::StatusCode::Forbidden);
        }

        auto res = addSources(request);
        if (res.statusCode() == QHttpServerResponse::StatusCode::Ok) logAdmin(request, "Added sources");
        return res;
    });

    server.route("/__/admin/api/changeSource", QHttpServerRequest::Method::Post, [logAdmin](const QHttpServerRequest &request) {
        if (!canAccessAdmin(request)) {
            return sendStatus("Forbidden", QHttpServerResponse::StatusCode::Forbidden);
        }

        auto res = changeSource(request);
        if (res.statusCode() == QHttpServerResponse::StatusCode::Ok) logAdmin(request, "Updated source");
        return res;
    });

    server.route("/__/admin/api/deleteSource", QHttpServerRequest::Method::Post, [logAdmin](const QHttpServerRequest &request) {
        if (!canAccessAdmin(request)) {
            return sendStatus("Forbidden", QHttpServerResponse::StatusCode::Forbidden);
        }

        auto res = deleteSource(request);
        if (res.statusCode() == QHttpServerResponse::StatusCode::Ok) logAdmin(request, "Deleted source");
        return res;
    });

    server.route("/__/admin/api/addVirtualRoot", QHttpServerRequest::Method::Post, [logAdmin](const QHttpServerRequest &request) {
        if (!canAccessAdmin(request)) {
            return sendStatus("Forbidden", QHttpServerResponse::StatusCode::Forbidden);
        }

        auto res = addVirtualDirectory(request);
        if (res.statusCode() == QHttpServerResponse::StatusCode::Ok) logAdmin(request, "Added virtual root");
        return res;
    });

    server.route("/__/admin/api/changeVirtualRoot", QHttpServerRequest::Method::Post, [logAdmin](const QHttpServerRequest &request) {
        if (!canAccessAdmin(request)) {
            return sendStatus("Forbidden", QHttpServerResponse::StatusCode::Forbidden);
        }

        auto res = changeVirtualDirectory(request);
        if (res.statusCode() == QHttpServerResponse::StatusCode::Ok) logAdmin(request, "Updated virtual root");
        return res;
    });

    server.route("/__/admin/api/deleteVirtualRoot", QHttpServerRequest::Method::Post, [logAdmin](const QHttpServerRequest &request) {
        if (!canAccessAdmin(request)) {
            return sendStatus("Forbidden", QHttpServerResponse::StatusCode::Forbidden);
        }

        auto res = deleteVirtualDirectory(request);
        if (res.statusCode() == QHttpServerResponse::StatusCode::Ok) logAdmin(request, "Deleted virtual root");
        return res;
    });

    server.route("/__/admin/api/addVirtualChild", QHttpServerRequest::Method::Post, [logAdmin](const QHttpServerRequest &request) {
        if (!canAccessAdmin(request)) {
            return sendStatus("Forbidden", QHttpServerResponse::StatusCode::Forbidden);
        }

        auto res = addVirtualChild(request);
        if (res.statusCode() == QHttpServerResponse::StatusCode::Ok) logAdmin(request, "Added virtual child");
        return res;
    });

    server.route("/__/admin/api/changeVirtualChild", QHttpServerRequest::Method::Post, [logAdmin](const QHttpServerRequest &request) {
        if (!canAccessAdmin(request)) {
            return sendStatus("Forbidden", QHttpServerResponse::StatusCode::Forbidden);
        }

        auto res = changeVirtualChild(request);
        if (res.statusCode() == QHttpServerResponse::StatusCode::Ok) logAdmin(request, "Updated virtual child");
        return res;
    });

    server.route("/__/admin/api/deleteVirtualChild", QHttpServerRequest::Method::Post, [logAdmin](const QHttpServerRequest &request) {
        if (!canAccessAdmin(request)) {
            return sendStatus("Forbidden", QHttpServerResponse::StatusCode::Forbidden);
        }

        auto res = deleteVirtualChild(request);
        if (res.statusCode() == QHttpServerResponse::StatusCode::Ok) logAdmin(request, "Deleted virtual child");
        return res;
    });

    /* manage settings section */
    server.route("/__/admin/api/getSettings", [](const QHttpServerRequest &request) {
        if (!canAccessAdmin(request)) {
            return sendStatus("Forbidden", QHttpServerResponse::StatusCode::Forbidden);
        }

        QMutexLocker locker(&config.mutex);
        QJsonObject settings;
        settings["port"] = config.port;

        QJsonDocument doc(settings);
        return QHttpServerResponse("application/json; charset=utf-8", doc.toJson(QJsonDocument::Compact), QHttpServerResponse::StatusCode::Ok);
    });

    server.route("/__/admin/api/changeSettings", QHttpServerRequest::Method::Post, [&tcpServer, &server](const QHttpServerRequest &request) {
        if (!canAccessAdmin(request)) {
            return sendStatus("Forbidden", QHttpServerResponse::StatusCode::Forbidden);
        }

        if (auto isInvalid = isContentTypeInvalid(request, "application/json")){
            return std::move(isInvalid.value());
        }

        QJsonDocument doc;

        if (auto isInvalid = parseBody(doc, request.body())){
            return std::move(isInvalid.value());
        }

        QJsonObject body = doc.object();
        const int portInt = body["port"].toInt(-1);
        if (portInt < 1 || portInt > 65535) {
            return sendStatus("Invalid port (must be between 1 and 65535)", QHttpServerResponder::StatusCode::BadRequest);
        }

        const uint16_t newPort = static_cast<uint16_t>(portInt);
        uint16_t oldPort = 0;
        {
            QMutexLocker locker(&config.mutex);
            oldPort = config.port;
        }

        if (newPort == oldPort) {
            return sendStatus(QHttpServerResponse::StatusCode::Ok);
        }

        if (!tcpReload(tcpServer, server, newPort)) {
            return sendStatus("Could not change server port!", QHttpServerResponder::StatusCode::InternalServerError);
        }

        {
            QMutexLocker locker(&config.mutex);
            config.port = newPort;
            writeConfig();
        }

        Monitor::instance().addActionLog("ADMIN", {}, getClientIp(request), "Changed port to " + QString::number(newPort));

        QHttpHeaders headers;
        headers.append("Connection", "close");
        QHttpServerResponse response(QHttpServerResponse::StatusCode::Ok);
        response.setHeaders(std::move(headers));
        return response;
    });

    /* manage accounts section */

    server.route("/__/admin/api/getAccounts", [](const QHttpServerRequest &request) {
        if (!canAccessAdmin(request)) {
            return sendStatus("Forbidden", QHttpServerResponse::StatusCode::Forbidden);
        }

        return getAccounts();
    });

    server.route("/__/admin/api/addAccount", QHttpServerRequest::Method::Post, [&authPool, logAdmin](const QHttpServerRequest &request) {
        if (!canAccessAdmin(request)) {
            return QtFuture::makeReadyValueFuture(sendStatus("Forbidden", QHttpServerResponse::StatusCode::Forbidden));
        }

        logAdmin(request, "Added account");
        return addAccount(request, authPool);
    });

    server.route("/__/admin/api/deleteAccount", QHttpServerRequest::Method::Post, [logAdmin](const QHttpServerRequest &request) {
        if (!canAccessAdmin(request)) {
            return sendStatus("Forbidden", QHttpServerResponse::StatusCode::Forbidden);
        }

        auto res = deleteAccount(request);
        if (res.statusCode() == QHttpServerResponse::StatusCode::Ok) logAdmin(request, "Deleted account");
        return res;
    });

    server.route("/__/admin/api/changeAccount", QHttpServerRequest::Method::Post, [&authPool, logAdmin](const QHttpServerRequest &request) {
        if (!canAccessAdmin(request)) {
            return QtFuture::makeReadyValueFuture(sendStatus("Forbidden", QHttpServerResponse::StatusCode::Forbidden));
        }

        logAdmin(request, "Updated account");
        return changeAccount(request, authPool);
    });

    // checking first time initialize
    server.route("/__/admin/api/init", [](const QHttpServerRequest &request) {
        if (!canAccessAdmin(request)) {
            return sendStatus("Forbidden", QHttpServerResponse::StatusCode::Forbidden);
        }

        QMutexLocker locker(&config.mutex);
        if (config.accounts.size() == 0){
            return sendStatus(QHttpServerResponse::StatusCode::Ok);
        }else{
            return sendStatus(QHttpServerResponse::StatusCode::ServiceUnavailable);
        }
    });

    server.route("/__/admin/*", [](const QUrl &url) {
        QString root = QCoreApplication::applicationDirPath() + "/client/__/admin";
        auto safePath = resolveSafeUnderRoot(root, url.path());
        if (!safePath || !isPathExist(*safePath)) {
            return sendStatus("This path is not exist", QHttpServerResponder::StatusCode::BadRequest);
        }

        QString filePath = *safePath;
        if (!isFile(filePath)) {
            filePath += "/index.html";
            if (!isPathExist(filePath)) {
                return sendStatus("No page here", QHttpServerResponder::StatusCode::BadRequest);
            }
        }

        QFile file(filePath);
        if (!file.open(QIODevice::ReadOnly)) {
            return sendStatus(QHttpServerResponder::StatusCode::NotFound);
        }

        QMimeType mime = getMimeType(filePath);
        return QHttpServerResponse(mime.name().toUtf8(), file.readAll());
    });

    // For svelte static files
    server.route("/_app/*", [](const QUrl &url) {
        QString root = QCoreApplication::applicationDirPath() + "/client/_app";
        auto safePath = resolveSafeUnderRoot(root, url.path());
        if (!safePath || !isPathExist(*safePath)) {
            return sendStatus("This path is not exist", QHttpServerResponder::StatusCode::BadRequest);
        }

        if (isFile(*safePath)){
            QFile file(*safePath);
            if (!file.open(QIODevice::ReadOnly)) {
                return sendStatus(QHttpServerResponder::StatusCode::NotFound);
            }

            QMimeType mime = getMimeType(*safePath);
            return QHttpServerResponse(mime.name().toUtf8(), file.readAll());
        }else{
            return sendStatus(QHttpServerResponder::StatusCode::NotFound);
        }
    });

    server.route("/_static/*", [](const QUrl &url) {
        QString root = QCoreApplication::applicationDirPath() + "/client";
        auto safePath = resolveSafeUnderRoot(root, url.path());
        if (!safePath || !isPathExist(*safePath)) {
            return sendStatus("This path is not exist", QHttpServerResponder::StatusCode::BadRequest);
        }

        if (isFile(*safePath)){
            QFile file(*safePath);
            if (!file.open(QIODevice::ReadOnly)) {
                return sendStatus(QHttpServerResponder::StatusCode::NotFound);
            }

            QMimeType mime = getMimeType(*safePath);
            QHttpServerResponse response = QHttpServerResponse::fromFile(*safePath);
            QHttpHeaders headers = response.headers();
            headers.replaceOrAppend("Content-Type", mime.name().toUtf8());
            response.setHeaders(std::move(headers));
            return response;
        }else{
            return sendStatus(QHttpServerResponder::StatusCode::NotFound);
        }
    });

    /* user api */
    server.route("/__/api/getSources/*", [](const QUrl &url, const QHttpServerRequest &request) {
        QMutexLocker locker(&config.mutex);

        const QString username = getRequestUsername(request);
        const ResolvedTarget target = resolvePath(url.path(), username);

        bool can_see = target.canSee;
        bool can_upload = target.canUpload;
        bool can_delete = target.canDelete;
        bool can_download = target.canDownload;
        qint64 total_size = 0;

        QList<directory_t> res_dirs;
        QList<file_t> res_files;

        switch (target.kind) {
            case TargetKind::Root:
                for (const auto &d : config.dirs) {
                    if (canAccessSource(username, d.can_see)) {
                        directory_t item = d;
                        item.time = QFileInfo(d.src).birthTime().toUTC().toString();
                        res_dirs.push_back(item);
                    }
                }
                for (const auto &f : config.files) {
                    if (canAccessSource(username, f.can_see)) {
                        file_t item = f;
                        QFileInfo info(f.src);
                        item.time = info.birthTime().toUTC().toString();
                        item.size = info.size();
                        res_files.push_back(item);
                    }
                }
                for (const auto &vd : config.vds) {
                    if (canAccessSource(username, vd.can_see)) {
                        directory_t item;
                        item.name = vd.name;
                        res_dirs.push_back(item);
                    }
                }
                break;

            case TargetKind::VirtualDir:
                can_see = true;
                can_download = false;
                for (const auto &vd : config.vds) {
                    if (vd.name == target.vdName) {
                        for (const auto &d : vd.dirs) {
                            if (canAccessSource(username, d.can_see)) {
                                directory_t item = d;
                                item.time = QFileInfo(d.src).birthTime().toUTC().toString();
                                res_dirs.push_back(item);
                            }
                        }
                        for (const auto &f : vd.files) {
                            if (canAccessSource(username, f.can_see)) {
                                file_t item = f;
                                QFileInfo info(f.src);
                                item.time = info.birthTime().toUTC().toString();
                                item.size = info.size();
                                res_files.push_back(item);
                            }
                        }
                        break;
                    }
                }
                break;

            case TargetKind::RealDir:
                if (can_see) {
                    const QString &absolute_path = target.realPath;
                    const auto n_dirs = getDirectories(absolute_path);
                    const auto n_files = getFiles(absolute_path);
                    total_size = getDirectorySize(absolute_path);

                    for (const auto &n_dir : n_dirs) {
                        directory_t item;
                        QFileInfo info(absolute_path + "/" + n_dir);
                        item.name = n_dir;
                        item.time = info.birthTime().toUTC().toString();
                        res_dirs.push_back(item);
                    }
                    for (const auto &n_file : n_files) {
                        file_t item;
                        QFileInfo info(absolute_path + "/" + n_file);
                        item.name = n_file;
                        item.time = info.birthTime().toUTC().toString();
                        item.size = info.size();
                        res_files.push_back(item);
                    }
                }
                break;

            default:
                break;
        }

        QVariantMap res;

        QVariantList dirs;
        for(const auto &d : res_dirs) dirs << dir_to_map_client(d);
        res["dirs"] = dirs;

        QVariantList files;
        for(const auto &f : res_files) files << file_to_map_client(f);
        res["files"] = files;

        res["can_see"] = can_see;
        res["can_upload"] = can_upload;
        res["can_delete"] = can_delete;
        res["can_download"] = can_download;
        res["total_size"] = total_size;

        QJsonDocument doc = QJsonDocument::fromVariant(res);
        return QHttpServerResponse("application/json; charset=utf-8", doc.toJson(QJsonDocument::Compact), QHttpServerResponse::StatusCode::Ok);
    });

    server.route("/__/api/deleteSources", QHttpServerRequest::Method::Post, [](const QHttpServerRequest &request) {
        QJsonDocument doc;
        if (auto isInvalid = parseBody(doc, request.body())){
            return std::move(isInvalid.value());
        }

        const QString username = getRequestUsername(request);
        const QJsonObject body = doc.object();
        const QJsonArray dirs = body.value("dirs").toArray();
        const QJsonArray files = body.value("files").toArray();
        const QString relative_path = QUrl::fromPercentEncoding(body.value("relative_path").toString().toUtf8());

        const ResolvedTarget target = resolvePath(relative_path, username);
        if (target.kind != TargetKind::RealDir)
            return sendStatus(QHttpServerResponse::StatusCode::BadRequest);
        if (!target.canDelete)
            return sendStatus(QHttpServerResponse::StatusCode::Unauthorized);

        QStringList safeDirs;
        for (const auto &dir : dirs) {
            const QString name = dir.toString();
            if (!isSafeRelativeSegment(name)) return sendStatus("Invalid path", QHttpServerResponse::StatusCode::BadRequest);
            auto full = resolveSafeUnderRoot(target.realPath, name);
            if (!full) return sendStatus("Invalid path", QHttpServerResponse::StatusCode::BadRequest);
            safeDirs.append(*full);
        }

        QStringList safeFiles;
        for (const auto &file : files) {
            const QString name = file.toString();
            if (!isSafeRelativeSegment(name)) return sendStatus("Invalid path", QHttpServerResponse::StatusCode::BadRequest);
            auto full = resolveSafeUnderRoot(target.realPath, name);
            if (!full) return sendStatus("Invalid path", QHttpServerResponse::StatusCode::BadRequest);
            safeFiles.append(*full);
        }

        for (const QString &dirPath : safeDirs) {
            if (!removeDirectory(dirPath)) return sendStatus(QHttpServerResponse::StatusCode::InternalServerError);
        }

        for (const QString &filePath : safeFiles) {
            if (!removeFile(filePath)) return sendStatus(QHttpServerResponse::StatusCode::InternalServerError);
        }

        Monitor::instance().addActionLog(
            "DELETE",
            username,
            getClientIp(request),
            QString("%1 (%2 dirs, %3 files)").arg(relative_path).arg(safeDirs.size()).arg(safeFiles.size())
        );

        return sendStatus(QHttpServerResponse::StatusCode::Ok);
    });

    server.route("/__/api/makeDirectory", QHttpServerRequest::Method::Post, [](const QHttpServerRequest &request) {
        QJsonDocument doc;
        if (auto isInvalid = parseBody(doc, request.body())){
            return std::move(isInvalid.value());
        }

        const QString username = getRequestUsername(request);
        const QJsonObject body = doc.object();
        const QString name = body.value("name").toString().trimmed();
        const QString relative_path = QUrl::fromPercentEncoding(body.value("relative_path").toString().toUtf8());

        if (!isSafeRelativeSegment(name))
            return sendStatus("Invalid directory name", QHttpServerResponse::StatusCode::BadRequest);

        const ResolvedTarget target = resolvePath(relative_path, username);
        if (target.kind != TargetKind::RealDir)
            return sendStatus(QHttpServerResponse::StatusCode::BadRequest);
        if (!target.canUpload)
            return sendStatus(QHttpServerResponse::StatusCode::Unauthorized);

        auto newDirPath = resolveSafeUnderRoot(target.realPath, name);
        if (!newDirPath)
            return sendStatus("Invalid directory name", QHttpServerResponse::StatusCode::BadRequest);

        if (makeDirectory(*newDirPath)) {
            Monitor::instance().addActionLog("MKDIR", username, getClientIp(request), relative_path + "/" + name);
            return sendStatus(QHttpServerResponse::StatusCode::Ok);
        } else {
            return sendStatus(QHttpServerResponse::StatusCode::BadRequest);
        }
    });

    /* auth */
    server.route("/__/api/authenticate", [](const QHttpServerRequest &request) {
        auto id = getAuthCookie(request);

        if (!id)
            return sendStatus(QHttpServerResponse::StatusCode::Unauthorized);

        if (isAuthValid(*id)){
            return sendStatus(QHttpServerResponse::StatusCode::Ok);
        }else{
            QHttpHeaders headers;
            headers.append(QHttpHeaders::WellKnownHeader::SetCookie, clearAuth());
            QHttpServerResponse response(QHttpServerResponse::StatusCode::Unauthorized);
            response.setHeaders(std::move(headers));
            return response;
        }
    });

    server.route("/__/api/authorize", [](const QHttpServerRequest &request) {
        auto id = getAuthCookie(request);
        if (!id)
            return sendStatus(QHttpServerResponse::StatusCode::Unauthorized);

        if (isAuthValid(*id)){
            if (isAdmin(*id))
                return sendStatus(QHttpServerResponse::StatusCode::Ok);
            else{

            }
        }
        return sendStatus(QHttpServerResponse::StatusCode::Unauthorized);
    });

    server.route("/__/api/info", [](const QHttpServerRequest &request) {
        QString username = "";
        auto id = getAuthCookie(request);
        if (id){
            if (isAuthValid(*id)){
                username = getSessionUsername(*id);
            }
        }

        return sendStatus(username, QHttpServerResponse::StatusCode::Ok);
    });

    server.route("/__/api/logout", [](const QHttpServerRequest &request) {
        QString username;
        if (auto id = getAuthCookie(request); id) {
            if (isAuthValid(*id)) {
                username = getSessionUsername(*id);
            }
            removeSession(*id);
        }
        Monitor::instance().addActionLog("LOGOUT", username, getClientIp(request), "Logged out");
        QHttpHeaders headers;
        headers.append(QHttpHeaders::WellKnownHeader::SetCookie, clearAuth());
        QHttpServerResponse response(QHttpServerResponse::StatusCode::Ok);
        response.setHeaders(std::move(headers));
        return response;
    });

    server.route("/__/api/login", QHttpServerRequest::Method::Post, [&authPool](const QHttpServerRequest &request) {
        QByteArray rawBody = request.body();
        QString clientIp = getClientIp(request);
        return QtConcurrent::run(&authPool, [rawBody, clientIp]() -> QHttpServerResponse {
            QJsonDocument doc;
            if (auto isInvalid = parseBody(doc, rawBody)){
                return std::move(isInvalid.value());
            }

            QJsonObject body = doc.object();
            QString username = body.value("username").toString();
            QString password = hashing(body.value("password").toString());

            if (isAuthValid(username, password)){
                Monitor::instance().addActionLog("LOGIN", username, clientIp, "Login succeeded");
                QHttpHeaders headers;
                headers.append(QHttpHeaders::WellKnownHeader::SetCookie, setAuth(generateSessionId(username)));
                QHttpServerResponse response(QHttpServerResponse::StatusCode::Ok);
                response.setHeaders(std::move(headers));
                return response;
            }else{
                Monitor::instance().addActionLog("LOGIN_FAILED", username, clientIp, "Invalid credentials");
                return sendStatus(QHttpServerResponse::StatusCode::Unauthorized);
            }
        });
    });

    server.route("/__/api/zip", QHttpServerRequest::Method::Post, [](const QHttpServerRequest &request, QHttpServerResponder &responder) {
        QByteArray rawBody = request.body();
        rawBody.replace('+', ' ');
        QUrlQuery query(QString::fromUtf8(rawBody));
        QByteArray data = query.queryItemValue("data", QUrl::FullyDecoded).toUtf8();
        QJsonDocument doc;

        if (auto isInvalid = parseBody(doc, data)){
            responder.write("Bad request", "text/plain", QHttpServerResponder::StatusCode::BadRequest);
            return;
        }

        const QJsonObject body = doc.object();
        QString relative_path = body.value("relative_path").toString();
        const QJsonArray dirs = body.value("dirs").toArray();
        const QJsonArray files = body.value("files").toArray();

        while (relative_path.endsWith('/')) relative_path.chop(1);
        const QString file_name = relative_path.section('/', -1);
        const QString username = getRequestUsername(request);

        const ResolvedTarget target = resolvePath(relative_path, username);
        if (target.kind != TargetKind::RealDir || !target.canDownload) {
            responder.write("Forbidden", "text/plain", QHttpServerResponder::StatusCode::Forbidden);
            return;
        }

        QList<QPair<QString, QString>> entries;
        for (const auto &dir : dirs) {
            const QString name = dir.toString();
            if (!isSafeRelativeSegment(name)) {
                responder.write("Bad request", "text/plain", QHttpServerResponder::StatusCode::BadRequest);
                return;
            }
            auto full = resolveSafeUnderRoot(target.realPath, name);
            if (!full) {
                responder.write("Bad request", "text/plain", QHttpServerResponder::StatusCode::BadRequest);
                return;
            }
            entries.append({name, *full});
        }
        for (const auto &file : files) {
            const QString name = file.toString();
            if (!isSafeRelativeSegment(name)) {
                responder.write("Bad request", "text/plain", QHttpServerResponder::StatusCode::BadRequest);
                return;
            }
            auto full = resolveSafeUnderRoot(target.realPath, name);
            if (!full) {
                responder.write("Bad request", "text/plain", QHttpServerResponder::StatusCode::BadRequest);
                return;
            }
            entries.append({name, *full});
        }

        const QString archiveName = (file_name.isEmpty() ? QStringLiteral("archive") : file_name) + ".tar";
        QHttpHeaders headers = createHeaders({.cors = true, .cache = false});
        QByteArray encoded_name = QUrl::toPercentEncoding(archiveName);
        QByteArray fallback_name = (file_name.isEmpty() ? QByteArray("archive") : file_name.toLatin1().toPercentEncoding()) + ".tar";
        QString disposition_value = QString("attachment; filename=\"%1\"; filename*=UTF-8''%2")
            .arg(QString::fromLatin1(fallback_name), QString::fromUtf8(encoded_name));
        headers.append("Content-Type", "application/x-tar");
        headers.append("Content-Encoding", "identity");
        headers.append("Content-Disposition", disposition_value.toUtf8());

        const QString clientIp = getClientIp(request);
        const quint64 transferId = Monitor::instance().startTransfer("tar", archiveName, clientIp, username, 0);
        Monitor::instance().addActionLog("TAR", username, clientIp, archiveName);

        auto *stream = new tar_stream(transferId);
        auto state = stream->state;
        responder.write(stream, headers, QHttpServerResponder::StatusCode::Ok);

        QThreadPool::globalInstance()->start([state, entries]() {
            archive *archive_file = archive_write_new();
            if (!archive_file) {
                finishTarStream(state);
                return;
            }

            archive_write_set_format_pax_restricted(archive_file);
            archive_write_set_options(archive_file, "no-null");
            archive_write_set_bytes_in_last_block(archive_file, 1);

            tar_archive_context context;
            context.state = state;

            if (archive_write_open(archive_file, &context, nullptr, archiveWriteCallback, nullptr) != ARCHIVE_OK) {
                archive_write_free(archive_file);
                finishTarStream(state);
                return;
            }

            bool archive_ok = true;
            for (const auto &[relName, absPath] : entries) {
                if (addArchiveEntry(archive_file, relName, absPath, state) == ARCHIVE_FATAL) {
                    archive_ok = false;
                    break;
                }
            }

            if (archive_ok) {
                archive_write_close(archive_file);
            }
            archive_write_free(archive_file);

            finishTarStream(state);
        });
    });

    /* Main page & file downloads */
    server.route("/*", [](const QUrl &url, const QHttpServerRequest &request, QHttpServerResponder &responder) {
        QString relative_path = url.path();
        while (relative_path.endsWith('/')) relative_path.chop(1);

        const QString username = getRequestUsername(request);
        const ResolvedTarget target = resolvePath(relative_path, username);

        const bool is_file = (target.kind == TargetKind::RealFile);
        const bool can_download = target.canDownload;
        const QString absolute_path = target.realPath;

        QHttpHeaders headers = createHeaders({.cors = true, .cache = false});
        if(!is_file){
            QString root = QCoreApplication::applicationDirPath() + "/client/";
            QFile file(root+"index.html");
            if (!file.open(QIODevice::ReadOnly)) {
                return ;
            }
            QMimeType mime = getMimeType(root+"index.html");
            headers.append("Content-Type", mime.name().toUtf8());
            responder.write(file.readAll(), headers, QHttpServerResponder::StatusCode::Ok);
        }else{
            if (!can_download) {
                headers.replaceOrAppend("Content-Type", "text/plain");
                responder.write(QByteArray("Forbidden content"), headers, QHttpServerResponder::StatusCode::Forbidden);
                return;
            }

            QFileInfo info(absolute_path);
            auto file = std::make_unique<QFile>(absolute_path);
            if (!file->open(QIODevice::ReadOnly)) {
                headers.replaceOrAppend("Content-Type", "text/plain");
                responder.write(QByteArray("Cannot open file"), headers, QHttpServerResponder::StatusCode::InternalServerError);
                return;
            }

            const qint64 fileSize = file->size();
            qint64 start = 0;
            qint64 end = fileSize > 0 ? fileSize - 1 : 0;
            bool isPartial = false;

            const QString rangeHeader = QString::fromLatin1(request.value("Range")).trimmed();
            if (!rangeHeader.isEmpty()) {
                static const QRegularExpression regex(R"(^bytes=(\d*)-(\d*)$)");
                const QRegularExpressionMatch match = regex.match(rangeHeader);
                if (match.hasMatch()) {
                    const QString startStr = match.captured(1);
                    const QString endStr = match.captured(2);
                    bool rangeValid = false;

                    if (fileSize > 0) {
                        if (startStr.isEmpty() && !endStr.isEmpty()) {
                            // Suffix range: bytes=-N (last N bytes)
                            bool ok = false;
                            const qint64 suffix = endStr.toLongLong(&ok);
                            if (ok && suffix > 0) {
                                start = qMax<qint64>(0, fileSize - suffix);
                                end = fileSize - 1;
                                rangeValid = true;
                            }
                        } else if (!startStr.isEmpty()) {
                            // Standard range: bytes=M- or bytes=M-N
                            bool okStart = false;
                            start = startStr.toLongLong(&okStart);
                            if (okStart && start >= 0 && start < fileSize) {
                                if (endStr.isEmpty()) {
                                    end = fileSize - 1;
                                    rangeValid = true;
                                } else {
                                    bool okEnd = false;
                                    end = endStr.toLongLong(&okEnd);
                                    if (okEnd && end >= start) {
                                        end = qMin(end, fileSize - 1);
                                        rangeValid = true;
                                    }
                                }
                            }
                        }
                    }

                    if (!rangeValid) {
                        headers.replaceOrAppend("Content-Type", "text/plain");
                        headers.replaceOrAppend("Content-Range", QString("bytes */%1").arg(fileSize).toUtf8());
                        responder.write(QByteArray("Range Not Satisfiable"), headers, QHttpServerResponder::StatusCode::RequestRangeNotSatisfiable);
                        return;
                    }

                    isPartial = true;
                }
            }

            const qint64 contentLength = (fileSize == 0) ? 0 : (end - start + 1);
            const QMimeType mimeType = getMimeType(absolute_path);
            const auto status = isPartial ? QHttpServerResponder::StatusCode::PartialContent
                                          : QHttpServerResponder::StatusCode::Ok;

            const QByteArray encodedName = QUrl::toPercentEncoding(info.fileName());
            const QByteArray fallbackName = info.fileName().toLatin1().toPercentEncoding();
            headers.replaceOrAppend("Content-Type", mimeType.name().toUtf8());
            headers.replaceOrAppend("Content-Disposition",
                QString("inline; filename=\"%1\"; filename*=UTF-8''%2")
                    .arg(QString::fromLatin1(fallbackName), QString::fromUtf8(encodedName))
                    .toUtf8());
            headers.replaceOrAppend("Accept-Ranges", "bytes");

            if (isPartial) {
                headers.replaceOrAppend("Content-Range",
                    QString("bytes %1-%2/%3").arg(start).arg(end).arg(fileSize).toUtf8());
            }

            if (request.method() == QHttpServerRequest::Method::Head) {
                headers.replaceOrAppend("Content-Length", QByteArray::number(contentLength));
                responder.write(headers, status);
                return;
            }

            const QString clientIp = getClientIp(request);
            if (!isPartial || start == 0) {
                Monitor::instance().addActionLog("DOWNLOAD", username, clientIp, relative_path);
            }

            if (contentLength == 0) {
                responder.write(QByteArray(), headers, status);
                return;
            }

            const quint64 transferId = Monitor::instance().startTransfer("download", info.fileName(), clientIp, username, contentLength);
            auto *rangeDevice = new FileRangeDevice(std::move(file), start, contentLength, transferId);
            responder.write(rangeDevice, headers, status);
        }
    });

    server.addWebSocketUpgradeVerifier(&server, [](const QHttpServerRequest &request) {
        if (request.url().path() == "/__/ws") {
            QUrlQuery query(request.url());
            if (query.queryItemValue("mode") == "admin") {
                return canAccessAdmin(request)
                    ? QHttpServerWebSocketUpgradeResponse::accept()
                    : QHttpServerWebSocketUpgradeResponse::passToNext();
            }

            const QString relative_path = query.queryItemValue("path", QUrl::FullyDecoded);
            const QString username = getRequestUsername(request);
            const ResolvedTarget target = resolvePath(relative_path, username);

            if (target.kind == TargetKind::RealDir && target.canUpload) {
                return QHttpServerWebSocketUpgradeResponse::accept();
            }
        }
        return QHttpServerWebSocketUpgradeResponse::passToNext();
    });

    // Handle new WebSocket connections (note: no args)
    QObject::connect(&server, &QAbstractHttpServer::newWebSocketConnection, [&server]() {
        // Grab the pending connection
        std::unique_ptr<QWebSocket> ws_ptr = server.nextPendingWebSocketConnection();
        if (!ws_ptr) return;

        // Transfer ownership to Qt's parent/cleanup model
        QWebSocket *ws = ws_ptr.release();         // release from unique_ptr
        ws->setParent(&server);                   // or manage in your own container

        if (QUrlQuery(ws->requestUrl()).queryItemValue("mode") == "admin") {
            Monitor::instance().addAdminSocket(ws);
        }

        // qDebug() << "WebSocket connected";

        QObject::connect(ws, &QWebSocket::textMessageReceived, [ws](const QString &message) {
            QJsonDocument doc = QJsonDocument::fromJson(message.toUtf8());
            if (!doc.isObject())
                return;
            QJsonObject obj = doc.object();
            uint8_t event = obj["event"].toInt();
            QJsonValue data = obj["data"];
            // qDebug() << event << data;
            onEvent(ws, event, data);
        });

        QObject::connect(ws, &QWebSocket::binaryMessageReceived, [ws](const QByteArray &data) {
            auto *ctx = uploads.value(ws, nullptr);
            if (!ctx || !ctx->file.isOpen()) return;
            ctx->file.write(data);
            ctx->receivedSize += data.size();
            Monitor::instance().updateTransfer(ctx->transferId, data.size());
        });

        QObject::connect(ws, &QWebSocket::disconnected, [ws]() {
            // qDebug() << "WebSocket disconnected";
            Monitor::instance().removeAdminSocket(ws);
            removeUpload(ws);
            ws->deleteLater();
        });
    });

    if (!tcpStart(tcpServer, server, port)) return -1;
    // quint16 port = tcpServer->serverPort();
    //tcpServer.release();
    checkSessions();
    QString version = "0.1.4";
    logNormal("LiliumFS version "+version.toStdString());
    logNormal("Main page: http://localhost:"+QString::number(port).toStdString()+"/");
    logNormal("Admin page: http://localhost:"+QString::number(port).toStdString()+"/__/admin/");
    return a.exec();
}
