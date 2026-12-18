#include "game_environment.h"
#include "window_internal.h"
#include "launch_recovery.h"
#include "save_server_state.h"
#include <QtCore/qlocale.h>
#include <QtCore/qregularexpression.h>
#include <QtGui/qfontdatabase.h>
#include <QtGui/qpixmap.h>
#include <QtGui/qtextcursor.h>
#include <QtWidgets/qscrollbar.h>
#include <initializer_list>

namespace novelty {
namespace {
QFormLayout *manageForm(QWidget *parent = nullptr) {
    auto *form = new QFormLayout(parent);
    form->setFormAlignment(Qt::AlignTop);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->setHorizontalSpacing(16);
    form->setVerticalSpacing(10);
    return form;
}
QScrollArea *manageScroll(QWidget *content, QWidget *parent) {
    auto *scroll = new QScrollArea(parent);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(content);
    return scroll;
}
QWidget *manageActions(QWidget *parent, std::initializer_list<QPushButton *> actions) {
    auto *box = new QWidget(parent);
    auto *row = new QHBoxLayout(box);
    row->setContentsMargins(0, 0, 0, 0);
    for (auto *action : actions) row->addWidget(action);
    row->addStretch();
    return box;
}
QLabel *manageDetail(QFormLayout *form, const QString &caption, const QString &text) {
    auto *value = new QLabel(text.isEmpty() ? QStringLiteral("—") : text);
    value->setWordWrap(true);
    value->setTextFormat(Qt::PlainText);
    value->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    value->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    form->addRow(caption, value);
    return value;
}
void managePath(QLineEdit *field, const QString &name) {
    field->setObjectName(name);
    field->setMinimumWidth(0);
    field->setToolTip(field->text());
    QObject::connect(field, &QLineEdit::textChanged, field, [field](const QString &text) { field->setToolTip(text); });
}
QLabel *manageHeading(const QString &text, QWidget *parent) {
    auto *label = new QLabel(text.toUpper(), parent);
    label->setProperty("sectionHeading", true);
    return label;
}
QJsonArray mappingArray(const QList<SaveMapping> &mappings) {
    QJsonArray values;
    for (const auto &mapping : mappings)
        values.append(QJsonObject{{"scope", mapping.scope}, {"path", mapping.path}});
    return values;
}
} // namespace

class ManageDialog : public QDialog {
public:
    ManageDialog(Window &window, Game game, QJsonObject librarySettings)
        : QDialog(&window), window_(window), g_(std::move(game)), librarySettings_(std::move(librarySettings)) {
        setObjectName("manageDialog");
        setWindowTitle("Manage — " + g_.name);
        resize(860, 650);
        setMinimumSize(760, 560);

        recipeName_ = g_.recipeId.isEmpty() ? "Legacy/manual" : g_.recipeId;
        try {
            for (const auto &recipe : loadRecipes(lib().root()))
                if (recipe.id == g_.recipeId) recipeName_ = recipe.name;
        } catch (const std::exception &) { /* Keep saved identity if recipes need repair. */ }

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(18, 14, 18, 16);
        layout->setSpacing(12);

        editingStatus_ = new QLabel(this);
        editingStatus_->setObjectName("manageEditingStatus");
        editingStatus_->setWordWrap(true);
        editingStatus_->setTextFormat(Qt::PlainText);
        layout->addWidget(editingStatus_);

        tabs_ = new QTabWidget(this);
        tabs_->setObjectName("manageTabs");
        layout->addWidget(tabs_, 1);

        // Shared editors referenced across Setup, Compatibility, Advanced, and Diagnostics.
        createSharedEditors();

        auto *overviewWidget = buildOverviewTab();
        buildMetadataDialog();
        auto *setupWidget = buildSetupTab();
        auto *savesWidget = buildSavesTab();
        auto *compatWidget = buildCompatibilityTab();
        auto *advancedWidget = buildAdvancedTab();
        auto *diagnosticsWidget = buildDiagnosticsTab();

        // Cross-tab actions placed in Setup once both Advanced/Compatibility buttons exist.
        addToSteam_ = new QPushButton("Add to Steam", this);
        addToSteam_->setObjectName("addToSteamButton");
        addToSteam_->setEnabled(g_.backend != "steam" && !g_.executable.isEmpty() && !g_.installPending);
        addToSteam_->setToolTip("Add a non-Steam shortcut with cover artwork and metadata that launches through Novelty.");
        connect(addToSteam_, &QPushButton::clicked, this, [this] { addToSteamAction(); });
        setupForm_->addRow("", manageActions(setupWidget, {runExtra_, addToSteam_}));

        tabs_->addTab(manageScroll(overviewWidget, this), "Overview");
        tabs_->addTab(manageScroll(setupWidget, this), "Setup");
        tabs_->addTab(manageScroll(savesWidget, this), "Saves");
        tabs_->addTab(manageScroll(compatWidget, this), "Compatibility");
        tabs_->addTab(manageScroll(advancedWidget, this), "Advanced");
        tabs_->addTab(manageScroll(diagnosticsWidget, this), "Diagnostics");

        buildFooter(layout);
        applyDialogStyles();
        wireValidationAndPolling();
    }

    void showSection(const QString &tab, const QString &component) {
        for (int i = 0; i < tabs_->count(); ++i)
            if (tabs_->tabText(i) == tab) tabs_->setCurrentIndex(i);
        if (!component.isEmpty()) {
            auto verbs = g_.winetricks;
            verbs.append(component);
            requestedWinetricks_->setText(verbs.join(", "));
            requestedWinetricks_->setFocus();
            componentNotice_ = "Review " + component + ". Save to request it, then choose Play to approve installation.";
            updateEditing();
        } else if (tab == "Compatibility") runner_->setFocus();
        else if (tab == "Setup" && !QFileInfo(g_.workingDirectory).isDir()) {
            findChild<QToolButton *>("setupOptions")->setChecked(true);
            cwd_->setFocus();
        }
    }

private:
    Library &lib() const { return *window_.library_; }

    void createSharedEditors() {
        name_ = new QLineEdit(g_.name, this);
        name_->setObjectName("gameName");
        exe_ = new QLineEdit(g_.executable, this);
        managePath(exe_, "gameExecutable");
        cwd_ = new QLineEdit(g_.workingDirectory, this);
        managePath(cwd_, "gameWorkingDirectory");
        backend_ = backendBox(this, g_.backend);
        backend_->setObjectName("gameBackend");
        steamId_ = new QLineEdit(g_.steamId, this);
        steamId_->setObjectName("gameSteamId");
        args_ = new QPlainTextEdit(g_.arguments.join('\n'), this);
        args_->setPlaceholderText("One argument per line; spaces within a line are preserved.");
        args_->setFixedHeight(80);
        args_->setObjectName("gameArguments");
        args_->setToolTip("Extra command-line options passed to the game, one argument per line.");
    }

    QWidget *buildOverviewTab() {
        auto *overview = new QWidget(this);
        auto *overviewLayout = new QVBoxLayout(overview);
        overviewLayout->setContentsMargins(14, 14, 14, 14);
        overviewLayout->setAlignment(Qt::AlignTop);
        overviewLayout->setSpacing(12);

        QVBoxLayout *heroCardBody = nullptr;
        overviewLayout->addWidget(sectionCard({}, overview, &heroCardBody));
        auto *identity = new QHBoxLayout;
        identity->setSpacing(18);
        overviewCover_ = new QLabel(overview);
        overviewCover_->setObjectName("manageCover");
        overviewCover_->setFixedSize(132, 186);
        overviewCover_->setAlignment(Qt::AlignCenter);
        identity->addWidget(overviewCover_, 0, Qt::AlignTop);

        auto *identityDetails = new QVBoxLayout;
        identityDetails->setSpacing(10);
        overviewTitle_ = new QLabel(g_.name, overview);
        overviewTitle_->setObjectName("manageTitle");
        overviewTitle_->setWordWrap(true);
        overviewTitle_->setTextFormat(Qt::PlainText);
        identityDetails->addWidget(overviewTitle_, 0, Qt::AlignTop);

        overviewForm_ = manageForm();
        overviewForm_->setVerticalSpacing(7);
        identityDetails->addLayout(overviewForm_);
        identityDetails->addStretch();
        identity->addLayout(identityDetails, 1);
        heroCardBody->addLayout(identity);

        overviewStatus_ = manageDetail(overviewForm_, "Status", lib().status(g_));
        overviewStatus_->setObjectName("manageStatus");
        overviewRecipe_ = manageDetail(overviewForm_, "Recipe", recipeName_);
        overviewExecutable_ = manageDetail(overviewForm_, "Executable", QFileInfo(g_.executable).fileName());
        overviewExecutable_->setToolTip(g_.executable);
        overviewOriginal_ = manageDetail(overviewForm_, "Original title", {});
        overviewDeveloper_ = manageDetail(overviewForm_, "Developer", {});

        overviewDescription_ = new SynopsisView("manageDescription", overview);
        overviewLayout->addWidget(overviewDescription_);

        overviewTags_ = new QLabel(overview);
        overviewTags_->setObjectName("manageTags");
        overviewTags_->setWordWrap(true);
        overviewTags_->setTextFormat(Qt::PlainText);
        overviewTags_->setProperty("muted", true);
        overviewLayout->addWidget(overviewTags_);

        allTags_ = new QToolButton(overview);
        allTags_->setObjectName("manageAllTags");
        allTags_->setCheckable(true);
        allTags_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        allTags_->setArrowType(Qt::RightArrow);
        overviewLayout->addWidget(allTags_, 0, Qt::AlignLeft);
        connect(allTags_, &QToolButton::toggled, this, [this] { renderTags(); });

        auto *overviewActions = new QHBoxLayout;
        overviewActions->setSpacing(8);
        editMetadata_ = new QPushButton("Edit metadata…", overview);
        editMetadata_->setObjectName("editMetadataButton");
        auto *openStats = new QPushButton(uiIcon("stats"), "View stats…", overview);
        openStats->setObjectName("openStatsButton");
        openStats->setIconSize(QSize(15, 15));
        connect(openStats, &QPushButton::clicked, this, [this] { window_.stats(g_.id, false); });
        overviewActions->addWidget(editMetadata_);
        overviewActions->addWidget(openStats);
        overviewActions->addStretch();
        overviewLayout->addLayout(overviewActions);
        overviewLayout->addStretch();
        return overview;
    }

    void renderTags() {
        const auto tags = metadataStrings(g_.metadata["tags"]);
        overviewTags_->setText((allTags_->isChecked() ? tags : tags.mid(0, 6)).join(" · "));
        overviewTags_->setVisible(!tags.isEmpty());
        allTags_->setVisible(tags.size() > 6);
        allTags_->setText(allTags_->isChecked() ? "Fewer tags" : QString("All tags (%1)").arg(tags.size()));
        allTags_->setArrowType(allTags_->isChecked() ? Qt::DownArrow : Qt::RightArrow);
    }

    void buildMetadataDialog() {
        metadataDialog_ = new QDialog(this);
        metadataDialog_->setObjectName("metadataDialog");
        metadataDialog_->setWindowTitle("Edit metadata — " + g_.name);
        metadataDialog_->resize(740, 580);
        metadataDialog_->setMinimumSize(620, 480);

        auto *dialogLayout = new QVBoxLayout(metadataDialog_);
        dialogLayout->setContentsMargins(18, 16, 18, 16);
        dialogLayout->setSpacing(12);

        auto *scroll = new QScrollArea(metadataDialog_);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

        auto *tab = new QWidget(scroll);
        auto *layout = new QVBoxLayout(tab);
        layout->setContentsMargins(0, 0, 4, 0);
        layout->setAlignment(Qt::AlignTop);
        layout->setSpacing(12);

        QVBoxLayout *searchCardBody = nullptr;
        layout->addWidget(sectionCard("Search VNDB", tab, &searchCardBody));
        auto *searchRow = new QHBoxLayout;
        searchRow->setSpacing(8);
        metadataQuery_ = new QLineEdit(g_.name, tab);
        metadataQuery_->setObjectName("metadataQuery");
        metadataQuery_->setPlaceholderText("Search VNDB by title");
        searchRow->addWidget(metadataQuery_, 1);
        metadataSearch_ = new QPushButton("Search", tab);
        metadataSearch_->setObjectName("metadataSearch");
        markPrimary(metadataSearch_);
        searchRow->addWidget(metadataSearch_);
        searchCardBody->addLayout(searchRow);

        metadataResults_ = new QListWidget(tab);
        metadataResults_->setObjectName("metadataResults");
        metadataResults_->setMaximumHeight(140);
        metadataResults_->hide();
        searchCardBody->addWidget(metadataResults_);

        linkMetadata_ = new QPushButton("Link selected title", tab);
        linkMetadata_->setObjectName("metadataLink");
        markPrimary(linkMetadata_);
        linkMetadata_->hide();
        searchCardBody->addWidget(linkMetadata_, 0, Qt::AlignLeft);

        metadataStatus_ = new QLabel(tab);
        metadataStatus_->setObjectName("metadataStatus");
        metadataStatus_->setProperty("muted", true);
        metadataStatus_->setWordWrap(true);
        metadataStatus_->setTextFormat(Qt::PlainText);
        searchCardBody->addWidget(metadataStatus_);

        QVBoxLayout *detailCardBody = nullptr;
        layout->addWidget(sectionCard("Linked VNDB entry", tab, &detailCardBody));
        auto *form = manageForm();
        auto makeField = [&](const QString &label, const QString &objectName) {
            auto *value = new QLabel(tab);
            value->setObjectName(objectName);
            value->setWordWrap(true);
            value->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            value->setTextFormat(Qt::PlainText);
            value->setTextInteractionFlags(Qt::TextSelectableByMouse);
            form->addRow(label, value);
            return value;
        };
        vndbLink_ = new QLabel(tab);
        vndbLink_->setObjectName("metadataVndbId");
        vndbLink_->setTextFormat(Qt::RichText);
        vndbLink_->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
        vndbLink_->setCursor(Qt::PointingHandCursor);
        form->addRow("VNDB", vndbLink_);
        matchedTitle_ = makeField("Title", "metadataMatchedTitle");
        original_ = makeField("Original title", "metadataOriginalTitle");
        expected_ = makeField("Play length", "metadataExpectedTime");
        developers_ = makeField("Developer", "metadataDevelopers");
        publishers_ = makeField("Publishers", "metadataPublishers");
        contentTags_ = makeField("Tags", "metadataContentTags");
        description_ = new QPlainTextEdit(tab);
        description_->setObjectName("metadataDescription");
        description_->setReadOnly(true);
        description_->setMinimumHeight(100);
        description_->setMaximumHeight(160);
        form->addRow("Description", description_);
        detailCardBody->addLayout(form);

        auto *actions = new QHBoxLayout;
        actions->setSpacing(8);
        refreshMetadata_ = new QPushButton("Refresh", tab);
        refreshMetadata_->setObjectName("metadataRefresh");
        unlinkMetadata_ = new QPushButton("Unlink", tab);
        unlinkMetadata_->setObjectName("metadataUnlink");
        markDanger(unlinkMetadata_);
        actions->addWidget(refreshMetadata_);
        actions->addWidget(unlinkMetadata_);
        actions->addStretch();

        auto *attribution = new QLabel("Metadata from VNDB · Saved immediately · Available offline", metadataDialog_);
        attribution->setWordWrap(true);
        attribution->setProperty("muted", true);
        layout->addStretch();
        scroll->setWidget(tab);
        dialogLayout->addWidget(scroll, 1);
        dialogLayout->addWidget(attribution);
        dialogLayout->addLayout(actions);

        auto *closeMetadata = new QPushButton("Close", metadataDialog_);
        closeMetadata->setObjectName("closeMetadataButton");
        actions->addWidget(closeMetadata);
        connect(closeMetadata, &QPushButton::clicked, metadataDialog_, &QDialog::reject);
        connect(editMetadata_, &QPushButton::clicked, metadataDialog_, [this] { metadataDialog_->open(); });

        vndbClient_ = new VndbClient(this, window_.metadataApiBase_);
        connect(vndbLink_, &QLabel::linkActivated, this, [](const QString &link) {
            const QUrl url(link);
            if (url.scheme() == "https" && url.host() == "vndb.org" && validVndbId(url.path().mid(1)))
                QDesktopServices::openUrl(url);
        });
        connect(metadataSearch_, &QPushButton::clicked, this, [this] { searchVndb(); });
        connect(metadataQuery_, &QLineEdit::returnPressed, metadataSearch_, &QPushButton::click);
        connect(linkMetadata_, &QPushButton::clicked, this, [this] {
            if (auto *item = metadataResults_->currentItem()) fetchMetadata(item->data(Qt::UserRole).toString());
        });
        connect(metadataResults_, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) {
            if (item) fetchMetadata(item->data(Qt::UserRole).toString());
        });
        connect(refreshMetadata_, &QPushButton::clicked, this, [this] { fetchMetadata(g_.metadata["id"].toString()); });
        connect(unlinkMetadata_, &QPushButton::clicked, this, [this] { unlinkVndb(); });
        updateMetadata();
    }

