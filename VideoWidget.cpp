#include "VideoWidget.h"
#include "Label.h"
#include "RangeSlider.h"
#include "StepSlider.h"
#include "ComfyBgRemover.h"
#include "VideoExporter.h"
#include "FrameExtractor.h"
#include "SpriteImportDialog.h"

#include <QDragEnterEvent>
#include <QMimeData>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QStackedWidget>
#include <QDebug>
#include <QDir>
#include <QMenuBar>
#include <QMenu>
#include <QActionGroup>
#include <QPainter>
#include <QSettings>
#include <QFileInfo>
#include <QKeyEvent>
#include <QApplication>
#include <QFileDialog>
#include <QMessageBox>
#include <QFile>
#include <QTextStream>
#include <QDesktopServices>
#include <QUrl>
#include <QProcess>
#include <cmath>
#include <QRegularExpression>
#include <QFileDialog>
#include <qnetworkreply.h>
#include <QWidgetAction>
#include <QLabel>
#include <QCursor>
#include <QDialog>
#include <QDialogButtonBox>
#include <QProgressDialog>
#include <QFormLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QCryptographicHash>
#include <QPlainTextEdit>
#include <QSplitter>
#include <QTime>

// ─── Constructor ────────────────────────────────────────────────────────────

VideoWidget::VideoWidget(QWidget *parent)
    : QMainWindow(parent)
{
    setWindowTitle("VideoConverter");
    QCoreApplication::setOrganizationName("michaelSW");
    QCoreApplication::setOrganizationDomain("uyuni.de");
    QCoreApplication::setApplicationName("VideoConverter");

    // Menu
    QMenuBar *bar = new QMenuBar(this);
    setMenuBar(bar);
    QMenu *menu = new QMenu("Auflösung", bar);
    bar->addMenu(menu);
    QActionGroup *resGroup = new QActionGroup(this);
    resGroup->setExclusive(true);
    QAction *act1024 = menu->addAction("1024 × 1024", this, [this]{ m_resolution = 1024; });
    act1024->setCheckable(true);
    act1024->setChecked(true);
    resGroup->addAction(act1024);
    QAction *act2048 = menu->addAction("2048 × 2048", this, [this]{ m_resolution = 2048; });
    act2048->setCheckable(true);
    resGroup->addAction(act2048);

    QMenu *menuOpen = new QMenu("Öffnen", bar);
    bar->addMenu(menuOpen);
    QAction *actOpen = menuOpen->addAction("Datei öffnen …", this, &VideoWidget::openFile);
    actOpen->setShortcut(QKeySequence::Open);
    menuOpen->addSeparator();
    m_recentMenu   = menuOpen->addMenu("Zuletzt geöffnet");
    connect(m_recentMenu, &QMenu::hovered, this, [this](QAction *act)
            {
                QLabel *preview = m_recentMenu->findChild<QLabel*>("hoverPreview", Qt::FindDirectChildrenOnly);
                if (!preview)
                {
                    preview = new QLabel(m_recentMenu, Qt::ToolTip | Qt::FramelessWindowHint);
                    preview->setObjectName("hoverPreview");
                    preview->setAttribute(Qt::WA_ShowWithoutActivating);
                }
                const QIcon ic = act->icon();
                const QList<QSize> sizes = ic.availableSizes();
                const QPixmap px = sizes.isEmpty() ? QPixmap() : ic.pixmap(sizes.first());
                if (px.isNull())
                {
                    preview->hide();
                    return;
                }
                preview->setPixmap(px);
                preview->resize(px.size());
                preview->move(QCursor::pos() + QPoint(20, 0));
                preview->show();
            });
    connect(m_recentMenu, &QMenu::aboutToHide, this, [this]
            {
                if (auto *p = m_recentMenu->findChild<QLabel*>("hoverPreview", Qt::FindDirectChildrenOnly))
                    p->hide();
            });

    // Eigener Extractor nur fürs erste Frame jeder History-Datei (asynchron, serialisiert)
    m_previewExtractor = new FrameExtractor("ffmpeg", this);
    connect(m_previewExtractor, &FrameExtractor::firstFrameReady,
            this, &VideoWidget::onPreviewReady);
    for (const QString &entry : QSettings().value("history/files").toStringList())
    {
        enqueuePreviewExtraction(entry.split(",").first());
    }

    rebuildRecentMenu();

    m_exportMenu = menuOpen->addMenu("Zuletzt exportiert");
    rebuildExportMenu();

    QMenu *menuSave = new QMenu("Speichern", bar);
    bar->addMenu(menuSave);
    menuSave->addAction("Exportieren …",  this, [this] { exportDialog(false); });
    menuSave->addAction("Einzelbilder …", this, [this] { exportDialog(true); });
    menuSave->addSeparator();
    QMenu *menuOpenWith = menuOpen->addMenu("Öffnen mit …");
    menuOpenWith->addAction("Explorer/Website",  this, &VideoWidget::openWithExplorer);
    menuOpenWith->addAction("URL",  this, &VideoWidget::openWithUrl);
    menuOpenWith->addAction("XnView",    this, &VideoWidget::openWithXnView);
    menuOpenWith->addAction("FastStone", this, &VideoWidget::openWithFastStone);

    QMenu *menuEdit = new QMenu("Bearbeiten", bar);
    bar->addMenu(menuEdit);
    menuEdit->addAction("Pause / Weiter  [Space]", this, &VideoWidget::togglePause);
    menuEdit->addAction("min/max reduzieren", this, &VideoWidget::reduceMinMax);
    QAction *actPingPong = menuEdit->addAction("PingPong (rückwärts anhängen)");
    actPingPong->setCheckable(true);
    connect(actPingPong, &QAction::toggled, this, &VideoWidget::setPingPong);
    QAction *actAttach = menuEdit->addAction("VideoAnhang");
    actAttach->setCheckable(true);
    connect(actAttach, &QAction::toggled, this, &VideoWidget::setVideoAttach);
    // Höchstens einer von beiden ist aktiv, der andere ist solange gesperrt
    connect(actPingPong, &QAction::toggled, actAttach,   &QAction::setDisabled);
    connect(actAttach,   &QAction::toggled, actPingPong, &QAction::setDisabled);
    menuEdit->addSeparator();
    // Aus dem Menü startet der Radierer immer in der Bildmitte
    menuEdit->addAction("Radieren  [R]",         this, [this] { triggerTool(Qt::Key_R, true); });
    menuEdit->addAction("Wiederherstellen  [W]", this, [this] { triggerTool(Qt::Key_W, true); });
    menuEdit->addAction("Seitenverhältnis …  [A]", this, [this] { triggerTool(Qt::Key_A); });
    menuEdit->addSeparator();
    // Nur in der Pause: aktuelles Bild wird Anfang bzw. Ende der Auswahl
    menuEdit->addAction("Aktuelles Bild als Anfang  [B]", this, [this] { setRangeBoundToCurrent(true); });
    menuEdit->addAction("Aktuelles Bild als Ende  [E]",   this, [this] { setRangeBoundToCurrent(false); });

    QMenu *menuFx = new QMenu("Effekte", bar);
    bar->addMenu(menuFx);

    QMenu *menuNode = menuFx->addMenu("ComfyUI Node");
    m_nodeGroup = new QActionGroup(this);
    m_nodeGroup->setExclusive(true);
    for (const QString &n : { "BiRefNet_Hugo", "BiRefNetRMBG" })
    {
        QAction *a = menuNode->addAction(n);
        a->setCheckable(true);
        a->setChecked(n == QLatin1String("BiRefNetRMBG"));
        m_nodeGroup->addAction(a);
    }

    QMenu *menuModel = menuFx->addMenu("BiRefNet Modell");
    m_modelGroup = new QActionGroup(this);
    m_modelGroup->setExclusive(true);

    auto rebuildModelMenu = [this, menuModel]()
    {
        for (QAction *a : m_modelGroup->actions())
        {
            menuModel->removeAction(a);
            m_modelGroup->removeAction(a);
            delete a;
        }
        const bool isRMBG = m_nodeGroup->checkedAction() &&
                            m_nodeGroup->checkedAction()->text() == "BiRefNetRMBG";
        const QStringList models = isRMBG
                                       ? QStringList{ "BiRefNet-general", "BiRefNet_512x512", "BiRefNet-HR",
                                                     "BiRefNet-portrait", "BiRefNet-matting", "BiRefNet-HR-matting",
                                                     "BiRefNet_lite", "BiRefNet_lite-2K", "BiRefNet_dynamic",
                                                     "BiRefNet_lite-matting", "BiRefNet_toonout" }
                                       : QStringList{ "ZhengPeng7/BiRefNet", "ZhengPeng7/BiRefNet_HR",
                                                     "ZhengPeng7/BiRefNet-portrait" };
        for (const QString &m : models)
        {
            QAction *a = menuModel->addAction(m);
            a->setCheckable(true);
            m_modelGroup->addAction(a);
        }
        if (!m_modelGroup->actions().isEmpty())
            m_modelGroup->actions().first()->setChecked(true);
    };
    rebuildModelMenu();

    connect(m_nodeGroup, &QActionGroup::triggered, this, [rebuildModelMenu](QAction *)
            {
                rebuildModelMenu();
            });

    menuFx->addSeparator();
    m_actBgRemove = menuFx->addAction("Hintergrund entfernen (ComfyUI)  [H]", this,
                                      &VideoWidget::toggleBgRemoval);
    menuFx->addSeparator();
    menuFx->addAction("Hintergrund wiederherstellen", this, [this]
                      {
                          m_bigMap = m_bigMapBackup;
                          for (AttachItem &item : m_attachItems) item.image = item.original;
                          m_attachScaled.clear();
                          logMessage(QString("Hintergrund wiederhergestellt (%1 Frames)")
                                         .arg(m_bigMap.size() + m_attachItems.size()));
                          if (m_showingGrid) paintGrid();
                          else               displayCurrent();
                      });

    QMenu *menuLog = new QMenu("Protokoll", bar);
    bar->addMenu(menuLog);
    m_actLog = menuLog->addAction("Protokoll anzeigen");
    m_actLog->setCheckable(true);
    m_actLog->setShortcut(QKeySequence("Ctrl+L"));
    connect(m_actLog, &QAction::toggled, this, &VideoWidget::setLogVisible);
    menuLog->addAction("Protokoll löschen", this, [this]
                       {
                           m_logView->clear();
                       });

    // ── Layout ──
    resize(1000, 680);
    QWidget *central = new QWidget(this);
    QVBoxLayout *centralLayout = new QVBoxLayout(central);
    centralLayout->setContentsMargins(0, 0, 0, 0);
    centralLayout->setSpacing(0);

    // Oberer Teil (Anzeige + Regler) und Protokoll teilen sich den Platz über
    // einen Trenner, damit die Protokollhöhe nur manuell verändert wird.
    m_splitter = new QSplitter(Qt::Vertical, central);
    m_splitter->setChildrenCollapsible(false);
    QWidget *topPart = new QWidget(m_splitter);
    QVBoxLayout *mainLayout = new QVBoxLayout(topPart);
    mainLayout->setContentsMargins(2, 2, 2, 2);
    mainLayout->setSpacing(2);

    m_stack = new QStackedWidget(topPart);

    // Page 0: live video/GIF
    m_label = new Label("Zieh ein Video hierher", m_stack);
    m_label->setAlignment(Qt::AlignCenter);
    m_label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    m_stack->addWidget(m_label);  // index 0

    // Page 1: sprite sheet + animated preview side by side
    QWidget *gridPage = new QWidget(m_stack);
    QHBoxLayout *gridLayout = new QHBoxLayout(gridPage);
    gridLayout->setContentsMargins(0, 0, 0, 0);
    gridLayout->setSpacing(4);

    m_gridLabel = new QLabel(gridPage);
    m_gridLabel->setAlignment(Qt::AlignCenter);
    m_gridLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    m_gridLabel->setStyleSheet("background-color: #111;");
    m_gridLabel->installEventFilter(this);

    m_attachLabel = new QLabel(gridPage);
    m_attachLabel->setAlignment(Qt::AlignCenter);
    m_attachLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    m_attachLabel->setMinimumHeight(120);
    m_attachLabel->setStyleSheet("background-color: #111;");
    m_attachLabel->setAcceptDrops(true);   // siehe handleAttachDrop()
    m_attachLabel->installEventFilter(this);
    m_attachLabel->hide();
    m_gridLabel->setMinimumHeight(120);
    m_mainPanel.label   = m_gridLabel;
    m_attachPanel.label = m_attachLabel;

    m_gridColumn = new QVBoxLayout;
    m_gridColumn->setSpacing(4);
    m_gridColumn->addWidget(m_gridLabel, 1);
    m_gridColumn->addWidget(m_attachLabel, 1);

    m_previewLabel = new QLabel(gridPage);
    m_previewLabel->setAlignment(Qt::AlignCenter);
    m_previewLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Ignored);
    m_previewLabel->setStyleSheet("background-color: #1a1a2e; border-left: 2px solid #444;");
    m_previewLabel->setMinimumWidth(180);
    m_previewLabel->setMaximumWidth(360);
    m_previewLabel->installEventFilter(this);

    gridLayout->addLayout(m_gridColumn, 3);
    m_trashLabel = new QLabel(gridPage);
    m_trashLabel->setAlignment(Qt::AlignCenter);
    m_trashLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    m_trashLabel->setStyleSheet(m_previewLabel->styleSheet());
    m_trashLabel->setMinimumWidth(m_previewLabel->minimumWidth());
    m_trashLabel->setMaximumWidth(m_previewLabel->maximumWidth());
    m_trashLabel->setFixedHeight(160);
    m_trashLabel->setAcceptDrops(true);
    m_trashLabel->installEventFilter(this);
    m_trashLabel->hide();

    QVBoxLayout *previewColumn = new QVBoxLayout;
    previewColumn->setSpacing(4);
    previewColumn->addWidget(m_previewLabel, 1);
    previewColumn->addWidget(m_trashLabel);
    gridLayout->addLayout(previewColumn, 1);
    m_stack->addWidget(gridPage);  // index 1

    mainLayout->addWidget(m_stack, 1);

    // Bottom controls
    QHBoxLayout *ctrlLayout = new QHBoxLayout();
    ctrlLayout->setContentsMargins(4, 0, 4, 4);
    m_labelLower  = new QLabel("–",   topPart);
    m_rangeSlider = new RangeSlider(topPart, Qt::Horizontal);
    m_labelUpper  = new QLabel("–",   topPart);
    m_labelSort   = new QLabel("–",   topPart);
    m_sortSlider  = new StepSlider(Qt::Horizontal, topPart);
    m_sortSlider->setMaximumWidth(80);
    m_sortSlider->setMinimum(1);
    m_sortSlider->setValue(1);
    m_labelSpeed  = new QLabel("– ms", topPart);
    m_speedSlider = new StepSlider(Qt::Horizontal, topPart);
    m_speedSlider->setMaximumWidth(80);
    m_speedSlider->setRange(10, 200);
    m_speedSlider->setValue(40);
    m_speedSlider->setEnabled(false);
    m_rangeSlider->blockSignals(true);
    m_sortSlider->blockSignals(true);
    m_speedSlider->blockSignals(true);
    ctrlLayout->addWidget(m_labelLower);
    ctrlLayout->addWidget(m_rangeSlider, 1);
    ctrlLayout->addWidget(m_labelUpper);
    ctrlLayout->addWidget(m_labelSort);
    ctrlLayout->addWidget(m_sortSlider);
    ctrlLayout->addWidget(m_labelSpeed);
    ctrlLayout->addWidget(m_speedSlider);
    mainLayout->addLayout(ctrlLayout);

    // Protokoll ganz unten – beim Start ausgeblendet
    m_logView = new QPlainTextEdit(m_splitter);
    m_logView->setReadOnly(true);
    m_logView->setMaximumBlockCount(1000);
    m_logView->setFrameShape(QFrame::StyledPanel);
    // Umbruch statt horizontaler Scrollleiste, sonst frisst diese eine der Zeilen
    m_logView->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    // eigene Mindesthöhe, damit der Trenner bis auf eine Zeile herunter darf
    m_logView->setMinimumHeight(logLinesHeight(1));
    m_logView->hide();

    m_splitter->addWidget(topPart);
    m_splitter->addWidget(m_logView);
    m_splitter->setStretchFactor(0, 1);   // nur der obere Teil wächst mit dem Fenster
    m_splitter->setStretchFactor(1, 0);
    centralLayout->addWidget(m_splitter);

    setCentralWidget(central);

    // Connections
    connect(m_label, &Label::rightClicked, this, &VideoWidget::toggleView);
    connect(m_label, &Label::eraseApplied, this, &VideoWidget::applyErase);
    connect(m_label, &Label::eraseModeChanged, this, &VideoWidget::updateTitle);
    // Vorschau des Wiederherstellens: Original vor "Hintergrund entfernen"/Radieren
    m_label->setOriginalProvider([this](int index, QPoint *origin)
                                 {
                                     if (isAttachKey(index))
                                     {
                                         *origin = QPoint();
                                         return fitToMain(m_attachItems.value(index).original);
                                     }
                                     if (index < 0 || index >= m_bigMapBackup.size()) return QPixmap();
                                     *origin = preparedOrigin(index);
                                     return m_bigMapBackup[index];
                                 });
    connect(m_label, &Label::cropChanged,  this, [this]
            {
                if (!m_playTimer.isActive())
                    displayCurrent();
            });
    m_playTimer.setTimerType(Qt::PreciseTimer);
    qApp->installEventFilter(this);
    connect(&m_playTimer,    &QTimer::timeout, this, &VideoWidget::playTick);
    connect(m_rangeSlider, &RangeSlider::lowerValueChanged, this, &VideoWidget::lowerValueChanged);
    connect(m_rangeSlider, &RangeSlider::handlePressed,     this, &VideoWidget::showSliderPreview);
    connect(m_rangeSlider, &RangeSlider::upperValueChanged, this, &VideoWidget::upperValueChanged);
    connect(m_sortSlider,  &QSlider::valueChanged,          this, &VideoWidget::sortValueChanged);
    connect(m_speedSlider, &QSlider::valueChanged,          this, &VideoWidget::speedValueChanged);
    setAcceptDrops(true);

    QMetaObject::invokeMethod(this, [this]
                              {
                                  // Beim Start den obersten "Zuletzt geöffnet"-Eintrag automatisch öffnen
                                  const QStringList opened = QSettings().value("history/files").toStringList();
                                  if (!opened.isEmpty()) doDropEvent(opened.first());
                              }, Qt::QueuedConnection);
}

