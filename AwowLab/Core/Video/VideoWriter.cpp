#include "Core/Video/VideoWriter.h"
#include "Core/ErrorLogger.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <format>
#include <system_error>

#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")

using Microsoft::WRL::ComPtr;

namespace {

constexpr size_t kMostWaiting = 4;
constexpr LONGLONG kSecond = 10'000'000;     // in Media Foundation's time

// Asked for by name: some editions of Windows come without Media Foundation, and AwowLab has to start there too
struct MediaFoundation {
    decltype(&::MFStartup) startup = nullptr;
    decltype(&::MFShutdown) shutdown = nullptr;
    decltype(&::MFCreateAttributes) attributes = nullptr;
    decltype(&::MFCreateMediaType) mediaType = nullptr;
    decltype(&::MFCreateSample) sample = nullptr;
    decltype(&::MFCreateMemoryBuffer) memory = nullptr;
    decltype(&::MFCreateSinkWriterFromURL) sinkWriter = nullptr;

    bool load() {
        const HMODULE plat = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        const HMODULE readWrite = LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!plat || !readWrite) return false;
        const auto get = [](HMODULE from, const char* name, auto& to) {
            to = reinterpret_cast<std::remove_reference_t<decltype(to)>>(reinterpret_cast<void*>(GetProcAddress(from, name)));
            return to != nullptr;
        };
        return get(plat, "MFStartup", startup) && get(plat, "MFShutdown", shutdown) && get(plat, "MFCreateAttributes", attributes) &&
               get(plat, "MFCreateMediaType", mediaType) && get(plat, "MFCreateSample", sample) &&
               get(plat, "MFCreateMemoryBuffer", memory) && get(readWrite, "MFCreateSinkWriterFromURL", sinkWriter);
    }
};

// To the encoder's own kind of picture: brightness for each pixel, then colour for every four. BT.709, as video is.
void toNv12(const uint8_t* pixels, bool bgra, uint32_t width, uint32_t height, uint8_t* out) {
    const int r = bgra ? 2 : 0, b = bgra ? 0 : 2;
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* in = pixels + static_cast<size_t>(y) * width * 4;
        uint8_t* line = out + static_cast<size_t>(y) * width;
        for (uint32_t x = 0; x < width; ++x, in += 4) line[x] = static_cast<uint8_t>((47 * in[r] + 157 * in[1] + 16 * in[b] + 4224) >> 8);
    }
    uint8_t* colour = out + static_cast<size_t>(width) * height;
    for (uint32_t y = 0; y + 1 < height; y += 2) {
        const uint8_t* top = pixels + static_cast<size_t>(y) * width * 4;
        const uint8_t* under = top + static_cast<size_t>(width) * 4;
        for (uint32_t x = 0; x + 1 < width; x += 2, top += 8, under += 8) {
            const int red = (top[r] + top[r + 4] + under[r] + under[r + 4] + 2) >> 2;
            const int green = (top[1] + top[5] + under[1] + under[5] + 2) >> 2;
            const int blue = (top[b] + top[b + 4] + under[b] + under[b + 4] + 2) >> 2;
            *colour++ = static_cast<uint8_t>((-26 * red - 86 * green + 112 * blue + 32896) >> 8);
            *colour++ = static_cast<uint8_t>((112 * red - 102 * green - 10 * blue + 32896) >> 8);
        }
    }
}

struct Sink {
    ComPtr<IMFSinkWriter> writer;
    DWORD stream = 0;
};

