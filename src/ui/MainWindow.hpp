#pragma once

#include "core/ImageProcessor.hpp"
#include "core/Types.hpp"
#include "ui/ImageWorkers.hpp"
#include "ui/PresetManager.hpp"

#include <QColor>
#include <QFutureWatcher>
#include <QMainWindow>
#include <QSet>
#include <QTimer>
#include <QVector>

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <filesystem>
#include <memory>
#include <vector>

class QAction;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFileSystemWatcher;
class QLabel;
class QLineEdit;
class QListWidget;
class QProgressBar;
class QPushButton;
class QSlider;
class QSpinBox;
class QTabWidget;
class QThread;

namespace pixelforge::ui {

class ComparisonPreviewWidget;
class HistogramWidget;
class ToneCurveWidget;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;

private slots:
    void onAddFiles();
    void onAddFolder();
    void onRemoveSelected();
    void onClearQueue();
    void onBrowseOutputDir();
    void onQueueSelectionChanged();
    void onPresetSelected(int index);
    void onSavePreset();
    void onDeletePreset();
    void onOptionsChanged();
    void onFormatChanged();
    void onTargetSizeToggled();
    void onResizeModeChanged();
    void onCropSpinChanged();
    void onPreviewCropEdited(const QRect& rect);
    void onResetCrop();
    void onApplyAspectPreset(double aspectWidth, double aspectHeight);
    void onPickPadColor();
    void onPickWatermarkColor();
    void onRunPreview();
    void onPreviewFinished();
    void onSaveCurrent();
    void onSaveAsCurrent();
    void onStartBatch();
    void onCancelBatch();
    void onBatchOverallProgress(int percent, const QString& stage);
    void onBatchProgress(int completed, int total, const pixelforge::core::BatchItemResult& item);
    void onBatchFinished(const pixelforge::core::BatchSummary& summary);
    void onFindDuplicates();
    void onCompareFormats();
    void onToggleWatchFolder(bool checked);
    void onWatchDirectoryChanged();
    void onProcessWatchPending();
    void onResetEnhance();
    void onClearRedactions();
    void onRedactionBoxesEdited(const QVector<QRect>& boxes);
    void onShowAbout();
    void onUndo();
    void onRedo();
    void onRotateLeft();
    void onRotateRight();
    void onResetAllOptions();
    void onToggleTheme();
    void onCopyProcessedToClipboard();
    void onPasteFromClipboard();
    void onSaveProject();
    void onLoadProject();
    void onExportContactSheetPdf();
    void onEraseStrokesEdited(const QVector<pixelforge::core::EraseStroke>& strokes);
    void onClearEraseStrokes();
    void onPerspectiveCornersEdited(const std::array<pixelforge::core::NormPoint2D, 4>& corners);
    void onResetPerspective();
    void onPickCutoutColor1();
    void onPickCutoutColor2();
    void onBrowseCutoutBgImage();
    void onBrowseWatermarkLogo();
    void onQueueItemChanged();

private:
    void setupUi();
    void setupToolbar();
    void setupShortcuts();
    void reloadPresetCombo(const QString& selectName = {});
    void applyOptionsToUi(const core::ProcessingOptions& opts);
    void addPathsToQueue(const QStringList& paths);
    void loadSelectedImage(int row);
    [[nodiscard]] core::ProcessingOptions collectOptions() const;
    [[nodiscard]] std::filesystem::path resolveOutputDirectory() const;
    void updateCropControlBounds(int imgWidth, int imgHeight);
    void updateCropControlsEnabledState();
    void updateStatsComparison(const core::ProcessedImage& processed);
    void updateBatchControlsState(bool running);
    void updateColorSwatchButton(QPushButton* btn, const QColor& color);
    void loadThumbnailsAsync(const std::vector<std::pair<std::filesystem::path, QString>>& items);
    void installWheelGuard(QWidget* root);
    void pushUndoState(const core::ProcessingOptions& prevOptions,
                       const QVector<QRect>& prevBoxes,
                       const QVector<core::EraseStroke>& prevErase,
                       const std::array<core::NormPoint2D, 4>& prevPerspective);
    void restoreSnapshot(const core::ProcessingOptions& opts,
                         const QVector<QRect>& boxes,
                         const QVector<core::EraseStroke>& eraseStrokes,
                         const std::array<core::NormPoint2D, 4>& perspectiveCorners);
    void updateUndoRedoActions();
    void updateSectionEnabledStates();
    void updateCheckedBatchCount();
    [[nodiscard]] std::vector<std::filesystem::path> checkedQueuedFiles() const;
    void syncHslChannelControls();
    void schedulePreview();