// ─── View toggle ────────────────────────────────────────────────────────────

void VideoWidget::toggleView()
{
    if (m_bigMap.isEmpty()) return;
    m_showingGrid = !m_showingGrid;
    m_stack->setCurrentIndex(m_showingGrid ? 1 : 0);
    // Wiedergabe und Bildposition laufen in beiden Ansichten weiter
    if (m_showingGrid)
    {
        paintGrid();
    }
    else
    {
        displayCurrent();
        updateTitle();
    }
}

bool VideoWidget::eventFilter(QObject *obj, QEvent *event)
{
    // Pfeiltasten im Hauptfenster abfangen, bevor ein Schieberegler sie bekommt
    if (event->type() == QEvent::KeyPress
        || event->type() == QEvent::MouseButtonPress
        || event->type() == QEvent::MouseButtonDblClick)
    {
        const QWidget *w = qobject_cast<QWidget *>(obj);
        if (w && w->window() == this)
        {
            // Vorschau eines Reglergriffs endet mit jeder anderen Aktion
            // – außer beim Ziehen aus der Vorschau, dort zählt das angezeigte Bild
            const bool dragStart = obj == m_previewLabel && event->type() != QEvent::KeyPress
                && static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton;
            if (obj != m_rangeSlider && !dragStart) endSliderPreview();
            if (event->type() == QEvent::KeyPress)
            {
                const QKeyEvent *ke = static_cast<QKeyEvent *>(event);
                if (handleNavigationKey(ke->key()) || handleToolKey(ke)) return true;
            }
        }
    }
    const GridPanel *panel = gridPanel(obj);
    if ((obj == m_attachLabel || obj == m_trashLabel) && handleAttachDrop(obj, event)) return true;
    if (obj == m_trashLabel && event->type() == QEvent::Resize) drawTrash();
    if ((panel || obj == m_previewLabel || obj == m_trashLabel)
        && (event->type() == QEvent::MouseButtonPress
            || event->type() == QEvent::MouseButtonDblClick
            || event->type() == QEvent::MouseMove
            || event->type() == QEvent::MouseButtonRelease)
        && handleGridMouse(obj, static_cast<QMouseEvent *>(event)))
    {
        return true;
    }
    if ((panel || obj == m_previewLabel)
        && event->type() == QEvent::MouseButtonRelease)
    {
        const QMouseEvent *me = static_cast<QMouseEvent*>(event);
        if (me->button() == Qt::RightButton)
        {
            // Rechtsklick auf ein Einzelbild macht es vor dem Wechsel zur
            // aktuellen Bildposition – das Video zeigt dann genau dieses Bild
            if (panel)
            {
                const int key = gridKeyAt(*panel, me->position().toPoint());
                if (key >= 0) m_playIndex = key;
            }
            toggleView();
            return true;
        }
    }
    if (panel && event->type() == QEvent::Resize && m_showingGrid)
    {
        fitGridPixmap(panel == &m_mainPanel ? m_mainPanel : m_attachPanel);
    }
    return QMainWindow::eventFilter(obj, event);
}

// Linksklick setzt die aktuelle Bildposition, Strg+Linksklick schaltet das
// Einzelbild an bzw. ab. Beides wirkt erst beim Loslassen, damit Ziehen weder
// Position noch Auswahl ändert. true = Ereignis verbraucht
bool VideoWidget::handleGridMouse(QObject *obj, const QMouseEvent *me)
{
    const QPoint pos = me->position().toPoint();
    const GridPanel *panel = gridPanel(obj);
    if (me->type() == QEvent::MouseMove)
    {
        if (obj != m_pressLabel || !(me->buttons() & Qt::LeftButton)) return false;
        if ((pos - m_pressPos).manhattanLength() < QApplication::startDragDistance()) return true;

        m_pressLabel = nullptr;
        if (panel)                    dragFrame(m_pressKey);
        else if (obj == m_trashLabel) dragFrame(kTrashKey);
        else if (m_paused)            dragFrame(m_sliderPreview >= 0 ? m_sliderPreview : m_playIndex);
        else                          dragPreviewVideo();
        return true;
    }
    if (me->button() != Qt::LeftButton) return false;

    if (me->type() != QEvent::MouseButtonRelease)
    {
        m_pressLabel = obj;
        m_pressPos   = pos;
        m_pressKey   = panel ? gridKeyAt(*panel, pos) : -1;
        return true;
    }
    if (obj != m_pressLabel) return true;   // Ziehen ist schon erledigt
    m_pressLabel = nullptr;

    if (!panel)
    {
        endSliderPreview();
    }
    else if (m_pressKey >= 0 && gridKeyAt(*panel, pos) == m_pressKey)
    {
        if (me->modifiers() & Qt::ControlModifier)
        {
            setFrameEnabled(m_pressKey, !frameEnabled(m_pressKey));
        }
        else
        {
            m_playIndex = m_pressKey;
            displayCurrent();
            restartPlayTimer();   // eine laufende Wiedergabe geht von hier weiter
        }
    }
    return true;
}

// ─── Drag & Drop in andere Programme ────────────────────────────────────────

QString VideoWidget::sourceBaseName() const
{
    const QString file = m_sourcePath.startsWith("http", Qt::CaseInsensitive)
                             ? QUrl(m_sourcePath).fileName()
                             : m_sourcePath;
    QString base = QFileInfo(file).completeBaseName();
    // Mit der Parameterliste würde das Ergebnis beim Öffnen als Sprite-Sheet gelten
    static const QRegularExpression spriteList(R"(\(\d+_\d+_\d+_\d+(?:_\d+_\d+)?\)$)");
    static const QRegularExpression forbidden(R"([<>:"/\\|?*\x00-\x1f])");
    base.remove(spriteList);
    base.replace(forbidden, "_");
    return base.isEmpty() ? QString("video") : base;
}

void VideoWidget::dragFrame(int key)
{
    const QPixmap frame = key == kTrashKey ? fitToMain(m_trash.image) : preparedFrame(key);
    if (m_fillingMap || frame.isNull()) return;

    // Nummer wie am Bereichsregler; PingPong-Kopien tragen die ihres Originals
    // Frames des VideoAnhangs zählen nach ihrer Stelle im unteren Panel.
    QString name = sourceBaseName();
    if (key == kTrashKey)
    {
        name += "_papierkorb";
    }
    else
    {
        const bool attached = isAttachKey(key);
        name += QString(attached ? "_anhang_%1" : "_%1")
                    .arg(attached ? m_attachOrder.indexOf(key) : sourceIndex(key),
                         4, 10, QLatin1Char('0'));
    }
    m_dragKey = key;   // für das Ablegen im eigenen Fenster
    const QString error = m_frameDrag.dragPng(this, frame, name);
    m_dragKey = -1;
    clearDropMark();
    if (!error.isEmpty()) logMessage("Ziehen fehlgeschlagen: " + error);
}

void VideoWidget::dragPreviewVideo()
{
    const QList<int> keys = selectedKeys();
    if (m_fillingMap || keys.isEmpty()) return;
    if (keys.size() == 1)
    {
        dragFrame(keys.first());
        return;
    }
    QList<QImage> frames;
    frames.reserve(keys.size());
    for (int key : keys)
    {
        const auto it = m_previewFrames.constFind(key);
        frames << (it != m_previewFrames.constEnd() ? *it : preparedFrame(key)).toImage();
    }
    const QString error = m_frameDrag.dragGif(this, frames, exportFps(), sourceBaseName(),
                                              preparedFrame(m_playIndex));
    if (!error.isEmpty()) logMessage("Ziehen fehlgeschlagen: " + error);
}

double VideoWidget::exportFps() const
{
    const int step = getSliderValues().step;
    return step > 0 && m_delay > 0 ? 1000.0 / (m_delay * step) : 25.0;
}

// ─── Grid layout optimisation ────────────────────────────────────────────────

VideoWidget::GridDims VideoWidget::findOptimalGrid(int N) const
{
    if (N <= 0) return {1, 1};

    int    bestCols = 1, bestRows = N;
    double bestScore = 1e9;

    for (int cols = 1; cols <= N; ++cols)
    {
        const int baseRows = (N + cols - 1) / cols;
        // try +0 and +1 extra row
        for (int extra = 0; extra <= 1; ++extra)
        {
            const int rows  = baseRows + extra;
            const int waste = cols * rows - N;

            // cell aspect ratio for a square texture
            const double cellAspect = static_cast<double>(rows) / cols;

            // symmetric log-ratio: 0 = perfect, grows for over- and under-stretch
            const double distortion = std::abs(std::log(cellAspect));

            // waste penalty is mild — user accepts +1 row/col
            const double score = distortion + waste * 0.15;

            if (score < bestScore)
            {
                bestScore = score;
                bestCols  = cols;
                bestRows  = rows;
            }
        }
    }
    return {bestCols, bestRows};
}

// ─── Playback through m_bigMap selection ─────────────────────────────────────

void VideoWidget::togglePause()
{
    if (m_fillingMap || m_bigMap.isEmpty()) return;
    m_paused = !m_paused;
    m_label->setErasePerFrame(m_paused);
    // Steuert Video und Grid-Vorschau gleichermaßen; die Position bleibt erhalten
    if (m_paused)
    {
        m_playTimer.stop();
    }
    else
    {
        restartPlayTimer();
    }
    updateTitle();
}

void VideoWidget::restartPlayTimer()
{
    if (m_fillingMap || m_paused || m_bigMap.isEmpty()) return;
    m_playTimer.start(qMax(1, m_delay * m_sortSlider->value()));
}

void VideoWidget::reduceMinMax()
{
    if (m_bigMap.isEmpty()) return;

    const int lower = m_rangeSlider->lowerValue();
    const int upper = m_rangeSlider->upperValue();
    if (lower <= 0 && upper >= m_bigMap.size() - 1) return; // nichts zu reduzieren

    const int newCount = upper - lower + 1;
    m_bigMap       = m_bigMap.mid(lower, newCount);
    m_bigMapBackup = m_bigMapBackup.mid(lower, newCount); // gelöschte Frames sind unwiederruflich weg
    m_frameEnabled = m_frameEnabled.mid(lower, newCount);
    if (!m_pingEnabled.isEmpty())
        m_pingEnabled = m_pingEnabled.mid(lower, newCount);

    m_playTimer.stop();

    // Aktuelle Position relativ zum neuen Bereich erhalten
    if (!isAttachKey(m_playIndex))
        m_playIndex = qBound(0, sourceIndex(m_playIndex) - lower, newCount - 1);

    m_rangeSlider->blockSignals(true);
    m_sortSlider->blockSignals(true);

    m_rangeSlider->setRange(0, newCount - 1);
    m_rangeSlider->setLowerValue(0);
    m_rangeSlider->setUpperValue(newCount - 1);
    m_rangeSlider->setValue(qMax(0, sourceIndex(m_playIndex)));

    const int maxSort = qMax(1, newCount / 2);
    const int newSort  = qBound(1, m_sortSlider->value(), maxSort);
    m_sortSlider->setRange(1, maxSort);
    m_sortSlider->setValue(newSort);

    m_rangeSlider->blockSignals(false);
    m_sortSlider->blockSignals(false);

    m_labelLower->setText("0");
    m_labelUpper->setText(QString::number(newCount - 1));
    m_labelSort->setText(QString("%1/%2").arg(newSort).arg(maxSort));

    if (m_showingGrid)
    {
        paintGrid();
    }
    else
    {
        displayCurrent();
    }
    restartPlayTimer();
    updateTitle();
}


void VideoWidget::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Space)
        togglePause();
    else
        QMainWindow::keyPressEvent(event);
}

// Werkzeuge der Videoansicht: R radiert, W stellt wieder her (im Modus jeweils
// Umschalten), A wählt das Seitenverhältnis. H entfernt den Hintergrund
// (bzw. bricht ab) und gilt auch in der Grid-Ansicht.
bool VideoWidget::handleToolKey(const QKeyEvent *ke)
{
    if (ke->modifiers() & ~Qt::KeypadModifier) return false;
    const int key = ke->key();
    if (key == Qt::Key_H)
    {
        if (!ke->isAutoRepeat()) toggleBgRemoval();
        return true;
    }
    if (key == Qt::Key_B || key == Qt::Key_E)
    {
        if (!ke->isAutoRepeat()) setRangeBoundToCurrent(key == Qt::Key_B);
        return true;
    }
    if (key != Qt::Key_R && key != Qt::Key_W && key != Qt::Key_A) return false;
    if (!ke->isAutoRepeat()) triggerTool(key);
    return true;
}

// Gemeinsam für Tasten und Menü "Bearbeiten"; nur in der Videoansicht
void VideoWidget::triggerTool(int key, bool centerCursor)
{
    if (m_showingGrid || m_fillingMap || m_bigMap.isEmpty()) return;

    if (key == Qt::Key_A) m_label->openRatioDialog();
    else m_label->startEraseMode(key == Qt::Key_R ? Label::EraseTool::Erase
                                                  : Label::EraseTool::Restore,
                                 centerCursor);
}