// Null writer when Windows has no encoder that takes it
HRESULT openSink(const MediaFoundation& mf, const VideoWriter::Settings& s, const std::filesystem::path& file, bool onCard, Sink& sink) {
    sink = {};
    ComPtr<IMFAttributes> how;
    HRESULT hr = mf.attributes(&how, 3);
    if (SUCCEEDED(hr)) hr = how->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, onCard);
    if (SUCCEEDED(hr)) hr = how->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);   // ready() does that
    if (SUCCEEDED(hr)) hr = how->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
    if (SUCCEEDED(hr)) hr = mf.sinkWriter(file.c_str(), nullptr, how.Get(), &sink.writer);
    if (FAILED(hr)) return hr;

    const auto typeOf = [&](const GUID& kind, ComPtr<IMFMediaType>& type) {
        HRESULT made = mf.mediaType(&type);
        if (FAILED(made)) return made;
        type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        type->SetGUID(MF_MT_SUBTYPE, kind);
        type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        type->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
        type->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
        type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
        type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
        MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, s.width, s.height);
        MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, s.rate, 1);
        return MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    };
    ComPtr<IMFMediaType> out, in;
    hr = typeOf(MFVideoFormat_H264, out);
    if (SUCCEEDED(hr)) hr = out->SetUINT32(MF_MT_AVG_BITRATE, s.bitsPerSecond);
    if (SUCCEEDED(hr)) hr = out->SetUINT32(MF_MT_MPEG2_PROFILE, 100);   // High, which everything plays
    if (SUCCEEDED(hr)) hr = sink.writer->AddStream(out.Get(), &sink.stream);
    if (SUCCEEDED(hr)) hr = typeOf(MFVideoFormat_NV12, in);
    if (SUCCEEDED(hr)) hr = in->SetUINT32(MF_MT_DEFAULT_STRIDE, s.width);
    if (SUCCEEDED(hr)) hr = sink.writer->SetInputMediaType(sink.stream, in.Get(), nullptr);
    if (SUCCEEDED(hr)) hr = sink.writer->BeginWriting();
    if (FAILED(hr)) sink = {};
    return hr;
}

}  // namespace

uint32_t VideoWriter::bitsFor(uint64_t bytes, double seconds, uint32_t most) {
    // Encoders go over what they are asked for now and then, and the file has more in it than the pictures
    const double bits = static_cast<double>(bytes) * 8 * 0.9 / (std::max)(seconds, 0.1);
    return static_cast<uint32_t>((std::min)(bits, static_cast<double>(most)));
}

VideoWriter::VideoWriter(Settings settings) : settings_(std::move(settings)), part_(settings_.file) {
    part_ += L".part";
    thread_ = std::thread([this] { work(); });
}

VideoWriter::~VideoWriter() {
    {
        const std::lock_guard lock(mutex_);
        if (!last_) thrown_ = last_ = true;
    }
    news_.notify_all();
    thread_.join();
}

bool VideoWriter::ready() {
    const std::lock_guard lock(mutex_);
    return done_ || waiting_.size() < kMostWaiting;
}

void VideoWriter::add(const uint8_t* pixels, Order order) {
    Picture picture{{}, order};
    {
        const std::lock_guard lock(mutex_);
        if (done_ || last_) return;
        if (!spare_.empty()) {
            picture.pixels = std::move(spare_.back());
            spare_.pop_back();
        }
    }
    picture.pixels.assign(pixels, pixels + static_cast<size_t>(settings_.width) * settings_.height * 4);
    {
        const std::lock_guard lock(mutex_);
        waiting_.push_back(std::move(picture));
    }
    news_.notify_all();
}

void VideoWriter::finish() {
    {
        const std::lock_guard lock(mutex_);
        last_ = true;
    }
    news_.notify_all();
}

bool VideoWriter::done() {
    const std::lock_guard lock(mutex_);
    return done_;
}

VideoWriter::Problem VideoWriter::problem() {
    const std::lock_guard lock(mutex_);
    return problem_;
}

std::optional<VideoWriter::Picture> VideoWriter::next() {
    std::unique_lock lock(mutex_);
    news_.wait(lock, [this] { return last_ || !waiting_.empty(); });
    if (thrown_ || waiting_.empty()) return std::nullopt;
    Picture picture = std::move(waiting_.front());
    waiting_.pop_front();
    return picture;
}

