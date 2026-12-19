#include "webSocketHelper.h"

enum EVENTS{
    SEND,
    UPLOAD_START,
    UPLOAD_COMPLETED,
    UPLOAD_ERROR
};

QHash<QWebSocket*, uploadFile*> uploads;

void emitEvent(QWebSocket *ws, const uint8_t &event, const QJsonValue &data) {
    QJsonObject res;
    switch (event) {
        case EVENTS::SEND :
            ws->sendTextMessage(data.toString());
            break;
        case EVENTS::UPLOAD_START :{
            res["event"] = EVENTS::UPLOAD_START;
            res["data"] = "Ready to upload";
            QJsonDocument doc(res);
            ws->sendTextMessage(doc.toJson(QJsonDocument::Compact));
            break;
            }
        case EVENTS::UPLOAD_ERROR : {
            res["event"] = EVENTS::UPLOAD_ERROR;
            res["data"] = "Could not create file";
            QJsonDocument doc(res);
            ws->sendTextMessage(doc.toJson(QJsonDocument::Compact));
            break;
            }
        default:
            break;
    }
};

void onEvent(QWebSocket *ws, const uint8_t &event, const QJsonValue &data) {
    switch (event) {
        case EVENTS::SEND :
            emitEvent(ws, event, data);
            break;
        case EVENTS::UPLOAD_START :
            uploadStart(ws, data);
            break;
        case EVENTS::UPLOAD_COMPLETED :
            removeUpload(ws);
            break;
        case WS_CLEAR_LOGS :
            if (Monitor::instance().isAdminSocket(ws)) {
                Monitor::instance().clearLogs();
            }
            break;
        default:
            break;
    }
};

QString makeUniqueName(const QString &path, const QString &originalName){
    QString fileName = originalName;
    QString base = QFileInfo(fileName).completeBaseName();
    QString ext  = QFileInfo(fileName).suffix().isEmpty() ? "" : "."+QFileInfo(fileName).suffix();
    uint64_t counter = 1;
    while (isPathExist(path+"/"+fileName)){
        fileName = QString("%1 (%2)%3").arg(base).arg(counter).arg(ext);
        counter++;
    }

    return fileName;
}

void uploadStart(QWebSocket *ws, const QJsonValue &data){
    QJsonObject object = data.toObject();
    if (!uploads.contains(ws)){
        QString fileName = object.value("name").toString().trimmed();
        QString relative_path = QUrl::fromPercentEncoding(object.value("path").toString().toUtf8());

        if (!isSafeRelativeSegment(fileName)) {
            emitEvent(ws, EVENTS::UPLOAD_ERROR, QJsonValue::Null);
            return;
        }

        const QString username = getWebSocketUsername(ws);
        const ResolvedTarget target = resolvePath(relative_path, username);
        if (target.kind != TargetKind::RealDir || !target.canUpload) {
            emitEvent(ws, EVENTS::UPLOAD_ERROR, QJsonValue::Null);
            return;
        }

        fileName = makeUniqueName(target.realPath, fileName);
        auto fullPath = resolveSafeUnderRoot(target.realPath, fileName);
        if (!fullPath) {
            emitEvent(ws, EVENTS::UPLOAD_ERROR, QJsonValue::Null);
            return;
        }

        struct uploadFile *file = new uploadFile();
        file->file.setFileName(*fullPath);
        if (!file->file.open(QIODevice::WriteOnly)) {
            emitEvent(ws, EVENTS::UPLOAD_ERROR, QJsonValue::Null);
            delete file;
            return;
        }
        file->expectedSize = object.value("size").toInteger();
        file->receivedSize = 0;
        file->fileName = fileName;
        file->clientIp = getWebSocketClientIp(ws);
        file->username = username;
        file->transferId = Monitor::instance().startTransfer("upload", fileName, file->clientIp, username, file->expectedSize);
        Monitor::instance().addActionLog("UPLOAD", username, file->clientIp, relative_path + "/" + fileName);
        uploads.insert(ws, file);

        emitEvent(ws, EVENTS::UPLOAD_START);
    }
}

void removeUpload(QWebSocket *ws){
    auto *file = uploads.take(ws);
    if (file) {
        Monitor::instance().endTransfer(file->transferId);
        file->file.close();
        if (file->receivedSize < file->expectedSize){
            file->file.remove();
            Monitor::instance().addActionLog("UPLOAD_ABORTED", file->username, file->clientIp, file->fileName);
        }
        delete file;
    }
}




