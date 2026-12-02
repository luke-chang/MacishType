#pragma once

#include <functional>

#include <QList>
#include <QString>
#include <QTimer>
#include <QWidget>

class QDBusArgument;
class QDBusMessage;
class QLabel;
class QLineEdit;
class QListWidget;
class QScrollArea;
class QStackedWidget;
class QVBoxLayout;

namespace MacishType::Fcitx5 {

// The Find Input Code window: a sidebar of the engines that answer reverse
// lookups and, for the selected one, the input codes of each character typed
// into the search field. The lookups run in the fcitx5 addon over DBus, which
// keeps every engine the window has looked up loaded until the window quits.
class LookupWindow : public QWidget {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface",
                "net.lukechang.inputmethod.MacishType.FindInputCode")

public:
    LookupWindow();

public Q_SLOTS:
    // Shows the window for a launch, this process's own or a later one's
    // handed over, with the request the addon recorded for it. A blank text
    // keeps the current query; no engine keeps the current selection.
    Q_SCRIPTABLE void present();

protected:
    void changeEvent(QEvent *event) override;

private:
    struct Engine {
        QString id;
        QString name;
        // A theme icon name or a file path, as fcitx's entries carry it.
        QString icon;
        bool operator==(const Engine &other) const = default;
    };
    struct Code {
        QString code;
        QString annotation;
        bool operator==(const Code &other) const = default;
    };
    struct Row {
        QString character;
        QList<Code> codes;
        bool operator==(const Row &other) const = default;
    };
    enum class Status { Empty, Loading, Failed, Unreachable };

    friend const QDBusArgument &operator>>(const QDBusArgument &argument,
                                           Engine &engine);
    friend const QDBusArgument &operator>>(const QDBusArgument &argument,
                                           Code &code);
    friend const QDBusArgument &operator>>(const QDBusArgument &argument,
                                           Row &row);

    // Calls the addon; `onReply` gets its answer, an error included.
    void callAddon(const QDBusMessage &call,
                   std::function<void(const QDBusMessage &)> onReply);
    // Re-reads the engine list; with `requery`, the query runs again even
    // when the list and the selection stay as they were.
    void refreshEngines(const QString &preferredId, bool requery);
    void applyEngines(const QList<Engine> &engines, const QString &preferredId,
                      bool requery);
    // The engine's row in the sidebar, which lists engines_ in order; -1 when
    // it is not there.
    int rowOf(const QString &engineId) const;
    void runQuery();
    void handleLookupReply(const QDBusMessage &reply);
    void showStatus(Status status);
    void showRows(const QList<Row> &rows);
    void bringToFront();

    QListWidget *engineList_ = nullptr;
    QLineEdit *searchField_ = nullptr;
    QStackedWidget *pages_ = nullptr;
    QWidget *statusPage_ = nullptr;
    QLabel *statusIcon_ = nullptr;
    QLabel *statusText_ = nullptr;
    QWidget *resultsPage_ = nullptr;
    QLabel *codeHeader_ = nullptr;
    QScrollArea *rowsScroll_ = nullptr;
    QVBoxLayout *rowsLayout_ = nullptr;
    // Debounces typing and moving through the sidebar, so only what the user
    // stops on is looked up (and loaded and held, for an engine).
    QTimer queryTimer_;
    // Shows the loading state only when a lookup takes long enough to
    // notice, so engines that answer at once never flash it.
    QTimer loadingTimer_;

    QList<Engine> engines_;
    QString engineId_;
    // What the results page shows, so an unchanged answer leaves it alone.
    QList<Row> rows_;
    // Bumped by every query; replies to an earlier one are dropped.
    int generation_ = 0;
};

} // namespace MacishType::Fcitx5
