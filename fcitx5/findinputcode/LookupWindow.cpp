#include "LookupWindow.h"

#include <algorithm>
#include <utility>

#include <QApplication>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QEvent>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStyle>
#include <QVBoxLayout>

#include <fcitx-utils/i18n.h>

#include "FlowLayout.h"
#include "I18n.h"
#include "LookupProtocol.h"

namespace MacishType::Fcitx5 {

namespace {

// The macOS window's metrics, in points at its 13-point body text; scaled
// here from the desktop's own font size.
constexpr qreal kBodyPoints = 13;
constexpr int kSidebarWidth = 180;
// Between the window's edges and what sits along them: the search field and
// the sidebar's icons.
constexpr int kEdgeMargin = 12;
constexpr int kTopMargin = 10;
constexpr int kCharacterColumnWidth = 76;

QString localized(const char *text) {
    return QString::fromUtf8(fcitx::translateDomain(kTextDomain, text));
}

QFont scaledFont(qreal points, QFont::Weight weight = QFont::Normal) {
    QFont font = QApplication::font();
    // The desktop may give its font in pixels rather than points.
    if (font.pointSizeF() > 0) {
        font.setPointSizeF(font.pointSizeF() * points / kBodyPoints);
    } else {
        font.setPixelSize(qRound(font.pixelSize() * points / kBodyPoints));
    }
    font.setWeight(weight);
    return font;
}

QString pointSize(qreal points) {
    return QString::number(QFontInfo(scaledFont(points)).pointSizeF(), 'f',
                           1) +
           QStringLiteral("pt");
}

QIcon engineIcon(const QString &icon) {
    const QIcon fallback = QIcon::fromTheme(QStringLiteral("input-keyboard"));
    if (icon.isEmpty()) {
        return fallback;
    }
    if (icon.startsWith(QLatin1Char('/'))) {
        return QIcon(icon);
    }
    return QIcon::fromTheme(icon, fallback);
}

QFrame *separator(QFrame::Shape shape) {
    auto *line = new QFrame;
    line->setFrameShape(shape);
    line->setFrameShadow(QFrame::Plain);
    line->setForegroundRole(QPalette::Mid);
    return line;
}

QDBusMessage lookupCall(const char *method) {
    QDBusMessage message = QDBusMessage::createMethodCall(
        QString::fromLatin1(kLookupService),
        QString::fromLatin1(kLookupObjectPath),
        QString::fromLatin1(kLookupInterface), QString::fromLatin1(method));
    // A window left open must not start fcitx5 by itself.
    message.setAutoStartService(false);
    return message;
}

} // namespace

LookupWindow::LookupWindow() {
    setWindowTitle(localized("Find Input Code"));
    setMinimumSize(620, 420);
    resize(620, 420);

    engineList_ = new QListWidget;
    engineList_->setFrameShape(QFrame::NoFrame);
    engineList_->setIconSize(QSize(16, 16));
    // The style already sets an item's icon in by its focus frame margin
    // plus one; the sidebar's own margin makes up the rest.
    const int iconInset = engineList_->style()->pixelMetric(
                              QStyle::PM_FocusFrameHMargin, nullptr,
                              engineList_) +
                          1;
    const int sidebarInset = std::max(0, kEdgeMargin - iconInset);
    auto *sidebar = new QWidget;
    sidebar->setFixedWidth(kSidebarWidth);
    sidebar->setBackgroundRole(QPalette::Base);
    sidebar->setAutoFillBackground(true);
    auto *sidebarLayout = new QVBoxLayout(sidebar);
    sidebarLayout->setContentsMargins(sidebarInset, kTopMargin, sidebarInset,
                                      kTopMargin);
    sidebarLayout->addWidget(engineList_);

    searchField_ = new QLineEdit;
    searchField_->setPlaceholderText(localized("Enter characters to look up"));
    searchField_->setClearButtonEnabled(true);
    searchField_->addAction(QIcon::fromTheme(QStringLiteral("edit-find")),
                            QLineEdit::LeadingPosition);

    statusPage_ = new QWidget;
    statusIcon_ = new QLabel;
    statusIcon_->setAlignment(Qt::AlignCenter);
    statusText_ = new QLabel;
    statusText_->setTextFormat(Qt::PlainText);
    statusText_->setAlignment(Qt::AlignCenter);
    statusText_->setFont(scaledFont(15));
    auto *statusLayout = new QVBoxLayout(statusPage_);
    statusLayout->addStretch();
    statusLayout->addWidget(statusIcon_);
    statusLayout->addSpacing(8);
    statusLayout->addWidget(statusText_);
    statusLayout->addStretch();

    resultsPage_ = new QWidget;
    auto *header = new QWidget;
    header->setFixedHeight(30);
    auto *characterHeader = new QLabel(localized("Character"));
    characterHeader->setFixedWidth(kCharacterColumnWidth);
    characterHeader->setAlignment(Qt::AlignCenter);
    codeHeader_ = new QLabel;
    for (QLabel *label : {characterHeader, codeHeader_}) {
        label->setTextFormat(Qt::PlainText);
        label->setFont(scaledFont(12, QFont::DemiBold));
        label->setForegroundRole(QPalette::PlaceholderText);
    }
    auto *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(0);
    headerLayout->addWidget(characterHeader);
    headerLayout->addWidget(codeHeader_, 1);

    auto *rowsHost = new QWidget;
    rowsHost->setBackgroundRole(QPalette::Base);
    rowsHost->setAutoFillBackground(true);
    rowsLayout_ = new QVBoxLayout(rowsHost);
    rowsLayout_->setContentsMargins(0, 0, 0, 0);
    rowsLayout_->setSpacing(0);
    rowsScroll_ = new QScrollArea;
    rowsScroll_->setFrameShape(QFrame::NoFrame);
    rowsScroll_->setWidgetResizable(true);
    rowsScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    rowsScroll_->setWidget(rowsHost);

    auto *resultsLayout = new QVBoxLayout(resultsPage_);
    resultsLayout->setContentsMargins(0, 0, 0, 0);
    resultsLayout->setSpacing(0);
    resultsLayout->addWidget(header);
    resultsLayout->addWidget(separator(QFrame::HLine));
    resultsLayout->addWidget(rowsScroll_, 1);

    pages_ = new QStackedWidget;
    pages_->addWidget(statusPage_);
    pages_->addWidget(resultsPage_);

    auto *detail = new QWidget;
    auto *detailLayout = new QVBoxLayout(detail);
    detailLayout->setContentsMargins(0, 0, 0, 0);
    detailLayout->setSpacing(0);
    auto *searchBar = new QHBoxLayout;
    searchBar->setContentsMargins(kEdgeMargin, kTopMargin, kEdgeMargin,
                                  kTopMargin);
    searchBar->addWidget(searchField_);
    detailLayout->addLayout(searchBar);
    detailLayout->addWidget(separator(QFrame::HLine));
    detailLayout->addWidget(pages_, 1);

    auto *rootLayout = new QHBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);
    rootLayout->addWidget(sidebar);
    rootLayout->addWidget(separator(QFrame::VLine));
    rootLayout->addWidget(detail, 1);

