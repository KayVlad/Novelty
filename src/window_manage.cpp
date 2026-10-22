#include "playtime.h"
#include "playtime_chart.h"
#include <QtCore/qlocale.h>
#include "window_internal.h"
#include <QtCore/qregularexpression.h>
#include <QtGui/qpixmap.h>
#include <QtGui/qfontdatabase.h>
#include <QtWidgets/qscrollbar.h>
#include <QtGui/qtextcursor.h>
#include <initializer_list>

namespace novelty {
namespace {
QFormLayout *manageForm(QWidget *parent = nullptr) {
    auto form = new QFormLayout(parent);
    form->setFormAlignment(Qt::AlignTop);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->setHorizontalSpacing(16); form->setVerticalSpacing(10);
    return form;
}
QScrollArea *manageScroll(QWidget *content, QWidget *parent) {
    auto scroll = new QScrollArea(parent);
    scroll->setWidgetResizable(true); scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(content); return scroll;
}
QWidget *manageActions(QWidget *parent, std::initializer_list<QPushButton *> actions) {
    auto box = new QWidget(parent); auto row = new QHBoxLayout(box);
    row->setContentsMargins(0, 0, 0, 0);
    for (auto action : actions) row->addWidget(action);
    row->addStretch(); return box;
}
QLabel *manageDetail(QFormLayout *form, const QString &caption, const QString &text) {
    auto value = new QLabel(text.isEmpty() ? QStringLiteral("—") : text);
    value->setWordWrap(true); value->setTextFormat(Qt::PlainText);
    value->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    value->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    form->addRow(caption, value); return value;
}
void managePath(QLineEdit *field, const QString &name) {
    field->setObjectName(name); field->setMinimumWidth(0);
    field->setToolTip(field->text());
    QObject::connect(field, &QLineEdit::textChanged, field, [field](const QString &text) { field->setToolTip(text); });
}
QLabel *manageHeading(const QString &text, QWidget *parent) {
    auto label = new QLabel(text, parent);
    label->setStyleSheet("font-weight: 600; color: #bcd2e4;"); return label;
}
QString shortDescription(const QString &description) {
    const auto text = description.simplified();
    if (text.size() <= 320) return text;
    int end = text.lastIndexOf(' ', 320);
    if (end < 240) end = 320;
    return text.left(end).trimmed() + "…";
}
QString overviewStatusText(const QString &status) {
    if (QStringList{"umu missing", "Choose runner", "Runner unavailable", "Runner changed"}.contains(status)) return "Needs setup";
    return status;
}
} // namespace
void Window::manage() {
    auto g = selected(); if (!library_ || g.id.isEmpty() || model_->remoteGames.contains(g.id)) return;
    QJsonObject librarySettings;
    try { librarySettings = library_->settings(); }
    catch (const std::exception &error) { message(QString::fromUtf8(error.what())); return; }
    std::function<bool()> ensureSaved = [] { return true; };
    std::function<bool(bool)> saveChanges;
    std::function<bool()> hasPending;
    std::function<void()> checkpointForm = [] {};
    QSet<QString> explicitEdits, resetKeys;
    QDialog d(this); d.setObjectName("manageDialog"); d.setWindowTitle("Manage — " + g.name); d.resize(860, 650); d.setMinimumSize(760, 560);
    auto layout = new QVBoxLayout(&d); auto tabs = new QTabWidget(&d); layout->addWidget(tabs, 1);
    tabs->setObjectName("manageTabs");
    auto editingStatus = new QLabel(&d); editingStatus->setObjectName("manageEditingStatus");
    editingStatus->setWordWrap(true); editingStatus->setTextFormat(Qt::PlainText); layout->insertWidget(0, editingStatus);

    auto overview = new QWidget(&d); auto overviewLayout = new QVBoxLayout(overview); overviewLayout->setAlignment(Qt::AlignTop);
    auto identity = new QHBoxLayout; identity->setSpacing(20);
    auto overviewCover = new QLabel(overview); overviewCover->setObjectName("manageCover");
    overviewCover->setFixedSize(132, 186); overviewCover->setAlignment(Qt::AlignTop | Qt::AlignHCenter); identity->addWidget(overviewCover, 0, Qt::AlignTop);
    auto identityDetails = new QVBoxLayout; identityDetails->setSpacing(12);
    auto overviewTitle = new QLabel(g.name, overview); overviewTitle->setObjectName("manageTitle");
    overviewTitle->setWordWrap(true); overviewTitle->setTextFormat(Qt::PlainText);
    overviewTitle->setStyleSheet("font-size: 20px; font-weight: 600;");
    identityDetails->addWidget(overviewTitle, 0, Qt::AlignTop);
    auto overviewForm = manageForm(); identityDetails->addLayout(overviewForm); identityDetails->addStretch();
    identity->addLayout(identityDetails, 1); overviewLayout->addLayout(identity);
    overviewLayout->setSpacing(12);
    const auto overviewRow = [&](const QString &label, const QString &value) { return manageDetail(overviewForm, label, value); };
    auto overviewStatus = overviewRow("Status", overviewStatusText(library_->status(g))); overviewStatus->setObjectName("manageStatus");
    QString recipeName = g.recipeId.isEmpty() ? "Legacy/manual" : g.recipeId;
    try { for (const auto &recipe : loadRecipes(library_->root())) if (recipe.id == g.recipeId) recipeName = recipe.name; }
    catch (const std::exception &) { /* Keep the saved identity visible if recipes need repair. */ }
    auto overviewRecipe = overviewRow("Recipe", recipeName);
    auto overviewExecutable = overviewRow("Executable", QFileInfo(g.executable).fileName()); overviewExecutable->setToolTip(g.executable);
    auto overviewOriginal = overviewRow("Original title", {});
    auto overviewDeveloper = overviewRow("Developer", {});
    auto overviewDescription = new QLabel(overview); overviewDescription->setObjectName("manageDescription");
    overviewDescription->setWordWrap(true); overviewDescription->setTextFormat(Qt::PlainText); overviewLayout->addWidget(overviewDescription);
    auto overviewTags = new QLabel(overview); overviewTags->setObjectName("manageTags");
    overviewTags->setWordWrap(true); overviewTags->setTextFormat(Qt::PlainText); overviewTags->setProperty("muted", true); overviewLayout->addWidget(overviewTags);
    auto allTags = new QToolButton(overview); allTags->setObjectName("manageAllTags"); allTags->setCheckable(true);
    allTags->setToolButtonStyle(Qt::ToolButtonTextBesideIcon); allTags->setArrowType(Qt::RightArrow);
    overviewLayout->addWidget(allTags, 0, Qt::AlignLeft);
    const auto renderTags = [&] {
        const auto tags = metadataStrings(g.metadata["tags"]);
        overviewTags->setText((allTags->isChecked() ? tags : tags.mid(0, 6)).join(" · "));
        overviewTags->setVisible(!tags.isEmpty()); allTags->setVisible(tags.size() > 6);
        allTags->setText(allTags->isChecked() ? "Fewer tags" : QString("All tags (%1)").arg(tags.size()));
        allTags->setArrowType(allTags->isChecked() ? Qt::DownArrow : Qt::RightArrow);
    };
    connect(allTags, &QToolButton::toggled, &d, renderTags);
    auto editMetadata = new QPushButton("Edit metadata…", overview); editMetadata->setObjectName("editMetadataButton");
    overviewLayout->addWidget(editMetadata, 0, Qt::AlignLeft);
    overviewLayout->addStretch();
    auto setupTab = new QWidget(&d); auto setupForm = manageForm(setupTab);
    auto compatibilityTab = new QWidget(&d); auto compatibilityForm = manageForm(compatibilityTab);
    auto advancedTab = new QWidget(&d); auto advancedLayout = new QVBoxLayout(advancedTab); advancedLayout->setAlignment(Qt::AlignTop);
    auto advancedForm = manageForm(); advancedLayout->addLayout(advancedForm);
    QMap<QString, QLabel *> originLabels;
    QMap<QString, QToolButton *> resetButtons;
    std::function<void(const QString &)> resetField;
    std::function<void()> updateOrigins;
    bool resettingField = false;
    const auto inheritedRow = [&](const QString &key, QWidget *editor) {
        auto row = new QWidget(compatibilityTab); auto line = new QHBoxLayout(row); line->setContentsMargins(0, 0, 0, 0);
        row->setFocusProxy(editor);
        line->addWidget(editor, 1);
        auto origin = new QLabel(row); origin->setObjectName(key + "Origin"); origin->setProperty("muted", true);
        originLabels[key] = origin; line->addWidget(origin);
        auto reset = new QToolButton(row); reset->setText("Reset"); reset->setObjectName("reset_" + key);
        reset->setToolTip("Reset to inherited settings"); resetButtons[key] = reset; line->addWidget(reset);
        connect(reset, &QToolButton::clicked, &d, [&, key] { resetField(key); });
        return row;
    };
    auto diagnosticsTab = new QWidget(&d); auto diagnosticsLayout = new QVBoxLayout(diagnosticsTab);
    diagnosticsLayout->setAlignment(Qt::AlignTop); diagnosticsLayout->setSpacing(10);
    auto technicalToggle = new QToolButton(diagnosticsTab); technicalToggle->setObjectName("diagnosticDetailsToggle");
    technicalToggle->setText("Technical details"); technicalToggle->setCheckable(true);
    technicalToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon); technicalToggle->setArrowType(Qt::RightArrow);
    diagnosticsLayout->addWidget(technicalToggle, 0, Qt::AlignLeft);
    auto technicalDetails = new QWidget(diagnosticsTab); auto diagnosticsForm = manageForm(technicalDetails);
    diagnosticsForm->setContentsMargins(0, 0, 0, 0); diagnosticsLayout->addWidget(technicalDetails); technicalDetails->hide();
    connect(technicalToggle, &QToolButton::toggled, technicalDetails, [=](bool open) {
        technicalDetails->setVisible(open); technicalToggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
    });
    QMap<QString, QLabel *> diagnosticValues;
    const auto diagnostic = [&](const QString &caption, const QString &value) {
        auto label = manageDetail(diagnosticsForm, caption, value); diagnosticValues[caption] = label; return label;
    };
    auto diagnosticsFolder = diagnostic("Game folder", g.folder);
    diagnostic("Status", library_->status(g));
    auto diagnosticsCwd = diagnostic("Working directory", g.workingDirectory);
    auto diagnosticsExecutable = diagnostic("Executable", g.executable);
    diagnostic("Backend", g.backend);
    diagnostic("Recipe", g.recipeId);
    diagnostic("Actual runner", g.runner);
    diagnostic("Accepted revision", g.runnerRevision)->setToolTip("Saving settings accepts the selected runner's current version.");
    diagnostic("Locale", g.locale.isEmpty() ? "System default" : g.locale);
    diagnostic("Steam launch ID", g.steamId);
    diagnostic("Arguments", g.arguments.join('\n'));
    QStringList diagnosticsEnvironment; for (auto it = g.environment.begin(); it != g.environment.end(); ++it) diagnosticsEnvironment.append(it.key() + '=' + it.value());
    diagnostic("Environment", diagnosticsEnvironment.join('\n'));
    if (g.installPending) {
        auto hint = new QLabel("Installation pending. Choose C:\\NoveltyGames\\" + QFileInfo(g.folder).fileName() + " inside the installer, then detect the installed files.", &d); hint->setWordWrap(true); setupForm->addRow(hint);
        auto installer = new QLineEdit(g.installer, &d); installer->setObjectName("pendingInstaller");
        setupForm->addRow("Installer", pathField(installer, &d, false, "Select Windows installer"));
        auto retry = new QPushButton("Run / retry installer", &d); retry->setObjectName("retryInstaller");
        auto detect = new QPushButton("Detect installed files", &d); detect->setObjectName("detectInstallation");
        setupForm->addRow(manageActions(setupTab, {retry, detect}));
        connect(retry, &QPushButton::clicked, &d, [&, installer] {
            if (!ensureSaved()) return;
            try {
                auto saved = library_->game(g.id); saved.installer = installer->text();
                extraLaunchCommand(*library_, saved, {saved.installer, {}, {}}); library_->save(saved);
                d.reject(); refresh(); launch(false, {}, {}, true);
            } catch (const std::exception &e) { QMessageBox::warning(&d, "Cannot run installer", QString::fromUtf8(e.what())); }
        });
        connect(detect, &QPushButton::clicked, &d, [&] {
            if (!ensureSaved()) return;
            try {
                const auto result = library_->detectInstallation(g.id);
                d.reject(); refresh(); message(result);
                if (library_->game(g.id).executable.isEmpty()) chooseExecutable(g.id);
            }
            catch (const std::exception &e) { QMessageBox::warning(&d, "Cannot detect files", QString::fromUtf8(e.what())); }
        });
    }
    auto statisticsScroll = new QScrollArea(&d); statisticsScroll->setWidgetResizable(true); statisticsScroll->setFrameShape(QFrame::NoFrame);
    auto statisticsTab = new QWidget(statisticsScroll); auto statisticsLayout = new QVBoxLayout(statisticsTab);
    statisticsLayout->setAlignment(Qt::AlignTop); statisticsLayout->setSpacing(10);
    auto statisticsForm = manageForm(); statisticsLayout->addLayout(statisticsForm);
    const auto statisticsRow = [&](const QString &caption, const QString &name) {
        auto label = new QLabel("—", statisticsTab); label->setObjectName(name); label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true); label->setTextInteractionFlags(Qt::TextSelectableByMouse); statisticsForm->addRow(caption, label); return label;
    };
    auto statisticsTotal = statisticsRow("Playtime", "statisticsTotal");
    auto statisticsOpened = statisticsRow("Opened time", "statisticsOpened");
    auto statisticsFirst = statisticsRow("First play", "statisticsFirstPlay");
    auto statisticsLast = statisticsRow("Last played", "statisticsLastPlayed");
    auto statisticsCount = statisticsRow("Recorded sessions", "statisticsCount");
    auto statisticsNotice = new QLabel(statisticsTab); statisticsNotice->setObjectName("statisticsNotice");
    statisticsNotice->setWordWrap(true); statisticsNotice->setTextFormat(Qt::PlainText); statisticsNotice->setProperty("muted", true);
    statisticsLayout->addWidget(statisticsNotice);
    auto chart = new PlaytimeChart(statisticsTab); statisticsLayout->addWidget(chart);
    auto heatmap = new PlaytimeHeatmap(statisticsTab); statisticsLayout->addWidget(heatmap);
    auto recentHeading = manageHeading("Recent sessions", statisticsTab); statisticsLayout->addWidget(recentHeading);
    auto history = new QListWidget(statisticsTab); history->setObjectName("statisticsHistory"); history->setMinimumHeight(100);
    statisticsLayout->addWidget(history);
    const auto renderStatistics = [&] {
        try {
            const auto stats = readPlaytime(library_->root(), g.id);
            statisticsTotal->setText(formatTrackedTime(stats.foregroundMs)); statisticsOpened->setText(formatTrackedTime(stats.totalMs));
            statisticsFirst->setText(stats.firstPlay.isValid() ? stats.firstPlay.toLocalTime().date().toString("dd-MM-yyyy") : "—");
            statisticsFirst->setToolTip("Earliest recorded session with opened time strictly greater than five minutes.");
            statisticsCount->setText(QString::number(stats.sessions)); statisticsLast->setText(formatLastPlayed(stats.lastPlayed));
            QString hint;
            if (g.backend == "steam") hint = "Tracking is unavailable for Steam shortcuts.";
            else if (gamescopeSession()) hint = "Foreground tracking is unavailable in Steam Deck Game Mode.";
            else if (stats.active) hint = stats.focusStatus;
            if (stats.incompleteForeground) hint += (hint.isEmpty() ? "" : "\n") + QString("Some history has no foreground measurements; its opened time is preserved.");
            statisticsTotal->setToolTip(hint);
            const bool hasSessions = stats.sessions > 0;
            const bool unmeasured = hasSessions && stats.incompleteForeground && stats.foregroundMs == 0;
            if (unmeasured) statisticsTotal->setText("Unmeasured");
            statisticsNotice->setText(!hasSessions ? "No sessions yet. Play the game to start recording activity." :
                unmeasured ? "Foreground playtime is unavailable. Opened time is still recorded." :
                stats.incompleteForeground ? "Some sessions have no foreground measurements. Opened time is preserved." : QString());
            statisticsNotice->setVisible(!statisticsNotice->text().isEmpty()); statisticsNotice->setToolTip(hint);
            chart->setVisible(hasSessions && !unmeasured); heatmap->setVisible(hasSessions && !unmeasured);
            recentHeading->setVisible(hasSessions); history->setVisible(hasSessions);
            chart->setDays(stats.days); heatmap->setDays(stats.heatmap);
            QStringList lines;
            for (const auto &session : stats.recent)
                lines.append(QLocale().toString(session.started.toLocalTime(), QLocale::ShortFormat) + " · Playtime " +
                    (session.foregroundRecorded ? formatTrackedTime(session.foregroundMs, true) : "unmeasured") +
                    " · Opened " + formatTrackedTime(session.durationMs, true) +
                    (session.state == "completed" ? QString() : " · " + session.state));
            if (lines.isEmpty()) lines.append("No recorded sessions yet.");
            QStringList previous; for (int i = 0; i < history->count(); ++i) previous.append(history->item(i)->text());
            if (previous != lines) { history->clear(); history->addItems(lines); }
        } catch (const std::exception &error) {
            statisticsTotal->setText("Unavailable"); statisticsOpened->setText("Unavailable"); statisticsTotal->setToolTip(QString::fromUtf8(error.what()));
            chart->hide(); heatmap->hide(); recentHeading->hide(); history->hide();
            statisticsNotice->setText("Activity could not be loaded."); statisticsNotice->setToolTip(QString::fromUtf8(error.what())); statisticsNotice->show();
        }
    };
    renderStatistics(); QTimer statisticsPoll(&d); statisticsPoll.setInterval(1000);
    connect(&statisticsPoll, &QTimer::timeout, &d, renderStatistics); statisticsPoll.start();
    statisticsScroll->setWidget(statisticsTab);
    auto overviewScroll = manageScroll(overview, &d);
    QDialog metadataDialog(&d); metadataDialog.setObjectName("metadataDialog"); metadataDialog.setWindowTitle("Edit metadata — " + g.name);
    metadataDialog.resize(740, 580); metadataDialog.setMinimumSize(620, 480);
    auto metadataDialogLayout = new QVBoxLayout(&metadataDialog);
    auto metadataScroll = new QScrollArea(&metadataDialog); metadataScroll->setWidgetResizable(true); metadataScroll->setFrameShape(QFrame::NoFrame);
    metadataScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto metadataTab = new QWidget(metadataScroll); auto metadataLayout = new QVBoxLayout(metadataTab);
    metadataLayout->setAlignment(Qt::AlignTop); metadataLayout->setSpacing(12);
    metadataLayout->addWidget(manageHeading("VNDB metadata", metadataTab));
    auto metadataSearchRow = new QHBoxLayout;
    auto metadataQuery = new QLineEdit(g.name, metadataTab); metadataQuery->setObjectName("metadataQuery");
    metadataQuery->setPlaceholderText("Search VNDB by title"); metadataSearchRow->addWidget(metadataQuery, 1);
    auto metadataSearch = new QPushButton("Search", metadataTab); metadataSearch->setObjectName("metadataSearch"); metadataSearchRow->addWidget(metadataSearch);
    metadataLayout->addLayout(metadataSearchRow);
    auto metadataResults = new QListWidget(metadataTab); metadataResults->setObjectName("metadataResults");
    metadataResults->setMaximumHeight(140); metadataResults->hide(); metadataLayout->addWidget(metadataResults);
    auto linkMetadata = new QPushButton("Link selected title", metadataTab); linkMetadata->setObjectName("metadataLink");
    linkMetadata->hide(); metadataLayout->addWidget(linkMetadata, 0, Qt::AlignLeft);
    auto metadataStatus = new QLabel(metadataTab); metadataStatus->setObjectName("metadataStatus");
    metadataStatus->setWordWrap(true); metadataStatus->setTextFormat(Qt::PlainText); metadataLayout->addWidget(metadataStatus);
    auto metadataForm = manageForm();
    auto metadataField = [&](const QString &label, const QString &objectName) {
        auto value = new QLabel(metadataTab); value->setObjectName(objectName); value->setWordWrap(true);
        value->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        value->setTextFormat(Qt::PlainText); value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        metadataForm->addRow(label, value); return value;
    };
    auto vndbLink = new QLabel(metadataTab); vndbLink->setObjectName("metadataVndbId");
    vndbLink->setTextFormat(Qt::RichText); vndbLink->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
    vndbLink->setCursor(Qt::PointingHandCursor); metadataForm->addRow("VNDB", vndbLink);
    auto matchedTitle = metadataField("Title", "metadataMatchedTitle");
    auto original = metadataField("Original title", "metadataOriginalTitle");
    auto expected = metadataField("Play length", "metadataExpectedTime");
    auto developers = metadataField("Developer", "metadataDevelopers");
    auto publishers = metadataField("Publishers", "metadataPublishers");
    auto contentTags = metadataField("Tags", "metadataContentTags");
    auto description = new QPlainTextEdit(metadataTab); description->setObjectName("metadataDescription");
    description->setReadOnly(true); description->setMinimumHeight(100); description->setMaximumHeight(160); metadataForm->addRow("Description", description);
    metadataLayout->addLayout(metadataForm);
    auto metadataActions = new QHBoxLayout;
    auto refreshMetadata = new QPushButton("Refresh", metadataTab); refreshMetadata->setObjectName("metadataRefresh");
    auto unlinkMetadata = new QPushButton("Unlink", metadataTab); unlinkMetadata->setObjectName("metadataUnlink");
    metadataActions->addWidget(refreshMetadata); metadataActions->addWidget(unlinkMetadata); metadataActions->addStretch();
    auto attribution = new QLabel("Metadata from VNDB · Saved immediately · Available offline", &metadataDialog);
    attribution->setWordWrap(true); attribution->setProperty("muted", true);
    metadataLayout->addStretch(); metadataScroll->setWidget(metadataTab); metadataDialogLayout->addWidget(metadataScroll, 1);
    metadataDialogLayout->addWidget(attribution); metadataDialogLayout->addLayout(metadataActions);
    auto closeMetadata = new QPushButton("Close", &metadataDialog); closeMetadata->setObjectName("closeMetadataButton");
    metadataActions->addWidget(closeMetadata);
    connect(closeMetadata, &QPushButton::clicked, &metadataDialog, &QDialog::reject);
    connect(editMetadata, &QPushButton::clicked, &metadataDialog, [&] { metadataDialog.open(); });
    auto client = new VndbClient(&d, metadataApiBase_);
    auto updateMetadata = [&] {
        const auto data = g.metadata;
        const auto id = data["id"].toString();
        vndbLink->setText(validVndbId(id) ? "<a style='color:#77bbdd' href='https://vndb.org/" + id + "'>" + id + "</a>" : "—");
        matchedTitle->setText(data["title"].toString("—")); original->setText(data["original_title"].toString("—"));
        expected->setText(data["expected_play_time"].toString("—"));
        developers->setText(metadataStrings(data["developers"]).join(" · ").isEmpty() ? "—" : metadataStrings(data["developers"]).join(" · "));
        publishers->setText(metadataStrings(data["publishers"]).join(" · ").isEmpty() ? "—" : metadataStrings(data["publishers"]).join(" · "));
        contentTags->setText(metadataStrings(data["tags"]).join(" · ").isEmpty() ? "—" : metadataStrings(data["tags"]).join(" · "));
        description->setPlainText(data["description"].toString());
        refreshMetadata->setEnabled(validVndbId(id)); unlinkMetadata->setEnabled(validVndbId(id));
        overviewOriginal->setText(original->text()); overviewDeveloper->setText(developers->text());
        const auto summary = data["description"].toString();
        overviewDescription->setText(shortDescription(summary));
        overviewDescription->setVisible(!summary.isEmpty());
        renderTags();
        const auto cover = cachedCover(metadataCoverPath(library_->dataRoot(), g.id));
        overviewCover->setPixmap(QPixmap::fromImage(cover).scaled(overviewCover->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
        overviewCover->setVisible(!cover.isNull());
    };
    connect(vndbLink, &QLabel::linkActivated, &d, [this](const QString &link) {
        const QUrl url(link);
        if (url.scheme() == "https" && url.host() == "vndb.org" && validVndbId(url.path().mid(1))) QDesktopServices::openUrl(url);
    });
    auto fetchMetadata = [&](const QString &id) {
        metadataStatus->setText("Fetching VNDB metadata…");
        linkMetadata->setEnabled(false); refreshMetadata->setEnabled(false); unlinkMetadata->setEnabled(false); metadataSearch->setEnabled(false);
        client->fetch(id, [&, id](const QJsonObject &data, const QByteArray &coverBytes, const QString &warning) {
            linkMetadata->setEnabled(true); metadataSearch->setEnabled(true);
            if (data.isEmpty()) { metadataStatus->setText(warning); updateMetadata(); return; }
            try {
                const auto oldId = g.metadata["id"].toString();
                autoMetadataQueued_.remove(g.id);
                library_->setMetadata(g.id, data); g.metadata = data;
                const auto path = metadataCoverPath(library_->dataRoot(), g.id);
                if (!coverBytes.isEmpty()) {
                    if (!saveMetadataCover(path, coverBytes)) metadataStatus->setText("Linked, but the cover could not be saved.");
                } else if (oldId != id) QFile::remove(path);
                metadataResults->clear(); metadataResults->hide(); linkMetadata->hide();
                invalidateCover(path); updateMetadata(); refresh();
                if (metadataStatus->text().isEmpty() || metadataStatus->text() == "Fetching VNDB metadata…")
                    metadataStatus->setText(warning.isEmpty() ? "VNDB metadata saved for offline use." : "Metadata saved. " + warning);
                else if (!warning.isEmpty()) metadataStatus->setText(metadataStatus->text() + '\n' + warning);
            } catch (const std::exception &e) { metadataStatus->setText(QString::fromUtf8(e.what())); updateMetadata(); }
        });
    };
    connect(metadataSearch, &QPushButton::clicked, &d, [&, client] {
        metadataSearch->setEnabled(false); metadataStatus->setText("Searching VNDB…");
        metadataResults->clear(); metadataResults->hide(); linkMetadata->hide();
        client->search(metadataQuery->text(), [&, client](const QJsonArray &hits, const QString &error) {
            metadataSearch->setEnabled(true);
            if (!error.isEmpty()) { metadataStatus->setText(error); return; }
            for (const auto &value : hits) {
                const auto hit = value.toObject(); auto label = hit["title"].toString();
                const auto alternate = hit["alttitle"].toString();
                if (!alternate.isEmpty() && alternate != label) label += " · " + alternate;
                label += " (" + hit["id"].toString() + ')';
                auto item = new QListWidgetItem(label, metadataResults); item->setData(Qt::UserRole, hit["id"].toString());
            }
            metadataStatus->setText(hits.isEmpty() ? "No VNDB matches. Try another title." : "Select the matching title, then link it.");
            if (!hits.isEmpty()) {
                metadataResults->setFixedHeight(qMin(140, 8 + hits.size() * 27));
                metadataResults->show(); metadataResults->setCurrentRow(0); linkMetadata->show();
            }
        });
    });
    connect(metadataQuery, &QLineEdit::returnPressed, metadataSearch, &QPushButton::click);
    connect(linkMetadata, &QPushButton::clicked, &d, [&] {
        if (auto item = metadataResults->currentItem()) fetchMetadata(item->data(Qt::UserRole).toString());
    });
    connect(metadataResults, &QListWidget::itemActivated, &d, [&](QListWidgetItem *item) {
        if (item) fetchMetadata(item->data(Qt::UserRole).toString());
    });
    connect(refreshMetadata, &QPushButton::clicked, &d, [&] { fetchMetadata(g.metadata["id"].toString()); });
    connect(unlinkMetadata, &QPushButton::clicked, &d, [&] {
        try {
            autoMetadataQueued_.remove(g.id);
            library_->setMetadata(g.id, {}); g.metadata = {};
            const auto path = metadataCoverPath(library_->dataRoot(), g.id); QFile::remove(path); invalidateCover(path);
            updateMetadata(); refresh(); metadataStatus->setText("VNDB link removed. Local game settings are unchanged.");
        } catch (const std::exception &e) { metadataStatus->setText(QString::fromUtf8(e.what())); }
    });
    updateMetadata();
    auto name = new QLineEdit(g.name, &d); auto exe = new QLineEdit(g.executable, &d); auto cwd = new QLineEdit(g.workingDirectory, &d);
    name->setObjectName("gameName");
    managePath(exe, "gameExecutable"); managePath(cwd, "gameWorkingDirectory");
    auto backend = backendBox(&d, g.backend); auto steamId = new QLineEdit(g.steamId, &d);
    backend->setObjectName("gameBackend"); steamId->setObjectName("gameSteamId");
    auto args = new QPlainTextEdit(g.arguments.join('\n'), &d); args->setPlaceholderText("One argument per line; spaces within a line are preserved."); args->setFixedHeight(80);
    args->setObjectName("gameArguments");
    args->setToolTip("Extra command-line options passed to the game, one argument per line.");
    setupForm->addRow("Display name", name);
    auto location = new QLabel(g.folder, &d); location->setWordWrap(true); location->setTextFormat(Qt::PlainText);
    auto relink = new QPushButton("Relink folder…", &d); relink->setObjectName("relinkFolderButton");
    relink->setEnabled(g.backend != "steam");
    relink->setToolTip(g.backend != "steam" ? "Relink and save immediately, keeping this game's settings." : "Steam shortcut paths must currently be updated in Steam.");
    connect(relink, &QPushButton::clicked, &d, [this, &g, exe, cwd, location, diagnosticsFolder, overviewExecutable, diagnosticsCwd, diagnosticsExecutable, &ensureSaved, &checkpointForm, &resettingField] {
        if (!ensureSaved()) return;
        relinkGame();
        const auto updated = library_->game(g.id);
        if (updated.folder != g.folder || updated.executable != g.executable || updated.workingDirectory != g.workingDirectory || updated.folderIdentity != g.folderIdentity) {
            g = updated; resettingField = true; exe->setText(g.executable); cwd->setText(g.workingDirectory); resettingField = false; location->setText(QFileInfo(g.folder).fileName()); location->setToolTip(g.folder);
            diagnosticsFolder->setText(g.folder); overviewExecutable->setText(QFileInfo(g.executable).fileName()); overviewExecutable->setToolTip(g.executable); diagnosticsCwd->setText(g.workingDirectory);
            diagnosticsExecutable->setText(g.executable); checkpointForm();
        }
    });
    auto recipeChoice = new QComboBox(&d); recipeChoice->setObjectName("matchingRecipes");
    auto applyMatchedRecipe = new QPushButton("Apply recipe…", &d); applyMatchedRecipe->setObjectName("applyMatchedRecipe");
    applyMatchedRecipe->setToolTip("Preview and apply immediately. Pending edits must be saved first.");
    auto recipeState = new QLabel("Current: " + recipeName +
        (g.recipeOverrides.isEmpty() ? QString() : " (Modified)"), &d);
    recipeState->setWordWrap(true); recipeState->setTextFormat(Qt::PlainText);
    try {
        const auto found = inspect(g.folder, library_->root()).executables;
        const auto selection = selectRecipe(library_->root(), g.folder, found,
            librarySettings["default_recipe"].toString());
        for (const auto &recipe : selection.matches) recipeChoice->addItem(recipe.name, recipe.id);
        recipeChoice->insertSeparator(recipeChoice->count());
        for (const auto &recipe : loadRecipes(library_->root()))
            if (recipeChoice->findData(recipe.id) < 0) recipeChoice->addItem(recipe.name + " (manual)", recipe.id);
        if (recipeChoice->findData(g.recipeId) >= 0) recipeChoice->setCurrentIndex(recipeChoice->findData(g.recipeId));
    } catch (const std::exception &e) { recipeChoice->addItem(QString::fromUtf8(e.what())); applyMatchedRecipe->setEnabled(false); }
    recipeState->setObjectName("currentRecipe");
    setupForm->addRow("Recipe", recipeChoice); setupForm->addRow("", recipeState);
    connect(applyMatchedRecipe, &QPushButton::clicked, &d, [&, recipeChoice, id = g.id] {
        if (!ensureSaved()) return;
        try {
            const auto selectedId = recipeChoice->currentData().toString();
            if (selectedId.isEmpty()) throw std::runtime_error("Choose a recipe.");
            const auto current = library_->game(id);
            const auto proposed = library_->previewRecipe(id, selectedId);
            const auto before = recipeSettingsSnapshot(current), after = recipeSettingsSnapshot(proposed);
            QStringList changes;
            QSet<QString> keys;
            for (auto it = before.begin(); it != before.end(); ++it) keys.insert(it.key());
            for (auto it = after.begin(); it != after.end(); ++it) keys.insert(it.key());
            for (const auto &key : keys) if (before[key] != after[key])
                changes.append(key + ": " + QString::fromUtf8(QJsonDocument(QJsonArray{before[key], after[key]}).toJson(QJsonDocument::Compact)));
            if (current.runner != proposed.runner) changes.append("installed runner: " + current.runner + " → " + proposed.runner);
            for (const auto &recipe : loadRecipes(library_->root())) if (recipe.id == selectedId &&
                recipe.tier != "general" && !recipeMatches(recipe, current.folder, inspect(current.folder, library_->root()).executables))
                changes.prepend("This recipe does not match the detected game files. You are choosing it manually.");
            const auto summary = (changes.isEmpty() ? "No effective settings change." : changes.join("\n")) +
                "\n\nThe existing prefix, save mappings and server link stay in place. A changed runner or new Winetricks request may change the prefix during a later confirmed Setup Prefix.";
            if (QMessageBox::question(&d, "Apply recipe?", summary, QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
            library_->applyRecipe(id, selectedId);
            d.accept(); refresh(); message("Recipe applied. Review the game's executable, runner and save paths before Play.");
        } catch (const std::exception &e) { QMessageBox::warning(&d, "Cannot apply recipe", QString::fromUtf8(e.what())); }
    });
    auto exportPreset = new QPushButton("Export recipe…", &d); exportPreset->setObjectName("exportGameRecipe");
    exportPreset->setToolTip("Exports saved settings. Pending edits must be saved first.");
    setupForm->addRow("", manageActions(setupTab, {applyMatchedRecipe}));
    connect(exportPreset, &QPushButton::clicked, &d, [&, id = g.id] {
        if (!ensureSaved()) return;
        try {
            const auto saved = library_->game(id);
            const auto proposedId = askPresetId(&d, "Export recipe", saved.name.toLower().replace(' ', '-') + "-custom", "Recipe ID");
            if (proposedId.isEmpty()) return;
            QStringList omissions;
            QJsonObject document;
            const auto recipes = loadRecipes(library_->root());
            const Recipe *parent = nullptr;
            for (const auto &recipe : recipes) if (recipe.id == saved.recipeId) { parent = &recipe; break; }
            document = gameRecipeDocument(saved, proposedId, library_->root(), parent, &omissions);
            const auto path = QFileDialog::getSaveFileName(&d, "Export recipe", proposedId + ".json", "JSON files (*.json)");
            if (path.isEmpty()) return;
            const auto bytes = QJsonDocument(document).toJson(QJsonDocument::Indented);
            QString destinationTier;
            for (const auto &tier : {"general", "games"})
                if (canonicalPath(QFileInfo(path).absolutePath()) == canonicalPath(recipeRoot(library_->root()) + '/' + tier))
                    destinationTier = QString::fromLatin1(tier);
            if (!destinationTier.isEmpty()) {
                if (QFileInfo(path).fileName() != proposedId + ".json")
                    throw std::runtime_error("A library recipe filename must match its recipe ID.");
                saveRecipe(library_->root(), destinationTier, bytes);
            } else {
                QSaveFile file(path);
                if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
                    throw std::runtime_error("Could not write recipe.");
            }
            QMessageBox::information(&d, "Recipe exported", "Saved a recipe for review.\n" + omissions.join("\n"));
        } catch (const std::exception &e) { QMessageBox::warning(&d, "Cannot export recipe", QString::fromUtf8(e.what())); }
    });
    setupForm->addRow("Executable", pathField(exe, &d, false, "Select game executable"));
    if (g.executable.isEmpty()) {
        auto choose = new QPushButton("Choose executable…", &d); choose->setObjectName("chooseGameExecutable");
        setupForm->addRow("", manageActions(setupTab, {choose}));
        connect(choose, &QPushButton::clicked, &d, [this, &d, id = g.id, &ensureSaved] { if (!ensureSaved()) return; d.reject(); chooseExecutable(id); });
    }
    location->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    location->setText(QFileInfo(g.folder).fileName()); location->setToolTip(g.folder);
    setupForm->addRow("Game folder", location);
    auto options = new QToolButton(setupTab); options->setObjectName("setupOptions"); options->setText("Additional options");
    options->setToolButtonStyle(Qt::ToolButtonTextBesideIcon); options->setArrowType(Qt::RightArrow); options->setCheckable(true);
    setupForm->addRow("", options);
    auto workingOptions = new QWidget(setupTab); auto workingForm = manageForm(workingOptions); workingForm->setContentsMargins(0, 0, 0, 0);
    workingForm->addRow("Working directory", pathField(cwd, &d, true, "Select working directory"));
    workingForm->addRow("", manageActions(workingOptions, {relink}));
    workingOptions->hide(); setupForm->addRow(workingOptions);
    connect(options, &QToolButton::toggled, workingOptions, [=](bool expanded) {
        workingOptions->setVisible(expanded); options->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
    });
    compatibilityForm->addRow("Backend", inheritedRow("backend", backend));
    auto runner = runnerBox(&d, g.runnerSelector.isEmpty() ? g.runner : g.runnerSelector, library_->root());
    runner->setObjectName("gameRunner"); runner->lineEdit()->setPlaceholderText("Global default");
    bool runnerEdited = false;
    connect(runner, &QComboBox::currentTextChanged, &d, [&] { runnerEdited = true; });
    auto locale = new QComboBox(&d); locale->setEditable(true);
    locale->setObjectName("gameLocale");
    locale->addItems({"", "ja_JP.UTF-8", "en_US.UTF-8"}); locale->setCurrentText(g.locale);
    auto requestedWinetricks = new QLineEdit(g.winetricks.join(", "), &d);
    requestedWinetricks->setObjectName("requestedWinetricks");
    requestedWinetricks->setPlaceholderText("None requested");
    requestedWinetricks->setToolTip("Comma-separated approved components. Saving requests them; Setup Prefix asks before installing. Removing a request does not uninstall it from the prefix.");
    auto effective = new QLabel(&d); effective->setObjectName("effectiveSetup");
    effective->setWordWrap(true); effective->setTextFormat(Qt::PlainText);
    auto updateEffective = [&, this] {
        if (backend->currentData() != "umu") {
            auto summary = backend->currentData() == "native" ? QString("Native Linux executable") : QString("Runner managed by Steam");
            if (!requestedWinetricks->text().trimmed().isEmpty()) summary += "\nClear Winetricks components to use this backend.";
            effective->setText(summary); return;
        }
        QString runnerSource, runnerValue = runnerChoice(runner).trimmed();
        if (!runnerValue.isEmpty()) runnerSource = (runnerEdited || (!resetKeys.contains("runner") && g.recipeOverrides.contains("runner"))) ? "Custom Proton" :
            g.recipeBase.value("runner").toString().isEmpty() ? "Global Proton" : "Recipe Proton";
        else {
            const auto libraryRunner = librarySettings["runner"].toString();
            if (!libraryRunner.isEmpty()) {
                runnerSource = "Library default Proton"; runnerValue = libraryRunner;
            } else {
                runnerValue = resolveRunnerSelector(library_->root(), "ge-proton-latest");
                runnerSource = "Latest installed GE-Proton";
            }
        }
        if (runnerValue.isEmpty()) { runnerSource = "Proton"; runnerValue = "choose at first Play"; }
        effective->setToolTip(runnerValue);
        if (QDir::isAbsolutePath(runnerValue)) runnerValue = QFileInfo(runnerValue).fileName();
        effective->setText("Recipe: " + recipeName +
                           "\n" + runnerSource + ": " + runnerValue +
                           "\nLocale: " + (locale->currentText().isEmpty() ? "System default" : locale->currentText()));
    };
    updateOrigins = [&] {
        const auto savedOverrides = g.json()["recipe_overrides"].toObject();
        for (auto it = originLabels.begin(); it != originLabels.end(); ++it) {
            const auto key = it.key();
            const bool custom = explicitEdits.contains(key) || (!resetKeys.contains(key) && savedOverrides.contains(key)) || g.recipeBase.isEmpty();
            const bool global = key == "runner" ? g.recipeBase.value(key).toString().isEmpty() : !g.recipeBase.contains(key);
            it.value()->setText(custom ? "Custom" : global ? "Global" : "Recipe");
            it.value()->setToolTip(custom ? "Per-game override" : global ? "Library or system default" : "Applied recipe, including inherited parent values");
            resetButtons[key]->setEnabled(custom && !g.recipeBase.isEmpty());
        }
    };
    resetField = [&](const QString &key) {
        resettingField = true;
        const auto value = g.recipeBase.value(key);
        if (key == "runner") { setRunnerChoice(runner, value.toString()); runnerEdited = false; }
        else if (key == "locale") locale->setCurrentText(value.toString() == "system" ? QString() : value.toString());
        else if (key == "backend") backend->setCurrentIndex(backend->findData(value.toString()));
        else if (key == "winetricks") { QStringList verbs; for (const auto &verb : value.toArray()) verbs.append(verb.toString()); requestedWinetricks->setText(verbs.join(", ")); }
        resettingField = false; explicitEdits.remove(key); resetKeys.insert(key); updateOrigins(); updateEffective();
    };
    const auto markCustom = [&](const QString &key) {
        if (resettingField) return;
        explicitEdits.insert(key); resetKeys.remove(key); updateOrigins(); updateEffective();
    };
    connect(runner, &QComboBox::currentTextChanged, &d, [&, markCustom] { markCustom("runner"); });
    connect(locale, &QComboBox::currentTextChanged, &d, [&, markCustom] { markCustom("locale"); });
    connect(backend, &QComboBox::currentIndexChanged, &d, [&, markCustom] { markCustom("backend"); });
    connect(requestedWinetricks, &QLineEdit::textChanged, &d, [&, markCustom] { markCustom("winetricks"); });
    auto prefix = new QLabel(library_->prefix(g.id), &d); prefix->setWordWrap(true); prefix->setTextInteractionFlags(Qt::TextSelectableByMouse);
    prefix->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto evidence = new QLabel(g.evidence, &d); evidence->setWordWrap(true); evidence->setTextFormat(Qt::PlainText);
    compatibilityForm->addRow("Proton version", inheritedRow("runner", runner)); compatibilityForm->addRow("Locale", inheritedRow("locale", locale));
    compatibilityForm->addRow("Winetricks components", inheritedRow("winetricks", requestedWinetricks));
    compatibilityForm->addRow("Effective setup", effective);
    connect(runner, &QComboBox::currentTextChanged, &d, updateEffective);
    connect(locale, &QComboBox::currentTextChanged, &d, updateEffective);
    connect(backend, &QComboBox::currentIndexChanged, &d, updateEffective);
    updateOrigins(); updateEffective();
    locale->lineEdit()->setPlaceholderText("System default");
    locale->setToolTip("Used by the game and patches. ja_JP.UTF-8 can fix garbled text in older Japanese installers.");
    diagnostic("Engine", g.engine);
    diagnosticsForm->addRow("Prefix", prefix); diagnosticsForm->addRow("Engine evidence", evidence);
    prefix->setTextFormat(Qt::PlainText);
    auto prepare = new QPushButton("Setup Prefix", &d); prepare->setObjectName("prepareGameButton");
    compatibilityForm->addRow("", manageActions(compatibilityTab, {prepare}));
    prepare->setEnabled(g.backend == "umu");
    prepare->setToolTip("Set up or repair the game's Windows environment without launching it. Play normally handles setup automatically. Uses saved settings and keeps saves.");
    connect(prepare, &QPushButton::clicked, &d, [this, &d, &ensureSaved] { if (!ensureSaved()) return; d.reject(); launch(true); });
    auto tools = new QWidget(advancedTab); auto toolsLayout = new QVBoxLayout(tools); toolsLayout->setContentsMargins(0, 0, 0, 0);
    toolsLayout->addWidget(manageHeading("One-time tools", tools));
    auto toolsRow = new QHBoxLayout;
    for (const auto &tool : {QString("winecfg"), QString("regedit")}) {
        auto action = new QPushButton(tool == "winecfg" ? "Wine configuration…" : "Registry editor…", &d);
        action->setObjectName(tool + "Button"); action->setEnabled(g.backend == "umu");
        action->setToolTip("Open with saved settings in this game's prefix. Other game operations wait until the tool closes.");
        toolsRow->addWidget(action);
        connect(action, &QPushButton::clicked, &d, [this, &d, tool, &ensureSaved] { if (!ensureSaved()) return; d.reject(); launch(false, tool); });
    }
    toolsRow->addStretch(); toolsLayout->addLayout(toolsRow);
    auto debug = new QPushButton("Launch with Wine debug", &d); debug->setObjectName("debugLaunchButton");
    debug->setEnabled(g.backend == "umu" && !g.installPending && QFileInfo(g.executable).isFile());
    debug->setToolTip("Capture Wine loader and exception traces in the next launch log (up to 1 MiB). Saved settings stay unchanged.");
    connect(debug, &QPushButton::clicked, &d, [this, &d, &ensureSaved] { if (!ensureSaved()) return; d.reject(); launch(false, {}, {}, false, true); });
    auto runExtra = new QPushButton("Apply patch…", &d); runExtra->setObjectName("runExtraButton");
    runExtra->setEnabled(g.backend == "umu");
    runExtra->setToolTip("Run a patch or installer using this game's saved Proton settings.");
    toolsLayout->addWidget(manageActions(tools, {debug}));
    connect(runExtra, &QPushButton::clicked, &d, [this, &d, &ensureSaved] { if (ensureSaved()) runExecutable(&d); });
    auto savesTab = new QWidget(&d); auto savesLayout = new QVBoxLayout(savesTab);
    savesLayout->setSpacing(10); savesLayout->setAlignment(Qt::AlignTop);
    savesLayout->addWidget(manageHeading("Save locations", savesTab));
    auto discoveryStatus = new QLabel(savesTab); discoveryStatus->setObjectName("saveDiscoveryStatus");
    discoveryStatus->setWordWrap(true); discoveryStatus->setTextFormat(Qt::PlainText);
    savesLayout->addWidget(discoveryStatus);
    auto serverLinkLabel = new QLabel("Server game link", savesTab);
    auto serverGameKey = new QLineEdit(savesTab); serverGameKey->setObjectName("serverGameKey");
    serverGameKey->setToolTip("Independent installations can use the same explicit key to share one server save state. P2P installations already share a stable default key.");
    try {
        const auto config = loadSaveConfig(*library_, g.id);
        serverGameKey->setText(config.serverGameKey);
        serverGameKey->setPlaceholderText(config.profileGameId);
        const bool serverMode = loadSaveServerConfig(*library_).enabled;
        serverLinkLabel->setVisible(serverMode); serverGameKey->setVisible(serverMode);
    } catch (const std::exception &) {
        serverLinkLabel->hide(); serverGameKey->hide();
    }
    savesLayout->addWidget(serverLinkLabel); savesLayout->addWidget(serverGameKey);
    QString committedServerLink = serverGameKey->text();
    auto mappingRow = new QHBoxLayout;
    auto mappingPath = new QLineEdit(savesTab); mappingPath->setObjectName("saveLocation");
    mappingPath->setPlaceholderText("Save folder or file, for example UserData");
    mappingPath->setToolTip("Type a path relative to this game, or Browse within its folder or Wine prefix. Save this change with the Manage dialog's Save button.");
    auto browseSave = new QPushButton("Browse…", savesTab);
    mappingRow->addWidget(mappingPath, 1); mappingRow->addWidget(browseSave);
    savesLayout->addLayout(mappingRow);
    auto candidateLabel = new QLabel("Possible save folders", savesTab);
    savesLayout->addWidget(candidateLabel);
    auto saveCandidates = new QListWidget(savesTab); saveCandidates->setObjectName("saveLocationCandidates");
    saveCandidates->setMaximumHeight(140);
    savesLayout->addWidget(saveCandidates);
    auto confirmedLabel = new QLabel("Confirmed locations", savesTab); savesLayout->insertWidget(1, confirmedLabel);
    auto confirmedLocations = new QListWidget(savesTab); confirmedLocations->setObjectName("confirmedSaveLocations");
    confirmedLocations->setMaximumHeight(100); savesLayout->insertWidget(2, confirmedLocations);
    auto addLocation = new QPushButton("Add", savesTab); addLocation->setObjectName("addSaveLocation");
    auto editLocation = new QPushButton("Edit", savesTab); editLocation->setObjectName("editSaveLocation");
    auto removeLocation = new QPushButton("Remove…", savesTab); removeLocation->setObjectName("removeSaveLocation");
    savesLayout->insertWidget(3, manageActions(savesTab, {addLocation, editLocation, removeLocation}));
    QList<SaveMapping> draftMappings;
    bool mappingsEdited = false;
    QJsonArray committedMappings;
    int editingMapping = -1;
    const auto mappingsDirty = [&] { return mappingsEdited || mappingPath->isModified(); };

    savesLayout->addSpacing(6); savesLayout->addWidget(manageHeading("Backup history", savesTab));
    auto snapshots = new QListWidget(savesTab); snapshots->setObjectName("saveSnapshots");
    snapshots->setMinimumHeight(80); snapshots->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    savesLayout->addWidget(snapshots, 1);
    auto snapshotsEmpty = new QLabel("No backups yet.", savesTab); snapshotsEmpty->setProperty("muted", true);
    savesLayout->addWidget(snapshotsEmpty);
    auto snapshotActions = new QHBoxLayout;
    auto restoreSnapshot = new QPushButton("Restore selected…", savesTab);
    restoreSnapshot->setObjectName("restoreSaveSnapshot");
    auto syncFromPeer = new QPushButton("Transfer saves…", savesTab); syncFromPeer->setObjectName("syncSavesFromPeer");
    auto undoPeerTransfer = new QPushButton("Undo last transfer…", savesTab);
    undoPeerTransfer->setObjectName("undoPeerSaveTransfer");
    auto resolveServer = new QPushButton("Resolve server saves…", savesTab);
    resolveServer->setObjectName("resolveServerSaves");
    snapshotActions->addWidget(restoreSnapshot); snapshotActions->addStretch();
    savesLayout->addLayout(snapshotActions);
    savesLayout->addWidget(manageHeading("Transfers", savesTab));
    auto transferActions = new QWidget(savesTab); auto transferLayout = new QGridLayout(transferActions);
    transferLayout->setContentsMargins(0, 0, 0, 0);
    transferLayout->addWidget(syncFromPeer, 0, 0); transferLayout->addWidget(undoPeerTransfer, 0, 1);
    transferLayout->addWidget(resolveServer, 1, 0, 1, 2, Qt::AlignLeft); transferLayout->setColumnStretch(2, 1);
    savesLayout->addWidget(transferActions);
    syncFromPeer->setEnabled(false); undoPeerTransfer->setEnabled(false); resolveServer->hide();
    auto saveMessage = new QLabel(savesTab); saveMessage->setWordWrap(true); saveMessage->setTextFormat(Qt::PlainText);
    savesLayout->addWidget(saveMessage);
    auto renderSnapshots = [this, snapshots, snapshotsEmpty, restoreSnapshot, id = g.id] {
        snapshots->clear();
        const auto entries = listSaveSnapshots(*library_, id);
        snapshots->setVisible(!entries.isEmpty()); snapshotsEmpty->setVisible(entries.isEmpty());
        restoreSnapshot->setEnabled(!entries.isEmpty());
        for (const auto &snapshot : entries) {
            const auto date = QDateTime::fromString(snapshot.created, Qt::ISODateWithMs);
            const auto localDate = date.isValid() ? QLocale().toString(date.toLocalTime(), QLocale::ShortFormat) : snapshot.created;
            auto reason = snapshot.reason;
            if (reason == "manual") reason = "Manual backup";
            else if (reason.startsWith("before restore ")) reason = "Before restore";
            else if (reason == "after play") reason = "After play";
            else if (reason == "before peer transfer") reason = "Before transfer";
            else if (reason == "before peer transfer undo") reason = "Before transfer undo";
            const auto size = QLocale().formattedDataSize(snapshot.bytes);
            auto item = new QListWidgetItem(localDate + " · " + QString::number(snapshot.files) +
                (snapshot.files == 1 ? " file · " : " files · ") + size + '\n' + reason, snapshots);
            item->setToolTip(snapshot.created + '\n' + snapshot.reason + '\n' + snapshot.id);
            item->setData(Qt::UserRole, snapshot.id);
        }
    };
    const auto displaySaveLocation = [this, g](const SaveMapping &mapping) {
        if (mapping.scope == "game") {
            auto folder = QDir(library_->root()).relativeFilePath(g.folder);
            if (folder == "." || folder == ".." || folder.startsWith("../"))
                folder = QFileInfo(g.folder).fileName();
            return '/' + QDir::cleanPath(folder + '/' + mapping.path);
        }
        const auto scope = mapping.scope == "appdata" ? "AppData" :
                           mapping.scope == "documents" ? "Documents" : "Prefix";
        return QString(scope) + ":/" + mapping.path;
    };
    const auto mappingArray = [](const QList<SaveMapping> &mappings) {
        QJsonArray values;
        for (const auto &mapping : mappings) values.append(QJsonObject{{"scope", mapping.scope}, {"path", mapping.path}});
        return values;
    };
    const auto flushMappingEdit = [&] {
        if (!mappingPath->isModified()) return;
        if (mappingPath->text().trimmed().isEmpty())
            throw std::runtime_error("Use Remove to stop backing up a confirmed location.");
        const auto mapping = saveMappingFromPath(*library_, g, mappingPath->text());
        auto proposed = draftMappings;
        if (editingMapping >= 0 && editingMapping < proposed.size()) proposed[editingMapping] = mapping;
        else proposed.append(mapping);
        auto config = loadSaveConfig(*library_, g.id);
        if (mappingArray(config.mappings) != committedMappings)
            throw std::runtime_error("Save locations changed outside this dialog. Reopen Manage before saving.");
        config.mappings = proposed;
        config.discoveryState = "identified"; config.discoverySource = "manual";
        validatedSaveConfig(*library_, g, config);
        draftMappings = proposed; mappingsEdited = true;
        if (editingMapping < 0) editingMapping = draftMappings.size() - 1;
        mappingPath->setModified(false);
    };
    auto renderSaveStatus = [&] {
        const auto config = loadSaveConfig(*library_, g.id);
        if (!mappingsDirty()) { draftMappings = config.mappings; committedMappings = mappingArray(config.mappings); }
        confirmedLocations->blockSignals(true); confirmedLocations->clear();
        for (const auto &mapping : draftMappings) {
            auto item = new QListWidgetItem(displaySaveLocation(mapping), confirmedLocations);
            item->setToolTip(item->text());
        }
        confirmedLabel->setVisible(!draftMappings.isEmpty()); confirmedLocations->setVisible(!draftMappings.isEmpty());
        if (!mappingPath->isModified()) {
            if (editingMapping < 0 || editingMapping >= draftMappings.size()) editingMapping = draftMappings.isEmpty() ? -1 : 0;
            confirmedLocations->setCurrentRow(editingMapping);
            mappingPath->setText(editingMapping < 0 ? QString() : displaySaveLocation(draftMappings[editingMapping]));
        }
        confirmedLocations->blockSignals(false);
        editLocation->setEnabled(editingMapping >= 0); removeLocation->setEnabled(editingMapping >= 0);
        saveCandidates->clear();
        const auto candidates = draftMappings.isEmpty() ? saveDiscoveryCandidates(*library_, g.id) : QList<SaveMapping>{};
        candidateLabel->setVisible(!candidates.isEmpty()); saveCandidates->setVisible(!candidates.isEmpty());
        for (const auto &candidate : candidates) new QListWidgetItem(displaySaveLocation(candidate), saveCandidates);
        discoveryStatus->setText(draftMappings.isEmpty() ? (candidates.isEmpty() ?
            "Not found — select a save folder or file. Novelty will check again after Play." :
            "Possible save locations found. Select one below, then press Save to confirm.") :
            QString::number(draftMappings.size()) + " confirmed save locations");
    };
    connect(confirmedLocations, &QListWidget::currentRowChanged, &d, [&](int row) {
        try { flushMappingEdit(); }
        catch (const std::exception &e) {
            confirmedLocations->blockSignals(true); confirmedLocations->setCurrentRow(editingMapping); confirmedLocations->blockSignals(false);
            saveMessage->setText(QString::fromUtf8(e.what())); return;
        }
        editingMapping = row;
        mappingPath->setText(row < 0 ? QString() : displaySaveLocation(draftMappings[row])); mappingPath->setModified(false);
        editLocation->setEnabled(row >= 0); removeLocation->setEnabled(row >= 0);
        renderSaveStatus();
    });
    connect(addLocation, &QPushButton::clicked, &d, [&] {
        try { flushMappingEdit(); renderSaveStatus(); }
        catch (const std::exception &e) { saveMessage->setText(QString::fromUtf8(e.what())); return; }
        confirmedLocations->blockSignals(true); confirmedLocations->setCurrentRow(-1); confirmedLocations->blockSignals(false);
        editingMapping = -1; mappingPath->clear(); mappingPath->setModified(false); mappingPath->setFocus();
        editLocation->setEnabled(false); removeLocation->setEnabled(false);
    });
    connect(editLocation, &QPushButton::clicked, mappingPath, [mappingPath] { mappingPath->setFocus(); mappingPath->selectAll(); });
    connect(removeLocation, &QPushButton::clicked, &d, [&] {
        const int row = confirmedLocations->currentRow(); if (row < 0) return;
        if (QMessageBox::question(&d, "Remove save location?",
            "Stop including this location in future backups? Files and existing snapshots will be kept. The change takes effect when you Save.",
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
        draftMappings.removeAt(row); mappingsEdited = true; editingMapping = -1; mappingPath->setModified(false);
        renderSaveStatus();
    });
    try {
        renderSnapshots(); renderSaveStatus();
        const bool serverMode = loadSaveServerConfig(*library_).enabled;
        syncFromPeer->setEnabled(!serverMode);
        undoPeerTransfer->setEnabled(!serverMode && QFileInfo::exists(library_->gamePath(g.id, "save-transfer-undo.json")));
        resolveServer->setVisible(serverMode && library_->status(g) == "Save conflict");
        if (serverMode) saveMessage->setText("Automatic server sync is enabled. Peer save transfer is available when it is turned off in Settings.");
    } catch (const std::exception &e) { saveMessage->setText(QString::fromUtf8(e.what())); }
    connect(saveCandidates, &QListWidget::currentItemChanged, &d, [mappingPath, saveMessage](QListWidgetItem *item) {
        if (!item) return;
        mappingPath->setText(item->text());
        mappingPath->setModified(true);
        saveMessage->clear();
    });
    connect(browseSave, &QPushButton::clicked, &d, [&, mappingPath, displaySaveLocation] {
        QMenu choices(&d);
        auto folder = choices.addAction("Select folder…");
        choices.addAction("Select file…");
        auto selected = choices.exec(browseSave->mapToGlobal(QPoint(0, browseSave->height())));
        if (!selected) return;
        const auto chosen = selected == folder ?
            QFileDialog::getExistingDirectory(&d, "Choose save folder", g.folder) :
            QFileDialog::getOpenFileName(&d, "Choose save file", g.folder);
        if (chosen.isEmpty()) return;
        try {
            mappingPath->setText(displaySaveLocation(saveMappingFromPath(*library_, g, chosen)));
            mappingPath->setModified(true); saveMessage->clear();
        } catch (const std::exception &e) { saveMessage->setText(QString::fromUtf8(e.what())); }
    });
    auto editedSaveMappings = [&]() -> std::optional<SaveConfig> {
        if (!mappingsDirty() && !serverGameKey->isModified()) return std::nullopt;
        flushMappingEdit();
        auto config = loadSaveConfig(*library_, g.id);
        if (mappingsEdited && mappingArray(config.mappings) != committedMappings)
            throw std::runtime_error("Save locations changed outside this dialog. Reopen Manage before saving.");
        if (serverGameKey->isModified() && config.serverGameKey != committedServerLink)
            throw std::runtime_error("Server game link changed outside this dialog. Reopen Manage before saving.");
        if (serverGameKey->isModified()) config.serverGameKey = serverGameKey->text().trimmed();
        if (mappingsEdited) {
            config.mappings = draftMappings;
            config.discoveryState = draftMappings.isEmpty() ? "searching" : "identified";
            config.discoverySource = draftMappings.isEmpty() ? QString() : "manual";
        }
        return config;
    };
    connect(syncFromPeer, &QPushButton::clicked, &d, [&, renderSnapshots, renderSaveStatus] {
        try {
            if (mappingsDirty() || serverGameKey->isModified()) { saveMessage->setText("Save location changes before transferring saves."); return; }
            syncSavesFromPeer(g.id, &d);
            renderSnapshots(); renderSaveStatus();
            undoPeerTransfer->setEnabled(QFileInfo::exists(library_->gamePath(g.id, "save-transfer-undo.json")));
            saveMessage->clear();
        } catch (const std::exception &e) { saveMessage->setText(QString::fromUtf8(e.what())); }
    });
    connect(undoPeerTransfer, &QPushButton::clicked, &d, [&, renderSnapshots, renderSaveStatus] {
        if (mappingsDirty() || serverGameKey->isModified()) { saveMessage->setText("Save location changes before undoing a transfer."); return; }
        try {
            const auto root = library_->root(), id = g.id;
            auto check = std::async(std::launch::async, [root, id] {
                Library worker(root); return peerTransferUndo(worker, id);
            });
            RemovalProgress checking(&d); checking.setWindowTitle("Checking transfer Undo");
            auto checkingLayout = new QVBoxLayout(&checking);
            checkingLayout->addWidget(new QLabel("Verifying the saved Undo point and current progress…", &checking));
            QTimer checkPoll; checkPoll.setInterval(60);
            connect(&checkPoll, &QTimer::timeout, &checking, [&] {
                if (check.wait_for(std::chrono::seconds(0)) == std::future_status::ready) checking.accept();
            });
            checkPoll.start(); checking.exec(); checkPoll.stop();
            const auto undo = check.get();
            if (undo.rollbackSnapshotId.isEmpty()) { saveMessage->setText("No transfer Undo is available."); return; }
            const auto warning = undo.liveChanged ?
                "Current saves changed since the transfer. Novelty will keep them in Backup history, then restore the state from before the transfer. Continue?" :
                "Restore the saves from before the last peer transfer?";
            if (QMessageBox::question(&d, "Undo last transfer?", warning,
                                      QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
            auto work = std::async(std::launch::async, [root, id, preserveChanged = undo.liveChanged] {
                Library worker(root); undoPeerSaveTransfer(worker, id, preserveChanged);
            });
            RemovalProgress restoring(&d); restoring.setWindowTitle("Undoing peer transfer");
            auto restoringLayout = new QVBoxLayout(&restoring);
            restoringLayout->addWidget(new QLabel("Restoring the saved pre-transfer state…", &restoring));
            QTimer restorePoll; restorePoll.setInterval(60);
            connect(&restorePoll, &QTimer::timeout, &restoring, [&] {
                if (work.wait_for(std::chrono::seconds(0)) == std::future_status::ready) restoring.accept();
            });
            restorePoll.start(); restoring.exec(); restorePoll.stop(); work.get();
            renderSnapshots(); renderSaveStatus(); undoPeerTransfer->setEnabled(false);
            saveMessage->setText("The prior saves were restored. Any changed progress was kept in Backup history.");
        } catch (const std::exception &e) { saveMessage->setText(QString::fromUtf8(e.what())); }
    });
    connect(resolveServer, &QPushButton::clicked, &d, [&, renderSnapshots, renderSaveStatus] {
        if (mappingPath->isModified() || serverGameKey->isModified()) { saveMessage->setText("Save the new location or server link before resolving server saves."); return; }
        try {
            const auto config = loadSaveServerConfig(*library_);
            const auto root = library_->root(), id = g.id;
            auto check = std::async(std::launch::async, [root, id, config] {
                Library worker(root); return reviewServerSaveConflict(worker, id, config);
            });
            RemovalProgress checking(&d); checking.setWindowTitle("Checking server saves");
            auto checkingLayout = new QVBoxLayout(&checking);
            checkingLayout->addWidget(new QLabel("Checking current local files and the server revision…", &checking));
            QTimer checkPoll; checkPoll.setInterval(60);
            connect(&checkPoll, &QTimer::timeout, &checking, [&] {
                if (check.wait_for(std::chrono::seconds(0)) == std::future_status::ready) checking.accept();
            });
            checkPoll.start(); checking.exec(); checkPoll.stop();
            const auto preview = check.get();
            QMessageBox choice(&d);
            choice.setWindowTitle("Resolve server saves");
            choice.setIcon(QMessageBox::Warning);
            choice.setText("Choose which complete save state to keep for " + g.name + ".");
            choice.setInformativeText("Local: " + QString::number(preview.verifiedLive["files"].toInt()) +
                " files. Server revision " + QString::number(preview.remote.revision) + ": " +
                QString::number(preview.remote.files) + " files" +
                (preview.remote.revision > 0 && preview.remote.files == 0 ? " (committed empty state)" : "") +
                ". The replaced local state stays in Backup history. The choice is checked again before anything changes.");
            auto useLocal = choice.addButton("Keep local saves", QMessageBox::AcceptRole);
            auto useServer = choice.addButton("Use server saves", QMessageBox::DestructiveRole);
            useServer->setEnabled(preview.remoteCompatible);
            if (!preview.remoteCompatible) choice.setInformativeText(choice.informativeText() + "\n" + preview.remoteIssue);
            choice.addButton(QMessageBox::Cancel);
            choice.exec();
            if (choice.clickedButton() != useLocal && choice.clickedButton() != useServer) return;
            const bool local = choice.clickedButton() == useLocal;
            auto work = std::async(std::launch::async, [root, id, config, preview, local] {
                Library worker(root); resolveServerSaveConflict(worker, id, config, preview, local);
            });
            RemovalProgress resolving(&d); resolving.setWindowTitle("Resolving server saves");
            auto resolvingLayout = new QVBoxLayout(&resolving);
            resolvingLayout->addWidget(new QLabel("Verifying and applying the chosen save state…", &resolving));
            QTimer resolvePoll; resolvePoll.setInterval(60);
            connect(&resolvePoll, &QTimer::timeout, &resolving, [&] {
                if (work.wait_for(std::chrono::seconds(0)) == std::future_status::ready) resolving.accept();
            });
            resolvePoll.start(); resolving.exec(); resolvePoll.stop(); work.get();
            renderSnapshots(); renderSaveStatus(); resolveServer->hide();
            saveMessage->setText("Chosen saves accepted by the server. Replaced local progress remains in Backup history.");
            refresh();
        } catch (const std::exception &e) { saveMessage->setText(QString::fromUtf8(e.what())); }
    });
    connect(restoreSnapshot, &QPushButton::clicked, &d, [&, renderSnapshots, renderSaveStatus] {
        if (mappingsDirty() || serverGameKey->isModified()) { saveMessage->setText("Save location changes before restoring."); return; }
        const auto item = snapshots->currentItem(); if (!item) { saveMessage->setText("Select a snapshot first."); return; }
        if (QMessageBox::question(&d, "Restore saves?", "Restore the selected snapshot? Novelty will first make a verified backup of the current mapped saves.",
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
        try {
            const auto root = library_->root(), id = g.id, snapshotId = item->data(Qt::UserRole).toString();
            auto work = std::async(std::launch::async, [root, id, snapshotId] {
                Library worker(root); restoreSaveSnapshot(worker, id, snapshotId);
            });
            RemovalProgress progress(&d); progress.setWindowTitle("Restoring saves");
            auto progressLayout = new QVBoxLayout(&progress);
            progressLayout->addWidget(new QLabel("Verifying and restoring mapped saves…", &progress)); progress.resize(420, 100);
            QTimer poll; poll.setInterval(60);
            connect(&poll, &QTimer::timeout, &progress, [&] {
                if (work.wait_for(std::chrono::seconds(0)) == std::future_status::ready) progress.accept();
            });
            poll.start(); progress.exec(); poll.stop(); work.get();
            renderSnapshots(); renderSaveStatus(); saveMessage->setText("Saves restored. The replaced state was kept as a snapshot.");
        } catch (const std::exception &e) { saveMessage->setText(QString::fromUtf8(e.what())); }
    });
    auto savesScroll = manageScroll(savesTab, &d);
    auto umuSelector = new QLineEdit(g.umuLauncher, advancedTab); umuSelector->setObjectName("gameUmuLauncher");
    umuSelector->setPlaceholderText("Library default");
    umuSelector->setToolTip("Override the helper that launches Proton. Leave blank for the library default, or enter an umu version or absolute executable path.");
    auto umuGameId = new QLineEdit(g.umuGameId, advancedTab); umuGameId->setObjectName("gameUmuGameId");
    umuGameId->setPlaceholderText("umu-default");
    umuGameId->setToolTip("Game identifier used by umu to select compatibility fixes. Leave blank for generic defaults.");
    auto gameStore = new QLineEdit(g.store, advancedTab); gameStore->setObjectName("gameStore");
    gameStore->setPlaceholderText("None");
    gameStore->setToolTip("Selects store-specific compatibility fixes together with the umu game ID, for example gog or egs. Leave blank unless a recipe or known fix needs it.");
    advancedForm->addRow("Arguments", args);
    QStringList lines; for (auto it = g.environment.begin(); it != g.environment.end(); ++it) lines.append(it.key() + '=' + it.value());
    auto env = new QPlainTextEdit(lines.join('\n'), &d); env->setObjectName("gameEnvironment"); env->setFixedHeight(96);
    env->setPlaceholderText("KEY=value, one per line");
    env->setToolTip("DLL overrides use WINEDLLOVERRIDES. Enter one KEY=value per line.");
    advancedForm->addRow("Environment", env);
    advancedForm->addRow("umu launcher", umuSelector); advancedForm->addRow("umu game ID", umuGameId);
    advancedForm->addRow("Store", gameStore); advancedForm->addRow("Steam launch ID", steamId);
    advancedForm->addRow("", manageActions(advancedTab, {exportPreset}));
    advancedLayout->addSpacing(12); advancedLayout->addWidget(tools); advancedLayout->addStretch();
    auto log = new QPlainTextEdit(&d); log->setReadOnly(true); QFile file(library_->gamePath(g.id, "launch.log"));
    if (file.open(QIODevice::ReadOnly)) log->setPlainText(QString::fromUtf8(file.read(1024 * 1024)));
    else log->setPlainText("No launch log yet.");
    try {
        const auto operation = readJson(library_->gamePath(g.id, "extra-launch.json"));
        if (!operation.isEmpty()) log->appendPlainText("\nLast one-time executable operation:\n" + QString::fromUtf8(QJsonDocument(operation).toJson()));
    } catch (const std::exception &e) { log->appendPlainText("\nCannot read the one-time operation record: " + QString::fromUtf8(e.what())); }
    log->setObjectName("launchLog"); log->setMinimumHeight(200);
    log->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont)); log->setLineWrapMode(QPlainTextEdit::NoWrap);
    log->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    diagnosticsLayout->addWidget(manageHeading("Launch log", diagnosticsTab)); diagnosticsLayout->addWidget(log, 1);
    auto exportReport = new QPushButton("Export diagnostic report…", &d); exportReport->setObjectName("exportDiagnosticButton");
    exportReport->setToolTip("Save the game status, setup/operation state and current launch log as readable JSON. Review paths and log output before sharing.");
    diagnosticsLayout->addWidget(exportReport, 0, Qt::AlignLeft);
    connect(exportReport, &QPushButton::clicked, &d, [this, &d, id = g.id] {
        const auto destination = QFileDialog::getSaveFileName(&d, "Export diagnostic report", QDir::home().filePath("novelty-" + id + "-diagnostic.json"), "JSON report (*.json)");
        if (destination.isEmpty()) return;
        try {
            const auto payload = QJsonDocument(diagnosticReport(*library_, id)).toJson(QJsonDocument::Indented);
            QSaveFile report(destination);
            if (!report.open(QIODevice::WriteOnly) || report.write(payload) != payload.size() || !report.commit())
                throw std::runtime_error(("Cannot save diagnostic report: " + report.errorString()).toStdString());
            message("Diagnostic report saved to " + destination);
        } catch (const std::exception &e) { QMessageBox::warning(&d, "Cannot export report", QString::fromUtf8(e.what())); }
    });
    auto last = readJson(library_->gamePath(g.id, "status.json")); auto error = new QLabel(last["message"].toString(), &d);
    error->setWordWrap(true); error->setTextFormat(Qt::PlainText);
    error->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    error->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    error->setStyleSheet("color: #edb2b2; padding: 6px;");
    auto errorPanel = manageScroll(error, diagnosticsTab); errorPanel->setMaximumHeight(96); errorPanel->setMinimumHeight(56);
    diagnosticsLayout->insertWidget(0, errorPanel);
    error->setObjectName("manageError"); errorPanel->setVisible(!error->text().isEmpty());
    tabs->addTab(overviewScroll, "Overview");
    tabs->addTab(manageScroll(setupTab, &d), "Setup");
    tabs->addTab(statisticsScroll, "Playtime");
    tabs->addTab(savesScroll, "Saves");
    tabs->addTab(manageScroll(compatibilityTab, &d), "Compatibility");
    tabs->addTab(manageScroll(advancedTab, &d), "Advanced");
    tabs->addTab(manageScroll(diagnosticsTab, &d), "Diagnostics");
    auto bottom = new QHBoxLayout; auto remove = new QPushButton("Remove game…", &d); remove->setObjectName("removeGameButton");
    auto addToSteam = new QPushButton("Add to Steam", &d); addToSteam->setObjectName("addToSteamButton");
    addToSteam->setEnabled(g.backend == "umu" && !g.executable.isEmpty() && !g.installPending);
    addToSteam->setToolTip("Add a non-Steam shortcut that launches this saved game through Novelty.");
    const auto removalIssue = library_->removalIssue(g);
    remove->setEnabled(removalIssue.isEmpty()); remove->setToolTip(removalIssue);
    auto removalNote = new QLabel(removalIssue, &d); removalNote->setWordWrap(true); layout->addWidget(removalNote);
    removalNote->setVisible(!removalIssue.isEmpty());
    remove->setStyleSheet("QPushButton { color: #edb2b2; border-color: #865459; } QPushButton:hover { background: #4b2934; }"
        "QPushButton:disabled { color: #77899f; border-color: #2a3b51; } QPushButton:focus { border-color: #71b0e0; }");
    setupForm->addRow("", manageActions(setupTab, {runExtra, addToSteam}));
    layout->addSpacing(4);
    bottom->addWidget(remove); bottom->addStretch();
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &d); bottom->addWidget(buttons); layout->addLayout(bottom);
    buttons->button(QDialogButtonBox::Save)->setStyleSheet("QPushButton { background: #315f87; border-color: #4c80aa; } QPushButton:hover { background: #3e729e; } QPushButton:disabled { background: #1b2c43; border-color: #2a3b51; } QPushButton:focus { border-color: #71b0e0; }");
    d.setStyleSheet("QListWidget#saveSnapshots::item { padding: 6px 4px; } QPlainTextEdit#launchLog { font-family: monospace; }"
        "QLineEdit:disabled, QComboBox:disabled, QPlainTextEdit:disabled { color: #77899f; background: #102036; border-color: #24354a; }"
        "QLabel:disabled { color: #77899f; }");
    const auto updateBackendControls = [&] {
        const bool proton = backend->currentData() == "umu", steam = backend->currentData() == "steam";
        for (const auto &key : {QString("runner"), QString("winetricks")}) {
            const bool enabled = proton || (key == "winetricks" && !requestedWinetricks->text().trimmed().isEmpty());
            auto row = originLabels[key]->parentWidget(); row->setEnabled(enabled);
            if (auto label = compatibilityForm->labelForField(row)) label->setEnabled(enabled);
        }
        auto localeRow = originLabels["locale"]->parentWidget(); localeRow->setEnabled(!steam);
        if (auto label = compatibilityForm->labelForField(localeRow)) label->setEnabled(!steam);
        for (QWidget *field : QList<QWidget *>{umuSelector, umuGameId, gameStore, steamId, args, env}) {
            const bool enabled = field == steamId ? steam : field == args || field == env ? !steam : proton;
            field->setEnabled(enabled);
            if (auto label = advancedForm->labelForField(field)) label->setEnabled(enabled);
        }
        tools->setEnabled(proton);
        prepare->setEnabled(proton); runExtra->setEnabled(proton);
        for (auto action : tools->findChildren<QPushButton *>()) action->setEnabled(proton &&
            (action != debug || (!g.installPending && QFileInfo(exe->text()).isFile())));
        addToSteam->setEnabled(proton && !exe->text().isEmpty() && !g.installPending);
    };
    connect(backend, &QComboBox::currentIndexChanged, &d, updateBackendControls);
    connect(requestedWinetricks, &QLineEdit::textChanged, &d, updateBackendControls);
    connect(exe, &QLineEdit::textChanged, &d, updateBackendControls);
    updateBackendControls();
    for (auto form : {setupForm, compatibilityForm, advancedForm}) {
        for (int i = 0; i < form->rowCount(); ++i) {
            auto labelItem = form->itemAt(i, QFormLayout::LabelRole), fieldItem = form->itemAt(i, QFormLayout::FieldRole);
            auto label = labelItem ? qobject_cast<QLabel *>(labelItem->widget()) : nullptr;
            auto field = fieldItem ? fieldItem->widget() : nullptr;
            if (label && field) (field->focusProxy() ? field->focusProxy() : field)->setAccessibleName(label->text());
        }
    }
    connect(remove, &QPushButton::clicked, &d, [this, &d, &g] { removeGame(g.id, &d); });
    connect(addToSteam, &QPushButton::clicked, &d, [this, &d, &g, &ensureSaved] {
        if (!ensureSaved()) return;
        try {
            const auto userdata = QDir::homePath() + "/.local/share/Steam/userdata";
            QStringList accounts;
            for (const auto &account : QDir(userdata).entryInfoList(QDir::Dirs | QDir::NoSymLinks | QDir::NoDotAndDotDot, QDir::Name)) {
                bool numeric = !account.fileName().isEmpty();
                for (const auto ch : account.fileName()) numeric &= ch.isDigit();
                if (numeric && QFileInfo(account.absoluteFilePath() + "/config").isDir()) accounts.append(account.fileName());
            }
            if (accounts.isEmpty()) throw std::runtime_error("No Steam user profile was found. Sign in to Steam once, then retry.");
            QString account = accounts.first();
            if (accounts.size() > 1) {
                QDialog choose(&d); choose.setWindowTitle("Steam account");
                auto select = new QVBoxLayout(&choose);
                select->addWidget(new QLabel("Add this shortcut to which Steam account?", &choose));
                auto choices = new QComboBox(&choose); choices->addItems(accounts); select->addWidget(choices);
                auto actions = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &choose);
                select->addWidget(actions);
                connect(actions, &QDialogButtonBox::accepted, &choose, &QDialog::accept);
                connect(actions, &QDialogButtonBox::rejected, &choose, &QDialog::reject);
                if (choose.exec() != QDialog::Accepted) return;
                account = choices->currentText();
            }
            const auto path = userdata + '/' + account + "/config/shortcuts.vdf";
            const auto packagedLauncher = QDir(QCoreApplication::applicationDirPath()).absoluteFilePath("../Novelty");
            const auto launcher = QFileInfo(packagedLauncher).isFile() && QFileInfo(packagedLauncher).isExecutable() ?
                                  canonicalPath(packagedLauncher) : QCoreApplication::applicationFilePath();
            const auto result = addSteamShortcut(*library_, library_->game(g.id), path, launcher);
            QMessageBox::information(&d, "Steam shortcut", result.added ?
                "Added to Steam. Restart Steam to load the new shortcut. It will launch this game through Novelty's saved settings." :
                "This game already has a Novelty shortcut in that Steam account.");
        } catch (const std::exception &e) { QMessageBox::warning(&d, "Cannot add to Steam", QString::fromUtf8(e.what())); }
    });
    connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    saveChanges = [&](bool close) -> bool {
        try {
            if (library_->busy(g.id)) throw std::runtime_error("Settings are read-only while this game is busy or needs recovery.");
            auto edited = g;
            const auto current = library_->game(g.id);
            auto beforeSettings = g.json(), currentSettings = current.json();
            beforeSettings.remove("metadata"); currentSettings.remove("metadata");
            if (beforeSettings != currentSettings) throw std::runtime_error("Settings changed outside this dialog. Reopen Manage before saving.");
            edited.metadata = current.metadata;
            edited.name = name->text().trimmed(); edited.executable = exe->text(); edited.workingDirectory = cwd->text();
            if (resetKeys.contains("runner")) edited.selectRunner({});
            else if (runnerEdited) edited.selectRunner(runnerChoice(runner));
            edited.locale = locale->currentText(); edited.backend = backend->currentData().toString(); edited.steamId = steamId->text().trimmed();
            const auto launcher = umuSelector->text().trimmed(), gameId = umuGameId->text().trimmed();
            if (!launcher.isEmpty() && !QDir::isAbsolutePath(launcher) &&
                !QRegularExpression("^umu-(latest|[0-9]+(?:[.][0-9]+)*)$").match(launcher).hasMatch())
                throw std::runtime_error("Choose a managed umu selector or an absolute launcher path.");
            if (!gameId.isEmpty() && !QRegularExpression("^[A-Za-z0-9_-]{1,80}$").match(gameId).hasMatch())
                throw std::runtime_error("umu game IDs may contain letters, digits, underscores and dashes (up to 80 characters).");
            if (edited.umuLauncher != launcher) {
                edited.umuLauncher = launcher; edited.umuResolved = launcher.isEmpty() ? QString() : resolveUmuSelector(library_->root(), launcher);
            }
            edited.umuGameId = gameId; edited.store = gameStore->text().trimmed();
            edited.winetricks.clear();
            for (const auto &entry : requestedWinetricks->text().split(',', Qt::SkipEmptyParts)) {
                const auto verb = entry.trimmed();
                if (verb.isEmpty()) continue;
                if (!edited.winetricks.contains(verb)) edited.winetricks.append(verb);
            }
            validateWinetricks(edited.winetricks);
            if (!edited.winetricks.isEmpty() && edited.backend != "umu")
                throw std::runtime_error("Winetricks components require the umu backend.");
            edited.arguments = args->toPlainText().split('\n', Qt::SkipEmptyParts); edited.environment.clear();
            for (auto line : env->toPlainText().split('\n', Qt::SkipEmptyParts)) {
                const int pos = line.indexOf('='); if (pos <= 0) throw std::runtime_error("Environment entries must use KEY=value.");
                edited.environment.insert(line.left(pos).trimmed(), line.mid(pos + 1));
            }
            const auto effectiveSettings = recipeSettingsSnapshot(edited);
            for (const auto &key : explicitEdits) if (key != "runner") edited.recipeOverrides[key] = effectiveSettings[key];
            for (const auto &key : resetKeys) edited.recipeOverrides.remove(key);
            if (auto installer = d.findChild<QLineEdit *>("pendingInstaller")) edited.installer = installer->text().trimmed();
            const auto saveConfig = editedSaveMappings();
            const bool savePathChanged = mappingsEdited;
            const bool serverLinkChanged = serverGameKey->isModified();
            library_->save(edited, saveConfig ? &*saveConfig : nullptr);
            g = library_->game(g.id);
            overviewTitle->setText(g.name); overviewExecutable->setText(QFileInfo(g.executable).fileName()); overviewExecutable->setToolTip(g.executable);
            diagnosticsExecutable->setText(g.executable); diagnosticsCwd->setText(g.workingDirectory);
            recipeState->setText("Current: " + recipeName + (g.recipeOverrides.isEmpty() ? QString() : " (Modified)"));
            mappingPath->setModified(false); serverGameKey->setModified(false);
            committedServerLink = serverGameKey->text();
            mappingsEdited = false; explicitEdits.clear(); resetKeys.clear(); runnerEdited = false;
            renderSaveStatus(); updateOrigins(); updateEffective();
            if (savePathChanged && !loadSaveConfig(*library_, g.id).mappings.isEmpty()) {
                const auto root = library_->root(), id = g.id;
                auto work = std::async(std::launch::async, [root, id] {
                    Library worker(root); return createSaveSnapshot(worker, id);
                });
                RemovalProgress progress(this); progress.setWindowTitle("Checking saved progress");
                auto progressLayout = new QVBoxLayout(&progress);
                progressLayout->addWidget(new QLabel("Verifying the selected save location…", &progress));
                progress.resize(420, 100);
                QTimer poll; poll.setInterval(60);
                connect(&poll, &QTimer::timeout, &progress, [&] {
                    if (work.wait_for(std::chrono::seconds(0)) == std::future_status::ready) progress.accept();
                });
                poll.start(); progress.exec(); poll.stop();
                try { work.get(); }
                catch (const std::exception &e) {
                    if (!QString::fromUtf8(e.what()).startsWith("No saved data yet")) {
                        const auto issue = "Save location was saved, but progress could not be captured: " + QString::fromUtf8(e.what());
                        library_->recordStatus(g.id, "Save needs attention", issue); message(issue);
                    }
                }
            }
            if ((savePathChanged || serverLinkChanged) && library_->status(library_->game(g.id)) != "Save needs attention") {
                try {
                    if (loadSaveServerConfig(*library_).enabled) {
                        library_->recordStatus(g.id, "Sync pending", "Checking updated save settings with the server.");
                        QTimer::singleShot(0, this, [this] { retryPendingServerSaves(); });
                    }
                } catch (const std::exception &) { /* Settings remain available for review. */ }
            }
            checkpointForm();
            if (close) d.accept();
            return true;
        } catch (const std::exception &e) { QMessageBox::warning(&d, "Cannot save", QString::fromUtf8(e.what())); return false; }
    };
    connect(buttons, &QDialogButtonBox::accepted, &d, [&] { saveChanges(true); });
    for (const auto &field : QList<QPair<QString, QLineEdit *>>{{"executable", exe}, {"working_directory", cwd},
        {"umu_launcher", umuSelector}, {"umu_game_id", umuGameId}, {"store", gameStore}, {"steam_id", steamId}})
        connect(field.second, &QLineEdit::textChanged, &d, [markCustom, key = field.first] { markCustom(key); });
    connect(args, &QPlainTextEdit::textChanged, &d, [markCustom] { markCustom("arguments"); });
    connect(env, &QPlainTextEdit::textChanged, &d, [markCustom] { markCustom("environment"); });
    const auto formState = [&] {
        QStringList edits = explicitEdits.values(), resets = resetKeys.values(); edits.sort(); resets.sort();
        QJsonObject state{{"name", name->text()}, {"executable", exe->text()}, {"cwd", cwd->text()},
            {"backend", backend->currentData().toString()}, {"runner", runnerChoice(runner)}, {"locale", locale->currentText()},
            {"winetricks", requestedWinetricks->text()}, {"arguments", args->toPlainText()}, {"environment", env->toPlainText()},
            {"umu", umuSelector->text()}, {"gameid", umuGameId->text()}, {"store", gameStore->text()}, {"steamid", steamId->text()},
            {"mappings", mappingArray(draftMappings)}, {"mapping_edit", mappingPath->isModified() ? mappingPath->text() : QString()},
            {"mapping_modified", mappingPath->isModified()}, {"server_link", serverGameKey->text()},
            {"custom", QJsonArray::fromStringList(edits)}, {"reset", QJsonArray::fromStringList(resets)}};
        if (auto installer = d.findChild<QLineEdit *>("pendingInstaller")) state["installer"] = installer->text();
        return QJsonDocument(state).toJson(QJsonDocument::Compact);
    };
    QByteArray savedFormState = formState();
    checkpointForm = [&] { savedFormState = formState(); };
    hasPending = [&] { return formState() != savedFormState; };
    ensureSaved = [&] {
        if (library_->busy(g.id)) { QMessageBox::warning(&d, "Read-only", "Wait until the operation finishes or recovery is complete."); return false; }
        if (!hasPending()) return true;
        QMessageBox prompt(QMessageBox::Question, "Unsaved changes", "Save pending changes before continuing?", QMessageBox::Save | QMessageBox::Cancel, &d);
        prompt.setObjectName("manageUnsavedChanges"); prompt.setDefaultButton(QMessageBox::Cancel);
        return prompt.exec() == QMessageBox::Save && saveChanges(false);
    };
    const QList<QWidget *> saveActions{browseSave, addLocation, editLocation, removeLocation, restoreSnapshot, syncFromPeer, undoPeerTransfer, resolveServer};
    const auto updateDetails = [&] {
        const auto latest = library_->game(g.id);
        QStringList environment; for (auto it = latest.environment.begin(); it != latest.environment.end(); ++it) environment.append(it.key() + '=' + it.value());
        const QMap<QString, QString> details{{"Game folder", latest.folder}, {"Working directory", latest.workingDirectory},
            {"Status", library_->status(latest)},
            {"Executable", latest.executable}, {"Backend", latest.backend}, {"Recipe", latest.recipeId},
            {"Actual runner", latest.runner}, {"Accepted revision", latest.runnerRevision},
            {"Locale", latest.locale.isEmpty() ? "System default" : latest.locale}, {"Steam launch ID", latest.steamId},
            {"Arguments", latest.arguments.join('\n')}, {"Environment", environment.join('\n')}, {"Engine", latest.engine}};
        for (auto it = details.begin(); it != details.end(); ++it) diagnosticValues[it.key()]->setText(it.value().isEmpty() ? QString("—") : it.value());
        prefix->setText(library_->prefix(g.id)); evidence->setText(latest.evidence);
        overviewTitle->setText(latest.name); overviewExecutable->setText(QFileInfo(latest.executable).fileName()); overviewExecutable->setToolTip(latest.executable);
        overviewRecipe->setText(latest.recipeId == g.recipeId ? recipeName : latest.recipeId);
    };
    const auto updateEditing = [&] {
        const bool active = library_->supervisorActive(g.id);
        const auto recovery = library_->recoveryIssue(g.id);
        const bool editable = !active && recovery.isEmpty();
        const auto state = library_->status(library_->game(g.id)); overviewStatus->setText(overviewStatusText(state));
        editingStatus->setText(active ? (state == "Running" ? "Game running · inspection only" : "Operation in progress · inspection only") :
            recovery.isEmpty() ? QString() : "Recovery required · " + recovery);
        editingStatus->setVisible(!editable);
        tabs->widget(1)->setEnabled(editable); tabs->widget(4)->setEnabled(editable); tabs->widget(5)->setEnabled(editable);
        editMetadata->setEnabled(editable); metadataDialog.setEnabled(editable);
        buttons->button(QDialogButtonBox::Save)->setEnabled(editable);
        const auto issue = library_->removalIssue(library_->game(g.id));
        remove->setEnabled(editable && issue.isEmpty()); remove->setToolTip(issue);
        removalNote->setText(issue); removalNote->setVisible(editable && !issue.isEmpty());
        mappingPath->setReadOnly(!editable); serverGameKey->setReadOnly(!editable);
        for (auto action : saveActions) {
            bool enabled = editable;
            if (action == editLocation || action == removeLocation) enabled &= confirmedLocations->currentRow() >= 0;
            if (action == restoreSnapshot) enabled &= snapshots->count() > 0;
            if (action == undoPeerTransfer) enabled &= QFileInfo::exists(library_->gamePath(g.id, "save-transfer-undo.json"));
            if (action == syncFromPeer || action == undoPeerTransfer) {
                try { enabled &= !loadSaveServerConfig(*library_).enabled; } catch (...) { enabled = false; }
            }
            action->setEnabled(enabled);
        }
        saveCandidates->setEnabled(editable);
    };
    updateEditing(); updateDetails();
    connect(&statisticsPoll, &QTimer::timeout, &d, [&] {
        try {
            updateEditing(); updateDetails();
            if (!log->textCursor().hasSelection()) {
                QFile currentLog(library_->gamePath(g.id, "launch.log"));
                if (currentLog.open(QIODevice::ReadOnly)) {
                    auto contents = QString::fromUtf8(currentLog.read(1024 * 1024));
                    const auto operation = readJson(library_->gamePath(g.id, "extra-launch.json"));
                    if (!operation.isEmpty()) contents += "\nLast one-time executable operation:\n" + QString::fromUtf8(QJsonDocument(operation).toJson());
                    if (contents != log->toPlainText()) {
                        const int position = log->verticalScrollBar()->value();
                        const bool tail = position == log->verticalScrollBar()->maximum();
                        log->setPlainText(contents); log->verticalScrollBar()->setValue(tail ? log->verticalScrollBar()->maximum() : position);
                    }
                }
            }
            const auto status = readJson(library_->gamePath(g.id, "status.json"));
            error->setText(status["message"].toString()); errorPanel->setVisible(!error->text().isEmpty());
        } catch (const std::exception &e) { editingStatus->setText(QString::fromUtf8(e.what())); editingStatus->show(); }
    });
    for (auto button : d.findChildren<QPushButton *>()) button->setAutoDefault(false);
    buttons->button(QDialogButtonBox::Save)->setDefault(true);
    d.exec(); refresh();
}
void Window::removeGame(const QString &id, QDialog *manageDialog) {
    if (!library_ || id.isEmpty() || removing_) return;
    try {
        const auto g = library_->game(id);
        const auto plan = library_->planRemoval(g.id);
        QMessageBox confirm(manageDialog ? static_cast<QWidget *>(manageDialog) : this);
        confirm.setObjectName("removeGameDialog"); confirm.setWindowTitle("Delete game?");
        confirm.setIcon(QMessageBox::Warning);
        confirm.setTextFormat(Qt::PlainText);
        confirm.setText("Delete “" + g.name + "” and its local files?");
        confirm.setInformativeText("This removes the game folder, Novelty prefix (including local saves), settings and logs. This cannot be undone.");
        confirm.setStandardButtons(QMessageBox::Yes | QMessageBox::No);
        confirm.setDefaultButton(QMessageBox::No);
        auto syncedSaves = new QCheckBox("Delete synced saves", &confirm);
        syncedSaves->setObjectName("deleteSyncedSaves"); syncedSaves->setEnabled(false);
        syncedSaves->setToolTip("Removing a local game does not delete snapshots already stored on paired devices.");
        confirm.setCheckBox(syncedSaves);
        confirm.button(QMessageBox::Yes)->setObjectName("confirmRemoval");
        if (confirm.exec() != QMessageBox::Yes) return;
        removing_ = true; ++scanGeneration_; scanDelay_.stop(); copyTracker_.clear(); selectGame();
        const auto root = library_->root();
        auto work = std::async(std::launch::async, [root, plan] { Library lib(root); return lib.remove(plan); });
        RemovalProgress progress(manageDialog ? static_cast<QWidget *>(manageDialog) : this); progress.setObjectName("removalProgress"); progress.setWindowTitle("Removing game"); progress.setWindowFlag(Qt::WindowCloseButtonHint, false);
        auto progressLayout = new QVBoxLayout(&progress); progressLayout->addWidget(new QLabel("Removing " + g.name + "…", &progress)); progress.resize(420, 100);
        QTimer poll; poll.setInterval(60); connect(&poll, &QTimer::timeout, &progress, [&] { if (work.wait_for(std::chrono::seconds(0)) == std::future_status::ready) progress.accept(); });
        poll.start(); progress.exec(); poll.stop();
        const auto result = work.get(); removing_ = false; if (manageDialog) manageDialog->reject(); refresh(); scanDelay_.start();
        if (result.cleanupPaths.isEmpty() && result.recoveryMessage.isEmpty()) message("Removed " + g.name + " and its local game data.");
        else {
            message("Removed the library entry; some files still need cleanup.");
            QMessageBox::warning(this, "Removal incomplete", result.recoveryMessage + "\n\nUse Rescan to retry recovery. Remaining folders:\n\n" + result.cleanupPaths.join("\n\n"));
        }
    } catch (const std::exception &e) {
        removing_ = false; refresh(); scanDelay_.start(); QMessageBox::warning(manageDialog, "Cannot remove game", QString::fromUtf8(e.what()));
    }
}
void Window::relinkGame() {
    const auto g = selected(); if (!library_ || g.id.isEmpty() || model_->remoteGames.contains(g.id)) return;
    QDialog dialog(this); dialog.setObjectName("relinkDialog"); dialog.setWindowTitle("Relink folder — " + g.name); dialog.resize(800, 520);
    auto layout = new QVBoxLayout(&dialog); auto form = new QFormLayout;
    auto folder = new QLineEdit(g.folder, &dialog); folder->setObjectName("relinkFolder");
    auto exe = new QLineEdit(&dialog); exe->setObjectName("relinkExecutable");
    auto cwd = new QLineEdit(&dialog); cwd->setObjectName("relinkWorkingDirectory");
    form->addRow("New game folder", pathField(folder, &dialog, true, "Locate this game's folder"));
    form->addRow("Executable", pathField(exe, &dialog, false, "Choose this game's executable"));
    form->addRow("Working directory", pathField(cwd, &dialog, true, "Choose working directory")); layout->addLayout(form);
    auto preview = new QLabel(&dialog); preview->setTextFormat(Qt::PlainText); preview->setWordWrap(true); layout->addWidget(preview, 1);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog); layout->addWidget(buttons);
    auto apply = buttons->button(QDialogButtonBox::Save); apply->setText("Relink"); apply->setObjectName("applyRelink");
    std::optional<RelinkPlan> plan;
    auto updatePreview = [&](bool resetPaths) {
        try {
            auto next = library_->planRelink(g.id, folder->text(), resetPaths ? QString() : exe->text(), resetPaths ? QString() : cwd->text());
            if (resetPaths) {
                exe->blockSignals(true); cwd->blockSignals(true);
                exe->setText(next.updated.executable); cwd->setText(next.updated.workingDirectory);
                exe->blockSignals(false); cwd->blockSignals(false);
            }
            auto text = "Keep this game's name, settings and prefix:\n" + library_->prefix(g.id) + "\n\nGame files will remain in the selected folder.";
            if (!next.duplicateId.isEmpty()) text += "\n\nThe unused discovered entry “" + next.duplicateName + "” will be replaced by this existing game entry. It has no setup or user configuration.";
            if (!next.updated.executable.isEmpty() && !QFileInfo(next.updated.executable).isFile()) text += "\n\nChoose the executable: its previous relative path is missing.";
            const auto pathIssue = launchPathIssue(next.updated); if (!pathIssue.isEmpty()) text += "\n\n" + pathIssue;
            preview->setText(text); plan = next; apply->setEnabled(true);
        } catch (const std::exception &e) { plan.reset(); apply->setEnabled(false); preview->setText(QString::fromUtf8(e.what())); }
    };
    connect(folder, &QLineEdit::textChanged, &dialog, [&] { updatePreview(true); });
    connect(exe, &QLineEdit::textChanged, &dialog, [&] { updatePreview(false); });
    connect(cwd, &QLineEdit::textChanged, &dialog, [&] { updatePreview(false); });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (!plan) return;
        try { library_->relink(*plan); dialog.accept(); }
        catch (const std::exception &e) { QMessageBox::warning(&dialog, "Cannot relink", QString::fromUtf8(e.what())); updatePreview(false); }
    });
    updatePreview(true);
    if (dialog.exec() == QDialog::Accepted) { refresh(); message("Folder relinked. This game's settings and prefix were kept."); scanDelay_.start(); }
}
} // namespace novelty
