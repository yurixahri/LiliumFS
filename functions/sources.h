#ifndef SOURCES_H
#define SOURCES_H

#include <QHttpServerResponse>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include "httpHelper.h"
#include "utils/config.h"
#include "fs.h"

inline bool canAccessSource(const QString &username, const QVariant &permission_mode){
    QMutexLocker locker(&config.mutex);
    QStringList accounts;
    if (permission_mode.typeId() == QMetaType::QString){
        QString available = permission_mode.toString();
        if (available == "Anyone"){
            return true;
        }else if (available == "Any account"){
            if (username.isEmpty()) return false;
            for (const auto &account : config.accounts) {
                accounts.push_back(account.username);
            }
        }else{
            return false;
        }
    }else if(permission_mode.typeId() == QMetaType::QVariantList){
        if (username.isEmpty()) return false;
        accounts = permission_mode.toStringList();
    }

    for (const auto &account : accounts) {
        if (account == username)
            return true;
    }
    return false;
}

inline void removeAccountAccessSource(const QString &username, QVariant &permission_mode){
    if (permission_mode.typeId() == QMetaType::QVariantList){
        QStringList accounts = permission_mode.toStringList();
        accounts.removeIf([&](const QString &account){
            return account == username;
        });
        permission_mode = accounts;
    }
}

inline bool isSafeRelativeSegment(const QString &segment) {
    if (segment.isEmpty() || segment == "." || segment == "..") return false;
    if (segment.contains('/') || segment.contains('\\') || segment.contains(QChar('\0'))) return false;
    return true;
}

inline std::optional<QString> resolveSafeUnderRoot(const QString &rootDir, const QString &relativePath) {
    QString normalized = relativePath;
    normalized.replace('\\', '/');
    while (normalized.startsWith('/')) normalized.remove(0, 1);
    while (normalized.endsWith('/')) normalized.chop(1);

    QStringList segments;
    if (!normalized.isEmpty()) {
        segments = normalized.split('/', Qt::SkipEmptyParts);
        for (const QString &seg : segments) {
            if (!isSafeRelativeSegment(seg)) return std::nullopt;
        }
    }

    QString base = rootDir;
    base.replace('\\', '/');
    if (base.size() == 2 && base[1] == ':') base += '/'; // Windows drive root "D:" -> "D:/"

    const QString baseCanonical = QFileInfo(base).canonicalFilePath();
    if (baseCanonical.isEmpty()) return std::nullopt;

    QString target = segments.isEmpty() ? baseCanonical : (baseCanonical + "/" + segments.join("/"));
    target = QDir::cleanPath(target);

    QFileInfo targetInfo(target);
    const QString checkPath = targetInfo.exists() ? targetInfo.canonicalFilePath() : target;
    if (checkPath.isEmpty()) return std::nullopt;

    QString basePrefix = baseCanonical;
    if (!basePrefix.endsWith('/')) basePrefix += '/';

#ifdef Q_OS_WIN
    const Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
    const Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
    if (checkPath.compare(baseCanonical, cs) != 0 && !checkPath.startsWith(basePrefix, cs)) {
        return std::nullopt;
    }
    return target;
}

enum class TargetKind {
    NotFound,
    Root,
    VirtualDir,
    RealDir,
    RealFile
};

struct ResolvedTarget {
    TargetKind kind = TargetKind::NotFound;
    QString realPath;
    QString rootSrc;
    QString vdName;
    bool canSee = false;
    bool canDownload = false;
    bool canUpload = false;
    bool canDelete = false;
};