    queryTimer_.setSingleShot(true);
    queryTimer_.setInterval(250);
    connect(&queryTimer_, &QTimer::timeout, this, &LookupWindow::runQuery);
    loadingTimer_.setSingleShot(true);
    loadingTimer_.setInterval(150);
    connect(&loadingTimer_, &QTimer::timeout, this,
            [this] { showStatus(Status::Loading); });
    connect(searchField_, &QLineEdit::textChanged, &queryTimer_,
            qOverload<>(&QTimer::start));
    connect(engineList_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0 && row < engines_.size()) {
            engineId_ = engines_[row].id;
            queryTimer_.start();
        }
    });

    showStatus(Status::Empty);
}

const QDBusArgument &operator>>(const QDBusArgument &argument,
                                LookupWindow::Engine &engine) {
    argument.beginStructure();
    argument >> engine.id >> engine.name >> engine.icon;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument,
                                LookupWindow::Code &code) {
    argument.beginStructure();
    argument >> code.code >> code.annotation;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument,
                                LookupWindow::Row &row) {
    argument.beginStructure();
    argument >> row.character >> row.codes;
    argument.endStructure();
    return argument;
}

void LookupWindow::callAddon(
    const QDBusMessage &call,
    std::function<void(const QDBusMessage &)> onReply) {
    auto *watcher = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(call), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [onReply = std::move(onReply)](QDBusPendingCallWatcher *finished) {
                finished->deleteLater();
                onReply(finished->reply());
            });
}

void LookupWindow::present() {
    // Shown only once the request applies, so nothing picks an engine of its
    // own before the requested one.
    callAddon(lookupCall("TakeLaunchRequest"), [this](const QDBusMessage &reply) {
        QString engineId;
        QString text;
        if (reply.type() == QDBusMessage::ReplyMessage &&
            reply.arguments().size() == 2) {
            engineId = reply.arguments().at(0).toString();
            text = reply.arguments().at(1).toString();
        }
        const bool seeded = !text.trimmed().isEmpty();
        if (seeded) {
            const QSignalBlocker blocker(searchField_);
            searchField_->setText(text);
        }
        refreshEngines(engineId, seeded);
        bringToFront();
    });
}

