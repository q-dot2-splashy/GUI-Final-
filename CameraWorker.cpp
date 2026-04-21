#include "CameraWorker.h"

#include <QThread>
#include <cmath>
#include <QDebug>
#include <stdexcept>
#include <fstream>
#include <cstring>



void TRTLogger::log(nvinfer1::ILogger::Severity severity, const char* msg) noexcept {
        if (severity <= nvinfer1::ILogger::Severity::kWARNING)
            qWarning() << "[TensorRT]" << msg;
    }

CameraWorker::CameraWorker(QObject* parent)
    : QObject(parent)
{}

CameraWorker::~CameraWorker() {
    m_workerRunning = false;

    if (m_cap.isOpened())
        m_cap.release();

    // Free GPU buffers
    if (m_gpuInput)  cudaFree(m_gpuInput);
    if (m_gpuOutput) cudaFree(m_gpuOutput);

    // TensorRT cleanup
    if (m_trtContext) { m_trtContext->destroy(); m_trtContext = nullptr; }
    if (m_trtEngine)  { m_trtEngine->destroy();  m_trtEngine  = nullptr; }
    if (m_trtRuntime) { m_trtRuntime->destroy();  m_trtRuntime = nullptr; }
}

void CameraWorker::stopWorker() {
    m_workerRunning = false;
}

void CameraWorker::setProcessingEnabled(bool enabled) {
    const bool wasEnabled = m_processingEnabled.load();
    m_processingEnabled = enabled;

    if (enabled && !wasEnabled) {
        m_processingFrameIndex = 0;
    }
}

void CameraWorker::setDeviceSource(int index) {
    m_sourceType  = SourceType::Device;
    m_cameraIndex = index;
    m_streamUrl.clear();
}

void CameraWorker::setStreamSource(const QString& url) {
    m_sourceType = SourceType::Stream;
    m_streamUrl  = url;
}

//  Camera open
bool CameraWorker::openCameraSource() {
    if (m_cap.isOpened())
        m_cap.release();

    bool opened = false;

    if (m_sourceType == SourceType::Device) {
        
        QString gstPipeline = QString(
            "nvarguscamerasrc sensor-id=0 ! "
            "video/x-raw(memory:NVMM),width=1280,height=720,framerate=30/1 ! " "nvvidconv ! " "video/x-raw,format=BGRx ! " "videoconvert ! " "video/x-raw,format=BGR ! " "videoconvert ! " "appsink max-buffers=1 drop=true sync=false");

        qDebug() << "[CameraWorker] Trying GStreamer pipeline:" << gstPipeline;
        opened = m_cap.open(gstPipeline.toStdString(), cv::CAP_GSTREAMER);

        qDebug() << "[Camera Worker] Pipeline open result:" << opened << m_cap.isOpened();


        // Fallback: plain V4L2 index (may give green frames on some cameras)
        if (!opened || !m_cap.isOpened()) {
            qWarning() << "[CameraWorker] GStreamer failed, falling back to V4L2 index";
            m_cap.release();
            opened = m_cap.open(m_cameraIndex);
            if (opened) {
                m_cap.set(cv::CAP_PROP_FRAME_WIDTH,  INPUT_WIDTH);
                m_cap.set(cv::CAP_PROP_FRAME_HEIGHT, INPUT_HEIGHT);
                m_cap.set(cv::CAP_PROP_FOURCC,
                          cv::VideoWriter::fourcc('M','J','P','G'));
            }
        }
    } else {
        qDebug() << "[CameraWorker] Opening stream URL:" << m_streamUrl;
        opened = m_cap.open(m_streamUrl.toStdString());
    }

    if (!opened || !m_cap.isOpened()) {
        QString msg;
        if (m_sourceType == SourceType::Device)
            msg = "Failed to open camera device index " + QString::number(m_cameraIndex);
        else
            msg = "Failed to open stream URL:\n" + m_streamUrl;
        Q_EMIT errorOccurred(msg);
        return false;
    }

    return true;
}

