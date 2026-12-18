#include "window_internal.h"
#include "library_setup.h"

namespace novelty {
void Window::firstRunSetup() {
    if (!rootPath_.isEmpty() || findChild<QDialog *>("welcomeDialog")) return;
    QDialog dialog(this); dialog.setObjectName("welcomeDialog"); dialog.setWindowTitle("Welcome to Novelty");
    dialog.setModal(true); dialog.resize(540, 380);
    dialog.setStyleSheet(R"(
        QLabel#welcomeTitle { font-size: 22px; font-weight: 700; color: #f2f7ff; }
        QLabel#welcomeSubtitle, QLabel#welcomeNote { color: #96adc7; font-size: 13px; }
        QLabel#welcomeExisting { background: #122841; border: 1px solid #274d73; border-left: 3px solid #8dcfff; border-radius: 6px; padding: 7px 10px; color: #bfe4ff; font-size: 12.5px; }
        QLabel#welcomeError { background: #2c1922; border: 1px solid #7d424d; border-left: 3px solid #e99494; border-radius: 6px; padding: 7px 10px; color: #f6b8bc; font-size: 12.5px; }
    )");
    auto layout = new QVBoxLayout(&dialog); layout->setContentsMargins(24, 22, 24, 20); layout->setSpacing(14);
    auto heading = new QVBoxLayout; heading->setSpacing(4);
    auto title = new QLabel("Welcome to Novelty", &dialog); title->setObjectName("welcomeTitle"); heading->addWidget(title);
    auto subtitle = new QLabel("Choose where to keep your games.", &dialog); subtitle->setObjectName("welcomeSubtitle"); heading->addWidget(subtitle);
    layout->addLayout(heading);

    QVBoxLayout *cardBody = nullptr;
    layout->addWidget(sectionCard("Library setup", &dialog, &cardBody));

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
    folderGroup->addWidget(existing);
    cardBody->addLayout(folderGroup);

    auto recipeGroup = new QVBoxLayout; recipeGroup->setSpacing(6);
    auto recipeLabel = new QLabel("Default recipe", &dialog); recipeGroup->addWidget(recipeLabel);
    auto recipe = new QComboBox(&dialog); recipe->setObjectName("welcomeDefaultRecipe"); recipeLabel->setBuddy(recipe);
    recipe->addItem("Visual Novel", "general-vn"); recipe->addItem("Game", "general-game"); recipeGroup->addWidget(recipe);
    auto hint = presetHint(recipe); recipeGroup->addWidget(hint);
    cardBody->addLayout(recipeGroup);

    auto actions = new QHBoxLayout; actions->setSpacing(12);
    auto note = new QLabel("You can change these later in Settings.", &dialog); note->setObjectName("welcomeNote"); actions->addWidget(note, 1);
    auto start = new QPushButton("Get started", &dialog); start->setObjectName("welcomeGetStarted"); start->setDefault(true);
    markPrimary(start);
    actions->addWidget(start);
    layout->addStretch();
    layout->addLayout(actions);
    const auto changed = [&] {
        error->hide();
        // Lightweight hint only; validation on submission is read-only and authoritative.
        bool hasData = false;
        try { const QFileInfo info(setupLibraryPath(folder->text()) + "/.novelty"); hasData = info.exists() || info.isSymLink(); }
        catch (const std::exception &) {}
        existing->setVisible(hasData); recipe->setEnabled(!hasData); hint->setVisible(!hasData);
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