// Pfeiltasten bewegen in der Pause die aktuelle Bildposition. Sie werden hier
// abgefangen, bevor ein Schieberegler mit Fokus sie verarbeiten kann.
bool VideoWidget::handleNavigationKey(int key)
{
    if (key != Qt::Key_Left && key != Qt::Key_Right
        && key != Qt::Key_Up && key != Qt::Key_Down)
    {
        return false;
    }
    if (!m_paused || m_fillingMap || m_bigMap.isEmpty()) return true;

    int next = -1;
    switch (key)
    {
    case Qt::Key_Right: next = nextActiveKey(m_playIndex, +1); break;
    case Qt::Key_Left:  next = nextActiveKey(m_playIndex, -1); break;
    case Qt::Key_Up:    if (m_showingGrid) next = rowTargetKey(-1); break;
    case Qt::Key_Down:  if (m_showingGrid) next = rowTargetKey(+1); break;
    }
    if (next >= 0 && next != m_playIndex)
    {
        m_playIndex = next;
        displayCurrent();
    }
    return true;
}

// Nächster ausgewählter Frame in Richtung dir (±1), in der Reihenfolge des
// Bereichs und mit Umlauf am Ende. Liegt "from" außerhalb des Bereichs, geht es
// am Anfang bzw. am Ende los. -1 = kein Frame ausgewählt.
int VideoWidget::nextActiveKey(int from, int dir) const
{
    const QList<int> keys = rangeKeys();
    const int n = keys.size();
    if (n == 0) return -1;

    int pos = keys.indexOf(from);
    if (pos < 0) pos = dir > 0 ? n - 1 : 0;
    for (int i = 1; i <= n; ++i)
    {
        const int k = keys[((pos + dir * i) % n + n) % n];
        if (frameEnabled(k)) return k;
    }
    return -1;
}

// Gleiche Spalte eine Zeile höher (dir = -1) bzw. tiefer (+1). Am Rand geht es
// im anderen Panel weiter, ohne VideoAnhang mit Umlauf im selben. Ist dieser
// Frame abgewählt, geht es von dort aus zum vorigen (hoch) bzw. nächsten
// (runter) ausgewählten Frame weiter.
int VideoWidget::rowTargetKey(int dir) const
{
    const GridPanel *panel = isAttachKey(m_playIndex) ? &m_attachPanel : &m_mainPanel;
    const int pos = panel->keys.indexOf(m_playIndex);
    if (pos < 0) return nextActiveKey(m_playIndex, dir);

    int target = pos + dir * panel->dims.cols;
    if (target < 0 || target >= panel->keys.size())
    {
        const int col = pos % panel->dims.cols;
        if (panel == &m_attachPanel)              panel = &m_mainPanel;
        else if (!m_attachPanel.keys.isEmpty())   panel = &m_attachPanel;
        const int last = panel->keys.size() - 1;
        if (last < 0) return nextActiveKey(m_playIndex, dir);
        // runter: erste Zeile, hoch: letzte belegte Zeile derselben Spalte
        const int cols = panel->dims.cols;
        target = qMin(col, qMin(cols - 1, last));
        if (dir < 0) target += ((last - target) / cols) * cols;
    }
    const int key = panel->keys[target];
    return frameEnabled(key) ? key : nextActiveKey(key, dir);
}

void VideoWidget::startPlayback()
{
    m_playIndex = nextActiveKey(-1, +1);
    if (m_playIndex < 0) m_playIndex = m_rangeSlider->lowerValue();
    displayCurrent();
    restartPlayTimer();
    updateTitle();
}

// In der Pause zeigt ein verschobener bzw. angeklickter Griff des Bereichsreglers
// sein Bild als Vorschau – im Video statt des aktuellen Bildes, im Grid rechts in
// der Vorschau. Bildposition und Rahmen bleiben dabei unverändert.
void VideoWidget::showSliderPreview(int index)
{
    if (!m_paused || m_fillingMap || index < 0 || index >= m_bigMap.size()) return;
    m_sliderPreview = index;
    if (m_showingGrid)
    {
        updatePreview(index);
        return;
    }
    m_label->setImage(preparedFrame(index), index, m_bigMap.size(), m_delay);
    m_label->update();
}

// Jede andere Aktion holt das aktuelle Bild zurück
void VideoWidget::endSliderPreview()
{
    if (m_sliderPreview >= 0) displayCurrent();
}

// Liegt die Bildposition nach einer Änderung von Bereich oder Schrittweite nicht
// mehr im Bereich, springt sie auf den ersten ausgewählten Frame.
void VideoWidget::keepPlayIndexInRange()
{
    if (rangeKeys().contains(m_playIndex)) return;
    const int next = nextActiveKey(m_playIndex, +1);
    if (next >= 0)                     m_playIndex = next;
    else if (isAttachKey(m_playIndex)) m_playIndex = m_rangeSlider->lowerValue();
}

// Aktuellen Frame anzeigen: im Video das Bild, im Grid Vorschau und Rahmen
void VideoWidget::displayCurrent()
{
    m_sliderPreview = -1;
    if (m_bigMap.isEmpty()) return;
    if (m_showingGrid)
    {
        updatePreview(m_playIndex);
        drawGridMarker(m_mainPanel);
        drawGridMarker(m_attachPanel);
        return;
    }
    if (isAttachKey(m_playIndex))
    {
        // Der Regler gehört zum Hauptvideo und bleibt solange stehen
        m_label->setImage(preparedFrame(m_playIndex), m_playIndex, m_bigMap.size(), m_delay);
        m_label->update();
        return;
    }
    // Label und Slider kennen nur die Quellframes (PingPong-Kopien → Original)
    const int src = sourceIndex(m_playIndex);
    if (src < 0 || src >= m_bigMap.size()) return;
    m_label->setImage(preparedFrame(m_playIndex), src, m_bigMap.size(), m_delay);
    m_label->update();
    m_rangeSlider->setValue(src);   // blauen Balken mitlaufen lassen
}

void VideoWidget::playTick()
{
    // Nur die ausgewählten Frames abspielen – so wie sie auch exportiert werden.
    // Liegt die Position außerhalb des Bereichs, geht es am Anfang weiter.
    const int next = nextActiveKey(m_playIndex, +1);
    if (next < 0) return;
    m_playIndex = next;
    displayCurrent();
}

// ─── Grid composing ─────────────────────────────────────────────────────────

QList<int> VideoWidget::mainKeys() const
{
    const auto sliders = getSliderValues();
    const int step = qMax(1, sliders.step);
    QList<int> keys;
    for (int i = sliders.first; i <= sliders.last; i += step)
    {
        if (i >= 0 && i < m_bigMap.size()) keys << i;
    }
    if (m_pingPong)
    {
        // Gleiche Auswahl und Schrittweite, rückwärts als PingPong-Kopien
        const int n = m_bigMap.size();
        for (qsizetype k = keys.size() - 1; k >= 0; --k)
        {
            keys << keys[k] + n;
        }
    }
    return keys;
}

QList<int> VideoWidget::attachKeys() const
{
    return m_videoAttach ? m_attachOrder : QList<int>();
}

QList<int> VideoWidget::rangeKeys() const
{
    return mainKeys() + attachKeys();
}

QList<int> VideoWidget::selectedKeys() const
{
    QList<int> keys = rangeKeys();
    keys.removeIf([this](int i) { return !frameEnabled(i); });
    return keys;
}

bool VideoWidget::frameEnabled(int index) const
{
    if (isAttachKey(index))
    {
        const auto it = m_attachItems.constFind(index);
        return it == m_attachItems.constEnd() || it->enabled;
    }
    const int n = m_bigMap.size();
    if (index >= n)
    {
        const int src = index - n;
        return src >= m_pingEnabled.size() || m_pingEnabled[src];
    }
    return index < 0 || index >= m_frameEnabled.size() || m_frameEnabled[index];
}

int VideoWidget::sourceIndex(int key) const
{
    if (isAttachKey(key)) return -1;
    const int n = m_bigMap.size();
    return key >= n ? key - n : key;
}

void VideoWidget::setPingPong(bool on)
{
    m_pingPong = on;
    // Erstmalige Aktivierung für dieses Video: alle Kopien ausgewählt,
    // unabhängig vom Zustand der Originale. Später bleibt die Auswahl erhalten.
    if (on && m_pingEnabled.size() != m_bigMap.size())
        m_pingEnabled.fill(true, m_bigMap.size());
    logMessage(on ? "PingPong-Modus an" : "PingPong-Modus aus");
    if (m_bigMap.isEmpty()) return;
    if (m_showingGrid) paintGrid();
    else               updateTitle();
}

void VideoWidget::setVideoAttach(bool on)
{
    m_videoAttach = on;
    m_attachLabel->setVisible(on);
    m_trashLabel->setVisible(on);
    logMessage(on ? "VideoAnhang an" : "VideoAnhang aus");
    refreshAttachment();
}

void VideoWidget::stopAttachExtractor()
{
    if (!m_attachExtractor) return;
    m_attachExtractor->cancel();
    m_attachExtractor->deleteLater();
    m_attachExtractor = nullptr;
}

// Nach jeder Änderung am unteren Panel
void VideoWidget::refreshAttachment()
{
    if (m_bigMap.isEmpty()) return;
    keepPlayIndexInRange();
    if (m_showingGrid)
    {
        paintGrid();
        return;
    }
    displayCurrent();
    updateTitle();
}

void VideoWidget::loadAttachment(const QString &path)
{
    stopAttachExtractor();
    m_attachExtractor = new FrameExtractor("ffmpeg", this);
    connect(m_attachExtractor, &FrameExtractor::finished, this,
            [this](const QVector<QPixmap> &frames, int)
            {
                stopAttachExtractor();
                m_attachItems.clear();
                m_attachOrder.clear();
                m_attachScaled.clear();
                QList<AttachItem> items;
                for (const QPixmap &frame : frames) items << AttachItem{frame, frame};
                logMessage(QString("VideoAnhang geladen: %1 Frames").arg(frames.size()));
                insertAttachItems(0, items);
            });
    connect(m_attachExtractor, &FrameExtractor::error, this, [this](const QString &msg)
            {
                stopAttachExtractor();
                refreshAttachment();
                logMessage("VideoAnhang nicht geladen: " + msg);
                QMessageBox::warning(this, "VideoAnhang", msg);
            });
    refreshAttachment();   // "wird geladen"
    m_attachExtractor->extract(path);
}

void VideoWidget::insertAttachItems(int pos, const QList<AttachItem> &items)
{
    pos = qBound(0, pos, int(m_attachOrder.size()));
    for (const AttachItem &item : items)
    {
        const int key = m_nextAttachKey++;
        m_attachItems.insert(key, item);
        m_attachOrder.insert(pos++, key);
    }
    refreshAttachment();
}

// pos zählt in der bisherigen Reihenfolge
void VideoWidget::moveAttachItem(int key, int pos)
{
    const int from = m_attachOrder.indexOf(key);
    if (from < 0) return;
    if (pos > from) --pos;
    m_attachOrder.move(from, qBound(0, pos, int(m_attachOrder.size()) - 1));
    refreshAttachment();
}

void VideoWidget::moveToTrash(int key)
{
    if (!m_attachItems.contains(key)) return;
    if (m_playIndex == key)
    {
        const int next = nextActiveKey(key, +1);
        if (next >= 0) m_playIndex = next;
    }
    m_trash = m_attachItems.take(key);
    m_attachOrder.removeOne(key);
    m_attachScaled.remove(key);
    drawTrash();
    refreshAttachment();
}

QPixmap VideoWidget::fitToMain(const QPixmap &src) const
{
    const QSize target = preparedFrameSize(0);
    if (src.isNull() || target.isEmpty() || src.size() == target) return src;

    QImage img = src.toImage();
    const QSize fitted = src.size().scaled(target, Qt::KeepAspectRatio).expandedTo(QSize(1, 1));
    // Rundungsreste sollen keinen Rand von einem Pixel ergeben
    const bool sameRatio = target.width()  - fitted.width()  <= 1
                        && target.height() - fitted.height() <= 1;
    const bool transparentFill = m_label->padFill() == Label::PadFill::Transparent
        || (m_label->padFill() == Label::PadFill::Auto && hasTransparency(img));
    img = img.scaled(sameRatio ? target : fitted, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (!sameRatio) img = padCentered(img, target, transparentFill);
    return QPixmap::fromImage(img);
}

QPixmap VideoWidget::attachFrame(int key) const
{
    const auto item = m_attachItems.constFind(key);
    if (item == m_attachItems.constEnd()) return QPixmap();

    const QSize target = preparedFrameSize(0);
    if (m_attachScaledSize != target || m_attachScaledFill != m_label->padFill())
    {
        m_attachScaled.clear();
        m_attachScaledSize = target;
        m_attachScaledFill = m_label->padFill();
    }
    const auto it = m_attachScaled.constFind(key);
    if (it != m_attachScaled.constEnd()) return *it;
    return *m_attachScaled.insert(key, fitToMain(item->image));
}

QSize VideoWidget::gridCellSize(const QList<int> &keys, const GridDims &g) const
{
    // Einzelbild: kein quadratisches Sheet erzwingen – die längere Seite bekommt
    // die volle Auflösung, die kürzere wird proportional gekürzt.
    if (keys.size() == 1)
    {
        const QSize src = preparedFrameSize(keys.first());
        if (!src.isEmpty())
        {
            const QSize fit = src.scaled(m_resolution, m_resolution, Qt::KeepAspectRatio);
            return QSize(qMax(1, fit.width()), qMax(1, fit.height()));
        }
    }
    return QSize(m_resolution / g.cols, m_resolution / g.rows);
}

QPixmap VideoWidget::composeGrid(const QList<int> &keys, const GridDims &g,
                                 const QSize &cellSize, bool dimDisabled,
                                 QList<QPixmap> *prepared) const
{
    const int cellW = cellSize.width();
    const int cellH = cellSize.height();

    QPixmap result(g.cols*cellW, g.rows*cellH); // so groß wie nötig, damit alle Frames reinpassen
    result.fill(Qt::transparent);
    QPainter p(&result);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);

    for (int i = 0; i < keys.size(); ++i)
    {
        const int key = keys[i];

        // Zuschnitt und Seitenverhältnis anwenden
        const QPixmap src = preparedFrame(key);
        if (prepared) *prepared << src;

        const int row = i / g.cols;
        const int col = i % g.cols;
        const QRect cell(col * cellW, row * cellH, cellW, cellH);
        p.drawPixmap(cell, src.scaled(cell.size(),
                                      Qt::IgnoreAspectRatio,
                                      Qt::SmoothTransformation));
        if (dimDisabled && !frameEnabled(key))
        {
            // Abgewählter Frame: deutlich abgedunkelt, bleibt aber erkennbar
            p.fillRect(cell, QColor(0, 0, 0, 180));
        }
    }
    return result;
}

void VideoWidget::paintGrid()
{
    if (m_bigMap.isEmpty()) return;

    // Angezeigt werden alle Frames des Bereichs, damit sich abgewählte Frames
    // per Strg+Klick wieder aufnehmen lassen
    m_mainPanel.keys   = mainKeys();
    m_mainPanel.dims   = findOptimalGrid(m_mainPanel.keys.size());
    m_attachPanel.keys = attachKeys();
    // Unten möglichst dasselbe Spaltenraster wie oben, damit die Bilder gleich
    // groß sind; ein viel längerer Anhang bekommt mehr Spalten
    const int attached = m_attachPanel.keys.size();
    const int cols     = qMax(m_mainPanel.dims.cols, findOptimalGrid(attached).cols);
    m_attachPanel.dims = {cols, qMax(1, (attached + cols - 1) / cols)};

    m_previewFrames.clear();
    const auto compose = [this](GridPanel &panel, const QSize &cell)
    {
        // Aufbereitete Frames für die Vorschau merken
        QList<QPixmap> prepared;
        panel.pixmap = composeGrid(panel.keys, panel.dims, cell, true, &prepared);
        for (int i = 0; i < panel.keys.size(); ++i)
        {
            m_previewFrames.insert(panel.keys[i], prepared[i]);
        }
    };
    const QSize cell = gridCellSize(m_mainPanel.keys, m_mainPanel.dims);
    compose(m_mainPanel, cell);
    if (attached > 0)
    {
        const int width = qMax(1, m_resolution / cols);
        compose(m_attachPanel, QSize(width, qMax(1, width * cell.height() / cell.width())));
    }
    else
    {
        m_attachPanel.pixmap = QPixmap();
    }
    const QList<int> sel = selectedKeys();
    m_grid     = findOptimalGrid(sel.size());
    m_cellSize = gridCellSize(sel, m_grid);

    const double cellAspect = static_cast<double>(m_grid.rows) / m_grid.cols;
    setWindowTitle(
        QString("Frame Grabber  —  %1×%2  |  %3 von %4 frames  |  Stretch %5×  |  Verschnitt %6")
            .arg(m_grid.cols).arg(m_grid.rows).arg(sel.size()).arg(m_mainPanel.keys.size() + attached)
            .arg(QString::number(cellAspect, 'f', 2))
            .arg(m_grid.cols * m_grid.rows - sel.size()));

    // Höhe nach Zeilen aufteilen, unten ist mindestens eine Zeile reserviert
    m_gridColumn->setStretch(0, m_mainPanel.dims.rows);
    m_gridColumn->setStretch(1, m_attachPanel.dims.rows);

    m_sliderPreview = -1;
    fitGridPixmap(m_mainPanel);
    fitGridPixmap(m_attachPanel);
    if (m_videoAttach) drawTrash();   // Maße des Hauptvideos können sich geändert haben
    updatePreview(m_playIndex);
}

