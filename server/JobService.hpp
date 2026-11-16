#pragma once

// Keeps track of export jobs and runs them one at a time on a worker thread. Files live in the data
// folder for now (a stand-in for Cloud Storage); job status is kept in memory (a stand-in for Firestore).

#include "PoseExtractor.hpp"
#include "headless/HeadlessExporter.hpp"

#include <condition_variable>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

struct JobOptions
{
    double bpm = 120.0;
    double startTime = 0.0;
    headless::ExportOptions view;
    std::string filename = "dance-export.mp4"; // the name the user downloads it as
};

struct Job
{
    std::string id;
    // awaiting-upload -> uploaded -> queued -> running -> done | failed
    std::string status = "awaiting-upload";
    JobOptions options;
    int done = 0;
    int total = 0;
    std::string error;
};

class JobService
{
public:
    // `modelsDir` holds the two BlazePose ONNX models (the same folder the desktop app uses).
    JobService(std::filesystem::path dataDir, std::filesystem::path modelsDir);
    ~JobService(); // finishes the job it's on, then stops
    JobService(const JobService&) = delete;
    JobService& operator=(const JobService&) = delete;

    std::string createJob();
    std::filesystem::path uploadPath(const std::string& id) const;
    std::filesystem::path outputPath(const std::string& id) const;
    // Call after the upload is fully saved. False if the job doesn't exist.
    bool markUploaded(const std::string& id);
    // Queues the job. False if it doesn't exist or its upload hasn't finished.
    bool start(const std::string& id, const JobOptions& options);
    std::optional<Job> find(const std::string& id) const;

private:
    void worker();
    void run(const std::string& id);
    void fail(const std::string& id, const std::string& error);

    std::filesystem::path dataDir_;
    PoseExtractor extractor_; // finds poses on the keyframes; runs on its own thread
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::map<std::string, Job> jobs_;
    std::deque<std::string> queue_;
    bool stopping_ = false;
    std::thread thread_;
};
