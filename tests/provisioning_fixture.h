#pragma once
#include "provisioning.h"
#include <QtWidgets/qdialog.h>
#include <memory>

inline bool provisionFirstPlay(QWidget *parent, novelty::Library &lib, novelty::Game &game, const QString &ge,
                               const QString &geHelper = {}, const QString &umuHelper = {}) {
    std::unique_ptr<QDialog> job(novelty::beginFirstPlay(parent, lib, game, nullptr, ge, geHelper, umuHelper));
    return !job || job->exec() == QDialog::Accepted;
}
inline QString provisionUmu(QWidget *parent, const QString &root, const QString &helper, bool start = false) {
    std::unique_ptr<QDialog> job(novelty::beginUmuDownload(parent, root, nullptr, helper, start));
    return job && job->exec() == QDialog::Accepted ? job->property("installedPath").toString() : QString();
}