inline ResolvedTarget resolvePath(const QString &rawRelativePath, const QString &username) {
    QMutexLocker locker(&config.mutex);

    QString relativePath = rawRelativePath;
    relativePath.replace('\\', '/');
    while (relativePath.startsWith('/')) relativePath.remove(0, 1);
    while (relativePath.endsWith('/')) relativePath.chop(1);

    if (relativePath.isEmpty()) {
        ResolvedTarget root;
        root.kind = TargetKind::Root;
        root.canSee = true;
        return root;
    }

    const QStringList segments = relativePath.split('/', Qt::SkipEmptyParts);
    for (const QString &seg : segments) {
        if (!isSafeRelativeSegment(seg)) {
            return {};
        }
    }

    auto resolveFromDir = [&](const directory_t &dir, const QStringList &rest) -> ResolvedTarget {
        auto safePath = resolveSafeUnderRoot(dir.src, rest.join('/'));
        if (!safePath || !isPathExist(*safePath)) {
            return {};
        }
        ResolvedTarget res;
        res.kind = isFile(*safePath) ? TargetKind::RealFile : TargetKind::RealDir;
        res.realPath = *safePath;
        res.rootSrc = dir.src;
        res.canSee = canAccessSource(username, dir.can_see);
        res.canDownload = canAccessSource(username, dir.can_download);
        res.canUpload = canAccessSource(username, dir.can_upload);
        res.canDelete = canAccessSource(username, dir.can_delete);
        return res;
    };

    for (const auto &dir : config.dirs) {
        if (segments[0] == dir.name) {
            return resolveFromDir(dir, segments.mid(1));
        }
    }

    if (segments.size() == 1) {
        for (const auto &file : config.files) {
            if (segments[0] == file.name) {
                ResolvedTarget res;
                res.kind = TargetKind::RealFile;
                res.realPath = file.src;
                res.rootSrc = file.src;
                res.canSee = canAccessSource(username, file.can_see);
                res.canDownload = canAccessSource(username, file.can_download);
                return res;
            }
        }
    }

    for (const auto &vd : config.vds) {
        if (segments[0] == vd.name) {
            if (segments.size() == 1) {
                ResolvedTarget res;
                res.kind = TargetKind::VirtualDir;
                res.vdName = vd.name;
                res.canSee = canAccessSource(username, vd.can_see);
                res.canDownload = canAccessSource(username, vd.can_download);
                return res;
            }

            for (const auto &dir : vd.dirs) {
                if (segments[1] == dir.name) {
                    return resolveFromDir(dir, segments.mid(2));
                }
            }

            if (segments.size() == 2) {
                for (const auto &file : vd.files) {
                    if (segments[1] == file.name) {
                        ResolvedTarget res;
                        res.kind = TargetKind::RealFile;
                        res.realPath = file.src;
                        res.rootSrc = file.src;
                        res.canSee = canAccessSource(username, file.can_see);
                        res.canDownload = canAccessSource(username, file.can_download);
                        return res;
                    }
                }
            }
            return {};
        }
    }

    return {};
}

inline QString makeUniqueAlias(const QString &baseName, const QSet<QString> &existingNames) {
    QString candidate = baseName;
    if (!existingNames.contains(candidate)) return candidate;
    uint64_t counter = 1;
    while (existingNames.contains(candidate)) {
        candidate = QString("%1 (duplicated %2)").arg(baseName).arg(counter);
        counter++;
    }
    return candidate;
}

inline QSet<QString> collectRootAliasNames() {
    QSet<QString> names;
    for (const auto &d : config.dirs) names.insert(d.name);
    for (const auto &f : config.files) names.insert(f.name);
    for (const auto &v : config.vds) names.insert(v.name);
    return names;
}

inline QSet<QString> collectVdAliasNames(const vd_t &vd) {
    QSet<QString> names;
    for (const auto &d : vd.dirs) names.insert(d.name);
    for (const auto &f : vd.files) names.insert(f.name);
    return names;
}

