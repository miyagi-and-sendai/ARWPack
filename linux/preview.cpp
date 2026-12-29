// Local-file viewer and freedesktop thumbnailer. The CLI owns both archive formats.
#include <QApplication>
#include <QBuffer>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QKeyEvent>
#include <QMessageBox>
#include <QPainter>
#include <QProcess>
#include <QScreen>
#include <QWidget>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

static QImage preview(const QString &name, int edge) {
    const QFileInfo file(name);
    if (edge < 1 || edge > 4096 || !file.isFile() || file.isSymLink())
        return {};

    QProcess decoder;
    decoder.setStandardInputFile(QProcess::nullDevice());
    decoder.setStandardErrorFile(QProcess::nullDevice());
    decoder.start(QCoreApplication::applicationDirPath() + "/arwpack",
                  {"preview", file.absoluteFilePath(), "-"}, QIODevice::ReadOnly);
    if (!decoder.waitForFinished(15000)) {
        decoder.kill();
        decoder.waitForFinished(1000);
        return {};
    }
    if (decoder.exitStatus() != QProcess::NormalExit || decoder.exitCode() != 0)
        return {};

    QByteArray data = decoder.readAllStandardOutput();
    if (data.isEmpty() || data.size() > (32 << 20) + 36)
        return {};
    QBuffer buffer(&data);
    buffer.open(QIODevice::ReadOnly);
    QImageReader jpeg(&buffer, "jpeg");
    jpeg.setAutoDetectImageFormat(false);
    jpeg.setAutoTransform(true);
    const auto size = jpeg.size();
    if (size.isEmpty() || size.width() > 16384 || size.height() > 16384 ||
        qint64(size.width()) * size.height() > 100000000)
        return {};
    if (size.width() > edge || size.height() > edge)
        jpeg.setScaledSize(size.scaled(edge, edge, Qt::KeepAspectRatio));
    return jpeg.read();
}

static bool thumbnail(const QStringList &args) {
    if (args.size() != 5)
        return false;
    const auto image = preview(args[3], args[2].toInt());
    if (image.isNull())
        return false;
    // KIO passes an empty, already-created temporary file. Other callers may
    // provide an unused name. Never truncate an existing nonempty file.
    const int fd = open(QFile::encodeName(args[4]).constData(),
                        O_WRONLY | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
    if (fd < 0)
        return false;
    struct stat st{};
    QFile output;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_size ||
        st.st_uid != geteuid() || !output.open(fd, QIODevice::WriteOnly, QFileDevice::AutoCloseHandle)) {
        close(fd);
        return false;
    }
    return image.save(&output, "PNG") && output.flush();
}

class Viewer final : public QWidget {
    QImage image;
public:
    explicit Viewer(QImage frame) : image(std::move(frame)) {
        const auto area = screen()->availableGeometry().size() * 0.85;
        resize(image.size().scaled(area, Qt::KeepAspectRatio).boundedTo(image.size()));
    }
    void keyPressEvent(QKeyEvent *event) override {
        if (event->key() == Qt::Key_Space || event->key() == Qt::Key_Escape)
            close();
        else
            QWidget::keyPressEvent(event);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.fillRect(rect(), Qt::black);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        QRect target(QPoint(), image.size().scaled(size(), Qt::KeepAspectRatio));
        target.moveCenter(rect().center());
        painter.drawImage(target, image);
    }
};

int main(int argc, char **argv) {
    if (argc > 1 && QByteArrayView(argv[1]) == "--thumbnail") {
        QCoreApplication app(argc, argv);
        return thumbnail(app.arguments()) ? 0 : 1;
    }
    QApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() != 2)
        return 2;
    auto image = preview(args[1], 4096);
    if (image.isNull()) {
        QMessageBox::warning(nullptr, "ARWPack", "Cannot read the embedded JPEG preview.");
        return 1;
    }
    Viewer window(std::move(image));
    window.setWindowTitle(QFileInfo(args[1]).fileName() + " — ARWPack");
    window.show();
    return app.exec();
}