    void updateMetadata() {
        const auto data = g_.metadata;
        const auto id = data["id"].toString();
        vndbLink_->setText(validVndbId(id) ? "<a style='color:#77bbdd' href='https://vndb.org/" + id + "'>" + id + "</a>" : "—");
        matchedTitle_->setText(data["title"].toString("—"));
        original_->setText(data["original_title"].toString("—"));
        expected_->setText(data["expected_play_time"].toString("—"));
        const auto devs = metadataStrings(data["developers"]).join(" · ");
        const auto pubs = metadataStrings(data["publishers"]).join(" · ");
        const auto tags = metadataStrings(data["tags"]).join(" · ");
        developers_->setText(devs.isEmpty() ? "—" : devs);
        publishers_->setText(pubs.isEmpty() ? "—" : pubs);
        contentTags_->setText(tags.isEmpty() ? "—" : tags);
        description_->setPlainText(data["description"].toString());
        refreshMetadata_->setEnabled(validVndbId(id));
        unlinkMetadata_->setEnabled(validVndbId(id));
        overviewOriginal_->setText(original_->text());
        overviewDeveloper_->setText(developers_->text());
        const auto original = data["original_title"].toString().trimmed();
        overviewForm_->setRowVisible(overviewOriginal_, !original.isEmpty() && original != g_.name);
        overviewForm_->setRowVisible(overviewDeveloper_, !devs.isEmpty());
        overviewDescription_->setSynopsis(g_.id, data["description"].toString());
        renderTags();
        const auto cover = cachedCover(metadataCoverPath(lib().dataRoot(), g_.id));
        if (!cover.isNull()) overviewCover_->setPixmap(QPixmap::fromImage(cover).scaled(overviewCover_->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
        overviewCover_->setVisible(!cover.isNull());
    }

    void searchVndb() {
        metadataSearch_->setEnabled(false);
        metadataStatus_->setText("Searching VNDB…");
        metadataResults_->clear();
        metadataResults_->hide();
        linkMetadata_->hide();
        vndbClient_->search(metadataQuery_->text(), [this](const QJsonArray &hits, const QString &error) {
            metadataSearch_->setEnabled(true);
            if (!error.isEmpty()) { metadataStatus_->setText(error); return; }
            for (const auto &value : hits) {
                const auto hit = value.toObject();
                auto label = hit["title"].toString();
                const auto alternate = hit["alttitle"].toString();
                if (!alternate.isEmpty() && alternate != label) label += " · " + alternate;
                label += " (" + hit["id"].toString() + ')';
                auto *item = new QListWidgetItem(label, metadataResults_);
                item->setData(Qt::UserRole, hit["id"].toString());
            }
            metadataStatus_->setText(hits.isEmpty() ? "No VNDB matches. Try another title." : "Select the matching title, then link it.");
            if (!hits.isEmpty()) {
                metadataResults_->setFixedHeight(qMin(140, 8 + hits.size() * 27));
                metadataResults_->show();
                metadataResults_->setCurrentRow(0);
                linkMetadata_->show();
            }
        });
    }

    void fetchMetadata(const QString &id) {
        metadataStatus_->setText("Fetching VNDB metadata…");
        linkMetadata_->setEnabled(false);
        refreshMetadata_->setEnabled(false);
        unlinkMetadata_->setEnabled(false);
        metadataSearch_->setEnabled(false);
        vndbClient_->fetch(id, [this, id](const QJsonObject &data, const QByteArray &coverBytes, const QString &warning) {
            linkMetadata_->setEnabled(true);
            metadataSearch_->setEnabled(true);
            if (data.isEmpty()) { metadataStatus_->setText(warning); updateMetadata(); return; }
            try {
                const auto oldId = g_.metadata["id"].toString();
                window_.autoMetadataQueued_.remove(g_.id);
                lib().setMetadata(g_.id, data);
                g_.metadata = data;
                const auto path = metadataCoverPath(lib().dataRoot(), g_.id);
                if (!coverBytes.isEmpty()) {
                    if (!saveMetadataCover(path, coverBytes)) metadataStatus_->setText("Linked, but the cover could not be saved.");
                } else if (oldId != id) {
                    QFile::remove(path);
                }
                metadataResults_->clear();
                metadataResults_->hide();
                linkMetadata_->hide();
                invalidateCover(path);
                try { refreshSaveDiscovery(lib(), lib().game(g_.id)); }
                catch (const std::exception &) {}
                renderSaveStatus();
                updateMetadata();
                window_.refresh();
                if (metadataStatus_->text().isEmpty() || metadataStatus_->text() == "Fetching VNDB metadata…")
                    metadataStatus_->setText(warning.isEmpty() ? "VNDB metadata saved for offline use." : "Metadata saved. " + warning);
                else if (!warning.isEmpty())
                    metadataStatus_->setText(metadataStatus_->text() + '\n' + warning);
            } catch (const std::exception &e) {
                metadataStatus_->setText(QString::fromUtf8(e.what()));
                updateMetadata();
            }
        });
    }

    void unlinkVndb() {
        try {
            window_.autoMetadataQueued_.remove(g_.id);
            lib().setMetadata(g_.id, {});
            g_.metadata = {};
            const auto path = metadataCoverPath(lib().dataRoot(), g_.id);
            QFile::remove(path);
            invalidateCover(path);
            updateMetadata();
            window_.refresh();
            metadataStatus_->setText("VNDB link removed. Local game settings are unchanged.");
        } catch (const std::exception &e) {
            metadataStatus_->setText(QString::fromUtf8(e.what()));
        }
    }

    QWidget *buildSetupTab() {
        auto *setupTab = new QWidget(this);
        auto *setupOuter = new QVBoxLayout(setupTab);
        setupOuter->setContentsMargins(14, 14, 14, 14);
        setupOuter->setSpacing(12);
        setupOuter->setAlignment(Qt::AlignTop);

        QVBoxLayout *setupCardBody = nullptr;
        setupOuter->addWidget(sectionCard("Game setup & recipe", setupTab, &setupCardBody));
        setupForm_ = manageForm();
        setupCardBody->addLayout(setupForm_);

        if (g_.installPending) {
            auto *hint = new QLabel("Installation pending. Choose C:\\NoveltyGames\\" + QFileInfo(g_.folder).fileName() +
                                    " inside the installer, then detect the installed files.", this);
            hint->setWordWrap(true);
            setupForm_->addRow(hint);
            auto *installer = new QLineEdit(g_.installer, this);
            installer->setObjectName("pendingInstaller");
            setupForm_->addRow("Installer", pathField(installer, this, false, "Select Windows installer"));
            auto *retry = new QPushButton("Run / retry installer", this);
            retry->setObjectName("retryInstaller");
            auto *detect = new QPushButton("Detect installed files", this);
            detect->setObjectName("detectInstallation");
            setupForm_->addRow(manageActions(setupTab, {retry, detect}));
            connect(retry, &QPushButton::clicked, this, [this, installer] {
                if (!ensureSaved()) return;
                try {
                    auto saved = lib().game(g_.id);
                    saved.installer = installer->text();
                    validateWindowsExecutable(lib(), saved, saved.installer, QFileInfo(saved.installer).absolutePath());
                    lib().save(saved);
                    reject();
                    window_.refresh();
                    window_.launch(false, {}, {}, true);
                } catch (const std::exception &e) {
                    QMessageBox::warning(this, "Cannot run installer", QString::fromUtf8(e.what()));
                }
            });
            connect(detect, &QPushButton::clicked, this, [this] {
                if (!ensureSaved()) return;
                try {
                    const auto result = lib().detectInstallation(g_.id);
                    reject();
                    window_.refresh();
                    window_.message(result);
                    if (lib().game(g_.id).executable.isEmpty()) window_.chooseExecutable(g_.id);
                } catch (const std::exception &e) {
                    QMessageBox::warning(this, "Cannot detect files", QString::fromUtf8(e.what()));
                }
            });
        }

        setupForm_->addRow("Display name", name_);

        recipeChoice_ = new QComboBox(this);
        recipeChoice_->setObjectName("matchingRecipes");
        applyMatchedRecipe_ = new QPushButton("Apply recipe…", this);
        applyMatchedRecipe_->setObjectName("applyMatchedRecipe");
        applyMatchedRecipe_->setToolTip("Preview and apply immediately. Pending edits must be saved first.");
        auto *importGameRecipe = new QPushButton("Import…", this);
        importGameRecipe->setObjectName("importGameRecipe");
        importGameRecipe->setToolTip("Import a standalone recipe JSON file into this library so you can apply it to this game.");
        recipeState_ = new QLabel("Current: " + recipeName_ + (g_.recipeOverrides.isEmpty() ? QString() : " (Modified)"), this);
        recipeState_->setObjectName("currentRecipe");
        recipeState_->setWordWrap(true);
        recipeState_->setTextFormat(Qt::PlainText);

        loadRecipeChoices(g_.recipeId);
        setupForm_->addRow("Recipe", recipeChoice_);
        setupForm_->addRow("", recipeState_);
        setupForm_->addRow("", manageActions(setupTab, {applyMatchedRecipe_, importGameRecipe}));

        connect(importGameRecipe, &QPushButton::clicked, this, [this] { importRecipeFile(); });
        connect(applyMatchedRecipe_, &QPushButton::clicked, this, [this] { applySelectedRecipe(); });

        setupForm_->addRow("Executable", pathField(exe_, this, false, "Select game executable"));
        if (!QFileInfo(g_.executable).isFile()) {
            auto *choose = new QPushButton("Choose executable…", this);
            choose->setObjectName("chooseGameExecutable");
            setupForm_->addRow("", manageActions(setupTab, {choose}));
            connect(choose, &QPushButton::clicked, this, [this] {
                if (!ensureSaved()) return;
                reject();
                window_.chooseExecutable(g_.id);
            });
        }

        location_ = new QLabel(QFileInfo(g_.folder).fileName(), this);
        location_->setWordWrap(true);
        location_->setTextFormat(Qt::PlainText);
        location_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        location_->setToolTip(g_.folder);
        setupForm_->addRow("Game folder", location_);

        auto *relink = new QPushButton("Relink folder…", this);
        relink->setObjectName("relinkFolderButton");
        relink->setEnabled(g_.backend != "steam");
        relink->setToolTip(g_.backend != "steam" ? "Relink and save immediately, keeping this game's settings."
                                                 : "Steam shortcut paths must currently be updated in Steam.");
        connect(relink, &QPushButton::clicked, this, [this] { relinkFolderAction(); });

        auto *options = new QToolButton(setupTab);
        options->setObjectName("setupOptions");
        options->setText("Additional options");
        options->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        options->setArrowType(Qt::RightArrow);
        options->setCheckable(true);
        setupForm_->addRow("", options);

        auto *workingOptions = new QWidget(setupTab);
        auto *workingForm = manageForm(workingOptions);
        workingForm->setContentsMargins(0, 0, 0, 0);
        workingForm->addRow("Working directory", pathField(cwd_, this, true, "Select working directory"));
        workingForm->addRow("", manageActions(workingOptions, {relink}));
        workingOptions->hide();
        setupForm_->addRow(workingOptions);
        connect(options, &QToolButton::toggled, workingOptions, [workingOptions, options](bool expanded) {
            workingOptions->setVisible(expanded);
            options->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
        });

        return setupTab;
    }

    void loadRecipeChoices(const QString &preferredId) {
        recipeChoice_->clear();
        try {
            const auto all = loadRecipes(lib().root());
            bool addedGeneral = false;
            for (const auto &recipe : all)
                if (recipe.tier == "general") { recipeChoice_->addItem(recipe.name, recipe.id); addedGeneral = true; }
            bool addedSeparator = false;
            for (const auto &recipe : all)
                if (recipe.tier == "games") {
                    if (addedGeneral && !addedSeparator) { recipeChoice_->insertSeparator(recipeChoice_->count()); addedSeparator = true; }
                    recipeChoice_->addItem(recipe.name, recipe.id);
                }
            const int idx = recipeChoice_->findData(preferredId);
            if (idx >= 0) recipeChoice_->setCurrentIndex(idx);
            applyMatchedRecipe_->setEnabled(recipeChoice_->count() > 0);
        } catch (const std::exception &e) {
            recipeChoice_->addItem(QString::fromUtf8(e.what()));
            applyMatchedRecipe_->setEnabled(false);
        }
    }

    void importRecipeFile() {
        try {
            const auto path = QFileDialog::getOpenFileName(this, "Import recipe", {}, "JSON files (*.json)");
            if (path.isEmpty()) return;
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("Could not read recipe.");
            const auto bytes = file.read(256 * 1024 + 1);
            const auto parsed = parseRecipe(bytes, path, "games");
            if (QFileInfo::exists(recipePath(lib().root(), "games", parsed.id)) &&
                QMessageBox::question(this, "Replace recipe?", "Replace the existing " + parsed.id + " recipe?") != QMessageBox::Yes)
                return;
            saveRecipe(lib().root(), "games", bytes);
            loadRecipeChoices(parsed.id);
            window_.message("Imported recipe “" + parsed.name + "”. Click Apply recipe… to preview and apply it.");
        } catch (const std::exception &e) {
            QMessageBox::warning(this, "Cannot import recipe", QString::fromUtf8(e.what()));
        }
    }

    void applySelectedRecipe() {
        if (!ensureSaved()) return;
        try {
            const auto selectedId = recipeChoice_->currentData().toString();
            if (selectedId.isEmpty()) throw std::runtime_error("Choose a recipe.");
            const auto current = lib().game(g_.id);
            const auto proposed = lib().previewRecipe(g_.id, selectedId);
            const auto before = recipeSettingsSnapshot(current), after = recipeSettingsSnapshot(proposed);
            QStringList changes;
            QSet<QString> keys;
            for (auto it = before.begin(); it != before.end(); ++it) keys.insert(it.key());
            for (auto it = after.begin(); it != after.end(); ++it) keys.insert(it.key());
            for (const auto &key : keys)
                if (before[key] != after[key])
                    changes.append(key + ": " + QString::fromUtf8(QJsonDocument(QJsonArray{before[key], after[key]}).toJson(QJsonDocument::Compact)));
            if (current.runner != proposed.runner)
                changes.append("installed runner: " + current.runner + " → " + proposed.runner);
            const auto summary = (changes.isEmpty() ? "No effective settings change." : changes.join("\n")) +
                "\n\nThe existing prefix, save mappings and server link stay in place. A changed runner or new Winetricks request may change the prefix during a later confirmed Setup Prefix.";
            if (QMessageBox::question(this, "Apply recipe?", summary, QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
                return;
            if (lib().game(g_.id).json() != current.json() || lib().previewRecipe(g_.id, selectedId).json() != proposed.json())
                throw std::runtime_error("Game or recipe changed while previewing. Review the changes again.");
            lib().save(proposed);
            accept();
            window_.refresh();
            window_.message("Recipe applied. Review the game's executable, runner and save paths before Play.");
        } catch (const std::exception &e) {
            QMessageBox::warning(this, "Cannot apply recipe", QString::fromUtf8(e.what()));
        }
    }

    void exportRecipeFile() {
        if (!ensureSaved()) return;
        try {
            const auto saved = lib().game(g_.id);
            const auto proposedId = askPresetId(this, "Export recipe", saved.name.toLower().replace(' ', '-') + "-custom", "Recipe ID");
            if (proposedId.isEmpty()) return;
            QStringList omissions;
            const auto document = gameRecipeDocument(saved, proposedId, lib().root(), &omissions);
            const auto path = QFileDialog::getSaveFileName(this, "Export recipe", proposedId + ".json", "JSON files (*.json)");
            if (path.isEmpty()) return;
            const auto bytes = QJsonDocument(document).toJson(QJsonDocument::Indented);
            QString destinationTier;
            for (const auto &tier : {"general", "games"})
                if (canonicalPath(QFileInfo(path).absolutePath()) == canonicalPath(recipeRoot(lib().root()) + '/' + tier))
                    destinationTier = QString::fromLatin1(tier);
            if (!destinationTier.isEmpty()) {
                if (QFileInfo(path).fileName() != proposedId + ".json")
                    throw std::runtime_error("A library recipe filename must match its recipe ID.");
                saveRecipe(lib().root(), destinationTier, bytes);
            } else {
                QSaveFile file(path);
                if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
                    throw std::runtime_error("Could not write recipe.");
            }
            QMessageBox::information(this, "Recipe exported", "Saved a recipe for review.\n" + omissions.join("\n"));
        } catch (const std::exception &e) {
            QMessageBox::warning(this, "Cannot export recipe", QString::fromUtf8(e.what()));
        }
    }

    void relinkFolderAction() {
        if (!ensureSaved()) return;
        window_.relinkGame();
        const auto updated = lib().game(g_.id);
        if (updated.uninstalled != g_.uninstalled || updated.folder != g_.folder || updated.executable != g_.executable ||
            updated.workingDirectory != g_.workingDirectory || updated.folderIdentity != g_.folderIdentity) {
            g_ = updated;
            resettingField_ = true;
            exe_->setText(g_.executable);
            cwd_->setText(g_.workingDirectory);
            resettingField_ = false;
            location_->setText(QFileInfo(g_.folder).fileName());
            location_->setToolTip(g_.folder);
            diagnosticsFolder_->setText(g_.folder);
            overviewExecutable_->setText(QFileInfo(g_.executable).fileName());
            overviewExecutable_->setToolTip(g_.executable);
            diagnosticsCwd_->setText(g_.workingDirectory);
            diagnosticsExecutable_->setText(g_.executable);
            checkpointForm();
        }
    }

    QWidget *buildSavesTab() {
        auto *savesTab = new QWidget(this);
        auto *savesLayout = new QVBoxLayout(savesTab);
        savesLayout->setContentsMargins(14, 14, 14, 14);
        savesLayout->setSpacing(12);
        savesLayout->setAlignment(Qt::AlignTop);

        QVBoxLayout *locCardBody = nullptr;
        savesLayout->addWidget(sectionCard("Save locations", savesTab, &locCardBody));
        confirmedLabel_ = new QLabel("Confirmed locations", savesTab);
        locCardBody->addWidget(confirmedLabel_);
        confirmedLocations_ = new QListWidget(savesTab);
        confirmedLocations_->setObjectName("confirmedSaveLocations");
        confirmedLocations_->setMaximumHeight(100);
        locCardBody->addWidget(confirmedLocations_);

        addLocation_ = new QPushButton("Add", savesTab); addLocation_->setObjectName("addSaveLocation");
        editLocation_ = new QPushButton("Edit", savesTab); editLocation_->setObjectName("editSaveLocation");
        removeLocation_ = new QPushButton("Remove…", savesTab); removeLocation_->setObjectName("removeSaveLocation");
        markDanger(removeLocation_);
        locCardBody->addWidget(manageActions(savesTab, {addLocation_, editLocation_, removeLocation_}));

        discoveryStatus_ = new QLabel(savesTab);
        discoveryStatus_->setObjectName("saveDiscoveryStatus");
        discoveryStatus_->setProperty("muted", true);
        discoveryStatus_->setWordWrap(true);
        discoveryStatus_->setTextFormat(Qt::PlainText);
        locCardBody->addWidget(discoveryStatus_);

        auto *serverLinkLabel = new QLabel("Server game link", savesTab);
        serverGameKey_ = new QLineEdit(savesTab);
        serverGameKey_->setObjectName("serverGameKey");
        serverGameKey_->setToolTip("Independent installations can use the same explicit key to share one server save state. P2P installations already share a stable default key.");
        try {
            const auto config = loadSaveConfig(lib(), g_.id);
            serverGameKey_->setText(config.serverGameKey);
            serverGameKey_->setPlaceholderText(config.profileGameId);
            const bool serverMode = loadSaveServerConfig(lib()).enabled;
            serverLinkLabel->setVisible(serverMode);
            serverGameKey_->setVisible(serverMode);
        } catch (const std::exception &) {
            serverLinkLabel->hide();
            serverGameKey_->hide();
        }
        locCardBody->addWidget(serverLinkLabel);
        locCardBody->addWidget(serverGameKey_);
        committedServerLink_ = serverGameKey_->text();

        auto *mappingRow = new QHBoxLayout;
        mappingRow->setSpacing(8);
        mappingPath_ = new QLineEdit(savesTab);
        mappingPath_->setObjectName("saveLocation");
        mappingPath_->setPlaceholderText("Save folder or file, for example UserData");
        mappingPath_->setToolTip(g_.backend == "native"
            ? "Enter a game-relative path or RenPy:/TitleDirectory for a folder directly under ~/.renpy."
            : "Type a path relative to this game, or Browse within its folder or Wine prefix. Save this change with the Manage dialog's Save button.");
        browseSave_ = new QPushButton("Browse…", savesTab);
        mappingRow->addWidget(mappingPath_, 1);
        mappingRow->addWidget(browseSave_);
        locCardBody->addLayout(mappingRow);

        candidateLabel_ = new QLabel("Possible save folders", savesTab);
        locCardBody->addWidget(candidateLabel_);
        saveCandidates_ = new QListWidget(savesTab);
        saveCandidates_->setObjectName("saveLocationCandidates");
        saveCandidates_->setMaximumHeight(140);
        locCardBody->addWidget(saveCandidates_);

        QVBoxLayout *backupCardBody = nullptr;
        savesLayout->addWidget(sectionCard("Backup history", savesTab, &backupCardBody));
        snapshots_ = new QListWidget(savesTab);
        snapshots_->setObjectName("saveSnapshots");
        snapshots_->setMinimumHeight(96);
        snapshots_->setMaximumHeight(160);
        snapshots_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        backupCardBody->addWidget(snapshots_);
        snapshotsEmpty_ = new QLabel("No backups.", savesTab);
        snapshotsEmpty_->setProperty("muted", true);
        backupCardBody->addWidget(snapshotsEmpty_);

        auto *snapshotActions = new QHBoxLayout;
        restoreSnapshot_ = new QPushButton("Restore selected…", savesTab);
        restoreSnapshot_->setObjectName("restoreSaveSnapshot");
        snapshotActions->addWidget(restoreSnapshot_);
        snapshotActions->addStretch();
        backupCardBody->addLayout(snapshotActions);

        QVBoxLayout *transferCardBody = nullptr;
        savesLayout->addWidget(sectionCard("Transfers", savesTab, &transferCardBody));
        syncFromPeer_ = new QPushButton("Transfer saves…", savesTab); syncFromPeer_->setObjectName("syncSavesFromPeer");
        undoPeerTransfer_ = new QPushButton("Undo last transfer…", savesTab); undoPeerTransfer_->setObjectName("undoPeerSaveTransfer");
        resolveServer_ = new QPushButton("Resolve server saves…", savesTab); resolveServer_->setObjectName("resolveServerSaves");
        auto *transferActions = new QWidget(savesTab);
        auto *transferLayout = new QGridLayout(transferActions);
        transferLayout->setContentsMargins(0, 0, 0, 0);
        transferLayout->setHorizontalSpacing(8);
        transferLayout->setVerticalSpacing(8);
        transferLayout->addWidget(syncFromPeer_, 0, 0);
        transferLayout->addWidget(undoPeerTransfer_, 0, 1);
        transferLayout->addWidget(resolveServer_, 1, 0, 1, 2, Qt::AlignLeft);
        transferLayout->setColumnStretch(2, 1);
        transferCardBody->addWidget(transferActions);
        syncFromPeer_->setEnabled(false);
        undoPeerTransfer_->setEnabled(false);
        resolveServer_->hide();

        saveMessage_ = new QLabel(savesTab);
        saveMessage_->setProperty("muted", true);
        saveMessage_->setWordWrap(true);
        saveMessage_->setTextFormat(Qt::PlainText);
        savesLayout->addWidget(saveMessage_);

        saveActions_ = {browseSave_, addLocation_, editLocation_, removeLocation_, restoreSnapshot_, syncFromPeer_, undoPeerTransfer_, resolveServer_};

        connect(confirmedLocations_, &QListWidget::currentRowChanged, this, [this](int row) {
            try { flushMappingEdit(); }
            catch (const std::exception &e) {
                confirmedLocations_->blockSignals(true);
                confirmedLocations_->setCurrentRow(editingMapping_);
                confirmedLocations_->blockSignals(false);
                saveMessage_->setText(QString::fromUtf8(e.what()));
                return;
            }
            editingMapping_ = row;
            mappingPath_->setText(row < 0 ? QString() : displaySaveLocation(draftMappings_[row]));
            mappingPath_->setModified(false);
            editLocation_->setEnabled(row >= 0);
            removeLocation_->setEnabled(row >= 0);
            renderSaveStatus();
        });
        connect(addLocation_, &QPushButton::clicked, this, [this] {
            try { flushMappingEdit(); renderSaveStatus(); }
            catch (const std::exception &e) { saveMessage_->setText(QString::fromUtf8(e.what())); return; }
            confirmedLocations_->blockSignals(true);
            confirmedLocations_->setCurrentRow(-1);
            confirmedLocations_->blockSignals(false);
            editingMapping_ = -1;
            mappingPath_->clear();
            mappingPath_->setModified(false);
            mappingPath_->setFocus();
            editLocation_->setEnabled(false);
            removeLocation_->setEnabled(false);
        });
        connect(editLocation_, &QPushButton::clicked, mappingPath_, [this] { mappingPath_->setFocus(); mappingPath_->selectAll(); });
        connect(removeLocation_, &QPushButton::clicked, this, [this] {
            const int row = confirmedLocations_->currentRow();
            if (row < 0) return;
            if (QMessageBox::question(this, "Remove save location?",
                "Stop including this location in future backups? Files and existing snapshots will be kept. The change takes effect when you Save.",
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
            draftMappings_.removeAt(row);
            mappingsEdited_ = true;
            editingMapping_ = -1;
            mappingPath_->setModified(false);
            renderSaveStatus();
        });
        connect(saveCandidates_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item) {
            if (!item) return;
            if (!draftMappings_.isEmpty()) {
                confirmedLocations_->blockSignals(true);
                confirmedLocations_->setCurrentRow(-1);
                confirmedLocations_->blockSignals(false);
                editingMapping_ = -1;
                editLocation_->setEnabled(false);
                removeLocation_->setEnabled(false);
            }
            mappingPath_->setText(item->text());
            mappingPath_->setModified(true);
            saveMessage_->clear();
        });
        connect(browseSave_, &QPushButton::clicked, this, [this] { browseSaveLocationAction(); });
        connect(syncFromPeer_, &QPushButton::clicked, this, [this] { syncSavesFromPeerAction(); });
        connect(undoPeerTransfer_, &QPushButton::clicked, this, [this] { undoPeerTransferAction(); });
        connect(resolveServer_, &QPushButton::clicked, this, [this] { resolveServerConflictAction(); });
        connect(restoreSnapshot_, &QPushButton::clicked, this, [this] { restoreSelectedSnapshotAction(); });

        try {
            renderSnapshots();
            renderSaveStatus();
            const bool serverMode = loadSaveServerConfig(lib()).enabled;
            syncFromPeer_->setEnabled(!serverMode);
            undoPeerTransfer_->setEnabled(!serverMode && QFileInfo::exists(lib().gamePath(g_.id, "save-transfer-undo.json")));
            resolveServer_->setVisible(serverMode && lib().status(g_) == "Save conflict");
            if (serverMode)
                saveMessage_->setText("Automatic server sync is enabled. Peer save transfer is available when it is turned off in Settings.");
        } catch (const std::exception &e) {
            saveMessage_->setText(QString::fromUtf8(e.what()));
        }
        return savesTab;
    }

    bool mappingsDirty() const { return mappingsEdited_ || mappingPath_->isModified(); }

    QString displaySaveLocation(const SaveMapping &mapping) const {
        if (mapping.scope == "game") {
            auto folder = QDir(lib().root()).relativeFilePath(g_.folder);
            if (folder == "." || folder == ".." || folder.startsWith("../"))
                folder = QFileInfo(g_.folder).fileName();
            return '/' + QDir::cleanPath(folder + '/' + mapping.path);
        }
        const auto scope = mapping.scope == "appdata" ? "AppData" :
                           mapping.scope == "documents" ? "Documents" : mapping.scope == "renpy" ? "RenPy" : "Prefix";
        return QString(scope) + ":/" + mapping.path;
    }

    void renderSnapshots() {
        snapshots_->clear();
        const auto entries = listSaveSnapshots(lib(), g_.id);
        snapshots_->setVisible(!entries.isEmpty());
        snapshotsEmpty_->setVisible(entries.isEmpty());
        restoreSnapshot_->setEnabled(!entries.isEmpty());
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
            auto *item = new QListWidgetItem(localDate + " · " + QString::number(snapshot.files) +
                (snapshot.files == 1 ? " file · " : " files · ") + size + '\n' + reason, snapshots_);
            item->setToolTip(snapshot.created + '\n' + snapshot.reason + '\n' + snapshot.id);
            item->setData(Qt::UserRole, snapshot.id);
        }
    }

    void flushMappingEdit() {
        if (!mappingPath_->isModified()) return;
        if (mappingPath_->text().trimmed().isEmpty())
            throw std::runtime_error("Use Remove to stop backing up a confirmed location.");
        const auto mapping = saveMappingFromPath(lib(), g_, mappingPath_->text());
        auto proposed = draftMappings_;
        if (editingMapping_ >= 0 && editingMapping_ < proposed.size()) proposed[editingMapping_] = mapping;
        else proposed.append(mapping);
        auto config = loadSaveConfig(lib(), g_.id);
        if (mappingArray(config.mappings) != committedMappings_)
            throw std::runtime_error("Save locations changed outside this dialog. Reopen Manage before saving.");
        config.mappings = proposed;
        config.discoveryState = "identified";
        config.discoverySource = "manual";
        validatedSaveConfig(lib(), g_, config);
        draftMappings_ = proposed;
        mappingsEdited_ = true;
        if (editingMapping_ < 0) editingMapping_ = draftMappings_.size() - 1;
        mappingPath_->setModified(false);
    }

    void renderSaveStatus() {
        const auto config = loadSaveConfig(lib(), g_.id);
        if (!mappingsDirty()) {
            draftMappings_ = config.mappings;
            committedMappings_ = mappingArray(config.mappings);
        }
        confirmedLocations_->blockSignals(true);
        confirmedLocations_->clear();
        for (const auto &mapping : draftMappings_) {
            auto *item = new QListWidgetItem(displaySaveLocation(mapping), confirmedLocations_);
            item->setToolTip(item->text());
        }
        confirmedLabel_->setVisible(!draftMappings_.isEmpty());
        confirmedLocations_->setVisible(!draftMappings_.isEmpty());
        if (!mappingPath_->isModified()) {
            if (editingMapping_ < 0 || editingMapping_ >= draftMappings_.size())
                editingMapping_ = draftMappings_.isEmpty() ? -1 : 0;
            confirmedLocations_->setCurrentRow(editingMapping_);
            mappingPath_->setText(editingMapping_ < 0 ? QString() : displaySaveLocation(draftMappings_[editingMapping_]));
        }
        confirmedLocations_->blockSignals(false);
        editLocation_->setEnabled(editingMapping_ >= 0);
        removeLocation_->setEnabled(editingMapping_ >= 0);
        saveCandidates_->clear();
        const auto candidates = draftMappings_.isEmpty()
            ? saveDiscoveryCandidates(lib(), g_.id)
            : additionalSaveCandidates(lib(), g_.id, draftMappings_);
        candidateLabel_->setText(draftMappings_.isEmpty()
            ? "Possible save locations"
            : "Additional save locations detected (click to add)");
        candidateLabel_->setVisible(!candidates.isEmpty());
        saveCandidates_->setVisible(!candidates.isEmpty());
        for (const auto &candidate : candidates)
            new QListWidgetItem(displaySaveLocation(candidate), saveCandidates_);
        QString sourceSuffix;
        if (config.discoverySource == "manifest") sourceSuffix = " (matched via VNDB manifest)";
        else if (config.discoverySource == "observed") sourceSuffix = " (detected after play)";
        else if (config.discoverySource == "engine") sourceSuffix = " (detected from engine)";
        else if (config.discoverySource == "recipe") sourceSuffix = " (from save recipe)";
        discoveryStatus_->setText(draftMappings_.isEmpty() ? (candidates.isEmpty() ?
            "Not found — select a save folder or file. Novelty will check again after Play." :
            "Possible save locations found. Select one below, then press Save to confirm.") :
            QString::number(draftMappings_.size()) + (draftMappings_.size() == 1 ? " confirmed save location" : " confirmed save locations") +
            (mappingsDirty() ? QString() : sourceSuffix));
    }

    void browseSaveLocationAction() {
        QMenu choices(this);
        auto *folder = choices.addAction("Select folder…");
        auto *renpy = g_.backend == "native" ? choices.addAction("Select Ren’Py folder…") : nullptr;
        choices.addAction("Select file…");
        auto *picked = choices.exec(browseSave_->mapToGlobal(QPoint(0, browseSave_->height())));
        if (!picked) return;
        const auto chosen = picked == renpy ?
            QFileDialog::getExistingDirectory(this, "Choose this title’s Ren’Py directory", QDir::homePath() + "/.renpy") :
            picked == folder ?
            QFileDialog::getExistingDirectory(this, "Choose save folder", g_.folder) :
            QFileDialog::getOpenFileName(this, "Choose save file", g_.folder);
        if (chosen.isEmpty()) return;
        try {
            mappingPath_->setText(displaySaveLocation(saveMappingFromPath(lib(), g_, chosen)));
            mappingPath_->setModified(true);
            saveMessage_->clear();
        } catch (const std::exception &e) {
            saveMessage_->setText(QString::fromUtf8(e.what()));
        }
    }

    std::optional<SaveConfig> editedSaveMappings() {
        if (!mappingsDirty() && !serverGameKey_->isModified()) return std::nullopt;
        flushMappingEdit();
        auto config = loadSaveConfig(lib(), g_.id);
        if (mappingsEdited_ && mappingArray(config.mappings) != committedMappings_)
            throw std::runtime_error("Save locations changed outside this dialog. Reopen Manage before saving.");
        if (serverGameKey_->isModified() && config.serverGameKey != committedServerLink_)
            throw std::runtime_error("Server game link changed outside this dialog. Reopen Manage before saving.");
        if (serverGameKey_->isModified()) config.serverGameKey = serverGameKey_->text().trimmed();
        if (mappingsEdited_) {
            config.mappings = draftMappings_;
            config.discoveryState = draftMappings_.isEmpty() ? "searching" : "identified";
            config.discoverySource = draftMappings_.isEmpty() ? QString() : "manual";
        }
        return config;
    }

    void syncSavesFromPeerAction() {
        try {
            if (mappingsDirty() || serverGameKey_->isModified()) {
                saveMessage_->setText("Save location changes before transferring saves.");
                return;
            }
            window_.syncSavesFromPeer(g_.id, this);
            renderSnapshots();
            renderSaveStatus();
            undoPeerTransfer_->setEnabled(QFileInfo::exists(lib().gamePath(g_.id, "save-transfer-undo.json")));
            saveMessage_->clear();
        } catch (const std::exception &e) {
            saveMessage_->setText(QString::fromUtf8(e.what()));
        }
    }

    void undoPeerTransferAction() {
        if (mappingsDirty() || serverGameKey_->isModified()) {
            saveMessage_->setText("Save location changes before undoing a transfer.");
            return;
        }
        try {
            const auto root = lib().root(), id = g_.id;
            const auto undo = runSaveOperation(this, "Checking transfer Undo",
                "Verifying the saved Undo point and current progress…", [root, id] {
                    Library worker(root);
                    return peerTransferUndo(worker, id);
                });
            if (undo.rollbackSnapshotId.isEmpty()) { saveMessage_->setText("No transfer Undo is available."); return; }
            const auto warning = undo.liveChanged ?
                "Current saves changed since the transfer. Novelty will keep them in Backup history, then restore the state from before the transfer. Continue?" :
                "Restore the saves from before the last peer transfer?";
            if (QMessageBox::question(this, "Undo last transfer?", warning, QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
                return;
            runSaveOperation(this, "Undoing peer transfer",
                "Restoring the saved pre-transfer state…", [root, id, preserveChanged = undo.liveChanged] {
                    Library worker(root);
                    undoPeerSaveTransfer(worker, id, preserveChanged);
                });
            renderSnapshots();
            renderSaveStatus();
            undoPeerTransfer_->setEnabled(false);
            saveMessage_->setText("The prior saves were restored. Any changed progress was kept in Backup history.");
        } catch (const std::exception &e) {
            saveMessage_->setText(QString::fromUtf8(e.what()));
        }
    }

    void resolveServerConflictAction() {
        if (mappingsDirty() || serverGameKey_->isModified()) {
            saveMessage_->setText("Save the new location or server link before resolving server saves.");
            return;
        }
        try {
            const auto config = loadSaveServerConfig(lib());
            const auto root = lib().root(), id = g_.id;
            const auto preview = runSaveOperation(this, "Checking server saves",
                "Checking current local files and the server revision…", [root, id, config] {
                    Library worker(root);
                    return reviewServerSaveConflict(worker, id, config);
                });
            QMessageBox choice(this);
            choice.setWindowTitle("Resolve server saves");
            choice.setIcon(QMessageBox::Warning);
            choice.setText("Choose which complete save state to keep for " + g_.name + ".");
            choice.setInformativeText("Local: " + QString::number(preview.verifiedLive["files"].toInt()) +
                " files. Server revision " + QString::number(preview.remote.revision) + ": " +
                QString::number(preview.remote.files) + " files" +
                (preview.remote.revision > 0 && preview.remote.files == 0 ? " (committed empty state)" : "") +
                ". The replaced local state stays in Backup history. The choice is checked again before anything changes.");
            auto *useLocal = choice.addButton("Keep local saves", QMessageBox::AcceptRole);
            auto *useServer = choice.addButton("Use server saves", QMessageBox::DestructiveRole);
            useServer->setEnabled(preview.remoteCompatible);
            if (!preview.remoteCompatible) choice.setInformativeText(choice.informativeText() + "\n" + preview.remoteIssue);
            choice.addButton(QMessageBox::Cancel);
            choice.exec();
            if (choice.clickedButton() != useLocal && choice.clickedButton() != useServer) return;
            const bool local = choice.clickedButton() == useLocal;
            runSaveOperation(this, "Resolving server saves",
                "Verifying and applying the chosen save state…", [root, id, config, preview, local] {
                    Library worker(root);
                    resolveServerSaveConflict(worker, id, config, preview, local);
                });
            renderSnapshots();
            renderSaveStatus();
            resolveServer_->hide();
            saveMessage_->setText("Chosen saves accepted by the server. Replaced local progress remains in Backup history.");
            window_.refresh();
        } catch (const std::exception &e) {
            saveMessage_->setText(QString::fromUtf8(e.what()));
        }
    }

    void restoreSelectedSnapshotAction() {
        if (mappingsDirty() || serverGameKey_->isModified()) {
            saveMessage_->setText("Save location changes before restoring.");
            return;
        }
        const auto *item = snapshots_->currentItem();
        if (!item) { saveMessage_->setText("Select a snapshot first."); return; }
        if (QMessageBox::question(this, "Restore saves?", "Restore the selected snapshot? Novelty will first make a verified backup of the current mapped saves.",
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
        try {
            const auto root = lib().root(), id = g_.id, snapshotId = item->data(Qt::UserRole).toString();
            runSaveOperation(this, "Restoring saves",
                "Verifying and restoring mapped saves…", [root, id, snapshotId] {
                    Library worker(root);
                    restoreSaveSnapshot(worker, id, snapshotId);
                });
            renderSnapshots();
            renderSaveStatus();
            saveMessage_->setText("Saves restored. The replaced state was kept as a snapshot.");
        } catch (const std::exception &e) {
            saveMessage_->setText(QString::fromUtf8(e.what()));
        }
    }

    QWidget *makeInheritedRow(QWidget *parent, const QString &key, QWidget *editor) {
        auto *row = new QWidget(parent);
        auto *line = new QHBoxLayout(row);
        line->setContentsMargins(0, 0, 0, 0);
        line->setSpacing(8);
        row->setFocusProxy(editor);
        line->addWidget(editor, 1);
        auto *origin = new QLabel(row);
        origin->setObjectName(key + "Origin");
        origin->setProperty("originBadge", true);
        origin->setAlignment(Qt::AlignCenter);
        origin->setMinimumWidth(62);
        originLabels_[key] = origin;
        line->addWidget(origin);
        auto *reset = new QToolButton(row);
        reset->setText("Reset");
        reset->setObjectName("reset_" + key);
        reset->setToolTip("Reset to inherited settings");
        resetButtons_[key] = reset;
        line->addWidget(reset);
        connect(reset, &QToolButton::clicked, this, [this, key] { resetField(key); });
        return row;
    }

    void pinWorkingLaunch(const QString &fingerprint) {
        try {
            if (hasPending()) {
                QMessageBox::information(this, "Unsaved changes", "Save or discard your edits before pinning a configuration.");
                return;
            }
            const auto saved = checkedWorkingLaunch(lib(), lib().game(g_.id), fingerprint);
            QMessageBox confirm(QMessageBox::Question, "Pin last working setup?",
                "Use the last working launch settings every time you play " + g_.name + "?",
                QMessageBox::Cancel, this);
            confirm.setObjectName("pinWorkingConfirmation");
            confirm.setTextFormat(Qt::PlainText);
            confirm.setInformativeText("This replaces the launch settings for this game only. Your existing saves, playtime and prefix stay in place.");
            confirm.setDetailedText(QString::fromUtf8(QJsonDocument(launchSettings(lib(), saved)).toJson()));
            auto pin = confirm.addButton("Pin setup", QMessageBox::AcceptRole);
            confirm.setDefaultButton(QMessageBox::Cancel);
            confirm.exec();
            if (confirm.clickedButton() != pin) return;
            const auto current = lib().game(g_.id);
            if (launchSettings(lib(), current) != launchSettings(lib(), g_) || current.runnerSelector != g_.runnerSelector ||
                current.umuLauncher != g_.umuLauncher)
                throw std::runtime_error("Launch settings changed. Reopen Manage before pinning.");
            lib().save(checkedWorkingLaunch(lib(), current, fingerprint));
            accept();
            window_.message("Last working launch settings pinned for " + g_.name + ".");
        } catch (const std::exception &error) {
            QMessageBox::warning(this, "Could not pin setup", QString::fromUtf8(error.what()));
        }
    }

    QWidget *buildCompatibilityTab() {
        auto *compatTab = new QWidget(this);
        auto *compatOuter = new QVBoxLayout(compatTab);
        compatOuter->setContentsMargins(14, 14, 14, 14);
        compatOuter->setSpacing(12);
        compatOuter->setAlignment(Qt::AlignTop);

        QVBoxLayout *compatCardBody = nullptr;
        compatOuter->addWidget(sectionCard("Runtime & overrides", compatTab, &compatCardBody));
        compatibilityForm_ = manageForm();
        compatCardBody->addLayout(compatibilityForm_);

        runner_ = runnerBox(this, g_.runnerSelector.isEmpty() ? g_.runner : g_.runnerSelector, lib().root());
        runner_->setObjectName("gameRunner");
        runner_->lineEdit()->setPlaceholderText("Global default");
        connect(runner_, &QComboBox::currentTextChanged, this, [this] { runnerEdited_ = true; });

        locale_ = new QComboBox(this);
        locale_->setEditable(true);
        locale_->setObjectName("gameLocale");
        locale_->addItems({"", "ja_JP.UTF-8", "en_US.UTF-8"});
        locale_->setCurrentText(g_.locale);
        locale_->lineEdit()->setPlaceholderText("System default");
        locale_->setToolTip("Used by the game and patches. ja_JP.UTF-8 can fix garbled text in older Japanese installers.");

        timeZone_ = new QComboBox(this);
        timeZone_->setObjectName("gameTimeZone");
        timeZone_->setEditable(true);
        timeZone_->addItems({"", "Asia/Tokyo", "UTC"});
        timeZone_->setCurrentText(g_.environment.value("TZ"));
        timeZone_->lineEdit()->setPlaceholderText("System default");
        timeZone_->setToolTip("Use a time zone such as Europe/Dublin, or clear to inherit the system clock. This edits TZ in Advanced.");

        requestedWinetricks_ = new QLineEdit(g_.winetricks.join(", "), this);
        requestedWinetricks_->setObjectName("requestedWinetricks");
        requestedWinetricks_->setPlaceholderText("None requested");
        requestedWinetricks_->setToolTip("Comma-separated approved components. Saving requests them; Setup Prefix asks before installing. Removing a request does not uninstall it from the prefix.");

        effective_ = new QLabel(this);
        effective_->setObjectName("effectiveSetup");
        effective_->setWordWrap(true);
        effective_->setTextFormat(Qt::PlainText);

        compatibilityForm_->addRow("Backend", makeInheritedRow(compatTab, "backend", backend_));
        compatibilityForm_->addRow("Proton version", makeInheritedRow(compatTab, "runner", runner_));
        compatibilityForm_->addRow("Locale", makeInheritedRow(compatTab, "locale", locale_));
        compatibilityForm_->addRow("Time zone", makeInheritedRow(compatTab, "timeZone", timeZone_));
        compatibilityForm_->addRow("Winetricks components", makeInheritedRow(compatTab, "winetricks", requestedWinetricks_));
        compatibilityForm_->addRow("Effective setup", effective_);

        prepare_ = new QPushButton("Setup Prefix", this);
        prepare_->setObjectName("prepareGameButton");
        prepare_->setEnabled(g_.backend == "umu");
        prepare_->setToolTip("Set up or repair the game's Windows environment without launching it. Play normally handles setup automatically. Uses saved settings and keeps saves.");
        connect(prepare_, &QPushButton::clicked, this, [this] { if (!ensureSaved()) return; reject(); window_.launch(true); });
        requestFonts_ = new QPushButton("Request Japanese fonts", this);
        requestFonts_->setObjectName("requestJapaneseFonts");
        requestFonts_->setToolTip("Add fakejapanese to the requests above for missing glyphs. Font substitution can change text layout. Installation requires separate approval.");
        connect(requestFonts_, &QPushButton::clicked, this, [this] {
            auto list = requestedWinetricks_->text().trimmed();
            if (!list.isEmpty() && !list.endsWith(',')) list += ',';
            requestedWinetricks_->setText(list.isEmpty() ? "fakejapanese" : list + " fakejapanese");
            requestedWinetricks_->setFocus();
        });
        compatibilityForm_->addRow("", manageActions(compatTab, {prepare_, requestFonts_}));

        if (const auto saved = lastWorkingLaunch(lib(), g_)) {
            const auto &game = saved->game;
            auto summary = QFileInfo(game.executable).fileName();
            if (game.backend == "umu") summary += " · " + QFileInfo(game.runner).fileName();
            auto label = manageDetail(compatibilityForm_, "Last working setup", summary);
            label->setToolTip(game.executable + "\n" + game.runner);
            if (game.json() != g_.json()) {
                auto pin = new QPushButton("Pin last working setup…", this);
                pin->setObjectName("pinWorkingLaunch");
                connect(pin, &QPushButton::clicked, this, [this, fingerprint = saved->fingerprint] {
                    pinWorkingLaunch(fingerprint);
                });
                compatibilityForm_->addRow("", manageActions(compatTab, {pin}));
            }
        }

        connect(runner_, &QComboBox::currentTextChanged, this, [this] { markCustom("runner"); });
        connect(locale_, &QComboBox::currentTextChanged, this, [this] { markCustom("locale"); });
        connect(backend_, &QComboBox::currentIndexChanged, this, [this] { markCustom("backend"); });
        connect(requestedWinetricks_, &QLineEdit::textChanged, this, [this] { markCustom("winetricks"); });

        updateOrigins();
        updateEffective();
        return compatTab;
    }

    void updateEffective() {
        const auto display = [](const QString &text) { return text.isEmpty() ? QString("System default") : text; };
        const auto region = "\nLocale: " + display(locale_->currentText()) + " · Time zone: " + display(timeZone_->currentText());
        if (backend_->currentData() != "umu") {
            auto summary = backend_->currentData() == "native" ? QString("Native Linux executable") + region : QString("Runner managed by Steam");
            if (!requestedWinetricks_->text().trimmed().isEmpty())
                summary += "\nClear Winetricks components to use this backend.";
            effective_->setText(summary);
            return;
        }
        QString runnerSource, runnerValue = runnerChoice(runner_).trimmed();
        if (!runnerValue.isEmpty()) {
            runnerSource = (runnerEdited_ || (!resetKeys_.contains("runner") && g_.recipeOverrides.contains("runner"))) ? "Custom Proton" :
                g_.recipeBase.value("runner").toString().isEmpty() ? "Global Proton" : "Recipe Proton";
        } else {
            const auto libraryRunner = librarySettings_["runner"].toString();
            if (!libraryRunner.isEmpty()) {
                runnerSource = "Library default Proton";
                runnerValue = libraryRunner;
            } else {
                runnerValue = resolveRunnerSelector(lib().root(), "ge-proton-latest");
                runnerSource = "Latest installed GE-Proton";
            }
        }
        if (runnerValue.isEmpty()) { runnerSource = "Proton"; runnerValue = "choose at first Play"; }
        effective_->setToolTip(runnerValue);
        if (QDir::isAbsolutePath(runnerValue)) runnerValue = QFileInfo(runnerValue).fileName();
        effective_->setText("Recipe: " + recipeName_ +
                            "\n" + runnerSource + ": " + runnerValue + region);
    }

    void updateOrigins() {
        const auto savedOverrides = g_.json()["recipe_overrides"].toObject();
        for (auto it = originLabels_.begin(); it != originLabels_.end(); ++it) {
            const auto key = it.key();
            bool custom = explicitEdits_.contains(key) || (!resetKeys_.contains(key) && savedOverrides.contains(key)) || g_.recipeBase.isEmpty();
            bool global = key == "runner" ? g_.recipeBase.value(key).toString().isEmpty() : !g_.recipeBase.contains(key);
            if (key == "timeZone") {
                const auto base = g_.recipeBase.value("environment").toObject().value("TZ");
                global = base.isUndefined();
                custom = timeZone_->currentText() != base.toString();
            }
            it.value()->setText(custom ? "Custom" : global ? "Global" : "Recipe");
            it.value()->setProperty("originKind", custom ? "custom" : global ? "global" : "recipe");
            repolish(it.value());
            it.value()->setToolTip(custom ? "Per-game override" : global ? "Library or system default" : "Applied recipe, including inherited parent values");
            resetButtons_[key]->setEnabled(custom && !g_.recipeBase.isEmpty());
        }
    }

    void resetField(const QString &key) {
        if (key == "timeZone") {
            const auto base = g_.recipeBase.value("environment").toObject();
            timeZone_->setCurrentText(base.value("TZ").toString());
            resetKeys_.insert(key);
            return;
        }
        resettingField_ = true;
        const auto value = g_.recipeBase.value(key);
        if (key == "runner") { setRunnerChoice(runner_, value.toString()); runnerEdited_ = false; }
        else if (key == "locale") locale_->setCurrentText(value.toString() == "system" ? QString() : value.toString());
        else if (key == "backend") backend_->setCurrentIndex(backend_->findData(value.toString()));
        else if (key == "winetricks") {
            QStringList verbs;
            for (const auto &verb : value.toArray()) verbs.append(verb.toString());
            requestedWinetricks_->setText(verbs.join(", "));
        }
        resettingField_ = false;
        explicitEdits_.remove(key);
        resetKeys_.insert(key);
        updateOrigins();
        updateEffective();
    }

    void markCustom(const QString &key) {
        if (resettingField_) return;
        explicitEdits_.insert(key);
        resetKeys_.remove(key);
        updateOrigins();
        updateEffective();
    }

    QWidget *buildAdvancedTab() {
        auto *advancedTab = new QWidget(this);
        auto *advancedLayout = new QVBoxLayout(advancedTab);
        advancedLayout->setContentsMargins(14, 14, 14, 14);
        advancedLayout->setAlignment(Qt::AlignTop);
        advancedLayout->setSpacing(12);

        QVBoxLayout *advCardBody = nullptr;
        advancedLayout->addWidget(sectionCard("Launch parameters", advancedTab, &advCardBody));
        advancedForm_ = manageForm();
        advCardBody->addLayout(advancedForm_);

        umuSelector_ = new QLineEdit(g_.umuLauncher, advancedTab);
        umuSelector_->setObjectName("gameUmuLauncher");
        umuSelector_->setPlaceholderText("Library default");
        umuSelector_->setToolTip("Override the helper that launches Proton. Leave blank for the library default, or enter an umu version or absolute executable path.");

        umuGameId_ = new QLineEdit(g_.umuGameId, advancedTab);
        umuGameId_->setObjectName("gameUmuGameId");
        umuGameId_->setPlaceholderText("umu-default");
        umuGameId_->setToolTip("Game identifier used by umu to select compatibility fixes. Leave blank for generic defaults.");

        gameStore_ = new QLineEdit(g_.store, advancedTab);
        gameStore_->setObjectName("gameStore");
        gameStore_->setPlaceholderText("None");
        gameStore_->setToolTip("Selects store-specific compatibility fixes together with the umu game ID, for example gog or egs. Leave blank unless a recipe or known fix needs it.");

        QStringList lines;
        for (auto it = g_.environment.begin(); it != g_.environment.end(); ++it)
            lines.append(it.key() + '=' + it.value());
        env_ = new QPlainTextEdit(lines.join('\n'), this);
        env_->setObjectName("gameEnvironment");
        env_->setFixedHeight(96);
        env_->setPlaceholderText("KEY=value, one per line");
        env_->setToolTip("DLL overrides use WINEDLLOVERRIDES. Enter one KEY=value per line.");

        auto *exportPreset = new QPushButton("Export recipe…", this);
        exportPreset->setObjectName("exportGameRecipe");
        exportPreset->setToolTip("Exports saved settings. Pending edits must be saved first.");
        connect(exportPreset, &QPushButton::clicked, this, [this] { exportRecipeFile(); });

        advancedForm_->addRow("Arguments", args_);
        advancedForm_->addRow("Environment", env_);
        advancedForm_->addRow("umu launcher", umuSelector_);
        advancedForm_->addRow("umu game ID", umuGameId_);
        advancedForm_->addRow("Store", gameStore_);
        advancedForm_->addRow("Steam launch ID", steamId_);
        advancedForm_->addRow("", manageActions(advancedTab, {exportPreset}));

        QVBoxLayout *toolsLayout = nullptr;
        tools_ = sectionCard("One-time tools", advancedTab, &toolsLayout);
        auto *toolsRow = new QHBoxLayout;
        toolsRow->setSpacing(8);
        for (const auto &tool : {QString("winecfg"), QString("regedit")}) {
            auto *action = new QPushButton(tool == "winecfg" ? "Wine configuration…" : "Registry editor…", this);
            action->setObjectName(tool + "Button");
            action->setEnabled(g_.backend == "umu");
            action->setToolTip("Open with saved settings in this game's prefix. Other game operations wait until the tool closes.");
            toolsRow->addWidget(action);
            connect(action, &QPushButton::clicked, this, [this, tool] { if (!ensureSaved()) return; reject(); window_.launch(false, tool); });
        }
        toolsRow->addStretch();
        toolsLayout->addLayout(toolsRow);

        debug_ = new QPushButton("Launch with Wine debug", this);
        debug_->setObjectName("debugLaunchButton");
        debug_->setEnabled(g_.backend == "umu" && !g_.installPending && QFileInfo(g_.executable).isFile());
        debug_->setToolTip("Capture Wine loader and exception traces in the next launch log (up to 1 MiB). Saved settings stay unchanged.");
        connect(debug_, &QPushButton::clicked, this, [this] { if (!ensureSaved()) return; reject(); window_.launch(false, {}, {}, false, true); });
        toolsLayout->addWidget(manageActions(tools_, {debug_}));

        runExtra_ = new QPushButton("Apply patch…", this);
        runExtra_->setObjectName("runExtraButton");
        runExtra_->setEnabled(g_.backend == "umu");
        runExtra_->setToolTip("Run a patch or installer using this game's saved Proton settings.");
        connect(runExtra_, &QPushButton::clicked, this, [this] { if (ensureSaved()) window_.runExecutable(this); });

        advancedLayout->addSpacing(12);
        advancedLayout->addWidget(tools_);
        advancedLayout->addStretch();
        return advancedTab;
    }

    QWidget *buildDiagnosticsTab() {
        auto *diagnosticsTab = new QWidget(this);
        auto *diagnosticsLayout = new QVBoxLayout(diagnosticsTab);
        diagnosticsLayout->setContentsMargins(14, 14, 14, 14);
        diagnosticsLayout->setAlignment(Qt::AlignTop);
        diagnosticsLayout->setSpacing(10);

        const auto last = readJson(lib().gamePath(g_.id, "status.json"));
        error_ = new QLabel(this);
        error_->setObjectName("manageError");
        error_->setWordWrap(true);
        error_->setTextFormat(Qt::PlainText);
        error_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        error_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        errorPanel_ = manageScroll(error_, diagnosticsTab);
        errorPanel_->setMaximumHeight(96);
        diagnosticsLayout->addWidget(errorPanel_);
        updateDiagnosticBanner(last);

        auto *technicalToggle = new QToolButton(diagnosticsTab);
        technicalToggle->setObjectName("diagnosticDetailsToggle");
        technicalToggle->setText("Technical details");
        technicalToggle->setCheckable(true);
        technicalToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        technicalToggle->setArrowType(Qt::RightArrow);
        diagnosticsLayout->addWidget(technicalToggle, 0, Qt::AlignLeft);

        auto *technicalDetails = new QFrame(diagnosticsTab);
        technicalDetails->setProperty("sectionCard", true);
        auto *diagnosticsForm = manageForm(technicalDetails);
        diagnosticsForm->setContentsMargins(14, 12, 14, 12);
        diagnosticsLayout->addWidget(technicalDetails);
        technicalDetails->hide();
        connect(technicalToggle, &QToolButton::toggled, technicalDetails, [technicalDetails, technicalToggle](bool open) {
            technicalDetails->setVisible(open);
            technicalToggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
        });

        auto addDiag = [&](const QString &caption, const QString &value) {
            auto *label = manageDetail(diagnosticsForm, caption, value);
            diagnosticValues_[caption] = label;
            return label;
        };
        diagnosticsFolder_ = addDiag("Game folder", g_.folder);
        addDiag("Status", lib().status(g_));
        diagnosticsCwd_ = addDiag("Working directory", g_.workingDirectory);
        diagnosticsExecutable_ = addDiag("Executable", g_.executable);
        addDiag("Backend", g_.backend);
        addDiag("Recipe", g_.recipeId);
        addDiag("Selected runner", g_.runner);
        addDiag("Accepted revision", g_.runnerRevision)->setToolTip("Saving settings accepts the selected runner's current version.");
        addDiag("Locale", g_.locale.isEmpty() ? "System default" : g_.locale);
        addDiag("Time zone", g_.environment.value("TZ", "System default"));
        addDiag("Steam launch ID", g_.steamId);
        addDiag("Arguments", g_.arguments.join('\n'));
        QStringList diagEnv;
        for (auto it = g_.environment.begin(); it != g_.environment.end(); ++it)
            diagEnv.append(it.key() + '=' + it.value());
        addDiag("Environment", diagEnv.join('\n'));

        prefix_ = new QLabel(lib().prefix(g_.id), this);
        prefix_->setWordWrap(true);
        prefix_->setTextFormat(Qt::PlainText);
        prefix_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        prefix_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        diagnosticsForm->addRow("Prefix", prefix_);

        auto check = new QPushButton("Check again", technicalDetails);
        check->setObjectName("checkCompatibility");
        auto refresh = new QPushButton("Refresh Steam Linux Runtime…", technicalDetails);
        refresh->setObjectName("refreshSteamRuntime");
        auto result = manageDetail(diagnosticsForm, "Compatibility check", "—");
        result->setObjectName("compatibilityCheck");
        diagnosticsForm->addRow("", manageActions(technicalDetails, {check, refresh}));
        const auto inspect = [this, result, refresh, check] {
            try {
                const auto saved = lib().game(g_.id);
                const auto info = compatibilityDiagnostics(lib(), saved);
                refresh->setVisible(info["runtime_storage"] == "library" && !info["steam_runtime_version"].toString().isEmpty());
                check->setVisible(saved.backend == "umu");
                if (info.isEmpty()) { result->setText("No managed Windows prefix in use."); return; }
                QStringList lines;
                const auto runner = info["runner"].toString(), umu = info["umu"].toString();
                lines << "Resolved Proton: " + (runner.isEmpty() ? "Unresolved" : runner)
                      << "umu: " + (umu.isEmpty() ? "Unresolved" : umu);
                if (info.contains("steam_runtime"))
                    lines << "Steam Linux Runtime: " + info["steam_runtime"].toString() + " " +
                        info["steam_runtime_version"].toString() + " (" + info["runtime_storage"].toString() + ")";
                lines << "Windows ANSI code page: " + info["ansi_code_page"].toString("Unknown")
                      << "MS Gothic: " + info["ms_gothic"].toString();
                if (saved.locale.startsWith("ja") && info.contains("ansi_code_page") && info["ansi_code_page"] != "932")
                    lines << "Japanese text usually needs code page 932. Check the locale in Compatibility.";
                if (info["ms_gothic"] == "broken link")
                    lines << "Check the selected Proton build and try Setup Prefix before substituting fonts.";
                if (info.contains("read_error")) lines << info["read_error"].toString();
                result->setText(lines.join('\n'));
            } catch (const std::exception &error) {
                refresh->hide(); result->setText(QString::fromUtf8(error.what()));
            }
        };
        connect(technicalToggle, &QToolButton::toggled, result, [inspect](bool open) { if (open) inspect(); });
        connect(check, &QPushButton::clicked, result, inspect);
        connect(refresh, &QPushButton::clicked, this, [this, inspect] {
            if (!ensureSaved()) return;
            try {
                if (window_.runtimeJob_ || !window_.pendingLaunch_.isEmpty())
                    throw std::runtime_error("Wait for the current launch or download to finish.");
                auto saved = lib().game(g_.id);
                const auto info = compatibilityDiagnostics(lib(), saved);
                if (QMessageBox::question(this, "Refresh Steam Linux Runtime?",
                        "Download and verify a fresh copy of " + info["steam_runtime"].toString() +
                        " for all games using it in this library? This replaces version " + info["steam_runtime_version"].toString() +
                        " and uses a temporary prefix. Close all games first.", QMessageBox::Yes | QMessageBox::Cancel,
                        QMessageBox::Cancel) != QMessageBox::Yes) return;
                std::unique_ptr<QDialog> job(beginRuntimeRefresh(this, lib(), saved));
                if (job->exec() == QDialog::Accepted) window_.message("Steam Linux Runtime refreshed.");
                inspect();
            } catch (const std::exception &e) { QMessageBox::warning(this, "Cannot refresh runtime", QString::fromUtf8(e.what())); }
        });

        log_ = new QPlainTextEdit(this);
        log_->setReadOnly(true);
        QFile file(lib().gamePath(g_.id, "launch.log"));
        if (file.open(QIODevice::ReadOnly)) log_->setPlainText(QString::fromUtf8(file.read(1024 * 1024)));
        else log_->setPlainText("No launch log yet.");
        try {
            const auto operation = readJson(lib().gamePath(g_.id, "extra-launch.json"));
            if (!operation.isEmpty())
                log_->appendPlainText("\nLast one-time executable operation:\n" + QString::fromUtf8(QJsonDocument(operation).toJson()));
        } catch (const std::exception &e) {
            log_->appendPlainText("\nCannot read the one-time operation record: " + QString::fromUtf8(e.what()));
        }
        log_->setObjectName("launchLog");
        log_->setMinimumHeight(200);
        log_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        log_->setLineWrapMode(QPlainTextEdit::NoWrap);
        log_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        diagnosticsLayout->addWidget(manageHeading("Launch log", diagnosticsTab));
        diagnosticsLayout->addWidget(log_, 1);

        auto *exportReport = new QPushButton("Export diagnostic report…", this);
        exportReport->setObjectName("exportDiagnosticButton");
        exportReport->setToolTip("Save the game status, setup/operation state and current launch log as readable JSON. Review paths and log output before sharing.");
        diagnosticsLayout->addWidget(exportReport, 0, Qt::AlignLeft);
        connect(exportReport, &QPushButton::clicked, this, [this] { exportDiagnosticReportAction(); });
        return diagnosticsTab;
    }

    void exportDiagnosticReportAction() {
        const auto destination = QFileDialog::getSaveFileName(this, "Export diagnostic report",
            QDir::home().filePath("novelty-" + g_.id + "-diagnostic.json"), "JSON report (*.json)");
        if (destination.isEmpty()) return;
        try {
            const auto payload = QJsonDocument(diagnosticReport(lib(), g_.id)).toJson(QJsonDocument::Indented);
            QSaveFile report(destination);
            if (!report.open(QIODevice::WriteOnly) || report.write(payload) != payload.size() || !report.commit())
                throw std::runtime_error(("Cannot save diagnostic report: " + report.errorString()).toStdString());
            window_.message("Diagnostic report saved to " + destination);
        } catch (const std::exception &e) {
            QMessageBox::warning(this, "Cannot export report", QString::fromUtf8(e.what()));
        }
    }

    void buildFooter(QVBoxLayout *layout) {
        const auto removalIssue = lib().removalIssue(g_);
        removalNote_ = new QLabel(removalIssue, this);
        removalNote_->setWordWrap(true);
        removalNote_->setVisible(!removalIssue.isEmpty());
        layout->addWidget(removalNote_);
        layout->addSpacing(2);

        auto *bottom = new QHBoxLayout;
        remove_ = new QPushButton("Remove game…", this);
        remove_->setObjectName("removeGameButton");
        remove_->setEnabled(removalIssue.isEmpty());
        remove_->setToolTip(removalIssue);
        markDanger(remove_);
        connect(remove_, &QPushButton::clicked, this, [this] { window_.removeGame(g_.id, this); });

        buttons_ = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
        markPrimary(buttons_->button(QDialogButtonBox::Save));
        connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(buttons_, &QDialogButtonBox::accepted, this, [this] { saveChanges(true); });

        bottom->addWidget(remove_);
        bottom->addStretch();
        bottom->addWidget(buttons_);
        layout->addLayout(bottom);
    }

    void applyDialogStyles() {
        setStyleSheet(R"(
            QLabel#manageTitle { font-size: 20px; font-weight: 700; color: #f2f7ff; }
            QLabel#manageCover { background: #0c1829; border: 1px solid #243b58; border-radius: 7px; padding: 3px; }
            QLabel#manageDescription { background: #0f1e33; border: 1px solid #203550; border-radius: 7px; padding: 10px 12px; color: #c1d1e4; font-size: 13px; }
            QLabel#manageTags { background: #14263d; border: 1px solid #243b58; border-radius: 6px; padding: 7px 10px; color: #b9cde2; font-size: 12px; }
            QLabel#manageEditingStatus { background: #262118; border: 1px solid #59492a; border-left: 3px solid #dfb676; border-radius: 6px; padding: 7px 10px; color: #ebd09d; font-size: 12.5px; }
            QLabel#effectiveSetup { background: #0c1829; border: 1px solid #1f344f; border-radius: 6px; padding: 8px 10px; color: #c2d4e7; font-size: 12.5px; }
            QLabel[originBadge="true"] { background: #152840; border: 1px solid #284160; border-radius: 10px; padding: 2px 8px; color: #9db4ce; font-size: 11px; font-weight: 600; }
            QLabel[originBadge="true"][originKind="custom"] { background: #163351; border-color: #3d77ab; color: #9fd3ff; }
            QFrame[kpiCard="true"] { background: #0f1e33; border: 1px solid #203550; border-radius: 8px; }
            QLabel[kpiValue="true"] { font-size: 15px; font-weight: 700; color: #eef5ff; }
            QListWidget#saveSnapshots::item { padding: 7px 8px; }
            QPlainTextEdit#launchLog { font-family: monospace; background: #0a1524; border: 1px solid #203550; }
            QLabel:disabled { color: #6c819a; }
        )");
    }

    void wireValidationAndPolling() {
        connect(backend_, &QComboBox::currentIndexChanged, this, [this] { updateBackendControls(); });
        connect(requestedWinetricks_, &QLineEdit::textChanged, this, [this] { updateBackendControls(); });
        connect(exe_, &QLineEdit::textChanged, this, [this] { updateBackendControls(); });
        updateBackendControls();

        for (auto *form : {setupForm_, compatibilityForm_, advancedForm_}) {
            for (int i = 0; i < form->rowCount(); ++i) {
                auto *labelItem = form->itemAt(i, QFormLayout::LabelRole);
                auto *fieldItem = form->itemAt(i, QFormLayout::FieldRole);
                auto *label = labelItem ? qobject_cast<QLabel *>(labelItem->widget()) : nullptr;
                auto *field = fieldItem ? fieldItem->widget() : nullptr;
                if (label && field) (field->focusProxy() ? field->focusProxy() : field)->setAccessibleName(label->text());
            }
        }

        for (const auto &field : QList<QPair<QString, QLineEdit *>>{
                 {"executable", exe_}, {"working_directory", cwd_}, {"umu_launcher", umuSelector_},
                 {"umu_game_id", umuGameId_}, {"store", gameStore_}, {"steam_id", steamId_}})
            connect(field.second, &QLineEdit::textChanged, this, [this, key = field.first] { markCustom(key); });
        connect(args_, &QPlainTextEdit::textChanged, this, [this] { markCustom("arguments"); });
        // TZ remains a normal recipe/environment key. Both editors share one saved override.
        connect(timeZone_, &QComboBox::currentTextChanged, this, [this](const QString &value) {
            QStringList lines;
            for (const auto &line : env_->toPlainText().split('\n', Qt::SkipEmptyParts))
                if (!line.contains('=') || line.section('=', 0, 0).trimmed() != "TZ") lines.append(line);
            if (!value.isEmpty()) lines.append("TZ=" + value);
            env_->setPlainText(lines.join('\n'));
        });
        connect(env_, &QPlainTextEdit::textChanged, this, [this] {
            QString zone;
            for (const auto &line : env_->toPlainText().split('\n'))
                if (line.section('=', 0, 0).trimmed() == "TZ") zone = line.section('=', 1);
            const QSignalBlocker block(timeZone_);
            timeZone_->setCurrentText(zone);
            markCustom("environment");
        });

        checkpointForm();
        updateEditing();
        updateDetails();

        auto *poll = new QTimer(this);
        poll->setInterval(1000);
        connect(poll, &QTimer::timeout, this, [this] { pollLiveStatus(); });
        poll->start();

        for (auto *button : findChildren<QPushButton *>()) button->setAutoDefault(false);
        buttons_->button(QDialogButtonBox::Save)->setDefault(true);
    }

    void updateBackendControls() {
        const bool proton = backend_->currentData() == "umu";
        const bool steam = backend_->currentData() == "steam";
        for (const auto &key : {QString("runner"), QString("winetricks")}) {
            const bool enabled = proton || (key == "winetricks" && !requestedWinetricks_->text().trimmed().isEmpty());
            auto *row = originLabels_[key]->parentWidget();
            row->setEnabled(enabled);
            if (auto *label = compatibilityForm_->labelForField(row)) label->setEnabled(enabled);
        }
        for (const auto key : {"locale", "timeZone"}) {
            auto *row = originLabels_[key]->parentWidget();
            row->setEnabled(!steam);
            if (auto *label = compatibilityForm_->labelForField(row)) label->setEnabled(!steam);
        }

        for (QWidget *field : QList<QWidget *>{umuSelector_, umuGameId_, gameStore_, steamId_, args_, env_}) {
            const bool enabled = field == steamId_ ? steam : (field == args_ || field == env_) ? !steam : proton;
            field->setEnabled(enabled);
            if (auto *label = advancedForm_->labelForField(field)) label->setEnabled(enabled);
        }
        tools_->setEnabled(proton);
        prepare_->setEnabled(proton);
        const auto verbs = requestedWinetricks_->text().simplified().remove(' ').split(',');
        requestFonts_->setEnabled(proton && !verbs.contains("fakejapanese") && !verbs.contains("cjkfonts"));
        runExtra_->setEnabled(proton);
        for (auto *action : tools_->findChildren<QPushButton *>())
            action->setEnabled(proton && (action != debug_ || (!g_.installPending && QFileInfo(exe_->text()).isFile())));
        addToSteam_->setEnabled(!steam && !exe_->text().isEmpty() && !g_.installPending);
    }

    void addToSteamAction() {
        if (!ensureSaved()) return;
        window_.addToSteam(g_.id, this);
    }

    QByteArray formState() const {
        QStringList edits = explicitEdits_.values(), resets = resetKeys_.values();
        edits.sort();
        resets.sort();
        QJsonObject state{
            {"name", name_->text()}, {"executable", exe_->text()}, {"cwd", cwd_->text()},
            {"backend", backend_->currentData().toString()}, {"runner", runnerChoice(runner_)}, {"locale", locale_->currentText()},
            {"winetricks", requestedWinetricks_->text()}, {"arguments", args_->toPlainText()}, {"environment", env_->toPlainText()},
            {"umu", umuSelector_->text()}, {"gameid", umuGameId_->text()}, {"store", gameStore_->text()}, {"steamid", steamId_->text()},
            {"mappings", mappingArray(draftMappings_)}, {"mapping_edit", mappingPath_->isModified() ? mappingPath_->text() : QString()},
            {"mapping_modified", mappingPath_->isModified()}, {"server_link", serverGameKey_->text()},
            {"custom", QJsonArray::fromStringList(edits)}, {"reset", QJsonArray::fromStringList(resets)}
        };
        if (auto *installer = findChild<QLineEdit *>("pendingInstaller")) state["installer"] = installer->text();
        return QJsonDocument(state).toJson(QJsonDocument::Compact);
    }

    void checkpointForm() { savedFormState_ = formState(); }
    bool hasPending() const { return formState() != savedFormState_; }

    bool ensureSaved() {
        if (lib().busy(g_.id)) {
            QMessageBox::warning(this, "Read-only", "Wait until the operation finishes or recovery is complete.");
            return false;
        }
        if (!hasPending()) return true;
        QMessageBox prompt(QMessageBox::Question, "Unsaved changes", "Save pending changes before continuing?",
                           QMessageBox::Save | QMessageBox::Cancel, this);
        prompt.setObjectName("manageUnsavedChanges");
        prompt.setDefaultButton(QMessageBox::Cancel);
        return prompt.exec() == QMessageBox::Save && saveChanges(false);
    }

    bool saveChanges(bool close) {
        try {
            if (lib().busy(g_.id)) throw std::runtime_error("Settings are read-only while this game is busy or needs recovery.");
            auto edited = g_;
            const auto current = lib().game(g_.id);
            auto beforeSettings = g_.json(), currentSettings = current.json();
            beforeSettings.remove("metadata");
            currentSettings.remove("metadata");
            if (beforeSettings != currentSettings)
                throw std::runtime_error("Settings changed outside this dialog. Reopen Manage before saving.");
            edited.metadata = current.metadata;
            edited.name = name_->text().trimmed();
            edited.executable = exe_->text();
            edited.workingDirectory = cwd_->text().trimmed();
            if (resetKeys_.contains("runner")) edited.selectRunner({});
            else if (runnerEdited_) {
                const auto chosen = runnerChoice(runner_).trimmed();
                if (chosen.isEmpty() && !edited.recipeBase.value("runner").toString().isEmpty()) {
                    edited.runner.clear();
                    edited.runnerRevision.clear();
                    edited.runnerSelector.clear();
                    edited.recipeOverrides["runner"] = QString();
                } else {
                    edited.selectRunner(chosen);
                }
            }
            edited.locale = locale_->currentText();
            edited.backend = backend_->currentData().toString();
            edited.steamId = steamId_->text().trimmed();
            if (edited.backend == "umu" && !edited.workingDirectory.isEmpty() && !QFileInfo(edited.workingDirectory).isDir())
                throw std::runtime_error("Choose an existing working directory.");
            const auto launcher = umuSelector_->text().trimmed(), gameId = umuGameId_->text().trimmed();
            if (!launcher.isEmpty() && !QDir::isAbsolutePath(launcher) &&
                !QRegularExpression("^umu-(latest|[0-9]+(?:[.][0-9]+)*)$").match(launcher).hasMatch())
                throw std::runtime_error("Choose a managed umu selector or an absolute launcher path.");
            if (!gameId.isEmpty() && !QRegularExpression("^[A-Za-z0-9_-]{1,80}$").match(gameId).hasMatch())
                throw std::runtime_error("umu game IDs may contain letters, digits, underscores and dashes (up to 80 characters).");
            if (edited.umuLauncher != launcher) {
                edited.umuLauncher = launcher;
                edited.umuResolved = launcher.isEmpty() ? QString() : resolveUmuSelector(lib().root(), launcher);
            }
            edited.umuGameId = gameId;
            edited.store = gameStore_->text().trimmed();
            edited.winetricks.clear();
            for (const auto &entry : requestedWinetricks_->text().split(',', Qt::SkipEmptyParts)) {
                const auto verb = entry.trimmed();
                if (verb.isEmpty()) continue;
                if (!edited.winetricks.contains(verb)) edited.winetricks.append(verb);
            }
            validateWinetricks(edited.winetricks);
            if (!edited.winetricks.isEmpty() && edited.backend != "umu")
                throw std::runtime_error("Winetricks components require the umu backend.");
            edited.arguments = args_->toPlainText().split('\n', Qt::SkipEmptyParts);
            edited.environment.clear();
            for (auto line : env_->toPlainText().split('\n', Qt::SkipEmptyParts)) {
                const int pos = line.indexOf('=');
                if (pos <= 0) throw std::runtime_error("Environment entries must use KEY=value.");
                const auto key = line.left(pos).trimmed(), val = line.mid(pos + 1);
                if (!supportedGameEnvironment(key, val))
                    throw std::runtime_error(("Unsupported game environment variable " + key + ".").toStdString());
                edited.environment.insert(key, val);
            }
            const auto effectiveSettings = recipeSettingsSnapshot(edited);
            if (resetKeys_.contains("timeZone") && effectiveSettings["environment"] == edited.recipeBase.value("environment"))
                edited.recipeOverrides.remove("environment");
            static const QSet<QString> resettable{"backend", "runner", "locale", "winetricks"};
            for (const auto &key : explicitEdits_) {
                if (key == "runner") continue;
                if (!resettable.contains(key) && !edited.recipeOverrides.contains(key) &&
                    effectiveSettings[key] == edited.recipeBase.value(key)) continue;
                edited.recipeOverrides[key] = effectiveSettings[key];
            }
            for (const auto &key : resetKeys_) if (key != "timeZone") edited.recipeOverrides.remove(key);
            if (auto *installer = findChild<QLineEdit *>("pendingInstaller")) edited.installer = installer->text().trimmed();

            const auto saveConfig = editedSaveMappings();
            const bool savePathChanged = mappingsEdited_;
            const bool serverLinkChanged = serverGameKey_->isModified();
            lib().save(edited, saveConfig ? &*saveConfig : nullptr);
            g_ = lib().game(g_.id);
            overviewTitle_->setText(g_.name);
            overviewExecutable_->setText(QFileInfo(g_.executable).fileName());
            overviewExecutable_->setToolTip(g_.executable);
            diagnosticsExecutable_->setText(g_.executable);
            diagnosticsCwd_->setText(g_.workingDirectory);
            recipeState_->setText("Current: " + recipeName_ + (g_.recipeOverrides.isEmpty() ? QString() : " (Modified)"));
            mappingPath_->setModified(false);
            serverGameKey_->setModified(false);
            committedServerLink_ = serverGameKey_->text();
            mappingsEdited_ = false;
            explicitEdits_.clear();
            resetKeys_.clear();
            runnerEdited_ = false;
            renderSaveStatus();
            updateOrigins();
            updateEffective();
            if (savePathChanged && !loadSaveConfig(lib(), g_.id).mappings.isEmpty()) {
                const auto root = lib().root(), id = g_.id;
                try {
                    runSaveOperation(this, "Checking saved progress",
                        "Verifying the selected save location…", [root, id] {
                            Library worker(root);
                            return createSaveSnapshot(worker, id);
                        });
                } catch (const std::exception &e) {
                    if (!QString::fromUtf8(e.what()).startsWith("No saved data yet")) {
                        const auto issue = "Save location was saved, but progress could not be captured: " + QString::fromUtf8(e.what());
                        lib().recordStatus(g_.id, "Save needs attention", issue);
                        window_.message(issue);
                    }
                }
            }
            if ((savePathChanged || serverLinkChanged) && lib().status(lib().game(g_.id)) != "Save needs attention") {
                try {
                    if (loadSaveServerConfig(lib()).enabled) {
                        lib().recordStatus(g_.id, "Sync pending", "Checking updated save settings with the server.");
                        QTimer::singleShot(0, &window_, [w = &window_] { w->retryPendingServerSaves(); });
                    }
                } catch (const std::exception &) { /* Settings remain available for review. */ }
            }
            checkpointForm();
            if (close) accept();
            return true;
        } catch (const std::exception &e) {
            QMessageBox::warning(this, "Cannot save", QString::fromUtf8(e.what()));
            return false;
        }
    }

    void updateDetails() {
        const auto latest = lib().game(g_.id);
        QStringList environment;
        for (auto it = latest.environment.begin(); it != latest.environment.end(); ++it)
            environment.append(it.key() + '=' + it.value());
        const QMap<QString, QString> details{
            {"Game folder", latest.folder}, {"Working directory", latest.workingDirectory},
            {"Status", lib().status(latest)}, {"Executable", latest.executable},
            {"Backend", latest.backend}, {"Recipe", latest.recipeId},
            {"Selected runner", latest.runner}, {"Accepted revision", latest.runnerRevision},
            {"Locale", latest.locale.isEmpty() ? "System default" : latest.locale},
            {"Time zone", latest.environment.value("TZ", "System default")},
            {"Steam launch ID", latest.steamId}, {"Arguments", latest.arguments.join('\n')},
            {"Environment", environment.join('\n')}
        };
        for (auto it = details.begin(); it != details.end(); ++it)
            diagnosticValues_[it.key()]->setText(it.value().isEmpty() ? QString("—") : it.value());
        prefix_->setText(lib().prefix(g_.id));
        overviewTitle_->setText(latest.name);
        overviewExecutable_->setText(QFileInfo(latest.executable).fileName());
        overviewExecutable_->setToolTip(latest.executable);
        overviewRecipe_->setText(latest.recipeId == g_.recipeId ? recipeName_ : latest.recipeId);
    }

    void updateEditing() {
        const bool active = lib().supervisorActive(g_.id);
        const auto recovery = lib().recoveryIssue(g_.id);
        const bool editable = !active && recovery.isEmpty();
        const auto state = lib().status(lib().game(g_.id));
        overviewStatus_->setText(state);
        editingStatus_->setText(active ? (state == "Running" ? "Game running · inspection only" : "Operation in progress · inspection only") :
            recovery.isEmpty() ? componentNotice_ : "Recovery required · " + recovery);
        editingStatus_->setVisible(!editable || !componentNotice_.isEmpty());
        tabs_->widget(1)->setEnabled(editable);
        tabs_->widget(3)->setEnabled(editable);
        tabs_->widget(4)->setEnabled(editable);
        editMetadata_->setEnabled(editable);
        metadataDialog_->setEnabled(editable);
        buttons_->button(QDialogButtonBox::Save)->setEnabled(editable);
        const auto issue = lib().removalIssue(lib().game(g_.id));
        remove_->setEnabled(editable && issue.isEmpty());
        remove_->setToolTip(issue);
        removalNote_->setText(issue);
        removalNote_->setVisible(editable && !issue.isEmpty());
        mappingPath_->setReadOnly(!editable);
        serverGameKey_->setReadOnly(!editable);
        for (auto *action : saveActions_) {
            bool enabled = editable;
            if (action == editLocation_ || action == removeLocation_) enabled &= confirmedLocations_->currentRow() >= 0;
            if (action == restoreSnapshot_) enabled &= snapshots_->count() > 0;
            if (action == undoPeerTransfer_) enabled &= QFileInfo::exists(lib().gamePath(g_.id, "save-transfer-undo.json"));
            if (action == syncFromPeer_ || action == undoPeerTransfer_) {
                try { enabled &= !loadSaveServerConfig(lib()).enabled; } catch (...) { enabled = false; }
            }
            action->setEnabled(enabled);
        }
        saveCandidates_->setEnabled(editable);
    }

    void pollLiveStatus() {
        try {
            updateEditing();
            updateDetails();
            if (!log_->textCursor().hasSelection()) {
                const auto logPath = lib().gamePath(g_.id, "launch.log");
                const auto opPath = lib().gamePath(g_.id, "extra-launch.json");
                const QFileInfo logInfo(logPath), opInfo(opPath);
                const qint64 logSize = logInfo.exists() ? logInfo.size() : -1;
                const qint64 logMtime = logInfo.exists() ? logInfo.lastModified().toMSecsSinceEpoch() : -1;
                const qint64 opMtime = opInfo.exists() ? opInfo.lastModified().toMSecsSinceEpoch() : -1;
                if (logSize != lastLogSize_ || logMtime != lastLogMtime_ || opMtime != lastOpMtime_) {
                    lastLogSize_ = logSize;
                    lastLogMtime_ = logMtime;
                    lastOpMtime_ = opMtime;
                    QFile currentLog(logPath);
                    if (currentLog.open(QIODevice::ReadOnly)) {
                        auto contents = QString::fromUtf8(currentLog.read(1024 * 1024));
                        const auto operation = readJson(opPath);
                        if (!operation.isEmpty())
                            contents += "\nLast one-time executable operation:\n" + QString::fromUtf8(QJsonDocument(operation).toJson());
                        if (contents != log_->toPlainText()) {
                            const int position = log_->verticalScrollBar()->value();
                            const bool tail = position == log_->verticalScrollBar()->maximum();
                            log_->setPlainText(contents);
                            log_->verticalScrollBar()->setValue(tail ? log_->verticalScrollBar()->maximum() : position);
                        }
                    }
                }
            }
            const auto status = readJson(lib().gamePath(g_.id, "status.json"));
            updateDiagnosticBanner(status);
        } catch (const std::exception &e) {
            editingStatus_->setText(QString::fromUtf8(e.what()));
            editingStatus_->show();
        }
    }

    void updateDiagnosticBanner(const QJsonObject &status) {
        const auto msg = status["message"].toString();
        const auto state = status["state"].toString();
        error_->setText(msg);
        const bool isError = state == "Needs attention" || state == "Save needs attention" ||
                             state == "Save conflict" || state == "Recovery required";
        const bool isWarn = state == "Interrupted" || state == "Sync pending";
        if (isError) {
            error_->setStyleSheet("background: #2c1922; border: 1px solid #7d424d; border-left: 3px solid #e99494; "
                                  "border-radius: 6px; padding: 8px 10px; color: #f6b8bc;");
        } else if (isWarn) {
            error_->setStyleSheet("background: #262118; border: 1px solid #59492a; border-left: 3px solid #dfb676; "
                                  "border-radius: 6px; padding: 8px 10px; color: #ebd09d;");
        } else {
            error_->setStyleSheet("background: #10243b; border: 1px solid #26486d; border-left: 3px solid #62a4dc; "
                                  "border-radius: 6px; padding: 8px 10px; color: #c9def3;");
        }
        errorPanel_->setVisible(!msg.isEmpty());
        if (!msg.isEmpty()) {
            const int h = std::clamp(error_->sizeHint().height() + 4, 38, 96);
            errorPanel_->setFixedHeight(h);
        }
    }

    Window &window_;
    Game g_;
    QJsonObject librarySettings_;
    QString recipeName_;
    QSet<QString> explicitEdits_, resetKeys_;
    bool resettingField_ = false;
    bool runnerEdited_ = false;
    QByteArray savedFormState_;

    QTabWidget *tabs_ = nullptr;
    QString componentNotice_;
    QLabel *editingStatus_ = nullptr;
    QLabel *removalNote_ = nullptr;
    QPushButton *remove_ = nullptr;
    QDialogButtonBox *buttons_ = nullptr;

    // Overview
    QFormLayout *overviewForm_ = nullptr;
    QLabel *overviewCover_ = nullptr, *overviewTitle_ = nullptr, *overviewStatus_ = nullptr;
    QLabel *overviewRecipe_ = nullptr, *overviewExecutable_ = nullptr, *overviewOriginal_ = nullptr;
    QLabel *overviewDeveloper_ = nullptr, *overviewTags_ = nullptr;
    SynopsisView *overviewDescription_ = nullptr;
    QToolButton *allTags_ = nullptr;
    QPushButton *editMetadata_ = nullptr;

    // Metadata sub-dialog
    QDialog *metadataDialog_ = nullptr;
    VndbClient *vndbClient_ = nullptr;
    QLineEdit *metadataQuery_ = nullptr;
    QPushButton *metadataSearch_ = nullptr, *linkMetadata_ = nullptr, *refreshMetadata_ = nullptr, *unlinkMetadata_ = nullptr;
    QListWidget *metadataResults_ = nullptr;
    QLabel *metadataStatus_ = nullptr, *vndbLink_ = nullptr, *matchedTitle_ = nullptr, *original_ = nullptr;
    QLabel *expected_ = nullptr, *developers_ = nullptr, *publishers_ = nullptr, *contentTags_ = nullptr;
    QPlainTextEdit *description_ = nullptr;

    // Setup
    QFormLayout *setupForm_ = nullptr;
    QLineEdit *name_ = nullptr, *exe_ = nullptr, *cwd_ = nullptr;
    QLabel *location_ = nullptr, *recipeState_ = nullptr;
    QComboBox *recipeChoice_ = nullptr;
    QPushButton *applyMatchedRecipe_ = nullptr, *addToSteam_ = nullptr;

    // Saves
    QLabel *confirmedLabel_ = nullptr, *discoveryStatus_ = nullptr, *candidateLabel_ = nullptr;
    QLabel *snapshotsEmpty_ = nullptr, *saveMessage_ = nullptr;
    QListWidget *confirmedLocations_ = nullptr, *saveCandidates_ = nullptr, *snapshots_ = nullptr;
    QLineEdit *serverGameKey_ = nullptr, *mappingPath_ = nullptr;
    QPushButton *addLocation_ = nullptr, *editLocation_ = nullptr, *removeLocation_ = nullptr;
    QPushButton *browseSave_ = nullptr, *restoreSnapshot_ = nullptr, *syncFromPeer_ = nullptr;
    QPushButton *undoPeerTransfer_ = nullptr, *resolveServer_ = nullptr;
    QList<QWidget *> saveActions_;
    QList<SaveMapping> draftMappings_;
    bool mappingsEdited_ = false;
    QJsonArray committedMappings_;
    QString committedServerLink_;
    int editingMapping_ = -1;

    // Compatibility
    QFormLayout *compatibilityForm_ = nullptr;
    QComboBox *backend_ = nullptr, *runner_ = nullptr, *locale_ = nullptr, *timeZone_ = nullptr;
    QLineEdit *requestedWinetricks_ = nullptr;
    QPushButton *requestFonts_ = nullptr;
    QLabel *effective_ = nullptr;
    QPushButton *prepare_ = nullptr;
    QMap<QString, QLabel *> originLabels_;
    QMap<QString, QToolButton *> resetButtons_;

    // Advanced
    QFormLayout *advancedForm_ = nullptr;
    QLineEdit *steamId_ = nullptr, *umuSelector_ = nullptr, *umuGameId_ = nullptr, *gameStore_ = nullptr;
    QPlainTextEdit *args_ = nullptr, *env_ = nullptr;
    QWidget *tools_ = nullptr;
    QPushButton *debug_ = nullptr, *runExtra_ = nullptr;

    // Diagnostics
    QMap<QString, QLabel *> diagnosticValues_;
    QLabel *diagnosticsFolder_ = nullptr, *diagnosticsCwd_ = nullptr, *diagnosticsExecutable_ = nullptr;
    QLabel *prefix_ = nullptr, *error_ = nullptr;
    QScrollArea *errorPanel_ = nullptr;
    QPlainTextEdit *log_ = nullptr;
    qint64 lastLogSize_ = -1, lastLogMtime_ = -1, lastOpMtime_ = -1;
};

void Window::manage() { manageTab({}); }
void Window::manageTab(const QString &tab, const QString &component) {
    auto g = selected();
    if (!library_ || g.id.isEmpty() || g.id == model_->preparingGame ||
        g.id == model_->peerDownload || model_->remoteGames.contains(g.id)) return;
    QJsonObject librarySettings;
    try { librarySettings = library_->settings(); }
    catch (const std::exception &error) { message(QString::fromUtf8(error.what())); return; }
    ManageDialog dialog(*this, std::move(g), std::move(librarySettings));
    dialog.showSection(tab, component);
    dialog.exec();
    refresh();
}
void Window::removeGame(const QString &id, QDialog *manageDialog) {
    if (!library_ || id.isEmpty() || removing_) return;
    try {
        const auto g = library_->game(id);
        auto plan = library_->planRemoval(g.id);
        SaveServerConfig server;
        AcceptedServerSave accepted;
        bool canDeleteRemote = false;
        try {
            server = loadSaveServerConfig(*library_);
            accepted = loadAcceptedServerSave(*library_, id);
            canDeleteRemote = server.enabled && accepted.present && accepted.revision > 0 &&
                accepted.serverId == server.serverId && accepted.gameKey == defaultServerGameKey(*library_, id);
        } catch (const std::exception &) { /* Local removal works without a configured server. */ }
        QMessageBox confirm(manageDialog ? static_cast<QWidget *>(manageDialog) : this);
        confirm.setObjectName("removeGameDialog"); confirm.setWindowTitle("Uninstall game");
        confirm.setIcon(QMessageBox::Warning);
        confirm.setTextFormat(Qt::PlainText);
        confirm.setText("Remove “" + g.name + "” from this device?");
        const bool canKeep = !g.uninstalled && !g.installPending && QFileInfo(g.folder).isDir();
        confirm.setInformativeText(canKeep
            ? "The game folder and prefix will be deleted. Only mapped local saves can be backed up. "
              "Keep playtime and backups by leaving the first box clear. Paired devices keep their copies."
            : "This removes the entry, prefix, any remaining game files, local saves and playtime. Paired devices keep their copies.");
        confirm.setStandardButtons(QMessageBox::Yes | QMessageBox::No);
        confirm.setDefaultButton(QMessageBox::No);
        if (g.backend == "native")
            confirm.setInformativeText(confirm.informativeText() + " Saves outside Games, including ~/.renpy, stay in place.");
        auto local = new QCheckBox("Delete local saves, playtime and settings", &confirm);
        local->setObjectName("deleteLocalProgress");
        local->setChecked(!canKeep); local->setEnabled(canKeep);
        auto syncedSaves = new QCheckBox("Delete all save revisions on the server", &confirm);
        syncedSaves->setObjectName("deleteSyncedSaves"); syncedSaves->setEnabled(canDeleteRemote);
        syncedSaves->setToolTip(canDeleteRemote ? "Remove all revisions of " + accepted.gameKey + " on " + server.url.host()
            : "Requires a configured server and a previously accepted save revision. Server playtime storage is unavailable.");
        auto *grid = qobject_cast<QGridLayout *>(confirm.layout());
        auto *actions = confirm.findChild<QDialogButtonBox *>();
        if (!grid || !actions || grid->indexOf(actions) < 0)
            throw std::runtime_error("Cannot show both removal options.");
        int row, column, rows, columns;
        grid->getItemPosition(grid->indexOf(actions), &row, &column, &rows, &columns);
        grid->removeWidget(actions);
        grid->addWidget(local, row, 1, 1, -1);
        grid->addWidget(syncedSaves, row + 1, 1, 1, -1);
        grid->addWidget(actions, row + 2, column, rows, columns);
        auto *accept = confirm.button(QMessageBox::Yes);
        accept->setObjectName("confirmRemoval");
        accept->setText(canKeep ? "Uninstall" : "Delete");
        confirm.button(QMessageBox::No)->setText("Cancel");
        connect(local, &QCheckBox::toggled, &confirm, [accept](bool purge) {
            accept->setText(purge ? "Delete" : "Uninstall");
        });
        if (confirm.exec() != QMessageBox::Yes) return;
        plan.keepProgress = !local->isChecked();
        const bool eraseServer = canDeleteRemote && syncedSaves->isChecked();
        if (eraseServer && QMessageBox::warning(this, "Delete server saves?",
            "Permanently remove every save revision for this game on " + server.url.host() +
            "? Other devices may still have local copies.", QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
        removing_ = true; ++scanGeneration_; scanDelay_.stop(); copyTracker_.clear(); selectGame();
        const auto root = library_->root();
        auto work = std::async(std::launch::async, [root, plan, server, accepted, eraseServer] {
            Library lib(root);
            auto result = lib.remove(plan);
            QString serverIssue;
            if (eraseServer) {
                try {
                    SaveServerClient(server.url, server.token).erase(accepted.gameKey,
                        {accepted.serverId, accepted.revision, accepted.snapshotId, 0});
                } catch (const std::exception &error) { serverIssue = QString::fromUtf8(error.what()); }
            }
            return std::pair{result, serverIssue};
        });
        OperationProgress progress(manageDialog ? static_cast<QWidget *>(manageDialog) : this); progress.setObjectName("removalProgress"); progress.setWindowTitle("Removing game"); progress.setWindowFlag(Qt::WindowCloseButtonHint, false);
        auto progressLayout = new QVBoxLayout(&progress); progressLayout->addWidget(new QLabel("Removing " + g.name + "…", &progress)); progress.resize(420, 100);
        QTimer poll; poll.setInterval(60); connect(&poll, &QTimer::timeout, &progress, [&] { if (work.wait_for(std::chrono::seconds(0)) == std::future_status::ready) progress.accept(); });
        poll.start(); progress.exec(); poll.stop();
        const auto [result, serverIssue] = work.get(); removing_ = false;
        invalidateCover(metadataCoverPath(library_->dataRoot(), g.id));
        if (manageDialog) manageDialog->reject();
        refresh(); scanDelay_.start();
        if (!serverIssue.isEmpty()) QMessageBox::warning(this, "Server deletion unconfirmed",
            "Local removal completed. The server did not confirm deletion. " + serverIssue);
        if (result.cleanupPaths.isEmpty() && result.recoveryMessage.isEmpty())
            message(plan.keepProgress ? "Uninstalled " + g.name + ". Playtime and save backups kept. Reinstall via Manage → Relink folder."
                                      : "Removed " + g.name + " and its local game data.");
        else {
            message("Removed the library entry; some files still need cleanup.");
            QMessageBox::warning(this, "Removal incomplete", result.recoveryMessage + "\n\nUse Rescan to retry recovery. Remaining folders:\n\n" + result.cleanupPaths.join("\n\n"));
        }
    } catch (const std::exception &e) {
        removing_ = false; refresh(); scanDelay_.start(); QMessageBox::warning(manageDialog ? static_cast<QWidget *>(manageDialog) : this, "Cannot remove game", QString::fromUtf8(e.what()));
    }
}
void Window::relinkGame() {
    const auto g = selected(); if (!library_ || g.id.isEmpty() || model_->remoteGames.contains(g.id)) return;
    QDialog dialog(this); dialog.setObjectName("relinkDialog"); dialog.setWindowTitle("Relink folder — " + g.name); dialog.resize(800, 520);
    auto layout = new QVBoxLayout(&dialog); layout->setContentsMargins(18, 16, 18, 16); layout->setSpacing(12);
    QVBoxLayout *relinkCardBody = nullptr;
    layout->addWidget(sectionCard("New game paths", &dialog, &relinkCardBody));
    auto form = new QFormLayout; form->setHorizontalSpacing(16); form->setVerticalSpacing(11);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto folder = new QLineEdit(g.folder, &dialog); folder->setObjectName("relinkFolder");
    auto exe = new QLineEdit(&dialog); exe->setObjectName("relinkExecutable");
    auto cwd = new QLineEdit(&dialog); cwd->setObjectName("relinkWorkingDirectory");
    form->addRow("New game folder", pathField(folder, &dialog, true, "Locate this game's folder"));
    form->addRow("Executable", pathField(exe, &dialog, false, "Choose this game's executable"));
    form->addRow("Working directory", pathField(cwd, &dialog, true, "Choose working directory")); relinkCardBody->addLayout(form);
    QVBoxLayout *previewCardBody = nullptr;
    layout->addWidget(sectionCard("Summary", &dialog, &previewCardBody), 1);
    auto preview = new QLabel(&dialog); preview->setTextFormat(Qt::PlainText); preview->setWordWrap(true);
    preview->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    preview->setStyleSheet("color: #b8cbe0; padding: 2px 0;");
    previewCardBody->addWidget(preview, 1);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog); layout->addWidget(buttons);
    auto apply = buttons->button(QDialogButtonBox::Save); apply->setText("Relink"); apply->setObjectName("applyRelink"); markPrimary(apply);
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
            if (g.uninstalled) text = "Keep this game’s settings, playtime and backups. After relinking, prepare the prefix if needed and restore your snapshot in Manage → Saves.";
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
        try {
            library_->relink(*plan); dialog.accept();
        }
        catch (const std::exception &e) { QMessageBox::warning(&dialog, "Cannot relink", QString::fromUtf8(e.what())); updatePreview(false); }
    });
    updatePreview(true);
    if (dialog.exec() == QDialog::Accepted) {
        refresh(); scanDelay_.start();
        message(g.uninstalled ? "Game relinked. Prepare the prefix if needed, then restore your backup in Manage → Saves."
                              : "Folder relinked. This game's settings and prefix were kept.");
    }
}
} // namespace novelty