    struct EditorSnapshot {
        core::ProcessingOptions options;
        QVector<QRect> redactionBoxes;
        QVector<core::EraseStroke> eraseStrokes;
        std::array<core::NormPoint2D, 4> perspectiveCorners{
            core::NormPoint2D{0.0f, 0.0f},
            core::NormPoint2D{1.0f, 0.0f},
            core::NormPoint2D{1.0f, 1.0f},
            core::NormPoint2D{0.0f, 1.0f}
        };
    };

    // Queue & state
    std::vector<std::filesystem::path> queuedFiles_;
    std::shared_ptr<const core::DecodedImage> currentDecoded_;
    int currentIndex_ = -1;
    std::uint64_t previewRequestCounter_ = 0;
    std::shared_ptr<std::atomic<bool>> activePreviewCancel_;
    std::shared_ptr<core::ProcessingStageCache> previewStageCache_;
    std::shared_ptr<std::mutex> stageCacheMutex_;
    std::vector<ProcessingPreset> presets_;
    bool uiInitialized_ = false;
    bool applyingPreset_ = false;
    bool applyingHistory_ = false;
    std::vector<EditorSnapshot> undoStack_;
    std::vector<EditorSnapshot> redoStack_;
    EditorSnapshot lastCommittedSnapshot_;

    // Async helpers
    QTimer previewDebounceTimer_;
    QFutureWatcher<PreviewRenderResult> previewWatcher_;
    QThread* batchThread_ = nullptr;
    BatchWorker* batchWorker_ = nullptr;
    std::filesystem::path lastBatchOutputDir_;

    // Toolbar actions
    QAction* undoAction_ = nullptr;
    QAction* redoAction_ = nullptr;
    QAction* themeToggleAction_ = nullptr;
    QAction* splitModeAction_ = nullptr;
    QAction* sideBySideAction_ = nullptr;
    QAction* peekOriginalAction_ = nullptr;
    QAction* cropToolAction_ = nullptr;
    QAction* redactToolAction_ = nullptr;
    QAction* eraseToolAction_ = nullptr;
    QAction* perspectiveToolAction_ = nullptr;
    QAction* gridOverlayAction_ = nullptr;
    QAction* watchFolderAction_ = nullptr;
    bool darkThemeEnabled_ = true;
    QImage lastProcessedQImage_;

    // Watch folder auto-pilot
    QFileSystemWatcher* watchWatcher_ = nullptr;
    QTimer watchSettleTimer_;
    QString watchedDir_;
    QSet<QString> watchKnownFiles_;

    // Left panel
    QListWidget* queueList_ = nullptr;
    QLabel* queueCountLabel_ = nullptr;
    QPushButton* findDuplicatesBtn_ = nullptr;
    QLabel* sourceInfoLabel_ = nullptr;
    QLabel* privacyRiskLabel_ = nullptr;

    // Center panel
    ComparisonPreviewWidget* previewWidget_ = nullptr;
    HistogramWidget* histogramWidget_ = nullptr;
    QProgressBar* previewProgressBar_ = nullptr;
    QLabel* previewStageLabel_ = nullptr;
    QLabel* originalStatsLabel_ = nullptr;
    QLabel* processedStatsLabel_ = nullptr;
    QLabel* ssimBadgeLabel_ = nullptr;
    QLabel* targetSizeBadgeLabel_ = nullptr;
    QLabel* savingsBadgeLabel_ = nullptr;
    QLabel* metadataBadgeLabel_ = nullptr;

    // Right inspector: Presets & Tabs
    QComboBox* presetCombo_ = nullptr;
    QPushButton* deletePresetBtn_ = nullptr;
    QTabWidget* inspectorTabs_ = nullptr;

