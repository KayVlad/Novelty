#pragma once
#include <QtCore/qcryptographichash.h>
#include <QtCore/qfile.h>
#include <stop_token>
#include <atomic>

namespace novelty {
inline constexpr qint64 transferCheckpoint = 1024 * 1024;
// Keep 32 bytes per MiB, never file contents. result() snapshots the running SHA-256.
inline QString transferHash(const QString &path, std::stop_token stop, QByteArray *checkpoints = nullptr,
                            std::atomic<qint64> *progress = nullptr) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("Cannot read transfer file.");
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!file.atEnd()) {
        if (stop.stop_requested()) throw std::runtime_error("Transfer cancelled.");
        const auto bytes = file.read(transferCheckpoint);
        if (file.error() != QFile::NoError || bytes.isEmpty()) throw std::runtime_error("Cannot hash transfer file.");
        hash.addData(bytes);
        if (progress) progress->fetch_add(bytes.size(), std::memory_order_relaxed);
        if (checkpoints && bytes.size() == transferCheckpoint) checkpoints->append(hash.result());
    }
    return QString::fromLatin1(hash.result().toHex());
}
}
