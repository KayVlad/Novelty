#include "library_picker.h"
#include "library_setup.h"
#include "window_internal.h"
#include <QtCore/qlockfile.h>
#include <QtGui/qshortcut.h>
#include <QtSql/qsqlquery.h>
#include <QtWidgets/qbuttongroup.h>
#include <algorithm>

namespace novelty {
namespace {
QString registryPath() { return appDataDirectory() + "/libraries.json"; }
QString databasePath(const QString &path) { return path + "/.novelty/library.sqlite"; }
QString escaped(QString text) { return text.replace('&', "&&"); }
struct Title { QString name, id, path, library; bool installed; };
struct Catalog { QString profile; int count = 0; QList<Title> titles; };

// Looking at another library must not run migrations, recovery, discovery or networking.
Catalog inspectCatalog(const QString &path, const QString &name = {}) {
    Catalog result;
    const auto file = databasePath(path);
    if (!QFileInfo(file).isFile() || QFileInfo(file).isSymLink() || QFileInfo(path + "/.novelty").isSymLink()) return {};
    const auto connection = QUuid::createUuid().toString();
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
        db.setDatabaseName(file);
        db.setConnectOptions("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=150");
        if (db.open()) {
            QSqlQuery query(db);
            if (query.exec("SELECT value,(SELECT count(*) FROM games) FROM settings WHERE key='profile_id'") && query.next()) {
                result.profile = query.value(0).toString();
                result.count = query.value(1).toInt();
                if (QUuid(result.profile).isNull()) result = {};
            }
            if (!name.isEmpty() && !result.profile.isEmpty() &&
                query.exec("SELECT id, json_extract(config,'$.name'), json_extract(config,'$.uninstalled'), json_extract(config,'$.install_pending') FROM games")) {
                while (query.next()) {
                    auto id = query.value(0).toString();
                    if (!QUuid(id).isNull()) result.titles.append({query.value(1).toString(), id, path, name,
                        !query.value(2).toBool() && !query.value(3).toBool()});
                }
            }
        }
    }
    QSqlDatabase::removeDatabase(connection);
    return result;
}

class Titles final : public QAbstractListModel {
public:
    QList<Title> rows;
    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : rows.size(); }
    QVariant data(const QModelIndex &index, int role) const override {
        if (!index.isValid() || index.row() >= rows.size()) return {};
        const auto &row = rows[index.row()];
        if (role == Qt::DisplayRole) return row.name;
        if (role == DeveloperRole) return row.installed ? row.library : row.library + " · Not installed";
        if (role == LaunchableRole) return row.installed;
        if (role == CoverRole) return metadataCoverPath(row.path + "/.novelty", row.id);
        if (role == Qt::ToolTipRole) return (row.name + "\n" + row.path).toHtmlEscaped();
        return {};
    }
};
}

