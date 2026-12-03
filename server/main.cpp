// HTTP front end for the exporter. Routes match the web page (web/app.js) and the local stand-in
// (server_stub/stub_server.py), so the page works against either one.
//
// Environment variables:
//   PORT            port to listen on (default 8080; Cloud Run sets this)
//   DANCE_API_KEY   key the page must send in X-API-Key (default "dev-key", with a warning)
//   DANCE_DATA_DIR  where uploads and outputs are stored (default "data")
//   DANCE_MODELS_DIR folder with the BlazePose ONNX models (default "models")

#include "JobService.hpp"
#include "ZipWriter.hpp"

#include <httplib.h>
#include <opencv2/videoio.hpp>
#include <nlohmann/json.hpp>

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <algorithm>
#include <vector>
#include <system_error>
#include <memory>
#include <filesystem>
#include <iostream>
#include <string>

using json = nlohmann::json;

namespace
{
std::string envOr(const char* name, const std::string& fallback)
{
    const char* value = std::getenv(name);
    return value && *value ? value : fallback;
}

// Keeps letters, digits, dashes and underscores (spaces become dashes), then adds .mp4.
std::string safeFilename(const std::string& raw)
{
    std::string out;
    for (unsigned char c : raw)
    {
        if (std::isalnum(c) || c == '-' || c == '_')
            out += static_cast<char>(c);
        else if (c == ' ')
            out += '-';
    }
    if (out.empty())
        out = "dance-export";
    return out + ".mp4";
}

// Sends a file in pieces through a sized content provider, so byte-range requests work: a browser's
// <video> asks for ranges and won't play otherwise (set_file_content answered those with 416 here).
void sendFile(httplib::Response& res, const std::filesystem::path& path, const char* contentType)
{
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    auto file = std::make_shared<std::ifstream>(path, std::ios::binary);
    if (error || !*file)
    {
        res.status = 404;
        return;
    }
    res.set_content_provider(static_cast<size_t>(size), contentType,
                             [file](size_t offset, size_t length, httplib::DataSink& sink) {
                                 std::vector<char> buffer(std::min<size_t>(length, 256 * 1024));
                                 file->clear();
                                 file->seekg(static_cast<std::streamoff>(offset));
                                 file->read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
                                 const auto got = file->gcount();
                                 return got > 0 && sink.write(buffer.data(), static_cast<size_t>(got));
                             });
}

void reply(httplib::Response& res, int status, const json& body)
{
    res.status = status;
    res.set_content(body.dump(), "application/json");
}

// The address the client used to reach us, so the links we return work from the browser.
std::string baseUrl(const httplib::Request& req)
{
    const std::string proto = req.get_header_value("X-Forwarded-Proto", "http");
    return proto + "://" + req.get_header_value("Host");
}

bool authorized(const httplib::Request& req, httplib::Response& res, const std::string& key)
{
    if (req.get_header_value("X-API-Key") == key)
        return true;
    reply(res, 401, {{"error", "Bad or missing API key"}});
    return false;
}
}

