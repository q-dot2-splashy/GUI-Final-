#pragma once

#include "VideoViewWidget.h"
#include <QObject>
#include <QImage>
#include <QString>
#include <atomic>

#include <opencv2/opencv.hpp>

#include <NvInfer.h>
#include <NvInferRuntime.h>
#include <cuda_runtime_api.h>

// Detected fat particle result.
struct Detection {
    cv::Point center;
    int       radius;
    float     confidence;
};

//TensorRT logger
class TRTLogger : public nvinfer1::ILogger {
public:
    void log(Severity severity, const char* msg) noexcept override;
};

class CameraWorker : public QObject {
    Q_OBJECT

public:
    enum class SourceType {
        Device,
        Stream
    };

    explicit CameraWorker(QObject* parent = nullptr);
    ~CameraWorker();

    void stopWorker();

    // When flipped true→false the processing frame counter resets to 0
    void setProcessingEnabled(bool enabled);

    void setDeviceSource(int index);
    void setStreamSource(const QString& url);

public Q_SLOTS:
    void run();

Q_SIGNALS:
    // frameIndex is -1 when processing is off
    void frameReady(const QImage& frame, int frameIndex, const QVector<ParticleOverlay>& detections);
    void errorOccurred(const QString& msg);

private:
    bool openCameraSource();
    bool loadModel();
    std::vector<Detection> runInference(const cv::Mat& frame);
    QImage matToQImage(const cv::Mat& mat);

    std::atomic<bool> m_workerRunning{true};
    std::atomic<bool> m_processingEnabled{false};

    cv::VideoCapture m_cap;

    //TensorRT members
    TRTLogger                    m_trtLogger;
    nvinfer1::IRuntime*          m_trtRuntime  = nullptr;
    nvinfer1::ICudaEngine*       m_trtEngine   = nullptr;
    nvinfer1::IExecutionContext* m_trtContext  = nullptr;
    void*                        m_gpuInput    = nullptr;
    void*                        m_gpuOutput   = nullptr;
    bool m_modelLoaded        = false;
    bool m_modelLoadAttempted = false;

    SourceType m_sourceType  = SourceType::Device;
    int        m_cameraIndex = 0;
    QString    m_streamUrl;

    int m_processingFrameIndex = 0;

    //CONFIGURE THESE FOR YOUR SETUP
    const int         INPUT_WIDTH    = 2592;
    const int         INPUT_HEIGHT   = 1944;
    const float       CONF_THRESHOLD = 0.1f;   // sigmoid threshold
    const std::string MODEL_PATH     = "real_model_3.engine";
    
};