//  Thread entry point
void CameraWorker::run() {
    if (!openCameraSource())
        return;

    cv::Mat frame;

    while (m_workerRunning) {
        if (!m_cap.read(frame) || frame.empty()) {
            qWarning() << "[CameraWorker] Empty frame — skipping";
            QThread::msleep(30);
            continue;
        }

        qDebug() << "[CamerWorker] Frame read OK - size:" << frame.cols << "x" << frame.rows;

        const bool processingEnabled = m_processingEnabled.load();

        // Load model once on first processing frame
        if (processingEnabled && !m_modelLoadAttempted) {
            m_modelLoaded        = loadModel();
            m_modelLoadAttempted = true;

            if (!m_modelLoaded)
                qWarning() << "[CameraWorker] Model not loaded — overlay disabled";
        }

        // Run inference and write CSV when processing is active
       QVector<ParticleOverlay> overlays;
       if (processingEnabled && m_modelLoaded)
       {
            std::vector<Detection> detections = runInference(frame);
            int pid = 0;
            for (const auto& d : detections)
            {
                ParticleOverlay o;
                o.frameIndex = m_processingFrameIndex;
                o.particleId = pid++;
                o.xPx = static_cast<float>(d.center.x);
                o.yPx = static_cast<float>(d.center.y);
                o.confidence = d.confidence;
                overlays.append(o);
            }
        }
        const int frameIndex = processingEnabled ? m_processingFrameIndex++ : -1;
        Q_EMIT frameReady(matToQImage(frame), frameIndex, overlays);

        QThread::msleep(33);
    }

    m_cap.release();
}


//  TensorRT model loading
bool CameraWorker::loadModel() {
    std::ifstream engineFile(MODEL_PATH, std::ios::binary);
    if (!engineFile) {
        qWarning() << "[CameraWorker] Cannot open engine file:"
                   << QString::fromStdString(MODEL_PATH);
        return false;
    }

    // Read entire file into buffer
    engineFile.seekg(0, engineFile.end);
    size_t size = static_cast<size_t>(engineFile.tellg());
    engineFile.seekg(0, engineFile.beg);
    std::vector<char> engineData(size);
    engineFile.read(engineData.data(), static_cast<std::streamsize>(size));
    engineFile.close();

    if (engineData.empty()) {
        qWarning() << "[CameraWorker] Engine file is empty";
        return false;
    }

    m_trtRuntime = nvinfer1::createInferRuntime(m_trtLogger);
    if (!m_trtRuntime) {
        qWarning() << "[CameraWorker] Failed to create TensorRT runtime";
        return false;
    }

    m_trtEngine = m_trtRuntime->deserializeCudaEngine(
        engineData.data(), engineData.size()
    );
    if (!m_trtEngine) {
        qWarning() << "[CameraWorker] Failed to deserialize engine";
        return false;
    }

    m_trtContext = m_trtEngine->createExecutionContext();
    if (!m_trtContext) {
        qWarning() << "[CameraWorker] Failed to create execution context";
        return false;
    }

    // Pre-allocate GPU buffers once
    // Input:  1 × 320 × 320 float  (grayscale)
    // Output: 2 × 320 × 320 float
    const size_t inputBytes  = INPUT_WIDTH * INPUT_HEIGHT * sizeof(float);
    const size_t outputBytes = 2 * INPUT_WIDTH * INPUT_HEIGHT * sizeof(float);

    cudaSetDevice(0);
    cudaMalloc(&m_gpuInput,  inputBytes);
    cudaMalloc(&m_gpuOutput, outputBytes);

    qDebug() << "[CameraWorker] TensorRT engine loaded —"
             << "input" << INPUT_WIDTH << "×" << INPUT_HEIGHT
             << "output 2 ×" << INPUT_WIDTH << "×" << INPUT_HEIGHT;
    return true;
}