int main()
{
    const std::string apiKey = envOr("DANCE_API_KEY", "dev-key");
    if (apiKey == "dev-key")
        std::cerr << "WARNING: using the default API key 'dev-key'. Set DANCE_API_KEY before deploying.\n";
    const int port = std::atoi(envOr("PORT", "8080").c_str());

    JobService jobs(envOr("DANCE_DATA_DIR", "data"), envOr("DANCE_MODELS_DIR", "models"));
    httplib::Server server;

    // The page is served from another origin, so every response needs CORS headers.
    server.set_post_routing_handler([](const httplib::Request&, httplib::Response& res) {
        res.set_header("Access-Control-Allow-Origin", "*");
        res.set_header("Access-Control-Allow-Methods", "GET, POST, PUT, OPTIONS");
        res.set_header("Access-Control-Allow-Headers", "Content-Type, X-API-Key");
    });
    server.Options(R"(.*)", [](const httplib::Request&, httplib::Response& res) { res.status = 204; });

    server.Get("/healthz", [](const httplib::Request&, httplib::Response& res) {
        reply(res, 200, {{"ok", true}});
    });

    // Start a job: returns where to send the video.
    server.Post("/api/v1/uploads", [&](const httplib::Request& req, httplib::Response& res) {
        if (!authorized(req, res, apiKey))
            return;
        const std::string id = jobs.createJob();
        reply(res, 200, {{"jobId", id}, {"uploadUrl", baseUrl(req) + "/upload/" + id}});
    });

    // Receive the video, streamed to disk so large files don't sit in memory.
    server.Put("/upload/:id", [&](const httplib::Request& req, httplib::Response& res,
                                  const httplib::ContentReader& readBody) {
        const std::string id = req.path_params.at("id");
        if (!jobs.find(id))
            return reply(res, 404, {{"error", "Unknown job"}});

        std::ofstream file(jobs.uploadPath(id), std::ios::binary | std::ios::trunc);
        const bool complete = readBody([&](const char* data, size_t length) {
            file.write(data, static_cast<std::streamsize>(length));
            return file.good();
        });
        file.close();
        if (!complete || !file || !jobs.markUploaded(id))
            return reply(res, 400, {{"error", "The upload didn't finish"}});
        res.status = 200;
    });

    // Set the options and queue the export.
    server.Post("/api/v1/jobs/:id/start", [&](const httplib::Request& req, httplib::Response& res) {
        if (!authorized(req, res, apiKey))
            return;
        const std::string id = req.path_params.at("id");
        const auto job = jobs.find(id);
        if (!job)
            return reply(res, 404, {{"error", "Unknown job"}});
        if (job->status != "uploaded")
            return reply(res, 409, {{"error", "Upload the video before starting the export"}});

        JobOptions options;
        try
        {
            const json body = json::parse(req.body);
            options.bpm = body.value("bpm", 120.0);
            options.startTime = body.value("startTime", 0.0);
            const json view = body.value("view", json::object());
            options.view.skeleton = view.value("skeleton", true);
            options.view.mask = view.value("mask", false);
            options.view.split = view.value("split", false);
            options.view.holdMask = view.value("holdMask", false);
            options.view.cutout = view.value("cutout", false);
            options.view.original = view.value("original", true);
            options.view.timeline = view.value("timeline", false);
            options.view.laneEvery = std::clamp(view.value("laneEvery", 2), 1, 8);
            options.filename = safeFilename(body.value("filename", std::string{}));
            options.cutouts = body.value("cutouts", false);
            options.track = body.value("track", false);
            // Following the dancer means tracking them through every frame and keeping the camera on them.
            options.view.reframe = view.value("reframe", false) || options.track;
        }
        catch (const json::exception&)
        {
            return reply(res, 400, {{"error", "The options aren't valid JSON"}});
        }
        if (options.bpm < 20.0 || options.bpm > 400.0)
            return reply(res, 400, {{"error", "BPM must be between 20 and 400"}});
        if (options.startTime < 0.0)
            return reply(res, 400, {{"error", "Start time can't be negative"}});

        jobs.start(id, options);
        reply(res, 202, {{"ok", true}});
    });

    // Poll the job's status.
    server.Get("/api/v1/jobs/:id", [&](const httplib::Request& req, httplib::Response& res) {
        if (!authorized(req, res, apiKey))
            return;
        const auto job = jobs.find(req.path_params.at("id"));
        if (!job)
            return reply(res, 404, {{"error", "Unknown job"}});

        json body = {{"status", job->status}, {"done", job->done}, {"total", job->total}};
        if (job->status == "failed")
            body["error"] = job->error;
        if (job->status == "done")
        {
            body["downloadUrl"] = baseUrl(req) + "/files/" + job->id;
            json cutouts = json::array();
            for (std::size_t i = 0; i < job->cutoutFiles.size(); ++i)
                cutouts.push_back({{"url", baseUrl(req) + "/files/" + job->id + "/cutouts/" + std::to_string(i + 1)},
                                   {"name", job->cutoutFiles[i].filename().string()}});
            body["cutouts"] = cutouts;
            if (!job->cutoutFiles.empty())
                body["cutoutsZip"] = baseUrl(req) + "/files/" + job->id + "/cutouts.zip";
        }
        reply(res, 200, body);
    });

    // Work out the uploaded video's BPM and first beat, to recommend before the export starts.
    server.Post("/api/v1/jobs/:id/analyze", [&](const httplib::Request& req, httplib::Response& res) {
        if (!authorized(req, res, apiKey))
            return;
        const std::string id = req.path_params.at("id");
        const auto job = jobs.find(id);
        if (!job)
            return reply(res, 404, {{"error", "Unknown job"}});
        if (job->status == "awaiting-upload")
            return reply(res, 409, {{"error", "Upload the video first"}});

        // The video's length and frame rate, for the page's processing-time estimate.
        json video = json::object();
        {
            cv::VideoCapture capture(jobs.uploadPath(id).string(), cv::CAP_FFMPEG);
            const double fps = capture.get(cv::CAP_PROP_FPS);
            const double frames = capture.get(cv::CAP_PROP_FRAME_COUNT);
            if (fps > 0.0 && frames > 0.0)
                video = {{"fps", fps}, {"frames", static_cast<int>(frames)}, {"duration", frames / fps},
                         {"width", static_cast<int>(capture.get(cv::CAP_PROP_FRAME_WIDTH))},
                         {"height", static_cast<int>(capture.get(cv::CAP_PROP_FRAME_HEIGHT))}};
        }

        std::string message;
        const auto estimate = jobs.analyze(id, message);
        if (!estimate)
            return reply(res, 200, {{"bpm", nullptr}, {"message", message}, {"video", video}});
        reply(res, 200, {{"bpm", estimate->bpm}, {"firstBeat", estimate->firstBeat},
                         {"confidence", estimate->confidence}, {"video", video}});
    });

    // Every cutout at once, as a .zip (named after the video).
    server.Get("/files/:id/cutouts.zip", [&](const httplib::Request& req, httplib::Response& res) {
        const auto job = jobs.find(req.path_params.at("id"));
        if (!job || job->status != "done" || job->cutoutFiles.empty())
            return reply(res, 404, {{"error", "No cutouts for this job"}});
        std::vector<ZipEntry> entries;
        for (const auto& file : job->cutoutFiles)
        {
            std::ifstream in(file, std::ios::binary);
            entries.push_back({file.filename().string(), std::string(std::istreambuf_iterator<char>(in), {})});
        }
        const std::string stem = job->options.filename.substr(0, job->options.filename.size() - 4); // drop .mp4
        res.set_header("Content-Disposition", "attachment; filename=\"" + stem + "-cutouts.zip\"");
        res.set_content(makeZip(entries), "application/zip");
    });

    // One keyframe's dancer cutout (a transparent PNG). Like the video's link, the link is the authorization.
    server.Get("/files/:id/cutouts/:n", [&](const httplib::Request& req, httplib::Response& res) {
        const auto job = jobs.find(req.path_params.at("id"));
        const int n = std::atoi(req.path_params.at("n").c_str());
        if (!job || job->status != "done" || n < 1 || n > static_cast<int>(job->cutoutFiles.size()))
            return reply(res, 404, {{"error", "No such cutout"}});
        const std::filesystem::path& file = job->cutoutFiles[static_cast<std::size_t>(n - 1)];
        res.set_header("Content-Disposition", "attachment; filename=\"" + file.filename().string() + "\"");
        sendFile(res, file, "image/png");
    });

    // The finished video. The link is the authorization, since a <video> tag or download link can't
    // send headers; this mirrors a signed URL.
    server.Get("/files/:id", [&](const httplib::Request& req, httplib::Response& res) {
        const auto job = jobs.find(req.path_params.at("id"));
        if (!job || job->status != "done")
            return reply(res, 404, {{"error", "No finished file for this job"}});
        res.set_header("Content-Disposition", "attachment; filename=\"" + job->options.filename + "\"");
        sendFile(res, jobs.outputPath(job->id), "video/mp4");
    });

    std::cout << "Listening on port " << port << "\n";
    if (!server.listen("0.0.0.0", port))
    {
        std::cerr << "Could not listen on port " << port << "\n";
        return 1;
    }
    return 0;
}