inline QHttpServerResponse addSources(const QHttpServerRequest &request){
    QMutexLocker locker(&config.mutex);

    if (auto isInvalid = isContentTypeInvalid(request, "application/json")){
        return std::move(isInvalid.value());
    }

    QJsonDocument doc;

    if (auto isInvalid = parseBody(doc, request.body())){
        return std::move(isInvalid.value());
    }

    QJsonObject body = doc.object();
    QJsonArray req_dirs = body["dirs"].toArray();
    QJsonArray req_files = body["files"].toArray();
    static const QRegularExpression invalid(R"([<>:"/\\|?*\x00-\x1F])");

    for (const auto &req_dir: req_dirs){
        const QString req_src = req_dir.toObject().value("src").toString();
        bool exist = false;

        for (auto &dir : config.dirs){
            if (req_src == dir.src){
                exist = true;
                break;
            }
        }
        if (!exist){
            QString name = req_dir.toObject().value("name").toString().replace(invalid, "").trimmed();
            if (name.isEmpty()) name = "auto_name";
            name = makeUniqueAlias(name, collectRootAliasNames());

            directory_t dir;
            dir.name = name;
            dir.src = req_src;
            dir.can_see = "Anyone";
            dir.can_download = "Anyone";
            dir.can_upload= "No one";
            dir.can_delete = "No one";
            config.dirs.push_back(dir);
        }
    }

    for (const auto &req_file : req_files){
        const QString req_src = req_file.toObject().value("src").toString();
        bool exist = false;

        for (auto &file : config.files){
            if (req_src == file.src){
                exist = true;
                break;
            }
        }
        if (!exist){
            QString name = req_file.toObject().value("name").toString().replace(invalid, "").trimmed();
            if (name.isEmpty()) name = "auto_name";
            name = makeUniqueAlias(name, collectRootAliasNames());

            file_t file;
            file.name = name;
            file.src = req_src;
            file.can_see = "Anyone";
            file.can_download = "Anyone";
            config.files.push_back(file);
        }
    }

    writeConfig();
    return sendStatus(QHttpServerResponse::StatusCode::Ok);
}

inline QHttpServerResponse changeSource(const QHttpServerRequest &request){
    QMutexLocker locker(&config.mutex);

    if (auto isInvalid = isContentTypeInvalid(request, "application/json")){
        return std::move(isInvalid.value());
    }

    QJsonDocument doc;

    if (auto isInvalid = parseBody(doc, request.body())){
        return std::move(isInvalid.value());
    }

    QJsonObject body = doc.object();
    QString type = body["type"].toString();
    if (type != "dir" && type != "file"){
        return sendStatus("Expect type", QHttpServerResponder::StatusCode::BadRequest);
    }

    static const QRegularExpression invalid(R"([<>:"/\\|?*\x00-\x1F])"); 
    QString req_name = body.value("name").toString().replace(invalid, "");
    QString req_src = body.value("src").toString();

    // check if name is already exists in source
    if ( req_name.isEmpty() ) return sendStatus("Name is empty", QHttpServerResponder::StatusCode::BadRequest);
    for (auto &dir : config.dirs){
        if (req_name == dir.name && req_src != dir.src){
            return sendStatus("Name already exists", QHttpServerResponder::StatusCode::BadRequest);
            break;
        }
    }

    for (auto &file : config.files){
        if (req_name == file.name && req_src != file.src){
            return sendStatus("Name already exists", QHttpServerResponder::StatusCode::BadRequest);
            break;
        }
    }

    for (auto &vd : config.vds){
        if (req_name == vd.name){
            return sendStatus("Name already exists", QHttpServerResponder::StatusCode::BadRequest);
            break;
        }
    }

    if (type == "dir"){
        for (auto &dir : config.dirs){
            if (req_src == dir.src){
                dir.name = req_name;
                dir.can_see = body.value("can_see").toVariant();
                dir.can_download = body.value("can_download").toVariant();
                dir.can_upload= body.value("can_upload").toVariant();
                dir.can_delete = body.value("can_delete").toVariant();
                break;
            }
        }
    }else if (type == "file"){
        for (auto &file : config.files){
            if (req_src == file.src){
                file.name = req_name;
                file.can_see = body.value("can_see").toVariant();
                file.can_download = body.value("can_download").toVariant();
                break;
            }
        }
    }

    writeConfig();
    return sendStatus(QHttpServerResponse::StatusCode::Ok);
}

