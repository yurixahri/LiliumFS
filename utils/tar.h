#ifndef TAR_H
#define TAR_H

#include <QHttpServerResponder>
#include <QCoreApplication>
#include <QWaitCondition>
#include <QFileInfo>
#include <QIODevice>
#include <QPointer>
#include <QThread>
#include <QMutex>
#include <QDir>
#include <archive.h>
#include <archive_entry.h>
#include "utils/log.h"
#include "utils/monitor.h"

class tar_stream;

struct tar_stream_state {
    QByteArray buffer;
    qsizetype read_offset = 0;

    QMutex mutex;
    QWaitCondition can_write;

    bool finished = false;
    bool canceled = false;

    qsizetype max_buffer = 2 * 1024 * 1024;

    // only access this from the Qt/main thread.
    QPointer<tar_stream> stream;

    qsizetype unreadSize() const {
        return buffer.size() - read_offset;
    }
};

class tar_stream : public QIODevice {
public:
    std::shared_ptr<tar_stream_state> state;
    quint64 transferId = 0;

    tar_stream(quint64 transferId = 0, QObject *parent = nullptr)
        : QIODevice(parent), state(std::make_shared<tar_stream_state>()), transferId(transferId) {
        state->stream = this;
        open(QIODevice::ReadOnly | QIODevice::Unbuffered);
    }

    ~tar_stream() override {
        {
            QMutexLocker locker(&state->mutex);
            state->canceled = true;
            state->can_write.wakeAll();
        }
        if (transferId != 0) {
            Monitor::instance().endTransfer(transferId);
        }
    }

    bool isSequential() const override {
        return true;
    }

    qint64 bytesAvailable() const override {
        QMutexLocker locker(&state->mutex);
        return state->unreadSize();
    }

    bool atEnd() const override {
        QMutexLocker locker(&state->mutex);
        return state->finished && state->unreadSize() == 0;
    }

    qint64 readData(char *data, qint64 max_len) override {
        qint64 length = 0;
        {
            QMutexLocker locker(&state->mutex);

            // never block the Qt/server thread.
            const qsizetype available = state->unreadSize();
            if (available <= 0) return 0;

            length = qMin<qint64>(max_len, available);
            memcpy(data, state->buffer.constData() + state->read_offset, static_cast<size_t>(length));
            state->read_offset += length;

            if (state->read_offset == state->buffer.size()) {
                state->buffer.clear();
                state->read_offset = 0;
            } else if (state->read_offset >= state->max_buffer / 2) {
                state->buffer.remove(0, state->read_offset);
                state->read_offset = 0;
            }

            // wake archive worker if it was blocked by max_buffer.
            state->can_write.wakeAll();
        }

        if (transferId != 0 && length > 0) {
            Monitor::instance().updateTransfer(transferId, length);
        }

        return length;
    }

    qint64 writeData(const char *, qint64) override{
        // this QIODevice is read-only from Qt's point of view.
        return -1;
    }
};

struct tar_archive_context {
    std::shared_ptr<tar_stream_state> state;
};

inline void finishTarStream(const std::shared_ptr<tar_stream_state> &state) {
    bool canceled = false;
    {
        QMutexLocker locker(&state->mutex);
        canceled = state->canceled;
        state->finished = true;
        state->can_write.wakeAll();
    }

    if (!canceled) {
        QMetaObject::invokeMethod(qApp, [state]() {
            if (state->stream) emit state->stream->readChannelFinished();
        }, Qt::QueuedConnection);
    }
}

static la_ssize_t archiveWriteCallback( archive *, void *client_data, const void *buffer, size_t length) {
    if (length == 0) return 0;

    auto *context = static_cast<tar_archive_context *>(client_data);
    auto state = context->state;
    const char *data = static_cast<const char *>(buffer);
    qint64 written = 0;

    while (written < static_cast<qint64>(length)) {
        bool notify_ready = false;

        {
            QMutexLocker locker(&state->mutex);

            while ( state->unreadSize() >= state->max_buffer && !state->canceled ) {
                state->can_write.wait(&state->mutex);
            }

            if (state->canceled) return -1;

            qsizetype available = state->max_buffer - state->unreadSize();
            qsizetype amount = qMin<qsizetype>( available, static_cast<qsizetype>(length - written) );
            // only need a new readyRead when transitioning from empty -> non-empty.
            notify_ready = (state->unreadSize() == 0);
            state->buffer.append( data + written, amount );
            written += amount;
        }

        if (notify_ready) {
            QMetaObject::invokeMethod( qApp, [state]() { if (state->stream) emit state->stream->readyRead(); }, Qt::QueuedConnection );
        }
    }

    return static_cast<la_ssize_t>(length);
}

inline int addArchiveEntry(archive* a, const QString& relative_path, const QString& absolute_path, const std::shared_ptr<tar_stream_state>& state){
    {
        QMutexLocker locker(&state->mutex);
        if (state->canceled) return ARCHIVE_FATAL;
    }

    QFileInfo info(absolute_path);
    if (!info.exists() || info.isSymLink()) {
        return ARCHIVE_OK;
    }

    if (info.isFile()) {
        QFile file(absolute_path);
        if (!file.open(QIODevice::ReadOnly)) {
            return ARCHIVE_OK;
        }

        const qint64 fileSize = file.size();
        archive_entry* entry = archive_entry_new();
        archive_entry_set_pathname_utf8(entry, relative_path.toUtf8().constData());
        archive_entry_set_size(entry, fileSize);
        archive_entry_set_filetype(entry, AE_IFREG);
        archive_entry_set_perm(entry, 0644);
        archive_entry_set_mtime(entry, info.lastModified().toSecsSinceEpoch(), 0);

        const int headerRes = archive_write_header(a, entry);
        archive_entry_free(entry);
        if (headerRes < ARCHIVE_OK) {
            return (headerRes == ARCHIVE_FATAL) ? ARCHIVE_FATAL : ARCHIVE_OK;
        }

        qint64 remaining = fileSize;
        char buffer[65536];
        while (remaining > 0) {
            const qint64 toRead = qMin<qint64>(sizeof(buffer), remaining);
            const qint64 len = file.read(buffer, toRead);
            if (len <= 0) {
                return ARCHIVE_FATAL;
            }
            if (archive_write_data(a, buffer, static_cast<size_t>(len)) < ARCHIVE_OK) {
                return ARCHIVE_FATAL;
            }
            remaining -= len;
        }
        return ARCHIVE_OK;
    }

    if (info.isDir()) {
        archive_entry* entry = archive_entry_new();
        archive_entry_set_pathname_utf8(entry, relative_path.toUtf8().constData());
        archive_entry_set_size(entry, 0);
        archive_entry_set_filetype(entry, AE_IFDIR);
        archive_entry_set_perm(entry, 0755);
        archive_entry_set_mtime(entry, info.lastModified().toSecsSinceEpoch(), 0);

        const int headerRes = archive_write_header(a, entry);
        archive_entry_free(entry);
        if (headerRes == ARCHIVE_FATAL) {
            return ARCHIVE_FATAL;
        }

        QDir dir(absolute_path);
        QFileInfoList subs = dir.entryInfoList(
                QDir::Files |
                QDir::Dirs |
                QDir::NoDotAndDotDot |
                QDir::NoSymLinks);

        for (const QFileInfo &sub : subs) {
            QString sub_relative = relative_path + "/" + sub.fileName();
            if (addArchiveEntry(a, sub_relative, sub.absoluteFilePath(), state) == ARCHIVE_FATAL) return ARCHIVE_FATAL;
        }
    }
    return ARCHIVE_OK;
}

#endif // TAR_H