//  Inference
//    - BGR → grayscale
//    - normalise to [0, 1]
//    - channel 1 of output → sigmoid → threshold → connectedComponents
std::vector<Detection> CameraWorker::runInference(const cv::Mat& frame) {
    std::vector<Detection> results;

    try {
        //Pre-process
        cv::Mat grey, resized, floatImg;

        cv::cvtColor(frame, grey, cv::COLOR_BGR2GRAY);
        cv::resize(grey, resized, cv::Size(INPUT_WIDTH, INPUT_HEIGHT));
        cv::normalize(resized, resized, 0.0, 255.0, cv::NORM_MINMAX);
        resized.convertTo(floatImg, CV_32F, 1.0 / 255.0);

        const size_t inputBytes  = INPUT_WIDTH * INPUT_HEIGHT * sizeof(float);
        const size_t outputBytes = 2 * INPUT_WIDTH * INPUT_HEIGHT * sizeof(float);

        //Copy to GPU
        cudaMemcpy(m_gpuInput, floatImg.data, inputBytes, cudaMemcpyHostToDevice);

        //Inference
        int inputIndex  = m_trtEngine->getBindingIndex("input");
        int outputIndex = m_trtEngine->getBindingIndex("output");

        void* bindings[2];
        bindings[inputIndex]  = m_gpuInput;
        bindings[outputIndex] = m_gpuOutput;

        m_trtContext->enqueueV2(bindings, 0, nullptr);
        cudaDeviceSynchronize();

        //Copy back
        std::vector<float> outputData(2 * INPUT_WIDTH * INPUT_HEIGHT);
        cudaMemcpy(outputData.data(), m_gpuOutput, outputBytes, cudaMemcpyDeviceToHost);

        // Post-process: sigmoid on channel 1
        // Channel 1 starts at offset INPUT_WIDTH * INPUT_HEIGHT
        cv::Mat channel1(INPUT_HEIGHT, INPUT_WIDTH, CV_32F,
                         outputData.data() + INPUT_HEIGHT * INPUT_WIDTH);

        cv::Mat probMap;
        cv::exp(-channel1, probMap);
        probMap = 1.0f / (1.0f + probMap);   // sigmoid

        // Threshold
        cv::Mat mask;
        cv::threshold(probMap, mask, CONF_THRESHOLD, 1.0f, cv::THRESH_BINARY);
        mask.convertTo(mask, CV_8U, 255);

        // Connected components → centroids
        cv::Mat labels, stats, centroids;
        int numLabels = cv::connectedComponentsWithStats(
            mask, labels, stats, centroids, 4
        );

        for (int i = 1; i < numLabels; ++i) {  // skip background label 0
            int cx = static_cast<int>(centroids.at<double>(i, 0));
            int cy = static_cast<int>(centroids.at<double>(i, 1));

            // Compute a simple confidence proxy: mean probability in this component
            cv::Mat componentMask = (labels == i);
            cv::Scalar meanProb   = cv::mean(probMap, componentMask);
            float conf            = static_cast<float>(meanProb[0]);

            // Area from stats for a rough radius estimate
            int area   = stats.at<int>(i, cv::CC_STAT_AREA);
            int radius = qMax(3, static_cast<int>(std::sqrt(area / M_PI)));

            results.push_back({
                cv::Point(cx, cy),
                radius,
                conf
            });
        }

    } catch (const std::exception& e) {
        qWarning() << "[CameraWorker] Inference error:" << e.what();
    }

    return results;
}

//  cv::Mat → QImage (BGR → RGB, deep copy)
QImage CameraWorker::matToQImage(const cv::Mat& mat) {
    cv::Mat rgb;
    cv::cvtColor(mat, rgb, cv::COLOR_BGR2RGB);
    return QImage(rgb.data,rgb.cols, rgb.rows,
        static_cast<int>(rgb.step), QImage::Format_RGB888).copy();
}
