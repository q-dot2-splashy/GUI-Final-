#pragma once

#include <QObject>
#include <QImage>
#include <QMutex>
#include <QSize>
#include <QString>
#include <QDateTime>
#include <QVector>
#include <QMap>
#include <QPointF>
#include <QFile>
#include <QTextStream>

#include <opencv2/opencv.hpp>
#include "VideoViewWidget.h"

class BackendWorker : public QObject {
    Q_OBJECT

public:
    explicit BackendWorker(QObject* parent = nullptr);
    ~BackendWorker() override = default;

    void startSession();
    void stopSession();
    void resetSession();
    void submitRoiFrame(const QImage& roiFrame, int frameIndex);
    bool isSessionActive() const;
    bool hasPendingFrame() const;
    static cv::Mat qImageToCvMat(const QImage& image);

    // Called every frame with the latest detections and current FPS
    void processFrame(int frameIndex,
                      const QVector<ParticleOverlay>& detections,
                      double fps);

    //CALIBRATION
    // 3 microns / 7 pixels = 0.4286 um/pixel
    static constexpr double MICROMETRES_PER_PIXEL = 0.4286;


public Q_SLOTS:
    void initialise();

Q_SIGNALS:
    void backendStarted();
    void backendStopped();
    void backendReset();
    void backendFailed(const QString& message);
    void pendingFrameUpdated(int frameIndex, const QSize& frameSize);

    // Emitted every frame with all calculated physics stats
    void statsUpdated(
        int    particleCount,
        double meanDisplacementUm,
        double meanVelocityUmPerSec,
        double meanDiameterUm,
        double diffusionCoeff,       // m^2/s
        double viscosity,            // Pa.s
        double avogadroEstimate,
        double avogadroAccuracyPct   // how close to true value as a %
    );

private:
    //Particle tracking
    struct TrackedParticle {
        int              trackId;
        float            xPx;
        float            yPx;
        int              radiusPx;
        QVector<QPointF> history;   // position history (max 60 frames)
    };

    void updateTracking(const QVector<ParticleOverlay>& detections);
    void calculatePhysics(double fps);

    QMap<int, TrackedParticle> m_tracks;
    int                        m_nextTrackId = 0;

    // Max pixel distance to match a particle between frames
    static constexpr double TRACKING_RADIUS_PX = 40.0;
    static constexpr int    MAX_HISTORY        = 60;

    //Physics constants
    static constexpr double kB             = 1.380649e-23;   // J/K
    static constexpr double R_GAS          = 8.314;           // J/mol/K
    static constexpr double TEMP_K         = 293.15;          // room temp
    static constexpr double PI             = 3.14159265358979;
    static constexpr double AVOGADRO_TRUE  = 6.02214076e23;

    //Session state
    bool m_sessionActive = false;
    bool m_initialised   = false;

    //ROI frame handoff
    struct PendingFrame {
        QImage    image;
        int       frameIndex = -1;
        QDateTime receivedAtUtc;
    };

    mutable QMutex m_mutex;
    PendingFrame   m_latestPendingFrame;
};