    // Tab 1: Export & Size
    QComboBox* formatCombo_ = nullptr;
    QCheckBox* targetSizeCheck_ = nullptr;
    QSpinBox* targetSizeKbSpin_ = nullptr;
    QCheckBox* targetAutoScaleCheck_ = nullptr;
    QSlider* qualitySlider_ = nullptr;
    QSpinBox* qualitySpin_ = nullptr;
    QCheckBox* webpLosslessCheck_ = nullptr;
    QCheckBox* jpegProgressiveCheck_ = nullptr;
    QCheckBox* jpegOptimizeCheck_ = nullptr;
    QSpinBox* pngCompSpin_ = nullptr;
    QCheckBox* stripExifCheck_ = nullptr;
    QLineEdit* outputDirEdit_ = nullptr;
    QLineEdit* suffixEdit_ = nullptr;
    QLineEdit* namingTemplateEdit_ = nullptr;

    // Tab 2: Adjust (Tone, Curves, Split Tone, Unblur & Filters)
    QComboBox* filterCombo_ = nullptr;
    QSpinBox* filterIntensitySpin_ = nullptr;
    QCheckBox* autoEnhanceCheck_ = nullptr;
    ToneCurveWidget* toneCurveWidget_ = nullptr;
    QDoubleSpinBox* exposureSpin_ = nullptr;
    QSpinBox* contrastSpin_ = nullptr;
    QSpinBox* highlightsSpin_ = nullptr;
    QSpinBox* shadowsSpin_ = nullptr;
    QSpinBox* vibranceSpin_ = nullptr;
    QSpinBox* warmthSpin_ = nullptr;
    QSpinBox* dehazeSpin_ = nullptr;
    QSpinBox* claritySpin_ = nullptr;
    QSpinBox* deblurSpin_ = nullptr;
    QSpinBox* sharpenSpin_ = nullptr;
    QSpinBox* denoiseSpin_ = nullptr;
    QSpinBox* vignetteSpin_ = nullptr;
    QSpinBox* splitShHueSpin_ = nullptr;
    QSpinBox* splitShSatSpin_ = nullptr;
    QSpinBox* splitHiHueSpin_ = nullptr;
    QSpinBox* splitHiSatSpin_ = nullptr;
    QSpinBox* splitBalanceSpin_ = nullptr;

    // Tab 3: Color & FX (Photoshop HSL + CapCut Effects)
    QComboBox* hslBandCombo_ = nullptr;
    QSpinBox* hslHueSpin_ = nullptr;
    QSpinBox* hslSatSpin_ = nullptr;
    QSpinBox* hslLumSpin_ = nullptr;
    std::array<core::HslChannelShift, 7> hslChannels_{};
    QSpinBox* skinSmoothSpin_ = nullptr;
    QSpinBox* halationSpin_ = nullptr;
    QSpinBox* filmGrainSpin_ = nullptr;
    QSpinBox* chromaticSpin_ = nullptr;
    QSpinBox* comicStylizeSpin_ = nullptr;

    // Tab 4: AI Studio, Background & Magic Eraser & Redact
    QCheckBox* useGpuAiCheck_ = nullptr;
    QCheckBox* cutoutEnabledCheck_ = nullptr;
    QComboBox* cutoutEngineCombo_ = nullptr;
    QComboBox* cutoutBgModeCombo_ = nullptr;
    QSpinBox* cutoutBlurSpin_ = nullptr;
    QSpinBox* cutoutRelightSpin_ = nullptr;
    QPushButton* cutoutColor1Btn_ = nullptr;
    QPushButton* cutoutColor2Btn_ = nullptr;
    QColor cutoutColor1_{245, 247, 250};
    QColor cutoutColor2_{30, 45, 90};
    QLineEdit* cutoutBgImageEdit_ = nullptr;
    QPushButton* cutoutBgBrowseBtn_ = nullptr;
    QSpinBox* cutoutInsetSpin_ = nullptr;
    QSpinBox* cutoutFeatherSpin_ = nullptr;
    QSpinBox* cutoutItersSpin_ = nullptr;

