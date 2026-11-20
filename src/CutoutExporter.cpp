#include "CutoutExporter.hpp"

#include "Cutout.hpp"

#include <opencv2/imgcodecs.hpp>
#include <opencv2/videoio.hpp>

#include <fstream>
#include <system_error>

namespace
{
// Targets further ahead than this are reached by seeking instead of decoding every frame.
constexpr int kMaxFramesToDecode = 90;

// cv::imwrite takes a narrow path, which on Windows can't hold every character a folder name can, so
// the PNG is encoded in memory and written through std::filesystem instead.
bool writePng(const std::filesystem::path& path, const cv::Mat& bgra)
{
    std::vector<uchar> bytes;
    if (!cv::imencode(".png", bgra, bytes))
        return false;
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(file);
}
}

std::vector<std::filesystem::path> writeCutoutPngs(const std::string& videoPath, const std::vector<CutoutFrame>& frames,
                                                   const std::filesystem::path& folder, std::string& error,
                                                   std::stop_token stop, const std::function<void(int, int)>& onProgress)
{
    error.clear();
    std::vector<std::filesystem::path> written;
    if (frames.empty())
        return written;

    std::error_code made;
    std::filesystem::create_directories(folder, made);
    if (made)
    {
        error = "Could not create the cutouts folder: " + made.message();
        return written;
    }
    cv::VideoCapture capture;
    if (!capture.open(videoPath, cv::CAP_FFMPEG))
    {
        error = "Could not open the video to cut the dancer out.";
        return written;
    }

    cv::Mat image;
    int current = -1; // index of the last decoded frame
    const int total = static_cast<int>(frames.size());
    for (int i = 0; i < total; ++i)
    {
        if (stop.stop_requested())
        {
            error = "Cancelled";
            break;
        }
        const CutoutFrame& job = frames[i];
        if (job.frame <= current || job.frame - current > kMaxFramesToDecode)
        {
            capture.set(cv::CAP_PROP_POS_FRAMES, job.frame);
            current = job.frame - 1;
        }
        while (current < job.frame - 1 && capture.grab())
            ++current;
        if (!capture.read(image))
            break; // the stream ended earlier than the reported frame count
        ++current;

        if (const auto cutout = makeCutout(image, job.pose))
        {
            const std::filesystem::path path = folder / std::filesystem::path(std::u8string(
                                                            job.name.begin(), job.name.end()) + u8".png");
            if (!writePng(path, cutout->bgra))
            {
                error = "Could not write " + path.filename().string();
                break;
            }
            written.push_back(path);
        }
        if (onProgress)
            onProgress(i + 1, total);
    }
    return written;
}

void CutoutExporter::start(const std::string& videoPath, std::vector<CutoutFrame> frames, std::filesystem::path folder)
{
    cancel();
    {
        std::lock_guard lock(mutex_);
        written_ = 0;
        error_.clear();
    }
    folder_ = folder;
    done_ = 0;
    total_ = static_cast<int>(frames.size());
    running_ = true;
    worker_ = std::jthread([this, videoPath, frames = std::move(frames), folder = std::move(folder)](std::stop_token stop) {
        std::string error;
        const auto files = writeCutoutPngs(videoPath, frames, folder, error, stop, [this](int done, int) { done_ = done; });
        {
            std::lock_guard lock(mutex_);
            written_ = static_cast<int>(files.size());
            error_ = std::move(error);
        }
        running_ = false;
    });
}

void CutoutExporter::cancel()
{
    if (worker_.joinable())
    {
        worker_.request_stop();
        worker_.join();
    }
    running_ = false;
}

int CutoutExporter::written() const
{
    std::lock_guard lock(mutex_);
    return written_;
}

std::string CutoutExporter::error() const
{
    std::lock_guard lock(mutex_);
    return error_;
}
