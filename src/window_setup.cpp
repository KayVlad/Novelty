#include "window_internal.h"
#include "library_setup.h"

namespace novelty {
void Window::firstRunSetup() {
    if (!rootPath_.isEmpty() || findChild<QDialog *>("welcomeDialog")) return;
    QDialog dialog(this); dialog.setObjectName("welcomeDialog"); dialog.setWindowTitle("Welcome to Novelty");
    dialog.setModal(true); dialog.resize(520, 340);
    dialog.setStyleSheet(R"(
        QLabel#welcomeTitle { font-size: 23px; font-weight: bold; }
        QLabel#welcomeSubtitle, QLabel#welcomeNote, QLabel#welcomeExisting { color: #9eafc5; }
        QLabel#welcomeError { color: #ffadad; }
        QPushButton#welcomeGetStarted { background: #315f87; border-color: #4c80aa; color: #eef5ff; }
        QPushButton#welcomeGetStarted:hover { background: #3e729e; }
    )");
    auto layout = new QVBoxLayout(&dialog); layout->setContentsMargins(24, 24, 24, 20); layout->setSpacing(16);
    auto heading = new QVBoxLayout; heading->setSpacing(6);
    auto title = new QLabel("Welcome to Novelty", &dialog); title->setObjectName("welcomeTitle"); heading->addWidget(title);
    auto subtitle = new QLabel("Choose where to keep your games.", &dialog); subtitle->setObjectName("welcomeSubtitle"); heading->addWidget(subtitle);
    layout->addLayout(heading);
    auto folderGroup = new QVBoxLayout; folderGroup->setSpacing(6);
    auto folderLabel = new QLabel("Games folder", &dialog); folderGroup->addWidget(folderLabel);
    auto folderRow = new QHBoxLayout; folderRow->setSpacing(8);
    auto folder = new QLineEdit(QDir::homePath() + "/Games", &dialog); folder->setObjectName("welcomeGamesFolder");
    folderLabel->setBuddy(folder); folderRow->addWidget(folder, 1);
    auto browse = new QPushButton("Browse…", &dialog); browse->setObjectName("welcomeBrowse"); folderRow->addWidget(browse);
    folderGroup->addLayout(folderRow);
    auto error = new QLabel(&dialog); error->setObjectName("welcomeError"); error->setTextFormat(Qt::PlainText); error->setWordWrap(true); error->hide();
    folderGroup->addWidget(error);
    auto existing = new QLabel("Existing library settings will be retained.", &dialog); existing->setObjectName("welcomeExisting"); existing->setWordWrap(true); existing->hide();
    folderGroup->addWidget(existing); layout->addLayout(folderGroup);
    auto recipeGroup = new QVBoxLayout; recipeGroup->setSpacing(6);
    auto recipeLabel = new QLabel("Default recipe", &dialog); recipeGroup->addWidget(recipeLabel);
    auto recipe = new QComboBox(&dialog); recipe->setObjectName("welcomeDefaultRecipe"); recipeLabel->setBuddy(recipe);
    recipe->addItem("Visual Novel", "general-vn"); recipe->addItem("Game", "general-game"); recipeGroup->addWidget(recipe);
    layout->addLayout(recipeGroup);
    auto note = new QLabel("You can change these later in Settings.", &dialog); note->setObjectName("welcomeNote"); layout->addWidget(note);
    auto actions = new QHBoxLayout; actions->addStretch();
    auto start = new QPushButton("Get started", &dialog); start->setObjectName("welcomeGetStarted"); start->setDefault(true); actions->addWidget(start);
    layout->addLayout(actions);
    const auto changed = [&] {
        error->hide();
        // Lightweight hint only; validation on submission is read-only and authoritative.
        bool hasData = false;
        try { const QFileInfo info(setupLibraryPath(folder->text()) + "/.novelty"); hasData = info.exists() || info.isSymLink(); }
        catch (const std::exception &) {}
        existing->setVisible(hasData); recipe->setEnabled(!hasData);
    };
    connect(folder, &QLineEdit::textChanged, &dialog, changed);
    connect(browse, &QPushButton::clicked, &dialog, [&] {
        const auto path = QFileDialog::getExistingDirectory(&dialog, "Choose your Games folder", folder->text());
        if (!path.isEmpty()) folder->setText(path);
    });
    connect(start, &QPushButton::clicked, &dialog, [&] {
        try {
            openRoot(folder->text(), true, recipe->currentData().toString());
            dialog.accept();
        } catch (const std::exception &failure) {
            existing->hide();
            error->setText(QString::fromUtf8(failure.what())); error->show(); folder->setFocus();
        }
    });
    changed();
    dialog.exec();
}
}