void VideoWriter::work() {
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    Problem problem = write();
    if (com) CoUninitialize();
    bool thrown = false;
    {
        const std::lock_guard lock(mutex_);
        thrown = thrown_;
    }
    std::error_code error;
    if (problem == Problem::None && !thrown) {
        std::filesystem::rename(part_, settings_.file, error);
        if (error) problem = Problem::CantWrite;
    }
    if (problem != Problem::None || thrown) std::filesystem::remove(part_, error);
    const std::lock_guard lock(mutex_);
    problem_ = problem;
    done_ = true;
    waiting_.clear();
}

VideoWriter::Problem VideoWriter::write() {
    MediaFoundation mf;
    if (!mf.load() || FAILED(mf.startup(MF_VERSION, MFSTARTUP_LITE))) return Problem::NoEncoder;
    struct Down {
        const MediaFoundation& mf;
        ~Down() { mf.shutdown(); }
    } down{mf};
    const auto failed = [](const char* what, HRESULT hr) {
        AWOW_LOG_INFO("VIDEO", std::format("{} failed: {:#010x}", what, static_cast<uint32_t>(hr)));
        // What a full or a write-protected drive says comes as a Windows error
        return HRESULT_FACILITY(hr) == FACILITY_WIN32 || HRESULT_FACILITY(hr) == FACILITY_STORAGE ? Problem::CantWrite : Problem::NoEncoder;
    };
    {
        std::error_code error;
        std::filesystem::remove(part_, error);
    }
    Sink sink;
    HRESULT hr = openSink(mf, settings_, part_, true, sink);
    if (FAILED(hr)) hr = openSink(mf, settings_, part_, false, sink);   // the graphics card can't, or not at this size
    if (FAILED(hr)) return failed("Opening the encoder", hr);
    // Letting go of an encoder that is still at work crashes now and then, so a
    // film that is given up is ended as well. No Flush() before it: that can hang.
    struct End {
        Sink& sink;
        bool ended = false;
        ~End() {
            if (ended) return;
            sink.writer->Finalize();
        }
    } end{sink};

    const DWORD size = settings_.width * settings_.height * 3 / 2;
    LONGLONG number = 0;
    while (std::optional<Picture> picture = next()) {
        ComPtr<IMFMediaBuffer> buffer;
        ComPtr<IMFSample> sample;
        BYTE* to = nullptr;
        hr = mf.memory(size, &buffer);
        if (SUCCEEDED(hr)) hr = buffer->Lock(&to, nullptr, nullptr);
        if (SUCCEEDED(hr)) {
            toNv12(picture->pixels.data(), picture->order == Order::Bgra, settings_.width, settings_.height, to);
            buffer->Unlock();
            hr = buffer->SetCurrentLength(size);
        }
        {
            const std::lock_guard lock(mutex_);
            spare_.push_back(std::move(picture->pixels));
        }
        if (SUCCEEDED(hr)) hr = mf.sample(&sample);
        if (SUCCEEDED(hr)) hr = sample->AddBuffer(buffer.Get());
        // From one to the next without a gap, though a second can't be split evenly
        const LONGLONG begins = number * kSecond / settings_.rate, ends = (number + 1) * kSecond / settings_.rate;
        if (SUCCEEDED(hr)) hr = sample->SetSampleTime(begins);
        if (SUCCEEDED(hr)) hr = sample->SetSampleDuration(ends - begins);
        if (SUCCEEDED(hr)) hr = sink.writer->WriteSample(sink.stream, sample.Get());
        if (FAILED(hr)) return failed("Writing a picture", hr);
        ++number;
    }
    {
        const std::lock_guard lock(mutex_);
        if (thrown_) return Problem::None;
    }
    if (number == 0) return Problem::CantWrite;
    end.ended = true;
    hr = sink.writer->Finalize();
    return FAILED(hr) ? failed("Finishing the file", hr) : Problem::None;
}
