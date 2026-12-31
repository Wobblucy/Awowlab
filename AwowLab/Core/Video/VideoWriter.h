#pragma once
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// Writes pictures to an MP4 with the H.264 encoder that comes with Windows. The work is done on a thread of its own.
// Until finish() the film is in a file beside the one asked for, so a film that was there stays when this one fails.
class VideoWriter {
public:
    struct Settings {
        std::filesystem::path file;
        uint32_t width = 1920, height = 1080;   // even numbers
        uint32_t rate = 60;                     // pictures a second
        uint32_t bitsPerSecond = 8'000'000;
    };
    enum class Problem : uint8_t { None, NoEncoder, CantWrite };

    explicit VideoWriter(Settings settings);
    // Without finish() the film is thrown away
    ~VideoWriter();
    VideoWriter(const VideoWriter&) = delete;
    VideoWriter& operator=(const VideoWriter&) = delete;

    // Whether there is room for another picture; when there isn't, ask again a little later
    bool ready();
    // Rows from the top, 4 bytes a pixel in the order given, `width` x `height` of them
    enum class Order : uint8_t { Rgba, Bgra };
    void add(const uint8_t* pixels, Order order);
    // No more pictures. The film is there once done() says so.
    void finish();
    bool done();                 // it ended, well or not
    Problem problem();

    // For a film that has to stay under a size: what is left for each second of it, at most `most`
    static uint32_t bitsFor(uint64_t bytes, double seconds, uint32_t most);

private:
    struct Picture {
        std::vector<uint8_t> pixels;
        Order order = Order::Rgba;
    };
    void work();
    Problem write();
    std::optional<Picture> next();   // waits for one; none after the last

    Settings settings_;
    std::filesystem::path part_;
    std::mutex mutex_;
    std::condition_variable news_;
    std::deque<Picture> waiting_;
    std::vector<std::vector<uint8_t>> spare_;   // memory to use again
    bool last_ = false, thrown_ = false, done_ = false;
    Problem problem_ = Problem::None;
    std::thread thread_;
};
