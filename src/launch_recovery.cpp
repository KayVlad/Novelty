#include "launch_recovery.h"
#include <QtCore/qcryptographichash.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qjsondocument.h>
#include <QtCore/qregularexpression.h>
#include <stdexcept>

namespace novelty {
QString launchFingerprint(const QJsonObject &settings) {
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(settings).toJson(QJsonDocument::Compact),
                                                        QCryptographicHash::Sha256).toHex());
}

void rememberWorkingLaunch(const Library &lib, const QJsonObject &settings) {
    writeJson(lib.gamePath(settings["id"].toString(), "last-working.json"),
              {{"schema", 1}, {"fingerprint", launchFingerprint(settings)}, {"launch", settings}});
}

Game checkedWorkingLaunch(const Library &lib, const Game &current, const QString &fingerprint) {
    const auto saved = lastWorkingLaunch(lib, current);
    if (!saved || saved->fingerprint != fingerprint)
        throw std::runtime_error("The last working configuration changed or is unavailable. Review Compatibility before retrying.");
    launchCommand(lib, saved->game);
    return saved->game;
}

// A loader error on a helper process or optional plugin is insufficient.
// Require a failed import and a fatal DLL-not-found status for the same game.
QString missingComponent(const QString &log, const QString &executable) {
    static const QRegularExpression missing(
        R"wine((?:^|\n)([a-f0-9:]+):err:module:import_dll Library (quartz|qasf)\.dll \(which is needed by L"([^"\r\n]+)"\) not found\r?(?:\n|$))wine",
        QRegularExpression::CaseInsensitiveOption);
    const auto match = missing.match(log);
    if (!match.hasMatch()) return {};
    auto name = match.captured(3);
    name.replace('\\', '/');
    if (name.section('/', -1).compare(QFileInfo(executable).fileName(), Qt::CaseInsensitive)) return {};
    const auto fatal = match.captured(1) + ":err:module:loader_init Importing dlls for L\"" +
                       match.captured(3) + "\" failed, status c0000135";
    for (const auto &line : log.mid(match.capturedEnd()).split('\n')) {
        if (line.startsWith(match.captured(1) + ":err:module:import_dll ", Qt::CaseInsensitive)) return {};
        if (line.trimmed().compare(fatal, Qt::CaseInsensitive) == 0) return match.captured(2).toLower();
    }
    return {};
}
}
