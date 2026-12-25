#include "ui/MainWindow.hpp"

#include "core/AiEngine.hpp"
#include "core/BatchProcessor.hpp"
#include "core/DuplicateDetector.hpp"
#include "ui/ComparisonPreviewWidget.hpp"
#include "ui/HistogramWidget.hpp"
#include "ui/Theme.hpp"
#include "ui/ToneCurveWidget.hpp"

#include <QAbstractSpinBox>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QColorDialog>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QImageReader>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QThread>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <QtPrintSupport/QPrinter>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <set>

namespace pixelforge::ui {
namespace {

bool isSupportedInputExtension(const QString& extLower) {
    static const std::set<QString> kSupported = {
        "jpg", "jpeg", "jpe", "png", "webp", "bmp", "tif", "tiff"
    };
    return kSupported.contains(extLower);
}

QString toQString(const std::filesystem::path& path) {
    const auto u8 = path.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(u8.data()),
                             static_cast<qsizetype>(u8.size()));
}

std::filesystem::path toStdPath(const QString& str) {
    const QByteArray utf8 = str.toUtf8();
    return std::filesystem::path(
        reinterpret_cast<const char8_t*>(utf8.constData()),
        reinterpret_cast<const char8_t*>(utf8.constData() + utf8.size()));
}

class WheelGuardFilter : public QObject {
public:
    explicit WheelGuardFilter(QObject* parent = nullptr) : QObject(parent) {}

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Wheel) {
            if (auto* w = qobject_cast<QWidget*>(watched)) {
                // Prevent mouse-wheel scrolling from accidentally mutating controls
                // inside scrollable inspector tabs unless explicitly focused (and never on combos/sliders).
                if (qobject_cast<QComboBox*>(w) || qobject_cast<QSlider*>(w) || !w->hasFocus()) {
                    event->ignore();
                    return true;
                }
            }
        }
        return QObject::eventFilter(watched, event);
    }
};

} // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent) {
    setWindowTitle(tr("Offline C++20 & AI Image Studio"));
    resize(1440, 900);
    setMinimumSize(1080, 700);
    setAcceptDrops(true);

    qRegisterMetaType<core::BatchItemResult>("pixelforge::core::BatchItemResult");
    qRegisterMetaType<core::BatchSummary>("pixelforge::core::BatchSummary");
    qRegisterMetaType<PreviewRenderResult>("pixelforge::ui::PreviewRenderResult");

    previewStageCache_ = std::make_shared<core::ProcessingStageCache>();
    stageCacheMutex_ = std::make_shared<std::mutex>();

    setupToolbar();
    setupUi();
    setupShortcuts();
    installWheelGuard(this);
    uiInitialized_ = true;

    previewDebounceTimer_.setSingleShot(true);
    previewDebounceTimer_.setInterval(120);
    connect(&previewDebounceTimer_, &QTimer::timeout, this, &MainWindow::onRunPreview);
    connect(&previewWatcher_, &QFutureWatcher<PreviewRenderResult>::finished,
            this, &MainWindow::onPreviewFinished);

    watchSettleTimer_.setSingleShot(true);
    watchSettleTimer_.setInterval(450);
    connect(&watchSettleTimer_, &QTimer::timeout, this, &MainWindow::onProcessWatchPending);

    reloadPresetCombo();

    // Restore persistent settings
    QSettings settings;
    if (settings.contains("MainWindow/geometry")) {
        restoreGeometry(settings.value("MainWindow/geometry").toByteArray());
    }
    darkThemeEnabled_ = settings.value("MainWindow/darkTheme", true).toBool();
    if (auto* qapp = qobject_cast<QApplication*>(QCoreApplication::instance())) {
        if (darkThemeEnabled_) applyModernDarkTheme(*qapp);
        else applyCleanLightTheme(*qapp);
    }
    if (themeToggleAction_) {
        themeToggleAction_->setText(darkThemeEnabled_ ? tr("Light Theme") : tr("Dark Theme"));
    }

    outputDirEdit_->setText(settings.value("LastOutputDir", QString()).toString());
    // Always open with clean neutral defaults (no silent background upscaling/redaction/resize)
    applyOptionsToUi(core::ProcessingOptions{});

    onFormatChanged();
    onResizeModeChanged();
    updateSectionEnabledStates();
    lastCommittedSnapshot_ = EditorSnapshot{
        collectOptions(), redactionBoxes_, eraseStrokes_, perspectiveCorners_};
    updateUndoRedoActions();
    statusBar()->showMessage(tr("Ready • Clean defaults active • Add/drop/paste (Ctrl+V) images • Hold Space to peek original."));
}

MainWindow::~MainWindow() {
    if (activePreviewCancel_) {
        activePreviewCancel_->store(true, std::memory_order_relaxed);
    }
    if (previewWatcher_.isRunning()) {
        previewWatcher_.waitForFinished();
    }
    if (batchThread_) {
        if (batchWorker_) {
            batchWorker_->requestCancel();
        }
        batchThread_->quit();
        batchThread_->wait();
    }
}

void MainWindow::setupToolbar() {
    auto* toolbar = addToolBar(tr("Main Toolbar"));
    toolbar->setMovable(false);

    auto* addFilesAct = toolbar->addAction(tr("+ Add Images"));
    addFilesAct->setToolTip(tr("Add images (Ctrl+O)"));
    connect(addFilesAct, &QAction::triggered, this, &MainWindow::onAddFiles);

    auto* addFolderAct = toolbar->addAction(tr("+ Add Folder"));
    addFolderAct->setToolTip(tr("Add folder recursively (Ctrl+Shift+O)"));
    connect(addFolderAct, &QAction::triggered, this, &MainWindow::onAddFolder);

    auto* outFolderAct = toolbar->addAction(tr("Output Folder"));
    connect(outFolderAct, &QAction::triggered, this, &MainWindow::onBrowseOutputDir);

    toolbar->addSeparator();

    undoAction_ = toolbar->addAction(tr("Undo"));
    undoAction_->setToolTip(tr("Undo last edit (Ctrl+Z)"));
    undoAction_->setEnabled(false);
    connect(undoAction_, &QAction::triggered, this, &MainWindow::onUndo);

    redoAction_ = toolbar->addAction(tr("Redo"));
    redoAction_->setToolTip(tr("Redo edit (Ctrl+Y)"));
    redoAction_->setEnabled(false);
    connect(redoAction_, &QAction::triggered, this, &MainWindow::onRedo);

    toolbar->addSeparator();

    auto* compareFmtAct = toolbar->addAction(tr("Compare Formats"));
    compareFmtAct->setToolTip(tr("Benchmark JPEG vs PNG vs WebP side-by-side"));
    connect(compareFmtAct, &QAction::triggered, this, &MainWindow::onCompareFormats);

    watchFolderAction_ = toolbar->addAction(tr("Watch Folder"));
    watchFolderAction_->setCheckable(true);
    watchFolderAction_->setToolTip(tr("Auto-process new images dropped into a watched folder"));
    connect(watchFolderAction_, &QAction::toggled, this, &MainWindow::onToggleWatchFolder);

    auto* resetAct = toolbar->addAction(tr("Reset All"));
    connect(resetAct, &QAction::triggered, this, &MainWindow::onResetAllOptions);

    auto* saveProjAct = toolbar->addAction(tr("Save .pxf"));
    saveProjAct->setToolTip(tr("Save non-destructive project (.pxf)"));
    connect(saveProjAct, &QAction::triggered, this, &MainWindow::onSaveProject);

    auto* loadProjAct = toolbar->addAction(tr("Open .pxf"));
    loadProjAct->setToolTip(tr("Load project (.pxf)"));
    connect(loadProjAct, &QAction::triggered, this, &MainWindow::onLoadProject);

    themeToggleAction_ = toolbar->addAction(tr("Light Theme"));
    themeToggleAction_->setToolTip(tr("Switch between Dark and Clean Light workspace theme"));
    connect(themeToggleAction_, &QAction::triggered, this, &MainWindow::onToggleTheme);

    auto* aboutAct = toolbar->addAction(tr("About"));
    aboutAct->setToolTip(tr("About PixelForge Pro & Keyboard Shortcuts (F1)"));
    connect(aboutAct, &QAction::triggered, this, &MainWindow::onShowAbout);
}

void MainWindow::setupShortcuts() {
    auto* openSc = new QShortcut(QKeySequence::Open, this);
    connect(openSc, &QShortcut::activated, this, &MainWindow::onAddFiles);

    auto* openDirSc = new QShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O), this);
    connect(openDirSc, &QShortcut::activated, this, &MainWindow::onAddFolder);

    auto* saveSc = new QShortcut(QKeySequence::Save, this);
    connect(saveSc, &QShortcut::activated, this, &MainWindow::onSaveCurrent);

    auto* saveAsSc = new QShortcut(QKeySequence::SaveAs, this);
    connect(saveAsSc, &QShortcut::activated, this, &MainWindow::onSaveAsCurrent);

    auto* batchSc = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_B), this);
    connect(batchSc, &QShortcut::activated, this, &MainWindow::onStartBatch);

    auto* undoSc = new QShortcut(QKeySequence::Undo, this);
    connect(undoSc, &QShortcut::activated, this, &MainWindow::onUndo);

    auto* redoSc = new QShortcut(QKeySequence::Redo, this);
    connect(redoSc, &QShortcut::activated, this, &MainWindow::onRedo);

    auto* pasteSc = new QShortcut(QKeySequence::Paste, this);
    connect(pasteSc, &QShortcut::activated, this, [this]() {
        if (!qobject_cast<QLineEdit*>(focusWidget())) onPasteFromClipboard();
    });

    auto* copySc = new QShortcut(QKeySequence::Copy, this);
    connect(copySc, &QShortcut::activated, this, [this]() {
        if (!qobject_cast<QLineEdit*>(focusWidget())) onCopyProcessedToClipboard();
    });

    auto* eraseSc = new QShortcut(QKeySequence(Qt::Key_E), this);
    connect(eraseSc, &QShortcut::activated, this, [this]() {
        if (!qobject_cast<QLineEdit*>(focusWidget()) && eraseToolAction_) eraseToolAction_->toggle();
    });

    auto* perspSc = new QShortcut(QKeySequence(Qt::Key_P), this);
    connect(perspSc, &QShortcut::activated, this, [this]() {
        if (!qobject_cast<QLineEdit*>(focusWidget()) && perspectiveToolAction_) perspectiveToolAction_->toggle();
    });

    auto* cropSc = new QShortcut(QKeySequence(Qt::Key_C), this);
    connect(cropSc, &QShortcut::activated, this, [this]() {
        if (!qobject_cast<QLineEdit*>(focusWidget())) {
            cropToolAction_->toggle();
        }
    });

    auto* redactSc = new QShortcut(QKeySequence(Qt::Key_R), this);
    connect(redactSc, &QShortcut::activated, this, [this]() {
        if (!qobject_cast<QLineEdit*>(focusWidget())) {
            redactToolAction_->toggle();
        }
    });

    auto* helpSc = new QShortcut(QKeySequence::HelpContents, this);
    connect(helpSc, &QShortcut::activated, this, &MainWindow::onShowAbout);

    auto* fitSc = new QShortcut(QKeySequence(Qt::Key_0), this);
    connect(fitSc, &QShortcut::activated, this, [this]() {
        if (!qobject_cast<QLineEdit*>(focusWidget()) && !qobject_cast<QSpinBox*>(focusWidget())) {
            previewWidget_->setZoomFit();
        }
    });

    auto* oneToOneSc = new QShortcut(QKeySequence(Qt::Key_1), this);
    connect(oneToOneSc, &QShortcut::activated, this, [this]() {
        if (!qobject_cast<QLineEdit*>(focusWidget()) && !qobject_cast<QSpinBox*>(focusWidget())) {
            previewWidget_->setZoomActual();
        }
    });

    auto* delSc = new QShortcut(QKeySequence(Qt::Key_Delete), queueList_);
    delSc->setContext(Qt::WidgetShortcut);
    connect(delSc, &QShortcut::activated, this, &MainWindow::onRemoveSelected);
}

