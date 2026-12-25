#ifndef FRAMEDRAG_H
#define FRAMEDRAG_H

#include <QImage>
#include <QList>
#include <QPixmap>
#include <QString>
#include <QTemporaryDir>

class QWidget;

// Zieht Frames als Datei in andere Programme: ein Einzelbild als PNG oder eine
// Bildfolge als GIF. Die temporären Dateien bleiben bis zum Programmende liegen,
// weil manche Ziele sie erst nach dem Ablegen lesen.
class FrameDrag
{
public:
    FrameDrag();

    // Beide kehren erst zurück, wenn das Ziehen beendet ist. Rückgabe:
    // Fehlermeldung, leer = in Ordnung oder abgebrochen
    QString dragPng(QWidget *source, const QPixmap &frame, const QString &baseName);
    // Das GIF entsteht während des Ziehens im Hintergrund; thumb hängt am Mauszeiger
    QString dragGif(QWidget *source, const QList<QImage> &frames, double fps,
                    const QString &baseName, const QPixmap &thumb);

private:
    // Zielpfad in einem eigenen Unterordner, damit der Name immer genau stimmt
    QString newFile(const QString &fileName);

    QTemporaryDir m_dir;
    int           m_counter = 0;
};

#endif // FRAMEDRAG_H