LibraryPicker::LibraryPicker(Window &window, QWidget *parent)
    : QPushButton(uiIcon("folder"), "Libraries", parent), window_(window) {
    setObjectName("libraryPicker");
    setCursor(Qt::PointingHandCursor);
    setStyleSheet(QString(R"(
        QPushButton { background:#173857; border:1px solid #3b6890; color:#d5ecff;
                      padding:6px 25px 6px 10px; font-weight:600; }
        QPushButton:hover, QPushButton:pressed { background:#244f76; border-color:#80caff; }
        QPushButton::menu-indicator { image:url("%1"); width:13px; height:13px;
                                     subcontrol-origin:padding; subcontrol-position:center right; right:8px; }
    )").arg(uiAssetPath("chevron-down")));
    window_.installEventFilter(this);
    auto popup = new QMenu(this);
    popup->setObjectName("librariesMenu");
    popup->setMinimumWidth(284);
    popup->setStyleSheet("QMenu::item { padding: 10px 24px 10px 14px; }");
    setMenu(popup);
    connect(popup, &QMenu::aboutToShow, this, &LibraryPicker::populate);
    new QShortcut(QKeySequence("Ctrl+L"), this, [this] { if (isVisible()) showMenu(); });
    try {
        const auto path = registryPath();
        if (QFileInfo(path).isSymLink() || QFileInfo(path).size() > 1024 * 1024)
            throw std::runtime_error("Cannot read the library list.");
        const auto data = readJson(path);
        if (QFileInfo::exists(path) && (data["schema"] != 1 || !data["libraries"].isArray()))
            throw std::runtime_error("Invalid library list.");
        for (const auto &value : data["libraries"].toArray()) {
            const auto o = value.toObject();
            Entry e{o["path"].toString(), o["name"].toString(), o["profile"].toString()};
            if (!QDir::isAbsolutePath(e.path) || e.name.isEmpty() || QUuid(e.profile).isNull())
                throw std::runtime_error("Invalid library registration.");
            entries_.append(e);
        }
    } catch (const std::exception &e) {
        entries_.clear();
        error_ = QString::fromUtf8(e.what());
    }
    hide();
}

void LibraryPicker::save(const QList<Entry> &entries) {
    if (!error_.isEmpty()) throw std::runtime_error(error_.toStdString());
    const auto path = registryPath();
    QLockFile lock(path + ".lock");
    if (QFileInfo(path).isSymLink() || !lock.tryLock(500)) throw std::runtime_error("Cannot update the library list.");
    QJsonArray rows;
    for (const auto &e : entries) rows.append(QJsonObject{{"path", e.path}, {"name", e.name}, {"profile", e.profile}});
    writeJson(path, {{"schema", 1}, {"libraries", rows}});
    entries_ = entries;
}

bool LibraryPicker::eventFilter(QObject *watched, QEvent *event) {
    if (watched == &window_ && event->type() == QEvent::Resize) {
        const bool compact = window_.width() < 1080;
        window_.libraryCount_->setVisible(!compact);
        window_.scanButton_->setText(compact ? "" : "Rescan");
        window_.scanButton_->setAccessibleName("Rescan");
        window_.scanButton_->setToolTip("Rescan the active library");
        if (!window_.rootPath_.isEmpty()) showRoot(window_.rootPath_);
    }
    return QPushButton::eventFilter(watched, event);
}

void LibraryPicker::showRoot(const QString &path) {
    QString name = entries_.isEmpty() ? "Main" : QFileInfo(path).fileName();
    for (const auto &entry : entries_) if (entry.path == path) name = entry.name;
    const auto visible = fontMetrics().elidedText(name, Qt::ElideRight, window_.width() < 1080 ? 88 : 134);
    setText(escaped(visible));
    setFixedWidth(fontMetrics().horizontalAdvance(visible) + 64);
    setToolTip((name + "\n" + path + "\nSwitch library (Ctrl+L)").toHtmlEscaped());
    show();
}

void LibraryPicker::validateRoot(const QString &path) const {
    if (entries_.isEmpty()) return;
    const auto profile = inspectCatalog(path).profile;
    for (const auto &e : entries_) {
        if (e.path == path && e.profile != profile)
            throw std::runtime_error("The original library is unavailable at this path. Reconnect its drive or choose another library.");
        if (e.path != path && e.profile == profile && QFileInfo::exists(databasePath(e.path)))
            throw std::runtime_error("Another folder has the same library identity. Use the original or create a separate library.");
    }
}

void LibraryPicker::rememberRoot(const QString &path, const QString &profile) {
    auto updated = entries_;
    for (auto &entry : updated) {
        if (entry.profile != profile) continue;
        if (entry.path != path) {
            entry.path = path;
            try { save(updated); }
            catch (const std::exception &e) { window_.message(QString::fromUtf8(e.what())); }
        }
        showRoot(path);
        return;
    }
    auto name = newName_.isEmpty() ? (updated.isEmpty() ? QString("Main") : QFileInfo(path).fileName()) : newName_;
    if (name.isEmpty()) name = "Library";
    const auto base = name;
    int number = 2;
    while (std::any_of(updated.cbegin(), updated.cend(), [&](const Entry &e) { return e.name == name; }))
        name = base + " " + QString::number(number++);
    updated.append({path, name, profile});
    try { save(updated); }
    catch (const std::exception &e) { window_.message(QString::fromUtf8(e.what())); }
    showRoot(path);
}

void LibraryPicker::populate() {
    menu()->clear();
    if (!error_.isEmpty()) {
        menu()->addAction(error_)->setEnabled(false);
        return;
    }
    for (const auto &e : entries_) {
        const auto catalog = inspectCatalog(e.path);
        const bool available = catalog.profile == e.profile;
        auto count = available ? QString("%1 %2").arg(catalog.count).arg(catalog.count == 1 ? "title" : "titles")
                               : QFileInfo::exists(databasePath(e.path)) ? "Unavailable" : "Disconnected";
        auto action = menu()->addAction(escaped(e.name) + '\t' + count);
        action->setData(e.path);
        action->setCheckable(true);
        action->setChecked(e.path == window_.rootPath_);
        action->setEnabled(available);
        action->setToolTip(e.path);
        connect(action, &QAction::triggered, this, [this, e] { activate(e); });
    }
    if (entries_.size() > 1) {
        menu()->addSeparator();
        auto all = menu()->addAction("All libraries");
        all->setObjectName("allLibrariesAction");
        connect(all, &QAction::triggered, this, &LibraryPicker::allLibraries);
    }
    menu()->addSeparator();
    auto add = menu()->addAction(uiIcon("plus"), "Add library…");
    add->setObjectName("addLibraryAction");
    connect(add, &QAction::triggered, this, &LibraryPicker::addLibrary);
    auto manage = menu()->addAction(uiIcon("gear"), "Manage libraries…");
    manage->setObjectName("manageLibrariesAction");
    manage->setEnabled(!entries_.isEmpty());
    connect(manage, &QAction::triggered, this, &LibraryPicker::manageLibraries);
}

void LibraryPicker::activate(const Entry &entry, const QString &game, bool play) {
    try {
        if (entry.path != window_.rootPath_ || !window_.rootAvailable()) {
            window_.openRoot(entry.path, false);
            window_.search_->clear();
            window_.filterGroup_->button(0)->click();
        }
        if (game.isEmpty()) return;
        const auto current = window_.library_->game(game);
        if (current.id != game) throw std::runtime_error("The game has changed. Reopen All libraries.");
        window_.revealGame(game);
        if (play) window_.launchGame(game, false);
    } catch (const std::exception &e) { window_.message(QString::fromUtf8(e.what())); }
}

void LibraryPicker::addLibrary() {
    QDialog dialog(&window_);
    dialog.setWindowTitle("Add library");
    dialog.setObjectName("addLibraryDialog");
    dialog.resize(540, 240);
    auto layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(18, 18, 18, 18);
    layout->setSpacing(14);
    auto info = new QLabel("Choose an existing Novelty library or a new Games folder. Each library keeps its own settings, stats and paired devices.", &dialog);
    info->setWordWrap(true);
    layout->addWidget(info);
    auto form = new QFormLayout;
    layout->addLayout(form);
    auto path = new QLineEdit(&dialog);
    path->setObjectName("addLibraryPath");
    form->addRow("Games folder", pathField(path, &dialog, true, "Choose Games folder"));
    auto name = new QLineEdit(&dialog);
    name->setObjectName("addLibraryName");
    name->setMaxLength(50);
    name->setPlaceholderText("Use folder name");
    form->addRow("Library name", name);
    auto recipe = new QComboBox(&dialog);
    recipe->addItem("Visual Novel", "general-vn");
    recipe->addItem("Game", "general-game");
    recipe->setObjectName("addLibraryRecipe");
    form->addRow("Default recipe", recipe);
    auto hint = presetHint(recipe); form->addRow("", hint);
    auto issue = new QLabel(&dialog);
    issue->setTextFormat(Qt::PlainText);
    issue->setWordWrap(true);
    issue->hide();
    layout->addWidget(issue);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    auto accept = buttons->button(QDialogButtonBox::Ok);
    accept->setText("Add library");
    accept->setEnabled(false);
    markPrimary(accept);
    layout->addWidget(buttons);
    connect(path, &QLineEdit::textChanged, &dialog, [&](const QString &text) {
        accept->setEnabled(!text.trimmed().isEmpty());
        recipe->setEnabled(!QFileInfo::exists(databasePath(text.trimmed())));
        hint->setVisible(recipe->isEnabled());
        name->setPlaceholderText(QFileInfo(text.trimmed()).fileName());
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        try {
            const auto root = setupLibraryPath(path->text());
            for (const auto &entry : entries_) {
                if (entry.path == root) throw std::runtime_error("This folder is already in your library list.");
                if (root.startsWith(entry.path + '/') || entry.path.startsWith(root + '/'))
                    throw std::runtime_error("Choose a separate folder outside your other libraries.");
            }
            newName_ = name->text().simplified();
            window_.openRoot(root, true, recipe->currentData().toString());
            window_.search_->clear();
            window_.filterGroup_->button(0)->click();
            dialog.accept();
        } catch (const std::exception &e) {
            issue->setText(QString::fromUtf8(e.what()));
            issue->show();
        }
        newName_.clear();
    });
    dialog.exec();
}

void LibraryPicker::manageLibraries() {
    QDialog dialog(&window_);
    dialog.setWindowTitle("Manage libraries");
    dialog.setObjectName("manageLibrariesDialog");
    dialog.resize(560, 390);
    auto layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(18, 18, 18, 18);
    layout->setSpacing(12);
    auto info = new QLabel("Names are local to this launcher. Forgetting a library only removes its shortcut. Games, saves, playtime and pairings stay in the folder.", &dialog);
    info->setWordWrap(true);
    layout->addWidget(info);
    auto list = new QListWidget(&dialog);
    list->setObjectName("registeredLibraries");
    layout->addWidget(list, 1);
    auto name = new QLineEdit(&dialog);
    name->setPlaceholderText("Library name");
    name->setMaxLength(50);
    name->setObjectName("libraryName");
    layout->addWidget(name);
    auto issue = new QLabel(&dialog);
    issue->setTextFormat(Qt::PlainText);
    issue->setWordWrap(true);
    issue->hide();
    layout->addWidget(issue);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    auto forget = buttons->addButton("Forget library", QDialogButtonBox::ActionRole);
    forget->setObjectName("forgetLibrary");
    markPrimary(buttons->button(QDialogButtonBox::Save));
    layout->addWidget(buttons);
    auto edited = entries_;
    auto rowText = [&](const Entry &e) {
        const auto status = e.path == window_.rootPath_ ? "  ·  Current" :
            !QFileInfo::exists(databasePath(e.path)) ? "  ·  Disconnected" : "";
        return e.name + status + "\n" + e.path;
    };
    int initial = 0;
    for (const auto &e : edited) {
        if (e.path == window_.rootPath_) initial = list->count();
        list->addItem(rowText(e));
    }
    connect(list, &QListWidget::currentRowChanged, &dialog, [&](int row) {
        const bool current = row >= 0 && edited.at(row).path == window_.rootPath_ && window_.rootAvailable();
        forget->setEnabled(row >= 0 && !current);
        forget->setToolTip(current ? "Switch to another library before forgetting this one." : "");
        name->setEnabled(row >= 0);
        name->setText(row >= 0 ? edited.at(row).name : QString());
    });
    list->setCurrentRow(initial);
    connect(name, &QLineEdit::textEdited, &dialog, [&](const QString &text) {
        const auto row = list->currentRow();
        if (row < 0) return;
        edited[row].name = text.simplified();
        list->item(row)->setText(rowText(edited[row]));
    });
    connect(forget, &QPushButton::clicked, &dialog, [&] {
        const auto row = list->currentRow();
        if (row < 0) return;
        list->setCurrentRow(-1);
        delete list->takeItem(row);
        edited.removeAt(row);
        if (!edited.isEmpty()) list->setCurrentRow(0);
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        try {
            QSet<QString> names;
            for (const auto &entry : edited) {
                if (entry.name.isEmpty() || names.contains(entry.name.toCaseFolded()))
                    throw std::runtime_error("Give each library a distinct name.");
                names.insert(entry.name.toCaseFolded());
            }
            save(edited);
            showRoot(window_.rootPath_);
            dialog.accept();
        } catch (const std::exception &e) { issue->setText(QString::fromUtf8(e.what())); issue->show(); }
    });
    dialog.exec();
}

void LibraryPicker::allLibraries() {
    QDialog dialog(&window_);
    dialog.setWindowTitle("All libraries");
    dialog.setObjectName("allLibrariesDialog");
    dialog.resize(window_.size() - QSize(64, 80));
    auto layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(18, 16, 18, 16);
    layout->setSpacing(12);
    auto search = new QLineEdit(&dialog);
    search->setObjectName("allLibrariesSearch");
    search->setPlaceholderText("Search games across libraries");
    search->addAction(uiIcon("search"), QLineEdit::LeadingPosition);
    search->setClearButtonEnabled(true);
    layout->addWidget(search);
    Titles model;
    int unavailable = 0;
    for (const auto &entry : entries_) {
        auto catalog = inspectCatalog(entry.path, entry.name);
        if (catalog.profile == entry.profile) model.rows.append(catalog.titles);
        else ++unavailable;
    }
    QSortFilterProxyModel proxy;
    proxy.setSourceModel(&model);
    proxy.setFilterCaseSensitivity(Qt::CaseInsensitive);
    proxy.setSortCaseSensitivity(Qt::CaseInsensitive);
    proxy.sort(0);
    auto grid = new GameGrid(&dialog);
    grid->setObjectName("allLibrariesGrid");
    grid->setModel(&proxy);
    layout->addWidget(grid, 1);
    auto footer = new QHBoxLayout;
    auto status = new QLabel(&dialog);
    status->setTextFormat(Qt::PlainText);
    footer->addWidget(status, 1);
    auto close = new QPushButton("Close", &dialog);
    auto open = new QPushButton("Show in library", &dialog);
    auto play = new QPushButton(uiIcon("play"), "Play", &dialog);
    open->setObjectName("showInLibrary");
    play->setObjectName("playFromLibraries");
    markPrimary(play);
    for (auto button : {close, open, play}) { button->setAutoDefault(false); footer->addWidget(button); }
    layout->addLayout(footer);
    auto update = [&] {
        const auto count = proxy.rowCount();
        status->setText(QString("%1 %2").arg(count).arg(count == 1 ? "title" : "titles") +
                        (unavailable ? QString("  ·  %1 %2 unavailable").arg(unavailable).arg(unavailable == 1 ? "library" : "libraries") : ""));
        open->setEnabled(grid->currentIndex().isValid());
        play->setEnabled(grid->currentIndex().data(LaunchableRole).toBool() && window_.pendingLaunch_.isEmpty());
    };
    connect(grid->selectionModel(), &QItemSelectionModel::currentChanged, &dialog, update);
    connect(search, &QLineEdit::textChanged, &dialog, [&](const QString &text) {
        proxy.setFilterFixedString(text);
        grid->setCurrentIndex(proxy.index(0, 0));
        update();
    });
    grid->setCurrentIndex(proxy.index(0, 0));
    update();
    connect(close, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(grid, &QListView::activated, open, &QPushButton::click);
    connect(search, &QLineEdit::returnPressed, grid, [grid] { grid->setFocus(); });
    connect(open, &QPushButton::clicked, &dialog, &QDialog::accept);
    connect(play, &QPushButton::clicked, &dialog, [&] { dialog.done(2); });
    const auto result = dialog.exec();
    const auto index = proxy.mapToSource(grid->currentIndex());
    if (!result || !index.isValid()) return;
    const auto chosen = model.rows.at(index.row());
    for (const auto &entry : entries_) if (entry.path == chosen.path) {
        activate(entry, chosen.id, result == 2);
        return;
    }
}
} // namespace novelty
