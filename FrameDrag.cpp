#include "FrameDrag.h"
#include "VideoExporter.h"

#include <QDir>
#include <QDrag>
#include <QFile>
#include <QGuiApplication>
#include <QMimeData>
#include <QProcess>
#include <QThread>
#include <QUrl>
#include <QWidget>
#include <atomic>
#include <memory>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace
{
constexpr int kThumbSize = 128;

// Schreibt die Frames ohne Umweg über Einzeldateien an ffmpeg
class GifJob : public QThread
{
public:
    GifJob(QList<QImage> frames, double fps, QString path)
        : m_frames(std::move(frames)), m_fps(fps), m_path(std::move(path))
    {}
    ~GifJob() override
    {
        cancel();
        wait();
    }
    void cancel() { m_cancel = true; }
    // Erst nach wait() gültig
    QString error() const { return m_error; }

protected:
    void run() override
    {
        const QSize size = m_frames.first().size();
        // Erst fertig umbenennen, damit das Ziel nie eine halbe Datei sieht
        const QString part = m_path + ".part";

        QProcess ffmpeg;
        ffmpeg.setStandardOutputFile(QProcess::nullDevice());
        ffmpeg.start("ffmpeg", {"-y", "-loglevel", "error",
                                "-f", "rawvideo", "-pix_fmt", "rgba",
                                "-s", QString("%1x%2").arg(size.width()).arg(size.height()),
                                "-framerate", QString::number(m_fps, 'f', 3),
                                "-i", "-",
                                "-vf", VideoExporter::gifFilter(m_fps),
                                "-loop", "0", "-f", "gif", part});
        if (!ffmpeg.waitForStarted(3000))
        {
            m_error = "ffmpeg nicht gefunden — ist es im PATH?";
            return;
        }
        for (const QImage &frame : std::as_const(m_frames))
        {
            const QImage rgba = (frame.size() == size
                                     ? frame
                                     : frame.scaled(size, Qt::IgnoreAspectRatio,
                                                    Qt::SmoothTransformation))
                                    .convertToFormat(QImage::Format_RGBA8888);
            for (int y = 0; y < rgba.height(); ++y)
            {
                ffmpeg.write(reinterpret_cast<const char *>(rgba.constScanLine(y)),
                             qint64(rgba.width()) * 4);
            }
            while (ffmpeg.state() == QProcess::Running && ffmpeg.bytesToWrite() > 0 && !m_cancel)
            {
                ffmpeg.waitForBytesWritten(100);
            }
            if (m_cancel || ffmpeg.state() != QProcess::Running) break;
        }
        ffmpeg.closeWriteChannel();
        while (!m_cancel && ffmpeg.state() != QProcess::NotRunning)
        {
            ffmpeg.waitForFinished(100);
        }
        if (m_cancel)
        {
            ffmpeg.kill();
            ffmpeg.waitForFinished();
            QFile::remove(part);
            return;
        }
        if (ffmpeg.exitStatus() != QProcess::NormalExit || ffmpeg.exitCode() != 0)
        {
            m_error = "ffmpeg: " + QString::fromLocal8Bit(ffmpeg.readAllStandardError()).right(800);
        }
        else if (!QFile::rename(part, m_path))
        {
            m_error = "Konnte nicht speichern: " + m_path;
        }
    }

private:
    const QList<QImage> m_frames;
    const double        m_fps;
    const QString       m_path;
    QString             m_error;
    std::atomic_bool    m_cancel = false;
};

// Ist die ziehende (linke) Maustaste noch gedrückt?
bool dragButtonDown()
{
#ifdef Q_OS_WIN
    // Tatsächlicher Zustand; Qt erfährt das Loslassen beim Ziehen erst später
    const int button = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
    return GetAsyncKeyState(button) & 0x8000;
#else
    return false;
#endif
}

// Nennt die Datei schon während des Ziehens, damit der Mauszeiger nicht hängt.
// Erst nach dem Loslassen wartet das Ziel, bis das GIF fertig ist.
class GifMimeData : public QMimeData
{
public:
    GifMimeData(std::shared_ptr<GifJob> job, const QUrl &url)
        : m_job(std::move(job)), m_url(url)
    {}
    QStringList formats() const override { return {"text/uri-list"}; }

protected:
    QVariant retrieveData(const QString &mimeType, QMetaType) const override
    {
        if (mimeType != "text/uri-list") return QVariant();
        if (!dragButtonDown())
        {
            m_job->wait();
            if (!m_job->error().isEmpty()) return QVariant();
        }
        return QVariantList{m_url};
    }

private:
    std::shared_ptr<GifJob> m_job;
    QUrl                    m_url;
};

// Immer nur kopieren: die temporäre Datei gehört uns
Qt::DropAction runDrag(QWidget *source, QMimeData *mime, const QPixmap &image)
{
    auto *drag = new QDrag(source);
    drag->setMimeData(mime);
    const QPixmap thumb = image.scaled(kThumbSize, kThumbSize, Qt::KeepAspectRatio,
                                       Qt::SmoothTransformation);
    drag->setPixmap(thumb);
    drag->setHotSpot(QPoint(thumb.width() / 2, thumb.height() / 2));
    return drag->exec(Qt::CopyAction);
}
} // namespace

FrameDrag::FrameDrag()
    : m_dir(QDir::tempPath() + "/VideoConverter-XXXXXX")
{}

QString FrameDrag::newFile(const QString &fileName)
{
    const QString sub = QString::number(++m_counter);
    if (!m_dir.isValid() || !QDir(m_dir.path()).mkpath(sub)) return QString();
    return m_dir.filePath(sub + "/" + fileName);
}

QString FrameDrag::dragPng(QWidget *source, const QPixmap &frame, const QString &baseName)
{
    const QString path = newFile(baseName + ".png");
    if (path.isEmpty() || !frame.save(path, "PNG"))
    {
        return "Temporäre Datei konnte nicht gespeichert werden: " + baseName + ".png";
    }
    auto *mime = new QMimeData;
    mime->setUrls({QUrl::fromLocalFile(path)});
    runDrag(source, mime, frame);
    return QString();
}

QString FrameDrag::dragGif(QWidget *source, const QList<QImage> &frames, double fps,
                           const QString &baseName, const QPixmap &thumb)
{
    const QString path = newFile(baseName + ".gif");
    if (path.isEmpty() || frames.isEmpty())
    {
        return "Temporäre Datei konnte nicht angelegt werden: " + baseName + ".gif";
    }
    auto job = std::make_shared<GifJob>(frames, fps, path);
    job->start();
    if (runDrag(source, new GifMimeData(job, QUrl::fromLocalFile(path)), thumb)
        == Qt::IgnoreAction)
    {
        job->cancel();
    }
    job->wait();
    return job->error();
}