void LookupWindow::changeEvent(QEvent *event) {
    QWidget::changeEvent(event);
    // Engines come and go, and reload, while the window is open; catch up
    // whenever the user returns to it. An unchanged answer leaves the page
    // alone.
    if (event->type() == QEvent::ActivationChange && isActiveWindow()) {
        refreshEngines(QString(), true);
    }
    // The rows bake their fonts and colors in; draw them again.
    if ((event->type() == QEvent::PaletteChange ||
         event->type() == QEvent::FontChange) &&
        pages_ != nullptr && pages_->currentWidget() == resultsPage_) {
        showRows(std::exchange(rows_, {}));
    }
}

void LookupWindow::refreshEngines(const QString &preferredId, bool requery) {
    callAddon(lookupCall("ListLookupEngines"),
              [this, preferredId, requery](const QDBusMessage &reply) {
                  if (reply.type() != QDBusMessage::ReplyMessage ||
                      reply.arguments().isEmpty()) {
                      ++generation_;
                      queryTimer_.stop();
                      loadingTimer_.stop();
                      showStatus(Status::Unreachable);
                      return;
                  }
                  QList<Engine> engines;
                  reply.arguments().constFirst().value<QDBusArgument>() >>
                      engines;
                  applyEngines(engines, preferredId, requery);
              });
}

void LookupWindow::applyEngines(const QList<Engine> &engines,
                                const QString &preferredId, bool requery) {
    const bool changed = engines != engines_;
    if (changed) {
        engines_ = engines;
        const QSignalBlocker blocker(engineList_);
        engineList_->clear();
        for (const Engine &engine : engines_) {
            new QListWidgetItem(engineIcon(engine.icon), engine.name,
                                engineList_);
        }
    }
    QString target;
    if (rowOf(preferredId) >= 0) {
        target = preferredId;
    } else if (rowOf(engineId_) >= 0) {
        target = engineId_;
    } else if (!engines_.isEmpty()) {
        target = engines_.constFirst().id;
    }
    {
        const QSignalBlocker blocker(engineList_);
        engineList_->setCurrentRow(rowOf(target));
    }
    if (target != engineId_ || changed || requery) {
        engineId_ = target;
        runQuery();
    }
}

int LookupWindow::rowOf(const QString &engineId) const {
    const auto found =
        std::find_if(engines_.begin(), engines_.end(),
                     [&engineId](const Engine &engine) {
                         return !engineId.isEmpty() && engine.id == engineId;
                     });
    return found != engines_.end()
               ? static_cast<int>(std::distance(engines_.begin(), found))
               : -1;
}

void LookupWindow::runQuery() {
    queryTimer_.stop();
    const int generation = ++generation_;
    if (engineId_.isEmpty()) {
        loadingTimer_.stop();
        showStatus(Status::Empty);
        return;
    }
    if (const int row = rowOf(engineId_); row >= 0) {
        codeHeader_->setText(localized("%1 Code").arg(engines_[row].name));
    }
    // An empty query still prepares the engine, so a failure shows at once
    // and the index is ready by the first keystroke.
    loadingTimer_.start();
    QDBusMessage lookup = lookupCall("Lookup");
    lookup << engineId_ << searchField_->text();
    callAddon(lookup, [this, generation](const QDBusMessage &reply) {
        if (generation != generation_) {
            return;
        }
        loadingTimer_.stop();
        handleLookupReply(reply);
    });
}

void LookupWindow::handleLookupReply(const QDBusMessage &reply) {
    if (reply.type() == QDBusMessage::ErrorMessage) {
        const QString name = reply.errorName();
        if (name == QLatin1String(kLookupErrorCanceled)) {
            // The engine reloaded under the lookup; ask its new host.
            runQuery();
        } else if (name == QLatin1String(kLookupErrorLoadFailed)) {
            showStatus(Status::Failed);
        } else if (name ==
                   QLatin1String("org.freedesktop.DBus.Error.NoReply")) {
            // A prepare that never settles times the call out, but so does
            // fcitx5 going away mid-call; the list tells which.
            showStatus(Status::Failed);
            refreshEngines(QString(), false);
        } else if (name == QLatin1String(kLookupErrorUnavailable)) {
            // The engine dropped out; a changed list selects another.
            showStatus(Status::Failed);
            refreshEngines(QString(), false);
        } else {
            showStatus(Status::Unreachable);
        }
        return;
    }
    if (reply.type() != QDBusMessage::ReplyMessage ||
        reply.arguments().isEmpty()) {
        showStatus(Status::Unreachable);
        return;
    }
    QList<Row> rows;
    reply.arguments().constFirst().value<QDBusArgument>() >> rows;
    if (rows.isEmpty()) {
        showStatus(Status::Empty);
    } else {
        showRows(rows);
    }
}

