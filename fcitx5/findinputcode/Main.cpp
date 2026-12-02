#include <QApplication>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QIcon>

#include "I18n.h"
#include "LookupWindow.h"

namespace {

// Also the desktop file's name and the window's Wayland app id.
const QString kAppId =
    QStringLiteral("net.lukechang.inputmethod.MacishType.FindInputCode");
const QString kObjectPath = QStringLiteral("/");

} // namespace

int main(int argc, char *argv[]) {
    QApplication application(argc, argv);
    QGuiApplication::setDesktopFileName(kAppId);
    // Wayland shells take the icon from the desktop file; X11 ones from here.
    QGuiApplication::setWindowIcon(
        QIcon::fromTheme(QStringLiteral("net.lukechang.inputmethod.MacishType")));
    MacishType::Fcitx5::registerTextDomain();

    // One window per session: a later launch hands over to the open one and
    // quits, before it builds a window of its own.
    QDBusConnection bus = QDBusConnection::sessionBus();
    auto handOver = [&bus] {
        return bus.call(QDBusMessage::createMethodCall(
                            kAppId, kObjectPath, kAppId,
                            QStringLiteral("present")),
                        QDBus::Block, 2000)
                   .type() == QDBusMessage::ReplyMessage;
    };
    if (bus.isConnected() &&
        bus.interface()->isServiceRegistered(kAppId).value() && handOver()) {
        return 0;
    }

    MacishType::Fcitx5::LookupWindow window;
    // The object goes up before the name, so a launch that finds the name
    // taken can always reach the window behind it.
    bus.registerObject(kObjectPath, &window,
                       QDBusConnection::ExportScriptableSlots);
    if (bus.isConnected() && !bus.registerService(kAppId)) {
        // Taken meanwhile: hand over after all. If the window behind the name
        // is closing instead, this one opens and takes the name over once the
        // other lets it go.
        if (handOver()) {
            return 0;
        }
        bus.interface()->registerService(
            kAppId, QDBusConnectionInterface::QueueService,
            QDBusConnectionInterface::DontAllowReplacement);
    }
    window.present();
    return application.exec();
}