void MainWindow::setupUi() {
    auto* central = new QWidget(this);
    setCentralWidget(central);

    auto* rootLayout = new QHBoxLayout(central);
    rootLayout->setContentsMargins(10, 10, 10, 10);
    rootLayout->setSpacing(10);

    auto* splitter = new QSplitter(Qt::Horizontal, central);
    rootLayout->addWidget(splitter);

    // =========================================================================
    // LEFT PANEL: Batch Queue & Privacy Inspector Card
    // =========================================================================
    auto* leftPanel = new QWidget(splitter);
    leftPanel->setMinimumWidth(260);
    leftPanel->setMaximumWidth(370);
    auto* leftLayout = new QVBoxLayout(leftPanel);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(8);

    auto* queueHeaderLayout = new QHBoxLayout();
    auto* queueTitle = new QLabel(tr("Image Queue"));
    queueTitle->setObjectName("SectionTitle");
    queueCountLabel_ = new QLabel(tr("0 files"));
    queueCountLabel_->setObjectName("MutedLabel");
    queueHeaderLayout->addWidget(queueTitle);
    queueHeaderLayout->addStretch();
    queueHeaderLayout->addWidget(queueCountLabel_);
    leftLayout->addLayout(queueHeaderLayout);

    queueList_ = new QListWidget(leftPanel);
    queueList_->setSelectionMode(QAbstractItemView::SingleSelection);
    queueList_->setIconSize(QSize(40, 40));
    connect(queueList_, &QListWidget::currentRowChanged,
            this, &MainWindow::onQueueSelectionChanged);
    connect(queueList_, &QListWidget::itemChanged,
            this, &MainWindow::onQueueItemChanged);
    leftLayout->addWidget(queueList_, 1);

    auto* queueCheckRow = new QHBoxLayout();
    auto* selectAllQueueBtn = new QPushButton(tr("All"));
    auto* selectNoneQueueBtn = new QPushButton(tr("None"));
    auto* pasteBtn = new QPushButton(tr("Paste (Ctrl+V)"));
    connect(selectAllQueueBtn, &QPushButton::clicked, this, [this]() {
        const QSignalBlocker b(queueList_);
        for (int i = 0; i < queueList_->count(); ++i) queueList_->item(i)->setCheckState(Qt::Checked);
        updateCheckedBatchCount();
    });
    connect(selectNoneQueueBtn, &QPushButton::clicked, this, [this]() {
        const QSignalBlocker b(queueList_);
        for (int i = 0; i < queueList_->count(); ++i) queueList_->item(i)->setCheckState(Qt::Unchecked);
        updateCheckedBatchCount();
    });
    connect(pasteBtn, &QPushButton::clicked, this, &MainWindow::onPasteFromClipboard);
    queueCheckRow->addWidget(selectAllQueueBtn);
    queueCheckRow->addWidget(selectNoneQueueBtn);
    queueCheckRow->addWidget(pasteBtn, 1);
    leftLayout->addLayout(queueCheckRow);

    auto* queueBtnRow = new QHBoxLayout();
    auto* addBtn = new QPushButton(tr("Add..."));
    auto* removeBtn = new QPushButton(tr("Remove"));
    auto* clearBtn = new QPushButton(tr("Clear"));
    connect(addBtn, &QPushButton::clicked, this, &MainWindow::onAddFiles);
    connect(removeBtn, &QPushButton::clicked, this, &MainWindow::onRemoveSelected);
    connect(clearBtn, &QPushButton::clicked, this, &MainWindow::onClearQueue);
    queueBtnRow->addWidget(addBtn);
    queueBtnRow->addWidget(removeBtn);
    queueBtnRow->addWidget(clearBtn);
    leftLayout->addLayout(queueBtnRow);

    findDuplicatesBtn_ = new QPushButton(tr("Find Duplicate Photos (dHash)"));
    findDuplicatesBtn_->setEnabled(false);
    connect(findDuplicatesBtn_, &QPushButton::clicked, this, &MainWindow::onFindDuplicates);
    leftLayout->addWidget(findDuplicatesBtn_);

    auto* infoCard = new QFrame(leftPanel);
    infoCard->setObjectName("CardFrame");
    auto* infoCardLayout = new QVBoxLayout(infoCard);
    infoCardLayout->setContentsMargins(10, 10, 10, 10);
    infoCardLayout->setSpacing(5);
    auto* infoTitle = new QLabel(tr("Source & Privacy Inspector"));
    infoTitle->setObjectName("SectionTitle");
    sourceInfoLabel_ = new QLabel(tr("No image selected"));
    sourceInfoLabel_->setWordWrap(true);
    sourceInfoLabel_->setObjectName("MutedLabel");
    privacyRiskLabel_ = new QLabel();
    privacyRiskLabel_->setWordWrap(true);
    privacyRiskLabel_->setVisible(false);
    infoCardLayout->addWidget(infoTitle);
    infoCardLayout->addWidget(sourceInfoLabel_);
    infoCardLayout->addWidget(privacyRiskLabel_);
    leftLayout->addWidget(infoCard);

    // =========================================================================
    // CENTER PANEL: Canvas Bar + Before/After Preview + Live Progress + 2-Row Telemetry
    // =========================================================================
    auto* centerPanel = new QWidget(splitter);
    auto* centerLayout = new QVBoxLayout(centerPanel);
    centerLayout->setContentsMargins(0, 0, 0, 0);
    centerLayout->setSpacing(6);

    auto* canvasBar = new QToolBar(centerPanel);
    canvasBar->setMovable(false);
    auto* canvasBar2 = new QToolBar(centerPanel);
    canvasBar2->setMovable(false);

    auto clearCanvasEditTools = [this]() {
        const std::array<QAction*, 4> acts{cropToolAction_, redactToolAction_, eraseToolAction_, perspectiveToolAction_};
        for (auto* a : acts) {
            if (a && a->isChecked()) {
                a->setChecked(false);
            }
        }
    };

    auto syncCanvasToolButtons = [this](QAction* activeAct) {
        const std::array<QAction*, 4> acts{cropToolAction_, redactToolAction_, eraseToolAction_, perspectiveToolAction_};
        for (auto* a : acts) {
            if (a && a != activeAct && a->isChecked()) {
                const QSignalBlocker b(a);
                a->setChecked(false);
            }
        }
        if (activeAct && peekOriginalAction_ && peekOriginalAction_->isChecked()) {
            const QSignalBlocker b(peekOriginalAction_);
            peekOriginalAction_->setChecked(false);
            previewWidget_->setPeekOriginal(false);
        }
        if (cropToolBtn_) { const QSignalBlocker b(cropToolBtn_); cropToolBtn_->setChecked(cropToolAction_ && cropToolAction_->isChecked()); }
        if (redactDrawBtn_) { const QSignalBlocker b(redactDrawBtn_); redactDrawBtn_->setChecked(redactToolAction_ && redactToolAction_->isChecked()); }
        if (eraseToolBtn_) { const QSignalBlocker b(eraseToolBtn_); eraseToolBtn_->setChecked(eraseToolAction_ && eraseToolAction_->isChecked()); }
        if (perspectiveToolBtn_) { const QSignalBlocker b(perspectiveToolBtn_); perspectiveToolBtn_->setChecked(perspectiveToolAction_ && perspectiveToolAction_->isChecked()); }
    };

    auto* compareGroup = new QActionGroup(this);
    splitModeAction_ = canvasBar->addAction(tr("Split"));
    splitModeAction_->setCheckable(true);
    splitModeAction_->setChecked(true);
    splitModeAction_->setToolTip(tr("Drag vertical divider: Left = Before (Original), Right = After (Edited)"));
    compareGroup->addAction(splitModeAction_);

    sideBySideAction_ = canvasBar->addAction(tr("Side-by-Side"));
    sideBySideAction_->setCheckable(true);
    sideBySideAction_->setToolTip(tr("Show Original (Left) and Edited (Right) side-by-side"));
    compareGroup->addAction(sideBySideAction_);

    connect(splitModeAction_, &QAction::triggered, this, [this, clearCanvasEditTools]() {
        clearCanvasEditTools();
        if (peekOriginalAction_ && peekOriginalAction_->isChecked()) {
            const QSignalBlocker b(peekOriginalAction_);
            peekOriginalAction_->setChecked(false);
            previewWidget_->setPeekOriginal(false);
        }
        previewWidget_->setCompareMode(CompareMode::SplitSlider);
    });
    connect(sideBySideAction_, &QAction::triggered, this, [this, clearCanvasEditTools]() {
        clearCanvasEditTools();
        if (peekOriginalAction_ && peekOriginalAction_->isChecked()) {
            const QSignalBlocker b(peekOriginalAction_);
            peekOriginalAction_->setChecked(false);
            previewWidget_->setPeekOriginal(false);
        }
        previewWidget_->setCompareMode(CompareMode::SideBySide);
    });

    peekOriginalAction_ = canvasBar->addAction(tr("Peek Original"));
    peekOriginalAction_->setCheckable(true);
    peekOriginalAction_->setToolTip(tr("Temporarily show original image (or hold Space)"));
    connect(peekOriginalAction_, &QAction::toggled, this, [this, clearCanvasEditTools](bool checked) {
        if (checked) {
            clearCanvasEditTools();
        }
        previewWidget_->setPeekOriginal(checked);
    });

    canvasBar->addSeparator();

    cropToolAction_ = canvasBar->addAction(tr("Crop (C)"));
    cropToolAction_->setCheckable(true);
    cropToolAction_->setToolTip(tr("Interactive crop mode (C)"));
    connect(cropToolAction_, &QAction::toggled, this, [this, syncCanvasToolButtons](bool checked) {
        if (checked) syncCanvasToolButtons(cropToolAction_);
        else syncCanvasToolButtons(nullptr);
        previewWidget_->setCropMode(checked);
    });

    redactToolAction_ = canvasBar->addAction(tr("Redact (R)"));
    redactToolAction_->setCheckable(true);
    redactToolAction_->setToolTip(tr("Draw privacy blur/pixelate boxes (R)"));
    connect(redactToolAction_, &QAction::toggled, this, [this, syncCanvasToolButtons](bool checked) {
        if (checked) syncCanvasToolButtons(redactToolAction_);
        else syncCanvasToolButtons(nullptr);
        previewWidget_->setRedactMode(checked);
    });

    eraseToolAction_ = canvasBar->addAction(tr("Eraser (E)"));
    eraseToolAction_->setCheckable(true);
    eraseToolAction_->setToolTip(tr("Magic Spot Healing & Object Eraser Brush (E)"));
    connect(eraseToolAction_, &QAction::toggled, this, [this, syncCanvasToolButtons](bool checked) {
        if (checked) syncCanvasToolButtons(eraseToolAction_);
        else syncCanvasToolButtons(nullptr);
        previewWidget_->setEraseMode(checked);
    });

    perspectiveToolAction_ = canvasBar2->addAction(tr("Perspective (P)"));
    perspectiveToolAction_->setCheckable(true);
    perspectiveToolAction_->setToolTip(tr("4-Corner Document / Sign Deskew (P)"));
    connect(perspectiveToolAction_, &QAction::toggled, this, [this, syncCanvasToolButtons](bool checked) {
        if (checked) syncCanvasToolButtons(perspectiveToolAction_);
        else syncCanvasToolButtons(nullptr);
        previewWidget_->setPerspectiveMode(checked);
    });

    gridOverlayAction_ = canvasBar2->addAction(tr("Grid"));
    gridOverlayAction_->setCheckable(true);
    gridOverlayAction_->setToolTip(tr("Toggle Rule-of-Thirds alignment grid"));
    connect(gridOverlayAction_, &QAction::toggled, this, [this](bool checked) {
        previewWidget_->setGridOverlay(checked);
    });

    auto* copyOutAct = canvasBar2->addAction(tr("Copy Result"));
    copyOutAct->setToolTip(tr("Copy processed image to clipboard (Ctrl+C)"));
    connect(copyOutAct, &QAction::triggered, this, &MainWindow::onCopyProcessedToClipboard);

    canvasBar2->addSeparator();

    auto* zoomOutAct = canvasBar2->addAction(tr("Zoom -"));
    zoomOutAct->setToolTip(tr("Zoom out"));
    connect(zoomOutAct, &QAction::triggered, this, [this]() {
        previewWidget_->zoomBy(1.0 / 1.2);
    });
    auto* zoomFitAct = canvasBar2->addAction(tr("Fit"));
    zoomFitAct->setToolTip(tr("Fit image to canvas (0)"));
    connect(zoomFitAct, &QAction::triggered, this, [this]() {
        previewWidget_->setZoomFit();
    });
    auto* zoom100Act = canvasBar2->addAction(tr("100%"));
    zoom100Act->setToolTip(tr("Actual pixel size (1)"));
    connect(zoom100Act, &QAction::triggered, this, [this]() {
        previewWidget_->setZoomActual();
    });
    auto* zoomInAct = canvasBar2->addAction(tr("Zoom +"));
    zoomInAct->setToolTip(tr("Zoom in"));
    connect(zoomInAct, &QAction::triggered, this, [this]() {
        previewWidget_->zoomBy(1.2);
    });

    centerLayout->addWidget(canvasBar);
    centerLayout->addWidget(canvasBar2);

    previewWidget_ = new ComparisonPreviewWidget(centerPanel);
    connect(previewWidget_, &ComparisonPreviewWidget::cropRectEdited,
            this, &MainWindow::onPreviewCropEdited);
    connect(previewWidget_, &ComparisonPreviewWidget::redactionBoxesChanged,
            this, &MainWindow::onRedactionBoxesEdited);
    connect(previewWidget_, &ComparisonPreviewWidget::eraseStrokesChanged,
            this, &MainWindow::onEraseStrokesEdited);
    connect(previewWidget_, &ComparisonPreviewWidget::perspectiveCornersChanged,
            this, &MainWindow::onPerspectiveCornersEdited);
    connect(previewWidget_, &ComparisonPreviewWidget::filesDropped,
            this, &MainWindow::addPathsToQueue);
    centerLayout->addWidget(previewWidget_, 1);

    // Real-time preview progress strip (visible while rendering heavy AI / denoise previews)
    auto* previewProgRow = new QHBoxLayout();
    previewProgRow->setContentsMargins(2, 0, 2, 0);
    previewStageLabel_ = new QLabel();
    previewStageLabel_->setObjectName("MutedLabel");
    previewStageLabel_->setVisible(false);
    previewProgressBar_ = new QProgressBar();
    previewProgressBar_->setRange(0, 100);
    previewProgressBar_->setMaximumHeight(12);
    previewProgressBar_->setTextVisible(false);
    previewProgressBar_->setVisible(false);
    previewProgRow->addWidget(previewStageLabel_);
    previewProgRow->addWidget(previewProgressBar_, 1);
    centerLayout->addLayout(previewProgRow);

    // 2-row non-clipping Telemetry Card
    auto* statsCard = new QFrame(centerPanel);
    statsCard->setObjectName("CardFrame");
    auto* statsOuter = new QVBoxLayout(statsCard);
    statsOuter->setContentsMargins(12, 8, 12, 8);
    statsOuter->setSpacing(6);

    auto* row1 = new QHBoxLayout();
    row1->setSpacing(8);
    originalStatsLabel_ = new QLabel(tr("Original: —"));
    auto* arrowLabel = new QLabel(tr("→"));
    arrowLabel->setStyleSheet("color: #4F8EF7; font-weight: bold; font-size: 14px;");
    processedStatsLabel_ = new QLabel(tr("Output: —"));
    row1->addWidget(originalStatsLabel_);
    row1->addWidget(arrowLabel);
    row1->addWidget(processedStatsLabel_);
    row1->addStretch();

    auto* row2 = new QHBoxLayout();
    row2->setSpacing(8);
    targetSizeBadgeLabel_ = new QLabel();
    targetSizeBadgeLabel_->setVisible(false);
    ssimBadgeLabel_ = new QLabel();
    ssimBadgeLabel_->setVisible(false);
    metadataBadgeLabel_ = new QLabel();
    savingsBadgeLabel_ = new QLabel();
    row2->addWidget(savingsBadgeLabel_);
    row2->addWidget(ssimBadgeLabel_);
    row2->addWidget(metadataBadgeLabel_);
    row2->addWidget(targetSizeBadgeLabel_);
    row2->addStretch();

    statsOuter->addLayout(row1);
    statsOuter->addLayout(row2);
    centerLayout->addWidget(statsCard);

    // =========================================================================
    // RIGHT PANEL: Preset Bar + Tabbed Pro Inspector + Actions
    // =========================================================================
    auto* rightPanel = new QWidget(splitter);
    rightPanel->setMinimumWidth(375);
    rightPanel->setMaximumWidth(470);
    auto* rightLayout = new QVBoxLayout(rightPanel);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(8);

    // --- Preset Bar ---
    auto* presetCard = new QFrame(rightPanel);
    presetCard->setObjectName("CardFrame");
    auto* presetLayout = new QVBoxLayout(presetCard);
    presetLayout->setContentsMargins(10, 8, 10, 8);
    presetLayout->setSpacing(6);

    auto* presetTitle = new QLabel(tr("Workflow Preset"));
    presetTitle->setObjectName("SectionTitle");
    presetLayout->addWidget(presetTitle);

    auto* presetRow = new QHBoxLayout();
    presetCombo_ = new QComboBox();
    connect(presetCombo_, &QComboBox::currentIndexChanged,
            this, &MainWindow::onPresetSelected);
    auto* savePresetBtn = new QPushButton(tr("Save..."));
    savePresetBtn->setToolTip(tr("Save current settings as a custom preset"));
    connect(savePresetBtn, &QPushButton::clicked, this, &MainWindow::onSavePreset);
    deletePresetBtn_ = new QPushButton(tr("Del"));
    deletePresetBtn_->setEnabled(false);
    connect(deletePresetBtn_, &QPushButton::clicked, this, &MainWindow::onDeletePreset);

    presetRow->addWidget(presetCombo_, 1);
    presetRow->addWidget(savePresetBtn);
    presetRow->addWidget(deletePresetBtn_);
    presetLayout->addLayout(presetRow);
    rightLayout->addWidget(presetCard);

    // --- Tabbed Inspector ---
    inspectorTabs_ = new QTabWidget(rightPanel);
    rightLayout->addWidget(inspectorTabs_, 1);

    // TAB 1: EXPORT & SIZE
    auto* exportScroll = new QScrollArea();
    exportScroll->setWidgetResizable(true);
    exportScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* exportTab = new QWidget();
    auto* exportTabLayout = new QVBoxLayout(exportTab);
    exportTabLayout->setContentsMargins(10, 10, 10, 10);
    exportTabLayout->setSpacing(10);

    auto* formatGroup = new QGroupBox(tr("Format && Compression"), exportTab);
    auto* formatForm = new QFormLayout(formatGroup);
    formatForm->setSpacing(8);

    formatCombo_ = new QComboBox();
    formatCombo_->addItem(tr("Keep Original"), static_cast<int>(core::ImageFormat::Original));
    formatCombo_->addItem(tr("JPEG (.jpg)"), static_cast<int>(core::ImageFormat::Jpeg));
    formatCombo_->addItem(tr("PNG (.png)"), static_cast<int>(core::ImageFormat::Png));
    formatCombo_->addItem(tr("WebP (.webp)"), static_cast<int>(core::ImageFormat::WebP));
    connect(formatCombo_, &QComboBox::currentIndexChanged, this, &MainWindow::onFormatChanged);
    formatForm->addRow(tr("Format:"), formatCombo_);

    targetSizeCheck_ = new QCheckBox(tr("Target Max File Size (Auto-Quality)"));
    connect(targetSizeCheck_, &QCheckBox::toggled, this, &MainWindow::onTargetSizeToggled);
    formatForm->addRow(targetSizeCheck_);

    auto* targetHint = new QLabel(tr("Automatically finds highest quality under your KB limit."));
    targetHint->setObjectName("MutedLabel");
    targetHint->setWordWrap(true);
    formatForm->addRow(targetHint);

    auto* targetSizeRow = new QHBoxLayout();
    targetSizeKbSpin_ = new QSpinBox();
    targetSizeKbSpin_->setRange(10, 50000);
    targetSizeKbSpin_->setValue(250);
    targetSizeKbSpin_->setSuffix(" KB");
    connect(targetSizeKbSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);

    targetAutoScaleCheck_ = new QCheckBox(tr("Auto-downscale if needed"));
    targetAutoScaleCheck_->setChecked(true);
    connect(targetAutoScaleCheck_, &QCheckBox::toggled, this, &MainWindow::onOptionsChanged);
    targetSizeRow->addWidget(targetSizeKbSpin_);
    targetSizeRow->addWidget(targetAutoScaleCheck_);
    formatForm->addRow(tr("Limit:"), targetSizeRow);

    auto* qualityRow = new QHBoxLayout();
    qualitySlider_ = new QSlider(Qt::Horizontal);
    qualitySlider_->setRange(1, 100);
    qualitySlider_->setValue(85);
    qualitySpin_ = new QSpinBox();
    qualitySpin_->setRange(1, 100);
    qualitySpin_->setValue(85);
    qualitySpin_->setSuffix("%");
    connect(qualitySlider_, &QSlider::valueChanged, qualitySpin_, &QSpinBox::setValue);
    connect(qualitySpin_, &QSpinBox::valueChanged, qualitySlider_, &QSlider::setValue);
    connect(qualitySpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    qualityRow->addWidget(qualitySlider_, 1);
    qualityRow->addWidget(qualitySpin_);
    formatForm->addRow(tr("Quality:"), qualityRow);

    webpLosslessCheck_ = new QCheckBox(tr("Lossless WebP"));
    connect(webpLosslessCheck_, &QCheckBox::toggled, this, &MainWindow::onFormatChanged);
    formatForm->addRow(QString(), webpLosslessCheck_);

    jpegOptimizeCheck_ = new QCheckBox(tr("Optimize JPEG Huffman tables (smaller, lossless)"));
    jpegOptimizeCheck_->setChecked(true);
    connect(jpegOptimizeCheck_, &QCheckBox::toggled, this, &MainWindow::onOptionsChanged);
    formatForm->addRow(QString(), jpegOptimizeCheck_);

    jpegProgressiveCheck_ = new QCheckBox(tr("Progressive JPEG (faster web loading)"));
    jpegProgressiveCheck_->setChecked(true);
    connect(jpegProgressiveCheck_, &QCheckBox::toggled, this, &MainWindow::onOptionsChanged);
    formatForm->addRow(QString(), jpegProgressiveCheck_);

    pngCompSpin_ = new QSpinBox();
    pngCompSpin_->setRange(0, 9);
    pngCompSpin_->setValue(6);
    connect(pngCompSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    formatForm->addRow(tr("PNG Level:"), pngCompSpin_);

    exportTabLayout->addWidget(formatGroup);

    auto* privacyGroup = new QGroupBox(tr("Privacy && Output Destination"), exportTab);
    auto* privacyLayout = new QVBoxLayout(privacyGroup);
    privacyLayout->setSpacing(8);

    stripExifCheck_ = new QCheckBox(tr("Strip EXIF, GPS, Camera && XMP metadata"));
    stripExifCheck_->setChecked(true);
    connect(stripExifCheck_, &QCheckBox::toggled, this, &MainWindow::onOptionsChanged);
    privacyLayout->addWidget(stripExifCheck_);

    auto* outDirRow = new QHBoxLayout();
    outputDirEdit_ = new QLineEdit();
    outputDirEdit_->setPlaceholderText(tr("Default: <source>/pixelforge_output"));
    auto* browseOutBtn = new QPushButton(tr("Browse..."));
    connect(browseOutBtn, &QPushButton::clicked, this, &MainWindow::onBrowseOutputDir);
    outDirRow->addWidget(outputDirEdit_, 1);
    outDirRow->addWidget(browseOutBtn);
    privacyLayout->addWidget(new QLabel(tr("Output Folder:")));
    privacyLayout->addLayout(outDirRow);

    auto* suffixRow = new QHBoxLayout();
    suffixEdit_ = new QLineEdit("_processed");
    suffixRow->addWidget(new QLabel(tr("Collision Suffix:")));
    suffixRow->addWidget(suffixEdit_, 1);
    privacyLayout->addLayout(suffixRow);

    auto* namingRow = new QHBoxLayout();
    namingTemplateEdit_ = new QLineEdit("{name}{suffix}");
    namingTemplateEdit_->setToolTip(tr("Tokens: {name}, {suffix}, {w}, {h}, {fmt}, {idx}"));
    namingRow->addWidget(new QLabel(tr("Naming Pattern:")));
    namingRow->addWidget(namingTemplateEdit_, 1);
    privacyLayout->addLayout(namingRow);

    auto* safetyNote = new QLabel(tr("Safety: Original images are never overwritten."));
    safetyNote->setObjectName("MutedLabel");
    privacyLayout->addWidget(safetyNote);

    exportTabLayout->addWidget(privacyGroup);
    exportTabLayout->addStretch();
    exportScroll->setWidget(exportTab);
    inspectorTabs_->addTab(exportScroll, tr("Export"));

    // TAB 2: ENHANCE, CUTOUT & PRIVACY REDACT
    auto* enhanceScroll = new QScrollArea();
    enhanceScroll->setWidgetResizable(true);
    enhanceScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* enhanceTab = new QWidget();
    auto* enhanceTabLayout = new QVBoxLayout(enhanceTab);
    enhanceTabLayout->setContentsMargins(10, 10, 10, 10);
    enhanceTabLayout->setSpacing(10);

    auto* toneGroup = new QGroupBox(tr("Studio Color, Curves, Unblur && Filters"), enhanceTab);
    auto* toneForm = new QFormLayout(toneGroup);
    toneForm->setSpacing(7);

    histogramWidget_ = new HistogramWidget(enhanceTab);
    enhanceTabLayout->addWidget(histogramWidget_);

    auto* autoRow = new QHBoxLayout();
    autoEnhanceCheck_ = new QCheckBox(tr("1-Click Auto-Enhance (WB + CLAHE)"));
    connect(autoEnhanceCheck_, &QCheckBox::toggled, this, &MainWindow::onOptionsChanged);
    auto* resetToneBtn = new QPushButton(tr("Reset Tone"));
    connect(resetToneBtn, &QPushButton::clicked, this, &MainWindow::onResetEnhance);
    autoRow->addWidget(autoEnhanceCheck_, 1);
    autoRow->addWidget(resetToneBtn);
    toneForm->addRow(autoRow);

    filterCombo_ = new QComboBox();
    filterCombo_->addItem(tr("None (Natural)"), static_cast<int>(core::PhotoFilter::None));
    filterCombo_->addItem(tr("Vivid Studio"), static_cast<int>(core::PhotoFilter::VividStudio));
    filterCombo_->addItem(tr("Golden Hour"), static_cast<int>(core::PhotoFilter::GoldenHour));
    filterCombo_->addItem(tr("Teal & Orange (Cinema)"), static_cast<int>(core::PhotoFilter::TealOrange));
    filterCombo_->addItem(tr("Matte Film"), static_cast<int>(core::PhotoFilter::MatteFilm));
    filterCombo_->addItem(tr("Moody Dark"), static_cast<int>(core::PhotoFilter::MoodyDark));
    filterCombo_->addItem(tr("Crisp B&W"), static_cast<int>(core::PhotoFilter::CrispBW));
    filterCombo_->addItem(tr("High-Contrast Noir"), static_cast<int>(core::PhotoFilter::NoirBW));
    filterCombo_->addItem(tr("Soft Pastel"), static_cast<int>(core::PhotoFilter::SoftPastel));
    filterCombo_->addItem(tr("Cyber Neon"), static_cast<int>(core::PhotoFilter::CyberNeon));
    filterCombo_->addItem(tr("Portra Warm Film"), static_cast<int>(core::PhotoFilter::PortraWarm));
    filterCombo_->addItem(tr("Vintage Sepia"), static_cast<int>(core::PhotoFilter::VintageSepia));
    filterCombo_->addItem(tr("TikTok Crisp Pop"), static_cast<int>(core::PhotoFilter::TikTokPop));
    connect(filterCombo_, &QComboBox::currentIndexChanged, this, &MainWindow::onOptionsChanged);
    toneForm->addRow(tr("Color Filter:"), filterCombo_);

    filterIntensitySpin_ = new QSpinBox();
    filterIntensitySpin_->setRange(0, 100);
    filterIntensitySpin_->setValue(80);
    filterIntensitySpin_->setSuffix("%");
    connect(filterIntensitySpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    toneForm->addRow(tr("Filter Mix:"), filterIntensitySpin_);

    exposureSpin_ = new QDoubleSpinBox();
    exposureSpin_->setRange(-2.0, 2.0);
    exposureSpin_->setSingleStep(0.1);
    exposureSpin_->setDecimals(1);
    exposureSpin_->setSuffix(" EV");
    connect(exposureSpin_, &QDoubleSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    toneForm->addRow(tr("Exposure:"), exposureSpin_);

    contrastSpin_ = new QSpinBox();
    contrastSpin_->setRange(-50, 50);
    connect(contrastSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    toneForm->addRow(tr("Contrast:"), contrastSpin_);

    highlightsSpin_ = new QSpinBox();
    highlightsSpin_->setRange(-100, 100);
    connect(highlightsSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    toneForm->addRow(tr("Highlights:"), highlightsSpin_);

    shadowsSpin_ = new QSpinBox();
    shadowsSpin_->setRange(-100, 100);
    connect(shadowsSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    toneForm->addRow(tr("Shadows:"), shadowsSpin_);

    vibranceSpin_ = new QSpinBox();
    vibranceSpin_->setRange(-50, 100);
    connect(vibranceSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    toneForm->addRow(tr("Vibrance:"), vibranceSpin_);

    warmthSpin_ = new QSpinBox();
    warmthSpin_->setRange(-50, 50);
    connect(warmthSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    toneForm->addRow(tr("Warmth:"), warmthSpin_);

    dehazeSpin_ = new QSpinBox();
    dehazeSpin_->setRange(0, 100);
    dehazeSpin_->setSuffix("%");
    connect(dehazeSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    toneForm->addRow(tr("Dehaze:"), dehazeSpin_);

    claritySpin_ = new QSpinBox();
    claritySpin_->setRange(0, 100);
    claritySpin_->setSuffix("%");
    connect(claritySpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    toneForm->addRow(tr("Clarity:"), claritySpin_);

    deblurSpin_ = new QSpinBox();
    deblurSpin_->setRange(0, 100);
    deblurSpin_->setSuffix("%");
    deblurSpin_->setToolTip(tr("Richardson-Lucy deconvolution to unblur mild focus/motion blur"));
    connect(deblurSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    toneForm->addRow(tr("Unblur:"), deblurSpin_);

    sharpenSpin_ = new QSpinBox();
    sharpenSpin_->setRange(0, 100);
    sharpenSpin_->setSuffix("%");
    connect(sharpenSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    toneForm->addRow(tr("Sharpen:"), sharpenSpin_);

    denoiseSpin_ = new QSpinBox();
    denoiseSpin_->setRange(0, 100);
    denoiseSpin_->setSuffix("%");
    denoiseSpin_->setToolTip(tr("Non-Local Means color denoising (cached across downstream edits)"));
    connect(denoiseSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    toneForm->addRow(tr("Denoise:"), denoiseSpin_);

    vignetteSpin_ = new QSpinBox();
    vignetteSpin_->setRange(-100, 100);
    connect(vignetteSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    toneForm->addRow(tr("Vignette:"), vignetteSpin_);

    enhanceTabLayout->addWidget(toneGroup);

    auto* curveGroup = new QGroupBox(tr("RGB / Luminance Tone Curve && Split Toning"), enhanceTab);
    auto* curveLayout = new QVBoxLayout(curveGroup);
    curveLayout->setSpacing(6);
    toneCurveWidget_ = new ToneCurveWidget(curveGroup);
    connect(toneCurveWidget_, &ToneCurveWidget::curveChanged, this, &MainWindow::onOptionsChanged);
    curveLayout->addWidget(toneCurveWidget_);

    auto* splitForm = new QFormLayout();
    splitShHueSpin_ = new QSpinBox();
    splitShHueSpin_->setRange(0, 360);
    splitShHueSpin_->setValue(210);
    splitShHueSpin_->setSuffix("°");
    splitShSatSpin_ = new QSpinBox();
    splitShSatSpin_->setRange(0, 100);
    splitShSatSpin_->setSuffix("%");
    auto* splitShRow = new QHBoxLayout();
    splitShRow->addWidget(splitShHueSpin_, 1);
    splitShRow->addWidget(splitShSatSpin_, 1);
    splitForm->addRow(tr("Shadows Tint:"), splitShRow);

    splitHiHueSpin_ = new QSpinBox();
    splitHiHueSpin_->setRange(0, 360);
    splitHiHueSpin_->setValue(38);
    splitHiHueSpin_->setSuffix("°");
    splitHiSatSpin_ = new QSpinBox();
    splitHiSatSpin_->setRange(0, 100);
    splitHiSatSpin_->setSuffix("%");
    auto* splitHiRow = new QHBoxLayout();
    splitHiRow->addWidget(splitHiHueSpin_, 1);
    splitHiRow->addWidget(splitHiSatSpin_, 1);
    splitForm->addRow(tr("Highlights Tint:"), splitHiRow);

    splitBalanceSpin_ = new QSpinBox();
    splitBalanceSpin_->setRange(-100, 100);
    splitForm->addRow(tr("Split Balance:"), splitBalanceSpin_);

    for (auto* sp : {splitShHueSpin_, splitShSatSpin_, splitHiHueSpin_, splitHiSatSpin_, splitBalanceSpin_}) {
        connect(sp, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    }
    curveLayout->addLayout(splitForm);
    enhanceTabLayout->addWidget(curveGroup);

    enhanceTabLayout->addStretch();
    enhanceScroll->setWidget(enhanceTab);
    inspectorTabs_->addTab(enhanceScroll, tr("Adjust"));

    // TAB 3: COLOR & FX (PHOTOSHOP HSL MIXER + CAPCUT EFFECTS)
    auto* colorFxScroll = new QScrollArea();
    colorFxScroll->setWidgetResizable(true);
    colorFxScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* colorFxTab = new QWidget();
    auto* colorFxLayout = new QVBoxLayout(colorFxTab);
    colorFxLayout->setContentsMargins(10, 10, 10, 10);
    colorFxLayout->setSpacing(10);

    auto* hslGroup = new QGroupBox(tr("Photoshop 7-Channel HSL Color Mixer"), colorFxTab);
    auto* hslForm = new QFormLayout(hslGroup);
    hslForm->setSpacing(7);

    hslBandCombo_ = new QComboBox();
    hslBandCombo_->addItem(tr("Reds (0°)"), 0);
    hslBandCombo_->addItem(tr("Oranges / Skin (30°)"), 1);
    hslBandCombo_->addItem(tr("Yellows (60°)"), 2);
    hslBandCombo_->addItem(tr("Greens (120°)"), 3);
    hslBandCombo_->addItem(tr("Cyans (180°)"), 4);
    hslBandCombo_->addItem(tr("Blues / Sky (240°)"), 5);
    hslBandCombo_->addItem(tr("Purples / Magentas (290°)"), 6);
    connect(hslBandCombo_, &QComboBox::currentIndexChanged, this, &MainWindow::syncHslChannelControls);
    hslForm->addRow(tr("Color Band:"), hslBandCombo_);

    hslHueSpin_ = new QSpinBox();
    hslHueSpin_->setRange(-30, 30);
    hslHueSpin_->setSuffix("°");
    hslSatSpin_ = new QSpinBox();
    hslSatSpin_->setRange(-100, 100);
    hslSatSpin_->setSuffix("%");
    hslLumSpin_ = new QSpinBox();
    hslLumSpin_->setRange(-100, 100);
    hslLumSpin_->setSuffix("%");

    auto updateHslFromUi = [this]() {
        const int idx = std::clamp(hslBandCombo_->currentData().toInt(), 0, 6);
        hslChannels_[static_cast<std::size_t>(idx)] = core::HslChannelShift{
            hslHueSpin_->value(), hslSatSpin_->value(), hslLumSpin_->value()};
        onOptionsChanged();
    };
    connect(hslHueSpin_, &QSpinBox::valueChanged, this, updateHslFromUi);
    connect(hslSatSpin_, &QSpinBox::valueChanged, this, updateHslFromUi);
    connect(hslLumSpin_, &QSpinBox::valueChanged, this, updateHslFromUi);

    hslForm->addRow(tr("Hue Shift:"), hslHueSpin_);
    hslForm->addRow(tr("Saturation:"), hslSatSpin_);
    hslForm->addRow(tr("Luminance:"), hslLumSpin_);

    auto* resetHslBtn = new QPushButton(tr("Reset All HSL Bands"));
    connect(resetHslBtn, &QPushButton::clicked, this, [this]() {
        hslChannels_.fill(core::HslChannelShift{});
        syncHslChannelControls();
        onOptionsChanged();
    });
    hslForm->addRow(resetHslBtn);
    colorFxLayout->addWidget(hslGroup);

    auto* fxGroup = new QGroupBox(tr("CapCut && Portrait Creative Effects"), colorFxTab);
    auto* fxForm = new QFormLayout(fxGroup);
    fxForm->setSpacing(7);

    skinSmoothSpin_ = new QSpinBox();
    skinSmoothSpin_->setRange(0, 100);
    skinSmoothSpin_->setSuffix("%");
    fxForm->addRow(tr("Beauty / Skin Smooth:"), skinSmoothSpin_);

    halationSpin_ = new QSpinBox();
    halationSpin_->setRange(0, 100);
    halationSpin_->setSuffix("%");
    fxForm->addRow(tr("Dreamy Halation Glow:"), halationSpin_);

    filmGrainSpin_ = new QSpinBox();
    filmGrainSpin_->setRange(0, 100);
    filmGrainSpin_->setSuffix("%");
    fxForm->addRow(tr("Analog Film Grain:"), filmGrainSpin_);

    chromaticSpin_ = new QSpinBox();
    chromaticSpin_->setRange(0, 100);
    chromaticSpin_->setSuffix("%");
    fxForm->addRow(tr("Chromatic RGB Split:"), chromaticSpin_);

    comicStylizeSpin_ = new QSpinBox();
    comicStylizeSpin_->setRange(0, 100);
    comicStylizeSpin_->setSuffix("%");
    fxForm->addRow(tr("Comic / Anime Ink:"), comicStylizeSpin_);

    for (auto* sp : {skinSmoothSpin_, halationSpin_, filmGrainSpin_, chromaticSpin_, comicStylizeSpin_}) {
        connect(sp, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    }
    colorFxLayout->addWidget(fxGroup);
    colorFxLayout->addStretch();
    colorFxScroll->setWidget(colorFxTab);
    inspectorTabs_->addTab(colorFxScroll, tr("Color + FX"));

    // TAB 4: AI STUDIO, BACKGROUND REPLACEMENT, MAGIC ERASER & PRIVACY REDACT
    auto* aiScroll = new QScrollArea();
    aiScroll->setWidgetResizable(true);
    aiScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* aiTab = new QWidget();
    auto* aiTabLayout = new QVBoxLayout(aiTab);
    aiTabLayout->setContentsMargins(10, 10, 10, 10);
    aiTabLayout->setSpacing(10);

    auto* gpuRow = new QHBoxLayout();
    useGpuAiCheck_ = new QCheckBox(tr("GPU AI Acceleration (DirectML)"));
    useGpuAiCheck_->setToolTip(tr("Use Windows DirectML GPU for ONNX inference with automatic CPU fallback"));
    useGpuAiCheck_->setChecked(core::AiEngine::isDirectMlSupported());
    useGpuAiCheck_->setEnabled(core::AiEngine::isDirectMlSupported());
    connect(useGpuAiCheck_, &QCheckBox::toggled, this, &MainWindow::onOptionsChanged);
    gpuRow->addWidget(useGpuAiCheck_);
    aiTabLayout->addLayout(gpuRow);

    auto* cutoutGroup = new QGroupBox(tr("AI Background Studio (RMBG-1.4 / Bokeh / Splash)"), aiTab);
    auto* cutoutForm = new QFormLayout(cutoutGroup);
    cutoutForm->setSpacing(7);

    cutoutEnabledCheck_ = new QCheckBox(tr("Enable AI Background Studio"));
    connect(cutoutEnabledCheck_, &QCheckBox::toggled, this, &MainWindow::onOptionsChanged);
    cutoutForm->addRow(cutoutEnabledCheck_);

    cutoutEngineCombo_ = new QComboBox();
    cutoutEngineCombo_->addItem(tr("Neural AI (BRIA RMBG-1.4 ONNX)"), true);
    cutoutEngineCombo_->addItem(tr("Classic GrabCut (Fast)"), false);
    connect(cutoutEngineCombo_, &QComboBox::currentIndexChanged, this, [this]() {
        const bool isNeural = cutoutEngineCombo_->currentData().toBool();
        cutoutInsetSpin_->setEnabled(!isNeural);
        cutoutItersSpin_->setEnabled(!isNeural);
        onOptionsChanged();
    });
    cutoutForm->addRow(tr("Engine:"), cutoutEngineCombo_);

    cutoutBgModeCombo_ = new QComboBox();
    cutoutBgModeCombo_->addItem(tr("Transparent PNG / WebP"), static_cast<int>(core::CutoutBackgroundMode::Transparent));
    cutoutBgModeCombo_->addItem(tr("DSLR Portrait Bokeh Blur"), static_cast<int>(core::CutoutBackgroundMode::PortraitBokeh));
    cutoutBgModeCombo_->addItem(tr("Solid Studio Color"), static_cast<int>(core::CutoutBackgroundMode::SolidBackdrop));
    cutoutBgModeCombo_->addItem(tr("Studio Gradient Backdrop"), static_cast<int>(core::CutoutBackgroundMode::GradientBackdrop));
    cutoutBgModeCombo_->addItem(tr("Custom Photo Background..."), static_cast<int>(core::CutoutBackgroundMode::CustomImage));
    cutoutBgModeCombo_->addItem(tr("CapCut Color Splash (B&W BG)"), static_cast<int>(core::CutoutBackgroundMode::ColorSplash));
    connect(cutoutBgModeCombo_, &QComboBox::currentIndexChanged, this, &MainWindow::onOptionsChanged);
    cutoutForm->addRow(tr("BG Mode:"), cutoutBgModeCombo_);

    cutoutBlurSpin_ = new QSpinBox();
    cutoutBlurSpin_->setRange(5, 60);
    cutoutBlurSpin_->setValue(24);
    cutoutBlurSpin_->setSuffix(" px");
    connect(cutoutBlurSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    cutoutForm->addRow(tr("Bokeh Blur:"), cutoutBlurSpin_);

    cutoutRelightSpin_ = new QSpinBox();
    cutoutRelightSpin_->setRange(-50, 50);
    connect(cutoutRelightSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    cutoutForm->addRow(tr("Subject Boost:"), cutoutRelightSpin_);

    auto* cutoutColorRow = new QHBoxLayout();
    cutoutColor1Btn_ = new QPushButton();
    cutoutColor2Btn_ = new QPushButton();
    updateColorSwatchButton(cutoutColor1Btn_, cutoutColor1_);
    updateColorSwatchButton(cutoutColor2Btn_, cutoutColor2_);
    connect(cutoutColor1Btn_, &QPushButton::clicked, this, &MainWindow::onPickCutoutColor1);
    connect(cutoutColor2Btn_, &QPushButton::clicked, this, &MainWindow::onPickCutoutColor2);
    cutoutColorRow->addWidget(cutoutColor1Btn_, 1);
    cutoutColorRow->addWidget(cutoutColor2Btn_, 1);
    cutoutForm->addRow(tr("Backdrop Colors:"), cutoutColorRow);

    auto* bgImgRow = new QHBoxLayout();
    cutoutBgImageEdit_ = new QLineEdit();
    cutoutBgImageEdit_->setPlaceholderText(tr("Choose background image..."));
    connect(cutoutBgImageEdit_, &QLineEdit::textChanged, this, &MainWindow::onOptionsChanged);
    cutoutBgBrowseBtn_ = new QPushButton(tr("Browse..."));
    connect(cutoutBgBrowseBtn_, &QPushButton::clicked, this, &MainWindow::onBrowseCutoutBgImage);
    bgImgRow->addWidget(cutoutBgImageEdit_, 1);
    bgImgRow->addWidget(cutoutBgBrowseBtn_);
    cutoutForm->addRow(tr("Custom BG:"), bgImgRow);

    cutoutInsetSpin_ = new QSpinBox();
    cutoutInsetSpin_->setRange(2, 30);
    cutoutInsetSpin_->setValue(8);
    cutoutInsetSpin_->setSuffix("%");
    cutoutInsetSpin_->setEnabled(false);
    connect(cutoutInsetSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    cutoutForm->addRow(tr("Edge Margin:"), cutoutInsetSpin_);

    cutoutFeatherSpin_ = new QSpinBox();
    cutoutFeatherSpin_->setRange(0, 10);
    cutoutFeatherSpin_->setValue(2);
    cutoutFeatherSpin_->setSuffix(" px");
    connect(cutoutFeatherSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    cutoutForm->addRow(tr("Edge Feather:"), cutoutFeatherSpin_);

    cutoutItersSpin_ = new QSpinBox();
    cutoutItersSpin_->setRange(1, 6);
    cutoutItersSpin_->setValue(3);
    cutoutItersSpin_->setEnabled(false);
    connect(cutoutItersSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    cutoutForm->addRow(tr("Iterations:"), cutoutItersSpin_);

    aiTabLayout->addWidget(cutoutGroup);

    auto* upscaleGroup = new QGroupBox(tr("AI Super-Resolution (Real-ESRGAN)"), aiTab);
    auto* upscaleForm = new QFormLayout(upscaleGroup);
    upscaleForm->setSpacing(7);

    aiUpscaleCheck_ = new QCheckBox(tr("Enable Neural AI Upscaling"));
    connect(aiUpscaleCheck_, &QCheckBox::toggled, this, &MainWindow::onOptionsChanged);
    upscaleForm->addRow(aiUpscaleCheck_);

    aiUpscaleFactorCombo_ = new QComboBox();
    aiUpscaleFactorCombo_->addItem(tr("2× Crisp Super-Resolution"), 2);
    aiUpscaleFactorCombo_->addItem(tr("4× Maximum Super-Resolution"), 4);
    connect(aiUpscaleFactorCombo_, &QComboBox::currentIndexChanged, this, &MainWindow::onOptionsChanged);
    upscaleForm->addRow(tr("Scale:"), aiUpscaleFactorCombo_);

    aiTabLayout->addWidget(upscaleGroup);

    auto* eraseGroup = new QGroupBox(tr("Magic Spot Healing && Object Eraser"), aiTab);
    auto* eraseLayout = new QVBoxLayout(eraseGroup);
    eraseLayout->setSpacing(7);
    auto* eraseTopRow = new QHBoxLayout();
    eraseEnabledCheck_ = new QCheckBox(tr("Enable Eraser"));
    connect(eraseEnabledCheck_, &QCheckBox::toggled, this, &MainWindow::onOptionsChanged);
    eraseToolBtn_ = new QPushButton(tr("Paint Brush (E)"));
    eraseToolBtn_->setCheckable(true);
    connect(eraseToolBtn_, &QPushButton::toggled, this, [this](bool checked) {
        if (eraseToolAction_) eraseToolAction_->setChecked(checked);
    });
    auto* clearEraseBtn = new QPushButton(tr("Clear"));
    connect(clearEraseBtn, &QPushButton::clicked, this, &MainWindow::onClearEraseStrokes);
    eraseTopRow->addWidget(eraseEnabledCheck_);
    eraseTopRow->addStretch();
    eraseTopRow->addWidget(eraseToolBtn_);
    eraseTopRow->addWidget(clearEraseBtn);
    eraseLayout->addLayout(eraseTopRow);

    auto* eraseForm = new QFormLayout();
    eraseBrushSpin_ = new QSpinBox();
    eraseBrushSpin_->setRange(4, 80);
    eraseBrushSpin_->setValue(18);
    eraseBrushSpin_->setSuffix(" px");
    connect(eraseBrushSpin_, &QSpinBox::valueChanged, this, [this](int val) {
        previewWidget_->setEraseBrushRadius(val);
    });
    eraseForm->addRow(tr("Brush Radius:"), eraseBrushSpin_);
    eraseCountLabel_ = new QLabel(tr("0 brush stroke(s) painted"));
    eraseCountLabel_->setObjectName("MutedLabel");
    eraseForm->addRow(eraseCountLabel_);
    eraseLayout->addLayout(eraseForm);
    aiTabLayout->addWidget(eraseGroup);

    auto* redactGroup = new QGroupBox(tr("AI Face && Privacy Redaction"), aiTab);
    auto* redactLayout = new QVBoxLayout(redactGroup);
    redactLayout->setSpacing(7);

    auto* redactTopRow = new QHBoxLayout();
    redactEnabledCheck_ = new QCheckBox(tr("Enable Redaction"));
    connect(redactEnabledCheck_, &QCheckBox::toggled, this, &MainWindow::onOptionsChanged);
    redactDrawBtn_ = new QPushButton(tr("Draw Boxes"));
    redactDrawBtn_->setCheckable(true);
    connect(redactDrawBtn_, &QPushButton::toggled, this, [this](bool checked) {
        if (redactToolAction_) {
            redactToolAction_->setChecked(checked);
        }
    });
    auto* clearRedactBtn = new QPushButton(tr("Clear"));
    connect(clearRedactBtn, &QPushButton::clicked, this, &MainWindow::onClearRedactions);
    redactTopRow->addWidget(redactEnabledCheck_);
    redactTopRow->addStretch();
    redactTopRow->addWidget(redactDrawBtn_);
    redactTopRow->addWidget(clearRedactBtn);
    redactLayout->addLayout(redactTopRow);

    redactAutoFacesCheck_ = new QCheckBox(tr("Auto-Detect && Redact Faces (YuNet AI)"));
    connect(redactAutoFacesCheck_, &QCheckBox::toggled, this, [this](bool checked) {
        if (checked) {
            const QSignalBlocker b(redactEnabledCheck_);
            redactEnabledCheck_->setChecked(true);
        }
        onOptionsChanged();
    });
    redactLayout->addWidget(redactAutoFacesCheck_);

    auto* redactForm = new QFormLayout();
    redactStyleCombo_ = new QComboBox();
    redactStyleCombo_->addItem(tr("Pixelate Mosaic"), static_cast<int>(core::RedactionStyle::Pixelate));
    redactStyleCombo_->addItem(tr("Gaussian Blur"), static_cast<int>(core::RedactionStyle::GaussianBlur));
    connect(redactStyleCombo_, &QComboBox::currentIndexChanged, this, &MainWindow::onOptionsChanged);
    redactForm->addRow(tr("Style:"), redactStyleCombo_);

    redactStrengthSpin_ = new QSpinBox();
    redactStrengthSpin_->setRange(4, 64);
    redactStrengthSpin_->setValue(18);
    connect(redactStrengthSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    redactForm->addRow(tr("Strength:"), redactStrengthSpin_);

    redactCountLabel_ = new QLabel(tr("0 redaction box(es) drawn"));
    redactCountLabel_->setObjectName("MutedLabel");
    redactForm->addRow(redactCountLabel_);
    redactLayout->addLayout(redactForm);

    aiTabLayout->addWidget(redactGroup);
    aiTabLayout->addStretch();
    aiScroll->setWidget(aiTab);
    inspectorTabs_->addTab(aiScroll, tr("AI Studio"));

    // TAB 3: TRANSFORM (RESIZE & CROP)
    auto* transformScroll = new QScrollArea();
    transformScroll->setWidgetResizable(true);
    transformScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* transformTab = new QWidget();
    auto* transformLayout = new QVBoxLayout(transformTab);
    transformLayout->setContentsMargins(10, 10, 10, 10);
    transformLayout->setSpacing(10);

    auto* resizeGroup = new QGroupBox(tr("Resize"), transformTab);
    auto* resizeForm = new QFormLayout(resizeGroup);
    resizeForm->setSpacing(8);

    resizeModeCombo_ = new QComboBox();
    resizeModeCombo_->addItem(tr("None (Original Size)"), static_cast<int>(core::ResizeMode::None));
    resizeModeCombo_->addItem(tr("Fit Within Bounds"), static_cast<int>(core::ResizeMode::FitWithin));
    resizeModeCombo_->addItem(tr("Exact Dimensions"), static_cast<int>(core::ResizeMode::ExactDimensions));
    resizeModeCombo_->addItem(tr("Scale Percentage"), static_cast<int>(core::ResizeMode::Percentage));
    connect(resizeModeCombo_, &QComboBox::currentIndexChanged, this, &MainWindow::onResizeModeChanged);
    resizeForm->addRow(tr("Mode:"), resizeModeCombo_);

    widthSpin_ = new QSpinBox();
    widthSpin_->setRange(1, 16384);
    widthSpin_->setValue(1280);
    widthSpin_->setSuffix(" px");
    connect(widthSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);

    heightSpin_ = new QSpinBox();
    heightSpin_->setRange(1, 16384);
    heightSpin_->setValue(720);
    heightSpin_->setSuffix(" px");
    connect(heightSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);

    auto* dimsRow = new QHBoxLayout();
    dimsRow->addWidget(widthSpin_);
    dimsRow->addWidget(new QLabel("×"));
    dimsRow->addWidget(heightSpin_);
    resizeForm->addRow(tr("Target:"), dimsRow);

    keepAspectCheck_ = new QCheckBox(tr("Preserve Aspect Ratio"));
    keepAspectCheck_->setChecked(true);
    connect(keepAspectCheck_, &QCheckBox::toggled, this, &MainWindow::onOptionsChanged);
    resizeForm->addRow(QString(), keepAspectCheck_);

    scalePercentSpin_ = new QDoubleSpinBox();
    scalePercentSpin_->setRange(1.0, 500.0);
    scalePercentSpin_->setDecimals(1);
    scalePercentSpin_->setValue(50.0);
    scalePercentSpin_->setSuffix(" %");
    connect(scalePercentSpin_, &QDoubleSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    resizeForm->addRow(tr("Scale:"), scalePercentSpin_);

    interpolationCombo_ = new QComboBox();
    interpolationCombo_->addItem(tr("Lanczos4 (Sharpest)"), static_cast<int>(core::InterpolationMethod::Lanczos4));
    interpolationCombo_->addItem(tr("Bicubic"), static_cast<int>(core::InterpolationMethod::Bicubic));
    interpolationCombo_->addItem(tr("Bilinear"), static_cast<int>(core::InterpolationMethod::Bilinear));
    interpolationCombo_->addItem(tr("Area (Best Downscale)"), static_cast<int>(core::InterpolationMethod::Area));
    interpolationCombo_->addItem(tr("Nearest Neighbor"), static_cast<int>(core::InterpolationMethod::Nearest));
    connect(interpolationCombo_, &QComboBox::currentIndexChanged, this, &MainWindow::onOptionsChanged);
    resizeForm->addRow(tr("Filter:"), interpolationCombo_);

    transformLayout->addWidget(resizeGroup);

    auto* orientGroup = new QGroupBox(tr("Rotate, Flip && Straighten"), transformTab);
    auto* orientLayout = new QVBoxLayout(orientGroup);
    orientLayout->setSpacing(7);

    auto* rotRow = new QHBoxLayout();
    auto* rotLeftBtn = new QPushButton(tr("Rotate 90° Left"));
    auto* rotRightBtn = new QPushButton(tr("Rotate 90° Right"));
    connect(rotLeftBtn, &QPushButton::clicked, this, &MainWindow::onRotateLeft);
    connect(rotRightBtn, &QPushButton::clicked, this, &MainWindow::onRotateRight);
    rotRow->addWidget(rotLeftBtn);
    rotRow->addWidget(rotRightBtn);
    orientLayout->addLayout(rotRow);

    auto* flipRow = new QHBoxLayout();
    flipHCheck_ = new QCheckBox(tr("Flip Horizontal"));
    flipVCheck_ = new QCheckBox(tr("Flip Vertical"));
    connect(flipHCheck_, &QCheckBox::toggled, this, &MainWindow::onOptionsChanged);
    connect(flipVCheck_, &QCheckBox::toggled, this, &MainWindow::onOptionsChanged);
    flipRow->addWidget(flipHCheck_);
    flipRow->addWidget(flipVCheck_);
    orientLayout->addLayout(flipRow);

    auto* straightForm = new QFormLayout();
    straightenSpin_ = new QDoubleSpinBox();
    straightenSpin_->setRange(-15.0, 15.0);
    straightenSpin_->setSingleStep(0.5);
    straightenSpin_->setDecimals(1);
    straightenSpin_->setSuffix("°");
    connect(straightenSpin_, &QDoubleSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    straightForm->addRow(tr("Straighten:"), straightenSpin_);
    orientLayout->addLayout(straightForm);

    transformLayout->addWidget(orientGroup);

    auto* cropGroup = new QGroupBox(tr("Crop"), transformTab);
    auto* cropLayout = new QVBoxLayout(cropGroup);
    cropLayout->setSpacing(8);

    auto* cropHeaderRow = new QHBoxLayout();
    cropEnabledCheck_ = new QCheckBox(tr("Enable Crop"));
    connect(cropEnabledCheck_, &QCheckBox::toggled, this, [this]() {
        updateCropControlsEnabledState();
        onOptionsChanged();
    });
    cropToolBtn_ = new QPushButton(tr("Select on Canvas"));
    cropToolBtn_->setCheckable(true);
    connect(cropToolBtn_, &QPushButton::toggled, this, [this](bool checked) {
        if (cropToolAction_) {
            cropToolAction_->setChecked(checked);
        }
    });
    cropHeaderRow->addWidget(cropEnabledCheck_);
    cropHeaderRow->addStretch();
    cropHeaderRow->addWidget(cropToolBtn_);
    cropLayout->addLayout(cropHeaderRow);

    auto* cropHint = new QLabel(tr("Click 'Select on Canvas' or a ratio preset to crop visually."));
    cropHint->setObjectName("MutedLabel");
    cropHint->setWordWrap(true);
    cropLayout->addWidget(cropHint);

    auto* presetRow2 = new QHBoxLayout();
    auto* preset11 = new QPushButton(tr("1:1"));
    auto* preset169 = new QPushButton(tr("16:9"));
    auto* preset43 = new QPushButton(tr("4:3"));
    auto* preset32 = new QPushButton(tr("3:2"));
    resetCropBtn_ = new QPushButton(tr("Reset"));
    connect(preset11, &QPushButton::clicked, this, [this]() { onApplyAspectPreset(1, 1); });
    connect(preset169, &QPushButton::clicked, this, [this]() { onApplyAspectPreset(16, 9); });
    connect(preset43, &QPushButton::clicked, this, [this]() { onApplyAspectPreset(4, 3); });
    connect(preset32, &QPushButton::clicked, this, [this]() { onApplyAspectPreset(3, 2); });
    connect(resetCropBtn_, &QPushButton::clicked, this, &MainWindow::onResetCrop);
    presetRow2->addWidget(preset11);
    presetRow2->addWidget(preset169);
    presetRow2->addWidget(preset43);
    presetRow2->addWidget(preset32);
    presetRow2->addWidget(resetCropBtn_);
    cropLayout->addLayout(presetRow2);

    auto* cropGrid = new QFormLayout();
    cropXSpin_ = new QSpinBox();
    cropYSpin_ = new QSpinBox();
    cropWSpin_ = new QSpinBox();
    cropHSpin_ = new QSpinBox();
    for (auto* spin : {cropXSpin_, cropYSpin_, cropWSpin_, cropHSpin_}) {
        spin->setRange(0, 16384);
    }
    cropWSpin_->setMinimum(1);
    cropHSpin_->setMinimum(1);
    for (auto* spin : {cropXSpin_, cropYSpin_, cropWSpin_, cropHSpin_}) {
        connect(spin, &QSpinBox::valueChanged, this, &MainWindow::onCropSpinChanged);
    }

    auto* xyRow = new QHBoxLayout();
    xyRow->addWidget(new QLabel("X:"));
    xyRow->addWidget(cropXSpin_, 1);
    xyRow->addWidget(new QLabel("Y:"));
    xyRow->addWidget(cropYSpin_, 1);
    cropGrid->addRow(tr("Origin:"), xyRow);

    auto* whRow = new QHBoxLayout();
    whRow->addWidget(new QLabel("W:"));
    whRow->addWidget(cropWSpin_, 1);
    whRow->addWidget(new QLabel("H:"));
    whRow->addWidget(cropHSpin_, 1);
    cropGrid->addRow(tr("Size:"), whRow);

    cropLayout->addLayout(cropGrid);
    transformLayout->addWidget(cropGroup);

    auto* perspGroup = new QGroupBox(tr("4-Corner Perspective Deskew (Documents / Signs)"), transformTab);
    auto* perspLayout = new QVBoxLayout(perspGroup);
    perspLayout->setSpacing(6);
    auto* perspRow = new QHBoxLayout();
    perspectiveEnabledCheck_ = new QCheckBox(tr("Enable Deskew"));
    connect(perspectiveEnabledCheck_, &QCheckBox::toggled, this, &MainWindow::onOptionsChanged);
    perspectiveToolBtn_ = new QPushButton(tr("Edit 4 Corners (P)"));
    perspectiveToolBtn_->setCheckable(true);
    connect(perspectiveToolBtn_, &QPushButton::toggled, this, [this](bool checked) {
        if (perspectiveToolAction_) perspectiveToolAction_->setChecked(checked);
    });
    auto* resetPerspBtn = new QPushButton(tr("Reset"));
    connect(resetPerspBtn, &QPushButton::clicked, this, &MainWindow::onResetPerspective);
    perspRow->addWidget(perspectiveEnabledCheck_);
    perspRow->addStretch();
    perspRow->addWidget(perspectiveToolBtn_);
    perspRow->addWidget(resetPerspBtn);
    perspLayout->addLayout(perspRow);
    transformLayout->addWidget(perspGroup);

    // Canvas Pad & Batch Watermark placed inside Transform tab so all 5 inspector tabs fit with zero overflow
    auto* padGroup = new QGroupBox(tr("Smart Canvas Framing (E-Commerce / Social)"), transformTab);
    auto* padForm = new QFormLayout(padGroup);
    padForm->setSpacing(8);

    padEnabledCheck_ = new QCheckBox(tr("Enable Aspect Canvas Pad"));
    connect(padEnabledCheck_, &QCheckBox::toggled, this, &MainWindow::onOptionsChanged);
    padForm->addRow(padEnabledCheck_);

    padAspectCombo_ = new QComboBox();
    padAspectCombo_->addItem(tr("1:1 Square (Amazon / Instagram)"), QSize(1, 1));
    padAspectCombo_->addItem(tr("4:5 Portrait (Social Feed)"), QSize(4, 5));
    padAspectCombo_->addItem(tr("16:9 Widescreen (Web / YouTube)"), QSize(16, 9));
    padAspectCombo_->addItem(tr("9:16 Vertical (Stories / Reels)"), QSize(9, 16));
    connect(padAspectCombo_, &QComboBox::currentIndexChanged, this, &MainWindow::onOptionsChanged);
    padForm->addRow(tr("Frame Ratio:"), padAspectCombo_);

    padPercentSpin_ = new QSpinBox();
    padPercentSpin_->setRange(0, 30);
    padPercentSpin_->setValue(6);
    padPercentSpin_->setSuffix(" %");
    connect(padPercentSpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    padForm->addRow(tr("Margin:"), padPercentSpin_);

    padBgModeCombo_ = new QComboBox();
    padBgModeCombo_->addItem(tr("Solid Color"), static_cast<int>(core::PadBackgroundMode::SolidColor));
    padBgModeCombo_->addItem(tr("Blurred Photo Backdrop"), static_cast<int>(core::PadBackgroundMode::BlurredPhoto));
    connect(padBgModeCombo_, &QComboBox::currentIndexChanged, this, &MainWindow::onOptionsChanged);
    padForm->addRow(tr("Backdrop:"), padBgModeCombo_);

    padColorBtn_ = new QPushButton(tr("Choose Solid Color..."));
    updateColorSwatchButton(padColorBtn_, padBgColor_);
    connect(padColorBtn_, &QPushButton::clicked, this, &MainWindow::onPickPadColor);
    padForm->addRow(tr("Color:"), padColorBtn_);

    transformLayout->addWidget(padGroup);

    auto* wmGroup = new QGroupBox(tr("Batch Watermark (Text && PNG Logo)"), transformTab);
    auto* wmForm = new QFormLayout(wmGroup);
    wmForm->setSpacing(8);

    watermarkEnabledCheck_ = new QCheckBox(tr("Enable Watermark"));
    connect(watermarkEnabledCheck_, &QCheckBox::toggled, this, &MainWindow::onOptionsChanged);
    wmForm->addRow(watermarkEnabledCheck_);

    watermarkModeCombo_ = new QComboBox();
    watermarkModeCombo_->addItem(tr("Text Only"), static_cast<int>(core::WatermarkMode::Text));
    watermarkModeCombo_->addItem(tr("PNG Logo Only"), static_cast<int>(core::WatermarkMode::ImageLogo));
    watermarkModeCombo_->addItem(tr("Text + PNG Logo"), static_cast<int>(core::WatermarkMode::TextAndLogo));
    connect(watermarkModeCombo_, &QComboBox::currentIndexChanged, this, &MainWindow::onOptionsChanged);
    wmForm->addRow(tr("Mode:"), watermarkModeCombo_);

    watermarkTextEdit_ = new QLineEdit(tr("© PixelForge"));
    connect(watermarkTextEdit_, &QLineEdit::textChanged, this, &MainWindow::onOptionsChanged);
    wmForm->addRow(tr("Text:"), watermarkTextEdit_);

    auto* wmLogoRow = new QHBoxLayout();
    watermarkLogoEdit_ = new QLineEdit();
    watermarkLogoEdit_->setPlaceholderText(tr("Optional transparent PNG logo..."));
    connect(watermarkLogoEdit_, &QLineEdit::textChanged, this, &MainWindow::onOptionsChanged);
    wmLogoBrowseBtn_ = new QPushButton(tr("Browse..."));
    connect(wmLogoBrowseBtn_, &QPushButton::clicked, this, &MainWindow::onBrowseWatermarkLogo);
    wmLogoRow->addWidget(watermarkLogoEdit_, 1);
    wmLogoRow->addWidget(wmLogoBrowseBtn_);
    wmForm->addRow(tr("Logo File:"), wmLogoRow);

    watermarkLogoScaleSpin_ = new QDoubleSpinBox();
    watermarkLogoScaleSpin_->setRange(3.0, 40.0);
    watermarkLogoScaleSpin_->setDecimals(1);
    watermarkLogoScaleSpin_->setValue(14.0);
    watermarkLogoScaleSpin_->setSuffix(" %");
    connect(watermarkLogoScaleSpin_, &QDoubleSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    wmForm->addRow(tr("Logo Scale:"), watermarkLogoScaleSpin_);

    watermarkPosCombo_ = new QComboBox();
    watermarkPosCombo_->addItem(tr("Bottom Right"), static_cast<int>(core::WatermarkPosition::BottomRight));
    watermarkPosCombo_->addItem(tr("Bottom Left"), static_cast<int>(core::WatermarkPosition::BottomLeft));
    watermarkPosCombo_->addItem(tr("Top Right"), static_cast<int>(core::WatermarkPosition::TopRight));
    watermarkPosCombo_->addItem(tr("Top Left"), static_cast<int>(core::WatermarkPosition::TopLeft));
    watermarkPosCombo_->addItem(tr("Center"), static_cast<int>(core::WatermarkPosition::Center));
    watermarkPosCombo_->addItem(tr("Tiled Pattern"), static_cast<int>(core::WatermarkPosition::Tiled));
    connect(watermarkPosCombo_, &QComboBox::currentIndexChanged, this, &MainWindow::onOptionsChanged);
    wmForm->addRow(tr("Position:"), watermarkPosCombo_);

    watermarkOpacitySpin_ = new QSpinBox();
    watermarkOpacitySpin_->setRange(5, 100);
    watermarkOpacitySpin_->setValue(55);
    watermarkOpacitySpin_->setSuffix(" %");
    connect(watermarkOpacitySpin_, &QSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    wmForm->addRow(tr("Opacity:"), watermarkOpacitySpin_);

    watermarkSizeSpin_ = new QDoubleSpinBox();
    watermarkSizeSpin_->setRange(1.0, 15.0);
    watermarkSizeSpin_->setDecimals(1);
    watermarkSizeSpin_->setValue(3.5);
    watermarkSizeSpin_->setSuffix(" %");
    connect(watermarkSizeSpin_, &QDoubleSpinBox::valueChanged, this, &MainWindow::onOptionsChanged);
    wmForm->addRow(tr("Size:"), watermarkSizeSpin_);

    watermarkColorBtn_ = new QPushButton(tr("Choose Text Color..."));
    updateColorSwatchButton(watermarkColorBtn_, watermarkColor_);
    connect(watermarkColorBtn_, &QPushButton::clicked, this, &MainWindow::onPickWatermarkColor);
    wmForm->addRow(tr("Color:"), watermarkColorBtn_);

    transformLayout->addWidget(wmGroup);
    transformLayout->addStretch();
    transformScroll->setWidget(transformTab);
    inspectorTabs_->addTab(transformScroll, tr("Transform"));

    // --- Action Buttons & Progress ---
    auto* actionCard = new QFrame(rightPanel);
    actionCard->setObjectName("CardFrame");
    auto* actionLayout = new QVBoxLayout(actionCard);
    actionLayout->setContentsMargins(10, 10, 10, 10);
    actionLayout->setSpacing(8);

    auto* exportSingleRow = new QHBoxLayout();
    saveCurrentBtn_ = new QPushButton(tr("Export to Folder (Ctrl+S)"));
    saveCurrentBtn_->setEnabled(false);
    connect(saveCurrentBtn_, &QPushButton::clicked, this, &MainWindow::onSaveCurrent);

    saveAsBtn_ = new QPushButton(tr("Save As..."));
    saveAsBtn_->setEnabled(false);
    saveAsBtn_->setToolTip(tr("Choose exact destination file (Ctrl+Shift+S)"));
    connect(saveAsBtn_, &QPushButton::clicked, this, &MainWindow::onSaveAsCurrent);

    exportPdfBtn_ = new QPushButton(tr("PDF / Sheet..."));
    exportPdfBtn_->setToolTip(tr("Export checked images as multi-page PDF or Contact Sheet"));
    exportPdfBtn_->setEnabled(false);
    connect(exportPdfBtn_, &QPushButton::clicked, this, &MainWindow::onExportContactSheetPdf);

    exportSingleRow->addWidget(saveCurrentBtn_, 1);
    exportSingleRow->addWidget(saveAsBtn_);
    exportSingleRow->addWidget(exportPdfBtn_);

    auto* batchRow = new QHBoxLayout();
    runBatchBtn_ = new QPushButton(tr("Process Batch (0)"));
    runBatchBtn_->setObjectName("PrimaryButton");
    runBatchBtn_->setEnabled(false);
    connect(runBatchBtn_, &QPushButton::clicked, this, &MainWindow::onStartBatch);

    cancelBatchBtn_ = new QPushButton(tr("Cancel"));
    cancelBatchBtn_->setObjectName("DangerButton");
    cancelBatchBtn_->setVisible(false);
    connect(cancelBatchBtn_, &QPushButton::clicked, this, &MainWindow::onCancelBatch);

    batchRow->addWidget(runBatchBtn_, 1);
    batchRow->addWidget(cancelBatchBtn_);

    batchProgressBar_ = new QProgressBar();
    batchProgressBar_->setVisible(false);

    actionLayout->addLayout(exportSingleRow);
    actionLayout->addLayout(batchRow);
    actionLayout->addWidget(batchProgressBar_);

    rightLayout->addWidget(actionCard);

    splitter->addWidget(leftPanel);
    splitter->addWidget(centerPanel);
    splitter->addWidget(rightPanel);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setStretchFactor(2, 0);
}

void MainWindow::reloadPresetCombo(const QString& selectName) {
    const QSignalBlocker blocker(presetCombo_);
    presets_ = PresetManager::loadAllPresets();
    presetCombo_->clear();
    presetCombo_->addItem(tr("Clean Default (Untouched Original)"));
    presetCombo_->addItem(tr("Restore Last Session"), QStringLiteral("__RESTORE_LAST__"));

    int targetIdx = 0;
    for (std::size_t i = 0; i < presets_.size(); ++i) {
        const auto& p = presets_[i];
        const QString label = p.builtIn ? p.name : (tr("[User] ") + p.name);
        presetCombo_->addItem(label, p.name);
        if (!selectName.isEmpty() && p.name == selectName) {
            targetIdx = static_cast<int>(i) + 2;
        }
    }
    presetCombo_->setCurrentIndex(targetIdx);
    deletePresetBtn_->setEnabled(targetIdx >= 2 && !presets_[static_cast<std::size_t>(targetIdx - 2)].builtIn);
}

void MainWindow::onPresetSelected(int index) {
    if (index <= 0) {
        deletePresetBtn_->setEnabled(false);
        return;
    }

    if (index == 1 && presetCombo_->itemData(index).toString() == QStringLiteral("__RESTORE_LAST__")) {
        deletePresetBtn_->setEnabled(false);
        if (!applyingHistory_) {
            pushUndoState(lastCommittedSnapshot_.options, lastCommittedSnapshot_.redactionBoxes,
                          lastCommittedSnapshot_.eraseStrokes, lastCommittedSnapshot_.perspectiveCorners);
        }
        applyingPreset_ = true;
        applyOptionsToUi(PresetManager::loadLastOptions());
        applyingPreset_ = false;
        lastCommittedSnapshot_ = EditorSnapshot{
            collectOptions(), redactionBoxes_, eraseStrokes_, perspectiveCorners_};
        schedulePreview();
        return;
    }

    const int presetIdx = index - 2;
    if (presetIdx < 0 || presetIdx >= static_cast<int>(presets_.size())) {
        deletePresetBtn_->setEnabled(false);
        return;
    }

    const auto& preset = presets_[static_cast<std::size_t>(presetIdx)];
    deletePresetBtn_->setEnabled(!preset.builtIn);

    if (!applyingHistory_) {
        pushUndoState(lastCommittedSnapshot_.options, lastCommittedSnapshot_.redactionBoxes,
                      lastCommittedSnapshot_.eraseStrokes, lastCommittedSnapshot_.perspectiveCorners);
    }
    applyingPreset_ = true;
    applyOptionsToUi(preset.options);
    applyingPreset_ = false;
    lastCommittedSnapshot_ = EditorSnapshot{
        collectOptions(), redactionBoxes_, eraseStrokes_, perspectiveCorners_};
    schedulePreview();
}

void MainWindow::onSavePreset() {
    bool ok = false;
    const QString name = QInputDialog::getText(
        this,
        tr("Save Custom Preset"),
        tr("Preset name:"),
        QLineEdit::Normal,
        QString(),
        &ok);
    if (!ok || name.trimmed().isEmpty()) {
        return;
    }
    PresetManager::saveCustomPreset(name.trimmed(), collectOptions());
    reloadPresetCombo(name.trimmed());
    statusBar()->showMessage(tr("Saved preset '%1'.").arg(name.trimmed()), 4000);
}

void MainWindow::onDeletePreset() {
    const int idx = presetCombo_->currentIndex();
    if (idx <= 0 || idx - 1 >= static_cast<int>(presets_.size())) {
        return;
    }
    const auto& preset = presets_[static_cast<std::size_t>(idx - 1)];
    if (preset.builtIn) {
        return;
    }
    PresetManager::deleteCustomPreset(preset.name);
    reloadPresetCombo();
}

void MainWindow::applyOptionsToUi(const core::ProcessingOptions& opts) {
    const QSignalBlocker b1(formatCombo_);
    const QSignalBlocker b2(targetSizeCheck_);
    const QSignalBlocker b3(targetSizeKbSpin_);
    const QSignalBlocker b4(targetAutoScaleCheck_);
    const QSignalBlocker b5(qualitySlider_);
    const QSignalBlocker b6(qualitySpin_);
    const QSignalBlocker b7(webpLosslessCheck_);
    const QSignalBlocker b8(jpegOptimizeCheck_);
    const QSignalBlocker b9(jpegProgressiveCheck_);
    const QSignalBlocker b10(pngCompSpin_);
    const QSignalBlocker b11(stripExifCheck_);
    const QSignalBlocker b12(resizeModeCombo_);
    const QSignalBlocker b13(widthSpin_);
    const QSignalBlocker b14(heightSpin_);
    const QSignalBlocker b15(keepAspectCheck_);
    const QSignalBlocker b16(scalePercentSpin_);
    const QSignalBlocker b17(interpolationCombo_);
    const QSignalBlocker b18(padEnabledCheck_);
    const QSignalBlocker b19(padAspectCombo_);
    const QSignalBlocker b20(padPercentSpin_);
    const QSignalBlocker b21(padBgModeCombo_);
    const QSignalBlocker b22(watermarkEnabledCheck_);
    const QSignalBlocker b23(watermarkTextEdit_);
    const QSignalBlocker b24(watermarkPosCombo_);
    const QSignalBlocker b25(watermarkOpacitySpin_);
    const QSignalBlocker b26(watermarkSizeSpin_);
    const QSignalBlocker b27(autoEnhanceCheck_);
    const QSignalBlocker b28(exposureSpin_);
    const QSignalBlocker b29(contrastSpin_);
    const QSignalBlocker b30(vibranceSpin_);
    const QSignalBlocker b31(warmthSpin_);
    const QSignalBlocker b32(claritySpin_);
    const QSignalBlocker b33(sharpenSpin_);
    const QSignalBlocker b34(denoiseSpin_);
    const QSignalBlocker b35(cutoutEnabledCheck_);
    const QSignalBlocker b36(cutoutEngineCombo_);
    const QSignalBlocker b37(cutoutInsetSpin_);
    const QSignalBlocker b38(cutoutFeatherSpin_);
    const QSignalBlocker b39(cutoutItersSpin_);
    const QSignalBlocker b40(aiUpscaleCheck_);
    const QSignalBlocker b41(aiUpscaleFactorCombo_);
    const QSignalBlocker b42(redactAutoFacesCheck_);
    const QSignalBlocker b43(redactEnabledCheck_);
    const QSignalBlocker b44(redactStyleCombo_);
    const QSignalBlocker b45(redactStrengthSpin_);
    const QSignalBlocker b46(filterCombo_);
    const QSignalBlocker b47(filterIntensitySpin_);
    const QSignalBlocker b48(highlightsSpin_);
    const QSignalBlocker b49(shadowsSpin_);
    const QSignalBlocker b50(dehazeSpin_);
    const QSignalBlocker b51(deblurSpin_);
    const QSignalBlocker b52(vignetteSpin_);
    const QSignalBlocker b53(flipHCheck_);
    const QSignalBlocker b54(flipVCheck_);
    const QSignalBlocker b55(straightenSpin_);
    const QSignalBlocker b56(namingTemplateEdit_);
    const QSignalBlocker b57(toneCurveWidget_);
    const QSignalBlocker b58(splitShHueSpin_);
    const QSignalBlocker b59(splitShSatSpin_);
    const QSignalBlocker b60(splitHiHueSpin_);
    const QSignalBlocker b61(splitHiSatSpin_);
    const QSignalBlocker b62(splitBalanceSpin_);
    const QSignalBlocker b63(skinSmoothSpin_);
    const QSignalBlocker b64(halationSpin_);
    const QSignalBlocker b65(filmGrainSpin_);
    const QSignalBlocker b66(chromaticSpin_);
    const QSignalBlocker b67(comicStylizeSpin_);
    const QSignalBlocker b68(useGpuAiCheck_);
    const QSignalBlocker b69(cutoutBgModeCombo_);
    const QSignalBlocker b70(cutoutBlurSpin_);
    const QSignalBlocker b71(cutoutRelightSpin_);
    const QSignalBlocker b72(cutoutBgImageEdit_);
    const QSignalBlocker b73(perspectiveEnabledCheck_);
    const QSignalBlocker b74(eraseEnabledCheck_);
    const QSignalBlocker b75(watermarkModeCombo_);
    const QSignalBlocker b76(watermarkLogoEdit_);
    const QSignalBlocker b77(watermarkLogoScaleSpin_);

    const int fltIdx = filterCombo_->findData(static_cast<int>(opts.enhance.filter));
    if (fltIdx >= 0) filterCombo_->setCurrentIndex(fltIdx);
    filterIntensitySpin_->setValue(std::clamp(opts.enhance.filterIntensity, 0, 100));

    autoEnhanceCheck_->setChecked(opts.enhance.autoEnhance);
    toneCurveWidget_->setCurve(opts.enhance.curve);
    exposureSpin_->setValue(std::clamp(opts.enhance.exposureEv, -2.0, 2.0));
    contrastSpin_->setValue(std::clamp(opts.enhance.contrast, -50, 50));
    highlightsSpin_->setValue(std::clamp(opts.enhance.highlights, -100, 100));
    shadowsSpin_->setValue(std::clamp(opts.enhance.shadows, -100, 100));
    vibranceSpin_->setValue(std::clamp(opts.enhance.vibrance, -50, 100));
    warmthSpin_->setValue(std::clamp(opts.enhance.warmth, -50, 50));
    dehazeSpin_->setValue(std::clamp(opts.enhance.dehaze, 0, 100));
    claritySpin_->setValue(std::clamp(opts.enhance.clarity, 0, 100));
    deblurSpin_->setValue(std::clamp(opts.enhance.deblur, 0, 100));
    sharpenSpin_->setValue(std::clamp(opts.enhance.sharpen, 0, 100));
    denoiseSpin_->setValue(std::clamp(opts.enhance.denoise, 0, 100));
    vignetteSpin_->setValue(std::clamp(opts.enhance.vignette, -100, 100));

    splitShHueSpin_->setValue(std::clamp(opts.enhance.splitTone.shadowHue, 0, 360));
    splitShSatSpin_->setValue(std::clamp(opts.enhance.splitTone.shadowSat, 0, 100));
    splitHiHueSpin_->setValue(std::clamp(opts.enhance.splitTone.highlightHue, 0, 360));
    splitHiSatSpin_->setValue(std::clamp(opts.enhance.splitTone.highlightSat, 0, 100));
    splitBalanceSpin_->setValue(std::clamp(opts.enhance.splitTone.balance, -100, 100));

    hslChannels_ = opts.enhance.hsl.channels;
    syncHslChannelControls();

    skinSmoothSpin_->setValue(std::clamp(opts.enhance.fx.skinSmooth, 0, 100));
    halationSpin_->setValue(std::clamp(opts.enhance.fx.halationGlow, 0, 100));
    filmGrainSpin_->setValue(std::clamp(opts.enhance.fx.filmGrain, 0, 100));
    chromaticSpin_->setValue(std::clamp(opts.enhance.fx.chromaticAberration, 0, 100));
    comicStylizeSpin_->setValue(std::clamp(opts.enhance.fx.comicStylize, 0, 100));

    if (core::AiEngine::isDirectMlSupported()) {
        useGpuAiCheck_->setChecked(opts.useGpuAi);
    }

    rotateQuarterTurns_ = ((opts.resize.rotateQuarterTurns % 4) + 4) % 4;
    flipHCheck_->setChecked(opts.resize.flipHorizontal);
    flipVCheck_->setChecked(opts.resize.flipVertical);
    straightenSpin_->setValue(std::clamp(opts.resize.straightenDegrees, -15.0, 15.0));
    perspectiveEnabledCheck_->setChecked(opts.perspective.enabled);
    eraseEnabledCheck_->setChecked(opts.erase.enabled);

    {
        const QSignalBlocker bcx(cropXSpin_);
        const QSignalBlocker bcy(cropYSpin_);
        const QSignalBlocker bcw(cropWSpin_);
        const QSignalBlocker bch(cropHSpin_);
        const QSignalBlocker bce(cropEnabledCheck_);
        cropEnabledCheck_->setChecked(opts.crop.enabled);
        if (opts.crop.width > 0 && opts.crop.height > 0) {
            cropXSpin_->setValue(opts.crop.x);
            cropYSpin_->setValue(opts.crop.y);
            cropWSpin_->setValue(opts.crop.width);
            cropHSpin_->setValue(opts.crop.height);
            previewWidget_->setCropRect(QRect(opts.crop.x, opts.crop.y, opts.crop.width, opts.crop.height));
        }
    }

    cutoutEnabledCheck_->setChecked(opts.cutout.enabled);
    const int ceIdx = cutoutEngineCombo_->findData(opts.cutout.useNeuralAi);
    if (ceIdx >= 0) cutoutEngineCombo_->setCurrentIndex(ceIdx);
    const int bgmIdx = cutoutBgModeCombo_->findData(static_cast<int>(opts.cutout.backgroundMode));
    if (bgmIdx >= 0) cutoutBgModeCombo_->setCurrentIndex(bgmIdx);
    cutoutBlurSpin_->setValue(std::clamp(opts.cutout.backgroundBlurRadius, 5, 60));
    cutoutRelightSpin_->setValue(std::clamp(opts.cutout.subjectRelight, -50, 50));
    cutoutColor1_ = QColor(opts.cutout.bgColor1R, opts.cutout.bgColor1G, opts.cutout.bgColor1B);
    cutoutColor2_ = QColor(opts.cutout.bgColor2R, opts.cutout.bgColor2G, opts.cutout.bgColor2B);
    updateColorSwatchButton(cutoutColor1Btn_, cutoutColor1_);
    updateColorSwatchButton(cutoutColor2Btn_, cutoutColor2_);
    cutoutBgImageEdit_->setText(QString::fromStdString(opts.cutout.backgroundImagePath));
    cutoutInsetSpin_->setEnabled(!opts.cutout.useNeuralAi);
    cutoutItersSpin_->setEnabled(!opts.cutout.useNeuralAi);
    cutoutInsetSpin_->setValue(std::clamp(opts.cutout.insetPercent, 2, 30));
    cutoutFeatherSpin_->setValue(std::clamp(opts.cutout.featherRadius, 0, 10));
    cutoutItersSpin_->setValue(std::clamp(opts.cutout.iterations, 1, 6));

    aiUpscaleCheck_->setChecked(opts.aiUpscale.enabled);
    const int upIdx = aiUpscaleFactorCombo_->findData(opts.aiUpscale.scaleFactor);
    if (upIdx >= 0) aiUpscaleFactorCombo_->setCurrentIndex(upIdx);

    redactEnabledCheck_->setChecked(opts.redaction.enabled);
    redactAutoFacesCheck_->setChecked(opts.redaction.autoRedactFaces);
    const int rsIdx = redactStyleCombo_->findData(static_cast<int>(opts.redaction.style));
    if (rsIdx >= 0) redactStyleCombo_->setCurrentIndex(rsIdx);
    redactStrengthSpin_->setValue(std::clamp(opts.redaction.strength, 4, 64));

    const int fmtIdx = formatCombo_->findData(static_cast<int>(opts.outputFormat));
    if (fmtIdx >= 0) formatCombo_->setCurrentIndex(fmtIdx);

    targetSizeCheck_->setChecked(opts.targetSize.enabled);
    targetSizeKbSpin_->setValue(std::clamp(opts.targetSize.maxKilobytes, 10, 50000));
    targetAutoScaleCheck_->setChecked(opts.targetSize.allowAutoDownscale);

    qualitySlider_->setValue(std::clamp(opts.quality, 1, 100));
    qualitySpin_->setValue(std::clamp(opts.quality, 1, 100));
    webpLosslessCheck_->setChecked(opts.webpLossless);
    jpegOptimizeCheck_->setChecked(opts.jpegOptimize);
    jpegProgressiveCheck_->setChecked(opts.jpegProgressive);
    pngCompSpin_->setValue(std::clamp(opts.pngCompression, 0, 9));
    stripExifCheck_->setChecked(opts.stripExif);
    if (!opts.outputSuffix.empty()) {
        suffixEdit_->setText(QString::fromStdString(opts.outputSuffix));
    }
    if (!opts.namingTemplate.empty()) {
        namingTemplateEdit_->setText(QString::fromStdString(opts.namingTemplate));
    }

    const int rmIdx = resizeModeCombo_->findData(static_cast<int>(opts.resize.mode));
    if (rmIdx >= 0) resizeModeCombo_->setCurrentIndex(rmIdx);
    widthSpin_->setValue(std::max(1, opts.resize.width));
    heightSpin_->setValue(std::max(1, opts.resize.height));
    keepAspectCheck_->setChecked(opts.resize.keepAspectRatio);
    scalePercentSpin_->setValue(std::clamp(opts.resize.scalePercent, 1.0, 500.0));
    const int interpIdx = interpolationCombo_->findData(static_cast<int>(opts.resize.interpolation));
    if (interpIdx >= 0) interpolationCombo_->setCurrentIndex(interpIdx);

    padEnabledCheck_->setChecked(opts.canvasPad.enabled);
    const QSize padAspect(opts.canvasPad.aspectWidth, opts.canvasPad.aspectHeight);
    for (int i = 0; i < padAspectCombo_->count(); ++i) {
        if (padAspectCombo_->itemData(i).toSize() == padAspect) {
            padAspectCombo_->setCurrentIndex(i);
            break;
        }
    }
    padPercentSpin_->setValue(std::clamp(opts.canvasPad.paddingPercent, 0, 30));
    const int bgIdx = padBgModeCombo_->findData(static_cast<int>(opts.canvasPad.backgroundMode));
    if (bgIdx >= 0) padBgModeCombo_->setCurrentIndex(bgIdx);
    padBgColor_ = QColor(opts.canvasPad.bgR, opts.canvasPad.bgG, opts.canvasPad.bgB);
    updateColorSwatchButton(padColorBtn_, padBgColor_);
    padColorBtn_->setEnabled(opts.canvasPad.backgroundMode == core::PadBackgroundMode::SolidColor);

    watermarkEnabledCheck_->setChecked(opts.watermark.enabled);
    const int wmmIdx = watermarkModeCombo_->findData(static_cast<int>(opts.watermark.mode));
    if (wmmIdx >= 0) watermarkModeCombo_->setCurrentIndex(wmmIdx);
    watermarkTextEdit_->setText(QString::fromStdString(opts.watermark.text));
    watermarkLogoEdit_->setText(QString::fromStdString(opts.watermark.logoPath));
    watermarkLogoScaleSpin_->setValue(std::clamp(opts.watermark.logoScalePercent, 3.0, 40.0));
    const int wmPosIdx = watermarkPosCombo_->findData(static_cast<int>(opts.watermark.position));
    if (wmPosIdx >= 0) watermarkPosCombo_->setCurrentIndex(wmPosIdx);
    watermarkOpacitySpin_->setValue(std::clamp(static_cast<int>(std::lround(opts.watermark.opacity * 100.0)), 5, 100));
    watermarkSizeSpin_->setValue(std::clamp(opts.watermark.sizePercent, 1.0, 15.0));
    watermarkColor_ = QColor(opts.watermark.r, opts.watermark.g, opts.watermark.b);
    updateColorSwatchButton(watermarkColorBtn_, watermarkColor_);

    onFormatChanged();
    onResizeModeChanged();
    updateCropControlsEnabledState();
    updateSectionEnabledStates();
}

void MainWindow::updateColorSwatchButton(QPushButton* btn, const QColor& color) {
    const QColor textCol = (color.lightness() > 135) ? QColor(20, 22, 28) : QColor(242, 245, 250);
    btn->setStyleSheet(QStringLiteral(
        "background-color: %1; color: %2; border: 1px solid #4A5264; font-weight: 600;")
        .arg(color.name(), textCol.name()));
    btn->setText(color.name().toUpper());
}

void MainWindow::onPickPadColor() {
    const QColor chosen = QColorDialog::getColor(padBgColor_, this, tr("Select Backdrop Color"));
    if (chosen.isValid()) {
        padBgColor_ = chosen;
        updateColorSwatchButton(padColorBtn_, padBgColor_);
        onOptionsChanged();
    }
}

void MainWindow::onPickWatermarkColor() {
    const QColor chosen = QColorDialog::getColor(watermarkColor_, this, tr("Select Watermark Color"));
    if (chosen.isValid()) {
        watermarkColor_ = chosen;
        updateColorSwatchButton(watermarkColorBtn_, watermarkColor_);
        onOptionsChanged();
    }
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
    }
}

void MainWindow::dropEvent(QDropEvent* event) {
    QStringList paths;
    for (const QUrl& url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            paths.append(url.toLocalFile());
        }
    }
    if (!paths.isEmpty()) {
        addPathsToQueue(paths);
    }
    event->acceptProposedAction();
}

void MainWindow::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat() &&
        !qobject_cast<QLineEdit*>(focusWidget())) {
        previewWidget_->setPeekOriginal(true);
        if (peekOriginalAction_) {
            const QSignalBlocker blocker(peekOriginalAction_);
            peekOriginalAction_->setChecked(true);
        }
        event->accept();
        return;
    }
    QMainWindow::keyPressEvent(event);
}

void MainWindow::keyReleaseEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        previewWidget_->setPeekOriginal(false);
        if (peekOriginalAction_) {
            const QSignalBlocker blocker(peekOriginalAction_);
            peekOriginalAction_->setChecked(false);
        }
    }
    QMainWindow::keyReleaseEvent(event);
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (batchThread_ && batchThread_->isRunning()) {
        const auto answer = QMessageBox::question(
            this,
            tr("Batch In Progress"),
            tr("A batch job is currently running. Cancel it and exit?"));
        if (answer != QMessageBox::Yes) {
            event->ignore();
            return;
        }
        onCancelBatch();
        batchThread_->wait(3000);
    }

    QSettings settings;
    settings.setValue("MainWindow/geometry", saveGeometry());
    settings.setValue("MainWindow/darkTheme", darkThemeEnabled_);
    settings.setValue("LastOutputDir", outputDirEdit_->text().trimmed());
    PresetManager::saveLastOptions(collectOptions());
    event->accept();
}

void MainWindow::onAddFiles() {
    const QStringList files = QFileDialog::getOpenFileNames(
        this,
        tr("Select Images"),
        QString(),
        tr("Images (*.jpg *.jpeg *.png *.webp *.bmp *.tif *.tiff);;All Files (*)"));
    if (!files.isEmpty()) {
        addPathsToQueue(files);
    }
}

void MainWindow::onAddFolder() {
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Select Folder of Images"));
    if (!dir.isEmpty()) {
        addPathsToQueue({dir});
    }
}

void MainWindow::addPathsToQueue(const QStringList& paths) {
    std::set<std::filesystem::path> existing(queuedFiles_.begin(), queuedFiles_.end());
    std::vector<std::pair<std::filesystem::path, QString>> newThumbTasks;
    int added = 0;

    auto tryAddFile = [&](const QFileInfo& fi) {
        if (!fi.exists() || !fi.isFile()) {
            return;
        }
        if (!isSupportedInputExtension(fi.suffix().toLower())) {
            return;
        }
        std::filesystem::path p = toStdPath(fi.canonicalFilePath().isEmpty()
                                                ? fi.absoluteFilePath()
                                                : fi.canonicalFilePath());
        if (existing.insert(p).second) {
            queuedFiles_.push_back(p);
            auto* item = new QListWidgetItem(fi.fileName(), queueList_);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(Qt::Checked);
            item->setToolTip(fi.absoluteFilePath());
            newThumbTasks.emplace_back(p, fi.absoluteFilePath());
            ++added;
        }
    };

    for (const QString& raw : paths) {
        QFileInfo fi(raw);
        if (fi.isDir()) {
            QDirIterator it(fi.absoluteFilePath(), QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                it.next();
                tryAddFile(it.fileInfo());
            }
        } else {
            tryAddFile(fi);
        }
    }

    queueCountLabel_->setText(tr("%1 files").arg(queuedFiles_.size()));
    updateCheckedBatchCount();
    saveCurrentBtn_->setEnabled(!queuedFiles_.empty() && !batchThread_);
    saveAsBtn_->setEnabled(!queuedFiles_.empty() && !batchThread_);
    findDuplicatesBtn_->setEnabled(queuedFiles_.size() >= 2 && !batchThread_);

    if (!newThumbTasks.empty()) {
        loadThumbnailsAsync(newThumbTasks);
    }

    if (added > 0 && queueList_->currentRow() < 0 && queueList_->count() > 0) {
        queueList_->setCurrentRow(0);
    }

    statusBar()->showMessage(tr("Added %1 image(s) to queue.").arg(added), 4000);
}

void MainWindow::loadThumbnailsAsync(const std::vector<std::pair<std::filesystem::path, QString>>& items) {
    QPointer<MainWindow> safeThis(this);
    (void)QtConcurrent::run([safeThis, items]() {
        for (const auto& [stdPath, qPath] : items) {
            if (!safeThis) {
                return;
            }
            QImageReader reader(qPath);
            reader.setAutoTransform(true);
            const QSize sz = reader.size();
            if (sz.isValid()) {
                reader.setScaledSize(sz.scaled(44, 44, Qt::KeepAspectRatio));
            }
            const QImage thumb = reader.read();
            if (thumb.isNull() || !safeThis) {
                continue;
            }
            QMetaObject::invokeMethod(safeThis, [safeThis, stdPath, thumb]() {
                if (!safeThis) return;
                for (int i = 0; i < static_cast<int>(safeThis->queuedFiles_.size()); ++i) {
                    if (safeThis->queuedFiles_[static_cast<std::size_t>(i)] == stdPath) {
                        if (auto* item = safeThis->queueList_->item(i)) {
                            item->setIcon(QIcon(QPixmap::fromImage(thumb)));
                        }
                        break;
                    }
                }
            }, Qt::QueuedConnection);
        }
    });
}

void MainWindow::onRemoveSelected() {
    const int row = queueList_->currentRow();
    if (row < 0 || row >= static_cast<int>(queuedFiles_.size())) {
        return;
    }

    queuedFiles_.erase(queuedFiles_.begin() + row);
    delete queueList_->takeItem(row);

    queueCountLabel_->setText(tr("%1 files").arg(queuedFiles_.size()));
    updateCheckedBatchCount();
    findDuplicatesBtn_->setEnabled(queuedFiles_.size() >= 2);

    if (queuedFiles_.empty()) {
        currentDecoded_.reset();
        currentIndex_ = -1;
        previewWidget_->clear();
        histogramWidget_->clear();
        lastProcessedQImage_ = QImage();
        sourceInfoLabel_->setText(tr("No image selected"));
        privacyRiskLabel_->setVisible(false);
        originalStatsLabel_->setText(tr("Original: —"));
        processedStatsLabel_->setText(tr("Output: —"));
        targetSizeBadgeLabel_->setVisible(false);
        ssimBadgeLabel_->setVisible(false);
        savingsBadgeLabel_->clear();
        metadataBadgeLabel_->clear();
        saveCurrentBtn_->setEnabled(false);
        saveAsBtn_->setEnabled(false);
    }
}

void MainWindow::onClearQueue() {
    queuedFiles_.clear();
    queueList_->clear();
    currentDecoded_.reset();
    currentIndex_ = -1;
    previewWidget_->clear();
    histogramWidget_->clear();
    lastProcessedQImage_ = QImage();
    queueCountLabel_->setText(tr("0 files"));
    updateCheckedBatchCount();
    saveCurrentBtn_->setEnabled(false);
    saveAsBtn_->setEnabled(false);
    findDuplicatesBtn_->setEnabled(false);
    sourceInfoLabel_->setText(tr("No image selected"));
    privacyRiskLabel_->setVisible(false);
    originalStatsLabel_->setText(tr("Original: —"));
    processedStatsLabel_->setText(tr("Output: —"));
    targetSizeBadgeLabel_->setVisible(false);
    ssimBadgeLabel_->setVisible(false);
    savingsBadgeLabel_->clear();
    metadataBadgeLabel_->clear();
}

void MainWindow::onBrowseOutputDir() {
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Select Output Folder"));
    if (!dir.isEmpty()) {
        outputDirEdit_->setText(dir);
    }
}

void MainWindow::onQueueSelectionChanged() {
    const int row = queueList_->currentRow();
    if (row < 0 || row >= static_cast<int>(queuedFiles_.size())) {
        return;
    }
    loadSelectedImage(row);
}

void MainWindow::loadSelectedImage(int row) {
    currentIndex_ = row;
    const auto& path = queuedFiles_[static_cast<std::size_t>(row)];

    auto loaded = core::ImageProcessor::loadFromFile(path);
    if (!loaded) {
        currentDecoded_.reset();
        saveCurrentBtn_->setEnabled(false);
        saveAsBtn_->setEnabled(false);
        const QString err = QString::fromStdString(loaded.error().message);
        previewWidget_->setErrorMessage(err);
        sourceInfoLabel_->setText(tr("Error: %1").arg(err));
        privacyRiskLabel_->setVisible(false);
        originalStatsLabel_->setText(tr("Invalid image"));
        processedStatsLabel_->setText(err);
        targetSizeBadgeLabel_->setVisible(false);
        ssimBadgeLabel_->setVisible(false);
        savingsBadgeLabel_->clear();
        metadataBadgeLabel_->clear();
        if (auto* item = queueList_->item(row)) {
            item->setForeground(QColor("#EF4444"));
        }
        statusBar()->showMessage(tr("Could not load image: %1").arg(err), 6000);
        return;
    }

    auto decodedPtr = std::make_shared<core::DecodedImage>(std::move(loaded.value()));
    currentDecoded_ = decodedPtr;
    saveCurrentBtn_->setEnabled(batchThread_ == nullptr);
    saveAsBtn_->setEnabled(batchThread_ == nullptr);

    const auto& s = decodedPtr->stats;
    const auto& m = decodedPtr->metadata;
    sourceInfoLabel_->setText(
        tr("%1 • %2 × %3 px • %4 ch • %5\nMetadata: %6%7")
            .arg(QString::fromStdString(core::formatToString(s.format)))
            .arg(s.width)
            .arg(s.height)
            .arg(s.channels)
            .arg(QString::fromStdString(core::formatBytesHuman(s.fileSizeBytes)))
            .arg(QString::fromStdString(m.summary()))
            .arg(decodedPtr->orientationBaked ? tr(" (Orientation fixed)") : QString()));

    privacyRiskLabel_->setVisible(true);
    if (m.hasGps) {
        privacyRiskLabel_->setText(tr("Privacy Alert: %1").arg(QString::fromStdString(m.privacySummary())));
        privacyRiskLabel_->setStyleSheet("color: #F87171; font-weight: 600; font-size: 11px;");
    } else if (m.hasPrivacyRisks()) {
        privacyRiskLabel_->setText(tr("Privacy Info: %1").arg(QString::fromStdString(m.privacySummary())));
        privacyRiskLabel_->setStyleSheet("color: #FBBF24; font-weight: 600; font-size: 11px;");
    } else {
        privacyRiskLabel_->setText(tr("Privacy: %1").arg(QString::fromStdString(m.privacySummary())));
        privacyRiskLabel_->setStyleSheet("color: #38D399; font-weight: 600; font-size: 11px;");
    }

    updateCropControlBounds(s.width, s.height);
    redactionBoxes_.clear();
    previewWidget_->setRedactionBoxes({});
    redactCountLabel_->setText(tr("0 redaction box(es) drawn"));

    eraseStrokes_.clear();
    previewWidget_->setEraseStrokes({});
    eraseCountLabel_->setText(tr("0 brush stroke(s) painted"));

    perspectiveCorners_ = {
        core::NormPoint2D{0.0f, 0.0f}, core::NormPoint2D{1.0f, 0.0f},
        core::NormPoint2D{1.0f, 1.0f}, core::NormPoint2D{0.0f, 1.0f}
    };
    previewWidget_->setPerspectiveCorners(perspectiveCorners_);
    {
        const QSignalBlocker bp(perspectiveEnabledCheck_);
        perspectiveEnabledCheck_->setChecked(false);
    }

    const QImage beforeQImg = matToQImage(decodedPtr->pixels);
    previewWidget_->setBeforeImage(beforeQImg);

    schedulePreview();
}

void MainWindow::updateCropControlBounds(int imgWidth, int imgHeight) {
    const QSignalBlocker bx(cropXSpin_);
    const QSignalBlocker by(cropYSpin_);
    const QSignalBlocker bw(cropWSpin_);
    const QSignalBlocker bh(cropHSpin_);

    cropXSpin_->setRange(0, std::max(0, imgWidth - 1));
    cropYSpin_->setRange(0, std::max(0, imgHeight - 1));
    cropWSpin_->setRange(1, std::max(1, imgWidth));
    cropHSpin_->setRange(1, std::max(1, imgHeight));

    cropXSpin_->setValue(0);
    cropYSpin_->setValue(0);
    cropWSpin_->setValue(std::max(1, imgWidth));
    cropHSpin_->setValue(std::max(1, imgHeight));

    previewWidget_->setCropRect(QRect(0, 0, imgWidth, imgHeight));
    updateCropControlsEnabledState();
}

void MainWindow::updateCropControlsEnabledState() {
    const bool enabled = cropEnabledCheck_->isChecked();
    cropXSpin_->setEnabled(enabled);
    cropYSpin_->setEnabled(enabled);
    cropWSpin_->setEnabled(enabled);
    cropHSpin_->setEnabled(enabled);
    resetCropBtn_->setEnabled(enabled);
}

core::ProcessingOptions MainWindow::collectOptions() const {
    core::ProcessingOptions opts;
    opts.outputFormat = static_cast<core::ImageFormat>(formatCombo_->currentData().toInt());
    opts.quality = qualitySpin_->value();
    opts.pngCompression = pngCompSpin_->value();
    opts.webpLossless = webpLosslessCheck_->isChecked();
    opts.jpegOptimize = jpegOptimizeCheck_->isChecked();
    opts.jpegProgressive = jpegProgressiveCheck_->isChecked();
    opts.stripExif = stripExifCheck_->isChecked();
    opts.allowOverwrite = false;
    opts.useGpuAi = useGpuAiCheck_->isChecked();
    opts.outputSuffix = suffixEdit_->text().trimmed().toStdString();
    opts.namingTemplate = namingTemplateEdit_->text().trimmed().toStdString();

    opts.targetSize.enabled = targetSizeCheck_->isChecked();
    opts.targetSize.maxKilobytes = targetSizeKbSpin_->value();
    opts.targetSize.allowAutoDownscale = targetAutoScaleCheck_->isChecked();

    opts.resize.mode = static_cast<core::ResizeMode>(resizeModeCombo_->currentData().toInt());
    opts.resize.width = widthSpin_->value();
    opts.resize.height = heightSpin_->value();
    opts.resize.keepAspectRatio = keepAspectCheck_->isChecked();
    opts.resize.scalePercent = scalePercentSpin_->value();
    opts.resize.interpolation =
        static_cast<core::InterpolationMethod>(interpolationCombo_->currentData().toInt());
    opts.resize.rotateQuarterTurns = rotateQuarterTurns_;
    opts.resize.flipHorizontal = flipHCheck_->isChecked();
    opts.resize.flipVertical = flipVCheck_->isChecked();
    opts.resize.straightenDegrees = straightenSpin_->value();

    opts.perspective.enabled = perspectiveEnabledCheck_->isChecked();
    opts.perspective.corners = perspectiveCorners_;

    opts.erase.enabled = eraseEnabledCheck_->isChecked() && !eraseStrokes_.isEmpty();
    opts.erase.strokes.assign(eraseStrokes_.begin(), eraseStrokes_.end());

    opts.crop.enabled = cropEnabledCheck_->isChecked();
    opts.crop.x = cropXSpin_->value();
    opts.crop.y = cropYSpin_->value();
    opts.crop.width = cropWSpin_->value();
    opts.crop.height = cropHSpin_->value();

    opts.enhance.filter = static_cast<core::PhotoFilter>(filterCombo_->currentData().toInt());
    opts.enhance.filterIntensity = filterIntensitySpin_->value();
    opts.enhance.autoEnhance = autoEnhanceCheck_->isChecked();
    opts.enhance.curve = toneCurveWidget_->curve();
    opts.enhance.exposureEv = exposureSpin_->value();
    opts.enhance.contrast = contrastSpin_->value();
    opts.enhance.highlights = highlightsSpin_->value();
    opts.enhance.shadows = shadowsSpin_->value();
    opts.enhance.vibrance = vibranceSpin_->value();
    opts.enhance.warmth = warmthSpin_->value();
    opts.enhance.dehaze = dehazeSpin_->value();
    opts.enhance.clarity = claritySpin_->value();
    opts.enhance.deblur = deblurSpin_->value();
    opts.enhance.sharpen = sharpenSpin_->value();
    opts.enhance.denoise = denoiseSpin_->value();
    opts.enhance.vignette = vignetteSpin_->value();
    opts.enhance.hsl.channels = hslChannels_;
    opts.enhance.splitTone.shadowHue = splitShHueSpin_->value();
    opts.enhance.splitTone.shadowSat = splitShSatSpin_->value();
    opts.enhance.splitTone.highlightHue = splitHiHueSpin_->value();
    opts.enhance.splitTone.highlightSat = splitHiSatSpin_->value();
    opts.enhance.splitTone.balance = splitBalanceSpin_->value();
    opts.enhance.fx.skinSmooth = skinSmoothSpin_->value();
    opts.enhance.fx.halationGlow = halationSpin_->value();
    opts.enhance.fx.filmGrain = filmGrainSpin_->value();
    opts.enhance.fx.chromaticAberration = chromaticSpin_->value();
    opts.enhance.fx.comicStylize = comicStylizeSpin_->value();

    opts.cutout.enabled = cutoutEnabledCheck_->isChecked();
    opts.cutout.useNeuralAi = cutoutEngineCombo_->currentData().toBool();
    opts.cutout.backgroundMode =
        static_cast<core::CutoutBackgroundMode>(cutoutBgModeCombo_->currentData().toInt());
    opts.cutout.backgroundBlurRadius = cutoutBlurSpin_->value();
    opts.cutout.subjectRelight = cutoutRelightSpin_->value();
    opts.cutout.bgColor1R = static_cast<uint8_t>(cutoutColor1_.red());
    opts.cutout.bgColor1G = static_cast<uint8_t>(cutoutColor1_.green());
    opts.cutout.bgColor1B = static_cast<uint8_t>(cutoutColor1_.blue());
    opts.cutout.bgColor2R = static_cast<uint8_t>(cutoutColor2_.red());
    opts.cutout.bgColor2G = static_cast<uint8_t>(cutoutColor2_.green());
    opts.cutout.bgColor2B = static_cast<uint8_t>(cutoutColor2_.blue());
    opts.cutout.backgroundImagePath = cutoutBgImageEdit_->text().trimmed().toStdString();
    opts.cutout.insetPercent = cutoutInsetSpin_->value();
    opts.cutout.featherRadius = cutoutFeatherSpin_->value();
    opts.cutout.iterations = cutoutItersSpin_->value();

    opts.aiUpscale.enabled = aiUpscaleCheck_->isChecked();
    opts.aiUpscale.scaleFactor = aiUpscaleFactorCombo_->currentData().toInt();

    opts.redaction.autoRedactFaces = redactAutoFacesCheck_->isChecked();
    opts.redaction.enabled = redactEnabledCheck_->isChecked() &&
                             (opts.redaction.autoRedactFaces || !redactionBoxes_.isEmpty());
    opts.redaction.style = static_cast<core::RedactionStyle>(redactStyleCombo_->currentData().toInt());
    opts.redaction.strength = redactStrengthSpin_->value();
    for (const QRect& r : redactionBoxes_) {
        opts.redaction.boxes.push_back(core::RedactionBox{r.x(), r.y(), r.width(), r.height()});
    }

    opts.canvasPad.enabled = padEnabledCheck_->isChecked();
    const QSize aspect = padAspectCombo_->currentData().toSize();
    opts.canvasPad.aspectWidth = std::max(1, aspect.width());
    opts.canvasPad.aspectHeight = std::max(1, aspect.height());
    opts.canvasPad.paddingPercent = padPercentSpin_->value();
    opts.canvasPad.backgroundMode =
        static_cast<core::PadBackgroundMode>(padBgModeCombo_->currentData().toInt());
    opts.canvasPad.bgR = static_cast<uint8_t>(padBgColor_.red());
    opts.canvasPad.bgG = static_cast<uint8_t>(padBgColor_.green());
    opts.canvasPad.bgB = static_cast<uint8_t>(padBgColor_.blue());

    opts.watermark.enabled = watermarkEnabledCheck_->isChecked();
    opts.watermark.mode = static_cast<core::WatermarkMode>(watermarkModeCombo_->currentData().toInt());
    opts.watermark.text = watermarkTextEdit_->text().toStdString();
    opts.watermark.logoPath = watermarkLogoEdit_->text().trimmed().toStdString();
    opts.watermark.logoScalePercent = watermarkLogoScaleSpin_->value();
    opts.watermark.position =
        static_cast<core::WatermarkPosition>(watermarkPosCombo_->currentData().toInt());
    opts.watermark.opacity = watermarkOpacitySpin_->value() / 100.0;
    opts.watermark.sizePercent = watermarkSizeSpin_->value();
    opts.watermark.r = static_cast<uint8_t>(watermarkColor_.red());
    opts.watermark.g = static_cast<uint8_t>(watermarkColor_.green());
    opts.watermark.b = static_cast<uint8_t>(watermarkColor_.blue());

    return opts;
}

std::filesystem::path MainWindow::resolveOutputDirectory() const {
    const QString customDir = outputDirEdit_->text().trimmed();
    if (!customDir.isEmpty()) {
        return toStdPath(customDir);
    }
    if (currentIndex_ >= 0 && currentIndex_ < static_cast<int>(queuedFiles_.size())) {
        return queuedFiles_[static_cast<std::size_t>(currentIndex_)].parent_path() / "pixelforge_output";
    }
    if (!queuedFiles_.empty()) {
        return queuedFiles_.front().parent_path() / "pixelforge_output";
    }
    return std::filesystem::current_path() / "pixelforge_output";
}

void MainWindow::onFormatChanged() {
    const auto fmt = static_cast<core::ImageFormat>(formatCombo_->currentData().toInt());
    const bool isPng = (fmt == core::ImageFormat::Png);
    const bool isWebP = (fmt == core::ImageFormat::WebP);
    const bool isJpegOrOrig = (fmt == core::ImageFormat::Jpeg || fmt == core::ImageFormat::Original);
    const bool targetActive = targetSizeCheck_->isChecked();

    webpLosslessCheck_->setEnabled(isWebP);
    jpegOptimizeCheck_->setEnabled(isJpegOrOrig);
    jpegProgressiveCheck_->setEnabled(isJpegOrOrig);
    targetSizeKbSpin_->setEnabled(targetActive);
    targetAutoScaleCheck_->setEnabled(targetActive);

    const bool lossyQualityActive = !targetActive && !isPng && !(isWebP && webpLosslessCheck_->isChecked());
    qualitySlider_->setEnabled(lossyQualityActive);
    qualitySpin_->setEnabled(lossyQualityActive);
    pngCompSpin_->setEnabled(isPng || fmt == core::ImageFormat::Original);

    onOptionsChanged();
}

void MainWindow::onTargetSizeToggled() {
    onFormatChanged();
}

void MainWindow::onResizeModeChanged() {
    const auto mode = static_cast<core::ResizeMode>(resizeModeCombo_->currentData().toInt());
    const bool hasDims = (mode == core::ResizeMode::FitWithin || mode == core::ResizeMode::ExactDimensions);
    const bool isPct = (mode == core::ResizeMode::Percentage);

    widthSpin_->setEnabled(hasDims);
    heightSpin_->setEnabled(hasDims);
    keepAspectCheck_->setEnabled(mode == core::ResizeMode::ExactDimensions);
    scalePercentSpin_->setEnabled(isPct);
    interpolationCombo_->setEnabled(mode != core::ResizeMode::None);

    onOptionsChanged();
}

void MainWindow::onCropSpinChanged() {
    if (currentDecoded_) {
        const int maxW = currentDecoded_->stats.width;
        const int maxH = currentDecoded_->stats.height;
        const QSignalBlocker bw(cropWSpin_);
        const QSignalBlocker bh(cropHSpin_);
        if (cropXSpin_->value() + cropWSpin_->value() > maxW) {
            cropWSpin_->setValue(std::max(1, maxW - cropXSpin_->value()));
        }
        if (cropYSpin_->value() + cropHSpin_->value() > maxH) {
            cropHSpin_->setValue(std::max(1, maxH - cropYSpin_->value()));
        }
    }

    previewWidget_->setCropRect(QRect(cropXSpin_->value(), cropYSpin_->value(),
                                      cropWSpin_->value(), cropHSpin_->value()));
    onOptionsChanged();
}

void MainWindow::onPreviewCropEdited(const QRect& rect) {
    {
        const QSignalBlocker bx(cropXSpin_);
        const QSignalBlocker by(cropYSpin_);
        const QSignalBlocker bw(cropWSpin_);
        const QSignalBlocker bh(cropHSpin_);
        const QSignalBlocker bc(cropEnabledCheck_);

        cropXSpin_->setValue(rect.x());
        cropYSpin_->setValue(rect.y());
        cropWSpin_->setValue(std::max(1, rect.width()));
        cropHSpin_->setValue(std::max(1, rect.height()));
        cropEnabledCheck_->setChecked(true);
    }
    updateCropControlsEnabledState();
    onOptionsChanged();
}

void MainWindow::onResetCrop() {
    if (!currentDecoded_) {
        return;
    }
    {
        const QSignalBlocker bc(cropEnabledCheck_);
        cropEnabledCheck_->setChecked(false);
    }
    updateCropControlBounds(currentDecoded_->stats.width, currentDecoded_->stats.height);
    onOptionsChanged();
}

void MainWindow::onApplyAspectPreset(double aspectWidth, double aspectHeight) {
    if (!currentDecoded_) {
        return;
    }
    const int imgW = currentDecoded_->stats.width;
    const int imgH = currentDecoded_->stats.height;
    const double targetRatio = aspectWidth / aspectHeight;
    const double imgRatio = static_cast<double>(imgW) / std::max(1, imgH);

    int cw = imgW;
    int ch = imgH;
    if (imgRatio > targetRatio) {
        cw = std::max(1, static_cast<int>(std::lround(imgH * targetRatio)));
    } else {
        ch = std::max(1, static_cast<int>(std::lround(imgW / targetRatio)));
    }
    const int cx = (imgW - cw) / 2;
    const int cy = (imgH - ch) / 2;

    {
        const QSignalBlocker bx(cropXSpin_);
        const QSignalBlocker by(cropYSpin_);
        const QSignalBlocker bw(cropWSpin_);
        const QSignalBlocker bh(cropHSpin_);
        const QSignalBlocker bc(cropEnabledCheck_);
        cropXSpin_->setValue(cx);
        cropYSpin_->setValue(cy);
        cropWSpin_->setValue(cw);
        cropHSpin_->setValue(ch);
        cropEnabledCheck_->setChecked(true);
    }

    updateCropControlsEnabledState();
    previewWidget_->setCropRect(QRect(cx, cy, cw, ch));
    onOptionsChanged();
}

void MainWindow::onOptionsChanged() {
    if (!uiInitialized_) {
        return;
    }
    updateSectionEnabledStates();
    if (!applyingHistory_) {
        pushUndoState(lastCommittedSnapshot_.options, lastCommittedSnapshot_.redactionBoxes,
                      lastCommittedSnapshot_.eraseStrokes, lastCommittedSnapshot_.perspectiveCorners);
        lastCommittedSnapshot_ = EditorSnapshot{
            collectOptions(), redactionBoxes_, eraseStrokes_, perspectiveCorners_};
    }
    if (!applyingPreset_ && presetCombo_->currentIndex() != 0) {
        const QSignalBlocker blocker(presetCombo_);
        presetCombo_->setCurrentIndex(0);
        deletePresetBtn_->setEnabled(false);
    }
    schedulePreview();
}

void MainWindow::updateSectionEnabledStates() {
    // AI Background Studio controls
    const bool cutOn = cutoutEnabledCheck_->isChecked();
    const bool isNeuralCut = cutoutEngineCombo_->currentData().toBool();
    const auto bgMode = static_cast<core::CutoutBackgroundMode>(cutoutBgModeCombo_->currentData().toInt());
    cutoutEngineCombo_->setEnabled(cutOn);
    cutoutBgModeCombo_->setEnabled(cutOn);
    cutoutFeatherSpin_->setEnabled(cutOn);
    cutoutInsetSpin_->setEnabled(cutOn && !isNeuralCut);
    cutoutItersSpin_->setEnabled(cutOn && !isNeuralCut);
    cutoutBlurSpin_->setEnabled(cutOn && bgMode == core::CutoutBackgroundMode::PortraitBokeh);
    cutoutRelightSpin_->setEnabled(cutOn);
    cutoutColor1Btn_->setEnabled(cutOn && (bgMode == core::CutoutBackgroundMode::SolidBackdrop ||
                                           bgMode == core::CutoutBackgroundMode::GradientBackdrop ||
                                           bgMode == core::CutoutBackgroundMode::CustomImage));
    cutoutColor2Btn_->setEnabled(cutOn && bgMode == core::CutoutBackgroundMode::GradientBackdrop);
    cutoutBgImageEdit_->setEnabled(cutOn && bgMode == core::CutoutBackgroundMode::CustomImage);
    if (cutoutBgBrowseBtn_) cutoutBgBrowseBtn_->setEnabled(cutOn && bgMode == core::CutoutBackgroundMode::CustomImage);

    // AI Upscale
    aiUpscaleFactorCombo_->setEnabled(aiUpscaleCheck_->isChecked());

    // Magic Eraser (always allow adjusting brush size before painting)
    eraseBrushSpin_->setEnabled(true);

    // Privacy Redaction
    const bool redOn = redactEnabledCheck_->isChecked();
    redactAutoFacesCheck_->setEnabled(redOn);
    redactStyleCombo_->setEnabled(redOn);
    redactStrengthSpin_->setEnabled(redOn);

    // Canvas Framing Pad
    const bool padOn = padEnabledCheck_->isChecked();
    padAspectCombo_->setEnabled(padOn);
    padPercentSpin_->setEnabled(padOn);
    padBgModeCombo_->setEnabled(padOn);
    padColorBtn_->setEnabled(padOn &&
        static_cast<core::PadBackgroundMode>(padBgModeCombo_->currentData().toInt()) ==
        core::PadBackgroundMode::SolidColor);

    // Watermark
    const bool wmOn = watermarkEnabledCheck_->isChecked();
    const auto wmMode = static_cast<core::WatermarkMode>(watermarkModeCombo_->currentData().toInt());
    const bool wmHasText = (wmMode == core::WatermarkMode::Text || wmMode == core::WatermarkMode::TextAndLogo);
    const bool wmHasLogo = (wmMode == core::WatermarkMode::ImageLogo || wmMode == core::WatermarkMode::TextAndLogo);
    watermarkModeCombo_->setEnabled(wmOn);
    watermarkTextEdit_->setEnabled(wmOn && wmHasText);
    watermarkSizeSpin_->setEnabled(wmOn && wmHasText);
    watermarkColorBtn_->setEnabled(wmOn && wmHasText);
    watermarkLogoEdit_->setEnabled(wmOn && wmHasLogo);
    if (wmLogoBrowseBtn_) wmLogoBrowseBtn_->setEnabled(wmOn && wmHasLogo);
    watermarkLogoScaleSpin_->setEnabled(wmOn && wmHasLogo);
    watermarkPosCombo_->setEnabled(wmOn);
    watermarkOpacitySpin_->setEnabled(wmOn);
}

void MainWindow::pushUndoState(const core::ProcessingOptions& prevOptions,
                               const QVector<QRect>& prevBoxes,
                               const QVector<core::EraseStroke>& prevErase,
                               const std::array<core::NormPoint2D, 4>& prevPerspective) {
    undoStack_.push_back(EditorSnapshot{prevOptions, prevBoxes, prevErase, prevPerspective});
    if (undoStack_.size() > 50) {
        undoStack_.erase(undoStack_.begin());
    }
    redoStack_.clear();
    updateUndoRedoActions();
}

void MainWindow::restoreSnapshot(const core::ProcessingOptions& opts,
                                 const QVector<QRect>& boxes,
                                 const QVector<core::EraseStroke>& eraseStrokes,
                                 const std::array<core::NormPoint2D, 4>& perspectiveCorners) {
    applyingHistory_ = true;
    applyOptionsToUi(opts);
    redactionBoxes_ = boxes;
    previewWidget_->setRedactionBoxes(boxes);
    redactCountLabel_->setText(tr("%1 redaction box(es) drawn").arg(boxes.size()));
    {
        const QSignalBlocker b(redactEnabledCheck_);
        redactEnabledCheck_->setChecked(opts.redaction.autoRedactFaces || !boxes.isEmpty());
    }

    eraseStrokes_ = eraseStrokes;
    previewWidget_->setEraseStrokes(eraseStrokes);
    eraseCountLabel_->setText(tr("%1 brush stroke(s) painted").arg(eraseStrokes.size()));
    {
        const QSignalBlocker b(eraseEnabledCheck_);
        eraseEnabledCheck_->setChecked(opts.erase.enabled && !eraseStrokes.isEmpty());
    }

    perspectiveCorners_ = perspectiveCorners;
    previewWidget_->setPerspectiveCorners(perspectiveCorners);
    {
        const QSignalBlocker b(perspectiveEnabledCheck_);
        perspectiveEnabledCheck_->setChecked(opts.perspective.enabled);
    }

    applyingHistory_ = false;
    lastCommittedSnapshot_ = EditorSnapshot{
        collectOptions(), redactionBoxes_, eraseStrokes_, perspectiveCorners_};
    updateUndoRedoActions();
    schedulePreview();
}

void MainWindow::updateUndoRedoActions() {
    if (undoAction_) undoAction_->setEnabled(!undoStack_.empty());
    if (redoAction_) redoAction_->setEnabled(!redoStack_.empty());
}

void MainWindow::onUndo() {
    if (undoStack_.empty()) return;
    redoStack_.push_back(EditorSnapshot{
        collectOptions(), redactionBoxes_, eraseStrokes_, perspectiveCorners_});
    EditorSnapshot prev = std::move(undoStack_.back());
    undoStack_.pop_back();
    restoreSnapshot(prev.options, prev.redactionBoxes, prev.eraseStrokes, prev.perspectiveCorners);
    statusBar()->showMessage(tr("Undid edit"), 2500);
}

void MainWindow::onRedo() {
    if (redoStack_.empty()) return;
    undoStack_.push_back(EditorSnapshot{
        collectOptions(), redactionBoxes_, eraseStrokes_, perspectiveCorners_});
    EditorSnapshot next = std::move(redoStack_.back());
    redoStack_.pop_back();
    restoreSnapshot(next.options, next.redactionBoxes, next.eraseStrokes, next.perspectiveCorners);
    statusBar()->showMessage(tr("Redid edit"), 2500);
}

void MainWindow::onRotateLeft() {
    rotateQuarterTurns_ = (rotateQuarterTurns_ + 3) % 4;
    onOptionsChanged();
}

void MainWindow::onRotateRight() {
    rotateQuarterTurns_ = (rotateQuarterTurns_ + 1) % 4;
    onOptionsChanged();
}

void MainWindow::schedulePreview() {
    if (!currentDecoded_) {
        return;
    }
    previewDebounceTimer_.start();
}

void MainWindow::installWheelGuard(QWidget* root) {
    auto* guard = new WheelGuardFilter(this);
    for (auto* combo : root->findChildren<QComboBox*>()) {
        combo->setFocusPolicy(Qt::StrongFocus);
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        combo->setMinimumContentsLength(10);
        combo->installEventFilter(guard);
    }
    for (auto* spin : root->findChildren<QAbstractSpinBox*>()) {
        spin->setFocusPolicy(Qt::StrongFocus);
        spin->installEventFilter(guard);
    }
    for (auto* slider : root->findChildren<QSlider*>()) {
        slider->setFocusPolicy(Qt::StrongFocus);
        slider->installEventFilter(guard);
    }
}

void MainWindow::onRunPreview() {
    if (!currentDecoded_) {
        return;
    }

    if (activePreviewCancel_) {
        activePreviewCancel_->store(true, std::memory_order_relaxed);
    }
    auto cancelToken = std::make_shared<std::atomic<bool>>(false);
    activePreviewCancel_ = cancelToken;

    const std::uint64_t reqId = ++previewRequestCounter_;
    const auto decoded = currentDecoded_;
    const core::ProcessingOptions opts = collectOptions();
    const auto stageCache = previewStageCache_;
    const auto cacheMutex = stageCacheMutex_;

    previewProgressBar_->setValue(5);
    previewProgressBar_->setVisible(true);
    previewStageLabel_->setText(tr("Rendering preview..."));
    previewStageLabel_->setVisible(true);

    QPointer<MainWindow> safeThis(this);
    auto future = QtConcurrent::run([safeThis, reqId, decoded, opts, cancelToken, stageCache, cacheMutex]() -> PreviewRenderResult {
        PreviewRenderResult out;
        out.requestId = reqId;

        std::lock_guard<std::mutex> cacheLock(*cacheMutex);
        auto res = core::ImageProcessor::processDecoded(
            *decoded,
            opts,
            cancelToken.get(),
            [safeThis, reqId](int pct, const std::string& stage) {
                if (!safeThis) return;
                const QString qStage = QString::fromStdString(stage);
                QMetaObject::invokeMethod(safeThis, [safeThis, reqId, pct, qStage]() {
                    if (!safeThis || reqId != safeThis->previewRequestCounter_) return;
                    safeThis->previewProgressBar_->setValue(pct);
                    safeThis->previewStageLabel_->setText(
                        tr("Preview (%1%): %2").arg(pct).arg(qStage));
                }, Qt::QueuedConnection);
            },
            stageCache.get());

        if (!res) {
            out.cancelled = (res.error().code == core::ErrorCode::Cancelled);
            out.success = false;
            out.errorMessage = QString::fromStdString(res.error().message);
            return out;
        }

        out.processed = std::move(res.value());
        out.afterImage.loadFromData(
            out.processed.encodedBytes.data(),
            static_cast<int>(out.processed.encodedBytes.size()));

        if (out.afterImage.isNull()) {
            out.success = false;
            out.errorMessage = QStringLiteral("Failed to decode processed preview image.");
            return out;
        }

        out.success = true;
        return out;
    });

    previewWatcher_.setFuture(future);
}

void MainWindow::onPreviewFinished() {
    const PreviewRenderResult res = previewWatcher_.result();
    if (res.requestId != previewRequestCounter_) {
        return;
    }

    previewProgressBar_->setVisible(false);
    previewStageLabel_->setVisible(false);

    if (res.cancelled) {
        return;
    }

    if (!res.success) {
        processedStatsLabel_->setText(tr("Preview error: %1").arg(res.errorMessage));
        savingsBadgeLabel_->clear();
        ssimBadgeLabel_->setVisible(false);
        targetSizeBadgeLabel_->setVisible(false);
        statusBar()->showMessage(res.errorMessage, 5000);
        return;
    }

    lastProcessedQImage_ = res.afterImage;
    previewWidget_->setAfterImage(res.afterImage);
    histogramWidget_->setHistogram(res.processed.histogram);
    updateStatsComparison(res.processed);
}

void MainWindow::updateStatsComparison(const core::ProcessedImage& processed) {
    const auto& orig = processed.originalStats;
    const auto& out = processed.outputStats;

    originalStatsLabel_->setText(
        tr("Original: %1 • %2×%3 • %4")
            .arg(QString::fromStdString(core::formatToString(orig.format)))
            .arg(orig.width)
            .arg(orig.height)
            .arg(QString::fromStdString(core::formatBytesHuman(orig.fileSizeBytes))));

    processedStatsLabel_->setText(
        tr("Output: %1 • %2×%3 • %4 (%5 ms)")
            .arg(QString::fromStdString(core::formatToString(out.format)))
            .arg(out.width)
            .arg(out.height)
            .arg(QString::fromStdString(core::formatBytesHuman(out.fileSizeBytes)))
            .arg(processed.elapsedMs, 0, 'f', 1));

    if (processed.targetSizeUsed) {
        targetSizeBadgeLabel_->setVisible(true);
        if (processed.targetSizeMet) {
            targetSizeBadgeLabel_->setText(tr("Auto-Q %1% ✓").arg(processed.achievedQuality));
            targetSizeBadgeLabel_->setStyleSheet(
                "color: #7DB3FF; font-weight: 700; padding: 2px 8px; "
                "background: #1B2C45; border-radius: 4px;");
        } else {
            targetSizeBadgeLabel_->setText(tr("Target Unmet"));
            targetSizeBadgeLabel_->setStyleSheet(
                "color: #FBBF24; font-weight: 700; padding: 2px 8px; "
                "background: #362A16; border-radius: 4px;");
        }
    } else {
        targetSizeBadgeLabel_->setVisible(false);
    }

    ssimBadgeLabel_->setVisible(true);
    ssimBadgeLabel_->setText(tr("SSIM %1%").arg(processed.ssimPercent, 0, 'f', 1));
    ssimBadgeLabel_->setStyleSheet(
        processed.ssimPercent >= 95.0
            ? "color: #C4B5FD; font-weight: 700; padding: 2px 8px; background: #27203E; border-radius: 4px;"
            : "color: #FBBF24; font-weight: 700; padding: 2px 8px; background: #362A16; border-radius: 4px;");

    const double origBytes = static_cast<double>(std::max<std::uint64_t>(1, orig.fileSizeBytes));
    const double deltaPct =
        ((static_cast<double>(out.fileSizeBytes) - origBytes) / origBytes) * 100.0;

    if (out.fileSizeBytes <= orig.fileSizeBytes) {
        savingsBadgeLabel_->setText(tr("%1% smaller").arg(std::abs(deltaPct), 0, 'f', 1));
        savingsBadgeLabel_->setStyleSheet(
            "color: #38D399; font-weight: 700; padding: 2px 8px; "
            "background: #17332B; border-radius: 4px;");
    } else {
        savingsBadgeLabel_->setText(tr("+%1% larger").arg(deltaPct, 0, 'f', 1));
        savingsBadgeLabel_->setStyleSheet(
            "color: #F59E0B; font-weight: 700; padding: 2px 8px; "
            "background: #362A16; border-radius: 4px;");
    }

    if (stripExifCheck_->isChecked()) {
        if (processed.originalMetadata.hasAnyMetadata() && !processed.outputMetadata.hasAnyMetadata()) {
            metadataBadgeLabel_->setText(tr("Metadata Stripped ✓"));
            metadataBadgeLabel_->setStyleSheet(
                "color: #7DB3FF; font-weight: 600; padding: 2px 8px; "
                "background: #1B2C45; border-radius: 4px;");
        } else {
            metadataBadgeLabel_->setText(tr("Clean ✓"));
            metadataBadgeLabel_->setStyleSheet(
                "color: #9CA6B8; font-weight: 600; padding: 2px 8px; "
                "background: #242832; border-radius: 4px;");
        }
    } else {
        if (processed.outputMetadata.hasAnyMetadata()) {
            metadataBadgeLabel_->setText(tr("Metadata Kept ✓"));
            metadataBadgeLabel_->setStyleSheet(
                "color: #FBBF24; font-weight: 600; padding: 2px 8px; "
                "background: #362A16; border-radius: 4px;");
        } else {
            metadataBadgeLabel_->setText(tr("Clean ✓"));
            metadataBadgeLabel_->setStyleSheet(
                "color: #9CA6B8; font-weight: 600; padding: 2px 8px; "
                "background: #242832; border-radius: 4px;");
        }
    }

    previewWidget_->setLabels(
        tr("◀ BEFORE (%1×%2)").arg(orig.width).arg(orig.height),
        tr("AFTER (%1×%2) ▶").arg(out.width).arg(out.height));
}

void MainWindow::onSaveCurrent() {
    if (currentIndex_ < 0 || currentIndex_ >= static_cast<int>(queuedFiles_.size())) {
        return;
    }

    const auto& inputPath = queuedFiles_[static_cast<std::size_t>(currentIndex_)];
    const auto outDir = resolveOutputDirectory();
    const auto opts = collectOptions();

    auto res = core::ImageProcessor::processAndSaveFile(inputPath, outDir, opts);
    if (!res) {
        QMessageBox::warning(this, tr("Export Failed"),
                             QString::fromStdString(res.error().message));
        return;
    }

    const auto& item = res.value();
    statusBar()->showMessage(
        tr("Saved: %1 (%2 • SSIM %3%)")
            .arg(toQString(item.outputPath))
            .arg(QString::fromStdString(core::formatBytesHuman(item.outputStats.fileSizeBytes)))
            .arg(item.ssimPercent, 0, 'f', 1),
        7000);
}

void MainWindow::onSaveAsCurrent() {
    if (!currentDecoded_ || currentIndex_ < 0 || currentIndex_ >= static_cast<int>(queuedFiles_.size())) {
        return;
    }

    const auto opts = collectOptions();
    const auto targetFmt = core::ImageProcessor::resolveTargetFormat(
        opts.outputFormat, currentDecoded_->stats.format);
    const std::filesystem::path& srcPath = queuedFiles_[static_cast<std::size_t>(currentIndex_)];
    const QString suggestedExt = QString::fromStdString(core::extensionForFormat(targetFmt));
    const QString suggestedPath = toQString(
        srcPath.parent_path() / (srcPath.stem().string() + "_processed" + suggestedExt.toStdString()));

    const QString chosen = QFileDialog::getSaveFileName(
        this,
        tr("Save Processed Image As"),
        suggestedPath,
        tr("Images (*%1);;All Files (*)").arg(suggestedExt));
    if (chosen.isEmpty()) {
        return;
    }

    const std::filesystem::path dstPath = toStdPath(chosen);
    std::error_code ec;
    if (std::filesystem::weakly_canonical(dstPath, ec) ==
        std::filesystem::weakly_canonical(srcPath, ec)) {
        const auto confirm = QMessageBox::warning(
            this,
            tr("Overwrite Original?"),
            tr("You selected the original source file. Overwrite it?"),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (confirm != QMessageBox::Yes) {
            return;
        }
    }

    auto processed = core::ImageProcessor::processDecoded(*currentDecoded_, opts);
    if (!processed) {
        QMessageBox::warning(this, tr("Export Failed"),
                             QString::fromStdString(processed.error().message));
        return;
    }

    std::ofstream outFile(dstPath, std::ios::binary | std::ios::trunc);
    if (!outFile) {
        QMessageBox::warning(this, tr("Save Failed"),
                             tr("Could not open '%1' for writing.").arg(chosen));
        return;
    }
    const auto& bytes = processed.value().encodedBytes;
    outFile.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    outFile.flush();
    if (!outFile) {
        QMessageBox::warning(this, tr("Save Failed"),
                             tr("Failed while writing to '%1'.").arg(chosen));
        return;
    }

    statusBar()->showMessage(
        tr("Saved As: %1 (%2 • SSIM %3%)")
            .arg(chosen)
            .arg(QString::fromStdString(core::formatBytesHuman(processed.value().outputStats.fileSizeBytes)))
            .arg(processed.value().ssimPercent, 0, 'f', 1),
        7000);
}

void MainWindow::onStartBatch() {
    const auto selectedInputs = checkedQueuedFiles();
    if (selectedInputs.empty() || batchThread_) {
        return;
    }

    // Cancel any heavy preview so batch processing gets full CPU immediately
    if (activePreviewCancel_) {
        activePreviewCancel_->store(true, std::memory_order_relaxed);
    }

    lastBatchOutputDir_ = resolveOutputDirectory();
    const auto opts = collectOptions();

    updateBatchControlsState(true);
    batchProgressBar_->setRange(0, 100);
    batchProgressBar_->setValue(0);
    batchProgressBar_->setFormat(QStringLiteral("%p%"));

    batchThread_ = new QThread(this);
    batchWorker_ = new BatchWorker(selectedInputs, lastBatchOutputDir_, opts);
    batchWorker_->moveToThread(batchThread_);

    connect(batchThread_, &QThread::started, batchWorker_, &BatchWorker::run);
    connect(batchWorker_, &BatchWorker::overallProgressChanged,
            this, &MainWindow::onBatchOverallProgress);
    connect(batchWorker_, &BatchWorker::itemCompleted,
            this, &MainWindow::onBatchProgress);
    connect(batchWorker_, &BatchWorker::finished, this, &MainWindow::onBatchFinished);
    connect(batchWorker_, &BatchWorker::finished, batchThread_, &QThread::quit);
    connect(batchThread_, &QThread::finished, batchWorker_, &QObject::deleteLater);
    connect(batchThread_, &QThread::finished, batchThread_, &QObject::deleteLater);

    batchThread_->start();
    statusBar()->showMessage(tr("Batch processing started..."));
}

void MainWindow::onCancelBatch() {
    if (batchWorker_) {
        batchWorker_->requestCancel();
        statusBar()->showMessage(tr("Cancelling batch..."));
    }
}

void MainWindow::onBatchOverallProgress(int percent, const QString& stage) {
    batchProgressBar_->setValue(std::clamp(percent, 0, 100));
    statusBar()->showMessage(tr("Batch (%1%): %2").arg(percent).arg(stage));
}

void MainWindow::onBatchProgress(int completed, int total, const core::BatchItemResult& item) {
    // Parallel batch finishes items out of order, so locate the exact row by inputPath
    int row = -1;
    for (int i = 0; i < static_cast<int>(queuedFiles_.size()); ++i) {
        if (queuedFiles_[static_cast<std::size_t>(i)] == item.inputPath) {
            row = i;
            break;
        }
    }

    if (row >= 0 && row < queueList_->count()) {
        auto* listItem = queueList_->item(row);
        const QString baseName = QFileInfo(toQString(item.inputPath)).fileName();
        if (item.success) {
            const double orig = static_cast<double>(std::max<std::uint64_t>(1, item.originalStats.fileSizeBytes));
            const double pct = ((static_cast<double>(item.outputStats.fileSizeBytes) - orig) / orig) * 100.0;
            listItem->setText(tr("%1  [✓ %2%]").arg(baseName).arg(pct, 0, 'f', 1));
            listItem->setForeground(QColor("#38D399"));
        } else {
            listItem->setText(tr("%1  [✗ Failed]").arg(baseName));
            listItem->setToolTip(QString::fromStdString(item.errorMessage));
            listItem->setForeground(QColor("#EF4444"));
        }
    }
    statusBar()->showMessage(tr("Completed %1 of %2 files...").arg(completed).arg(total));
}

void MainWindow::onBatchFinished(const core::BatchSummary& summary) {
    batchThread_ = nullptr;
    batchWorker_ = nullptr;
    updateBatchControlsState(false);

    const std::int64_t savedBytes =
        static_cast<std::int64_t>(summary.totalOriginalBytes) -
        static_cast<std::int64_t>(summary.totalOutputBytes);

    QString msg = tr("Succeeded: %1 / %2\nFailed: %3\nElapsed: %4 ms (%5 threads)\nOriginal Total: %6\nOutput Total: %7")
                      .arg(summary.succeeded)
                      .arg(summary.totalFiles)
                      .arg(summary.failed)
                      .arg(summary.elapsedMs, 0, 'f', 0)
                      .arg(summary.threadsUsed)
                      .arg(QString::fromStdString(core::formatBytesHuman(summary.totalOriginalBytes)))
                      .arg(QString::fromStdString(core::formatBytesHuman(summary.totalOutputBytes)));

    if (savedBytes >= 0) {
        msg += tr("\nTotal Saved: %1")
                   .arg(QString::fromStdString(core::formatBytesHuman(static_cast<std::uint64_t>(savedBytes))));
    }
    if (summary.cancelled) {
        msg = tr("Batch was cancelled.\n\n") + msg;
    }

    QMessageBox box(this);
    box.setWindowTitle(tr("Batch Complete"));
    box.setIcon(QMessageBox::Information);
    box.setText(msg);
    auto* openDirBtn = box.addButton(tr("Open Output Folder"), QMessageBox::ActionRole);
    box.addButton(QMessageBox::Ok);
    box.exec();

    if (box.clickedButton() == openDirBtn && !lastBatchOutputDir_.empty()) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(toQString(lastBatchOutputDir_)));
    }

    statusBar()->showMessage(tr("Batch finished: %1 succeeded, %2 failed in %3 ms.")
                                 .arg(summary.succeeded)
                                 .arg(summary.failed)
                                 .arg(summary.elapsedMs, 0, 'f', 0),
                             8000);
}

void MainWindow::updateBatchControlsState(bool running) {
    const bool hasChecked = !checkedQueuedFiles().empty();
    runBatchBtn_->setEnabled(!running && hasChecked);
    exportPdfBtn_->setEnabled(!running && hasChecked);
    saveCurrentBtn_->setEnabled(!running && currentDecoded_ != nullptr);
    saveAsBtn_->setEnabled(!running && currentDecoded_ != nullptr);
    cancelBatchBtn_->setVisible(running);
    batchProgressBar_->setVisible(running);
}

void MainWindow::onResetAllOptions() {
    core::ProcessingOptions defaults;
    applyingPreset_ = true;
    applyOptionsToUi(defaults);
    applyingPreset_ = false;
    presetCombo_->setCurrentIndex(0);
    onClearRedactions();
    onClearEraseStrokes();
    onResetPerspective();
    onResetCrop();
}

void MainWindow::onResetEnhance() {
    const QSignalBlocker b1(autoEnhanceCheck_);
    const QSignalBlocker b2(exposureSpin_);
    const QSignalBlocker b3(contrastSpin_);
    const QSignalBlocker b4(vibranceSpin_);
    const QSignalBlocker b5(warmthSpin_);
    const QSignalBlocker b6(claritySpin_);
    const QSignalBlocker b7(sharpenSpin_);
    const QSignalBlocker b8(denoiseSpin_);
    const QSignalBlocker b9(filterCombo_);
    const QSignalBlocker b10(filterIntensitySpin_);
    const QSignalBlocker b11(highlightsSpin_);
    const QSignalBlocker b12(shadowsSpin_);
    const QSignalBlocker b13(dehazeSpin_);
    const QSignalBlocker b14(deblurSpin_);
    const QSignalBlocker b15(vignetteSpin_);
    const QSignalBlocker b16(toneCurveWidget_);
    const QSignalBlocker b17(splitShHueSpin_);
    const QSignalBlocker b18(splitShSatSpin_);
    const QSignalBlocker b19(splitHiHueSpin_);
    const QSignalBlocker b20(splitHiSatSpin_);
    const QSignalBlocker b21(splitBalanceSpin_);
    filterCombo_->setCurrentIndex(0);
    filterIntensitySpin_->setValue(80);
    autoEnhanceCheck_->setChecked(false);
    toneCurveWidget_->setCurve(core::ToneCurveOptions{});
    exposureSpin_->setValue(0.0);
    contrastSpin_->setValue(0);
    highlightsSpin_->setValue(0);
    shadowsSpin_->setValue(0);
    vibranceSpin_->setValue(0);
    warmthSpin_->setValue(0);
    dehazeSpin_->setValue(0);
    claritySpin_->setValue(0);
    deblurSpin_->setValue(0);
    sharpenSpin_->setValue(0);
    denoiseSpin_->setValue(0);
    vignetteSpin_->setValue(0);
    splitShHueSpin_->setValue(210);
    splitShSatSpin_->setValue(0);
    splitHiHueSpin_->setValue(38);
    splitHiSatSpin_->setValue(0);
    splitBalanceSpin_->setValue(0);
    onOptionsChanged();
}

void MainWindow::onClearRedactions() {
    redactionBoxes_.clear();
    previewWidget_->setRedactionBoxes({});
    redactCountLabel_->setText(tr("0 redaction box(es) drawn"));
    const QSignalBlocker b(redactEnabledCheck_);
    redactEnabledCheck_->setChecked(false);
    onOptionsChanged();
}

void MainWindow::onRedactionBoxesEdited(const QVector<QRect>& boxes) {
    redactionBoxes_ = boxes;
    redactCountLabel_->setText(tr("%1 redaction box(es) drawn").arg(boxes.size()));
    if (!boxes.isEmpty()) {
        const QSignalBlocker b(redactEnabledCheck_);
        redactEnabledCheck_->setChecked(true);
    }
    onOptionsChanged();
}

void MainWindow::onFindDuplicates() {
    if (queuedFiles_.size() < 2) {
        return;
    }
    findDuplicatesBtn_->setEnabled(false);
    statusBar()->showMessage(tr("Scanning %1 images for perceptual duplicates (dHash)...").arg(queuedFiles_.size()));

    const auto filesCopy = queuedFiles_;
    QPointer<MainWindow> safeThis(this);
    (void)QtConcurrent::run([safeThis, filesCopy]() {
        const auto scan = core::DuplicateDetector::findDuplicates(filesCopy, 5);
        QMetaObject::invokeMethod(safeThis, [safeThis, scan]() {
            if (!safeThis) return;
            safeThis->findDuplicatesBtn_->setEnabled(safeThis->queuedFiles_.size() >= 2);
            if (scan.duplicateIndices.empty()) {
                QMessageBox::information(safeThis, tr("Duplicate Scan"),
                                         tr("No near-duplicate images detected across %1 files.").arg(scan.totalScanned));
                return;
            }

            std::set<std::size_t> dupSet(scan.duplicateIndices.begin(), scan.duplicateIndices.end());
            for (std::size_t idx : dupSet) {
                if (idx < static_cast<std::size_t>(safeThis->queueList_->count())) {
                    auto* item = safeThis->queueList_->item(static_cast<int>(idx));
                    const QString base = QFileInfo(toQString(safeThis->queuedFiles_[idx])).fileName();
                    item->setText(base + tr("  [Duplicate]"));
                    item->setForeground(QColor("#FBBF24"));
                }
            }

            const auto answer = QMessageBox::question(
                safeThis,
                tr("Duplicates Found"),
                tr("Found %1 near-duplicate image(s) (highlighted in amber).\nRemove them from the queue? (Originals on disk are untouched.)")
                    .arg(dupSet.size()));
            if (answer == QMessageBox::Yes) {
                std::vector<std::filesystem::path> kept;
                for (std::size_t i = 0; i < safeThis->queuedFiles_.size(); ++i) {
                    if (!dupSet.contains(i)) {
                        kept.push_back(safeThis->queuedFiles_[i]);
                    }
                }
                safeThis->onClearQueue();
                QStringList qKept;
                for (const auto& p : kept) qKept.append(toQString(p));
                safeThis->addPathsToQueue(qKept);
            }
        }, Qt::QueuedConnection);
    });
}

void MainWindow::onCompareFormats() {
    if (!currentDecoded_) {
        QMessageBox::information(this, tr("Compare Formats"),
                                 tr("Select an image in the queue first."));
        return;
    }

    const core::ProcessingOptions baseOpts = collectOptions();
    const std::array<core::ImageFormat, 3> formats = {
        core::ImageFormat::Jpeg,
        core::ImageFormat::Png,
        core::ImageFormat::WebP
    };

    struct RowResult {
        core::ImageFormat fmt;
        bool ok = false;
        std::uint64_t bytes = 0;
        double ssim = 0.0;
        double ms = 0.0;
        QString err;
    };

    std::vector<RowResult> results;
    for (auto fmt : formats) {
        core::ProcessingOptions o = baseOpts;
        o.outputFormat = fmt;
        auto res = core::ImageProcessor::processDecoded(*currentDecoded_, o);
        RowResult r{fmt};
        if (res) {
            r.ok = true;
            r.bytes = res.value().outputStats.fileSizeBytes;
            r.ssim = res.value().ssimPercent;
            r.ms = res.value().elapsedMs;
        } else {
            r.err = QString::fromStdString(res.error().message);
        }
        results.push_back(r);
    }

    QDialog dlg(this);
    dlg.setWindowTitle(tr("Format Benchmark — JPEG vs PNG vs WebP"));
    dlg.resize(560, 250);
    auto* lay = new QVBoxLayout(&dlg);

    auto* info = new QLabel(
        tr("Original: %1 (%2 × %3)")
            .arg(QString::fromStdString(core::formatBytesHuman(currentDecoded_->stats.fileSizeBytes)))
            .arg(currentDecoded_->stats.width)
            .arg(currentDecoded_->stats.height));
    lay->addWidget(info);

    auto* table = new QTableWidget(3, 5, &dlg);
    table->setHorizontalHeaderLabels({tr("Format"), tr("Output Size"), tr("Savings"), tr("SSIM Fidelity"), tr("Time")});
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);

    const double origBytes = static_cast<double>(std::max<std::uint64_t>(1, currentDecoded_->stats.fileSizeBytes));
    for (int i = 0; i < 3; ++i) {
        const auto& r = results[static_cast<std::size_t>(i)];
        table->setItem(i, 0, new QTableWidgetItem(QString::fromStdString(core::formatToString(r.fmt))));
        if (r.ok) {
            const double deltaPct = ((static_cast<double>(r.bytes) - origBytes) / origBytes) * 100.0;
            table->setItem(i, 1, new QTableWidgetItem(QString::fromStdString(core::formatBytesHuman(r.bytes))));
            table->setItem(i, 2, new QTableWidgetItem(QStringLiteral("%1%").arg(deltaPct, 0, 'f', 1)));
            table->setItem(i, 3, new QTableWidgetItem(QStringLiteral("%1%").arg(r.ssim, 0, 'f', 1)));
            table->setItem(i, 4, new QTableWidgetItem(QStringLiteral("%1 ms").arg(r.ms, 0, 'f', 1)));
        } else {
            table->setItem(i, 1, new QTableWidgetItem(tr("Error")));
            table->setItem(i, 2, new QTableWidgetItem(r.err));
        }
    }
    lay->addWidget(table);

    auto* btnRow = new QHBoxLayout();
    auto* useJpg = new QPushButton(tr("Use JPEG"));
    auto* usePng = new QPushButton(tr("Use PNG"));
    auto* useWebp = new QPushButton(tr("Use WebP"));
    auto* closeBtn = new QPushButton(tr("Close"));
    auto pickFormat = [&](core::ImageFormat f) {
        const int idx = formatCombo_->findData(static_cast<int>(f));
        if (idx >= 0) formatCombo_->setCurrentIndex(idx);
        dlg.accept();
    };
    connect(useJpg, &QPushButton::clicked, &dlg, [&]() { pickFormat(core::ImageFormat::Jpeg); });
    connect(usePng, &QPushButton::clicked, &dlg, [&]() { pickFormat(core::ImageFormat::Png); });
    connect(useWebp, &QPushButton::clicked, &dlg, [&]() { pickFormat(core::ImageFormat::WebP); });
    connect(closeBtn, &QPushButton::clicked, &dlg, &QDialog::reject);

    btnRow->addWidget(useJpg);
    btnRow->addWidget(usePng);
    btnRow->addWidget(useWebp);
    btnRow->addStretch();
    btnRow->addWidget(closeBtn);
    lay->addLayout(btnRow);
    dlg.exec();
}

void MainWindow::onToggleWatchFolder(bool checked) {
    if (!checked) {
        if (watchWatcher_) {
            watchWatcher_->deleteLater();
            watchWatcher_ = nullptr;
        }
        watchedDir_.clear();
        watchKnownFiles_.clear();
        statusBar()->showMessage(tr("Watch Folder stopped."), 4000);
        return;
    }

    const QString dir = QFileDialog::getExistingDirectory(this, tr("Select Folder to Watch (Auto-Pilot)"));
    if (dir.isEmpty()) {
        const QSignalBlocker blocker(watchFolderAction_);
        watchFolderAction_->setChecked(false);
        return;
    }

    watchedDir_ = dir;
    watchKnownFiles_.clear();
    QDirIterator it(watchedDir_, QDir::Files);
    while (it.hasNext()) {
        watchKnownFiles_.insert(it.next());
    }

    watchWatcher_ = new QFileSystemWatcher(this);
    watchWatcher_->addPath(watchedDir_);
    connect(watchWatcher_, &QFileSystemWatcher::directoryChanged,
            this, &MainWindow::onWatchDirectoryChanged);

    statusBar()->showMessage(tr("Watching '%1' — new images will auto-export!").arg(watchedDir_), 8000);
}

void MainWindow::onWatchDirectoryChanged() {
    watchSettleTimer_.start();
}

void MainWindow::onProcessWatchPending() {
    if (watchedDir_.isEmpty()) return;

    std::vector<std::filesystem::path> newInputs;
    QDirIterator it(watchedDir_, QDir::Files);
    while (it.hasNext()) {
        const QString filePath = it.next();
        const QFileInfo fi(filePath);
        if (!watchKnownFiles_.contains(filePath) && isSupportedInputExtension(fi.suffix().toLower())) {
            watchKnownFiles_.insert(filePath);
            newInputs.push_back(toStdPath(filePath));
        }
    }

    if (newInputs.empty()) return;

    const auto outDir = outputDirEdit_->text().trimmed().isEmpty()
        ? (toStdPath(watchedDir_) / "pixelforge_output")
        : toStdPath(outputDirEdit_->text().trimmed());
    const auto opts = collectOptions();

    QPointer<MainWindow> safeThis(this);
    (void)QtConcurrent::run([safeThis, newInputs, outDir, opts]() {
        const auto summary = core::BatchProcessor::processBatch(newInputs, outDir, opts);
        QMetaObject::invokeMethod(safeThis, [safeThis, summary]() {
            if (!safeThis) return;
            safeThis->statusBar()->showMessage(
                tr("Watch Folder processed %1 new image(s) (%2 failed).")
                    .arg(summary.succeeded).arg(summary.failed),
                6000);
        }, Qt::QueuedConnection);
    });
}

void MainWindow::onShowAbout() {
    const int modelsReady =
        (core::AiEngine::isFaceModelAvailable() ? 1 : 0) +
        (core::AiEngine::isBgRemovalModelAvailable() ? 1 : 0) +
        (core::AiEngine::isUpscaleModelAvailable() ? 1 : 0);

    QMessageBox::about(
        this,
        tr("About PixelForge Pro"),
        tr("<h3>PixelForge Pro v2.0.0</h3>"
           "<p>100% Offline C++20, Qt 6 Widgets, OpenCV &amp; ONNX Runtime AI Studio (DirectML GPU + CPU).</p>"
           "<p><b>Offline Neural AI Models Ready:</b> %1 / 3 "
           "(YuNet Face Privacy, RMBG-1.4 Bg Studio, Real-ESRGAN Upscaler)<br>"
           "<b>DirectML GPU Acceleration:</b> %2</p>"
           "<p><b>Shortcuts:</b><br>"
           "• <b>Ctrl+O / Ctrl+Shift+O</b>: Add Images / Folder<br>"
           "• <b>Ctrl+V / Ctrl+C</b>: Paste Clipboard Image / Copy Processed Result<br>"
           "• <b>Ctrl+Z / Ctrl+Y</b>: Undo / Redo (50 steps)<br>"
           "• <b>Ctrl+S / Ctrl+Shift+S / Ctrl+B</b>: Export / Save As / Process Batch<br>"
           "• <b>Space (Hold)</b>: Peek Original<br>"
           "• <b>C / R / E / P</b>: Crop / Privacy Redact / Magic Eraser / Perspective Quad<br>"
           "• <b>0 / 1 / Double-Click</b>: Zoom Fit / 100%</p>"
           "<p>Copyright © 2026 PixelForge Studio (MIT License)</p>")
            .arg(modelsReady)
            .arg(core::AiEngine::isDirectMlSupported() ? tr("Available (Auto Fallback Safe)") : tr("CPU Only")));
}

void MainWindow::syncHslChannelControls() {
    if (!hslBandCombo_) return;
    const int idx = std::clamp(hslBandCombo_->currentData().toInt(), 0, 6);
    const QSignalBlocker bh(hslHueSpin_);
    const QSignalBlocker bs(hslSatSpin_);
    const QSignalBlocker bl(hslLumSpin_);
    const auto& ch = hslChannels_[static_cast<std::size_t>(idx)];
    hslHueSpin_->setValue(ch.hue);
    hslSatSpin_->setValue(ch.sat);
    hslLumSpin_->setValue(ch.lum);
}

void MainWindow::onQueueItemChanged() {
    updateCheckedBatchCount();
}

std::vector<std::filesystem::path> MainWindow::checkedQueuedFiles() const {
    std::vector<std::filesystem::path> out;
    for (int i = 0; i < queueList_->count() && i < static_cast<int>(queuedFiles_.size()); ++i) {
        if (queueList_->item(i)->checkState() == Qt::Checked) {
            out.push_back(queuedFiles_[static_cast<std::size_t>(i)]);
        }
    }
    return out;
}

void MainWindow::updateCheckedBatchCount() {
    const std::size_t count = checkedQueuedFiles().size();
    runBatchBtn_->setText(tr("Process Batch (%1)").arg(count));
    runBatchBtn_->setEnabled(!batchThread_ && count > 0);
    exportPdfBtn_->setEnabled(!batchThread_ && count > 0);
}

void MainWindow::onToggleTheme() {
    darkThemeEnabled_ = !darkThemeEnabled_;
    if (auto* qapp = qobject_cast<QApplication*>(QCoreApplication::instance())) {
        if (darkThemeEnabled_) applyModernDarkTheme(*qapp);
        else applyCleanLightTheme(*qapp);
    }
    if (themeToggleAction_) {
        themeToggleAction_->setText(darkThemeEnabled_ ? tr("Light Theme") : tr("Dark Theme"));
    }
}

void MainWindow::onCopyProcessedToClipboard() {
    if (lastProcessedQImage_.isNull()) {
        statusBar()->showMessage(tr("No processed image ready to copy yet."), 3000);
        return;
    }
    QGuiApplication::clipboard()->setImage(lastProcessedQImage_);
    statusBar()->showMessage(tr("Copied processed image (%1×%2) to clipboard!")
                                 .arg(lastProcessedQImage_.width())
                                 .arg(lastProcessedQImage_.height()), 4000);
}

void MainWindow::onPasteFromClipboard() {
    const QMimeData* mime = QGuiApplication::clipboard()->mimeData();
    if (mime && mime->hasUrls()) {
        QStringList paths;
        for (const QUrl& u : mime->urls()) {
            if (u.isLocalFile()) paths.append(u.toLocalFile());
        }
        if (!paths.isEmpty()) {
            addPathsToQueue(paths);
            return;
        }
    }

    const QImage clipImg = QGuiApplication::clipboard()->image();
    if (clipImg.isNull()) {
        statusBar()->showMessage(tr("Clipboard does not contain an image or file path."), 3500);
        return;
    }

    const QString cacheDir = QStandardPaths::writableLocation(QStandardPaths::TempLocation) + "/PixelForgeClipboard";
    QDir().mkpath(cacheDir);
    const QString filePath = QString("%1/clipboard_%2.png")
                                 .arg(cacheDir)
                                 .arg(QDateTime::currentMSecsSinceEpoch());
    if (clipImg.save(filePath, "PNG")) {
        addPathsToQueue({filePath});
        if (queueList_->count() > 0) {
            queueList_->setCurrentRow(queueList_->count() - 1);
        }
        statusBar()->showMessage(tr("Pasted clipboard image into PixelForge!"), 3500);
    }
}

void MainWindow::onSaveProject() {
    const QString path = QFileDialog::getSaveFileName(
        this, tr("Save PixelForge Project"), QString(), tr("PixelForge Project (*.pxf)"));
    if (path.isEmpty()) return;

    ProjectState state;
    for (const auto& p : queuedFiles_) state.queueFiles.append(toQString(p));
    state.options = collectOptions();

    QString err;
    if (PresetManager::saveProjectFile(path, state, &err)) {
        statusBar()->showMessage(tr("Saved project: %1").arg(path), 4000);
    } else {
        QMessageBox::warning(this, tr("Save Project Failed"), err);
    }
}

void MainWindow::onLoadProject() {
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Open PixelForge Project"), QString(), tr("PixelForge Project (*.pxf)"));
    if (path.isEmpty()) return;

    ProjectState state;
    QString err;
    if (!PresetManager::loadProjectFile(path, state, &err)) {
        QMessageBox::warning(this, tr("Load Project Failed"), err);
        return;
    }

    onClearQueue();
    addPathsToQueue(state.queueFiles);

    applyingHistory_ = true;
    applyOptionsToUi(state.options);
    eraseStrokes_.assign(state.options.erase.strokes.begin(), state.options.erase.strokes.end());
    previewWidget_->setEraseStrokes(eraseStrokes_);
    eraseCountLabel_->setText(tr("%1 brush stroke(s) painted").arg(eraseStrokes_.size()));
    perspectiveCorners_ = state.options.perspective.corners;
    previewWidget_->setPerspectiveCorners(perspectiveCorners_);
    applyingHistory_ = false;
    lastCommittedSnapshot_ = EditorSnapshot{
        collectOptions(), redactionBoxes_, eraseStrokes_, perspectiveCorners_};
    schedulePreview();
    statusBar()->showMessage(tr("Loaded project: %1").arg(path), 4000);
}

void MainWindow::onExportContactSheetPdf() {
    const auto inputs = checkedQueuedFiles();
    if (inputs.empty()) return;

    const QString pdfPath = QFileDialog::getSaveFileName(
        this, tr("Export Multi-Page PDF / Contact Sheet"),
        tr("pixelforge_contact_sheet.pdf"), tr("PDF Documents (*.pdf)"));
    if (pdfPath.isEmpty()) return;

    const auto answer = QMessageBox::question(
        this, tr("PDF Layout"),
        tr("Export as 2×2 Contact Sheet grid per page?\n(Choose No for 1 full processed image per page)"),
        QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel);
    if (answer == QMessageBox::Cancel) return;

    const bool contactSheet = (answer == QMessageBox::Yes);
    const core::ProcessingOptions opts = collectOptions();

    QPrinter printer(QPrinter::HighResolution);
    printer.setOutputFormat(QPrinter::PdfFormat);
    printer.setOutputFileName(pdfPath);
    printer.setPageSize(QPageSize(QPageSize::A4));

    QPainter painter(&printer);
    if (!painter.isActive()) {
        QMessageBox::warning(this, tr("PDF Export Failed"), tr("Could not open PDF printer output."));
        return;
    }

    const QRect pageRect = printer.pageLayout().paintRectPixels(printer.resolution());
    const int margin = pageRect.width() / 24;
    int renderedCount = 0;

    for (std::size_t i = 0; i < inputs.size(); ++i) {
        auto processed = core::ImageProcessor::processFileToMemory(inputs[i], opts);
        if (!processed) continue;
        QImage img;
        img.loadFromData(processed.value().encodedBytes.data(),
                         static_cast<int>(processed.value().encodedBytes.size()));
        if (img.isNull()) continue;

        if (contactSheet) {
            const int slot = renderedCount % 4;
            if (renderedCount > 0 && slot == 0) {
                printer.newPage();
            }
            const int col = slot % 2;
            const int row = slot / 2;
            const int cellW = (pageRect.width() - margin * 3) / 2;
            const int cellH = (pageRect.height() - margin * 3) / 2;
            const int x = pageRect.left() + margin + col * (cellW + margin);
            const int y = pageRect.top() + margin + row * (cellH + margin);
            const QRect imgBox(x, y, cellW, cellH - margin);
            const QSize scaled = img.size().scaled(imgBox.size(), Qt::KeepAspectRatio);
            const QRect drawRect(x + (imgBox.width() - scaled.width()) / 2,
                                 y + (imgBox.height() - scaled.height()) / 2,
                                 scaled.width(), scaled.height());
            painter.drawImage(drawRect, img);
            painter.drawText(QRect(x, y + cellH - margin, cellW, margin),
                             Qt::AlignCenter,
                             QString("%1 (%2×%3)")
                                 .arg(QFileInfo(toQString(inputs[i])).fileName())
                                 .arg(processed.value().outputStats.width)
                                 .arg(processed.value().outputStats.height));
        } else {
            if (renderedCount > 0) printer.newPage();
            const QRect imgBox = pageRect.adjusted(margin, margin, -margin, -margin);
            const QSize scaled = img.size().scaled(imgBox.size(), Qt::KeepAspectRatio);
            const QRect drawRect(imgBox.left() + (imgBox.width() - scaled.width()) / 2,
                                 imgBox.top() + (imgBox.height() - scaled.height()) / 2,
                                 scaled.width(), scaled.height());
            painter.drawImage(drawRect, img);
        }
        ++renderedCount;
    }

    painter.end();
    statusBar()->showMessage(tr("Exported PDF (%1 image(s)): %2").arg(renderedCount).arg(pdfPath), 6000);
}

void MainWindow::onEraseStrokesEdited(const QVector<core::EraseStroke>& strokes) {
    eraseStrokes_ = strokes;
    eraseCountLabel_->setText(tr("%1 brush stroke(s) painted").arg(strokes.size()));
    if (!strokes.isEmpty()) {
        const QSignalBlocker b(eraseEnabledCheck_);
        eraseEnabledCheck_->setChecked(true);
    }
    onOptionsChanged();
}

void MainWindow::onClearEraseStrokes() {
    eraseStrokes_.clear();
    previewWidget_->setEraseStrokes({});
    eraseCountLabel_->setText(tr("0 brush stroke(s) painted"));
    const QSignalBlocker b(eraseEnabledCheck_);
    eraseEnabledCheck_->setChecked(false);
    onOptionsChanged();
}

void MainWindow::onPerspectiveCornersEdited(const std::array<core::NormPoint2D, 4>& corners) {
    perspectiveCorners_ = corners;
    if (!perspectiveEnabledCheck_->isChecked()) {
        const QSignalBlocker b(perspectiveEnabledCheck_);
        perspectiveEnabledCheck_->setChecked(true);
    }
    onOptionsChanged();
}

void MainWindow::onResetPerspective() {
    perspectiveCorners_ = {
        core::NormPoint2D{0.0f, 0.0f}, core::NormPoint2D{1.0f, 0.0f},
        core::NormPoint2D{1.0f, 1.0f}, core::NormPoint2D{0.0f, 1.0f}
    };
    previewWidget_->setPerspectiveCorners(perspectiveCorners_);
    const QSignalBlocker b(perspectiveEnabledCheck_);
    perspectiveEnabledCheck_->setChecked(false);
    onOptionsChanged();
}

void MainWindow::onPickCutoutColor1() {
    const QColor chosen = QColorDialog::getColor(cutoutColor1_, this, tr("Select Primary Backdrop Color"));
    if (chosen.isValid()) {
        cutoutColor1_ = chosen;
        updateColorSwatchButton(cutoutColor1Btn_, cutoutColor1_);
        onOptionsChanged();
    }
}

void MainWindow::onPickCutoutColor2() {
    const QColor chosen = QColorDialog::getColor(cutoutColor2_, this, tr("Select Secondary Gradient Color"));
    if (chosen.isValid()) {
        cutoutColor2_ = chosen;
        updateColorSwatchButton(cutoutColor2Btn_, cutoutColor2_);
        onOptionsChanged();
    }
}

void MainWindow::onBrowseCutoutBgImage() {
    const QString file = QFileDialog::getOpenFileName(
        this, tr("Select Background Image"), QString(),
        tr("Images (*.jpg *.jpeg *.png *.webp *.bmp);;All Files (*)"));
    if (!file.isEmpty()) {
        cutoutBgImageEdit_->setText(file);
    }
}

void MainWindow::onBrowseWatermarkLogo() {
    const QString file = QFileDialog::getOpenFileName(
        this, tr("Select PNG Logo Watermark"), QString(),
        tr("Images (*.png *.webp *.jpg *.jpeg);;All Files (*)"));
    if (!file.isEmpty()) {
        watermarkLogoEdit_->setText(file);
    }
}

} // namespace pixelforge::ui