void LookupWindow::showStatus(Status status) {
    QString icon;
    QString text;
    switch (status) {
    case Status::Empty:
        icon = QStringLiteral("edit-find");
        text = localized("Enter text to look up input codes");
        break;
    case Status::Loading:
        text = localized("Loading…");
        break;
    case Status::Failed:
        icon = QStringLiteral("dialog-warning");
        text = localized("Failed to load this input method");
        break;
    case Status::Unreachable:
        icon = QStringLiteral("dialog-warning");
        text = localized("Cannot connect to MacishType in fcitx5");
        break;
    }
    if (icon.isEmpty()) {
        statusIcon_->clear();
    } else {
        statusIcon_->setPixmap(QIcon::fromTheme(icon).pixmap(
            QSize(32, 32), statusIcon_->devicePixelRatioF()));
    }
    statusText_->setText(text);
    pages_->setCurrentWidget(statusPage_);
}

void LookupWindow::showRows(const QList<Row> &rows) {
    pages_->setCurrentWidget(resultsPage_);
    if (rows == rows_) {
        return;
    }
    rows_ = rows;
    while (QLayoutItem *item = rowsLayout_->takeAt(0)) {
        delete item->widget();
        delete item;
    }

    const QFont characterFont = scaledFont(20, QFont::Medium);
    const QFont placeholderFont = scaledFont(14);
    // One label per code, its annotation inside it: rich text keeps the two
    // on one baseline, and the flow layout never splits a label.
    const QString codeStyle =
        QStringLiteral("font-family:'%1'; font-size:%2")
            .arg(QFontDatabase::systemFont(QFontDatabase::FixedFont).family(),
                 pointSize(14));
    const QString annotationStyle =
        QStringLiteral("font-size:%1; color:%2")
            .arg(pointSize(11),
                 palette().color(QPalette::PlaceholderText).name());

    for (int index = 0; index < rows.size(); index++) {
        const Row &row = rows[index];
        auto *widget = new QWidget;
        widget->setAutoFillBackground(true);
        widget->setBackgroundRole(index % 2 == 0 ? QPalette::Base
                                                 : QPalette::AlternateBase);
        auto *layout = new QHBoxLayout(widget);
        layout->setContentsMargins(0, 6, 16, 6);
        layout->setSpacing(0);

        auto *character = new QLabel(row.character);
        character->setTextFormat(Qt::PlainText);
        character->setFont(characterFont);
        character->setFixedWidth(kCharacterColumnWidth);
        character->setMinimumHeight(40);
        character->setAlignment(Qt::AlignCenter);
        layout->addWidget(character);

        auto *codes = new QWidget;
        auto *flow = new FlowLayout(22, 6, codes);
        if (row.codes.isEmpty()) {
            auto *none = new QLabel(QStringLiteral("—"));
            none->setFont(placeholderFont);
            none->setForegroundRole(QPalette::PlaceholderText);
            flow->addWidget(none);
        }
        for (const Code &code : row.codes) {
            QString html = QStringLiteral("<span style=\"%1\">%2</span>")
                               .arg(codeStyle, code.code.toHtmlEscaped());
            if (!code.annotation.isEmpty()) {
                html +=
                    QStringLiteral("&nbsp;<span style=\"%1\">%2</span>")
                        .arg(annotationStyle, code.annotation.toHtmlEscaped());
            }
            auto *label = new QLabel(html);
            label->setTextFormat(Qt::RichText);
            flow->addWidget(label);
        }
        layout->addWidget(codes, 1, Qt::AlignVCenter);
        rowsLayout_->addWidget(widget);
    }
    rowsLayout_->addStretch();
    rowsScroll_->verticalScrollBar()->setValue(0);
}

void LookupWindow::bringToFront() {
    setWindowState(windowState() & ~Qt::WindowMinimized);
    // A Wayland client cannot raise its own window without an activation
    // token, and the addon that launched this one has none to pass on; a
    // freshly mapped window is shown and focused like any new one.
    if (QGuiApplication::platformName().startsWith(QStringLiteral("wayland"))) {
        hide();
        show();
    } else {
        show();
        raise();
        activateWindow();
    }
    searchField_->setFocus();
}

} // namespace MacishType::Fcitx5
