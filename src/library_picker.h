#pragma once

#include <QtWidgets/qpushbutton.h>

namespace novelty {
class Window;

class LibraryPicker final : public QPushButton {
public:
    LibraryPicker(Window &window, QWidget *parent);
    void showRoot(const QString &path);
    void validateRoot(const QString &path) const;
    void rememberRoot(const QString &path, const QString &profile);
private:
    struct Entry {
        QString path, name, profile;
    };
    Window &window_;
    QList<Entry> entries_;
    QString error_;
    QString newName_;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void populate();
    void activate(const Entry &entry, const QString &game = {}, bool play = false);
    void addLibrary();
    void manageLibraries();
    void allLibraries();
    void save(const QList<Entry> &entries);
};
}