inline QHttpServerResponse deleteSource(const QHttpServerRequest &request){
    QMutexLocker locker(&config.mutex);

    if (auto isInvalid = isContentTypeInvalid(request, "application/json")){
        return std::move(isInvalid.value());
    }

    QJsonDocument doc;

    if (auto isInvalid = parseBody(doc, request.body())){
        return std::move(isInvalid.value());
    }

    QJsonObject body = doc.object();
    QString type = body["type"].toString();
    if (type != "dir" && type != "file"){
        return sendStatus("Expect type", QHttpServerResponder::StatusCode::BadRequest);
    }

    QString req_src = body.value("src").toString();
    if (type == "dir"){
        config.dirs.removeIf([&](const directory_t &dir){
            return dir.src == req_src;
        });
    }else if (type == "file"){
        config.files.removeIf([&](const file_t &file){
            return file.src == req_src;
        });
    }

    writeConfig();
    return sendStatus(QHttpServerResponse::StatusCode::Ok);
}

inline QHttpServerResponse getSources(){
    QMutexLocker locker(&config.mutex);

    QVariantMap root;

    QVariantList dirs;
    for(const auto &d : config.dirs) dirs << dir_to_map(d);
    root["dirs"] = dirs;

    QVariantList files;
    for(const auto &f : config.files) files << file_to_map(f);
    root["files"] = files;

    QVariantList vds;
    for(const auto &vd : config.vds) vds << vd_to_map(vd);
    root["vds"] = vds;

    QJsonDocument doc = QJsonDocument::fromVariant(root);
    return QHttpServerResponse("application/json; charset=utf-8", doc.toJson(QJsonDocument::Compact), QHttpServerResponse::StatusCode::Ok);
}

inline QHttpServerResponse getDirectoryContents(const QUrl &url){
    // this require to use toString() instead of path() because windows directory contains : at drive name, path() will strip that when parsing the url.
    QString path = QUrl::fromPercentEncoding(url.toString().toUtf8());

    #if defined(_WIN32)
	// nothing here
    #elif defined(__linux__)
	path = "/" + path;
    #else
        // fallback to macos or others
	path = "/" + path;
    #endif

    if (!isPathExist(path)){
        return sendStatus("Invalid path", QHttpServerResponse::StatusCode::InternalServerError);
    }

    auto dirs = getDirectories(path);
    auto files = getFiles(path);

    QJsonObject list;
    QJsonArray container;

    for (auto &dir : dirs){
        container.append(dir);
    }
    list["dirs"] = container;

    container = QJsonArray();
    for (auto &file : files){
        container.append(file);
    }
    list["files"] = container;
    QJsonDocument doc(list);
    return QHttpServerResponse("application/json; charset=utf-8", doc.toJson(QJsonDocument::Compact), QHttpServerResponse::StatusCode::Ok);
}

inline QHttpServerResponse getDrives(){
    QStringList drives = getMountedVolumes();
    QJsonArray array;
    for (auto &drive : drives){
        while(drive.endsWith('/') && drive.length() > 1) {
            drive.chop(1);
        }
        array.append(drive);
    }
    QJsonDocument doc(array);
    return QHttpServerResponse("application/json; charset=utf-8", doc.toJson(QJsonDocument::Compact), QHttpServerResponse::StatusCode::Ok);
}

inline QHttpServerResponse addVirtualDirectory(const QHttpServerRequest &request){
    QMutexLocker locker(&config.mutex);

    if (auto isInvalid = isContentTypeInvalid(request, "application/json")){
        return std::move(isInvalid.value());
    }

    QJsonDocument doc;

    if (auto isInvalid = parseBody(doc, request.body())){
        return std::move(isInvalid.value());
    }

    QJsonObject body = doc.object();
    static const QRegularExpression invalid(R"([<>:"/\\|?*\x00-\x1F])");
    QString name = body["name"].toString().replace(invalid, "").trimmed();
    if (name.isEmpty()) {
        return sendStatus("Name is empty", QHttpServerResponder::StatusCode::BadRequest);
    }

    name = makeUniqueAlias(name, collectRootAliasNames());

    vd_t vd;
    vd.name = name;
    vd.can_see = "Anyone";
    vd.can_download = "Anyone";
    config.vds.push_back(vd);

    writeConfig();
    return sendStatus(QHttpServerResponse::StatusCode::Ok);
}

