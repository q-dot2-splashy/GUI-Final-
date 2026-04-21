#include "BackendWorker.h"

#include <QMutexLocker>
#include <QDebug>
#include <cmath>

BackendWorker::BackendWorker(QObject* parent)
    : QObject(parent)
{}

void BackendWorker::initialise() {
    QMutexLocker lock(&m_mutex);
    m_initialised = true;
}

void BackendWorker::startSession() {
    bool shouldEmitStarted = false;

    {
        QMutexLocker lock(&m_mutex);

        if (!m_initialised) {
            qWarning() << "[BackendWorker] startSession called before initialise";
        }

        if (!m_sessionActive) {
            m_sessionActive = true;
            m_latestPendingFrame = PendingFrame{};
            shouldEmitStarted = true;
        }
    }

    // Reset tracking state for the new session
    m_tracks.clear();
    m_nextTrackId = 0;

    if (shouldEmitStarted) {
        Q_EMIT backendStarted();
    }
}

void BackendWorker::stopSession() {
    bool shouldEmitStopped = false;

    {
        QMutexLocker lock(&m_mutex);
        if (m_sessionActive) {
            m_sessionActive = false;
            m_latestPendingFrame = PendingFrame{};
            shouldEmitStopped = true;
        }
    }

    m_tracks.clear();

    if (shouldEmitStopped) {
        Q_EMIT backendStopped();
    }
}

void BackendWorker::resetSession() {
    {
        QMutexLocker lock(&m_mutex);
        m_latestPendingFrame = PendingFrame{};
    }

    m_tracks.clear();
    m_nextTrackId = 0;

    Q_EMIT backendReset();
}


//  processFrame — called every frame from MainWindow
//  Updates tracking then calculates and emits physics stats
void BackendWorker::processFrame(int frameIndex,
                                  const QVector<ParticleOverlay>& detections,
                                  double fps) {
    if (!m_sessionActive) return;
    if (fps <= 0.0) fps = 30.0;

    updateTracking(detections);
    calculatePhysics(fps);
}

//  updateTracking
//  Nearest-neighbour tracker — matches each detection to the
//  closest existing track within TRACKING_RADIUS_PX pixels.
//  Unmatched detections become new tracks.
//  Tracks with no match this frame are dropped (particle left).
void BackendWorker::updateTracking(const QVector<ParticleOverlay>& detections) {
    QMap<int, TrackedParticle> updatedTracks;
    QVector<bool> matched(detections.size(), false);

    // Try to match every existing track to a detection
    for (auto it = m_tracks.begin(); it != m_tracks.end(); ++it) {
        TrackedParticle& track = it.value();

        double bestDist = TRACKING_RADIUS_PX;
        int    bestIdx  = -1;

        for (int i = 0; i < detections.size(); ++i) {
            if (matched[i]) continue;

            double dx   = detections[i].xPx - track.xPx;
            double dy   = detections[i].yPx - track.yPx;
            double dist = std::sqrt(dx * dx + dy * dy);

            if (dist < bestDist) {
                bestDist = dist;
                bestIdx  = i;
            }
        }

        if (bestIdx >= 0) {
            // Matched — update position and history
            matched[bestIdx] = true;
            track.xPx      = detections[bestIdx].xPx;
            track.yPx      = detections[bestIdx].yPx;
            track.radiusPx = detections[bestIdx].radiusPx;
            track.history.append(QPointF(track.xPx, track.yPx));

            // Cap history length
            if (track.history.size() > MAX_HISTORY)
                track.history.removeFirst();

            updatedTracks[track.trackId] = track;
        }
        // If no match found the particle has left frame — drop the track
    }

    // Any unmatched detections are new particles
    for (int i = 0; i < detections.size(); ++i) {
        if (matched[i]) continue;

        TrackedParticle newTrack;
        newTrack.trackId  = m_nextTrackId++;
        newTrack.xPx      = detections[i].xPx;
        newTrack.yPx      = detections[i].yPx;
        newTrack.radiusPx = detections[i].radiusPx;
        newTrack.history.append(QPointF(newTrack.xPx, newTrack.yPx));

        updatedTracks[newTrack.trackId] = newTrack;
    }

    m_tracks = updatedTracks;
}

