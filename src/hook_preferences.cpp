#include "hook_inspector.h"
#include "app_settings.h"
#include "core.h"
#include <QtCore/qdir.h>
#include <QtCore/qfileinfo.h>
#include <QtWidgets/qboxlayout.h>
#include <QtWidgets/qcheckbox.h>
#include <QtWidgets/qcombobox.h>
#include <QtWidgets/qdialogbuttonbox.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qlineedit.h>
#include <QtWidgets/qlistwidget.h>
#include <QtWidgets/qplaintextedit.h>
#include <QtWidgets/qpushbutton.h>
#include <algorithm>

namespace novelty {
void HookInspector::loadPreferences() {
    loadingPrefs_ = true;
    QJsonObject settings;
    try { settings = loadAppSettings(); } catch (...) { settings = defaultAppSettings(); }
    wsPort_ = settings["hookWebSocketPort"].toInt(6677);
    fontSize_ = settings["hookFontSize"].toInt(15);
    wsBox_->setChecked(settings["hookWebSocketEnabled"].toBool(true));
    autoCopyBox_->setChecked(settings["hookAutoCopy"].toBool(false));
    try {
        const auto prefs = readJson(presetPath_);
        if (prefs["schema"].toInt() == 1) {
            preferred_ = prefs["streams"].toArray();
            if (preferred_.size() > 64) preferred_ = {};
            if (preferred_.isEmpty() && !prefs["preferred_stream_name"].toString().isEmpty())
                preferred_.append(QJsonObject{{"name", prefs["preferred_stream_name"]}, {"code", prefs["hook_code"]}});
            const int separator = separatorBox_->findData(prefs["separator"].toString("\n"));
            if (separator >= 0) separatorBox_->setCurrentIndex(separator);
            const auto filters = prefs["filters"].toObject();
            if (!filters.isEmpty()) settings["filters"] = filters;
            forgetBtn_->setEnabled(true);
            for (const auto *key : {"hookFlushMs", "hookDedupe", "hookCleanRepeats"})
                if (prefs.contains(key)) settings[key] = prefs[key];
            const int index = codePageBox_->findData(prefs["codepage"].toInt(932));
            if (index >= 0) codePageBox_->setCurrentIndex(index);
            codeEdit_->setText(prefs["custom_code"].toString().left(512));
            // An imported library preset alone must never insert a custom hook.
            const auto code = readJson(codePath_)["code"].toString();
            if (!code.isEmpty() && code == codeEdit_->text() &&
                std::all_of(code.cbegin(), code.cend(), [](QChar c) { return c.isPrint(); }))
                restoreCode_ = code;
        }
    } catch (const std::exception &) { status_->setText("Could not read the hook preset. Using defaults."); }
    const int savedFlush = std::clamp(settings["hookFlushMs"].toInt(150), 0, 1500);
    int flushIdx = flushBox_->findData(savedFlush);
    if (flushIdx < 0) {
        flushBox_->addItem(QString::number(savedFlush) + " ms", savedFlush);
        flushIdx = flushBox_->count() - 1;
    }
    flushBox_->setCurrentIndex(flushIdx);
    dedupeBox_->setChecked(settings["hookDedupe"].toBool(true));
    const bool clean = settings["hookCleanRepeats"].toBool(false);
    const auto f = settings["filters"].toObject();
    filters_.redraws = f["redraws"].toBool(clean);
    filters_.characters = f["characters"].toBool(clean);
    filters_.phrases = f["phrases"].toBool(clean);
    filters_.ruby = f["ruby"].toBool(true);
    filters_.joinLines = f["join"].toBool();
    filters_.regex = f["regex"].toBool();
    filters_.find = f["find"].toString().left(256);
    filters_.replacement = f["replace"].toString().left(128);
    cleanRepeatsBox_->setChecked(filters_.redraws || filters_.characters || filters_.phrases);
    onTopBox_->setChecked(settings["hookAlwaysOnTop"].toBool(false));
    loadingPrefs_ = false;
}

void HookInspector::savePreset(bool clear) {
    if (clear) {
        if ((QFileInfo::exists(codePath_) && !QFile::remove(codePath_)) ||
            (QFileInfo::exists(presetPath_) && !QFile::remove(presetPath_))) {
            status_->setText("Could not remove the hook preset.");
            return;
        }
        preferred_ = {};
        restoreCode_.clear();
        forgetBtn_->setEnabled(false);
        status_->setText("Preset removed. Defaults apply next launch.");
        return;
    }
    const auto keys = outputKeys();
    if (keys.isEmpty()) return;
    QJsonArray rows;
    bool workingCode = false;
    for (const auto &key : keys) {
        const auto stream = text_.constFind(key);
        if (stream == text_.cend() || (stream->name.isEmpty() && stream->hookCode.isEmpty())) return;
        rows.append(QJsonObject{{"name", stream->name}, {"code", stream->hookCode}, {"context", stream->context}});
        if (!insertedCode_.isEmpty() && insertedCode_ == codeEdit_->text().trimmed() &&
            stream->hookCode == insertedCode_ && !stream->lines.isEmpty()) workingCode = true;
    }
    if (!QFileInfo(presetPath_).absoluteDir().exists()) {
        status_->setText("The game installation is unavailable.");
        return;
    }
    const auto first = rows.first().toObject();
    const QJsonObject filters{{"redraws", filters_.redraws}, {"characters", filters_.characters},
                              {"phrases", filters_.phrases}, {"ruby", filters_.ruby}, {"join", filters_.joinLines},
                              {"regex", filters_.regex}, {"find", filters_.find}, {"replace", filters_.replacement}};
    try {
        writeJson(presetPath_, {{"schema", 1}, {"preferred_stream_name", first["name"]}, {"hook_code", first["code"]},
                               {"streams", rows}, {"separator", separatorBox_->currentData().toString()},
                               {"custom_code", codeEdit_->text().trimmed()}, {"filters", filters},
                               {"codepage", codePageBox_->currentData().toInt()}, {"hookFlushMs", flushDelayMs()},
                               {"hookDedupe", dedupeBox_->isChecked()}, {"hookCleanRepeats", cleanRepeatsBox_->isChecked()}});
        preferred_ = rows;
        forgetBtn_->setEnabled(true);
        if (workingCode) writeJson(codePath_, {{"code", insertedCode_}});
        else if (QFileInfo::exists(codePath_) && !QFile::remove(codePath_)) {
            status_->setText("Preset saved, but could not forget the previous custom code.");
            return;
        }
        status_->setText(workingCode ? "Preset saved · custom hook will be reinserted." : "Hook preset saved for this game.");
    } catch (const std::exception &e) { status_->setText(QString::fromUtf8(e.what())); }
}

void HookInspector::restoreStream() {
    if (manualSelection_ || preferred_.isEmpty()) return;
    QStringList matches;
    bool ambiguous = false;
    for (const auto &entry : preferred_) {
        const auto selector = entry.toObject();
        const auto name = selector["name"].toString(), code = selector["code"].toString();
        const auto context = selector["context"].toString();
        if (name.isEmpty() && code.isEmpty()) return;
        QString match;
        for (auto it = text_.cbegin(); it != text_.cend(); ++it) {
            if ((!code.isEmpty() ? it->hookCode != code : it->name != name) ||
                (!context.isEmpty() && it->context != context)) continue;
            if (!match.isEmpty() || matches.contains(it.key())) { ambiguous = true; break; }
            match = it.key();
        }
        if (ambiguous || match.isEmpty()) { matches.clear(); break; }
        matches.append(match);
    }
    if (ambiguous) status_->setText("Several streams match. Select the right one and save the preset again.");
    if (matches == outputKeys()) return;
    const QSignalBlocker block(streams_);
    const QSignalBlocker combineBlock(combineBox_);
    combineBox_->setChecked(preferred_.size() > 1);
    streams_->setCurrentRow(-1);
    for (int i = 0; i < streams_->count(); ++i) {
        if (!matches.isEmpty() && streams_->item(i)->data(Qt::UserRole).toString() == matches.last()) {
            streams_->setCurrentRow(i);
            status_->setText("Attached · using saved preset");
            break;
        }
    }
    setCombinedStreams(combineBox_->isChecked() ? matches : QStringList{});
    render();
}

void HookInspector::editFilters() {
    QDialog dialog(this);
    dialog.setWindowTitle("Text processing");
    dialog.resize(700, 490);
    auto *layout = new QVBoxLayout(&dialog);
    auto *row = new QHBoxLayout;
    layout->addLayout(row);
    const auto toggle = [&](const QString &title, bool checked) {
        auto *box = new QCheckBox(title, &dialog);
        box->setChecked(checked);
        row->addWidget(box);
        return box;
    };
    auto *redraws = toggle("Progressive redraws", filters_.redraws);
    auto *characters = toggle("Repeated characters", filters_.characters);
    auto *phrases = toggle("Repeated phrases", filters_.phrases);
    row = new QHBoxLayout;
    layout->addLayout(row);
    auto *ruby = toggle("Strip ruby markup", filters_.ruby);
    auto *join = toggle("Remove line breaks", filters_.joinLines);
    row->addStretch();
    row = new QHBoxLayout;
    layout->addLayout(row);
    auto *find = new QLineEdit(filters_.find, &dialog);
    find->setPlaceholderText("Find");
    find->setMaxLength(256);
    find->setObjectName("hookFind");
    row->addWidget(find);
    auto *replacement = new QLineEdit(filters_.replacement, &dialog);
    replacement->setPlaceholderText("Replace with");
    replacement->setMaxLength(128);
    row->addWidget(replacement);
    auto *regex = toggle("Regex", filters_.regex);
    layout->addWidget(new QLabel("Raw text · edit to test a sample", &dialog));
    auto *raw = new QPlainTextEdit(&dialog);
    if (const auto *item = streams_->currentItem())
        raw->setPlainText(text_.value(item->data(Qt::UserRole).toString()).lastRaw);
    layout->addWidget(raw);
    layout->addWidget(new QLabel("Processed text", &dialog));
    auto *preview = new QPlainTextEdit(&dialog);
    preview->setObjectName("hookProcessedPreview");
    preview->setReadOnly(true);
    layout->addWidget(preview);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    HookFilters draft = filters_;
    auto update = [&] {
        draft = {redraws->isChecked(), characters->isChecked(), phrases->isChecked(), ruby->isChecked(),
                 join->isChecked(), regex->isChecked(), find->text(), replacement->text()};
        QString error;
        const auto text = processHookText(raw->toPlainText().left(4096), draft, &error);
        preview->setPlainText(error.isEmpty() ? text : "Invalid pattern · " + error);
        buttons->button(QDialogButtonBox::Ok)->setEnabled(error.isEmpty());
    };
    connect(raw, &QPlainTextEdit::textChanged, &dialog, update);
    for (auto *edit : {find, replacement}) connect(edit, &QLineEdit::textChanged, &dialog, update);
    for (auto *box : {redraws, characters, phrases, ruby, join, regex}) connect(box, &QCheckBox::toggled, &dialog, update);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    update();
    if (dialog.exec() != QDialog::Accepted) return;
    filters_ = draft;
    const QSignalBlocker block(cleanRepeatsBox_);
    cleanRepeatsBox_->setChecked(filters_.redraws || filters_.characters || filters_.phrases);
    refreshProcessing();
}
} // namespace novelty