inline QHttpServerResponse addVirtualChild(const QHttpServerRequest &request){
    QMutexLocker locker(&config.mutex);

    if (auto isInvalid = isContentTypeInvalid(request, "application/json")){
        return std::move(isInvalid.value());
    }

    QJsonDocument doc;

    if (auto isInvalid = parseBody(doc, request.body())){
        return std::move(isInvalid.value());
    }

    QJsonObject body = doc.object();
    QString name = body["name"].toString();
    QJsonArray req_dirs = body["dirs"].toArray();
    QJsonArray req_files = body["files"].toArray();
    static const QRegularExpression invalid(R"([<>:"/\\|?*\x00-\x1F])");

    for (auto &vd : config.vds){
        if (name == vd.name){
            for (const auto &req_dir : req_dirs){
                const QString req_src = req_dir.toObject().value("src").toString();
                bool exist = false;

                for (auto &dir : vd.dirs){
                    if (req_src == dir.src){
                        exist = true;
                        break;
                    }
                }
                if (!exist){
                    directory_t new_dir;
                    QString childName = req_dir.toObject().value("name").toString().replace(invalid, "").trimmed();
                    if (childName.isEmpty()) childName = "auto_name";
                    childName = makeUniqueAlias(childName, collectVdAliasNames(vd));

                    new_dir.name = childName;
                    new_dir.src = req_src;
                    new_dir.can_see = "Anyone";
                    new_dir.can_download = "Anyone";
                    new_dir.can_upload = "No one";
                    new_dir.can_delete= "No one";

                    vd.dirs.push_back(new_dir);
                }
            }

            for (const auto &req_file : req_files){
                const QString req_src = req_file.toObject().value("src").toString();
                bool exist = false;

                for (auto &file : vd.files){
                    if (req_src == file.src){
                        exist = true;
                        break;
                    }
                }
                if (!exist){
                    file_t new_file;
                    QString childName = req_file.toObject().value("name").toString().replace(invalid, "").trimmed();
                    if (childName.isEmpty()) childName = "auto_name";
                    childName = makeUniqueAlias(childName, collectVdAliasNames(vd));

                    new_file.name = childName;
                    new_file.src = req_src;
                    new_file.can_see = "Anyone";
                    new_file.can_download = "Anyone";
                    vd.files.push_back(new_file);
                }
            }
            break;
        }
    }

    writeConfig();
    return sendStatus(QHttpServerResponse::StatusCode::Ok);
}

inline QHttpServerResponse changeVirtualChild(const QHttpServerRequest &request){
    QMutexLocker locker(&config.mutex);

    if (auto isInvalid = isContentTypeInvalid(request, "application/json")){
        return std::move(isInvalid.value());
    }

    QJsonDocument doc;

    if (auto isInvalid = parseBody(doc, request.body())){
        return std::move(isInvalid.value());
    }

    QJsonObject body = doc.object();
    QString type = body["type"].toString();
    if (type != "dir" && type != "file"){
        return sendStatus("Expect type", QHttpServerResponder::StatusCode::BadRequest);
    }

    static const QRegularExpression invalid(R"([<>:"/\\|?*\x00-\x1F])");
    QString req_name = body.value("name").toString().replace(invalid, "").trimmed();
    QString req_src = body.value("src").toString();

    for (auto &vd : config.vds){
        if (body["vd_name"].toString() == vd.name){
            if ( req_name.isEmpty() ) return sendStatus("Name is empty", QHttpServerResponder::StatusCode::BadRequest);

            for (auto &dir : vd.dirs){
                if (req_name == dir.name && req_src != dir.src){
                    return sendStatus("Name already exists", QHttpServerResponder::StatusCode::BadRequest);
                }
            }

            for (auto &file : vd.files){
                if (req_name == file.name && req_src != file.src){
                    return sendStatus("Name already exists", QHttpServerResponder::StatusCode::BadRequest);
                }
            }

            if (type == "dir"){
                for (auto &dir : vd.dirs){
                    if (req_src == dir.src){
                        dir.name = req_name;
                        dir.can_see = body.value("can_see").toVariant();
                        dir.can_download = body.value("can_download").toVariant();
                        dir.can_upload= body.value("can_upload").toVariant();
                        dir.can_delete = body.value("can_delete").toVariant();
                        break;
                    }
                }
            }else if (type == "file"){
                for (auto &file : vd.files){
                    if (req_src == file.src){
                        file.name = req_name;
                        file.can_see = body.value("can_see").toVariant();
                        file.can_download = body.value("can_download").toVariant();
                        break;
                    }
                }
            }
            break;
        }
    }

    writeConfig();
    return sendStatus(QHttpServerResponse::StatusCode::Ok);
}

