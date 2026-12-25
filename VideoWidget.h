#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <QMap>
#include <QHash>
#include <QVector>
#include <QTimer>
#include <QList>
#include <QLabel>
#include <QSlider>
#include <QElapsedTimer>
#include <QActionGroup>
#include <QPixmap>
#include <QPolygonF>
#include <QFileDialog>
#include <QSettings>
#include <QCheckBox>
#include "Label.h"
#include "FrameDrag.h"

class RangeSlider;
class QStackedWidget;
class QVBoxLayout;
class QMimeData;
class ComfyBgRemover;
class VideoExporter;
class FrameExtractor;
class QPlainTextEdit;
class QSplitter;

class VideoWidget : public QMainWindow
{
    Q_OBJECT

public:
    explicit VideoWidget(QWidget *parent = nullptr);
    ~VideoWidget() override = default;

protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    bool eventFilter(QObject *obj, QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    bool copyDirectoryRecursive(const QString &sourceDir,
                                const QString &targetDir,
                                bool overwrite = false);
    void doDropEvent(const QString &path);
    // Datei oder Videolink ("pfad" bzw. "url,webseite") aus dem Drop, leer = nichts
    QString droppedPath(const QMimeData &m);
    static bool isImageFile(const QString &path);
    // Bild aus Datei oder http-Adresse
    static QPixmap loadImage(const QString &path);
    // All captured frames (contiguous, index 0..size()-1)
    QVector<QPixmap> m_bigMap;
    QVector<QPixmap> m_bigMapBackup;
    // Auswahl je Frame (Klick aufs Bild im Frame Grabber); abgewählte Frames werden bei
    // Vorschau, Wiedergabe und Export übersprungen. Gleiche Länge wie m_bigMap.
    QVector<bool> m_frameEnabled;
    bool frameEnabled(int index) const;
    // PingPong-Modus: hinter die Vorwärts-Frames werden dieselben Frames in
    // umgekehrter Reihenfolge gehängt. Diese Kopien tragen die Schlüssel
    // m_bigMap.size() + Quellindex und haben eine eigene Auswahl, die beim
    // Ausschalten erhalten bleibt (leer = für dieses Video noch nie aktiviert).
    bool          m_pingPong = false;
    QVector<bool> m_pingEnabled;
    // Schlüssel (Original oder PingPong-Kopie) → Index in m_bigMap,
    // -1 = Frame des VideoAnhangs
    int  sourceIndex(int key) const;
    void setPingPong(bool on);
    // VideoAnhang-Modus: das Grid bekommt ein unteres Panel für ein eigenes,
    // vom Bereichsregler unabhängiges Video. Schließt PingPong aus.
    // Seine Frames kommen in Vorschau und Export hinter die Frames des
    // Hauptvideos. Der Zuschnitt gilt nur für das Hauptvideo.
    // Jeder Frame behält seinen Schlüssel (ab kAttachBase, fortlaufend vergeben)
    // auch beim Verschieben; die Reihenfolge steht in m_attachOrder.
    static constexpr int kAttachBase = 1 << 24;
    static bool isAttachKey(int key) { return key >= kAttachBase; }
    struct AttachItem
    {
        QPixmap image;            // in Originalgröße
        QPixmap original;         // vor "Hintergrund entfernen"
        bool    enabled = true;
    };
    bool                   m_videoAttach = false;
    QHash<int, AttachItem> m_attachItems;
    QList<int>             m_attachOrder;
    int                    m_nextAttachKey   = kAttachBase;
    FrameExtractor        *m_attachExtractor = nullptr;
    void setVideoAttach(bool on);
    // Neues Video ersetzt alle bisherigen Frames, sobald es geladen ist;
    // Name und Herkunft werden nicht gemerkt
    void loadAttachment(const QString &path);
    void stopAttachExtractor();
    void insertAttachItems(int pos, const QList<AttachItem> &items);
    void moveAttachItem(int key, int pos);
    void refreshAttachment();
    // Zuletzt gelöschter Frame; bleibt liegen, bis der nächste ihn ersetzt
    static constexpr int kTrashKey = kAttachBase - 1;   // nur zum Ziehen
    AttachItem m_trash;
    void moveToTrash(int key);
    void drawTrash();
    // Drag & Drop auf unteres Panel und Papierkorb; true = Ereignis verbraucht
    bool handleAttachDrop(QObject *obj, QEvent *event);
    void dropOnAttach(const QDropEvent *event);
    int  m_dragKey = -1;       // Frame, der gerade aus diesem Fenster gezogen wird
    // Einfügestelle: vor bzw. hinter der Zelle m_dropCell
    int  m_dropCell  = -1;     // -1 = keine Markierung
    bool m_dropAfter = false;
    bool m_trashHover = false;
    int  updateDropMark(const QPoint &pos);
    void clearDropMark();
    // Bild auf die Maße des Hauptvideos skalieren; bei anderem Seitenverhältnis
    // mittig mit aufgefülltem Rand
    QPixmap fitToMain(const QPixmap &src) const;
    QPixmap attachFrame(int key) const;
    mutable QHash<int, QPixmap> m_attachScaled;   // gilt für die folgenden beiden Werte
    mutable QSize               m_attachScaledSize;
    mutable Label::PadFill      m_attachScaledFill = Label::PadFill::Auto;
    // Transparenz-Prüfung je Frame, gemerkt über QPixmap::cacheKey()
    mutable QHash<qint64, bool> m_alphaCache;
    int  m_delay      = 0;
    bool m_fillingMap = false;

    // UI
    QStackedWidget *m_stack;
    Label          *m_label;         // stack page 0: video view
    QLabel         *m_gridLabel;     // sprite sheet (inside grid page)
    QLabel         *m_attachLabel;   // unteres Panel für den VideoAnhang (inside grid page)
    QVBoxLayout    *m_gridColumn;    // Sprite-Sheet und VideoAnhang untereinander
    QLabel         *m_previewLabel;  // animated preview (inside grid page)
    QLabel         *m_trashLabel;    // Papierkorb des VideoAnhangs unter der Vorschau
    QLabel         *m_labelLower;
    QLabel         *m_labelUpper;
    QLabel         *m_labelSort;
    QLabel         *m_labelSpeed;
    RangeSlider    *m_rangeSlider;
    QSlider        *m_sortSlider;
    QSlider        *m_speedSlider;
    // Grid-Vorschau: aufbereitete Frames des angezeigten Grids (Schlüssel → Bild)
    QHash<int, QPixmap> m_previewFrames;

    // Playback
    QTimer       m_playTimer;
    int          m_playIndex   = 0;    // aktuelle Bildposition (Schlüssel, ggf. PingPong-Kopie)
    bool         m_paused      = false;
    enum ActiveHandle { NoHandle, LowerHandle, UpperHandle };
    ActiveHandle m_lastHandle  = NoHandle;

    // State
    int  m_resolution  = 1024;
    bool m_showingGrid = false;

    // Background removal
    ComfyBgRemover *m_bgRemover    = nullptr;
    QAction        *m_actBgRemove  = nullptr;
    QActionGroup   *m_modelGroup   = nullptr;
    QActionGroup   *m_nodeGroup    = nullptr;

    // Frame extraction
    FrameExtractor *m_extractor = nullptr;

    // Protokollfenster (unten, per Trenner in der Höhe verstellbar)
    QSplitter      *m_splitter  = nullptr;
    QPlainTextEdit *m_logView   = nullptr;
    QAction        *m_actLog    = nullptr;
    int             m_logHeight = 0;   // gemerkte Höhe; nur zur Laufzeit, nicht persistent
    void logMessage(const QString &text);
    void setLogVisible(bool on);
    int  logLinesHeight(int lines) const;

    // File history
    QMenu   *m_recentMenu   = nullptr;   // Zuletzt geöffnet
    QMenu   *m_exportMenu   = nullptr;   // Zuletzt exportiert (nur Videos, kein PNG)
    void addToHistory(const QString &path, const QPixmap &preview = QPixmap());
    void rebuildRecentMenu();
    void addToExportHistory(const QString &path);
    void rebuildExportMenu();
    // Dateiname-Vorgabe des Export-Dialogs auf das neu geladene Video zurücksetzen
    void resetExportNameForVideo(const QString &path);

    // Preview cache (key = filePart of "path,url")
    QMap<QString, QPixmap> m_previewCache;
    QStringList            m_previewQueue;
    FrameExtractor        *m_previewExtractor = nullptr;
    static constexpr int   kPreviewMaxSize    = 64;
    void enqueuePreviewExtraction(const QString &path);

    const QString lastFile() const
    {
        return QSettings().value("lastFile").toString();
    }
    const QString loadingFile() const
    {
        return QSettings().value("loadingFile").toString();
    }
    void setLastFile(QString path) const
    {
        QSettings().setValue("lastFile", path);
    }
    void setLoadingFile(QString path) const
    {
        QSettings().setValue("loadingFile", path);
    }
    // ─── Sprite-Sheet-Import ────────────────────────────────────────────────
    // Beim Export bekommt ein Sprite-Sheet den Zusatz
    // "(cols_rows_frames_fps_breite_hoehe)"; Breite und Hoehe sind die Masse des
    // Ursprungsvideos. Beim Oeffnen wird dieser Zusatz wieder ausgewertet, um aus
    // dem Sheet die Einzelframes zurueckzugewinnen. Aeltere Dateien tragen nur
    // die ersten vier Parameter — dann fragt resolveSpriteFrameSize() nach.
    struct SpriteInfo
    {
        int cols = 0, rows = 0, frames = 0, fps = 0;
        int srcW = 0, srcH = 0;   // 0 = nicht im Dateinamen enthalten
        bool hasSourceSize() const { return srcW > 0 && srcH > 0; }
    };
    // Vorgabe fuer die lange Seite, wenn die Originalgroesse geschaetzt wird
    static constexpr int kSpriteImportLongSide = 1024;
    // Zusatz im Dateinamen erkennen und auslesen (vier oder sechs Parameter)
    static bool  parseSpriteFileName(const QString &path, SpriteInfo &info);
    // Lage der Zelle mit dem angegebenen Index im Sheet
    static QRect spriteCellRect(const QPixmap &sheet, const SpriteInfo &info, int index);
    // Startwert des Nachfrage-Dialogs aus dem Seitenverhaeltnis der Zelle
    static QSize spriteCellSuggestion(const QSize &cell);
    // Sheet anhand der SpriteInfo wieder in Einzelframes zerlegen
    static QVector<QPixmap> sliceSpriteSheet(const QPixmap &sheet, const SpriteInfo &info,
                                             const QSize &frameSize);
    // Originalgroesse aus dem Dateinamen lesen oder erfragen (leer = abgebrochen)
    QSize resolveSpriteFrameSize(const QPixmap &sheet, const SpriteInfo &info);

    // Grid helpers
    struct GridDims { int cols, rows; };
    GridDims findOptimalGrid(int N) const;
    GridDims m_grid = {1,1};   // Raster des Export-Sheets (nur ausgewählte Frames)
    QSize    m_cellSize;       // Zellgröße des Export-Sheets (Einzelbild: proportional)
    struct Sliders { int first, last, step; };
    const Sliders getSliderValues() const;
    // Hauptvideo: alle Frames im Sliderbereich mit Schrittweite (ggf. mit
    // PingPong-Kopien) – unabhängig von der Auswahl
    QList<int> mainKeys() const;
    // VideoAnhang: alle Frames, unabhängig von den Reglern
    QList<int> attachKeys() const;
    // Beide hintereinander
    QList<int> rangeKeys() const;
    // Davon nur die ausgewählten Frames – genau diese werden exportiert
    QList<int> selectedKeys() const;
    // Zellgröße eines Sheets mit diesen Frames im Raster g
    QSize gridCellSize(const QList<int> &keys, const GridDims &g) const;
    // Sheet aus den angegebenen Frames; dimDisabled graut abgewählte Frames aus.
    // prepared erhält auf Wunsch die aufbereiteten Frames in derselben Reihenfolge.
    QPixmap composeGrid(const QList<int> &keys, const GridDims &g, const QSize &cellSize,
                        bool dimDisabled, QList<QPixmap> *prepared = nullptr) const;
    // Angezeigtes Grid im Frame Grabber: alle Frames des Bereichs. Klick auf ein
    // Einzelbild setzt die Bildposition, Strg+Klick schaltet es an bzw. ab
    struct GridPanel
    {
        QLabel    *label = nullptr;
        QPixmap    pixmap;
        GridDims   dims = {1,1};
        QList<int> keys;
        QRect      drawRect;   // Lage des skalierten Grids im Label
        QPixmap    scaled;     // skaliertes Grid ohne Rahmen
    };
    GridPanel m_mainPanel;     // Hauptvideo
    GridPanel m_attachPanel;   // VideoAnhang
    // Panel zum Label, nullptr = keines
    const GridPanel *gridPanel(const QObject *label) const;
    void fitGridPixmap(GridPanel &panel);
    // Leeres unteres Panel: Platz für einen Frame mit Hinweistext
    void drawAttachPlaceholder();
    // Rahmen um den aktuellen Frame auf das skalierte Grid zeichnen
    void drawGridMarker(const GridPanel &panel);
    // Vorschau rechts neben dem Grid auf den aktuellen Frame setzen
    void updatePreview(int key);
    // Frame unter der Mausposition im Grid-Label, -1 = keiner
    static int gridKeyAt(const GridPanel &panel, const QPoint &pos);
    // Linke Maustaste im Grid bzw. auf der Vorschau: Klick oder Drag & Drop
    bool handleGridMouse(QObject *obj, const QMouseEvent *me);
    QObject  *m_pressLabel = nullptr;   // Label mit gedrückter linker Taste
    QPoint    m_pressPos;
    int       m_pressKey   = -1;        // Frame unter der Maus beim Drücken (nur Grid)
    FrameDrag m_frameDrag;
    QString   m_sourcePath;             // geladene Datei oder URL
    // Dateiname der Eingabe ohne Endung und Sprite-Parameter
    QString sourceBaseName() const;
    void dragFrame(int key);
    // Laufende Vorschau als GIF ziehen (bei nur einem Frame als PNG)
    void dragPreviewVideo();
    // Bildrate des Exports aus Geschwindigkeit und Schrittweite
    double exportFps() const;
    void setFrameEnabled(int index, bool on);
    // Anzahl der Frames, die der aktuelle Bereich exportiert (1 = Einzelbild)
    int exportFrameCount() const;
    // Vorgabename im Subordner-Modus: "video"/"picture" + 8-stelliger Hash
    QString exportDefaultName() const;
    // Tatsächlicher Sprite-Sheet-Dateiname inkl. Parameterliste
    // (cols_rows_frames_fps_breite_hoehe), beim Einzelbild stattdessen mit
    // _BreitexHoehe der tatsächlichen Ausgabe
    QString spriteFileName(const QString &pngPath) const;
    // Parameterliste bzw. Größenangabe am Ende eines Namens entfernen, damit ein
    // erneuter Export die alte Liste ersetzt statt eine zweite anzuhängen
    static QString stripExportSuffix(const QString &stem);
    // Liste der bereits existierenden Zieldateien der gewählten Formate
    QStringList existingExportTargets(const QString &dir, const QString &base,
                                      bool webm, bool mp4, bool gif, bool png) const;
    // Dateinamen (ohne Pfad) des Einzelbilder-Exports: Präfix + Folgenummer
    static QStringList singleFrameNames(const QString &prefix, int count);
    // Größe des zu exportierenden Einzelbildes (proportional skaliert)
    QSize exportImageSize() const;
    // Maße eines Quellframes nach Anwendung des Crop-Rechtecks — die Groesse,
    // die beim Export als Parameter 5 und 6 im Dateinamen landet
    QSize sourceFrameSize() const;
    // Mindestens 10 Pixel mit Alpha < 32?
    static bool hasTransparency(const QImage &img);
    // Bild zentriert in eine Box legen und den Rand auffüllen
    static QImage padCentered(const QImage &fitted, const QSize &target,
                              bool transparentFill);
    // Ausschnitt ohne zu skalieren auf ein Seitenverhältnis erweitern (Label-
    // Auswahl); Pixel des Originalbildes außerhalb des Ausschnitts gehen vor Rand
    QPixmap expandToRatio(const QPixmap &src, const QRect &crop, const QSize &ratio,
                          bool transparentFill) const;
    // Bereich des Originalbildes, den expandToRatio() übernimmt
    static QRect grownRect(const QSize &src, const QRect &crop, const QSize &target);
    // Linke obere Ecke des aufbereiteten Bildes im Quellframe
    QPoint preparedOrigin(int index) const;
    // Radierstriche (Koordinaten des aufbereiteten Bildes) auf die Frames anwenden
    void applyErase(const Label::EraseMask &global, const QHash<int, Label::EraseMask> &perFrame);
    void eraseAttachItem(int key, const Label::EraseMask &mask);
    // Enthält der Quellframe transparente Pixel? (Ergebnis wird gemerkt)
    bool frameHasTransparency(int index) const;
    // Quellframe mit Zuschnitt und Seitenverhältnis-Erweiterung
    QPixmap preparedFrame(int index) const;
    // Maße, die preparedFrame() liefern würde – ohne das Bild zu bauen
    QSize preparedFrameSize(int index) const;
    void paintGrid();
    void startPlayback();
    void updateTitle();
    // Aktuellen Frame anzeigen (Video: Bild, Grid: Vorschau und Rahmen)
    void displayCurrent();
    void restartPlayTimer();
    // Nächster ausgewählter Frame in Richtung dir (±1), mit Umlauf; -1 = keiner
    int  nextActiveKey(int from, int dir) const;
    // Ziel der Pfeiltasten hoch (dir = -1) / runter (+1) im Grid
    int  rowTargetKey(int dir) const;
    // Pfeiltasten in der Pause; true = Taste verbraucht
    bool handleNavigationKey(int key);
    // R, W und A in der Videoansicht
    bool handleToolKey(const QKeyEvent *ke);
    // Radieren (Key_R), Wiederherstellen (Key_W) oder Seitenverhältnis (Key_A)
    // centerCursor: Radierer in der Bildmitte starten (Aufruf aus dem Menü)
    void triggerTool(int key, bool centerCursor = false);
    void keepPlayIndexInRange();
    // Vorschau des Bildes an einem Griff des Bereichsreglers (nur in der Pause)
    int  m_sliderPreview = -1;   // angezeigter Vorschau-Frame, -1 = keiner
    void showSliderPreview(int index);
    void endSliderPreview();
    void onRangeChanged();
    void reduceMinMax();

private slots:
    void toggleView();
    void lowerValueChanged(int value);
    void upperValueChanged(int value);
    void sortValueChanged(int value);
    void speedValueChanged(int value);
    void playTick();
    void togglePause();
    void toggleBgRemoval();
    void setRangeBoundToCurrent(bool lower);
    void startBgRemoval();
    void onBgFrameReady(int index, QPixmap result);
    void onBgProgress(int done, int total);
    void onBgFinished();
    void openFile();
    void saveSpriteSheet(const QString &path);
    void saveVideo(const QString &path);
    // singleFrames: alle ausgewählten Frames als einzelne PNG-Dateien speichern
    void exportDialog(bool singleFrames);
    void runExport(const QString &dir, const QString &baseName,
                   bool webm, bool mp4, bool gif, bool png);
    void saveSingleFrames(const QString &dir, const QString &prefix);
    void openWithExplorer();
    void openWithUrl();
    void openWithXnView();
    void openWithFastStone();
    void onFramesExtracted(QVector<QPixmap> frames, int delayMs);
    void onPreviewReady(QString sourcePath, QPixmap preview);

    void openWithViewer(const QString &settingsKey, const QString &title);
};

#endif // MAINWINDOW_H
