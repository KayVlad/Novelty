#include "window_internal.h"
#include <QtCore/qregularexpression.h>

namespace novelty {
SynopsisView::SynopsisView(const QString &labelName, QWidget *parent) : QWidget(parent) {
    setProperty("synopsisView", true);
    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(5);
    text_ = new QLabel(this);
    text_->setObjectName(labelName);
    text_->setTextFormat(Qt::PlainText);
    text_->setWordWrap(true);
    text_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    text_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(text_);
    toggle_ = new QToolButton(this);
    toggle_->setObjectName(labelName + "Toggle");
    toggle_->setProperty("synopsisToggle", true);
    toggle_->setCheckable(true);
    toggle_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toggle_->setCursor(Qt::PointingHandCursor);
    layout->addWidget(toggle_, 0, Qt::AlignLeft);
    connect(toggle_, &QToolButton::toggled, this, [this] { render(); });
    hide();
}

void SynopsisView::setSynopsis(const QString &gameId, const QString &text) {
    if (gameId_ == gameId && full_ == text.trimmed()) return;
    gameId_ = gameId;
    full_ = text.trimmed();
    preview_ = full_;
    constexpr int limit = 320;
    if (full_.size() > limit) {
        // Keep combining marks, emoji and surrogate pairs together, even in unspaced text.
        static const QRegularExpression grapheme(R"(\X)");
        auto clusters = grapheme.globalMatch(full_);
        int end = 0, word = 0;
        while (clusters.hasNext()) {
            const auto next = clusters.next().capturedEnd();
            if (next > limit) break;
            end = int(next);
            if (full_.at(end - 1).isSpace()) word = end;
        }
        preview_ = full_.left(word >= 240 ? word : end).trimmed() + "…";
    }
    const QSignalBlocker block(toggle_);
    toggle_->setChecked(false);
    render();
    setVisible(!full_.isEmpty());
}

void SynopsisView::render() {
    const bool expanded = toggle_->isChecked();
    text_->setText(expanded ? full_ : preview_);
    toggle_->setVisible(full_ != preview_);
    toggle_->setText(expanded ? "View less" : "View more");
    toggle_->setAccessibleName(expanded ? "View less of the synopsis" : "View full synopsis");
    toggle_->setArrowType(expanded ? Qt::UpArrow : Qt::DownArrow);
}


QWidget *pathField(QLineEdit *edit, QWidget *parent, bool directory, const QString &caption, QLineEdit *initialFolder) {
    auto box = new QWidget(parent); auto row = new QHBoxLayout(box); row->setContentsMargins(0, 0, 0, 0);
    row->addWidget(edit); auto browse = new QPushButton("Browse…", box); row->addWidget(browse);
    QObject::connect(browse, &QPushButton::clicked, box, [edit, box, directory, caption, initialFolder] {
        const auto start = edit->text().isEmpty() && initialFolder ? initialFolder->text() : edit->text();
        auto path = directory ? QFileDialog::getExistingDirectory(box, caption, start)
                              : QFileDialog::getOpenFileName(box, caption, start);
        if (!path.isEmpty()) edit->setText(path);
    }); return box;
}
QLabel *presetHint(QComboBox *recipe) {
    auto hint = new QLabel(recipe->parentWidget());
    hint->setObjectName("presetHint"); hint->setProperty("muted", true);
    hint->setWordWrap(true);
    const auto refresh = [=] {
        hint->setText(recipe->currentData() == "general-vn" ?
            "Windows games use Japanese locale and Tokyo time. Native games use system defaults." :
            "Games use the system locale and time zone.");
    };
    QObject::connect(recipe, &QComboBox::currentIndexChanged, hint, refresh);
    refresh();
    return hint;
}

QComboBox *backendBox(QWidget *parent, const QString &current, bool allowNative) {
    auto box = new QComboBox(parent); box->addItem("umu — standalone Proton", "umu");
    box->addItem("Steam — existing shortcut", "steam");
    if (allowNative) box->addItem("Native Linux executable", "native");
    const auto index = box->findData(current);
    box->setCurrentIndex(index < 0 ? 0 : index); return box;
}
QComboBox *runnerBox(QWidget *parent, const QString &current, const QString &libraryRoot) {
    auto box = new QComboBox(parent); box->setEditable(true); box->setMinimumContentsLength(22);
    box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    for (const auto &path : installedRunners(libraryRoot)) setRunnerChoice(box, path);
    box->addItems({"ge-proton-latest", "proton-latest", "proton-experimental"});
    setRunnerChoice(box, current);
    QObject::connect(box, &QComboBox::currentTextChanged, box, [box] { box->setToolTip(runnerChoice(box)); });
    box->setToolTip(current); return box;
}
QString runnerChoice(const QComboBox *box) {
    const int index = box->currentIndex();
    if (index >= 0 && box->currentText() == box->itemText(index) && box->itemData(index).isValid())
        return box->itemData(index).toString();
    return box->currentText().trimmed();
}
void setRunnerChoice(QComboBox *box, const QString &value) {
    if (!QDir::isAbsolutePath(value)) { box->setCurrentText(value); return; }
    int index = box->findData(value);
    if (index < 0) {
        auto label = QFileInfo(value).fileName();
        if (label == "ge-proton-latest" || label == "proton-latest" || label == "proton-experimental") label += " (installed)";
        if (box->findText(label) >= 0) label += " (" + QFileInfo(value).dir().dirName() + ")";
        const auto base = label; int suffix = 2;
        while (box->findText(label) >= 0) label = base + " " + QString::number(suffix++);
        box->addItem(label, value); index = box->count() - 1;
        box->setItemData(index, value, Qt::ToolTipRole);
    }
    box->setCurrentIndex(index);
}
QString askPresetId(QWidget *parent, const QString &title, const QString &suggested, const QString &caption) {
    QDialog dialog(parent); dialog.setWindowTitle(title);
    auto layout = new QVBoxLayout(&dialog);
    auto field = new QLineEdit(suggested, &dialog);
    layout->addWidget(new QLabel(caption, &dialog));
    field->setToolTip("Lowercase letters, digits, dots, dashes or underscores.");
    layout->addWidget(field);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    return dialog.exec() == QDialog::Accepted ? field->text().trimmed() : QString();
}
QStringList metadataStrings(const QJsonValue &value) {
    QStringList result; for (const auto &item : value.toArray()) if (!item.toString().isEmpty()) result.append(item.toString());
    return result;
}
QFrame *sectionCard(const QString &heading, QWidget *parent, QVBoxLayout **bodyOut) {
    auto card = new QFrame(parent);
    card->setProperty("sectionCard", true);
    auto body = new QVBoxLayout(card);
    body->setContentsMargins(14, 12, 14, 14);
    body->setSpacing(10);
    if (!heading.isEmpty()) {
        auto title = new QLabel(heading.toUpper(), card);
        title->setProperty("sectionHeading", true);
        body->addWidget(title);
    }
    if (bodyOut) *bodyOut = body;
    return card;
}
void markPrimary(QAbstractButton *button) {
    if (!button) return;
    button->setProperty("primary", true);
    repolish(button);
}
void markDanger(QAbstractButton *button) {
    if (!button) return;
    button->setProperty("danger", true);
    repolish(button);
}
void repolish(QWidget *widget) {
    if (!widget || !widget->style()) return;
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}
} // namespace novelty
