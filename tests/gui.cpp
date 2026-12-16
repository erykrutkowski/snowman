/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include <nc/config.h>
#include <nc/common/Branding.h>
#include <nc/gui/MainWindow.h>

#include <QApplication>
#include <QFile>
#include <QPlainTextEdit>
#include <QTextStream>
#include <QTimer>

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    if (argc != 3) return 2;
    QFile source(QString::fromLocal8Bit(argv[2]));
    if (!source.open(QIODevice::ReadOnly)) return 3;
    const auto expected = QString::fromUtf8(source.readAll()).trimmed();
    if (expected.isEmpty()) return 4;

    auto branding = nc::branding();
    branding.setApplicationName("Snowman");
    nc::gui::MainWindow window(std::move(branding));
    window.show();
    window.open(QStringList(QString::fromLocal8Bit(argv[1])));

    // Wait for the worker queue to publish its result, not just for show().
    bool matched = false;
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &app, [&] {
        for (auto *editor : window.findChildren<QPlainTextEdit *>()) {
            if (window.isVisible() && editor->toPlainText().trimmed() == expected) {
                matched = true;
                window.close();
                return;
            }
        }
    });
    poll.start(50);
    QTimer::singleShot(15000, &app, [&] {
        QTextStream(stderr) << "GUI did not display the expected source for " << argv[1] << "\n";
        app.exit(5);
    });
    const int status = app.exec();
    return matched ? status : 1;
}
