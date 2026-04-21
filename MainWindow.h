#pragma once

#include <QMainWindow>
#include <QLabel>
#include <QPushButton>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QTimer>
#include <QThread>
#include <QMap>
#include <QString>
#include <QVector>
#include <QElapsedTimer>

#include "VideoViewWidget.h"
#include "BackendWorker.h"

class CameraWorker;
class VideoStageWidget;
class BackendWorker;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow();

private Q_SLOTS:
    void onToggleStart();
    void onFrameReady(const QImage& frame, int frameIndex, const QVector<ParticleOverlay>& detections);
    void onRoiDragStarted();
    void onRoiDragFinished();
    void onBackendStarted();
    void onBackendStopped();
    void onBackendReset();
    void onBackendFailed(const QString& message);

private:
    void buildUI();
    void applyTheme();
    void updateStatLabel(const QString& key, const QString& value);
    void resetStatsToPlaceholder();
    void setProcessingState(bool enabled, bool updateButton = true, bool resetStats = false);
    void clearOverlayState();
    void updateStatsForCurrentFrame();
    void submitLatestRoiFrameToBackend();
    QString unitForStatKey(const QString& key) const;

    QWidget* m_central;
    VideoStageWidget* m_videoStage;
    QPushButton* m_startBtn;
    QGridLayout* m_statsGrid;

    QMap<QString, QLabel*> m_statValues;
    QImage m_latestFullFrame;

    QThread* m_workerThread = nullptr;
    CameraWorker* m_cameraWorker = nullptr;

    QThread* m_backendThread = nullptr;
    BackendWorker* m_backendWorker = nullptr;


    bool m_processingActive = false;
    bool m_resumeAfterRoiDrag = false;


    int m_latestProcessingFrameIndex = -1;
    QVector<ParticleOverlay> m_currentFrameParticles;
    bool m_showNoParticlesText = false;

    QElapsedTimer m_frameClock;
    qint64 m_lastFrameTimestampMs = -1;
    double m_smoothedFps = 0.0;
};
