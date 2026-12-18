#include "playtime.h"
#include "playtime_chart.h"
#include "window_internal.h"
#include <QtCore/qlocale.h>
#include <QtGui/qpixmap.h>
#include <QtGui/qpainter.h>
#include <QtGui/qpainterpath.h>
#include <QtWidgets/qscrollbar.h>
#include <algorithm>

namespace novelty {
namespace {
QScrollArea *statsScroll(QWidget *content, QWidget *parent) {
    auto scroll = new QScrollArea(parent);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(content);
    return scroll;
}

QColor gameChartColor(int rank, const QString &gameId) {
    static const QList<QColor> palette{
        QColor("#df6f73"), // coral rose
        QColor("#56a3e3"), // sky blue
        QColor("#5ec294"), // mint emerald
        QColor("#967adc"), // soft violet
        QColor("#e3a857"), // warm amber
        QColor("#4fb8c2"), // ocean teal
        QColor("#d478a8"), // dusty rose
        QColor("#94bf6d"), // soft sage
        QColor("#e08b5c"), // warm apricot
        QColor("#7597e0"), // periwinkle
    };
    if (rank >= 0 && rank < palette.size()) return palette[rank];
    return palette[qHash(gameId) % palette.size()];
}

QLabel *makeKpiTile(QHBoxLayout *row, QWidget *parent, const QString &caption, const QString &objectName) {
    auto tile = new QFrame(parent);
    tile->setProperty("kpiCard", true);
    auto box = new QVBoxLayout(tile);
    box->setContentsMargins(11, 9, 11, 9);
    box->setSpacing(3);
    auto cap = new QLabel(caption.toUpper(), tile);
    cap->setProperty("microHeading", true);
    box->addWidget(cap);
    auto value = new QLabel("—", tile);
    value->setObjectName(objectName);
    value->setProperty("kpiValue", true);
    value->setTextFormat(Qt::PlainText);
    value->setWordWrap(true);
    value->setTextInteractionFlags(Qt::TextSelectableByMouse);
    box->addWidget(value);
    row->addWidget(tile, 1);
    return value;
}

bool confirmClear(QWidget *parent, const QString &title, const QString &detail,
                  const QString &acknowledgement, const QString &action) {
    QDialog prompt(parent);
    prompt.setObjectName("clearPlaytimePrompt");
    prompt.setWindowTitle(title);
    prompt.setMinimumWidth(520);
    auto layout = new QVBoxLayout(&prompt);
    layout->setContentsMargins(20, 18, 20, 18);
    layout->setSpacing(14);
    auto heading = new QLabel(title, &prompt);
    heading->setStyleSheet("font-size: 17px; font-weight: 700;");
    layout->addWidget(heading);
    auto description = new QLabel(&prompt);
    description->setObjectName("clearPlaytimeDetail");
    description->setTextFormat(Qt::PlainText);
    description->setWordWrap(true);
    description->setText(detail);
    description->ensurePolished();
    description->setMinimumHeight(description->heightForWidth(prompt.minimumWidth() - 40));
    layout->addWidget(description);
    auto confirm = new QCheckBox(acknowledgement, &prompt);
    confirm->setObjectName("confirmClearPlaytime");
    layout->addWidget(confirm);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &prompt);
    auto proceed = buttons->addButton(action, QDialogButtonBox::DestructiveRole);
    proceed->setObjectName("commitClearPlaytime");
    proceed->setAutoDefault(false);
    proceed->setEnabled(false);
    markDanger(proceed);
    buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
    layout->addWidget(buttons);
    QObject::connect(confirm, &QCheckBox::toggled, proceed, &QPushButton::setEnabled);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &prompt, &QDialog::reject);
    QObject::connect(proceed, &QPushButton::clicked, &prompt, &QDialog::accept);
    return prompt.exec() == QDialog::Accepted && confirm->isChecked();
}

void updateClearButton(QPushButton *button, bool hasSessions, bool active = false) {
    button->setEnabled(hasSessions && !active);
    button->setToolTip(active ? "Close the running game before clearing playtime." :
                       !hasSessions ? "No recorded playtime to clear." : "");
}
} // namespace