    QCheckBox* aiUpscaleCheck_ = nullptr;
    QComboBox* aiUpscaleFactorCombo_ = nullptr;

    QCheckBox* eraseEnabledCheck_ = nullptr;
    QPushButton* eraseToolBtn_ = nullptr;
    QSpinBox* eraseBrushSpin_ = nullptr;
    QLabel* eraseCountLabel_ = nullptr;
    QVector<core::EraseStroke> eraseStrokes_;

    QCheckBox* redactEnabledCheck_ = nullptr;
    QCheckBox* redactAutoFacesCheck_ = nullptr;
    QPushButton* redactDrawBtn_ = nullptr;
    QComboBox* redactStyleCombo_ = nullptr;
    QSpinBox* redactStrengthSpin_ = nullptr;
    QLabel* redactCountLabel_ = nullptr;
    QVector<QRect> redactionBoxes_;

    // Tab 5: Transform (Resize, Rotate, Crop & Perspective Deskew)
    QCheckBox* perspectiveEnabledCheck_ = nullptr;
    QPushButton* perspectiveToolBtn_ = nullptr;
    std::array<core::NormPoint2D, 4> perspectiveCorners_{
        core::NormPoint2D{0.0f, 0.0f},
        core::NormPoint2D{1.0f, 0.0f},
        core::NormPoint2D{1.0f, 1.0f},
        core::NormPoint2D{0.0f, 1.0f}
    };
    QComboBox* resizeModeCombo_ = nullptr;
    QSpinBox* widthSpin_ = nullptr;
    QSpinBox* heightSpin_ = nullptr;
    QCheckBox* keepAspectCheck_ = nullptr;
    QDoubleSpinBox* scalePercentSpin_ = nullptr;
    QComboBox* interpolationCombo_ = nullptr;
    int rotateQuarterTurns_ = 0;
    QCheckBox* flipHCheck_ = nullptr;
    QCheckBox* flipVCheck_ = nullptr;
    QDoubleSpinBox* straightenSpin_ = nullptr;
    QCheckBox* cropEnabledCheck_ = nullptr;
    QPushButton* cropToolBtn_ = nullptr;
    QSpinBox* cropXSpin_ = nullptr;
    QSpinBox* cropYSpin_ = nullptr;
    QSpinBox* cropWSpin_ = nullptr;
    QSpinBox* cropHSpin_ = nullptr;
    QPushButton* resetCropBtn_ = nullptr;

    // Tab 6: Studio & Brand (Canvas Pad, Logo/Text Watermark & PDF)
    QCheckBox* padEnabledCheck_ = nullptr;
    QComboBox* padAspectCombo_ = nullptr;
    QSpinBox* padPercentSpin_ = nullptr;
    QComboBox* padBgModeCombo_ = nullptr;
    QPushButton* padColorBtn_ = nullptr;
    QColor padBgColor_{255, 255, 255};

    QCheckBox* watermarkEnabledCheck_ = nullptr;
    QComboBox* watermarkModeCombo_ = nullptr;
    QLineEdit* watermarkTextEdit_ = nullptr;
    QLineEdit* watermarkLogoEdit_ = nullptr;
    QPushButton* wmLogoBrowseBtn_ = nullptr;
    QDoubleSpinBox* watermarkLogoScaleSpin_ = nullptr;
    QComboBox* watermarkPosCombo_ = nullptr;
    QSpinBox* watermarkOpacitySpin_ = nullptr;
    QDoubleSpinBox* watermarkSizeSpin_ = nullptr;
    QPushButton* watermarkColorBtn_ = nullptr;
    QColor watermarkColor_{255, 255, 255};

    // Actions
    QPushButton* saveCurrentBtn_ = nullptr;
    QPushButton* saveAsBtn_ = nullptr;
    QPushButton* runBatchBtn_ = nullptr;
    QPushButton* cancelBatchBtn_ = nullptr;
    QPushButton* exportPdfBtn_ = nullptr;
    QProgressBar* batchProgressBar_ = nullptr;
};

} // namespace pixelforge::ui