inline QHttpServerResponse deleteVirtualChild(const QHttpServerRequest &request){
    QMutexLocker locker(&config.mutex);

    if (auto isInvalid = isContentTypeInvalid(request, "application/json")){
        return std::move(isInvalid.value());
    }

    QJsonDocument doc;

    if (auto isInvalid = parseBody(doc, request.body())){
        return std::move(isInvalid.value());
    }

    QJsonObject body = doc.object();
    QString type = body["type"].toString();
    if (type != "dir" && type != "file"){
        return sendStatus("Expect type", QHttpServerResponder::StatusCode::BadRequest);
    }

    for (auto &vd : config.vds){
        if (body["vd_name"].toString() == vd.name){
            if (type == "dir"){
                vd.dirs.removeIf([&](const directory_t &dir){
                    return dir.src == body.value("src").toString();
                });
            }else if (type == "file"){
                vd.files.removeIf([&](const file_t &file){
                    return file.src == body.value("src").toString();
                });
            }
        }
    }

    writeConfig();
    return sendStatus(QHttpServerResponse::StatusCode::Ok);
}

inline QHttpServerResponse changeVirtualDirectory(const QHttpServerRequest &request){
    QMutexLocker locker(&config.mutex);

    if (auto isInvalid = isContentTypeInvalid(request, "application/json")){
        return std::move(isInvalid.value());
    }

    QJsonDocument doc;

    if (auto isInvalid = parseBody(doc, request.body())){
        return std::move(isInvalid.value());
    }

    QJsonObject body = doc.object();
    static const QRegularExpression invalid(R"([<>:"/\\|?*\x00-\x1F])");
    QString old_name = body["old_name"].toString();
    QString new_name = body["new_name"].toString().replace(invalid, "").trimmed();

    if (old_name != new_name){
        if ( new_name.isEmpty() ) return sendStatus("Name is empty", QHttpServerResponder::StatusCode::BadRequest);

        for (const auto &dir : config.dirs){
            if (new_name == dir.name){
                return sendStatus("Name already exists", QHttpServerResponder::StatusCode::BadRequest);
            }
        }

        for (const auto &file : config.files){
            if (new_name == file.name){
                return sendStatus("Name already exists", QHttpServerResponder::StatusCode::BadRequest);
            }
        }

        for (const auto &vd : config.vds){
            if (new_name == vd.name){
                return sendStatus("Name already exists", QHttpServerResponder::StatusCode::BadRequest);
            }
        }
    }

    for (auto &vd : config.vds){
        if (old_name == vd.name){
            vd.name = new_name;
            vd.can_see = body["can_see"].toVariant();
            vd.can_download = body["can_download"].toVariant();
            break;
        }
    }

    writeConfig();
    return sendStatus(QHttpServerResponse::StatusCode::Ok);
}

inline QHttpServerResponse deleteVirtualDirectory(const QHttpServerRequest &request){
    QMutexLocker locker(&config.mutex);

    if (auto isInvalid = isContentTypeInvalid(request, "application/json")){
        return std::move(isInvalid.value());
    }

    QJsonDocument doc;

    if (auto isInvalid = parseBody(doc, request.body())){
        return std::move(isInvalid.value());
    }

    QJsonObject body = doc.object();
    QString name = body["name"].toString();

    config.vds.removeIf([&](const vd_t &vd){
        return vd.name == name;
    });

    writeConfig();
    return sendStatus(QHttpServerResponse::StatusCode::Ok);
}

#endif // SOURCES_H