void Window::stats(const QString &initialGameId, bool allGamesTab) {
    if (!library_ || !rootAvailable()) {
        message("Choose an available Games folder first.");
        return;
    }
    const auto games = library_->games();
    QHash<QString, Game> gamesById;
    for (const auto &item : games) gamesById.insert(item.id, item);

    QDialog dialog(this);
    dialog.setObjectName("statsDialog");
    dialog.setWindowTitle("Stats — Novelty");
    dialog.resize(960, 680);
    dialog.setMinimumSize(760, 560);
    dialog.setStyleSheet(R"(
        QFrame[kpiCard="true"] { background: #0f1e33; border: 1px solid #203550; border-radius: 8px; }
        QLabel[kpiValue="true"] { font-size: 16px; font-weight: 700; color: #eef5ff; }
        QLabel#statsCoverThumb { background: #0c1829; border: 1px solid #243b58; border-radius: 5px; }
        QLabel#statsGameMeta { color: #8da5bf; font-size: 12px; }
        QListWidget#statisticsHistory::item, QListWidget#topGamesList::item { padding: 7px 10px; }
    )");

    auto layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(18, 14, 18, 16);
    layout->setSpacing(12);

    auto tabs = new QTabWidget(&dialog);
    tabs->setObjectName("statsTabs");
    layout->addWidget(tabs, 1);

    // --- Tab 1: Single Game Stats (with switcher) ---
    auto gameTab = new QWidget(&dialog);
    auto gameLayout = new QVBoxLayout(gameTab);
    gameLayout->setContentsMargins(14, 14, 14, 14);
    gameLayout->setAlignment(Qt::AlignTop);
    gameLayout->setSpacing(12);

    auto selectorCard = new QFrame(gameTab);
    selectorCard->setProperty("sectionCard", true);
    auto selectorRow = new QHBoxLayout(selectorCard);
    selectorRow->setContentsMargins(12, 10, 12, 10);
    selectorRow->setSpacing(12);

    auto coverThumb = new QLabel(selectorCard);
    coverThumb->setObjectName("statsCoverThumb");
    coverThumb->setFixedSize(36, 50);
    coverThumb->setAlignment(Qt::AlignCenter);
    selectorRow->addWidget(coverThumb);

    auto pickerCol = new QVBoxLayout;
    pickerCol->setSpacing(4);
    auto pickerHeading = new QLabel("VISUAL NOVEL", selectorCard);
    pickerHeading->setProperty("microHeading", true);
    pickerCol->addWidget(pickerHeading);
    auto gameSelector = new QComboBox(selectorCard);
    gameSelector->setObjectName("statsGameSelector");
    gameSelector->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    gameSelector->setMinimumContentsLength(22);
    gameSelector->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    for (const auto &item : games) gameSelector->addItem(item.name, item.id);
    pickerCol->addWidget(gameSelector);
    selectorRow->addLayout(pickerCol, 1);

    auto gameMeta = new QLabel(selectorCard);
    gameMeta->setObjectName("statsGameMeta");
    gameMeta->setTextFormat(Qt::PlainText);
    gameMeta->setMaximumWidth(250);
    gameMeta->setWordWrap(true);
    gameMeta->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    selectorRow->addWidget(gameMeta);
    gameLayout->addWidget(selectorCard);

    QString targetId = initialGameId;
    if (targetId.isEmpty() || !gamesById.contains(targetId)) {
        const auto current = selected();
        if (!current.id.isEmpty() && gamesById.contains(current.id)) targetId = current.id;
        else if (!games.isEmpty()) targetId = games.first().id;
    }
    const int initialIndex = gameSelector->findData(targetId);
    if (initialIndex >= 0) gameSelector->setCurrentIndex(initialIndex);

    auto gameKpiRow = new QHBoxLayout;
    gameKpiRow->setSpacing(8);
    auto statisticsTotal = makeKpiTile(gameKpiRow, gameTab, "Playtime", "statisticsTotal");
    auto statisticsCount = makeKpiTile(gameKpiRow, gameTab, "Sessions", "statisticsCount");
    auto statisticsFirst = makeKpiTile(gameKpiRow, gameTab, "First play", "statisticsFirstPlay");
    auto statisticsLast = makeKpiTile(gameKpiRow, gameTab, "Last played", "statisticsLastPlayed");
    gameLayout->addLayout(gameKpiRow);

    auto statisticsNotice = new QLabel(gameTab);
    statisticsNotice->setObjectName("statisticsNotice");
    statisticsNotice->setWordWrap(true);
    statisticsNotice->setTextFormat(Qt::PlainText);
    statisticsNotice->setProperty("muted", true);
    gameLayout->addWidget(statisticsNotice);

    auto chart = new PlaytimeChart(gameTab);
    gameLayout->addWidget(chart);

    auto heatmap = new PlaytimeHeatmap(gameTab);
    gameLayout->addWidget(heatmap);

    QVBoxLayout *recentCardBody = nullptr;
    auto recentCard = sectionCard("Recent sessions", gameTab, &recentCardBody);
    auto history = new QListWidget(recentCard);
    history->setObjectName("statisticsHistory");
    history->setMinimumHeight(110);
    recentCardBody->addWidget(history);
    gameLayout->addWidget(recentCard);

    // --- Tab 2: All Games Combined Stats + Monthly Replay Chart ---
    auto allTab = new QWidget(&dialog);
    auto allLayout = new QVBoxLayout(allTab);
    allLayout->setContentsMargins(14, 14, 14, 14);
    allLayout->setAlignment(Qt::AlignTop);
    allLayout->setSpacing(12);

    auto allHeaderCard = new QFrame(allTab);
    allHeaderCard->setProperty("sectionCard", true);
    auto allHeaderRow = new QHBoxLayout(allHeaderCard);
    allHeaderRow->setContentsMargins(14, 10, 14, 10);
    allHeaderRow->setSpacing(12);
    auto allHeadingCol = new QVBoxLayout;
    allHeadingCol->setSpacing(2);
    auto allTitle = new QLabel("Library Playtime Review", allHeaderCard);
    allTitle->setStyleSheet("font-size: 16px; font-weight: 700; color: #f2f7ff;");
    auto allSubtitle = new QLabel("Hover over a month for details. Select a colored segment to open a game.", allHeaderCard);
    allSubtitle->setProperty("muted", true);
    allSubtitle->setWordWrap(true);
    allHeadingCol->addWidget(allTitle);
    allHeadingCol->addWidget(allSubtitle);
    allHeaderRow->addLayout(allHeadingCol, 1);

    auto yearLabel = new QLabel("Year", allHeaderCard);
    yearLabel->setProperty("muted", true);
    auto yearSelector = new QComboBox(allHeaderCard);
    yearSelector->setObjectName("statsYearSelector");
    yearSelector->setMinimumWidth(96);
    allHeaderRow->addWidget(yearLabel);
    allHeaderRow->addWidget(yearSelector);
    allLayout->addWidget(allHeaderCard);

    auto allKpiRow = new QHBoxLayout;
    allKpiRow->setSpacing(8);
    auto allTotal = makeKpiTile(allKpiRow, allTab, "Total playtime", "allStatsTotal");
    auto allTitles = makeKpiTile(allKpiRow, allTab, "Titles played", "allStatsTitles");
    auto allSessions = makeKpiTile(allKpiRow, allTab, "Sessions", "allStatsSessions");
    auto allActiveDays = makeKpiTile(allKpiRow, allTab, "Active days", "allStatsActiveDays");
    allLayout->addLayout(allKpiRow);

    auto allNotice = new QLabel(allTab);
    allNotice->setObjectName("allStatsNotice");
    allNotice->setWordWrap(true);
    allNotice->setTextFormat(Qt::PlainText);
    allNotice->setProperty("muted", true);
    allLayout->addWidget(allNotice);

    auto monthlyChart = new MonthlyPlaytimeChart(allTab);
    monthlyChart->setMinimumHeight(336);
    allLayout->addWidget(monthlyChart);

    auto allChart = new PlaytimeChart(allTab);
    allChart->setObjectName("allPlaytimeChart");
    allLayout->addWidget(allChart);

    auto allHeatmap = new PlaytimeHeatmap(allTab);
    allHeatmap->setObjectName("allPlaytimeHeatmap");
    allLayout->addWidget(allHeatmap);

    QVBoxLayout *topGamesBody = nullptr;
    auto topGamesCard = sectionCard("Most played titles", allTab, &topGamesBody);
    auto topGamesList = new QListWidget(topGamesCard);
    topGamesList->setObjectName("topGamesList");
    topGamesList->setMinimumHeight(130);
    topGamesBody->addWidget(topGamesList);
    allLayout->addWidget(topGamesCard);

    tabs->addTab(statsScroll(gameTab, &dialog), "Game");
    tabs->addTab(statsScroll(allTab, &dialog), "All Games");
    if (allGamesTab || games.isEmpty()) tabs->setCurrentIndex(1);

    auto footer = new QHBoxLayout;
    auto clearGame = new QPushButton("Clear playtime for game…", &dialog);
    clearGame->setObjectName("clearGamePlaytime");
    auto clearAll = new QPushButton("Clear all playtime…", &dialog);
    clearAll->setObjectName("clearAllPlaytime");
    for (auto button : {clearGame, clearAll}) {
        markDanger(button);
        button->setAutoDefault(false);
        footer->addWidget(button);
    }
    footer->addStretch();
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    footer->addWidget(buttons);
    layout->addLayout(footer);

    auto jumpToGame = [&](const QString &gameId) {
        const int idx = gameSelector->findData(gameId);
        if (idx < 0) return;
        gameSelector->setCurrentIndex(idx);
        tabs->setCurrentIndex(0);
    };
    monthlyChart->onGameSelected = jumpToGame;
    connect(topGamesList, &QListWidget::itemActivated, &dialog, [&](QListWidgetItem *item) {
        if (item) jumpToGame(item->data(Qt::UserRole).toString());
    });

    const auto renderGameStats = [&] {
        const auto id = gameSelector->currentData().toString();
        if (id.isEmpty() || !gamesById.contains(id)) {
            updateClearButton(clearGame, false);
            coverThumb->clear();
            coverThumb->setText("—");
            gameMeta->setText("No local games in this library.");
            for (auto *lbl : {statisticsTotal, statisticsFirst, statisticsLast, statisticsCount}) lbl->setText("—");
            statisticsNotice->setText("No recorded sessions.");
            statisticsNotice->show();
            chart->hide(); heatmap->hide(); recentCard->hide();
            return;
        }
        const auto &g = gamesById[id];
        const auto cover = cachedCover(metadataCoverPath(library_->dataRoot(), g.id));
        QPixmap thumbnail(coverThumb->size());
        thumbnail.fill(Qt::transparent);
        {
            QPainter painter(&thumbnail);
            painter.setRenderHint(QPainter::Antialiasing);
            QPainterPath clip; clip.addRoundedRect(thumbnail.rect(), 5, 5);
            painter.setClipPath(clip);
            paintCover(painter, thumbnail.rect(), g.name, cover);
        }
        coverThumb->setPixmap(thumbnail);
        const auto dev = metadataStrings(g.metadata["developers"]).join(" · ");
        const auto statusText = library_->status(g);
        gameMeta->setText(dev.isEmpty() ? statusText : dev + " · " + statusText);
        try {
            const auto stats = readPlaytime(library_->root(), g.id);
            statisticsTotal->setText(formatTrackedTime(stats.foregroundMs));
            statisticsFirst->setText(stats.firstPlay.isValid() ? stats.firstPlay.toLocalTime().date().toString("dd-MM-yyyy") : "—");
            statisticsFirst->setToolTip("Earliest recorded session longer than five minutes.");
            statisticsCount->setText(QString::number(stats.sessions));
            statisticsLast->setText(formatLastPlayed(stats.lastPlayed));
            QString hint;
            if (g.backend == "steam") hint = "Tracking is unavailable for Steam shortcuts.";
            else if (gamescopeSession()) hint = "Foreground tracking is unavailable in Steam Deck Game Mode.";
            else if (stats.active) hint = stats.focusStatus;
            if (stats.incompleteForeground) hint += (hint.isEmpty() ? "" : "\n") + QString("Some sessions have no foreground measurements.");
            statisticsTotal->setToolTip(hint);
            const bool hasSessions = stats.sessions > 0;
            updateClearButton(clearGame, hasSessions, stats.active);
            const bool unmeasured = hasSessions && stats.incompleteForeground && stats.foregroundMs == 0;
            if (unmeasured) statisticsTotal->setText("Unmeasured");
            statisticsNotice->setText(!hasSessions ? "No recorded sessions." :
                unmeasured ? "Foreground playtime is unavailable for these sessions." :
                stats.incompleteForeground ? "Some sessions have no foreground measurements." : QString());
            statisticsNotice->setVisible(!statisticsNotice->text().isEmpty());
            statisticsNotice->setToolTip(hint);
            chart->setVisible(hasSessions && !unmeasured);
            heatmap->setVisible(hasSessions && !unmeasured);
            recentCard->setVisible(hasSessions);
            history->setVisible(hasSessions);
            chart->setDays(stats.days);
            heatmap->setDays(stats.heatmap);
            QStringList lines;
            for (const auto &session : stats.recent)
                lines.append(QLocale().toString(session.started.toLocalTime(), QLocale::ShortFormat) + " · Playtime " +
                    (session.foregroundRecorded ? formatTrackedTime(session.foregroundMs, true) : "unmeasured") +
                    (session.state == "completed" ? QString() : " · " + session.state));
            if (lines.isEmpty()) lines.append("No recorded sessions yet.");
            QStringList previous;
            for (int i = 0; i < history->count(); ++i) previous.append(history->item(i)->text());
            if (previous != lines) { history->clear(); history->addItems(lines); }
        } catch (const std::exception &error) {
            updateClearButton(clearGame, false);
            statisticsTotal->setText("Unavailable");
            statisticsTotal->setToolTip(QString::fromUtf8(error.what()));
            chart->hide(); heatmap->hide(); recentCard->hide();
            statisticsNotice->setText("Activity could not be loaded.");
            statisticsNotice->setToolTip(QString::fromUtf8(error.what()));
            statisticsNotice->show();
        }
    };

    const auto renderAllStats = [&] {
        try {
            const int chosenYear = yearSelector->count() > 0 ? yearSelector->currentData().toInt() : QDate::currentDate().year();
            const auto all = readAllPlaytime(library_->root(), chosenYear);

            // Sync year selector cleanly without re-triggering signals
            QList<int> listedYears;
            for (int i = 0; i < yearSelector->count(); ++i) listedYears.append(yearSelector->itemData(i).toInt());
            if (listedYears != all.availableYears) {
                const QSignalBlocker block(yearSelector);
                yearSelector->clear();
                for (int y : all.availableYears) yearSelector->addItem(QString::number(y), y);
                const int idx = yearSelector->findData(all.year);
                if (idx >= 0) yearSelector->setCurrentIndex(idx);
            }

            const bool hasSessions = all.sessions > 0;
            updateClearButton(clearAll, hasSessions, all.active);
            const bool unmeasured = hasSessions && all.incompleteForeground && all.foregroundMs == 0;
            allTotal->setText(unmeasured ? "Unmeasured" : formatTrackedTime(all.foregroundMs));
            int playedTitles = 0;
            for (const auto &entry : all.perGame) if (entry.sessions > 0) ++playedTitles;
            allTitles->setText(QString("%1 / %2").arg(playedTitles).arg(games.size()));
            allSessions->setText(QString::number(all.sessions));
            allActiveDays->setText(QString::number(all.activeDays));

            allNotice->setText(!hasSessions ? "No recorded sessions across your library yet." :
                unmeasured ? "Foreground playtime is unavailable for these sessions." :
                all.incompleteForeground ? "Some sessions have no foreground measurements." : QString());
            allNotice->setVisible(!allNotice->text().isEmpty());

            // Rank games for consistent colors across all 12 months
            QHash<QString, int> rankByGame;
            for (int r = 0; r < all.perGame.size(); ++r) rankByGame.insert(all.perGame[r].gameId, r);

            QList<MonthlyBarDisplay> monthBars;
            monthBars.reserve(12);
            for (int m = 0; m < 12; ++m) {
                MonthlyBarDisplay bar;
                bar.month = m + 1;
                for (const auto &slice : all.months[m]) {
                    const auto it = gamesById.find(slice.gameId);
                    if (it == gamesById.end()) continue;
                    bar.totalMs += slice.foregroundMs;
                    const QImage cover = cachedCover(metadataCoverPath(library_->dataRoot(), slice.gameId));
                    const int rank = rankByGame.value(slice.gameId, -1);
                    bar.slices.append({slice.gameId, it->name, slice.foregroundMs, gameChartColor(rank, slice.gameId), cover});
                }
                monthBars.append(bar);
            }
            monthlyChart->setYearData(all.year, all.yearForegroundMs, monthBars);
            allChart->setVisible(hasSessions && !unmeasured);
            allHeatmap->setVisible(hasSessions && !unmeasured);
            allChart->setDays(all.days);
            allHeatmap->setDays(all.heatmap);

            topGamesCard->setVisible(hasSessions);
            QStringList topLines;
            QStringList topIds;
            for (const auto &entry : all.perGame) {
                const auto it = gamesById.find(entry.gameId);
                if (it == gamesById.end()) continue;
                const QString title = it->name;
                const double share = all.foregroundMs > 0 ? (100.0 * double(entry.foregroundMs) / double(all.foregroundMs)) : 0.0;
                const QString shareText = all.foregroundMs > 0 ? QString(" (%1%)").arg(qRound(share)) : QString();
                topLines.append(QString("%1  —  %2%3 · %4 %5")
                    .arg(title,
                         entry.foregroundMs > 0 ? formatTrackedTime(entry.foregroundMs) : "0m",
                         shareText)
                    .arg(entry.sessions)
                    .arg(entry.sessions == 1 ? "session" : "sessions"));
                topIds.append(entry.gameId);
            }
            QStringList prevTop;
            for (int i = 0; i < topGamesList->count(); ++i) prevTop.append(topGamesList->item(i)->text());
            if (prevTop != topLines) {
                topGamesList->clear();
                for (int i = 0; i < topLines.size(); ++i) {
                    auto *item = new QListWidgetItem(topLines[i], topGamesList);
                    item->setData(Qt::UserRole, topIds[i]);
                }
            }
        } catch (const std::exception &error) {
            updateClearButton(clearAll, false);
            allTotal->setText("Unavailable");
            allNotice->setText("Library statistics could not be loaded.");
            allNotice->setToolTip(QString::fromUtf8(error.what()));
            allNotice->show();
            allChart->hide();
            allHeatmap->hide();
            topGamesCard->hide();
        }
    };

    connect(gameSelector, &QComboBox::currentIndexChanged, &dialog, renderGameStats);
    connect(yearSelector, &QComboBox::currentIndexChanged, &dialog, renderAllStats);
    const auto showTab = [&](int index) {
        clearGame->setVisible(index == 0);
        clearAll->setVisible(index == 1);
        if (index == 0) renderGameStats();
        else renderAllStats();
    };
    connect(tabs, &QTabWidget::currentChanged, &dialog, showTab);
    showTab(tabs->currentIndex());

    const auto clear = [&](const std::optional<QString> &gameId) {
        try {
            clearPlaytime(*library_, gameId);
        } catch (const std::exception &error) {
            QMessageBox::warning(&dialog, "Could not clear playtime", QString::fromUtf8(error.what()));
            return;
        }
        yearSelector->setCurrentIndex(yearSelector->findData(QDate::currentDate().year()));
        renderGameStats();
        renderAllStats();
        refresh();
    };
    connect(clearGame, &QPushButton::clicked, &dialog, [&] {
        const auto id = gameSelector->currentData().toString();
        if (!gamesById.contains(id)) return;
        const auto game = gamesById.value(id);
        const auto detail = QString("Delete all playtime and session history for “%1” only?\n\n%2\n\n"
                                    "Other games’ playtime, game files, saves and history on paired devices will stay intact.")
                                .arg(game.name, game.folder);
        if (confirmClear(&dialog, "Clear playtime for game", detail,
                         "I understand this cannot be undone", "Clear playtime"))
            clear(id);
    });
    connect(clearAll, &QPushButton::clicked, &dialog, [&] {
        const auto detail = QString("Delete playtime and session history for every game and every year in this library?\n\n%1\n\n"
                                    "Game files, saves and history on paired devices will stay intact.").arg(library_->root());
        if (!confirmClear(&dialog, "Clear all playtime", detail,
                          "I understand this cannot be undone", "Clear all playtime")) return;
        if (confirmClear(&dialog, "Why would you do this?",
                         "This will permanently delete every recorded session in this library.",
                         "I'm not drunk", "Delete"))
            clear(std::nullopt);
    });

    QTimer poll(&dialog);
    poll.setInterval(1000);
    connect(&poll, &QTimer::timeout, &dialog, [&] {
        if (tabs->currentIndex() == 0) renderGameStats();
        else renderAllStats();
    });
    poll.start();

    dialog.exec();
}
} // namespace novelty