//  calculatePhysics
//  Runs Einstein-Stokes analysis on the current tracked set
//  and emits statsUpdated with all results
void BackendWorker::calculatePhysics(double fps) {
    const int count = m_tracks.size();

    if (count == 0) {
        Q_EMIT statsUpdated(0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
        return;
    }

    const double dt = 1.0 / fps;   // seconds per frame

    double totalDisplacementUm   = 0.0;
    double totalVelocityUmPerSec = 0.0;
    double totalDiameterUm       = 0.0;
    double totalMSD_m2           = 0.0;   // mean square displacement in m^2
    int    validDisplacements    = 0;
    int    validMSD              = 0;

    for (auto it = m_tracks.constBegin(); it != m_tracks.constEnd(); ++it) {
        const TrackedParticle& track = it.value();

        //Diameter
        // radius is in pixels — convert to um
        double radiusUm = (track.radiusPx > 0)
            ? track.radiusPx * MICROMETRES_PER_PIXEL
            : 1.5;
        totalDiameterUm += radiusUm * 2.0;

        //Frame-to-frame displacement
        // Need at least 2 positions
        if (track.history.size() >= 2) {
            const QPointF& prev = track.history[track.history.size() - 2];
            const QPointF& curr = track.history[track.history.size() - 1];

            double dxPx  = curr.x() - prev.x();
            double dyPx  = curr.y() - prev.y();
            double dispPx = std::sqrt(dxPx * dxPx + dyPx * dyPx);
            double dispUm = dispPx * MICROMETRES_PER_PIXEL;

            totalDisplacementUm   += dispUm;
            totalVelocityUmPerSec += dispUm / dt;
            validDisplacements++;
        }

        // Mean Square Displacement (MSD)
        // Need at least 4 positions for a meaningful MSD
        if (track.history.size() >= 4) {
            const QPointF& origin = track.history.first();
            double msdSum = 0.0;

            for (const QPointF& pos : track.history) {
                // Convert displacement to metres for Einstein-Stokes
                double dx_m = (pos.x() - origin.x()) * MICROMETRES_PER_PIXEL * 1e-6;
                double dy_m = (pos.y() - origin.y()) * MICROMETRES_PER_PIXEL * 1e-6;
                msdSum += dx_m * dx_m + dy_m * dy_m;
            }

            totalMSD_m2 += msdSum / track.history.size();
            validMSD++;
        }
    }

    //Averages
    const double meanDisplacementUm   = validDisplacements > 0
        ? totalDisplacementUm / validDisplacements : 0.0;
    const double meanVelocityUmPerSec = validDisplacements > 0
        ? totalVelocityUmPerSec / validDisplacements : 0.0;
    const double meanDiameterUm       = totalDiameterUm / count;
    const double meanMSD_m2           = validMSD > 0
        ? totalMSD_m2 / validMSD : 0.0;

    //Einstein-Stokes
    double diffusionCoeff  = 0.0;
    double viscosity       = 0.0;
    double avogadro        = 0.0;
    double avogadroAccPct  = 0.0;

    if (meanMSD_m2 > 0.0 && dt > 0.0) {
        // D = MSD / (4 * t)
        diffusionCoeff = meanMSD_m2 / (4.0 * dt);

        // Particle radius in metres
        const double r_m = (meanDiameterUm / 2.0) * 1e-6;

        if (diffusionCoeff > 0.0 && r_m > 0.0) {
            // Einstein-Stokes: D = kB * T / (6 * pi * eta * r)
            // Rearranged:  eta = kB * T / (6 * pi * D * r)
            viscosity = (kB * TEMP_K) / (6.0 * PI * diffusionCoeff * r_m);

            // Avogadros derived from Einstein-Stokes + ideal gas:
            // D = R * T / (NA * 6 * pi * eta * r)
            // -> NA = R * T / (6 * pi * eta * D * r)
            avogadro = (R_GAS * TEMP_K) /
                       (6.0 * PI * viscosity * diffusionCoeff * r_m);

            double errorPct = std::abs(avogadro - AVOGADRO_TRUE)
                              / AVOGADRO_TRUE * 100.0;
            avogadroAccPct = qMax(0.0, 100.0 - errorPct);
        }
    }

    Q_EMIT statsUpdated(
        count, meanDisplacementUm, meanVelocityUmPerSec, meanDiameterUm,
        diffusionCoeff,viscosity,avogadro, avogadroAccPct);
}

//  ROI frame handoff
void BackendWorker::submitRoiFrame(const QImage& roiFrame, int frameIndex) {
    if (roiFrame.isNull() || frameIndex < 0) return;

    QSize frameSize;
    bool accepted = false;

    {
        QMutexLocker lock(&m_mutex);
        if (!m_sessionActive) return;

        m_latestPendingFrame.image = roiFrame.copy();
        m_latestPendingFrame.frameIndex = frameIndex;
        m_latestPendingFrame.receivedAtUtc = QDateTime::currentDateTimeUtc();
        frameSize = roiFrame.size();
        accepted = true;
    }

    if (accepted)
        Q_EMIT pendingFrameUpdated(frameIndex, frameSize);
}

bool BackendWorker::isSessionActive() const {
    QMutexLocker lock(&m_mutex);
    return m_sessionActive;
}

bool BackendWorker::hasPendingFrame() const {
    QMutexLocker lock(&m_mutex);
    return !m_latestPendingFrame.image.isNull();
}

cv::Mat BackendWorker::qImageToCvMat(const QImage& image) {
    if (image.isNull()) return cv::Mat();

    QImage converted;
    switch (image.format()) {
    case QImage::Format_Grayscale8:
        converted = image;
        return cv::Mat(converted.height(), converted.width(), CV_8UC1,
                       const_cast<uchar*>(converted.bits()),converted.bytesPerLine()).clone();
    case QImage::Format_RGB888:
        converted = image;
        return cv::Mat(converted.height(), converted.width(), CV_8UC3,
                       const_cast<uchar*>(converted.bits()),converted.bytesPerLine()).clone();
    default:
        converted = image.convertToFormat(QImage::Format_RGB888);
        return cv::Mat(converted.height(), converted.width(), CV_8UC3,
                       const_cast<uchar*>(converted.bits()),converted.bytesPerLine()).clone();
    }
}