const VideoWidget::GridPanel *VideoWidget::gridPanel(const QObject *label) const
{
    if (label == m_gridLabel)   return &m_mainPanel;
    if (label == m_attachLabel) return &m_attachPanel;
    return nullptr;
}

// Grid in das Label einpassen und seine Lage für die Klick-Auswertung merken
void VideoWidget::fitGridPixmap(GridPanel &panel)
{
    if (panel.pixmap.isNull())
    {
        panel.scaled   = QPixmap();
        panel.drawRect = QRect();
        if (&panel == &m_attachPanel) drawAttachPlaceholder();
        return;
    }

    panel.scaled = panel.pixmap.scaled(
        panel.label->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);

    // QLabel zentriert die Pixmap (AlignCenter)
    const int x0 = (panel.label->width()  - panel.scaled.width())  / 2;
    const int y0 = (panel.label->height() - panel.scaled.height()) / 2;
    panel.drawRect = QRect(QPoint(x0, y0), panel.scaled.size());
    drawGridMarker(panel);
}

namespace
{
const QColor kDropColor(61, 174, 233);   // Einfügestelle und Ziel beim Ziehen
}

void VideoWidget::drawTrash()
{
    const QSize size = m_trashLabel->size();
    const qreal dpr  = m_trashLabel->devicePixelRatioF();
    QPixmap pixmap(size * dpr);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);

    // Leer: großer Papierkorb. Sonst das Bild und daneben ein kleiner Papierkorb
    constexpr int kMargin = 10;
    const QRect area = QRect(QPoint(), size).adjusted(kMargin, kMargin, -kMargin, -kMargin);
    QRectF bin(0, 0, 56, 72);
    bin.moveCenter(area.center());
    if (!m_trash.image.isNull())
    {
        bin = QRectF(area.right() - 28, area.bottom() - 36, 28, 36);
        const QPixmap image = fitToMain(m_trash.image);
        QRect frame(QPoint(), image.size().scaled(area.size() - QSize(36, 0), Qt::KeepAspectRatio));
        frame.moveCenter(QPoint(area.left() + (area.width() - 36) / 2, area.center().y()));
        p.drawPixmap(frame, image);
    }

    const auto at = [&bin](qreal x, qreal y)
    {
        return QPointF(bin.left() + x * bin.width(), bin.top() + y * bin.height());
    };
    p.setPen(QPen(m_trashHover ? kDropColor : QColor(0xb0, 0xb0, 0xb0), bin.width() / 14,
                  Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPolyline(QPolygonF({at(0.12, 0.2), at(0.2, 1), at(0.8, 1), at(0.88, 0.2)}));
    p.drawLine(at(0, 0.2), at(1, 0.2));
    p.drawPolyline(QPolygonF({at(0.35, 0.2), at(0.35, 0.05), at(0.65, 0.05), at(0.65, 0.2)}));
    p.drawLine(at(0.38, 0.38), at(0.41, 0.82));
    p.drawLine(at(0.62, 0.38), at(0.59, 0.82));
    p.end();
    m_trashLabel->setPixmap(pixmap);
}

// Einfügestelle zur Mausposition merken und anzeigen; Rückgabe: Index
int VideoWidget::updateDropMark(const QPoint &pos)
{
    const GridPanel &panel = m_attachPanel;
    const int n = panel.keys.size();
    int  cell  = 0;
    bool after = false;
    if (n > 0 && !panel.drawRect.isEmpty())
    {
        const QRect &r = panel.drawRect;
        const int half = qBound(0, pos.x() - r.left(), r.width() - 1)
                         * panel.dims.cols * 2 / r.width();
        const int row  = qBound(0, pos.y() - r.top(), r.height() - 1)
                         * panel.dims.rows / r.height();
        cell  = row * panel.dims.cols + half / 2;
        after = half % 2;
        if (cell >= n)   // leere Zellen am Ende
        {
            cell  = n - 1;
            after = true;
        }
    }
    if (cell != m_dropCell || after != m_dropAfter)
    {
        m_dropCell  = cell;
        m_dropAfter = after;
        fitGridPixmap(m_attachPanel);
    }
    return cell + (after ? 1 : 0);
}

void VideoWidget::clearDropMark()
{
    if (m_dropCell >= 0)
    {
        m_dropCell = -1;
        fitGridPixmap(m_attachPanel);
    }
    if (m_trashHover)
    {
        m_trashHover = false;
        drawTrash();
    }
}

void VideoWidget::drawAttachPlaceholder()
{
    if (!m_videoAttach || m_bigMap.isEmpty() || !m_attachOrder.isEmpty()) return;

    // Gleiches Seitenverhältnis wie die Einzelbilder darüber
    constexpr int kMargin = 8;
    const QSize panel = m_attachLabel->size();
    const QSize cell  = preparedFrameSize(getSliderValues().first)
                           .scaled(panel - QSize(2 * kMargin, 2 * kMargin), Qt::KeepAspectRatio);
    if (cell.isEmpty()) return;

    const qreal dpr = m_attachLabel->devicePixelRatioF();
    QPixmap pixmap(panel * dpr);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    QRect frame(QPoint(), cell);
    frame.moveCenter(QRect(QPoint(), panel).center());
    p.setPen(QPen(m_dropCell >= 0 ? kDropColor : QColor(0x88, 0x88, 0x88), 2, Qt::DashLine));
    p.drawRect(frame);
    p.setPen(QColor(0xb0, 0xb0, 0xb0));
    p.drawText(frame.adjusted(4, 4, -4, -4), Qt::AlignCenter | Qt::TextWordWrap,
               m_attachExtractor ? "Video wird geladen …" : "Video, GIF oder Bilder hierher ziehen");
    m_attachLabel->setPixmap(pixmap);
}

// Aktuellen Frame im Grid farbig umrahmen. Der Rahmen kommt erst auf die
// skalierte Pixmap, damit er unabhängig von der Größe gleich dick ist.
void VideoWidget::drawGridMarker(const GridPanel &panel)
{
    if (panel.scaled.isNull()) return;

    QPixmap marked = panel.scaled;
    const int shown = panel.keys.indexOf(m_playIndex);
    if (shown >= 0)
    {
        const int col = shown % panel.dims.cols;
        const int row = shown / panel.dims.cols;
        const int x1  = col       * marked.width()  / panel.dims.cols;
        const int x2  = (col + 1) * marked.width()  / panel.dims.cols;
        const int y1  = row       * marked.height() / panel.dims.rows;
        const int y2  = (row + 1) * marked.height() / panel.dims.rows;
        constexpr int kPen = 3;
        QPainter p(&marked);
        p.setPen(QPen(QColor(255, 160, 0), kPen, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
        p.drawRect(QRect(x1, y1, x2 - x1, y2 - y1)
                       .adjusted(kPen / 2, kPen / 2, -(kPen + 1) / 2, -(kPen + 1) / 2));
    }
    if (&panel == &m_attachPanel)
    {
        QPainter p(&marked);
        if (m_dropCell >= 0)
        {
            // Balken an der Einfügestelle
            constexpr int kBar = 6;
            const int col = m_dropCell % panel.dims.cols + (m_dropAfter ? 1 : 0);
            const int row = m_dropCell / panel.dims.cols;
            const int x   = qBound(0, col * marked.width() / panel.dims.cols - kBar / 2,
                                   marked.width() - kBar);
            const int y1  = row       * marked.height() / panel.dims.rows;
            const int y2  = (row + 1) * marked.height() / panel.dims.rows;
            p.fillRect(QRect(x, y1, kBar, y2 - y1), kDropColor);
        }
        if (m_attachExtractor)
        {
            p.fillRect(marked.rect(), QColor(0, 0, 0, 170));
            p.setPen(Qt::white);
            p.drawText(marked.rect(), Qt::AlignCenter, "Video wird geladen …");
        }
    }
    panel.label->setPixmap(marked);
}

// Vorschau eines Frames in der Zellgröße des Export-Sheets
void VideoWidget::updatePreview(int key)
{
    if (m_cellSize.isEmpty() || selectedKeys().isEmpty())
    {
        m_previewLabel->clear();
        return;
    }
    const auto it = m_previewFrames.constFind(key);
    const QPixmap frame = it != m_previewFrames.constEnd() ? *it : preparedFrame(key);
    if (frame.isNull())
    {
        m_previewLabel->clear();
        return;
    }

    // Scale to actual sprite-sheet cell size (= real quality in SL texture)
    const QPixmap cellSized = frame.scaled(
        m_cellSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

    // Upscale without smoothing → pixelation visible = honest quality preview
    m_previewLabel->setPixmap(cellSized.scaled(
        m_previewLabel->size(), Qt::KeepAspectRatio, Qt::FastTransformation));
}

int VideoWidget::gridKeyAt(const GridPanel &panel, const QPoint &pos)
{
    if (!panel.drawRect.contains(pos) || panel.keys.isEmpty()) return -1;

    const QPoint rel = pos - panel.drawRect.topLeft();
    const int col = rel.x() * panel.dims.cols / panel.drawRect.width();
    const int row = rel.y() * panel.dims.rows / panel.drawRect.height();
    const int i   = row * panel.dims.cols + col;
    return (i >= 0 && i < panel.keys.size()) ? panel.keys[i] : -1;   // leere Zellen am Ende
}

void VideoWidget::setFrameEnabled(int index, bool on)
{
    if (isAttachKey(index))
    {
        const auto it = m_attachItems.find(index);
        if (it == m_attachItems.end() || it->enabled == on) return;
        it->enabled = on;
    }
    else
    {
        const int n = m_bigMap.size();
        QVector<bool> &flags = index >= n ? m_pingEnabled : m_frameEnabled;
        const int i = index >= n ? index - n : index;
        if (i < 0 || i >= flags.size() || flags[i] == on) return;
        flags[i] = on;
    }
    // Grid, Vorschau und Wiedergabe greifen sofort auf die neue Auswahl zu
    if (m_showingGrid) paintGrid();
    else               updateTitle();
}

// ─── Slider slots ───────────────────────────────────────────────────────────

// Bereich oder Schrittweite geändert: die Wiedergabe bzw. Pause bleibt wie sie
// ist, nur eine nicht mehr gültige Bildposition rückt in den Bereich
void VideoWidget::onRangeChanged()
{
    if (m_fillingMap || m_bigMap.isEmpty()) return;
    keepPlayIndexInRange();
    if (m_showingGrid) paintGrid();
    else               displayCurrent();
}

// Pausiert: das angezeigte Bild wird erstes (B) bzw. letztes (E) ausgewähltes
// Frame. Liegt es jenseits des anderen Endes, rückt dieses mit.
void VideoWidget::setRangeBoundToCurrent(bool lower)
{
    if (!m_paused || m_fillingMap || m_bigMap.isEmpty()) return;
    const int src = sourceIndex(m_playIndex);
    if (src < 0 || src >= m_bigMap.size()) return;

    if (lower)
    {
        if (src > m_rangeSlider->upperValue()) m_rangeSlider->setUpperValue(src);
        m_rangeSlider->setLowerValue(src);
    }
    else
    {
        if (src < m_rangeSlider->lowerValue()) m_rangeSlider->setLowerValue(src);
        m_rangeSlider->setUpperValue(src);
    }
    endSliderPreview();
    logMessage(QString("%1 auf Frame %2 gesetzt").arg(lower ? "Anfang" : "Ende").arg(src));
}

void VideoWidget::lowerValueChanged(int value)
{
    m_labelLower->setText(QString::number(value));
    if (value > m_rangeSlider->upperValue())
    {
        m_rangeSlider->setLowerValue(m_rangeSlider->upperValue());
        return;
    }
    m_lastHandle = LowerHandle;
    onRangeChanged();
    showSliderPreview(value);
    updateTitle();
}

void VideoWidget::upperValueChanged(int value)
{
    m_labelUpper->setText(QString::number(value));
    if (value < m_rangeSlider->lowerValue())
    {
        m_rangeSlider->setUpperValue(m_rangeSlider->lowerValue());
        return;
    }
    m_lastHandle = UpperHandle;
    onRangeChanged();
    showSliderPreview(value);
    updateTitle();
}

void VideoWidget::sortValueChanged(int value)
{
    const int maxSort = qMax(1, (m_rangeSlider->upperValue()
                                 - m_rangeSlider->lowerValue() + 1) / 2);
    m_labelSort->setText(QString("%1/%2").arg(value).arg(maxSort));
    onRangeChanged();
    if (m_playTimer.isActive()) restartPlayTimer();
    updateTitle();
}

void VideoWidget::speedValueChanged(int value)
{
    m_delay = value;
    m_labelSpeed->setText(QString("%1 ms").arg(value));
    endSliderPreview();
    if (m_playTimer.isActive()) restartPlayTimer();
    updateTitle();
}

// ─── Drag & Drop ────────────────────────────────────────────────────────────

void VideoWidget::dragEnterEvent(QDragEnterEvent *event)
{
    // Eigene Frames nicht wieder annehmen, sonst ersetzen sie das geladene Video.
    // Was unteres Panel und Papierkorb ablehnen, reicht Qt hierher weiter – auch
    // das nicht.
    const auto over = [this, event](const QLabel *label)
    {
        return label->isVisible()
               && label->rect().contains(label->mapFrom(this, event->position().toPoint()));
    };
    if (event->source() || over(m_attachLabel) || over(m_trashLabel))
    {
        event->ignore();
        return;
    }
    if (event->mimeData()->hasUrls())
        event->acceptProposedAction();
}

void VideoWidget::dropEvent(QDropEvent *event)
{
    doDropEvent(droppedPath(*event->mimeData()));
}

// Unteres Panel: Videos ersetzen den Inhalt, Bilder und Frames aus dem oberen
// Panel oder dem Papierkorb kommen an der Mausposition dazu, eigene Frames
// werden verschoben. Der Papierkorb nimmt nur Frames des unteren Panels.
bool VideoWidget::handleAttachDrop(QObject *obj, QEvent *event)
{
    switch (event->type())
    {
    case QEvent::DragEnter:
    case QEvent::DragMove:
    {
        auto *drag = static_cast<QDropEvent *>(event);
        const QMimeData *mime = drag->mimeData();
        const bool trash = obj == m_trashLabel;
        const bool ok = !m_bigMap.isEmpty()
            && (trash            ? isAttachKey(m_dragKey)
                : drag->source() ? m_dragKey >= 0
                                 : mime->hasUrls() || mime->hasImage());
        if (!ok)
        {
            drag->ignore();
            return true;
        }
        drag->acceptProposedAction();
        if (!trash)
        {
            updateDropMark(drag->position().toPoint());
        }
        else if (!m_trashHover)
        {
            m_trashHover = true;
            drawTrash();
        }
        return true;
    }
    case QEvent::DragLeave:
        clearDropMark();
        return true;
    case QEvent::Drop:
    {
        auto *drop = static_cast<QDropEvent *>(event);
        drop->acceptProposedAction();
        if (obj == m_trashLabel) moveToTrash(m_dragKey);
        else                     dropOnAttach(drop);
        clearDropMark();
        return true;
    }
    default:
        return false;
    }
}

void VideoWidget::dropOnAttach(const QDropEvent *event)
{
    const int pos = updateDropMark(event->position().toPoint());
    if (event->source())
    {
        if (isAttachKey(m_dragKey))
        {
            moveAttachItem(m_dragKey, pos);
        }
        else if (m_dragKey == kTrashKey)
        {
            insertAttachItems(pos, {m_trash});
        }
        else
        {
            // Eigenständige Kopie im aktuellen Zustand, mit Zuschnitt
            const QPixmap frame = preparedFrame(m_dragKey);
            insertAttachItems(pos, {AttachItem{frame, frame}});
        }
        return;
    }

    const QMimeData &mime = *event->mimeData();
    QStringList images;
    QList<AttachItem> items;
    if (mime.hasUrls() && mime.urls().first().isLocalFile())
    {
        const QString first = mime.urls().first().toLocalFile();
        if (!isImageFile(first))
        {
            loadAttachment(first);
            return;
        }
        for (const QUrl &url : mime.urls())
        {
            if (isImageFile(url.toLocalFile())) images << url.toLocalFile();
        }
    }
    else
    {
        const QString path = mime.hasUrls() ? droppedPath(mime).split(",").first() : QString();
        if (!path.isEmpty() && !isImageFile(path))
        {
            loadAttachment(path);
            return;
        }
        if (!path.isEmpty())
        {
            images << path;
        }
        else if (const QPixmap px = QPixmap::fromImage(qvariant_cast<QImage>(mime.imageData()));
                 !px.isNull())
        {
            items << AttachItem{px, px};
        }
    }
    for (const QString &path : std::as_const(images))
    {
        const QPixmap px = loadImage(path);
        if (px.isNull()) logMessage("VideoAnhang: Bild nicht lesbar: " + path);
        else             items << AttachItem{px, px};
    }
    if (items.isEmpty()) logMessage("VideoAnhang: kein Video oder Bild gefunden");
    else                 insertAttachItems(pos, items);
}

QPixmap VideoWidget::loadImage(const QString &path)
{
    QPixmap px;
    if (!path.startsWith("http", Qt::CaseInsensitive))
    {
        px.load(path);
        return px;
    }
    QNetworkAccessManager nam;
    QNetworkReply *reply = nam.get(QNetworkRequest(QUrl(path)));
    QEventLoop loop;
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    if (reply->error() == QNetworkReply::NoError)
    {
        px.loadFromData(reply->readAll());
    }
    reply->deleteLater();
    return px;
}

bool VideoWidget::isImageFile(const QString &path)
{
    static const QStringList imageExts = {"png","jpg","jpeg","bmp","tif","tiff","webp"};
    return imageExts.contains(QFileInfo(path).suffix().toLower());
}

QString VideoWidget::droppedPath(const QMimeData &m)
{
    QString lastWebsite;
    QUrl url;
    if(m.hasHtml())
    {
        qDebug() <<  m.html();
    }
    if(m.hasUrls())
    {
        url = m.urls().first();
        if(url.isLocalFile())
        {
            return url.toLocalFile();
        }
        lastWebsite = url.toString(QUrl::RemoveQuery | QUrl::RemoveFragment);
        // QRegularExpression re(R"(\.(mp4|gif|webm|png|jpg|jpeg|bmp|tif|tiff|webp)$)",
        //                       QRegularExpression::CaseInsensitiveOption);
        // if(re.match(lastWebsite).hasMatch())
        // {
        //     doDropEvent(url.toString());
        //     return;
        // }
    }
    if(m.hasHtml())
    {
        const QString html = m.html();
        QRegularExpression re(R"(https://[^\s"'<>]+\.(?:mp4|gif|webm))",
                              QRegularExpression::CaseInsensitiveOption);
        auto match = re.match(html);
        if(not match.hasMatch())
        {   // zweiter versuch mit Bildern, falls kein Video gefunden wurde
            QRegularExpression re(R"(https://[^\s"'<>]+\.(?:png|jpg|jpeg|bmp|tif|tiff|webp))",
                                  QRegularExpression::CaseInsensitiveOption);
            match = re.match(html);
        }
        if(match.hasMatch())
        {
            if(lastWebsite.isEmpty())
            {
                return match.captured(0);
            } else
            {
                return match.captured(0)+","+lastWebsite;
            }
        } else
        {
            // kein Link in HTML gefunden, versuchen, den html direkt von der url zu lesen
        }
    }
    // website von lastWebsite lesen
    QNetworkAccessManager nam;
    QNetworkRequest request(url);
    QNetworkReply *reply = nam.get(request);
    QEventLoop loop;
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    if (reply->error() == QNetworkReply::NoError)
    {
        const QByteArray data = reply->readAll();
        const QString html=QString::fromUtf8(data);
        QRegularExpression re(R"(https://[^\s"'<>]+\.(?:mp4|gif|webm))",
                              QRegularExpression::CaseInsensitiveOption);
        auto match = re.match(html);
        if(not match.hasMatch())
        {   // zweiter versuch mit Bildern, falls kein Video gefunden wurde
            QRegularExpression re(R"(https://[^\s"'<>]+\.(?:png|jpg|jpeg|bmp|tif|tiff|webp))",
                                  QRegularExpression::CaseInsensitiveOption);
            match = re.match(html);
        }
        if(match.hasMatch())
        {
            if(lastWebsite.isEmpty())
            {
                return match.captured(0);
            } else
            {
                return match.captured(0)+","+lastWebsite;
            }
        }
    }
    return QString();
}

void VideoWidget::doDropEvent(const QString &pathAndUrl)
{
    if (pathAndUrl.isEmpty()) return;
    setLoadingFile(pathAndUrl);
    const QString path=pathAndUrl.split(",").first();
    m_sourcePath = path;
    logMessage("Geöffnet: " + path);
    resetExportNameForVideo(path); // neues Video → Dateiname-Vorgabe neu setzen
    m_label->setDefaults();
    m_alphaCache.clear();
    m_playTimer.stop();
    if (m_extractor) { m_extractor->cancel(); m_extractor->deleteLater(); m_extractor = nullptr; }
    if (m_bgRemover) { m_bgRemover->cancel(); m_bgRemover->deleteLater(); m_bgRemover = nullptr; }
    m_actBgRemove->setText("Hintergrund entfernen (ComfyUI)  [H]");
    m_actBgRemove->setEnabled(false);

    m_bigMap.clear();
    m_frameEnabled.clear();
    m_pingEnabled.clear();
    m_previewFrames.clear();
    m_playIndex   = 0;
    m_delay       = 0;
    m_fillingMap  = true;
    m_paused      = false;
    m_label->setErasePerFrame(false);
    m_lastHandle  = NoHandle;
    m_showingGrid = false;
    m_stack->setCurrentIndex(0);
    m_rangeSlider->setEnabled(false);
    m_sortSlider->setEnabled(false);
    m_speedSlider->setEnabled(false);
    m_rangeSlider->blockSignals(true);
    m_sortSlider->blockSignals(true);
    m_speedSlider->blockSignals(true);
    m_labelLower->setText("–");
    m_labelUpper->setText("–");
    m_labelSort->setText("–");
    m_labelSpeed->setText("– ms");
    setWindowTitle("VideoConverter — extrahiere Frames …");

    if (isImageFile(path))
    {
        // Einzelbild → sofort laden
        addToHistory(pathAndUrl);
        setLoadingFile("");

        const QPixmap px = loadImage(path);
        if (px.isNull()) return;

        // Sprite-Sheet aus einem frueheren Export? Dann wieder in Frames zerlegen.
        SpriteInfo info;
        if (parseSpriteFileName(path, info))
        {
            const QSize frameSize = resolveSpriteFrameSize(px, info);
            const QVector<QPixmap> frames = frameSize.isEmpty()
                                                ? QVector<QPixmap>()
                                                : sliceSpriteSheet(px, info, frameSize);
            if (!frames.isEmpty())
            {
                logMessage(QString("Sprite-Sheet erkannt: %1×%2-Raster, %3 Frames, %4 fps, "
                                   "Originalgröße %5×%6 (%7)")
                               .arg(info.cols).arg(info.rows).arg(frames.size()).arg(info.fps)
                               .arg(frameSize.width()).arg(frameSize.height())
                               .arg(info.hasSourceSize() ? "aus dem Dateinamen"
                                                         : "im Dialog festgelegt"));
                onFramesExtracted(frames, info.fps > 0 ? qRound(1000.0 / info.fps) : 40);
                return;
            }
            logMessage("Sprite-Sheet nicht zerlegt (abgebrochen oder Raster passt "
                       "nicht zum Bild) – wird als Einzelbild geladen.");
        }

        onFramesExtracted({px}, 40);
    }
    else
    {
        // Video oder GIF → FrameExtractor
        m_extractor = new FrameExtractor("ffmpeg", this);
        connect(m_extractor, &FrameExtractor::progress, this, [this](int done, int total)
                {
                    setWindowTitle(QString("VideoConverter — extrahiere Frames … (%1/%2)")
                                       .arg(done).arg(total));
                });
        connect(m_extractor, &FrameExtractor::finished,
                this, &VideoWidget::onFramesExtracted);
        connect(m_extractor, &FrameExtractor::error, this, [this](const QString &msg)
                {
                    setWindowTitle("VideoConverter");
                    m_fillingMap = false;
                    logMessage("Extraktion fehlgeschlagen: " + msg);
                    QMessageBox::warning(this, "Extraktion fehlgeschlagen", msg);
                });
        m_extractor->extract(path);
    }
}

void VideoWidget::onFramesExtracted(QVector<QPixmap> frames, int delayMs)
{
    if (m_extractor)
    {
        m_extractor->deleteLater();
        m_extractor = nullptr;
    }

    if (frames.isEmpty())
    {
        setWindowTitle("VideoConverter");
        m_fillingMap = false;
        return;
    }

    addToHistory(loadingFile(), frames.first()); // Originalframe — addToHistory cappt auf kPreviewMaxSize
    setLoadingFile("");
    m_bigMap  = frames;
    m_bigMapBackup = frames;
    m_frameEnabled.fill(true, frames.size());   // anfangs sind alle Frames ausgewählt
    m_pingEnabled.clear();
    if (m_pingPong)
        m_pingEnabled.fill(true, frames.size());  // PingPong bleibt an → Kopien ebenfalls ausgewählt
    m_delay   = delayMs;
    const int count = m_bigMap.size();

    m_rangeSlider->setRange(0, count - 1);
    m_rangeSlider->setLowerValue(0);
    m_rangeSlider->setUpperValue(count - 1);
    const int maxSort = qMax(1, count / 2);
    m_sortSlider->setRange(1, maxSort);
    m_sortSlider->setValue(1);
    const int clampedDelay = qBound(m_speedSlider->minimum(), delayMs, m_speedSlider->maximum());
    m_speedSlider->setValue(clampedDelay);
    m_delay = clampedDelay;
    m_labelLower->setText("0");
    m_labelUpper->setText(QString::number(count - 1));
    m_labelSort->setText(QString("1/%1").arg(maxSort));
    m_labelSpeed->setText(QString("%1 ms").arg(m_delay));
    m_rangeSlider->blockSignals(false);
    m_sortSlider->blockSignals(false);
    m_speedSlider->blockSignals(false);
    m_rangeSlider->setEnabled(true);
    m_sortSlider->setEnabled(true);
    m_speedSlider->setEnabled(true);
    m_fillingMap = false;
    m_actBgRemove->setEnabled(true);

    // Erstes Bild anzeigen und Wiedergabe starten
    startPlayback();
}

// ─── Undo ────────────────────────────────────────────────────────────────────

void VideoWidget::updateTitle()
{
    if (m_fillingMap || m_bigMap.isEmpty()) return;
    auto sliders = getSliderValues();
    const double fps = sliders.step > 0 && m_delay > 0 ? 1000.0 / (m_delay * sliders.step) : 0.0;
    QString status = m_paused ? "  ⏸ PAUSE" : "";
    if (m_label->isErasing())
    {
        status += m_label->eraseTool() == Label::EraseTool::Restore
                      ? "  |  ↺ WIEDERHERSTELLEN (R: Radieren, Esc: Menü)"
                      : "  |  ✎ RADIEREN (W: Wiederherstellen, Esc: Menü)";
    }
    setWindowTitle(QString("VideoConverter  —  [%1 … %2]  step %3  |  %6*%7  |  %8/%9 Frames  |  %4 fps%5")
                       .arg(sliders.first).arg(sliders.last).arg(sliders.step)
                       .arg(fps, 0, 'f', 1).arg(status)
                       .arg(m_bigMap[0].width()).arg(m_bigMap[0].height())
                       .arg(selectedKeys().size()).arg(rangeKeys().size()));
}

// ─── Protokoll ───────────────────────────────────────────────────────────────

void VideoWidget::logMessage(const QString &text)
{
    if (!m_logView) return;
    m_logView->appendPlainText(QTime::currentTime().toString("HH:mm:ss") + "  " + text);
}

// Höhe, die das Protokollfenster für die angegebene Zeilenzahl benötigt
int VideoWidget::logLinesHeight(int lines) const
{
    const QFontMetrics fm(m_logView->font());
    return lines * fm.lineSpacing()
           + 2 * int(m_logView->document()->documentMargin())
           + 2 * m_logView->frameWidth();
}

void VideoWidget::setLogVisible(bool on)
{
    if (on)
    {
        if (m_logHeight <= 0)
        {
            m_logHeight = logLinesHeight(3);   // beim ersten Öffnen drei Zeilen
        }
        m_logView->show();
        const int rest = m_splitter->height() - m_logHeight - m_splitter->handleWidth();
        m_splitter->setSizes({qMax(0, rest), m_logHeight});
    }
    else
    {
        if (m_logView->isVisible() && m_logView->height() > 0)
        {
            m_logHeight = m_logView->height();  // Zeilenzahl fürs nächste Öffnen merken
        }
        m_logView->hide();
    }
}

// ─── Background removal ───────────────────────────────────────────────────────

namespace
{
// Kompakte Beschreibung der bearbeiteten Frame-Nummern fürs Protokoll
QString frameListText(const QList<int> &keys)
{
    if (keys.isEmpty()) return "–";
    if (keys.size() == 1) return QString::number(keys.first());
    const int step = keys[1] - keys.first();
    QString range = QString("%1–%2").arg(keys.first()).arg(keys.last());
    if (step > 1)
    {
        range += QString(", Schritt %1").arg(step);
    }
    return QString("%1 (%2 Bilder)").arg(range).arg(keys.size());
}
} // namespace

// Menü "Effekte" und Taste H: startet das Entfernen oder bricht es ab
void VideoWidget::toggleBgRemoval()
{
    if (m_bgRemover)
    {
        m_bgRemover->cancel();
        m_bgRemover->deleteLater();
        m_bgRemover = nullptr;
        m_actBgRemove->setText("Hintergrund entfernen (ComfyUI)  [H]");
        setWindowTitle("VideoConverter");
        logMessage("Hintergrund entfernen abgebrochen");
    }
    else
    {
        startBgRemoval();
    }
}

void VideoWidget::startBgRemoval()
{
    if (m_fillingMap || m_bigMap.isEmpty()) return;

    QMap<int, QPixmap> toProcess;
    if (m_paused)
    {
        // Pausiert: nur das aktuell angezeigte Bild bearbeiten
        const int src = sourceIndex(m_playIndex);
        if (m_attachItems.contains(m_playIndex))
        {
            toProcess[m_playIndex] = m_attachItems[m_playIndex].image;
        }
        else if (src >= 0 && src < m_bigMap.size())
        {
            toProcess[src] = m_bigMap[src];
        }
    }
    else
    {
        // Alle ausgewählten Frames im Slider-Bereich mit Schrittweite
        auto sliders = getSliderValues();
        for (int i = sliders.first; i <= sliders.last; i += sliders.step)
        {
            if (i >= 0 && i < m_bigMap.size())
            {
                toProcess[i] = m_bigMap[i];
            }
        }
        for (int key : attachKeys()) toProcess[key] = m_attachItems[key].image;
    }
    if (toProcess.isEmpty()) return;

    m_actBgRemove->setText("Abbrechen  [H]");
    setWindowTitle(QString("Hintergrund wird entfernt … (0/%1)").arg(toProcess.size()));

    m_bgRemover = new ComfyBgRemover("http://127.0.0.1:8188", this);
    connect(m_bgRemover, &ComfyBgRemover::frameReady, this, &VideoWidget::onBgFrameReady);
    connect(m_bgRemover, &ComfyBgRemover::progress,   this, &VideoWidget::onBgProgress);
    connect(m_bgRemover, &ComfyBgRemover::finished,   this, &VideoWidget::onBgFinished);
    connect(m_bgRemover, &ComfyBgRemover::error, this, [this](const QString &msg)
            {
                setWindowTitle("Fehler: " + msg);
                m_actBgRemove->setText("Hintergrund entfernen (ComfyUI)  [H]");
                logMessage("Hintergrund entfernen fehlgeschlagen: " + msg);
                m_bgRemover->deleteLater();
                m_bgRemover = nullptr;
            });

    const QAction *checkedModel = m_modelGroup->checkedAction();
    const QString model = checkedModel ? checkedModel->text() : "ZhengPeng7/BiRefNet";
    const QAction *checkedNode = m_nodeGroup->checkedAction();
    const QString nodeType = checkedNode ? checkedNode->text() : "BiRefNet_Hugo";
    QList<int> frames = toProcess.keys();
    const int attached = frames.removeIf([](int key) { return isAttachKey(key); });
    logMessage(QString("Hintergrund entfernen: Modell %1 (%2), Frames %3%4")
                   .arg(model, nodeType, frameListText(frames),
                        attached > 0 ? QString(", VideoAnhang: %1 Bilder").arg(attached)
                                     : QString()));
    m_bgRemover->process(toProcess, model, nodeType);
}

void VideoWidget::onBgFrameReady(int index, QPixmap result)
{
    if (isAttachKey(index))
    {
        // Inzwischen gelöschte oder ersetzte Frames gibt es hier nicht mehr
        const auto it = m_attachItems.find(index);
        if (it == m_attachItems.end()) return;
        it->image = result;
        m_attachScaled.remove(index);
    }
    else
    {
        if (index < 0 || index >= m_bigMap.size()) return;
        m_bigMap[index] = result;
    }
    // Show current frame live if it's visible
    if (!m_showingGrid && m_label->currentIndex() == index)
    {
        m_label->setImage(preparedFrame(index), index, m_bigMap.size(), m_delay);
        m_label->update();
    }
}

void VideoWidget::onBgProgress(int done, int total)
{
    setWindowTitle(QString("Hintergrund wird entfernt … (%1/%2)").arg(done).arg(total));
}

void VideoWidget::onBgFinished()
{
    setWindowTitle("VideoConverter");
    m_actBgRemove->setText("Hintergrund entfernen (ComfyUI)  [H]");
    logMessage("Hintergrund entfernen fertig");
    m_bgRemover->deleteLater();
    m_bgRemover = nullptr;
    if (m_showingGrid)
        paintGrid();
    else
    {
        displayCurrent();
    }
}

namespace
{
// Oberster Ordner im Pfad, der noch nicht existiert – leer, falls der ganze
// Pfad schon vorhanden ist. Damit lässt sich merken, was mkpath neu anlegt.
QString highestMissingDir(const QString &fullPath)
{
    QString p = QDir::cleanPath(fullPath);
    QString highest;
    while (!p.isEmpty() && !QDir(p).exists())
    {
        highest = p;
        const QString parent = QFileInfo(p).path();
        if (parent == p) break;
        p = parent;
    }
    return highest;
}

// Entfernt die zuvor temporär angelegten (leeren) Ordner von unten nach oben,
// bis einschließlich 'highest'. Nicht-leere Ordner bleiben unangetastet.
void removeCreatedDirs(const QString &fullPath, const QString &highest)
{
    if (highest.isEmpty()) return;
    QString p = QDir::cleanPath(fullPath);
    while (!p.isEmpty())
    {
        if (QDir(p).exists())
        {
            if (!QDir(p).isEmpty()) break;   // es liegt etwas drin → stehen lassen
            QDir().rmdir(p);
        }
        if (QDir::cleanPath(p) == QDir::cleanPath(highest)) break;
        const QString parent = QFileInfo(p).path();
        if (parent == p) break;
        p = parent;
    }
}

// Ab wie vielen (weitgehend) transparenten Pixeln gilt ein Bild als freigestellt.
// Der aufgefüllte Rand bleibt dann transparent statt die Randzeile zu wiederholen.
constexpr int kTransparentAlpha  = 32;
constexpr int kTransparentPixels = 10;
} // namespace

void VideoWidget::exportDialog(bool singleFrames)
{
    if (m_bigMap.isEmpty()) return;

    QSettings s;
    const QString curPath = lastFile().split(",").first();
    const QString defBase = QFileInfo(curPath).completeBaseName();       // Name des aktuellen Videos
    const QString defDir  = s.value("export/dir",
                                    QFileInfo(curPath).absolutePath()).toString(); // zuletzt genutzter Pfad

    // Einzelbild? Dann nur PNG, und der Vorgabename lautet "picture…"
    const int  frameCount = exportFrameCount();
    const bool single     = frameCount <= 1;
    if (frameCount == 0)
    {
        QMessageBox::information(this, "Export", "Im gewählten Bereich ist kein Frame ausgewählt.");
        return;
    }

    QDialog dlg(this);
    dlg.setWindowTitle(QString("Exportieren von %1 %2")
                           .arg(frameCount).arg(single ? "Frame" : "Frames"));

    // 1. Dateiname (gemerkter Wert, sonst Name des aktuellen Videos)
    QLineEdit *nameEdit = new QLineEdit(s.value("export/name", defBase).toString(), &dlg);

    // 1b. Subordner (optional): verschiebt den Dateinamen in einen Unterordner
    QCheckBox *cbSub   = new QCheckBox("Subordner", &dlg);
    QLineEdit *subEdit = new QLineEdit(&dlg);
    const bool savedSubOn = s.value("export/subOn", false).toBool();
    const bool subOn      = savedSubOn || singleFrames;
    // Einzelbilder erzwingen den Subordner: war er zuletzt aus, wandert der
    // Dateiname wie beim Anhaken in den Subordner
    subEdit->setText(savedSubOn || !singleFrames ? s.value("export/sub").toString()
                                                 : nameEdit->text());
    cbSub->setChecked(subOn);
    cbSub->setEnabled(!singleFrames);
    subEdit->setEnabled(subOn);
    if (subOn) nameEdit->setText(exportDefaultName()); // Vorgabename inkl. Hash
    // Toggle erst nach dem Setzen des Startzustands verbinden
    connect(cbSub, &QCheckBox::toggled, &dlg, [this, nameEdit, subEdit](bool on)
    {
        if (on)
        {
            subEdit->setText(nameEdit->text());   // Dateiname → Subordner
            subEdit->setEnabled(true);
            nameEdit->setText(exportDefaultName());
        }
        else
        {
            nameEdit->setText(subEdit->text());   // Subordner → Dateiname zurück
            subEdit->clear();
            subEdit->setEnabled(false);
        }
    });

    // 2. Pfad (voreingestellt mit zuletzt genutztem Ausgabepfad)
    QLineEdit   *dirEdit   = new QLineEdit(defDir, &dlg);
    QPushButton *browseBtn = new QPushButton("…", &dlg);
    browseBtn->setFixedWidth(32);
    connect(browseBtn, &QPushButton::clicked, &dlg, [&dlg, dirEdit, subEdit, cbSub]()
    {
        // Bei aktivem Subordner startet der Dialog in Ordner/Subordner; dazu
        // wird dieser Pfad temporär angelegt und bei Abbruch wieder entfernt.
        QString start = dirEdit->text();
        QString created;
        const QString sub = subEdit->text().trimmed();
        if (cbSub->isChecked() && !sub.isEmpty())
        {
            start   = QDir::cleanPath(dirEdit->text() + "/" + sub);
            created = highestMissingDir(start);
            QDir().mkpath(start);
        }
        const QString d = QFileDialog::getExistingDirectory(
            &dlg, "Zielordner wählen", start);
        if (!d.isEmpty())
            dirEdit->setText(d);
        else
            removeCreatedDirs(start, created); // Abbruch → temporäre Ordner entfernen
    });
    QHBoxLayout *dirRow = new QHBoxLayout;
    dirRow->addWidget(dirEdit);
    dirRow->addWidget(browseBtn);

    // 3. Mehrere Frames: Mehrfachauswahl der Formate (Einzelbild und
    //    Einzelbilder-Export: immer PNG)
    const bool chooseFormats = !single && !singleFrames;
    QCheckBox *cbWebm = nullptr;
    QCheckBox *cbMp4  = nullptr;
    QCheckBox *cbGif  = nullptr;
    QCheckBox *cbPng  = nullptr;
    QHBoxLayout *fmtRow = new QHBoxLayout;

    if (chooseFormats)
    {
        cbWebm = new QCheckBox("WEBM", &dlg);
        cbMp4  = new QCheckBox("MP4",  &dlg);
        cbGif  = new QCheckBox("GIF",  &dlg);
        cbPng  = new QCheckBox("PNG",  &dlg);
        cbWebm->setChecked(s.value("export/webm", true).toBool());
        cbMp4 ->setChecked(s.value("export/mp4",  true).toBool());
        cbGif ->setChecked(s.value("export/gif",  true).toBool());
        cbPng ->setChecked(s.value("export/png",  true).toBool());
        cbPng->setToolTip("Sprite-Sheet mit Zusatzinfos für die TextureAnimation");
        fmtRow->addWidget(cbWebm);
        fmtRow->addWidget(cbMp4);
        fmtRow->addWidget(cbGif);
        fmtRow->addWidget(cbPng);
    }
    fmtRow->addStretch();

    QFormLayout *form = new QFormLayout;
    form->addRow("Dateiname:", nameEdit);
    form->addRow(cbSub,        subEdit);
    form->addRow("Ordner:",    dirRow);
    if (chooseFormats)
    {
        form->addRow("Formate:", fmtRow);
    }
    else
    {
        delete fmtRow;
    }
    if (singleFrames)
    {
        form->addRow(new QLabel("Alle ausgewählten Frames werden als Einzelbilder "
                                "im PNG-Format gespeichert.", &dlg));
    }

    // 4. Export starten oder abbrechen
    QDialogButtonBox *bb = new QDialogButtonBox(&dlg);
    bb->addButton("Export",    QDialogButtonBox::AcceptRole);
    bb->addButton("Abbrechen", QDialogButtonBox::RejectRole);
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    QVBoxLayout *lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    lay->addWidget(bb);

    // Bei jeder Änderung prüfen, ob eine der Zieldateien schon existiert.
    // Dateiname-Feld wird dann rot, Tooltip nennt die betroffenen Dateien.
    auto validate = [this, single, singleFrames, frameCount, nameEdit, subEdit, cbSub, dirEdit]()
    {
        QString dir = dirEdit->text().trimmed();
        const QString sub = subEdit->text().trimmed();
        if (cbSub->isChecked() && !sub.isEmpty())
            dir = QDir::cleanPath(dir + "/" + sub);

        const QString base = nameEdit->text().trimmed();
        QStringList existing;
        if (!base.isEmpty() && singleFrames)
        {
            const QDir target(dir);
            for (const QString &name : singleFrameNames(base, frameCount))
            {
                if (!target.exists(name)) continue;
                if (existing.size() == 10)   // Tooltip kurz halten
                {
                    existing << "…";
                    break;
                }
                existing << target.filePath(name);
            }
        }
        else if (!base.isEmpty())
        {
            // immer alle möglichen Formate prüfen (beim Einzelbild nur PNG)
            existing = existingExportTargets(dir, base, !single, !single, !single, true);
        }
        if (existing.isEmpty())
        {
            nameEdit->setStyleSheet(QString());
            nameEdit->setToolTip(QString());
        }
        else
        {
            nameEdit->setStyleSheet("background-color:#ffb0b0;");
            nameEdit->setToolTip("Diese Dateien existieren bereits und werden "
                                 "beim Export überschrieben:\n" + existing.join("\n"));
        }
    };
    connect(nameEdit, &QLineEdit::textChanged, &dlg, validate);
    connect(subEdit,  &QLineEdit::textChanged, &dlg, validate);
    connect(dirEdit,  &QLineEdit::textChanged, &dlg, validate);
    connect(cbSub,  &QCheckBox::toggled, &dlg, validate);
    if (chooseFormats)
    {
        connect(cbWebm, &QCheckBox::toggled, &dlg, validate);
        connect(cbMp4,  &QCheckBox::toggled, &dlg, validate);
        connect(cbGif,  &QCheckBox::toggled, &dlg, validate);
        connect(cbPng,  &QCheckBox::toggled, &dlg, validate);
    }
    validate();

    const int result = dlg.exec();

    // Parameter immer merken – bleiben so auch nach Abbruch erhalten
    if (singleFrames && !savedSubOn)
    {
        // Der Subordner war hier nur erzwungen: für den normalen Export wie beim
        // Abhaken zurück in den Dateinamen, die Einstellung selbst bleibt aus
        s.setValue("export/name", subEdit->text());
    }
    else
    {
        s.setValue("export/name",  nameEdit->text());
        s.setValue("export/subOn", cbSub->isChecked());
        s.setValue("export/sub",   subEdit->text());
    }
    s.setValue("export/dir",   dirEdit->text());
    if (chooseFormats)
    {
        s.setValue("export/webm", cbWebm->isChecked());
        s.setValue("export/mp4",  cbMp4->isChecked());
        s.setValue("export/gif",  cbGif->isChecked());
        s.setValue("export/png",  cbPng->isChecked());
    }

    if (result != QDialog::Accepted) return;

    const QString base = nameEdit->text().trimmed();
    QString dir        = dirEdit->text().trimmed();
    if (base.isEmpty() || dir.isEmpty()) return;
    const QString sub = subEdit->text().trimmed();
    if (cbSub->isChecked() && !sub.isEmpty())
        dir = QDir::cleanPath(dir + "/" + sub);   // Export in Ordner/Subordner
    if (singleFrames)
    {
        saveSingleFrames(dir, base);
        return;
    }
    if (single)
    {
        // Einzelbild: es entsteht immer genau eine PNG-Datei
        runExport(dir, base, false, false, false, true);
        return;
    }

    if (!cbWebm->isChecked() && !cbMp4->isChecked()
        && !cbGif->isChecked() && !cbPng->isChecked())
    {
        QMessageBox::information(this, "Export", "Es wurde kein Format ausgewählt.");
        return;
    }

    runExport(dir, base,
              cbWebm->isChecked(), cbMp4->isChecked(),
              cbGif->isChecked(),  cbPng->isChecked());
}

void VideoWidget::runExport(const QString &dir, const QString &baseName,
                            bool webm, bool mp4, bool gif, bool png)
{
    QDir().mkpath(dir);
    // Eine aus einem importierten Sheet stammende Parameterliste faellt weg;
    // saveSpriteSheet() haengt fuer PNG anschliessend die aktuelle an.
    const QString stem = stripExportSuffix(dir + "/" + baseName);
    if (webm) saveVideo(stem + ".webm");
    if (mp4)  saveVideo(stem + ".mp4");
    if (gif)  saveVideo(stem + ".gif");
    if (png)  saveSpriteSheet(stem + ".png");
}

// Anzahl der Frames, die der aktuelle Bereich (mit step) tatsächlich exportiert.
// 1 bedeutet Einzelbild – dann gibt es weder Video-Formate noch Grid-Zusatz.
int VideoWidget::exportFrameCount() const
{
    return selectedKeys().size();
}

// Vorgabename im Subordner-Modus: "video"/"picture" plus 8-stelligem Hash der
// Quelldatei, damit gleichnamige Exporte aus verschiedenen Videos eindeutig sind.
QString VideoWidget::exportDefaultName() const
{
    const QString src  = lastFile().split(",").first();
    const QString hash = QString::fromLatin1(
        QCryptographicHash::hash(src.toUtf8(), QCryptographicHash::Sha1).toHex().left(8));
    return (exportFrameCount() <= 1 ? QStringLiteral("picture") : QStringLiteral("video"))
           + "_" + hash;
}

// Entfernt am Ende des Namens eine bereits vorhandene Parameterliste
// "(cols_rows_frames_fps)" bzw. "(cols_rows_frames_fps_breite_hoehe)" oder eine
// Groessenangabe "_BreitexHoehe". Beim erneuten Export eines importierten Sheets
// wird die alte Liste dadurch ersetzt und haengt sich nicht ein zweites Mal an.
QString VideoWidget::stripExportSuffix(const QString &stem)
{
    static const QRegularExpression listRe(
        R"(\(\d+_\d+_\d+_\d+(?:_\d+_\d+)?\)$)");
    // Mindestens zweistellig, damit harmlose Namen wie "clip_2x3" stehen bleiben
    static const QRegularExpression sizeRe(R"(_\d{2,}x\d{2,}$)");

    QString out = stem;
    // Mehrfach anwenden: aeltere Namen koennen beides hintereinander tragen
    forever
    {
        const int before = out.size();
        out.remove(listRe);
        out.remove(sizeRe);
        if (out.size() == before)
        {
            return out;
        }
    }
}

QString VideoWidget::spriteFileName(const QString &pngPath) const
{
    // Auf dem Namen ohne Endung arbeiten und eine alte Parameterliste verwerfen
    QString stem = pngPath;
    if (stem.endsWith(".png", Qt::CaseInsensitive))
    {
        stem.chop(4);
    }
    stem = stripExportSuffix(stem);

    if (exportFrameCount() <= 1)
    {
        // Einzelbild → tatsächliche Ausgabegröße an den Namen hängen
        const QSize sz = exportImageSize();
        return stem + QString("_%1x%2.png").arg(sz.width()).arg(sz.height());
    }

    auto sliders = getSliderValues();
    const int frames = exportFrameCount();
    const GridDims g = findOptimalGrid(frames);
    const double fps = m_delay > 0 ? 1000.0 / (m_delay * sliders.step) : 25.0;
    const QSize  src = sourceFrameSize();
    return stem + QString("(%1_%2_%3_%4_%5_%6).png")
                      .arg(g.cols).arg(g.rows).arg(frames).arg(int(fps))
                      .arg(src.width()).arg(src.height());
}

// ─── Sprite-Sheet-Import ─────────────────────────────────────────────────────

// Erkennt den vom Export angehaengten Zusatz vor der Endung. Aktuell schreibt
// der Export sechs Parameter "(cols_rows_frames_fps_breite_hoehe)"; aeltere
// Dateien haben nur die ersten vier, dann bleiben srcW/srcH auf 0 und die
// Originalgroesse muss beim Import erfragt werden.
bool VideoWidget::parseSpriteFileName(const QString &path, SpriteInfo &info)
{
    // Bei URLs stoert alles ab "?" nur; der Dateiname steht davor.
    QString name = path;
    const int query = name.indexOf('?');
    if (query >= 0)
    {
        name = name.left(query);
    }
    name = QFileInfo(name).fileName();

    static const QRegularExpression re(
        R"(\((\d+)_(\d+)_(\d+)_(\d+)(?:_(\d+)_(\d+))?\)\.[^.]+$)");
    const QRegularExpressionMatch m = re.match(name);
    if (!m.hasMatch())
    {
        return false;
    }

    info.cols   = m.captured(1).toInt();
    info.rows   = m.captured(2).toInt();
    info.frames = m.captured(3).toInt();
    info.fps    = m.captured(4).toInt();
    info.srcW   = m.captured(5).toInt();   // fehlende Gruppe -> leer -> 0
    info.srcH   = m.captured(6).toInt();
    return info.cols > 0 && info.rows > 0 && info.frames > 0;
}

// Lage der Zelle mit dem angegebenen Index im Sheet. Die Kanten werden ueber die
// Rundung der Nachbarzelle bestimmt, damit zwischen den Zellen keine
// Pixelspalten oder -zeilen verloren gehen.
QRect VideoWidget::spriteCellRect(const QPixmap &sheet, const SpriteInfo &info, int index)
{
    if (sheet.isNull() || info.cols <= 0 || info.rows <= 0 || index < 0)
    {
        return QRect();
    }

    const double cellW = static_cast<double>(sheet.width())  / info.cols;
    const double cellH = static_cast<double>(sheet.height()) / info.rows;
    if (cellW < 1.0 || cellH < 1.0)
    {
        return QRect();   // Sheet passt nicht zum angegebenen Raster
    }

    const int col = index % info.cols;
    const int row = index / info.cols;
    const int x0  = qRound(col * cellW);
    const int y0  = qRound(row * cellH);
    const QRect cell(x0, y0,
                     qRound((col + 1) * cellW) - x0,
                     qRound((row + 1) * cellH) - y0);
    return cell.intersected(sheet.rect());
}

// Seitenverhaeltnis der Sheet-Zelle, hochgerechnet auf eine lange Seite von
// kSpriteImportLongSide. Das ist nur der Startwert des Nachfrage-Dialogs:
// composeGrid() presst die Frames mit IgnoreAspectRatio in Zellen, deren Form
// allein aus dem Raster stammt, die Originalproportionen stecken also nicht im
// Bild. Bei Dateien mit sechs Parametern wird der Wert gar nicht erst gebraucht.
QSize VideoWidget::spriteCellSuggestion(const QSize &cell)
{
    if (cell.isEmpty())
    {
        return QSize(kSpriteImportLongSide, kSpriteImportLongSide);
    }

    const double longSide = qMax(cell.width(), cell.height());
    const double factor   = kSpriteImportLongSide / longSide;
    return QSize(qMax(1, qRound(cell.width()  * factor)),
                 qMax(1, qRound(cell.height() * factor)));
}

// Zerlegt das Sheet zeilenweise (wie composeGrid() es gefuellt hat) in die
// ersten info.frames Zellen und zieht jede auf die Originalgroesse zurueck.
QVector<QPixmap> VideoWidget::sliceSpriteSheet(const QPixmap &sheet, const SpriteInfo &info,
                                               const QSize &frameSize)
{
    QVector<QPixmap> frames;
    if (frameSize.isEmpty() || spriteCellRect(sheet, info, 0).isEmpty())
    {
        return frames;
    }

    const int count = qBound(1, info.frames, info.cols * info.rows);
    frames.reserve(count);

    for (int i = 0; i < count; ++i)
    {
        const QPixmap part = sheet.copy(spriteCellRect(sheet, info, i));
        if (part.isNull())
        {
            continue;
        }
        frames << part.scaled(frameSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    return frames;
}

// Originalgroesse eines Sprite-Sheet-Frames bestimmen: bei sechs Parametern
// steht sie im Dateinamen, sonst muss der Benutzer sie im Dialog festlegen.
// Leere Rueckgabe = abgebrochen.
QSize VideoWidget::resolveSpriteFrameSize(const QPixmap &sheet, const SpriteInfo &info)
{
    if (info.hasSourceSize())
    {
        return QSize(info.srcW, info.srcH);
    }

    const QRect first = spriteCellRect(sheet, info, 0);
    if (first.isEmpty())
    {
        return QSize();
    }

    SpriteImportDialog dlg(sheet.copy(first), spriteCellSuggestion(first.size()),
                           qBound(1, info.frames, info.cols * info.rows), this);
    if (dlg.exec() != QDialog::Accepted)
    {
        return QSize();
    }
    return dlg.frameSize();
}

// Maße eines Quellframes, nachdem das Crop-Rechteck angewandt wurde. Genau
// diese Groesse wird beim Export in die Zellen gepresst und landet als Parameter
// 5 und 6 im Dateinamen.
QSize VideoWidget::sourceFrameSize() const
{
    // erster ausgewählter Frame, sonst Anfang des Bereichs
    const QList<int> keys = selectedKeys();   // VideoAnhang hat dieselben Maße
    return preparedFrameSize(keys.isEmpty() ? getSliderValues().first : keys.first());
}

// Größe der Einzelbild-Ausgabe. Es wird nur proportional skaliert, die
// längere Seite bekommt also die volle Auflösung (wie in composeGrid()).
QSize VideoWidget::exportImageSize() const
{
    const QSize src = sourceFrameSize();
    if (src.isEmpty()) return QSize(m_resolution, m_resolution);

    const QSize fit = src.scaled(m_resolution, m_resolution, Qt::KeepAspectRatio);
    return QSize(qMax(1, fit.width()), qMax(1, fit.height()));
}

// Enthält das Bild eine nennenswerte Anzahl (weitgehend) transparenter Pixel?
bool VideoWidget::hasTransparency(const QImage &img)
{
    if (!img.hasAlphaChannel()) return false;

    const QImage argb = img.format() == QImage::Format_ARGB32
                            ? img
                            : img.convertToFormat(QImage::Format_ARGB32);
    int count = 0;
    for (int y = 0; y < argb.height(); ++y)
    {
        const QRgb *line = reinterpret_cast<const QRgb *>(argb.constScanLine(y));
        for (int x = 0; x < argb.width(); ++x)
        {
            if (qAlpha(line[x]) < kTransparentAlpha && ++count >= kTransparentPixels)
            {
                return true;
            }
        }
    }
    return false;
}

// Legt "fitted" mittig in eine Box der Größe "target" und füllt den Rand auf:
// transparent, wenn die Quelle selbst nennenswert transparent ist, sonst durch
// Wiederholen der äußersten Zeile bzw. Spalte.
QImage VideoWidget::padCentered(const QImage &fitted, const QSize &target,
                                bool transparentFill)
{
    QImage out(target, QImage::Format_ARGB32);
    out.fill(Qt::transparent);

    const int x0 = (target.width()  - fitted.width())  / 2;
    const int y0 = (target.height() - fitted.height()) / 2;
    const int padTop    = y0;
    const int padBottom = target.height() - fitted.height() - y0;
    const int padLeft   = x0;
    const int padRight  = target.width()  - fitted.width()  - x0;

    QPainter p(&out);
    if (!transparentFill)
    {
        // Randzeile/-spalte über den jeweiligen Zusatzbereich strecken
        if (padTop > 0)
        {
            p.drawImage(QRect(x0, 0, fitted.width(), padTop),
                        fitted, QRect(0, 0, fitted.width(), 1));
        }
        if (padBottom > 0)
        {
            p.drawImage(QRect(x0, y0 + fitted.height(), fitted.width(), padBottom),
                        fitted, QRect(0, fitted.height() - 1, fitted.width(), 1));
        }
        if (padLeft > 0)
        {
            p.drawImage(QRect(0, y0, padLeft, fitted.height()),
                        fitted, QRect(0, 0, 1, fitted.height()));
        }
        if (padRight > 0)
        {
            p.drawImage(QRect(x0 + fitted.width(), y0, padRight, fitted.height()),
                        fitted, QRect(fitted.width() - 1, 0, 1, fitted.height()));
        }
    }
    p.drawImage(x0, y0, fitted);
    p.end();

    return out;
}

// Erweitert den Ausschnitt "crop" von "src" auf das gewählte Seitenverhältnis,
// ohne Pixel zu skalieren. Zuerst werden die Pixel des Originalbildes genommen,
// die außerhalb des Ausschnitts liegen; erst wenn das Originalbild in einer
// Richtung nicht reicht, wird außen aufgefüllt.
QPixmap VideoWidget::expandToRatio(const QPixmap &src, const QRect &crop,
                                   const QSize &ratio, bool transparentFill) const
{
    if (src.isNull() || crop.isEmpty()) return src;
    const QPixmap cropped = crop == src.rect() ? src : src.copy(crop);
    if (ratio.isEmpty()) return cropped;

    // Kleinste Box mit dem Zielverhältnis, die den Ausschnitt vollständig enthält
    const QSize target = ratio.scaled(crop.size(), Qt::KeepAspectRatioByExpanding);
    if (target.isEmpty() || target == crop.size()) return cropped;

    const QPixmap grown = src.copy(grownRect(src.size(), crop, target));
    if (grown.size() == target) return grown;

    return QPixmap::fromImage(padCentered(grown.toImage(), target, transparentFill));
}

// Je Achse: Box mittig um den Ausschnitt legen und so verschieben, dass sie
// im Originalbild bleibt. Ist das Bild kürzer als die Box, ganz übernehmen.
QRect VideoWidget::grownRect(const QSize &src, const QRect &crop, const QSize &target)
{
    auto span = [](int start, int len, int want, int total) -> QPair<int, int>
    {
        if (want >= total) return { 0, total };
        return { qBound(0, start - (want - len) / 2, total - want), want };
    };
    const auto [x, w] = span(crop.x(), crop.width(),  target.width(),  src.width());
    const auto [y, h] = span(crop.y(), crop.height(), target.height(), src.height());
    return QRect(x, y, w, h);
}

// Gleiche Rechnung wie preparedFrame(): Lage der linken oberen Ecke des
// aufbereiteten Bildes im Quellframe (negativ, wenn außen aufgefüllt wird)
QPoint VideoWidget::preparedOrigin(int index) const
{
    index = sourceIndex(index);
    if (index < 0 || index >= m_bigMap.size()) return QPoint();

    const QSize srcSize = m_bigMap[index].size();
    QRect crop = m_label->cropRectInImageCoords();
    if (crop.isEmpty()) crop = QRect(QPoint(), srcSize);
    const QSize ratio = m_label->padRatio();
    if (ratio.isEmpty()) return crop.topLeft();

    const QSize target = ratio.scaled(crop.size(), Qt::KeepAspectRatioByExpanding);
    if (target.isEmpty() || target == crop.size()) return crop.topLeft();

    const QRect grown = grownRect(srcSize, crop, target);
    return grown.topLeft() - QPoint((target.width()  - grown.width())  / 2,
                                    (target.height() - grown.height()) / 2);
}

// Die Striche liegen auf dem eingepassten Bild und werden in die Originalgröße
// zurückgerechnet
void VideoWidget::eraseAttachItem(int key, const Label::EraseMask &mask)
{
    const auto it = m_attachItems.find(key);
    if (it == m_attachItems.end()) return;

    const QSize target = preparedFrameSize(0);
    QImage img = it->image.toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (img.isNull() || target.isEmpty()) return;
    const QSizeF fitted = QSizeF(img.size()).scaled(target, Qt::KeepAspectRatio);
    QPainter p(&img);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    p.scale(img.width() / fitted.width(), img.height() / fitted.height());
    p.translate(-(target.width()  - fitted.width())  / 2,
                -(target.height() - fitted.height()) / 2);
    Label::paintStrokes(p, mask, fitToMain(it->original), QPointF());
    p.end();
    it->image = QPixmap::fromImage(img);
    m_attachScaled.remove(key);
}

// Radierung des Labels auf die Quellframes übertragen: die globale Maske auf
// alle Bilder des Bereichs, die Bildmasken nur auf ihr jeweiliges Bild
void VideoWidget::applyErase(const Label::EraseMask &global,
                             const QHash<int, Label::EraseMask> &perFrame)
{
    if (m_bigMap.isEmpty()) return;

    QHash<int, Label::EraseMask> masks;
    if (!global.isEmpty())
    {
        for (int key : rangeKeys()) masks[isAttachKey(key) ? key : sourceIndex(key)] = global;
    }
    for (auto it = perFrame.cbegin(); it != perFrame.cend(); ++it)
    {
        masks[it.key()] += it.value();
    }

    for (auto it = masks.cbegin(); it != masks.cend(); ++it)
    {
        const int i = it.key();
        if (isAttachKey(i))
        {
            eraseAttachItem(i, it.value());
            continue;
        }
        if (i < 0 || i >= m_bigMap.size()) continue;
        QImage img = m_bigMap[i].toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QPoint origin = preparedOrigin(i);
        p.translate(origin);
        // Wiederherstellen holt die Pixel aus dem Stand vor "Hintergrund entfernen"
        const QPixmap original = i < m_bigMapBackup.size() ? m_bigMapBackup[i] : QPixmap();
        Label::paintStrokes(p, it.value(), original, -origin);
        p.end();
        m_bigMap[i] = QPixmap::fromImage(img);
    }
    logMessage(QString("Radieren/Wiederherstellen angewendet: %1 Frame(s)").arg(masks.size()));

    if (m_showingGrid) paintGrid();
    else               displayCurrent();
}

// Die Transparenz-Prüfung läuft über das ganze Bild, deshalb wird das Ergebnis
// je Quellframe gemerkt. Der cacheKey() ändert sich, sobald der Frame ersetzt
// wird (z. B. durch "Hintergrund entfernen").
bool VideoWidget::frameHasTransparency(int index) const
{
    if (index < 0 || index >= m_bigMap.size()) return false;

    const qint64 key = m_bigMap[index].cacheKey();
    const auto it = m_alphaCache.constFind(key);
    if (it != m_alphaCache.constEnd()) return *it;

    const bool has = hasTransparency(m_bigMap[index].toImage());
    m_alphaCache.insert(key, has);
    return has;
}

// Ein Quellframe so, wie er angezeigt und exportiert wird: erst der Zuschnitt
// aus dem rubberBand, dann die Erweiterung auf das gewählte Seitenverhältnis
// (bevorzugt mit Pixeln des Originalbildes rund um den Zuschnitt).
// PingPong-Kopien liefern das Bild ihres Originals.
QPixmap VideoWidget::preparedFrame(int index) const
{
    if (isAttachKey(index)) return attachFrame(index);
    index = sourceIndex(index);
    if (index < 0 || index >= m_bigMap.size()) return QPixmap();

    const QPixmap &px = m_bigMap[index];
    QRect cropRect = m_label->cropRectInImageCoords();
    if (cropRect.isEmpty())
    {
        cropRect = px.rect();
    }
    bool transparentFill = false;
    switch (m_label->padFill())
    {
    case Label::PadFill::Auto:        transparentFill = frameHasTransparency(index); break;
    case Label::PadFill::Extend:      transparentFill = false; break;
    case Label::PadFill::Transparent: transparentFill = true;  break;
    }
    return expandToRatio(px, cropRect, m_label->padRatio(), transparentFill);
}

// Gleiche Rechnung wie preparedFrame(), nur auf den Maßen
QSize VideoWidget::preparedFrameSize(int index) const
{
    if (isAttachKey(index)) index = 0;   // auf die Maße des Hauptvideos skaliert
    index = sourceIndex(index);
    if (index < 0 || index >= m_bigMap.size()) return QSize();

    QSize sz = m_bigMap[index].size();
    const QRect cropRect = m_label->cropRectInImageCoords();
    if (!cropRect.isEmpty() && cropRect != m_bigMap[index].rect())
    {
        sz = cropRect.size();
    }
    const QSize ratio = m_label->padRatio();
    if (!ratio.isEmpty() && !sz.isEmpty())
    {
        sz = ratio.scaled(sz, Qt::KeepAspectRatioByExpanding);
    }
    return sz;
}

QStringList VideoWidget::existingExportTargets(const QString &dir, const QString &base,
                                               bool webm, bool mp4, bool gif, bool png) const
{
    QStringList targets;
    const QString stem = stripExportSuffix(dir + "/" + base);
    if (webm) targets << stem + ".webm";
    if (mp4)  targets << stem + ".mp4";
    if (gif)  targets << stem + ".gif";
    if (png)  targets << spriteFileName(stem + ".png");

    QStringList existing;
    for (const QString &t : targets)
    {
        if (QFileInfo::exists(t)) existing << t;
    }
    return existing;
}

void VideoWidget::saveVideo(const QString &path)
{
    VideoExporter::Options opts;
    opts.fps        = exportFps();
    opts.outputPath = path;
    if (path.endsWith(".mp4", Qt::CaseInsensitive))      opts.format = VideoExporter::MP4;
    else if (path.endsWith(".gif", Qt::CaseInsensitive)) opts.format = VideoExporter::GIF;
    else if (path.endsWith(".webm", Qt::CaseInsensitive)) opts.format = VideoExporter::WebM;
    else
    {
        QMessageBox::warning(this, "Export-Fehler", "Unbekanntes Format:\n" + path);
        return;
    }

    // Frames im Sliderbereich einsammeln, mit Schrittweite, Zuschnitt und

    // Seitenverhältnis-Erweiterung, abgewählte Frames fallen weg
    QMap<int, QPixmap> toExport;
    int idx = 0;
    for (int i : selectedKeys())
    {
        toExport[idx++] = preparedFrame(i);
    }
    if (toExport.isEmpty()) return;

    auto *exporter = new VideoExporter(this);
    connect(exporter, &VideoExporter::progress, this, [this](int done, int total)
            {
                setWindowTitle(QString("Exportiere … (%1/%2)").arg(done).arg(total));
            });
    connect(exporter, &VideoExporter::finished, this, [this, exporter](const QString &out)
            {
                setWindowTitle("VideoConverter");
                addToExportHistory(out); // nur exportierte Videos merken (kein PNG)
                exporter->deleteLater();
                logMessage("Exportiert: " + out);
            });
    connect(exporter, &VideoExporter::error, this, [this, exporter](const QString &msg)
            {
                setWindowTitle("VideoConverter");
                exporter->deleteLater();
                logMessage("Export fehlgeschlagen: " + msg);
                QMessageBox::warning(this, "Export-Fehler", msg);
            });

    exporter->exportFrames(toExport, opts);
}

// Mindestens vierstellig, damit die Dateien auch nach Namen richtig sortieren
QStringList VideoWidget::singleFrameNames(const QString &prefix, int count)
{
    const int digits = qMax(4, int(QString::number(count).size()));
    QStringList names;
    names.reserve(count);
    for (int i = 1; i <= count; ++i)
    {
        names << prefix + QString("_%1.png").arg(i, digits, 10, QLatin1Char('0'));
    }
    return names;
}

// Alle ausgewählten Frames mit Zuschnitt und Seitenverhältnis in voller Größe
// als prefix_0001.png, prefix_0002.png … speichern
void VideoWidget::saveSingleFrames(const QString &dir, const QString &prefix)
{
    const QList<int> keys = selectedKeys();
    if (keys.isEmpty()) return;

    QDir().mkpath(dir);
    const QDir target(dir);
    const QStringList names = singleFrameNames(prefix, int(keys.size()));

    QProgressDialog progress("Einzelbilder werden gespeichert …", "Abbrechen",
                             0, int(keys.size()), this);
    progress.setWindowTitle("Exportieren");
    progress.setWindowModality(Qt::WindowModal);

    for (int i = 0; i < keys.size(); ++i)
    {
        progress.setValue(i);
        if (progress.wasCanceled())
        {
            logMessage(QString("Export abgebrochen: %1 von %2 Einzelbildern gespeichert in %3")
                           .arg(i).arg(keys.size()).arg(dir));
            return;
        }
        const QString file = target.filePath(names[i]);
        if (!preparedFrame(keys[i]).save(file, "PNG"))
        {
            progress.reset();
            logMessage("Export fehlgeschlagen: " + file);
            QMessageBox::warning(this, "Export-Fehler", "Konnte nicht speichern:\n" + file);
            return;
        }
    }
    progress.setValue(int(keys.size()));
    logMessage(QString("Exportiert: %1 Einzelbilder nach %2 (%3 … %4)")
                   .arg(QString::number(keys.size()), dir, names.first(), names.last()));
}

void VideoWidget::saveSpriteSheet(const QString &path)
{
    // Nur die ausgewählten Frames kommen ins Sheet
    const QList<int> keys = selectedKeys();
    if (keys.isEmpty()) return;

    const GridDims dims = findOptimalGrid(keys.size());
    const QPixmap grid = composeGrid(keys, dims, gridCellSize(keys, dims), false);

    const QString pathExt = spriteFileName(path);
    if (grid.save(pathExt))
    {
        // QSettings().setValue("save/dir", QFileInfo(path).absolutePath());
        // addToExported(path);
        // addToHistory(QFileInfo(path).absolutePath());
        logMessage("Exportiert: " + pathExt);
    }
    else
    {
        logMessage("Export fehlgeschlagen: " + pathExt);
        QMessageBox::warning(this, "Export-Fehler", "Konnte nicht speichern:\n" + pathExt);
        return;
    }
}

// ─── File open / history ─────────────────────────────────────────────────────

void VideoWidget::openFile()
{
    const QString path = QFileDialog::getOpenFileName(
        this, "Datei öffnen", lastFile(),
        "Videos (*.mp4 *.mov *.avi *.mkv *.gif *.webm);;"
        "Bilder (*.png *.jpg *.jpeg *.bmp *.tif *.tiff *.webp)");
    if (!path.isEmpty()) doDropEvent(path);
}

void VideoWidget::addToHistory(const QString &pathAndUrl, const QPixmap &preview)
{
    if (pathAndUrl.isEmpty()) return; // kein Leereintrag → history/files bleibt lesbares REG_MULTI_SZ
    setLastFile(pathAndUrl); // damit es in "Zuletzt geöffnet" auftaucht
    QSettings s;
    QStringList parts = pathAndUrl.split(","); // Pfad und evtl URL trennen
    QStringList list = s.value("history/files").toStringList();
    list.removeAll(QString()); // evtl. vorhandene Alt-Leereinträge einmalig bereinigen
    int index=list.indexOf(QRegularExpression(parts[0]+".*")); // vorhandenen Eintrag mit gleichem Pfad finden (unabhängig von URL)
    if(index>=0)
    {
        list.removeAt(index); // bereits vorhandenen Eintrag entfernen, damit er weiter vorne landet
    }
    list.prepend(pathAndUrl);
    if (list.size() > 20) list.resize(20);
    s.setValue("history/files", list);

    if (!preview.isNull())
    {
        // Aufrufer liefert bereits einen Frame (z. B. aus onFramesExtracted) → direkt in den Cache.
        // Nur runter-, nie hochskalieren.
        const QPixmap capped = (preview.width() > kPreviewMaxSize || preview.height() > kPreviewMaxSize)
                                   ? preview.scaled(QSize(kPreviewMaxSize, kPreviewMaxSize),
                                                    Qt::KeepAspectRatio, Qt::SmoothTransformation)
                                   : preview;
        m_previewCache.insert(parts[0], capped);
    }
    else if (!m_previewCache.contains(parts[0]))
    {
        enqueuePreviewExtraction(parts[0]);
    }
    rebuildRecentMenu();
}

void VideoWidget::enqueuePreviewExtraction(const QString &path)
{
    if (path.isEmpty() || m_previewCache.contains(path) || m_previewQueue.contains(path))
        return;
    const bool wasIdle = m_previewQueue.isEmpty();
    m_previewQueue.append(path);
    if (wasIdle)
        m_previewExtractor->extractFirstFrame(path, QSize(kPreviewMaxSize, kPreviewMaxSize));
}

void VideoWidget::onPreviewReady(QString sourcePath, QPixmap preview)
{
    m_previewQueue.removeAll(sourcePath);
    if (!preview.isNull())
    {
        m_previewCache.insert(sourcePath, preview);
        rebuildRecentMenu();
    }
    if (!m_previewQueue.isEmpty())
        m_previewExtractor->extractFirstFrame(m_previewQueue.first(),
                                              QSize(kPreviewMaxSize, kPreviewMaxSize));
}


void VideoWidget::rebuildRecentMenu()
{
    m_recentMenu->clear();
    const QStringList hist = QSettings().value("history/files").toStringList();
    if (hist.isEmpty())
    {
        QAction *empty = m_recentMenu->addAction("(leer)");
        empty->setEnabled(false);
        return;
    }
    for (const QString &f : hist)
    {
        const QString filePart = f.split(",").first(); // Pfad und evtl URL trennen
        const QIcon previewIcon(m_previewCache.value(filePart));
        m_recentMenu->addAction(previewIcon,
            QString("%1\t%2").arg(QUrl(filePart).toString(QUrl::RemoveFilename),QFileInfo(filePart).fileName()),
            QKeySequence(),
            [this, f]
            {
                doDropEvent(f);
            });
    }
}

void VideoWidget::resetExportNameForVideo(const QString &path)
{
    const QString base = QFileInfo(path).completeBaseName();
    if (base.isEmpty()) return;
    QSettings s;
    if (s.value("export/subOn", false).toBool())
    {
        s.setValue("export/sub",  base);   // im Subordner-Modus wandert der Name in den Subordner
        s.setValue("export/name", "video");
    }
    else
    {
        s.setValue("export/name", base);
    }
}

void VideoWidget::addToExportHistory(const QString &path)
{
    QSettings s;
    QStringList list = s.value("export/history").toStringList();
    list.removeAll(path); // vorhandenen Eintrag entfernen, damit er wieder nach vorne rutscht
    list.prepend(path);
    if (list.size() > 20) list.resize(20);
    s.setValue("export/history", list);
    rebuildExportMenu();
}

void VideoWidget::rebuildExportMenu()
{
    if (!m_exportMenu) return;
    m_exportMenu->clear();
    const QStringList hist = QSettings().value("export/history").toStringList();
    if (hist.isEmpty())
    {
        QAction *empty = m_exportMenu->addAction("(leer)");
        empty->setEnabled(false);
        return;
    }
    for (const QString &f : hist)
    {
        m_exportMenu->addAction(
            QString("%1\t%2").arg(QFileInfo(f).absolutePath(), QFileInfo(f).fileName()),
            this,
            [this, f]
            {
                doDropEvent(f);
            });
    }
}

// ─── Open with ───────────────────────────────────────────────────────────────

void VideoWidget::openWithExplorer()
{
    if (lastFile().isEmpty())
    {
        QMessageBox::information(this, "Kein Pfad", "Noch kein Speicherpfad bekannt.");
        return;
    }
    const QStringList sl=lastFile().split(",");
    QUrl url(sl.first());
    if(sl.size()>1)
    {
        QDesktopServices::openUrl(QUrl(sl.last()));
        return;
    }
    if(url.isLocalFile())
    {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(sl.first()).absolutePath()));
        return;
    }
    QMessageBox::information(this, "Keine website", "website unbekannt.");
}

void VideoWidget::openWithUrl()
{
    if (lastFile().isEmpty())
    {
        QMessageBox::information(this, "Kein Pfad", "Noch kein Speicherpfad bekannt.");
        return;
    }
    QDesktopServices::openUrl(lastFile());
}

void VideoWidget::openWithXnView()
{
    openWithViewer("viewer/xnview", "XnView-Programmdatei wählen");
}

void VideoWidget::openWithFastStone()
{
    openWithViewer("viewer/faststone", "FastStone-Programmdatei wählen");
}

void VideoWidget::openWithViewer(const QString &settingsKey, const QString &title)
{
    QSettings s;
    QString exe = s.value(settingsKey).toString();
    if (exe.isEmpty() || !QFileInfo::exists(exe))
    {
        exe = QFileDialog::getOpenFileName(
            this, title,
            "C:/Program Files",
            "Ausführbare Dateien (*.exe);;Alle Dateien (*)");
        if (exe.isEmpty()) return;
        s.setValue(settingsKey, exe);
    }
    const QString dir = s.value("save/dir").toString();
    if (dir.isEmpty() || !QDir(dir).exists())
    {
        QMessageBox::information(this, "Kein Pfad", "Noch kein Speicherpfad bekannt.");
        return;
    }
    QProcess::startDetached(exe, { dir });
}

const VideoWidget::Sliders VideoWidget::getSliderValues() const
{
    return {m_rangeSlider->lowerValue(),
            m_rangeSlider->upperValue(),
            m_sortSlider->value()};
}
